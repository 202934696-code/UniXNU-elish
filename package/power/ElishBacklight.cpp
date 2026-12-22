// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal KTZ8866 backlight driver (ElishBacklight) for enuma (Xiaomi Pad 5 Pro 5G, SM8250-AC).
// Hardware: ktz8866 @ 0x11 on i2c@a8c000 (QUPv3 wrap1 SE3 / qup11, GPIO 60-61), bl-max-level = 0x7ff.
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <stdint.h>

extern "C" {
#include "ElishGeniI2c.h"
}

#define ELISH_BL_I2C_PHYS       0x00A8C000ULL
#define ELISH_BL_I2C_SIZE       0x00004000ULL
#define ELISH_BL_QUP_WRAP       1u
#define ELISH_BL_QUP_SE         3u

#define KTZ8866_I2C_ADDR        0x11u
#define KTZ8866_REG_BL_LSB      0x04u
#define KTZ8866_REG_BL_MSB      0x05u
#define KTZ8866_REG_BL_EN       0x08u
#define KTZ8866_BL_EN_BIT       (1u << 6)

#define ELISH_BL_MAX_LEVEL      0x7FFu  // 2047
#define ELISH_BL_INIT_LEVEL     0x19Au  // 410

static uint32_t bl_mmio_rd(void *ctx, uint32_t reg)
{
    return static_cast<volatile uint32_t *>(ctx)[reg / 4u];
}

static void bl_mmio_wr(void *ctx, uint32_t reg, uint32_t val)
{
    static_cast<volatile uint32_t *>(ctx)[reg / 4u] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void bl_delay_us(void *, unsigned us)
{
    IODelay(us);
}

static OSDictionary *makeParamEntry(uint32_t minVal, uint32_t maxVal, uint32_t curVal)
{
    OSDictionary *entry = OSDictionary::withCapacity(3);
    if (!entry) return nullptr;
    OSNumber *nMin = OSNumber::withNumber(minVal, 32);
    OSNumber *nMax = OSNumber::withNumber(maxVal, 32);
    OSNumber *nVal = OSNumber::withNumber(curVal, 32);
    if (nMin) { entry->setObject("min", nMin); nMin->release(); }
    if (nMax) { entry->setObject("max", nMax); nMax->release(); }
    if (nVal) { entry->setObject("value", nVal); nVal->release(); }
    return entry;
}

class ElishBacklight : public IOService {
    OSDeclareDefaultStructors(ElishBacklight)

private:
    IOMemoryDescriptor *m_seDesc = nullptr;
    IOMemoryMap *m_seMap = nullptr;
    IOLock *m_lock = nullptr;
    struct elish_geni_i2c m_i2c = {};
    bool m_i2cReady = false;
    uint32_t m_brightness = ELISH_BL_INIT_LEVEL;
    uint32_t m_blControl = 1u;

    void publishDisplayParameters();
    void hwSetBrightness(uint32_t level);
    void hwSetBlEnable(bool enable);
    bool initHardware();

public:
    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;
    virtual IOReturn setProperties(OSObject *properties) override;
};

OSDefineMetaClassAndStructors(ElishBacklight, IOService)

void ElishBacklight::publishDisplayParameters()
{
    OSDictionary *params = OSDictionary::withCapacity(2);
    if (!params) return;
    OSDictionary *ctrl = makeParamEntry(0u, 1u, m_blControl);
    OSDictionary *brt = makeParamEntry(0u, ELISH_BL_MAX_LEVEL, m_brightness);
    if (ctrl) { params->setObject("backlight-control", ctrl); ctrl->release(); }
    if (brt) { params->setObject("brightness", brt); brt->release(); }
    setProperty("IODisplayParameters", params);
    setProperty("backlight-control", m_blControl, 32);
    setProperty("brightness", m_brightness, 32);
    params->release();
}

void ElishBacklight::hwSetBrightness(uint32_t level)
{
    if (!m_i2cReady) return;
    if (level > ELISH_BL_MAX_LEVEL) level = ELISH_BL_MAX_LEVEL;
    uint8_t lsb = static_cast<uint8_t>(level & 0x07u);
    uint8_t msb = static_cast<uint8_t>((level >> 3) & 0xFFu);
    (void)elish_geni_i2c_reg_write8(&m_i2c, KTZ8866_I2C_ADDR, KTZ8866_REG_BL_LSB, lsb);
    (void)elish_geni_i2c_reg_write8(&m_i2c, KTZ8866_I2C_ADDR, KTZ8866_REG_BL_MSB, msb);
}

void ElishBacklight::hwSetBlEnable(bool enable)
{
    if (!m_i2cReady) return;
    // Read-modify-write only BL_EN (bit 6) in reg 0x08; never touch LCM bias rails.
    uint8_t reg08 = 0u;
    if (elish_geni_i2c_reg_read(&m_i2c, KTZ8866_I2C_ADDR, KTZ8866_REG_BL_EN, &reg08, 1u) != 0)
        return;
    if (enable)
        reg08 |= KTZ8866_BL_EN_BIT;
    else
        reg08 &= static_cast<uint8_t>(~KTZ8866_BL_EN_BIT);
    (void)elish_geni_i2c_reg_write8(&m_i2c, KTZ8866_I2C_ADDR, KTZ8866_REG_BL_EN, reg08);
}

bool ElishBacklight::initHardware()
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
        bl_mmio_rd, bl_mmio_wr, bl_delay_us
    };
    int clk_rc = elish_geni_i2c_enable_clocks(&gcc, ELISH_BL_QUP_WRAP, ELISH_BL_QUP_SE);
    OSSafeReleaseNULL(gccMap);
    OSSafeReleaseNULL(gccDesc);
    if (clk_rc != 0) {
        printf("enuma backlight: qup11 clocks failed rc=%d\n", clk_rc);
        return false;
    }

    m_seDesc = IOMemoryDescriptor::withPhysicalAddress(
        ELISH_BL_I2C_PHYS, ELISH_BL_I2C_SIZE, kIODirectionInOut);
    m_seMap = m_seDesc ? m_seDesc->map(kIOMapInhibitCache) : nullptr;
    if (!m_seMap) {
        OSSafeReleaseNULL(m_seDesc);
        return false;
    }

    m_i2c.se.ctx = reinterpret_cast<void *>(m_seMap->getVirtualAddress());
    m_i2c.se.rd = bl_mmio_rd;
    m_i2c.se.wr = bl_mmio_wr;
    m_i2c.se.delay_us = bl_delay_us;
    m_i2c.poll_limit = 3000u;

    int rc = elish_geni_i2c_init(&m_i2c);
    if (rc != 0) {
        printf("enuma backlight: geni i2c init failed rc=%d\n", rc);
        return false;
    }

    // Probe current brightness from KTZ8866 if it ACKs; keep default otherwise.
    uint8_t lsb = 0u, msb = 0u;
    if (elish_geni_i2c_reg_read(&m_i2c, KTZ8866_I2C_ADDR, KTZ8866_REG_BL_LSB, &lsb, 1u) == 0 &&
        elish_geni_i2c_reg_read(&m_i2c, KTZ8866_I2C_ADDR, KTZ8866_REG_BL_MSB, &msb, 1u) == 0) {
        uint32_t cur = (static_cast<uint32_t>(msb) << 3) | (lsb & 0x07u);
        if (cur > 0u && cur <= ELISH_BL_MAX_LEVEL)
            m_brightness = cur;
    }
    return true;
}

