// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adreno A650 GPU Stage 1 bring-up for enuma (Xiaomi Pad 5 Pro 5G, SM8250-AC):
// cmd-db parse, SMMU-500 S2CR pre-clear, CX/AHB/SMMU/GMU clocks, GMU regions,
// A650GmuColdStart, and A650GmuPowerGx.
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

extern "C" {
#include "A650Gmu.h"
#include "A650GmuPower.h"
#include "A650GmuRegions.h"
#include "AdrenoFirmware.h"
#include "AdrenoHfi.h"
#include "AdrenoHfiStartup.h"
#include "AdrenoHfiVotes.h"
#include "AdrenoPM4.h"
#include "ArmSmmu4K.h"
#include "ArmSmmu4KContext.h"
#include "ArmSmmu4KMmio.h"
#include "ArmSmmu4KProgram.h"
#include "ArmSmmu4KStreams.h"
}
#include "a650_fw_blobs.h"
#include "NativeAdrenoABI.h"
#include "NativeAdrenoCpInit.h"
#include "NativeAdrenoGpuContext.h"
#include "NativeAdrenoIrq.h"
#include "NativeAdrenoRing.h"
#include "NativeAdrenoSubmit.h"
#include "NativeAdrenoTimer.h"
#include "NativeAdrenoVm.h"

extern "C" uint32_t elish_gpu_diag[6] = {0u, 0u, 0u, 0u, 0u, 0u};

extern "C" IOReturn native_adreno_publish(
    NativeAdrenoVm *vm, NativeAdrenoSubmit *submit, NativeAdrenoRing *ring,
    const NativeAdrenoRingClock *clock, const NativeAdrenoTimer *timer,
    const NativeAdrenoAbiDeviceInfo *info, uint32_t input_bits, uint32_t output_bits);

#define A650_GPU_BASE_PDC          0x0b290000ULL
#define A650_SMMU_S2CR_IDLE_BAD    0x000203ffu
#define A650_SMMU_S2CR_IDLE_CLEAN  0x00020000u

// A650 CP / RBBM dword register offsets (verified against a6xx.xml / NativeAdrenoA740HwInit.h).
#define A650_RBBM_INT_0_MASK       0x00038u
#define A650_CP_RB_BASE            0x00800u
#define A650_CP_RB_CNTL            0x00802u
#define A650_CP_RB_RPTR_ADDR       0x00804u
#define A650_CP_RB_RPTR            0x00806u
#define A650_CP_RB_WPTR            0x00807u
#define A650_CP_SQE_CNTL           0x00808u
#define A650_CP_SQE_INSTR_BASE     0x00830u

// A6xx PM4 opcodes and events (verified against adreno_pm4.xml / NativeAdrenoRing.cpp / NativeAdrenoCpInit.cpp).
#define A650_PM4_MEM_WRITE         0x3du
#define A650_PM4_EVENT_WRITE       0x46u
#define A650_PM4_ME_INIT           0x48u
#define A650_EVT_CACHE_FLUSH_TS    0x04u
#define A650_EVT_CCU_INV_DEPTH     0x18u
#define A650_EVT_CCU_INV_COLOR     0x19u
#define A650_EVT_CACHE_INVALIDATE  0x31u

namespace {

struct MmioWindow {
    IOMemoryDescriptor *desc = nullptr;
    IOMemoryMap *map = nullptr;
    volatile uint8_t *base = nullptr;
    size_t bytes = 0;

    bool init(uint64_t phys, size_t size) {
        desc = IOMemoryDescriptor::withPhysicalAddress(
            static_cast<IOPhysicalAddress>(phys), size, kIODirectionInOut);
        if (!desc) return false;
        map = desc->createMappingInTask(
            kernel_task, 0, kIOMapAnywhere | kIOMapInhibitCache);
        if (!map) {
            desc->release();
            desc = nullptr;
            return false;
        }
        base = reinterpret_cast<volatile uint8_t *>(map->getVirtualAddress());
        bytes = size;
        return base != nullptr;
    }

    void release() {
        if (map) {
            map->release();
            map = nullptr;
        }
        if (desc) {
            desc->release();
            desc = nullptr;
        }
        base = nullptr;
        bytes = 0;
    }

    int read32(size_t offset, uint32_t *out) const {
        if (!base || !out || (offset & 3u) != 0 || offset + 4u > bytes)
            return -1;
        *out = *reinterpret_cast<const volatile uint32_t *>(base + offset);
        return 0;
    }

