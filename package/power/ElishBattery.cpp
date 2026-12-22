// SPDX-License-Identifier: BSD-2-Clause-Patent
// Dual TI bq27z561 battery driver (IOPMPowerSource) for enuma (Xiaomi Pad 5 Pro 5G, SM8250-AC).
// Hardware:
//   Master pack: bq27z561 @ 0x55 on i2c@a94000 (QUPv3 wrap1 SE5 / qup13, GPIO 36-37), 4300 mAh
//   Slave  pack: bq27z561 @ 0x55 on i2c@980000 (QUPv3 wrap0 SE0 / qup0,  GPIO 28-29), 4300 mAh
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <kern/clock.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <stdint.h>

extern "C" {
#include "ElishGeniI2c.h"
}

#define ELISH_BAT_MASTER_I2C_PHYS   0x00A94000ULL  // qup13: wrap1 SE5
#define ELISH_BAT_MASTER_WRAP       1u
#define ELISH_BAT_MASTER_SE         5u

#define ELISH_BAT_SLAVE_I2C_PHYS    0x00980000ULL  // qup0: wrap0 SE0
#define ELISH_BAT_SLAVE_WRAP        0u
#define ELISH_BAT_SLAVE_SE          0u

#define ELISH_BAT_I2C_SIZE          0x00004000ULL
#define BQ27Z561_I2C_ADDR           0x55u

#define BQ27Z561_REG_TEMP           0x06u  // 0.1 K
#define BQ27Z561_REG_VOLT           0x08u  // mV
#define BQ27Z561_REG_CURR           0x0Cu  // signed mA
#define BQ27Z561_REG_REM_CAP        0x10u  // mAh
#define BQ27Z561_REG_FULL_CAP       0x12u  // mAh
#define BQ27Z561_REG_RSOC           0x2Cu  // %

#define ELISH_BAT_DESIGN_EACH_MAH   4300u
#define ELISH_BAT_DESIGN_TOTAL_MAH  8600u
#define ELISH_BAT_POLL_MS           3000u

// SM8250 SPMI Arbiter v5 for PM8150B USBIN_PLUGIN detection (pm8150b@2/usb@1300).
#define ELISH_SPMI_CORE_PHYS        0x0C440000ULL
#define ELISH_SPMI_CORE_SIZE        0x00001100ULL
#define ELISH_SPMI_OBSRVR_PHYS      0x0E600000ULL
#define ELISH_SPMI_OBSRVR_SIZE      0x00010000ULL
#define SPMI_APID_MAP_OFF           0x900u
#define SPMI_APID_MAX               512u
#define SPMI_OBSRVR_STRIDE          0x80u
#define SPMI_OP_EXT_READL           1u
#define ELISH_PPID_USBIN            0x213u
#define ELISH_PPID_RTC_RW           0x060u
#define PMIC_INT_RT_STS             0x10u
#define PMIC_USBIN_PLUGIN_BIT       0x10u
#define PMIC_RTC_RDATA0             0x48u
#define ELISH_RTC_MIN_VALID_EPOCH   1577836800u  // 2020-01-01 00:00:00 UTC

static uint32_t bat_mmio_rd(void *ctx, uint32_t reg)
{
    return static_cast<volatile uint32_t *>(ctx)[reg / 4u];
}