bool ElishBacklight::start(IOService *provider)
{
    if (!IOService::start(provider))
        return false;
    m_lock = IOLockAlloc();
    m_i2cReady = initHardware();
    publishDisplayParameters();
    printf("enuma backlight: ElishBacklight started i2c=%d brt=%u/%u\n",
           m_i2cReady ? 1 : 0, m_brightness, ELISH_BL_MAX_LEVEL);
    return true;
}

void ElishBacklight::stop(IOService *provider)
{
    OSSafeReleaseNULL(m_seMap);
    OSSafeReleaseNULL(m_seDesc);
    if (m_lock) {
        IOLockFree(m_lock);
        m_lock = nullptr;
    }
    IOService::stop(provider);
}

IOReturn ElishBacklight::setProperties(OSObject *properties)
{
    OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
    if (!dict)
        return kIOReturnBadArgument;

    // Support both top-level keys and nested IODisplayParameters dictionary.
    OSDictionary *inner = OSDynamicCast(OSDictionary, dict->getObject("IODisplayParameters"));
    OSDictionary *src = inner ? inner : dict;

    bool changed = false;
    if (m_lock) IOLockLock(m_lock);

    if (OSObject *ctrlObj = src->getObject("backlight-control")) {
        uint32_t newCtrl = m_blControl;
        if (OSNumber *num = OSDynamicCast(OSNumber, ctrlObj))
            newCtrl = num->unsigned32BitValue() ? 1u : 0u;
        else if (OSBoolean *b = OSDynamicCast(OSBoolean, ctrlObj))
            newCtrl = b->getValue() ? 1u : 0u;
        else if (OSDictionary *d = OSDynamicCast(OSDictionary, ctrlObj)) {
            if (OSNumber *v = OSDynamicCast(OSNumber, d->getObject("value")))
                newCtrl = v->unsigned32BitValue() ? 1u : 0u;
        }
        if (newCtrl != m_blControl) {
            m_blControl = newCtrl;
            hwSetBlEnable(m_blControl != 0u);
            changed = true;
        }
    }

    if (OSObject *brtObj = src->getObject("brightness")) {
        uint32_t newBrt = m_brightness;
        bool valid = false;
        if (OSNumber *num = OSDynamicCast(OSNumber, brtObj)) {
            newBrt = num->unsigned32BitValue();
            valid = true;
        } else if (OSDictionary *d = OSDynamicCast(OSDictionary, brtObj)) {
            if (OSNumber *v = OSDynamicCast(OSNumber, d->getObject("value"))) {
                newBrt = v->unsigned32BitValue();
                valid = true;
            }
        }
        if (valid) {
            if (newBrt > ELISH_BL_MAX_LEVEL) newBrt = ELISH_BL_MAX_LEVEL;
            m_brightness = newBrt;
            hwSetBrightness(m_brightness);
            changed = true;
        }
    }

    if (changed)
        publishDisplayParameters();

    if (m_lock) IOLockUnlock(m_lock);
    return kIOReturnSuccess;
}

extern "C" void elish_backlight_start(void)
{
    static bool started = false;
    if (started) return;
    started = true;

    IOService *resource = IOService::getResourceService();
    if (!resource) {
        printf("enuma backlight: getResourceService() returned null\n");
        return;
    }
    ElishBacklight *bl = OSTypeAlloc(ElishBacklight);
    if (!bl || !bl->init()) {
        OSSafeReleaseNULL(bl);
        return;
    }
    if (!bl->attach(resource) || !bl->start(resource)) {
        bl->detach(resource);
        OSSafeReleaseNULL(bl);
        return;
    }
    bl->setName("AppleARMBacklight");
    bl->registerService();
}
