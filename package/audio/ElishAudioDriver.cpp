// SPDX-License-Identifier: BSD-2-Clause-Patent
// ElishAudioDriver: Full IOKit speaker audio driver for enuma (Xiaomi Pad 5 Pro 5G, SM8250-AC).
// Wires 8x CS35L41 (i2c@984000 + i2c@98c000 + TLMM resets/pinmux), SMEM (0x80900000),
// GLINK ("lpass"/"apr_audio_svc"), IPCC (0x00408000), TLMM tert_tdm, Q6AFE/Q6ASM & 48kHz test tone.
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <stdint.h>
#include <string.h>

extern "C" {
#include "ElishGeniI2c.h"
#include "Cs35l41Amp.h"
#include "Sm8250LpassAudio.h"
}

#define ELISH_AUDIO_I2C_SOUTH_PHYS  0x00984000ULL  // qup1: wrap0 SE1
#define ELISH_AUDIO_I2C_NORTH_PHYS  0x0098C000ULL  // qup3: wrap0 SE3
#define ELISH_AUDIO_I2C_SIZE        0x00004000ULL
#define ELISH_AUDIO_QUP_WRAP        0u
#define ELISH_AUDIO_SE_SOUTH        1u
#define ELISH_AUDIO_SE_NORTH        3u

#define ELISH_AUDIO_SAMPLE_RATE     48000u
#define ELISH_AUDIO_CHANNELS        8u
#define ELISH_AUDIO_BITS            16u
#define ELISH_AUDIO_SLOT_BITS       32u
#define ELISH_AUDIO_TONE_FRAMES     960u           // 20 ms @ 48 kHz

extern "C" {
// Diag layout:
//   [0] = init_stage (0=uninit, 1=i2c_ok, 2=amps_probed, 3=amps_cfg, 4=smem_glink_ok, 5=lpass_ready, 6=tone_played)
//   [1] = probed_amp_count (0..8)
//   [2] = last_amp_rc (cast uint32_t)
//   [3] = lpass_state
//   [4] = last_lpass_rc (cast uint32_t)
//   [5] = muted (0/1)
//   [6] = volume_db_q8 (cast uint32_t)
//   [7] = apr_tx_count
volatile uint32_t elish_audio_diag[8] = {};
}

static uint32_t audio_mmio_rd(void *ctx, uint32_t reg)
{
    return static_cast<volatile uint32_t *>(ctx)[reg / 4u];
}

