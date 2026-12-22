// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real QCA6390 PCIe Wi-Fi driver entry for enuma (Xiaomi Pad 5 Pro 5G, SM8250-AC).
// Connects SM8250 PCIe0 (cmd-db/RSC/GCC/TLMM/QMP-PHY/SMMU/RC) + Qca6390Wifi (BHI/MHI/QRTR/QMI/CE/HTC/WMI) to XNU IOKit.
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/thread.h>
#include <stdint.h>
#include <string.h>

extern "C" {
#include "Sm8250Pcie.h"
#include "Qca6390Wifi.h"
}

#define ELISH_WIFI_BAR0_MAP_SIZE  0x00100000ULL
#define ELISH_WIFI_MSA_ALLOC_SIZE 0x00100000u

extern "C" {
// [0]=stage (1=mmio,2=smmu,3=pcie_init,4=ep_enum,5=bar0_msi,6=mhi_init,7=mhi_m0,8=ipcr_ce_qmi_ready)
// [1]=last_rc, [2]=ep_vendor_device, [3]=ep_bar0_size,
// [4]=mhi_ver, [5]=exec_env, [6]=mhi_state, [7]=ready_flag
volatile uint32_t elish_wifi_diag[8] = {};
}

namespace {

struct PcieMmioWindows {
    IOMemoryMap *parf_map;
    IOMemoryMap *phy_map;
    IOMemoryMap *dm_core_map;
    IOMemoryMap *elbi_map;
    IOMemoryMap *iatu_map;
    IOMemoryMap *conf_map;
    IOMemoryMap *mem_map;
    IOMemoryMap *gcc_map;
    IOMemoryMap *smmu_map;
    IOMemoryMap *tlmm_west_map;
    IOMemoryMap *tlmm_south_map;
    IOMemoryMap *tlmm_north_map;
    IOMemoryMap *rsc_map;
    IOMemoryMap *cmd_db_map;