    int write32(size_t offset, uint32_t val) const {
        if (!base || (offset & 3u) != 0 || offset + 4u > bytes)
            return -1;
        *reinterpret_cast<volatile uint32_t *>(base + offset) = val;
        __asm__ volatile("dsb sy" ::: "memory");
        return 0;
    }
};

struct GpuStage1Context {
    MmioWindow win[A650GpuWindows];
    MmioWindow pdc;
};

int gpu_io_read32(void *cookie, unsigned window, size_t byte_offset, uint32_t *out) {
    auto *ctx = static_cast<GpuStage1Context *>(cookie);
    if (!ctx || window >= A650GpuWindows) return -1;
    return ctx->win[window].read32(byte_offset, out);
}

int gpu_io_write32(void *cookie, unsigned window, size_t byte_offset, uint32_t value) {
    auto *ctx = static_cast<GpuStage1Context *>(cookie);
    if (!ctx || window >= A650GpuWindows) return -1;
    return ctx->win[window].write32(byte_offset, value);
}

int gpu_io_barrier(void *) {
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}

void gpu_io_delay_us(void *, unsigned us) {
    IODelay(us);
}

const MmioWindow *gmu_window(const GpuStage1Context *ctx, unsigned window) {
    if (!ctx) return nullptr;
    switch (window) {
        case A650GmuCore: return &ctx->win[A650GpuWinGmu];
        case A650GmuRscc: return &ctx->win[A650GpuWinRscc];
        case A650GmuPdc:  return &ctx->pdc;
        default:          return nullptr;
    }
}

int gmu_io_read32(void *cookie, unsigned window, size_t byte_offset, uint32_t *out) {
    const MmioWindow *w = gmu_window(static_cast<GpuStage1Context *>(cookie), window);
    return w ? w->read32(byte_offset, out) : -1;
}

int gmu_io_write32(void *cookie, unsigned window, size_t byte_offset, uint32_t value) {
    const MmioWindow *w = gmu_window(static_cast<GpuStage1Context *>(cookie), window);
    return w ? w->write32(byte_offset, value) : -1;
}

int gmu_now_us(void *, uint64_t *out_us) {
    if (!out_us) return -1;
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    *out_us = ns / 1000ULL;
    return 0;
}

int gmu_wait_us(void *, unsigned us) {
    IODelay(us);
    return 0;
}

struct DmaBuffer {
    IOBufferMemoryDescriptor *desc = nullptr;
    IOMemoryMap *map = nullptr;
    A650GmuMemory mem = {nullptr, 0, 0};

    bool alloc(size_t bytes) {
        desc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task,
            kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMemoryMapperNone,
            bytes, 0x00000000FFFFF000ULL);
        if (!desc) return false;
        if (desc->prepare(kIODirectionInOut) != kIOReturnSuccess) {
            desc->release();
            desc = nullptr;
            return false;
        }
        map = desc->createMappingInTask(
            kernel_task, 0, kIOMapAnywhere | kIOMapInhibitCache);
        IOPhysicalAddress pa = desc->getPhysicalAddress();
        if (!map || !pa) {
            if (map) {
                map->release();
                map = nullptr;
            }
            desc->complete(kIODirectionInOut);
            desc->release();
            desc = nullptr;
            return false;
        }
        void *va = reinterpret_cast<void *>(map->getVirtualAddress());
        // Flush any dirty cached zero-fill lines from vm_page_grab before using kIOMapInhibitCache.
        uintptr_t p = reinterpret_cast<uintptr_t>(va);
        for (size_t off = 0; off < bytes; off += 64u) {
            __asm__ volatile("dc civac, %0" :: "r"(p + off) : "memory");
        }
        __asm__ volatile("dsb sy; isb" ::: "memory");
        memset(va, 0, bytes);
        __asm__ volatile("dsb sy" ::: "memory");
        mem.cpu = reinterpret_cast<volatile uint32_t *>(va);
        mem.bytes = bytes;
        mem.iova = static_cast<uint64_t>(pa);
        return true;
    }

    void release() {
        if (map) {
            map->release();
            map = nullptr;
        }
        if (desc) {
            desc->complete(kIODirectionInOut);
            desc->release();
            desc = nullptr;
        }
        mem = {nullptr, 0, 0};
    }
};