static void bat_mmio_wr(void *ctx, uint32_t reg, uint32_t val)
{
    static_cast<volatile uint32_t *>(ctx)[reg / 4u] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void bat_delay_us(void *, unsigned us)
{
    IODelay(us);
}

struct bq_pack_bus {
    IOMemoryDescriptor *desc = nullptr;
    IOMemoryMap *map = nullptr;
    struct elish_geni_i2c i2c = {};
    bool ready = false;
};

struct bq_pack_sample {
    uint16_t temp_dk;
    uint16_t volt_mv;
    int16_t curr_ma;
    uint16_t rem_mah;
    uint16_t full_mah;
    uint16_t rsoc_pct;
};

class ElishBattery : public IOPMPowerSource {
    OSDeclareDefaultStructors(ElishBattery)

private:
    IOWorkLoop *m_workLoop = nullptr;
    IOTimerEventSource *m_timer = nullptr;
    struct bq_pack_bus m_master = {};
    struct bq_pack_bus m_slave = {};
    IOMemoryDescriptor *m_spmiObsDesc = nullptr;
    IOMemoryMap *m_spmiObsMap = nullptr;
    int m_usbinApid = -1;
    int m_rtcApid = -1;

    bool initPackBus(struct bq_pack_bus *pack, uint64_t phys, unsigned wrap, unsigned se);
    void releasePackBus(struct bq_pack_bus *pack);
    bool initSpmiUsbin();
    void releaseSpmiUsbin();
    bool spmiReadByte(int apid, uint8_t reg, uint8_t *out);
    bool readUsbinPresent();
    void syncRtcFromPmic();
    bool readPack(struct bq_pack_bus *pack, struct bq_pack_sample *out);
    void pollBattery();
    static void timerFired(OSObject *owner, IOTimerEventSource *sender);

public:
    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;
};

OSDefineMetaClassAndStructors(ElishBattery, IOPMPowerSource)

bool ElishBattery::initPackBus(struct bq_pack_bus *pack, uint64_t phys, unsigned wrap, unsigned se)
{
    IOMemoryDescriptor *gccDesc = IOMemoryDescriptor::withPhysicalAddress(
        ELISH_GCC_BASE_PHYS, ELISH_GCC_SIZE, kIODirectionInOut);
    IOMemoryMap *gccMap = gccDesc ? gccDesc->map(kIOMapInhibitCache) : nullptr;
    if (!gccMap) {
        OSSafeReleaseNULL(gccDesc);
        return false;
    }
    struct elish_geni_io gcc = {
        reinterpret_cast<void *>(gccMap->getVirtualAddress()),
        bat_mmio_rd, bat_mmio_wr, bat_delay_us
    };
    int clk_rc = elish_geni_i2c_enable_clocks(&gcc, wrap, se);
    OSSafeReleaseNULL(gccMap);
    OSSafeReleaseNULL(gccDesc);
    if (clk_rc != 0)
        return false;

    pack->desc = IOMemoryDescriptor::withPhysicalAddress(phys, ELISH_BAT_I2C_SIZE, kIODirectionInOut);
    pack->map = pack->desc ? pack->desc->map(kIOMapInhibitCache) : nullptr;
    if (!pack->map) {
        OSSafeReleaseNULL(pack->desc);
        return false;
    }

    pack->i2c.se.ctx = reinterpret_cast<void *>(pack->map->getVirtualAddress());
    pack->i2c.se.rd = bat_mmio_rd;
    pack->i2c.se.wr = bat_mmio_wr;
    pack->i2c.se.delay_us = bat_delay_us;
    pack->i2c.poll_limit = 3000u;

    if (elish_geni_i2c_init(&pack->i2c) != 0) {
        releasePackBus(pack);
        return false;
    }
    pack->ready = true;
    return true;
}

void ElishBattery::releasePackBus(struct bq_pack_bus *pack)
{
    pack->ready = false;
    OSSafeReleaseNULL(pack->map);
    OSSafeReleaseNULL(pack->desc);
}

bool ElishBattery::initSpmiUsbin()
{
    IOMemoryDescriptor *coreDesc = IOMemoryDescriptor::withPhysicalAddress(
        ELISH_SPMI_CORE_PHYS, ELISH_SPMI_CORE_SIZE, kIODirectionInOut);
    IOMemoryMap *coreMap = coreDesc ? coreDesc->map(kIOMapInhibitCache) : nullptr;
    if (!coreMap) {
        OSSafeReleaseNULL(coreDesc);
        return false;
    }
    void *core = reinterpret_cast<void *>(coreMap->getVirtualAddress());
    int found_usbin = -1;
    int found_rtc = -1;
    for (uint32_t apid = 0; apid < SPMI_APID_MAX; ++apid) {
        uint32_t map = bat_mmio_rd(core, SPMI_APID_MAP_OFF + apid * 4u);
        uint32_t ppid = (map >> 8) & 0xFFFu;
        if (ppid == ELISH_PPID_USBIN)
            found_usbin = static_cast<int>(apid);
        else if (ppid == ELISH_PPID_RTC_RW)
            found_rtc = static_cast<int>(apid);
    }
    OSSafeReleaseNULL(coreMap);
    OSSafeReleaseNULL(coreDesc);
    if (found_usbin < 0 && found_rtc < 0)
        return false;

    m_spmiObsDesc = IOMemoryDescriptor::withPhysicalAddress(
        ELISH_SPMI_OBSRVR_PHYS, ELISH_SPMI_OBSRVR_SIZE, kIODirectionInOut);
    m_spmiObsMap = m_spmiObsDesc ? m_spmiObsDesc->map(kIOMapInhibitCache) : nullptr;
    if (!m_spmiObsMap) {
        OSSafeReleaseNULL(m_spmiObsDesc);
        return false;
    }
    m_usbinApid = found_usbin;
    m_rtcApid = found_rtc;
    return true;
}

void ElishBattery::releaseSpmiUsbin()
{
    m_usbinApid = -1;
    m_rtcApid = -1;
    OSSafeReleaseNULL(m_spmiObsMap);
    OSSafeReleaseNULL(m_spmiObsDesc);
}

bool ElishBattery::spmiReadByte(int apid, uint8_t reg, uint8_t *out)
{
    if (apid < 0 || !m_spmiObsMap || !out)
        return false;
    void *obsrvr = reinterpret_cast<void *>(m_spmiObsMap->getVirtualAddress());
    uint32_t base = static_cast<uint32_t>(apid) * SPMI_OBSRVR_STRIDE;
    uint32_t cmd = (SPMI_OP_EXT_READL << 27) | (static_cast<uint32_t>(reg) << 4);
    bat_mmio_wr(obsrvr, base + 0x00u, cmd);
    for (unsigned i = 0; i < 200u; ++i) {
        uint32_t st = bat_mmio_rd(obsrvr, base + 0x08u);
        if (st & 1u) {
            if (st & 0x0Eu) return false;
            *out = static_cast<uint8_t>(bat_mmio_rd(obsrvr, base + 0x18u) & 0xFFu);
            return true;
        }
        IODelay(5);
    }
    return false;
}

bool ElishBattery::readUsbinPresent()
{
    uint8_t val = 0u;
    if (!spmiReadByte(m_usbinApid, PMIC_INT_RT_STS, &val))
        return false;
    return (val & PMIC_USBIN_PLUGIN_BIT) != 0u;
}

void ElishBattery::syncRtcFromPmic()
{
    if (m_rtcApid < 0)
        return;
    uint32_t secs1 = 0u, secs2 = 0u;
    bool stable = false;
    for (unsigned attempt = 0; attempt < 4u; ++attempt) {
        uint8_t b1[4] = {}, b2[4] = {};
        bool ok = true;
        for (unsigned i = 0; i < 4u && ok; ++i)
            ok = spmiReadByte(m_rtcApid, static_cast<uint8_t>(PMIC_RTC_RDATA0 + i), &b1[i]);
        for (unsigned i = 0; i < 4u && ok; ++i)
            ok = spmiReadByte(m_rtcApid, static_cast<uint8_t>(PMIC_RTC_RDATA0 + i), &b2[i]);
        if (!ok)
            return;
        secs1 = static_cast<uint32_t>(b1[0]) | (static_cast<uint32_t>(b1[1]) << 8) |
                (static_cast<uint32_t>(b1[2]) << 16) | (static_cast<uint32_t>(b1[3]) << 24);
        secs2 = static_cast<uint32_t>(b2[0]) | (static_cast<uint32_t>(b2[1]) << 8) |
                (static_cast<uint32_t>(b2[2]) << 16) | (static_cast<uint32_t>(b2[3]) << 24);
        if (secs1 == secs2) {
            stable = true;
            break;
        }
    }
    if (!stable)
        return;
    printf("enuma rtc: ppid=0x60 raw=%u\n", secs1);
    if (secs1 > ELISH_RTC_MIN_VALID_EPOCH)
        clock_set_calendar_microtime(secs1, 0);
}

bool ElishBattery::readPack(struct bq_pack_bus *pack, struct bq_pack_sample *out)
{
    if (!pack->ready || !out)
        return false;
    uint16_t raw_curr = 0u;
    if (elish_geni_i2c_reg_read16_le(&pack->i2c, BQ27Z561_I2C_ADDR, BQ27Z561_REG_VOLT, &out->volt_mv) != 0)
        return false;
    if (elish_geni_i2c_reg_read16_le(&pack->i2c, BQ27Z561_I2C_ADDR, BQ27Z561_REG_RSOC, &out->rsoc_pct) != 0)
        return false;
    if (elish_geni_i2c_reg_read16_le(&pack->i2c, BQ27Z561_I2C_ADDR, BQ27Z561_REG_REM_CAP, &out->rem_mah) != 0)
        return false;
    if (elish_geni_i2c_reg_read16_le(&pack->i2c, BQ27Z561_I2C_ADDR, BQ27Z561_REG_FULL_CAP, &out->full_mah) != 0)
        return false;
    if (elish_geni_i2c_reg_read16_le(&pack->i2c, BQ27Z561_I2C_ADDR, BQ27Z561_REG_CURR, &raw_curr) != 0)
        return false;
    if (elish_geni_i2c_reg_read16_le(&pack->i2c, BQ27Z561_I2C_ADDR, BQ27Z561_REG_TEMP, &out->temp_dk) != 0)
        return false;
    out->curr_ma = static_cast<int16_t>(raw_curr);
    return true;
}

void ElishBattery::pollBattery()
{
    struct bq_pack_sample m = {}, s = {};
    bool okM = readPack(&m_master, &m);
    bool okS = readPack(&m_slave, &s);

    uint32_t volt_mv = 4200u;
    int32_t curr_ma = 0;
    uint32_t rem_mah = ELISH_BAT_DESIGN_TOTAL_MAH;
    uint32_t full_mah = ELISH_BAT_DESIGN_TOTAL_MAH;
    uint32_t soc_pct = 100u;
    uint32_t temp_dk = 2981u;  // 25.0 C

    if (okM && okS) {
        volt_mv = (static_cast<uint32_t>(m.volt_mv) + static_cast<uint32_t>(s.volt_mv)) / 2u;
        curr_ma = static_cast<int32_t>(m.curr_ma) + static_cast<int32_t>(s.curr_ma);
        rem_mah = static_cast<uint32_t>(m.rem_mah) + static_cast<uint32_t>(s.rem_mah);
        full_mah = static_cast<uint32_t>(m.full_mah) + static_cast<uint32_t>(s.full_mah);
        soc_pct = (static_cast<uint32_t>(m.rsoc_pct) + static_cast<uint32_t>(s.rsoc_pct)) / 2u;
        temp_dk = (static_cast<uint32_t>(m.temp_dk) + static_cast<uint32_t>(s.temp_dk)) / 2u;
    } else if (okM) {
        volt_mv = m.volt_mv;
        curr_ma = m.curr_ma;
        rem_mah = m.rem_mah;
        full_mah = m.full_mah ? m.full_mah : ELISH_BAT_DESIGN_EACH_MAH;
        soc_pct = m.rsoc_pct;
        temp_dk = m.temp_dk;
    } else if (okS) {
        volt_mv = s.volt_mv;
        curr_ma = s.curr_ma;
        rem_mah = s.rem_mah;
        full_mah = s.full_mah ? s.full_mah : ELISH_BAT_DESIGN_EACH_MAH;
        soc_pct = s.rsoc_pct;
        temp_dk = s.temp_dk;
    }

    if (soc_pct > 100u) soc_pct = 100u;
    if (full_mah == 0u) full_mah = ELISH_BAT_DESIGN_TOTAL_MAH;

    bool usb_in = readUsbinPresent();
    bool ext = usb_in;
    bool full = (soc_pct >= 100u);

    setBatteryInstalled(true);
    setExternalConnected(ext);
    setProperty("ExternalChargeCapable", ext);
    setIsCharging(ext && !full);
    if (ext) {
        OSDictionary *adapter = OSDictionary::withCapacity(5);
        if (adapter) {
            OSNumber *nWatts = OSNumber::withNumber(18u, 32);
            OSNumber *nCurr = OSNumber::withNumber(2000u, 32);
            OSNumber *nVolt = OSNumber::withNumber(9000u, 32);
            OSNumber *nFam = OSNumber::withNumber(0xE000400Au, 32);
            if (nWatts) { adapter->setObject("Watts", nWatts); nWatts->release(); }
            if (nCurr) { adapter->setObject("Current", nCurr); nCurr->release(); }
            if (nVolt) { adapter->setObject("Voltage", nVolt); nVolt->release(); }
            if (nFam) { adapter->setObject("FamilyCode", nFam); nFam->release(); }
            adapter->setObject("IsWireless", kOSBooleanFalse);
            setProperty("AdapterDetails", adapter);
            adapter->release();
        }
    } else {
        removeProperty("AdapterDetails");
    }
    setProperty("FullyCharged", full);
    setCurrentCapacity(soc_pct);
    setMaxCapacity(100u);
    setVoltage(volt_mv);
    setAmperage(curr_ma);
    setProperty("AppleRawCurrentCapacity", rem_mah, 32);
    setProperty("AppleRawMaxCapacity", full_mah, 32);
    setProperty("DesignCapacity", ELISH_BAT_DESIGN_TOTAL_MAH, 32);
    setProperty("Temperature", temp_dk, 32);
    updateStatus();
}

void ElishBattery::timerFired(OSObject *owner, IOTimerEventSource *sender)
{
    ElishBattery *self = OSDynamicCast(ElishBattery, owner);
    if (!self) return;
    self->pollBattery();
    if (sender)
        sender->setTimeoutMS(ELISH_BAT_POLL_MS);
}

bool ElishBattery::start(IOService *provider)
{
    if (!IOPMPowerSource::start(provider))
        return false;

    bool mOk = initPackBus(&m_master, ELISH_BAT_MASTER_I2C_PHYS,
                           ELISH_BAT_MASTER_WRAP, ELISH_BAT_MASTER_SE);
    bool sOk = initPackBus(&m_slave, ELISH_BAT_SLAVE_I2C_PHYS,
                           ELISH_BAT_SLAVE_WRAP, ELISH_BAT_SLAVE_SE);
    bool uOk = initSpmiUsbin();
    if (uOk)
        syncRtcFromPmic();

    pollBattery();

    m_workLoop = IOWorkLoop::workLoop();
    if (m_workLoop) {
        m_timer = IOTimerEventSource::timerEventSource(this, &ElishBattery::timerFired);
        if (m_timer && m_workLoop->addEventSource(m_timer) == kIOReturnSuccess)
            m_timer->setTimeoutMS(ELISH_BAT_POLL_MS);
    }

    printf("enuma battery: ElishBattery started master=%d slave=%d usbin_apid=%d\n",
           mOk ? 1 : 0, sOk ? 1 : 0, uOk ? m_usbinApid : -1);
    return true;
}

void ElishBattery::stop(IOService *provider)
{
    if (m_timer) {
        m_timer->cancelTimeout();
        if (m_workLoop)
            m_workLoop->removeEventSource(m_timer);
        OSSafeReleaseNULL(m_timer);
    }
    OSSafeReleaseNULL(m_workLoop);
    releasePackBus(&m_master);
    releasePackBus(&m_slave);
    releaseSpmiUsbin();
    IOPMPowerSource::stop(provider);
}

extern "C" void elish_battery_start(void)
{
    static bool started = false;
    if (started) return;
    started = true;

    IOService *resource = IOService::getResourceService();
    if (!resource) {
        printf("enuma battery: getResourceService() returned null\n");
        return;
    }
    ElishBattery *bat = OSTypeAlloc(ElishBattery);
    if (!bat || !bat->init()) {
        OSSafeReleaseNULL(bat);
        return;
    }
    if (!bat->attach(resource) || !bat->start(resource)) {
        bat->detach(resource);
        OSSafeReleaseNULL(bat);
        return;
    }
    bat->registerService();
}