static void audio_mmio_wr(void *ctx, uint32_t reg, uint32_t val)
{
    static_cast<volatile uint32_t *>(ctx)[reg / 4u] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void audio_delay_us(void *, unsigned us)
{
    IODelay(us);
}

static void clean_dcache_range(const void *addr, size_t len)
{
#ifdef __aarch64__
    uintptr_t p = reinterpret_cast<uintptr_t>(addr) & ~63ULL;
    uintptr_t end = reinterpret_cast<uintptr_t>(addr) + len;
    for (; p < end; p += 64ULL) {
        __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
#else
    (void)addr;
    (void)len;
#endif
}

struct elish_audio_hw_ctx {
    struct elish_geni_i2c i2c_south;
    struct elish_geni_i2c i2c_north;
    bool south_ready;
    bool north_ready;
    volatile uint32_t *tlmm_west;
    volatile uint32_t *tlmm_south;
    volatile uint32_t *tlmm_north;
    volatile uint32_t *ipcc_base;
    uint8_t *smem_base;
    struct glink_smem_ring glink;
    bool glink_ready;
    bool adsp_pil_ready;
    struct sm8250_lpass_audio *lpass;
};

static int cs35l41_i2c_write_cb(void *ctx, uint8_t bus_id, uint8_t addr7,
                                const uint8_t *buf, size_t len, int stop_stretch)
{
    auto *hw = static_cast<struct elish_audio_hw_ctx *>(ctx);
    if (!hw) return -22;
    struct elish_geni_i2c *bus = (bus_id == ELISH_CS35L41_BUS_SOUTH)
                                     ? &hw->i2c_south
                                     : &hw->i2c_north;
    bool ready = (bus_id == ELISH_CS35L41_BUS_SOUTH) ? hw->south_ready : hw->north_ready;
    if (!ready) return -5;
    return elish_geni_i2c_write(bus, addr7, buf, len, stop_stretch);
}

static int cs35l41_i2c_read_cb(void *ctx, uint8_t bus_id, uint8_t addr7,
                               uint8_t *buf, size_t len)
{
    auto *hw = static_cast<struct elish_audio_hw_ctx *>(ctx);
    if (!hw) return -22;
    struct elish_geni_i2c *bus = (bus_id == ELISH_CS35L41_BUS_SOUTH)
                                     ? &hw->i2c_south
                                     : &hw->i2c_north;
    bool ready = (bus_id == ELISH_CS35L41_BUS_SOUTH) ? hw->south_ready : hw->north_ready;
    if (!ready) return -5;
    return elish_geni_i2c_read(bus, addr7, buf, len);
}

static int cs35l41_gpio_set_cb(void *ctx, enum cs35l41_tlmm_tile tile,
                               uint8_t gpio, int level)
{
    auto *hw = static_cast<struct elish_audio_hw_ctx *>(ctx);
    if (!hw) return -22;
    volatile uint32_t *base = nullptr;
    switch (tile) {
    case CS35L41_TLMM_WEST:  base = hw->tlmm_west; break;
    case CS35L41_TLMM_SOUTH: base = hw->tlmm_south; break;
    case CS35L41_TLMM_NORTH: base = hw->tlmm_north; break;
    }
    if (!base) return -5;
    sm8250_tlmm_config_pin(base, gpio, 0u, 0u, 0u, 1, level);
    return 0;
}

static void lpass_doorbell_thunk(void *ctx)
{
    auto *hw = static_cast<struct elish_audio_hw_ctx *>(ctx);
    if (!hw) return;
    sm8250_ipcc_ring_doorbell(hw->ipcc_base, SM8250_IPCC_CLIENT_LPASS,
                              SM8250_IPCC_SIGNAL_GLINK);
}

static int lpass_pil_boot_cb(void *ctx)
{
    auto *hw = static_cast<struct elish_audio_hw_ctx *>(ctx);
    // Requires TZ PAS SMC auth_and_reset for .cache/firmware/adsp/adsp.mdt + .bNN.
    return (hw && hw->adsp_pil_ready) ? LPASS_OK : LPASS_ERR_STATE;
}

static int lpass_glink_open_cb(void *ctx, const char *, const char *chan)
{
    auto *hw = static_cast<struct elish_audio_hw_ctx *>(ctx);
    if (!hw || !hw->glink_ready) return LPASS_ERR_STATE;
    return glink_smem_handshake(&hw->glink, 1u, chan,
                                lpass_doorbell_thunk, hw, 500u);
}

static int lpass_send_apr_cb(void *ctx, const uint8_t *pkt, size_t len)
{
    auto *hw = static_cast<struct elish_audio_hw_ctx *>(ctx);
    if (!hw || !hw->glink_ready) return LPASS_ERR_STATE;
    return glink_smem_send_tx_data(&hw->glink, pkt, len);
}

static int lpass_recv_apr_cb(void *ctx, uint8_t *buf, size_t cap, size_t *out_len)
{
    auto *hw = static_cast<struct elish_audio_hw_ctx *>(ctx);
    if (!hw || !hw->glink_ready) return LPASS_ERR_STATE;
    uint16_t cmd = 0;
    return glink_smem_poll_rx(&hw->glink, buf, cap, out_len, &cmd);
}

static void lpass_ring_ipcc_cb(void *ctx, uint32_t client_id, uint32_t signal_id)
{
    auto *hw = static_cast<struct elish_audio_hw_ctx *>(ctx);
    if (!hw) return;
    sm8250_ipcc_ring_doorbell(hw->ipcc_base, client_id, signal_id);
}

class ElishAudioDriver : public IOService {
    OSDeclareDefaultStructors(ElishAudioDriver)

private:
    IOMemoryDescriptor *m_gccDesc = nullptr;
    IOMemoryMap *m_gccMap = nullptr;
    IOMemoryDescriptor *m_tlmmWestDesc = nullptr;
    IOMemoryMap *m_tlmmWestMap = nullptr;
    IOMemoryDescriptor *m_tlmmSouthDesc = nullptr;
    IOMemoryMap *m_tlmmSouthMap = nullptr;
    IOMemoryDescriptor *m_tlmmNorthDesc = nullptr;
    IOMemoryMap *m_tlmmNorthMap = nullptr;
    IOMemoryDescriptor *m_southDesc = nullptr;
    IOMemoryMap *m_southMap = nullptr;
    IOMemoryDescriptor *m_northDesc = nullptr;
    IOMemoryMap *m_northMap = nullptr;
    IOMemoryDescriptor *m_ipccDesc = nullptr;
    IOMemoryMap *m_ipccMap = nullptr;
    IOMemoryDescriptor *m_smemDesc = nullptr;
    IOMemoryMap *m_smemMap = nullptr;
    IOBufferMemoryDescriptor *m_pcmBuf = nullptr;
    bool m_pcmPrepared = false;
    IOLock *m_lock = nullptr;

    struct elish_audio_hw_ctx m_hw = {};
    struct cs35l41_bus_ops m_csBusOps = {};
    struct cs35l41_amp m_amps[ELISH_CS35L41_COUNT] = {};
    struct sm8250_lpass_transport_ops m_lpassOps = {};
    struct sm8250_lpass_audio m_lpass = {};

    unsigned m_probedCount = 0;
    int16_t m_volumeDbQ8 = (int16_t)(-12 * 256);
    bool m_muted = true;

    bool mapMmio(uint64_t phys, uint64_t size, IOMemoryDescriptor **outDesc,
                 IOMemoryMap **outMap, void **outVa);
    void unmapAll();
    void publishAudioProperties();
    bool initHardwareAndSmem();
    void pollGlinkResponses(unsigned max_iters);

public:
    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;
    virtual IOReturn setProperties(OSObject *properties) override;

    int applyVolumeDbQ8(int16_t db_q8);
    int applyMute(bool mute);
    int playTestTone(uint32_t freq_hz, uint32_t duration_ms);
};

OSDefineMetaClassAndStructors(ElishAudioDriver, IOService)

static ElishAudioDriver *g_enumaAudioInstance = nullptr;

bool ElishAudioDriver::mapMmio(uint64_t phys, uint64_t size,
                               IOMemoryDescriptor **outDesc,
                               IOMemoryMap **outMap, void **outVa)
{
    *outDesc = IOMemoryDescriptor::withPhysicalAddress(phys, size, kIODirectionInOut);
    if (!*outDesc) return false;
    *outMap = (*outDesc)->map(kIOMapInhibitCache);
    if (!*outMap) return false;
    *outVa = reinterpret_cast<void *>((*outMap)->getVirtualAddress());
    return (*outVa != nullptr);
}

void ElishAudioDriver::unmapAll()
{
    if (m_pcmBuf) {
        if (m_pcmPrepared) {
            m_pcmBuf->complete(kIODirectionOut);
            m_pcmPrepared = false;
        }
        m_pcmBuf->release();
        m_pcmBuf = nullptr;
    }
    OSSafeReleaseNULL(m_smemMap);
    OSSafeReleaseNULL(m_smemDesc);
    OSSafeReleaseNULL(m_ipccMap);
    OSSafeReleaseNULL(m_ipccDesc);
    OSSafeReleaseNULL(m_northMap);
    OSSafeReleaseNULL(m_northDesc);
    OSSafeReleaseNULL(m_southMap);
    OSSafeReleaseNULL(m_southDesc);
    OSSafeReleaseNULL(m_tlmmNorthMap);
    OSSafeReleaseNULL(m_tlmmNorthDesc);
    OSSafeReleaseNULL(m_tlmmSouthMap);
    OSSafeReleaseNULL(m_tlmmSouthDesc);
    OSSafeReleaseNULL(m_tlmmWestMap);
    OSSafeReleaseNULL(m_tlmmWestDesc);
    OSSafeReleaseNULL(m_gccMap);
    OSSafeReleaseNULL(m_gccDesc);
}

bool ElishAudioDriver::initHardwareAndSmem()
{
    void *gccVa = nullptr;
    void *westVa = nullptr, *southTlmmVa = nullptr, *northTlmmVa = nullptr;
    void *southVa = nullptr, *northVa = nullptr;
    void *ipccVa = nullptr, *smemVa = nullptr;

    if (!mapMmio(ELISH_GCC_BASE_PHYS, ELISH_GCC_SIZE, &m_gccDesc, &m_gccMap, &gccVa))
        return false;
    if (mapMmio(SM8250_TLMM_WEST_PHYS, SM8250_TLMM_TILE_SIZE, &m_tlmmWestDesc, &m_tlmmWestMap, &westVa))
        m_hw.tlmm_west = static_cast<volatile uint32_t *>(westVa);
    if (mapMmio(SM8250_TLMM_SOUTH_PHYS, SM8250_TLMM_TILE_SIZE, &m_tlmmSouthDesc, &m_tlmmSouthMap, &southTlmmVa))
        m_hw.tlmm_south = static_cast<volatile uint32_t *>(southTlmmVa);
    if (mapMmio(SM8250_TLMM_NORTH_PHYS, SM8250_TLMM_TILE_SIZE, &m_tlmmNorthDesc, &m_tlmmNorthMap, &northTlmmVa))
        m_hw.tlmm_north = static_cast<volatile uint32_t *>(northTlmmVa);

    if (!mapMmio(ELISH_AUDIO_I2C_SOUTH_PHYS, ELISH_AUDIO_I2C_SIZE, &m_southDesc, &m_southMap, &southVa))
        return false;
    if (!mapMmio(ELISH_AUDIO_I2C_NORTH_PHYS, ELISH_AUDIO_I2C_SIZE, &m_northDesc, &m_northMap, &northVa))
        return false;
    if (mapMmio(SM8250_IPCC_PHYS, SM8250_IPCC_SIZE, &m_ipccDesc, &m_ipccMap, &ipccVa))
        m_hw.ipcc_base = static_cast<volatile uint32_t *>(ipccVa);

    // Configure I2C SE1 (gpio4/5 qup1) and SE3 (gpio119/120 qup3) pinmux on TLMM_NORTH.
    if (m_hw.tlmm_north) {
        sm8250_tlmm_config_pin(m_hw.tlmm_north, 4u,   1u, 0u, 0u, 0, 0);
        sm8250_tlmm_config_pin(m_hw.tlmm_north, 5u,   1u, 0u, 0u, 0, 0);
        sm8250_tlmm_config_pin(m_hw.tlmm_north, 119u, 1u, 0u, 0u, 0, 0);
        sm8250_tlmm_config_pin(m_hw.tlmm_north, 120u, 1u, 0u, 0u, 0, 0);
    }

    if (mapMmio(SM8250_SMEM_PHYS, SM8250_SMEM_SIZE, &m_smemDesc, &m_smemMap, &smemVa)) {
        m_hw.smem_base = static_cast<uint8_t *>(smemVa);
        uint32_t partOff = 0, partSize = 0;
        if (sm8250_smem_find_partition(m_hw.smem_base, SM8250_SMEM_SIZE,
                                       SMEM_HOST_APPS, SMEM_HOST_ADSP,
                                       &partOff, &partSize) == LPASS_OK) {
            const uint8_t *partBase = m_hw.smem_base + partOff;
            uint32_t descOff = 0, descSize = 0;
            uint32_t txOff = 0, txSize = 0, rxOff = 0, rxSize = 0;
            if (sm8250_smem_find_item(partBase, partSize, SMEM_ITEM_GLINK_XPRT_DESC, &descOff, &descSize) == LPASS_OK &&
                descSize >= 16u &&
                sm8250_smem_find_item(partBase, partSize, SMEM_ITEM_GLINK_TX_FIFO, &txOff, &txSize) == LPASS_OK &&
                sm8250_smem_find_item(partBase, partSize, SMEM_ITEM_GLINK_RX_FIFO, &rxOff, &rxSize) == LPASS_OK) {
                volatile uint32_t *descBase = reinterpret_cast<volatile uint32_t *>(
                    const_cast<uint8_t *>(partBase + descOff));
                uint8_t *txFifo = const_cast<uint8_t *>(partBase + txOff);
                const uint8_t *rxFifo = partBase + rxOff;
                m_hw.glink_ready = (glink_smem_ring_init(&m_hw.glink, descBase,
                                                         txFifo, txSize,
                                                         rxFifo, rxSize) == LPASS_OK);
            }
        }
    }

    struct elish_geni_io gccIo = { gccVa, audio_mmio_rd, audio_mmio_wr, audio_delay_us };
    (void)elish_geni_i2c_enable_clocks(&gccIo, ELISH_AUDIO_QUP_WRAP, ELISH_AUDIO_SE_SOUTH);
    (void)elish_geni_i2c_enable_clocks(&gccIo, ELISH_AUDIO_QUP_WRAP, ELISH_AUDIO_SE_NORTH);

    m_hw.i2c_south.se = { southVa, audio_mmio_rd, audio_mmio_wr, audio_delay_us };
    m_hw.i2c_south.poll_limit = 10000u;
    m_hw.south_ready = (elish_geni_i2c_init(&m_hw.i2c_south) == 0);

    m_hw.i2c_north.se = { northVa, audio_mmio_rd, audio_mmio_wr, audio_delay_us };
    m_hw.i2c_north.poll_limit = 10000u;
    m_hw.north_ready = (elish_geni_i2c_init(&m_hw.i2c_north) == 0);

    return m_hw.south_ready || m_hw.north_ready;
}

void ElishAudioDriver::pollGlinkResponses(unsigned max_iters)
{
    if (!m_hw.glink_ready) return;
    uint8_t rxBuf[256];
    size_t rxLen = 0;
    uint16_t cmd = 0;
    for (unsigned i = 0; i < max_iters; ++i) {
        int rc = glink_smem_poll_rx(&m_hw.glink, rxBuf, sizeof(rxBuf), &rxLen, &cmd);
        if (rc == LPASS_ERR_NOENT) {
            IODelay(50);
            continue;
        }
        if (rc != LPASS_OK) break;
        if (cmd == GLINK_CMD_TX_DATA && rxLen > 0u) {
            (void)sm8250_lpass_audio_handle_apr_rx(&m_lpass, rxBuf, rxLen);
        }
    }
}

void ElishAudioDriver::publishAudioProperties()
{
    setProperty("IOAudioDeviceName", "Elish Octa-Speaker CS35L41");
    setProperty("IOAudioDeviceShortName", "enuma-spk");
    setProperty("IOAudioDeviceManufacturerName", "Xiaomi / Cirrus Logic / Qualcomm");
    setProperty("IOAudioSampleRate", ELISH_AUDIO_SAMPLE_RATE, 32);
    setProperty("IOAudioChannels", ELISH_AUDIO_CHANNELS, 32);
    setProperty("volume", static_cast<uint32_t>(static_cast<int32_t>(m_volumeDbQ8)), 32);
    setProperty("mute", m_muted ? kOSBooleanTrue : kOSBooleanFalse);
    setProperty("enuma-audio-amps-probed", m_probedCount, 32);
    setProperty("enuma-audio-lpass-state", static_cast<uint32_t>(m_lpass.state), 32);
    setProperty("enuma-audio-glink-ready", m_hw.glink_ready ? kOSBooleanTrue : kOSBooleanFalse);
}

bool ElishAudioDriver::start(IOService *provider)
{
    if (!IOService::start(provider)) {
        return false;
    }

    m_lock = IOLockAlloc();
    if (!m_lock) {
        IOService::stop(provider);
        return false;
    }

    m_hw.lpass = &m_lpass;
    m_csBusOps.ctx = &m_hw;
    m_csBusOps.i2c_write = cs35l41_i2c_write_cb;
    m_csBusOps.i2c_read = cs35l41_i2c_read_cb;
    m_csBusOps.gpio_set_output = cs35l41_gpio_set_cb;
    m_csBusOps.delay_us = audio_delay_us;

    m_lpassOps.ctx = &m_hw;
    m_lpassOps.pil_boot_adsp = lpass_pil_boot_cb;
    m_lpassOps.glink_open = lpass_glink_open_cb;
    m_lpassOps.send_apr = lpass_send_apr_cb;
    m_lpassOps.recv_apr = lpass_recv_apr_cb;
    m_lpassOps.ring_ipcc = lpass_ring_ipcc_cb;
    m_lpassOps.delay_us = audio_delay_us;

    sm8250_lpass_audio_init(&m_lpass, &m_lpassOps);

    if (initHardwareAndSmem()) {
        elish_audio_diag[0] = m_hw.glink_ready ? 4u : 1u;
        // Release hardware reset GPIOs before I2C probing.
        (void)cs35l41_array_release_resets(&m_csBusOps);
        int rc = cs35l41_array_init_and_probe(m_amps, &m_csBusOps, &m_probedCount);
        elish_audio_diag[1] = m_probedCount;
        elish_audio_diag[2] = static_cast<uint32_t>(rc);
        if (m_probedCount > 0u) {
            elish_audio_diag[0] = 2u;
            if (rc == CS35L41_OK) {
                rc = cs35l41_array_configure_all(m_amps, ELISH_AUDIO_SAMPLE_RATE,
                                                 ELISH_AUDIO_SLOT_BITS, ELISH_AUDIO_BITS);
                elish_audio_diag[2] = static_cast<uint32_t>(rc);
                if (rc == CS35L41_OK) {
                    elish_audio_diag[0] = m_hw.glink_ready ? 4u : 3u;
                }
            }
        }
    }

    // Power-up order: configure tert_tdm pinmux & start AFE BCLK before powering up amps.
    int lpassRc = sm8250_lpass_audio_bringup(&m_lpass);
    if (lpassRc == LPASS_OK) {
        (void)sm8250_tlmm_config_tert_tdm(m_hw.tlmm_west, 1);
        lpassRc = sm8250_lpass_audio_start_tdm(&m_lpass, &m_lpass.tdm);
        if (lpassRc == LPASS_OK) {
            lpassRc = sm8250_lpass_audio_open_and_run_pcm(&m_lpass, ELISH_AUDIO_SAMPLE_RATE,
                                                          ELISH_AUDIO_CHANNELS, ELISH_AUDIO_BITS);
            if (lpassRc == LPASS_OK) {
                elish_audio_diag[0] = 5u;
            }
        }
    }
    elish_audio_diag[3] = static_cast<uint32_t>(m_lpass.state);
    elish_audio_diag[4] = static_cast<uint32_t>(lpassRc);
    elish_audio_diag[5] = m_muted ? 1u : 0u;
    elish_audio_diag[6] = static_cast<uint32_t>(static_cast<int32_t>(m_volumeDbQ8));
    elish_audio_diag[7] = m_lpass.apr_tx_count;

    g_enumaAudioInstance = this;
    publishAudioProperties();
    return true;
}

void ElishAudioDriver::stop(IOService *provider)
{
    if (m_lock) {
        IOLockLock(m_lock);
        (void)cs35l41_array_set_mute(m_amps, 1);
        (void)cs35l41_array_set_power(m_amps, 0);
        (void)sm8250_lpass_audio_unmap_pcm_buffer(&m_lpass);
        (void)sm8250_lpass_audio_stop(&m_lpass);
        if (m_hw.tlmm_west) {
            (void)sm8250_tlmm_config_tert_tdm(m_hw.tlmm_west, 0);
        }
        IOLockUnlock(m_lock);
        IOLockFree(m_lock);
        m_lock = nullptr;
    }
    if (g_enumaAudioInstance == this) {
        g_enumaAudioInstance = nullptr;
    }
    unmapAll();
    IOService::stop(provider);
}

int ElishAudioDriver::applyVolumeDbQ8(int16_t db_q8)
{
    if (!m_lock) return CS35L41_ERR_PARAM;
    IOLockLock(m_lock);
    m_volumeDbQ8 = db_q8;
    int rc = cs35l41_array_set_volume_db_q8(m_amps, db_q8);
    elish_audio_diag[6] = static_cast<uint32_t>(static_cast<int32_t>(m_volumeDbQ8));
    publishAudioProperties();
    IOLockUnlock(m_lock);
    return rc;
}

int ElishAudioDriver::applyMute(bool mute)
{
    if (!m_lock) return CS35L41_ERR_PARAM;
    IOLockLock(m_lock);
    m_muted = mute;
    int rc = cs35l41_array_set_mute(m_amps, mute ? 1 : 0);
    elish_audio_diag[5] = m_muted ? 1u : 0u;
    publishAudioProperties();
    IOLockUnlock(m_lock);
    return rc;
}

int ElishAudioDriver::playTestTone(uint32_t freq_hz, uint32_t duration_ms)
{
    if (!m_lock) return LPASS_ERR_PARAM;
    if (freq_hz == 0u || duration_ms == 0u) return LPASS_ERR_PARAM;

    IOLockLock(m_lock);
    const size_t chunkBytes = ELISH_AUDIO_TONE_FRAMES * ELISH_AUDIO_CHANNELS * sizeof(int16_t);
    if (!m_pcmBuf) {
        m_pcmBuf = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task, kIODirectionOut | kIOMemoryPhysicallyContiguous,
            chunkBytes, 0x00000000FFFFFFFFULL);
        if (m_pcmBuf && m_pcmBuf->prepare(kIODirectionOut) == kIOReturnSuccess) {
            m_pcmPrepared = true;
        }
    }
    if (!m_pcmBuf || !m_pcmPrepared) {
        IOLockUnlock(m_lock);
        return LPASS_ERR_NOMEM;
    }

    int16_t *pcmVa = static_cast<int16_t *>(m_pcmBuf->getBytesNoCopy());
    uint64_t pcmPhys = m_pcmBuf->getPhysicalAddress();
    int rc = elish_audio_generate_test_tone_s16(pcmVa, ELISH_AUDIO_TONE_FRAMES,
                                                ELISH_AUDIO_CHANNELS,
                                                ELISH_AUDIO_SAMPLE_RATE,
                                                freq_hz, 8192);
    if (rc == LPASS_OK) {
        clean_dcache_range(pcmVa, chunkBytes);
    }
    if (rc == LPASS_OK && m_lpass.state == LPASS_STATE_ASM_RUNNING) {
        if (m_lpass.mem_map_handle == 0u) {
            rc = sm8250_lpass_audio_map_pcm_buffer(&m_lpass, pcmPhys, static_cast<uint32_t>(chunkBytes));
            if (rc == LPASS_OK) {
                for (unsigned p = 0; p < 50u && m_lpass.mem_map_handle == 0u; ++p) {
                    pollGlinkResponses(4u);
                }
            }
        }
        if (m_lpass.mem_map_handle == 0u) {
            rc = LPASS_ERR_STATE;
        } else {
            // AFE BCLK is running -> now power up and unmute CS35L41 amps.
            (void)cs35l41_array_set_power(m_amps, 1);
            (void)cs35l41_array_set_mute(m_amps, 0);
            uint32_t chunks = (duration_ms + 19u) / 20u;
            for (uint32_t i = 0; i < chunks; ++i) {
                rc = sm8250_lpass_audio_submit_pcm(&m_lpass, pcmPhys, static_cast<uint32_t>(chunkBytes));
                if (rc != LPASS_OK) break;
                pollGlinkResponses(4u);
            }
            elish_audio_diag[0] = 6u;
            elish_audio_diag[7] = m_lpass.apr_tx_count;
        }
    } else if (rc == LPASS_OK) {
        rc = LPASS_ERR_STATE;
    }
    elish_audio_diag[4] = static_cast<uint32_t>(rc);
    IOLockUnlock(m_lock);
    return rc;
}

IOReturn ElishAudioDriver::setProperties(OSObject *properties)
{
    OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
    if (!dict) {
        return kIOReturnBadArgument;
    }

    if (OSNumber *volNum = OSDynamicCast(OSNumber, dict->getObject("volume"))) {
        int16_t dbQ8 = static_cast<int16_t>(volNum->unsigned32BitValue());
        (void)applyVolumeDbQ8(dbQ8);
    }
    if (OSBoolean *muteBool = OSDynamicCast(OSBoolean, dict->getObject("mute"))) {
        (void)applyMute(muteBool->getValue());
    }
    if (OSBoolean *toneBool = OSDynamicCast(OSBoolean, dict->getObject("test-tone"))) {
        if (toneBool->getValue()) {
            (void)playTestTone(440u, 200u);
        }
    }
    return kIOReturnSuccess;
}

extern "C" void elish_audio_start(void)
{
    static bool started = false;
    if (started) return;
    started = true;

    IOService *resource = IOService::getResourceService();
    if (!resource) {
        printf("enuma audio: getResourceService() returned null\n");
        return;
    }
    ElishAudioDriver *drv = OSTypeAlloc(ElishAudioDriver);
    if (!drv || !drv->init()) {
        OSSafeReleaseNULL(drv);
        return;
    }
    if (!drv->attach(resource) || !drv->start(resource)) {
        drv->detach(resource);
        OSSafeReleaseNULL(drv);
        return;
    }
    drv->setName("ElishAudioDriver");
    drv->registerService();
}

extern "C" int elish_audio_init(void)
{
    return g_enumaAudioInstance ? 0 : -19;
}

extern "C" int elish_audio_set_volume(int16_t db_q8)
{
    return g_enumaAudioInstance ? g_enumaAudioInstance->applyVolumeDbQ8(db_q8) : -19;
}

extern "C" int elish_audio_set_mute(int mute)
{
    return g_enumaAudioInstance ? g_enumaAudioInstance->applyMute(mute != 0) : -19;
}

extern "C" int elish_audio_play_test_tone(uint32_t freq_hz, uint32_t duration_ms)
{
    return g_enumaAudioInstance ? g_enumaAudioInstance->playTestTone(freq_hz, duration_ms) : -19;
}

extern "C" void elish_audio_get_diag(uint32_t out_diag[8])
{
    if (!out_diag) return;
    for (unsigned i = 0; i < 8u; ++i) {
        out_diag[i] = elish_audio_diag[i];
    }
}