void gpu_stage1_thread(void *, wait_result_t) {
    printf("enuma gpu: stage1 start (gmu_fw=%zu sqe_fw=%zu zap_fw=%zu)\n",
           sizeof(g_a650_gmu_fw), sizeof(g_a650_sqe_fw), sizeof(g_a650_zap_fw));

    // 1. Map cmd-db and build HFI startup tables.
    MmioWindow cmd_db;
    if (!cmd_db.init(A650_CMD_DB_BASE, A650_CMD_DB_BYTES)) {
        printf("enuma gpu: cmd-db map failed\n");
        return;
    }
    A650GpuDbResult db_res;
    memset(&db_res, 0, sizeof(db_res));
    const A650GpuDbStatus db_rc = A650GpuCommandDbParse(
        const_cast<const uint8_t *>(reinterpret_cast<const volatile uint8_t *>(cmd_db.base)),
        cmd_db.bytes, &db_res);
    printf("enuma gpu: cmd-db parse rc=%u sh0=0x%x mc0=0x%x acv=0x%x cn0=0x%x\n",
           static_cast<unsigned>(db_rc), db_res.sh0, db_res.mc0, db_res.acv, db_res.cn0);
    if (db_rc != A650GpuDbSuccess) {
        cmd_db.release();
        return;
    }

    AdrenoHfiStartupConfig startup_cfg;
    memset(&startup_cfg, 0, sizeof(startup_cfg));
    const AdrenoHfiStartupStatus build_rc = A650GmuBuildStartup(
        db_res.gfx, db_res.gfx_bytes, db_res.mx, db_res.mx_bytes,
        db_res.cx, db_res.cx_bytes, db_res.mc0, db_res.sh0,
        db_res.acv, db_res.cn0, &startup_cfg);
    cmd_db.release();
    printf("enuma gpu: build startup rc=%u\n", static_cast<unsigned>(build_rc));
    if (build_rc != AdrenoHfiStartupSuccess) return;

    // 2. Map GPU/GMU/SMMU/PDC MMIO windows.
    static const struct { uint64_t phys; size_t size; } kWins[A650GpuWindows] = {
        {A650_GPU_BASE_GCC_GPU,  0x00001000u},
        {A650_GPU_BASE_GCC_VOTE, 0x00001000u},
        {A650_GPU_BASE_GPUCC,    0x00009000u},
        {A650_GPU_BASE_SMMU_GR0, 0x00010000u},
        {A650_GPU_BASE_GPU,      0x00040000u},
        {A650_GPU_BASE_GMU,      A650_GMU_CORE_BYTES},
        {A650_GPU_BASE_RSCC,     A650_GMU_RSCC_BYTES},
    };
    GpuStage1Context ctx;
    unsigned have_windows = 0;
    for (unsigned i = 0; i < A650GpuWindows; ++i) {
        if (ctx.win[i].init(kWins[i].phys, kWins[i].size))
            have_windows |= (1u << i);
        else
            printf("enuma gpu: map win[%u] 0x%llx failed\n", i,
                   static_cast<unsigned long long>(kWins[i].phys));
    }
    const bool have_pdc = ctx.pdc.init(A650_GPU_BASE_PDC, A650_GMU_PDC_BYTES);
    if (!have_pdc)
        printf("enuma gpu: map pdc 0x%llx failed\n", static_cast<unsigned long long>(A650_GPU_BASE_PDC));

    const unsigned required_wins = (1u << A650GpuWinGccGpu) | (1u << A650GpuWinGccVote) |
                                   (1u << A650GpuWinGpucc) | (1u << A650GpuWinSmmu) |
                                   (1u << A650GpuWinGmu) | (1u << A650GpuWinRscc);
    if ((have_windows & required_wins) != required_wins || !have_pdc) {
        for (unsigned i = 0; i < A650GpuWindows; ++i) ctx.win[i].release();
        ctx.pdc.release();
        return;
    }

    // 3. Bring up CX/AHB/SMMU clocks (mode 3).
    A650GpuIo gpu_io = {};
    gpu_io.cookie = &ctx;
    gpu_io.read32 = gpu_io_read32;
    gpu_io.write32 = gpu_io_write32;
    gpu_io.barrier = gpu_io_barrier;
    gpu_io.delay_us = gpu_io_delay_us;

    A650GpuResult gpu_res;
    memset(&gpu_res, 0, sizeof(gpu_res));
    A650GpuBringup(&gpu_io, 3u, have_windows, &gpu_res);
    printf("enuma gpu: bringup cx=%u clocks=%u ahb=%u io_err=%d smmu_id0=0x%x\n",
           gpu_res.powered_cx, gpu_res.powered_clocks, gpu_res.enabled_ahb,
           gpu_res.io_error, gpu_res.id0);

    // 4. Normalize idle SMMU-500 S2CR(n) slots (0x000203ff -> 0x00020000) before GMU attach.
    uint32_t smmu_id0 = 0;
    unsigned normalized = 0;
    if (ctx.win[A650GpuWinSmmu].read32(A650_SMMU_ID0, &smmu_id0) == 0) {
        unsigned nsmr = A650GpuSmmuNumSmrs(smmu_id0);
        if (nsmr > A650_SMMU_MAX_SMR) nsmr = A650_SMMU_MAX_SMR;
        for (unsigned n = 0; n < nsmr; ++n) {
            uint32_t s2cr = 0;
            if (ctx.win[A650GpuWinSmmu].read32(A650_SMMU_S2CR(n), &s2cr) == 0 &&
                ((s2cr >> 16) & 3u) == 2u && s2cr != A650_SMMU_S2CR_IDLE_CLEAN) {
                if (ctx.win[A650GpuWinSmmu].write32(A650_SMMU_S2CR(n), A650_SMMU_S2CR_IDLE_CLEAN) == 0)
                    ++normalized;
            }
        }
    }
    printf("enuma gpu: smmu s2cr pre-clear normalized=%u\n", normalized);

    // 5. Enable GMU clocks (mode 6).
    A650GmuClocksResult clk_res;
    memset(&clk_res, 0, sizeof(clk_res));
    const int clk_rc = A650GmuClocksEnable(&gpu_io, &gpu_res, &clk_res);
    printf("enuma gpu: gmu clocks rc=%d step=%u failed=%d\n",
           clk_rc, clk_res.step, clk_res.failed);
    if (clk_rc != 0) {
        for (unsigned i = 0; i < A650GpuWindows; ++i) ctx.win[i].release();
        ctx.pdc.release();
        return;
    }

    // 6. Build clipped GMU firmware region table.
    AdrenoFirmwareRegion regions[16];
    size_t region_count = 0;
    const A650RegionsStatus reg_rc = A650GmuBuildRegions(
        g_a650_gmu_fw, sizeof(g_a650_gmu_fw), regions, 16, &region_count);
    printf("enuma gpu: gmu regions rc=%u count=%zu\n",
           static_cast<unsigned>(reg_rc), region_count);
    if (reg_rc != A650RegionsSuccess) {
        for (unsigned i = 0; i < A650GpuWindows; ++i) ctx.win[i].release();
        ctx.pdc.release();
        return;
    }

    // 7. Allocate GMU memory regions, map them in GMU SMMU bank 1 (SIDs 0x0005, 0x0405), and run A650GmuColdStart.
    DmaBuffer gmu_smmu_tables, icache, dummy, logbuf, hfibuf;
    if (!gmu_smmu_tables.alloc(0x10000u) || !icache.alloc(0x160000u) || !dummy.alloc(0x4000u) ||
        !logbuf.alloc(0x4000u) || !hfibuf.alloc(0x4000u)) {
        printf("enuma gpu: gmu dma buffer alloc failed\n");
        hfibuf.release(); logbuf.release(); dummy.release(); icache.release(); gmu_smmu_tables.release();
        for (unsigned i = 0; i < A650GpuWindows; ++i) ctx.win[i].release();
        ctx.pdc.release();
        return;
    }

    uint32_t gmu_cb1_off = 0u;
    {
        uint32_t gmu_id0 = 0, gmu_id2 = 0;
        if (ctx.win[A650GpuWinSmmu].read32(0x20u, &gmu_id0) != 0 ||
            ctx.win[A650GpuWinSmmu].read32(0x28u, &gmu_id2) != 0) {
            printf("enuma gpu: gmu smmu id read failed\n");
            hfibuf.release(); logbuf.release(); dummy.release(); icache.release(); gmu_smmu_tables.release();
            for (unsigned i = 0; i < A650GpuWindows; ++i) ctx.win[i].release();
            ctx.pdc.release();
            return;
        }
        static const unsigned kGmuAddrBits[6] = {32u, 36u, 40u, 42u, 44u, 48u};
        const unsigned ubs_code = gmu_id2 & 0xfu;
        const unsigned oas_code = (gmu_id2 >> 4) & 0xfu;
        const unsigned ubs = ubs_code < 6u ? kGmuAddrBits[ubs_code] : 36u;
        unsigned oas = oas_code < 6u ? kGmuAddrBits[oas_code] : 36u;
        if (oas > 40u) oas = 40u;
        const unsigned ias = ubs >= 39u ? 39u : ubs;

        const uint64_t kGmuIcacheIova = 0x00004000ULL;
        const uint64_t kGmuDummyIova  = 0x60000000ULL;
        const uint64_t kGmuLogIova    = 0x60010000ULL;
        const uint64_t kGmuHfiIova    = 0x60020000ULL;

        ArmSmmu4KConfig gmu_pt_cfg = {};
        gmu_pt_cfg.input_bits = ias;
        gmu_pt_cfg.output_bits = oas;
        gmu_pt_cfg.table_physical = gmu_smmu_tables.mem.iova;
        gmu_pt_cfg.leaf_budget = 1024u;

        const ArmSmmu4KRange gmu_ranges[4] = {
            {kGmuIcacheIova, icache.mem.iova, icache.mem.bytes,
             ArmSmmu4KRead | ArmSmmu4KWrite | ArmSmmu4KExecute | ArmSmmu4KPrivileged, 0u, 2u},
            {kGmuDummyIova, dummy.mem.iova, dummy.mem.bytes,
             ArmSmmu4KRead | ArmSmmu4KWrite, 0u, 2u},
            {kGmuLogIova, logbuf.mem.iova, logbuf.mem.bytes,
             ArmSmmu4KRead | ArmSmmu4KWrite, 0u, 2u},
            {kGmuHfiIova, hfibuf.mem.iova, hfibuf.mem.bytes,
             ArmSmmu4KRead | ArmSmmu4KWrite, 0u, 2u},
        };
        ArmSmmu4KResult gmu_pt_res = {};
        const ArmSmmu4KStatus gmu_pt_rc = ArmSmmu4KBuild(
            &gmu_pt_cfg, gmu_ranges, 4u,
            reinterpret_cast<uint64_t *>(const_cast<uint32_t *>(gmu_smmu_tables.mem.cpu)),
            gmu_smmu_tables.mem.bytes / 0x1000u, &gmu_pt_res);
        {
            uintptr_t tp = reinterpret_cast<uintptr_t>(const_cast<uint32_t *>(gmu_smmu_tables.mem.cpu));
            for (size_t off = 0; off < gmu_smmu_tables.mem.bytes; off += 64u) {
                __asm__ volatile("dc civac, %0" :: "r"(tp + off) : "memory");
            }
            __asm__ volatile("dsb sy; isb" ::: "memory");
        }

        ArmSmmu4KMmio gmu_smmu_mmio = {ctx.win[A650GpuWinSmmu].base, ctx.win[A650GpuWinSmmu].bytes};
        ArmSmmu4KIo gmu_smmu_io = {};
        const ArmSmmu4KStatus gmu_bind_rc = (gmu_pt_rc == ArmSmmu4KSuccess)
            ? ArmSmmu4KBindMmio(&gmu_smmu_mmio, &gmu_smmu_io)
            : gmu_pt_rc;

        ArmSmmu4KContextConfig gmu_cb_cfg = {};
        gmu_cb_cfg.lower = &gmu_pt_cfg;
        gmu_cb_cfg.lower_tables = &gmu_pt_res;
        gmu_cb_cfg.id0 = gmu_id0;
        gmu_cb_cfg.id2 = gmu_id2;
        gmu_cb_cfg.asid = 2u;
        gmu_cb_cfg.coherent_walk = 0u;

        ArmSmmu4KProgramResult gmu_prog_res = {};
        const ArmSmmu4KStatus gmu_prog_rc = (gmu_bind_rc == ArmSmmu4KSuccess)
            ? ArmSmmu4KProgramDisabledContext(&gmu_smmu_io, 1u, &gmu_cb_cfg, 1000u, &gmu_prog_res)
            : gmu_bind_rc;
        gmu_cb1_off = gmu_prog_res.context_offset;

        unsigned gmu_slots[2] = {0u, 1u};
        unsigned gmu_found = 0u;
        unsigned nsmr = A650GpuSmmuNumSmrs(gmu_id0);
        if (nsmr > A650_SMMU_MAX_SMR) nsmr = A650_SMMU_MAX_SMR;
        for (unsigned n = 0u; n < nsmr && gmu_found < 2u; ++n) {
            uint32_t smr = 0u, s2cr = 0u;
            if (ctx.win[A650GpuWinSmmu].read32(0x800u + n * 4u, &smr) == 0 &&
                ctx.win[A650GpuWinSmmu].read32(A650_SMMU_S2CR(n), &s2cr) == 0 &&
                (smr & (1u << 31)) == 0u && ((s2cr >> 16) & 3u) == 2u) {
                gmu_slots[gmu_found++] = n;
            }
        }

        ArmSmmu4KStreamState gmu_stream_state = {};
        ArmSmmu4KStreamResult gmu_stream_res = {};
        const ArmSmmu4KStream gmu_streams[2] = {
            {gmu_slots[0], 0x0005u},
            {gmu_slots[1], 0x0405u},
        };
        const ArmSmmu4KStatus gmu_attach_rc = (gmu_prog_rc == ArmSmmu4KSuccess)
            ? ArmSmmu4KAttachStreams(&gmu_smmu_io, &gmu_stream_state, gmu_streams, 2u, 1u, &gmu_cb_cfg, &gmu_stream_res)
            : gmu_prog_rc;

        if (gmu_attach_rc != ArmSmmu4KSuccess) {
            elish_gpu_diag[0] = 4u;
            elish_gpu_diag[1] = static_cast<uint32_t>(gmu_attach_rc);
            elish_gpu_diag[2] = (static_cast<uint32_t>(gmu_pt_rc) << 12) |
                                (static_cast<uint32_t>(gmu_bind_rc) << 8) |
                                (static_cast<uint32_t>(gmu_prog_rc) << 4) |
                                static_cast<uint32_t>(gmu_attach_rc);
            if (gmu_prog_rc != ArmSmmu4KSuccess) {
                hfibuf.release(); logbuf.release(); dummy.release(); icache.release(); gmu_smmu_tables.release();
            }
            for (unsigned i = 0; i < A650GpuWindows; ++i) ctx.win[i].release();
            ctx.pdc.release();
            return;
        }

        icache.mem.iova = static_cast<uint32_t>(kGmuIcacheIova);
        dummy.mem.iova  = static_cast<uint32_t>(kGmuDummyIova);
        logbuf.mem.iova = static_cast<uint32_t>(kGmuLogIova);
        hfibuf.mem.iova = static_cast<uint32_t>(kGmuHfiIova);
    }

    A650GmuDevice gmu_dev;
    memset(&gmu_dev, 0, sizeof(gmu_dev));
    gmu_dev.io.cookie = &ctx;
    gmu_dev.io.bytes[A650GmuCore] = A650_GMU_CORE_BYTES;
    gmu_dev.io.bytes[A650GmuRscc] = A650_GMU_RSCC_BYTES;
    gmu_dev.io.bytes[A650GmuPdc]  = A650_GMU_PDC_BYTES;
    gmu_dev.io.read32 = gmu_io_read32;
    gmu_dev.io.write32 = gmu_io_write32;
    gmu_dev.io.barrier = gpu_io_barrier;
    gmu_dev.services.cookie = nullptr;
    gmu_dev.services.now_us = gmu_now_us;
    gmu_dev.services.wait_us = gmu_wait_us;

    A650GmuConfig gmu_cfg;
    memset(&gmu_cfg, 0, sizeof(gmu_cfg));
    gmu_cfg.chip_id = A650_GMU_CHIP_ID;
    gmu_cfg.firmware = g_a650_gmu_fw;
    gmu_cfg.firmware_bytes = sizeof(g_a650_gmu_fw);
    gmu_cfg.icache = icache.mem;
    gmu_cfg.dummy = dummy.mem;
    gmu_cfg.log = logbuf.mem;
    gmu_cfg.hfi = hfibuf.mem;
    gmu_cfg.poll_budget = 500u;

    A650GmuStartupLimits limits = {500u, 100u, 50000ULL, 200000ULL};
    A650GmuStartupResult cold_res;
    memset(&cold_res, 0, sizeof(cold_res));
    const A650GmuStatus cold_rc = A650GmuColdStart(
        &gmu_dev, &gmu_cfg, &startup_cfg, &limits, &cold_res);
    uint32_t gfsr = 0u, gfsynr1 = 0u, cb1_fsr = 0u, cb1_far_lo = 0u;
    if (cold_rc != A650GmuSuccess) {
        ctx.win[A650GpuWinSmmu].read32(0x48u, &gfsr);
        ctx.win[A650GpuWinSmmu].read32(0x54u, &gfsynr1);
        if (gmu_cb1_off != 0u && gmu_cb1_off + 0x64u <= ctx.win[A650GpuWinSmmu].bytes) {
            ctx.win[A650GpuWinSmmu].read32(gmu_cb1_off + 0x58u, &cb1_fsr);
            ctx.win[A650GpuWinSmmu].read32(gmu_cb1_off + 0x60u, &cb1_far_lo);
        }
    }
    const uint32_t cb1_fault = cb1_fsr & 0xC00001FEu;
    const uint32_t g_fault = gfsr & 0x800003FFu;
    elish_gpu_diag[0] = 5u;
    if (cold_rc == A650GmuSuccess) {
        elish_gpu_diag[1] = 0u;
        elish_gpu_diag[2] = cb1_fault ? cb1_fault : (g_fault ? g_fault : cold_res.load.firmware_init_result);
        elish_gpu_diag[3] = cold_res.load.phase;
        elish_gpu_diag[4] = cb1_fault ? cb1_far_lo : (g_fault ? gfsynr1 : cold_res.load.ao_fault_status);
    } else {
        // Failure: pack a wider snapshot (banner prints rc/gx/fn/pub as hex).
        //  rc  = status | cb1 fault<<8 | gfsr fault<<9 | cm3 fault<<16 | ao fault<<24
        //  gx  = first dword the GMU wrote to its log buffer (0 = CM3 never ran / wrote nothing)
        //  fn  = nonzero dword count: log buffer <<16 | dummy page
        //  pub = 0x80000000 | CM3_SYSRESET<<16 | FW_INIT_RESULT low 16 (read after the failure reset)
        uint32_t log_nz = 0u, dummy_nz = 0u, log_first = 0u;
        for (size_t i = 0; i < logbuf.mem.bytes / 4u; ++i) {
            const uint32_t w = logbuf.mem.cpu[i];
            if (w) { if (!log_nz) log_first = w; ++log_nz; }
        }
        for (size_t i = 0; i < dummy.mem.bytes / 4u; ++i)
            if (dummy.mem.cpu[i]) ++dummy_nz;
        uint32_t sysreset = 0u, init_res = 0u;
        ctx.win[A650GpuWinGmu].read32(0x5000u * 4u, &sysreset);
        ctx.win[A650GpuWinGmu].read32(0x501cu * 4u, &init_res);
        elish_gpu_diag[1] = (static_cast<uint32_t>(cold_rc) & 0xffu) |
                            (cb1_fault ? 0x100u : 0u) | (g_fault ? 0x200u : 0u) |
                            ((cold_res.load.cm3_fault_status & 0xffu) << 16) |
                            ((cold_res.load.ao_fault_status & 0xffu) << 24);
        elish_gpu_diag[2] = log_first;
        elish_gpu_diag[3] = cold_res.load.phase;
        elish_gpu_diag[4] = ((log_nz & 0xffffu) << 16) | (dummy_nz & 0xffffu);
        elish_gpu_diag[5] = 0x80000000u | ((sysreset & 0xffu) << 16) | (init_res & 0xffffu);
    }
    printf("enuma gpu: cold start rc=%u phase=%u fw_ver=0x%x hfi_st=0x%x proto=%u\n",
           static_cast<unsigned>(cold_rc), cold_res.load.phase,
           cold_res.load.firmware_version, cold_res.load.hfi_status,
           static_cast<unsigned>(cold_res.protocol_status));

    if (cold_rc == A650GmuSuccess) {
        A650GmuGxResult gx_res;
        memset(&gx_res, 0, sizeof(gx_res));
        const A650GmuStatus gx_rc = A650GmuPowerGx(&gmu_dev, 1u, &gx_res);
        printf("enuma gpu: power gx rc=%u gx_on=%u before=0x%x after=0x%x\n",
               static_cast<unsigned>(gx_rc), gx_res.gx_on,
               gx_res.gx_before, gx_res.gx_after);

        elish_gpu_diag[0] = 6u;
        elish_gpu_diag[1] = static_cast<uint32_t>(gx_rc);
        elish_gpu_diag[2] = gx_res.gx_on;
        elish_gpu_diag[3] = gx_res.gx_after;
        if (gx_rc == A650GmuSuccess && gx_res.gx_on == 1u &&
            (have_windows & (1u << A650GpuWinGpu)) != 0u) {
            static MmioWindow g_gpu_win;
            static MmioWindow g_smmu_win;
            static NativeAdrenoRing g_ring;
            static NativeAdrenoCpInit g_cp_init;
            static NativeAdrenoIrq g_irq;
            static NativeAdrenoSubmit g_submit;
            static NativeAdrenoTimer g_timer;
            static NativeAdrenoRingClock g_clock;
            static NativeAdrenoAbiDeviceInfo g_dev_info;

            g_gpu_win = ctx.win[A650GpuWinGpu];
            g_smmu_win = ctx.win[A650GpuWinSmmu];
            ctx.win[A650GpuWinGpu] = MmioWindow{};
            ctx.win[A650GpuWinSmmu] = MmioWindow{};

            uint32_t id0 = 0, id2 = 0;
            if (g_smmu_win.read32(0x20u, &id0) != 0 || g_smmu_win.read32(0x28u, &id2) != 0) {
                printf("enuma gpu: smmu id read failed\n");
            } else {
                static const unsigned kAddrBits[6] = {32u, 36u, 40u, 42u, 44u, 48u};
                const unsigned oas_code = (id2 >> 4) & 0xfu;
                unsigned oas = oas_code < 6u ? kAddrBits[oas_code] : 36u;
                if (oas > 40u) oas = 40u;

                unsigned free_slots[2] = {0u, 1u};
                unsigned found_slots = 0u;
                unsigned nsmr = A650GpuSmmuNumSmrs(id0);
                if (nsmr > A650_SMMU_MAX_SMR) nsmr = A650_SMMU_MAX_SMR;
                for (unsigned n = 0u; n < nsmr && found_slots < 2u; ++n) {
                    uint32_t smr = 0u, s2cr = 0u;
                    if (g_smmu_win.read32(0x800u + n * 4u, &smr) == 0 &&
                        g_smmu_win.read32(A650_SMMU_S2CR(n), &s2cr) == 0 &&
                        (smr & (1u << 31)) == 0u && ((s2cr >> 16) & 3u) == 2u) {
                        free_slots[found_slots++] = n;
                    }
                }

                NativeAdrenoGmuContextReport gpu_ctx_rep = {};
                const IOReturn ctx_rc = NativeAdrenoGpuContextBringup(
                    g_smmu_win.base, g_smmu_win.bytes, 0u, 1u,
                    free_slots[0], 0x0000u, free_slots[1], 0x0401u,
                    nullptr, &gpu_ctx_rep);
                NativeAdrenoGpuContext *gpu_ctx = NativeAdrenoGpuContextObject();
                NativeAdrenoVm *vm = NativeAdrenoGpuContextVm();
                const unsigned ias = NativeAdrenoGpuContextInputBits();

                elish_gpu_diag[0] = 7u;
                elish_gpu_diag[1] = static_cast<uint32_t>(ctx_rc);
                elish_gpu_diag[2] = ias;
                elish_gpu_diag[3] = oas;
                const size_t sqe_payload_bytes =
                    sizeof(g_a650_sqe_fw) > 4u ? (sizeof(g_a650_sqe_fw) - 4u) : 0u;
                if (ctx_rc != kIOReturnSuccess || !gpu_ctx || !vm || !ias || !sqe_payload_bytes ||
                    sqe_payload_bytes > gpu_ctx->buffer(0).bytes()) {
                    printf("enuma gpu: gpu context bringup failed rc=0x%x ias=%u\n",
                           static_cast<unsigned>(ctx_rc), ias);
                } else {
                    memcpy(gpu_ctx->buffer(0).mapping(), g_a650_sqe_fw + 4u, sqe_payload_bytes);
                    {
                        uintptr_t sp = reinterpret_cast<uintptr_t>(gpu_ctx->buffer(0).mapping());
                        for (size_t off = 0; off < sqe_payload_bytes; off += 64u) {
                            __asm__ volatile("dc civac, %0" :: "r"(sp + off) : "memory");
                        }
                        __asm__ volatile("dsb sy; isb" ::: "memory");
                    }

                    const NativeAdrenoRingIo ring_io = {
                        .cookie = &g_gpu_win,
                        .write32 = [](void *c, uint32_t reg, uint32_t v) -> int {
                            return static_cast<MmioWindow *>(c)->write32(static_cast<size_t>(reg) * 4u, v);
                        },
                        .read32 = [](void *c, uint32_t reg, uint32_t *v) -> int {
                            return static_cast<MmioWindow *>(c)->read32(static_cast<size_t>(reg) * 4u, v);
                        },
                        .barrier = [](void *) -> int {
                            __asm__ volatile("dsb sy" ::: "memory");
                            return 0;
                        },
                        .fence_cookie = nullptr,
                        .fence_status = nullptr,
                    };
                    const NativeAdrenoRingCache ring_cache = {
                        .cookie = nullptr,
                        .publish = [](void *, const volatile uint32_t *ptr, size_t bytes) -> int {
                            uintptr_t p = reinterpret_cast<uintptr_t>(const_cast<const uint32_t *>(ptr)) & ~uintptr_t(63u);
                            uintptr_t end = reinterpret_cast<uintptr_t>(const_cast<const uint32_t *>(ptr)) + bytes;
                            for (; p < end; p += 64u) {
                                __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
                            }
                            __asm__ volatile("dsb sy" ::: "memory");
                            return 0;
                        },
                        .acquire = [](void *, volatile uint32_t *ptr, size_t bytes) -> int {
                            uintptr_t p = reinterpret_cast<uintptr_t>(const_cast<uint32_t *>(ptr)) & ~uintptr_t(63u);
                            uintptr_t end = reinterpret_cast<uintptr_t>(const_cast<uint32_t *>(ptr)) + bytes;
                            for (; p < end; p += 64u) {
                                __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
                            }
                            __asm__ volatile("dsb sy" ::: "memory");
                            return 0;
                        },
                    };
                    g_clock = {
                        .cookie = nullptr,
                        .now_us = [](void *) -> uint64_t {
                            uint64_t ticks = 0, ns = 0;
                            clock_get_uptime(&ticks);
                            absolutetime_to_nanoseconds(ticks, &ns);
                            return ns / 1000ULL;
                        },
                        .idle = [](void *) -> int {
                            IODelay(100u);
                            return 0;
                        },
                    };

                    uint32_t irq_mask = 0u;
                    IOReturn rc = g_irq.attach(&ring_io);
                    if (rc == kIOReturnSuccess) rc = g_irq.programMask(&irq_mask);
                    if (rc == kIOReturnSuccess) {
                        rc = g_ring.attach(&ring_io, &ring_cache,
                                           gpu_ctx->buffer(1).mapping(), gpu_ctx->buffer(1).bytes(), GpuRingIova,
                                           gpu_ctx->buffer(2).mapping(), gpu_ctx->buffer(2).bytes(), GpuMemptrsIova);
                    }
                    uint32_t init_fence = 0u;
                    if (rc == kIOReturnSuccess) {
                        (void)ring_io.write32(ring_io.cookie, A650_CP_SQE_INSTR_BASE,
                                              static_cast<uint32_t>(GpuSqeIova));
                        (void)ring_io.write32(ring_io.cookie, A650_CP_SQE_INSTR_BASE + 1u,
                                              static_cast<uint32_t>(GpuSqeIova >> 32));
                        (void)ring_io.write32(ring_io.cookie, A650_CP_SQE_CNTL, 1u);
                        const NativeAdrenoCpInitConfig cp_cfg = {
                            .sqe_iova = GpuSqeIova,
                            .pwrup_reglist_iova = 0u,
                            .sqe_base_programmed = true,
                        };
                        rc = g_cp_init.run(&ring_io, &g_ring, &cp_cfg, &init_fence, true);
                    }
                    if (rc == kIOReturnSuccess) {
                        elish_gpu_diag[0] = 8u;
                        elish_gpu_diag[1] = 0u;
                        elish_gpu_diag[4] = init_fence;
                        uint32_t observed = 0u;
                        const NativeAdrenoRingFence wrc =
                            g_ring.wait(init_fence, &g_clock, 500000u, &observed);
                        elish_gpu_diag[2] = static_cast<uint32_t>(wrc);
                        elish_gpu_diag[4] = observed;
                        if (wrc != NativeAdrenoRingFenceComplete) {
                            rc = kIOReturnTimeout;
                        }
                    } else {
                        elish_gpu_diag[0] = 8u;
                        elish_gpu_diag[1] = static_cast<uint32_t>(rc);
                    }
                    if (rc == kIOReturnSuccess) {
                        elish_gpu_diag[0] = 9u;
                        elish_gpu_diag[1] = 0u;
                        rc = g_submit.attach(vm, &g_ring);
                    }
                    if (rc == kIOReturnSuccess) {
                        const NativeAdrenoTimeIo time_io = {
                            .cookie = &g_gpu_win,
                            .read32 = [](void *c, uint32_t reg, uint32_t *v) -> int {
                                return static_cast<MmioWindow *>(c)->read32(static_cast<size_t>(reg) * 4u, v);
                            },
                        };
                        rc = g_timer.attach(&time_io, NativeAdrenoTimeCp);
                    }
                    if (rc == kIOReturnSuccess) {
                        g_dev_info = {};
                        g_dev_info.chip_id = 0x06050002u;
                        g_dev_info.gmem_bytes = 3u * 1024u * 1024u;
                        g_dev_info.gmem_base = 0x01000000ULL;
                        g_dev_info.uche_trap_base = 0x0000010000000000ULL;
                        g_dev_info.va_start = GpuClientVaStart;
                        g_dev_info.va_size = (1ULL << ias) - GpuClientVaStart;
                        g_dev_info.highest_bank_bit = 16u;
                        g_dev_info.ubwc_swizzle = 0x6u;
                        g_dev_info.macrotile_mode = 1u;
                        g_dev_info.ubwc_version = 3u;
                        g_dev_info.flags = NativeAdrenoDeviceClientIova;
                        rc = native_adreno_publish(vm, &g_submit, &g_ring, &g_clock,
                                                   &g_timer, &g_dev_info, ias, oas);
                        elish_gpu_diag[0] = 10u;
                        elish_gpu_diag[1] = static_cast<uint32_t>(rc);
                        if (rc == kIOReturnSuccess) {
                            elish_gpu_diag[5] = 1u;
                        }
                    }
                    printf("enuma gpu: native_adreno_publish rc=0x%x fence=%u ias=%u oas=%u\n",
                           static_cast<unsigned>(rc), init_fence, ias, oas);
                }
            }
        }
    }

    if (cold_rc != A650GmuSuccess) {
        hfibuf.release();
        logbuf.release();
        dummy.release();
        icache.release();
    }
    for (unsigned i = 0; i < A650GpuWindows; ++i) ctx.win[i].release();
    ctx.pdc.release();
}

}  // namespace

extern "C" void elish_gpu_accelerator_publish(void);

extern "C" void elish_gpu_start(void) {
    unsigned mode = 0;
    if (!PE_parse_boot_argn("enuma-gpu", &mode, sizeof(mode)) || mode < 1u)
        return;
    elish_gpu_accelerator_publish();
    thread_t th = nullptr;
    if (kernel_thread_start(gpu_stage1_thread, nullptr, &th) == KERN_SUCCESS && th) {
        thread_deallocate(th);
    } else {
        printf("enuma gpu: failed to start stage1 thread\n");
    }
}