    volatile uint32_t *parf;
    volatile uint32_t *phy;
    volatile uint32_t *dm_core;
    volatile uint32_t *elbi;
    volatile uint32_t *iatu;
    volatile uint32_t *conf;
    volatile uint32_t *mem;
    volatile uint32_t *gcc;
    volatile uint32_t *smmu;
    volatile uint32_t *tlmm_west;
    volatile uint32_t *tlmm_south;
    volatile uint32_t *tlmm_north;
    volatile uint32_t *rsc;
    const uint8_t *cmd_db;
};

static PcieMmioWindows g_win = {};
static struct sm8250_pcie g_pcie = {};
static struct qca6390_wifi g_wifi = {};
static struct qca6390_dma_buf g_msa_buf = {};

static IOMemoryMap *map_phys_window(uint64_t phys, uint64_t size, volatile uint32_t **out_ptr)
{
    IOMemoryDescriptor *desc = IOMemoryDescriptor::withPhysicalAddress(
        static_cast<IOPhysicalAddress>(phys), static_cast<IOByteCount>(size), kIODirectionInOut);
    if (!desc) return nullptr;
    IOMemoryMap *map = desc->map(kIOMapInhibitCache);
    desc->release();
    if (!map) return nullptr;
    *out_ptr = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
    return map;
}

static void unmap_all_windows(void)
{
    if (g_win.cmd_db_map)     { g_win.cmd_db_map->release();     g_win.cmd_db_map = nullptr; }
    if (g_win.rsc_map)        { g_win.rsc_map->release();        g_win.rsc_map = nullptr; }
    if (g_win.tlmm_north_map) { g_win.tlmm_north_map->release(); g_win.tlmm_north_map = nullptr; }
    if (g_win.tlmm_south_map) { g_win.tlmm_south_map->release(); g_win.tlmm_south_map = nullptr; }
    if (g_win.tlmm_west_map)  { g_win.tlmm_west_map->release();  g_win.tlmm_west_map = nullptr; }
    if (g_win.smmu_map)       { g_win.smmu_map->release();       g_win.smmu_map = nullptr; }
    if (g_win.gcc_map)        { g_win.gcc_map->release();        g_win.gcc_map = nullptr; }
    if (g_win.mem_map)        { g_win.mem_map->release();        g_win.mem_map = nullptr; }
    if (g_win.conf_map)       { g_win.conf_map->release();       g_win.conf_map = nullptr; }
    if (g_win.iatu_map)       { g_win.iatu_map->release();       g_win.iatu_map = nullptr; }
    if (g_win.elbi_map)       { g_win.elbi_map->release();       g_win.elbi_map = nullptr; }
    if (g_win.dm_core_map)    { g_win.dm_core_map->release();    g_win.dm_core_map = nullptr; }
    if (g_win.phy_map)        { g_win.phy_map->release();        g_win.phy_map = nullptr; }
    if (g_win.parf_map)       { g_win.parf_map->release();       g_win.parf_map = nullptr; }
}

static volatile uint32_t *space_base(enum sm8250_pcie_space space)
{
    switch (space) {
    case SM8250_PCIE_SPACE_PARF:       return g_win.parf;
    case SM8250_PCIE_SPACE_PHY:        return g_win.phy;
    case SM8250_PCIE_SPACE_DM_CORE:    return g_win.dm_core;
    case SM8250_PCIE_SPACE_ELBI:       return g_win.elbi;
    case SM8250_PCIE_SPACE_IATU:       return g_win.iatu;
    case SM8250_PCIE_SPACE_CONF:       return g_win.conf;
    case SM8250_PCIE_SPACE_GCC:        return g_win.gcc;
    case SM8250_PCIE_SPACE_SMMU:       return g_win.smmu;
    case SM8250_PCIE_SPACE_TLMM_WEST:  return g_win.tlmm_west;
    case SM8250_PCIE_SPACE_TLMM_SOUTH: return g_win.tlmm_south;
    case SM8250_PCIE_SPACE_TLMM_NORTH: return g_win.tlmm_north;
    case SM8250_PCIE_SPACE_RSC:        return g_win.rsc;
    default:                           return nullptr;
    }
}

static uint32_t pcie_mmio_rd32(void *, enum sm8250_pcie_space space, uint32_t off)
{
    volatile uint32_t *base = space_base(space);
    if (!base) return 0xFFFFFFFFu;
    return base[off / 4u];
}

static void pcie_mmio_wr32(void *, enum sm8250_pcie_space space, uint32_t off, uint32_t val)
{
    volatile uint32_t *base = space_base(space);
    if (!base) return;
    base[off / 4u] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static int pcie_gpio_set(void *, unsigned gpio, int level)
{
    // Verified against pinctrl-sm8250.c: gpio20 (WLAN_EN), gpio79 (PERST#), gpio80 (CLKREQ) are in NORTH tile.
    if (gpio == SM8250_PCIE0_GPIO_CLKREQ) {
        return sm8250_pcie_tlmm_config_gpio(&g_pcie, SM8250_PCIE_SPACE_TLMM_NORTH,
                                            gpio, 1u /* pci_e0 */, SM8250_TLMM_CFG_PULL_UP, 0, 0);
    }
    return sm8250_pcie_tlmm_config_gpio(&g_pcie, SM8250_PCIE_SPACE_TLMM_NORTH,
                                        gpio, 0u, SM8250_TLMM_CFG_PULL_DOWN, 1, level);
}

static int pcie_clock_enable(void *, int enable)
{
    return sm8250_pcie_gcc_power_and_clocks(&g_pcie, enable);
}

static int pcie_regulator_enable(void *, int enable)
{
    if (!g_win.cmd_db || !g_win.rsc) return 0;
    return sm8250_wlan_power_rails_enable(&g_pcie, g_win.cmd_db, SM8250_CMD_DB_SIZE, enable);
}

static void pcie_delay_us(void *, unsigned us)
{
    IODelay(us);
}

static uint32_t qca_bar0_rd32(void *, uint32_t off)
{
    if (!g_win.mem || off >= ELISH_WIFI_BAR0_MAP_SIZE) return 0xFFFFFFFFu;
    return g_win.mem[off / 4u];
}

static void qca_bar0_wr32(void *, uint32_t off, uint32_t val)
{
    if (!g_win.mem || off >= ELISH_WIFI_BAR0_MAP_SIZE) return;
    g_win.mem[off / 4u] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void dma_cache_clean_inval(void *addr, size_t size)
{
    uintptr_t cur = reinterpret_cast<uintptr_t>(addr) & ~uintptr_t(63u);
    uintptr_t end = reinterpret_cast<uintptr_t>(addr) + size;
    while (cur < end) {
        __asm__ volatile("dc civac, %0" :: "r"(cur) : "memory");
        cur += 64u;
    }
    __asm__ volatile("dsb sy; isb" ::: "memory");
}

static int qca_dma_alloc(void *, size_t size, struct qca6390_dma_buf *out)
{
    if (!out || size == 0u) return QCA6390_ERR_PARAM;
    IOBufferMemoryDescriptor *bmd = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous,
        static_cast<mach_vm_size_t>(size), 0x00000000FFFFFFFFULL);
    if (!bmd) return QCA6390_ERR_NOMEM;
    if (bmd->prepare() != kIOReturnSuccess) {
        bmd->release();
        return QCA6390_ERR_NOMEM;
    }
    IOMemoryMap *map = bmd->createMappingInTask(kernel_task, 0, kIOMapAnywhere | kIOMapInhibitCache);
    if (!map) {
        bmd->complete();
        bmd->release();
        return QCA6390_ERR_NOMEM;
    }
    IOByteCount seg_len = 0;
    IOPhysicalAddress phys = bmd->getPhysicalSegment(0, &seg_len);
    if (!phys || seg_len < size) {
        map->release();
        bmd->complete();
        bmd->release();
        return QCA6390_ERR_NOMEM;
    }
    void *cpu = reinterpret_cast<void *>(map->getVirtualAddress());
    memset(cpu, 0, size);
    dma_cache_clean_inval(cpu, size);

    out->cpu = cpu;
    out->iova = static_cast<uint64_t>(phys);
    out->size = size;
    out->handle = bmd;
    out->map_handle = map;
    return QCA6390_OK;
}

static void qca_dma_free(void *, struct qca6390_dma_buf *buf)
{
    if (!buf) return;
    if (buf->map_handle) {
        static_cast<IOMemoryMap *>(buf->map_handle)->release();
    }
    if (buf->handle) {
        IOBufferMemoryDescriptor *bmd = static_cast<IOBufferMemoryDescriptor *>(buf->handle);
        bmd->complete();
        bmd->release();
    }
    memset(buf, 0, sizeof(*buf));
}

static void qca_delay_ms(void *, unsigned ms)
{
    IOSleep(ms);
}

static void wifi_worker(void *, wait_result_t)
{
    elish_wifi_diag[0] = 1u;
    g_win.parf_map       = map_phys_window(SM8250_PCIE0_PARF_PHYS, SM8250_PCIE0_PARF_SIZE, &g_win.parf);
    g_win.phy_map        = map_phys_window(SM8250_PCIE0_PHY_PHYS, SM8250_PCIE0_PHY_SIZE, &g_win.phy);
    g_win.dm_core_map    = map_phys_window(SM8250_PCIE0_DM_CORE_PHYS, SM8250_PCIE0_DM_CORE_SIZE, &g_win.dm_core);
    g_win.elbi_map       = map_phys_window(SM8250_PCIE0_ELBI_PHYS, SM8250_PCIE0_ELBI_SIZE, &g_win.elbi);
    g_win.iatu_map       = map_phys_window(SM8250_PCIE0_IATU_PHYS, SM8250_PCIE0_IATU_SIZE, &g_win.iatu);
    g_win.conf_map       = map_phys_window(SM8250_PCIE0_CONF_PHYS, SM8250_PCIE0_CONF_SIZE, &g_win.conf);
    g_win.mem_map        = map_phys_window(SM8250_PCIE0_MEM_PHYS, ELISH_WIFI_BAR0_MAP_SIZE, &g_win.mem);
    g_win.gcc_map        = map_phys_window(SM8250_GCC_PHYS, SM8250_GCC_SIZE, &g_win.gcc);
    g_win.smmu_map       = map_phys_window(SM8250_APPS_SMMU_PHYS, SM8250_APPS_SMMU_GR0_SIZE, &g_win.smmu);
    g_win.tlmm_west_map  = map_phys_window(SM8250_TLMM_WEST_PHYS, SM8250_TLMM_TILE_SIZE, &g_win.tlmm_west);
    g_win.tlmm_south_map = map_phys_window(SM8250_TLMM_SOUTH_PHYS, SM8250_TLMM_TILE_SIZE, &g_win.tlmm_south);
    g_win.tlmm_north_map = map_phys_window(SM8250_TLMM_NORTH_PHYS, SM8250_TLMM_TILE_SIZE, &g_win.tlmm_north);
    g_win.rsc_map        = map_phys_window(SM8250_APPS_RSC_DRV2_PHYS, SM8250_APPS_RSC_DRV2_SIZE, &g_win.rsc);
    volatile uint32_t *cmd_db_ptr = nullptr;
    g_win.cmd_db_map     = map_phys_window(SM8250_CMD_DB_PHYS, SM8250_CMD_DB_SIZE, &cmd_db_ptr);
    g_win.cmd_db         = reinterpret_cast<const uint8_t *>(cmd_db_ptr);

    if (!g_win.parf || !g_win.phy || !g_win.dm_core || !g_win.elbi || !g_win.iatu ||
        !g_win.conf || !g_win.mem || !g_win.gcc || !g_win.smmu || !g_win.tlmm_north) {
        elish_wifi_diag[1] = static_cast<uint32_t>(SM8250_PCIE_ERR_IO);
        IOLog("enuma wifi: MMIO map failed\n");
        unmap_all_windows();
        return;
    }

    static const struct sm8250_pcie_ops pcie_ops = {
        nullptr, pcie_mmio_rd32, pcie_mmio_wr32,
        pcie_gpio_set, pcie_clock_enable, pcie_regulator_enable, pcie_delay_us,
    };

    elish_wifi_diag[0] = 2u;
    g_pcie.ops = &pcie_ops;
    int rc = sm8250_pcie_smmu_attach_rc_and_ep(&g_pcie, SM8250_PCIE0_SMMU_SID_RC,
                                               SM8250_PCIE0_SMMU_SID_EP, 0u, 1);
    elish_wifi_diag[1] = static_cast<uint32_t>(rc);
    if (rc != SM8250_PCIE_OK) {
        IOLog("enuma wifi: SMMU RC/EP attach failed rc=%d\n", rc);
        return;
    }

    elish_wifi_diag[0] = 3u;
    rc = sm8250_pcie_init(&g_pcie, &pcie_ops);
    elish_wifi_diag[1] = static_cast<uint32_t>(rc);
    if (rc != SM8250_PCIE_OK) {
        IOLog("enuma wifi: sm8250_pcie_init failed rc=%d\n", rc);
        return;
    }

    elish_wifi_diag[0] = 4u;
    rc = sm8250_pcie_enumerate_ep(&g_pcie, QCA6390_DEFAULT_BDF,
                                  QCA6390_PCI_VENDOR_ID, QCA6390_PCI_DEVICE_ID);
    elish_wifi_diag[1] = static_cast<uint32_t>(rc);
    elish_wifi_diag[2] = g_pcie.ep_vendor_device;
    if (rc != SM8250_PCIE_OK) {
        IOLog("enuma wifi: EP enumerate failed rc=%d id=0x%08x\n", rc, g_pcie.ep_vendor_device);
        return;
    }

    elish_wifi_diag[0] = 5u;
    rc = sm8250_pcie_enable_ep_bar0_and_msi(&g_pcie, QCA6390_DEFAULT_BDF,
                                            SM8250_PCIE0_MEM_PHYS,
                                            SM8250_PCIE0_MSI_DOORBELL_PHYS,
                                            SM8250_PCIE0_MSI_SPI_BASE);
    elish_wifi_diag[1] = static_cast<uint32_t>(rc);
    elish_wifi_diag[3] = g_pcie.ep_bar0_size;
    if (rc != SM8250_PCIE_OK) {
        IOLog("enuma wifi: BAR0/MSI config failed rc=%d\n", rc);
        return;
    }

    static const struct qca6390_bus_ops wifi_ops = {
        nullptr, qca_bar0_rd32, qca_bar0_wr32, qca_dma_alloc, qca_dma_free, qca_delay_ms,
    };

    elish_wifi_diag[0] = 6u;
    rc = qca6390_wifi_init(&g_wifi, &wifi_ops, QCA6390_DEFAULT_MHI_BASE);
    elish_wifi_diag[1] = static_cast<uint32_t>(rc);
    elish_wifi_diag[4] = g_wifi.mhi_ver;
    elish_wifi_diag[5] = static_cast<uint32_t>(g_wifi.exec_env);
    if (rc != QCA6390_OK) {
        IOLog("enuma wifi: qca6390_wifi_init failed rc=%d\n", rc);
        return;
    }

    elish_wifi_diag[0] = 7u;
    rc = qca6390_mhi_power_up(&g_wifi);
    elish_wifi_diag[1] = static_cast<uint32_t>(rc);
    elish_wifi_diag[6] = static_cast<uint32_t>(g_wifi.mhi_state);
    if (rc != QCA6390_OK) {
        IOLog("enuma wifi: qca6390_mhi_power_up failed rc=%d\n", rc);
        return;
    }

    elish_wifi_diag[0] = 8u;
    rc = qca6390_mhi_setup_ipcr_rings(&g_wifi);
    if (rc == QCA6390_OK) rc = qca6390_mhi_start_channel(&g_wifi, MHI_CHAN_IPCR_OUT);
    if (rc == QCA6390_OK) rc = qca6390_mhi_start_channel(&g_wifi, MHI_CHAN_IPCR_IN);

    uint8_t hello_pkt[64];
    size_t hello_len = 0u;
    if (rc == QCA6390_OK) rc = qca6390_qrtr_encode_hello(hello_pkt, sizeof(hello_pkt), &hello_len, 1u);
    if (rc == QCA6390_OK) rc = qca6390_mhi_send_ipcr(&g_wifi, hello_pkt, hello_len);

    if (rc == QCA6390_OK) {
        rc = qca_dma_alloc(nullptr, ELISH_WIFI_MSA_ALLOC_SIZE, &g_msa_buf);
    }
    if (rc == QCA6390_OK) {
        qca6390_qmi_wlfw_init(&g_wifi.qmi, 1u, 1u, g_msa_buf.iova, static_cast<uint32_t>(g_msa_buf.size));
        rc = qca6390_ce_init_pipe(&g_wifi, &g_wifi.ce_wmi_tx, QCA6390_CE_WMI_TX_PIPE,
                                  QCA6390_CE_SRC_RING_NELEM,
                                  QCA6390_CE_SOC_BASE + QCA6390_CE_WMI_TX_PIPE * QCA6390_CE_PIPE_STRIDE + QCA6390_CE_SRNG_SRC_HP_OFF,
                                  QCA6390_CE_SOC_BASE + QCA6390_CE_WMI_TX_PIPE * QCA6390_CE_PIPE_STRIDE + QCA6390_CE_SRNG_SRC_HP_OFF + 8u);
    }
    if (rc == QCA6390_OK) {
        rc = qca6390_ce_init_pipe(&g_wifi, &g_wifi.ce_wmi_rx, QCA6390_CE_WMI_RX_PIPE,
                                  QCA6390_CE_DST_RING_NELEM,
                                  QCA6390_CE_SOC_BASE + QCA6390_CE_WMI_RX_PIPE * QCA6390_CE_PIPE_STRIDE + QCA6390_CE_SRNG_DST_HP_OFF,
                                  QCA6390_CE_SOC_BASE + QCA6390_CE_WMI_RX_PIPE * QCA6390_CE_PIPE_STRIDE + QCA6390_CE_SRNG_DST_HP_OFF + 8u);
    }
    elish_wifi_diag[1] = static_cast<uint32_t>(rc);
    if (rc == QCA6390_OK) {
        elish_wifi_diag[7] = 1u;
        IOLog("enuma wifi: QCA6390 M0/IPCR/QRTR/CE ready (ver=0x%08x ee=%u msa=0x%llx)\n",
              g_wifi.mhi_ver, static_cast<unsigned>(g_wifi.exec_env),
              static_cast<unsigned long long>(g_msa_buf.iova));
    }
}

}  // namespace

extern "C" void elish_wifi_start(void)
{
    static bool started = false;
    if (started) return;
    started = true;
    thread_t thread = nullptr;
    if (kernel_thread_start(wifi_worker, nullptr, &thread) == KERN_SUCCESS && thread) {
        thread_deallocate(thread);
    }
}

extern "C" int elish_wifi_is_ready(void)
{
    return (elish_wifi_diag[7] != 0u) ? 1 : 0;
}
