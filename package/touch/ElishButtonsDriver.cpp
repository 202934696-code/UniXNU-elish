// SPDX-License-Identifier: BSD-2-Clause-Patent
// PM8150 hardware buttons (Power, Vol+, Vol-) over SM8250 SPMI Arbiter v5
// for enuma (Xiaomi Pad 5 Pro 5G). Feeds NativeHidInput.cpp Report 2.
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <stdint.h>

#define ELISH_SPMI_CORE_PHYS    0x0C440000ULL
#define ELISH_SPMI_CORE_SIZE    0x00001100ULL
#define ELISH_SPMI_OBSRVR_PHYS  0x0E600000ULL
#define ELISH_SPMI_OBSRVR_SIZE  0x00010000ULL  // EE=0, 512 APIDs * 0x80 = 0x10000

#define SPMI_APID_MAP_OFF       0x900u
#define SPMI_APID_MAX           512u
#define SPMI_OBSRVR_STRIDE      0x80u
#define SPMI_OP_EXT_READL       1u

// Verified against sm8250-xiaomi-enuma.dts:
// - pm8150@0/qcom,power-on@800: ppid 0x008, INT_RT_STS (0x10) bit0=KPDPWR, bit1=RESIN (Vol-)
// - pm8150@0/pinctrl@c000 pm8150_gpio6: ppid 0x0c5, INT_RT_STS (0x10) bit0=Vol+ (active-low)
#define ELISH_PPID_PON          0x008u
#define ELISH_PPID_VOL_UP       0x0C5u
#define PMIC_INT_RT_STS         0x10u

// NativeHidInput Report 2 bitmask (bits 1..3 pass through & 0xe):
#define HID_BTN_POWER           (1u << 1)
#define HID_BTN_VOL_UP          (1u << 2)
#define HID_BTN_VOL_DOWN        (1u << 3)

#define ELISH_BTN_POLL_MS       20u

static void (*g_btn_sink)(void *, uint32_t) = nullptr;
static void *g_btn_sink_ctx = nullptr;

extern "C" void native_buttons_set_sink(void (*fn)(void *, uint32_t), void *ctx)
{
    __atomic_store_n(&g_btn_sink_ctx, ctx, __ATOMIC_RELEASE);
    __atomic_store_n(&g_btn_sink, fn, __ATOMIC_RELEASE);
}

static inline uint32_t spmi_rd32(void *base, uint32_t off)
{
    return static_cast<volatile uint32_t *>(base)[off / 4];
}

static inline void spmi_wr32(void *base, uint32_t off, uint32_t val)
{
    static_cast<volatile uint32_t *>(base)[off / 4] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static int spmi_find_apid(void *core, uint32_t ppid)
{
    int found = -1;
    for (uint32_t apid = 0; apid < SPMI_APID_MAX; ++apid) {
        uint32_t map = spmi_rd32(core, SPMI_APID_MAP_OFF + apid * 4u);
        if (((map >> 8) & 0xFFFu) == ppid) {
            found = static_cast<int>(apid);
        }
    }
    return found;
}

static bool spmi_read_byte(void *obsrvr, uint32_t apid, uint8_t reg, uint8_t *out)
{
    uint32_t base = apid * SPMI_OBSRVR_STRIDE;
    uint32_t cmd = (SPMI_OP_EXT_READL << 27) | (static_cast<uint32_t>(reg) << 4);
    spmi_wr32(obsrvr, base + 0x00u, cmd);
    for (unsigned i = 0; i < 200; ++i) {
        uint32_t st = spmi_rd32(obsrvr, base + 0x08u);
        if (st & 1u) {
            if (st & 0x0Eu) return false;
            *out = static_cast<uint8_t>(spmi_rd32(obsrvr, base + 0x18u) & 0xFFu);
            return true;
        }
        IODelay(5);
    }
    return false;
}

static void buttons_worker(void *, wait_result_t)
{
    IOMemoryDescriptor *coreDesc = IOMemoryDescriptor::withPhysicalAddress(
        ELISH_SPMI_CORE_PHYS, ELISH_SPMI_CORE_SIZE, kIODirectionInOut);
    IOMemoryDescriptor *obsDesc = IOMemoryDescriptor::withPhysicalAddress(
        ELISH_SPMI_OBSRVR_PHYS, ELISH_SPMI_OBSRVR_SIZE, kIODirectionInOut);
    IOMemoryMap *coreMap = coreDesc ? coreDesc->map(kIOMapInhibitCache) : nullptr;
    IOMemoryMap *obsMap = obsDesc ? obsDesc->map(kIOMapInhibitCache) : nullptr;
    if (!coreMap || !obsMap) {
        printf("enuma buttons: spmi map failed core=%d obs=%d\n", coreMap != nullptr, obsMap != nullptr);
        OSSafeReleaseNULL(coreMap);
        OSSafeReleaseNULL(obsMap);
        OSSafeReleaseNULL(coreDesc);
        OSSafeReleaseNULL(obsDesc);
        return;
    }

    void *core = reinterpret_cast<void *>(coreMap->getVirtualAddress());
    void *obs = reinterpret_cast<void *>(obsMap->getVirtualAddress());
    int pon_apid = spmi_find_apid(core, ELISH_PPID_PON);
    int volup_apid = spmi_find_apid(core, ELISH_PPID_VOL_UP);
    printf("enuma buttons: pon_apid=%d volup_apid=%d\n", pon_apid, volup_apid);
    OSSafeReleaseNULL(coreMap);
    OSSafeReleaseNULL(coreDesc);
    if (pon_apid < 0 && volup_apid < 0) {
        OSSafeReleaseNULL(obsMap);
        OSSafeReleaseNULL(obsDesc);
        return;
    }

    uint32_t prev_mask = 0;
    for (;;) {
        uint32_t mask = 0;
        uint8_t val = 0;
        if (pon_apid >= 0 && spmi_read_byte(obs, static_cast<uint32_t>(pon_apid), PMIC_INT_RT_STS, &val)) {
            if (val & 0x01u) mask |= HID_BTN_POWER;
            if (val & 0x02u) mask |= HID_BTN_VOL_DOWN;
        }
        if (volup_apid >= 0 && spmi_read_byte(obs, static_cast<uint32_t>(volup_apid), PMIC_INT_RT_STS, &val)) {
            if ((val & 0x01u) == 0u) mask |= HID_BTN_VOL_UP; // GPIO_ACTIVE_LOW
        }
        if (mask != prev_mask) {
            prev_mask = mask;
            void (*fn)(void *, uint32_t) = __atomic_load_n(&g_btn_sink, __ATOMIC_ACQUIRE);
            void *ctx = __atomic_load_n(&g_btn_sink_ctx, __ATOMIC_ACQUIRE);
            if (fn) fn(ctx, mask);
        }
        IOSleep(ELISH_BTN_POLL_MS);
    }
}

extern "C" void elish_buttons_start(void)
{
    static bool started = false;
    if (started) return;
    started = true;
    thread_t thread = THREAD_NULL;
    if (kernel_thread_start(buttons_worker, nullptr, &thread) == KERN_SUCCESS && thread)
        thread_deallocate(thread);
}
