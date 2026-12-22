// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8250 (kona) PCIe0 Root Complex, GCC/GDSC, TLMM, QMP PHY, SMMU, cmd-db/RPMh & DWC iATU/ECAM HAL for enuma.
#ifndef ENUMA_SM8250_PCIE_H
#define ENUMA_SM8250_PCIE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Verified against .cache/firmware/dtb/sm8250-xiaomi-enuma.dts (qcom,pcie@1c00000).
#define SM8250_PCIE0_PARF_PHYS          0x01C00000ULL
#define SM8250_PCIE0_PARF_SIZE          0x00003000ULL
#define SM8250_PCIE0_PHY_PHYS           0x01C06000ULL
#define SM8250_PCIE0_PHY_SIZE           0x00001000ULL
#define SM8250_PCIE0_DM_CORE_PHYS       0x60000000ULL
#define SM8250_PCIE0_DM_CORE_SIZE       0x00001000ULL
#define SM8250_PCIE0_ELBI_PHYS          0x60000F20ULL
#define SM8250_PCIE0_ELBI_SIZE          0x000000A8ULL
#define SM8250_PCIE0_IATU_PHYS          0x60001000ULL
#define SM8250_PCIE0_IATU_SIZE          0x00001000ULL
#define SM8250_PCIE0_CONF_PHYS          0x60100000ULL
#define SM8250_PCIE0_CONF_SIZE          0x00100000ULL
#define SM8250_PCIE0_IO_PHYS            0x60200000ULL
#define SM8250_PCIE0_IO_SIZE            0x00100000ULL
#define SM8250_PCIE0_MEM_PHYS           0x60300000ULL
#define SM8250_PCIE0_MEM_SIZE           0x03D00000ULL

// MSI & GICv3 SPIs (qcom,pcie0_msi@17a10040, interrupts 0x300..0x31f).
#define SM8250_PCIE0_MSI_DOORBELL_PHYS  0x17A10040ULL
#define SM8250_PCIE0_MSI_SPI_BASE       0x0300u
#define SM8250_PCIE0_MSI_COUNT          32u
#define SM8250_PCIE0_INTA_SPI           0x008Cu
#define SM8250_PCIE0_INTB_SPI           0x0095u
#define SM8250_PCIE0_INTC_SPI           0x0096u
#define SM8250_PCIE0_INTD_SPI           0x0097u
#define SM8250_PCIE0_GLOBAL_SPI         0x0098u

// SMMU-500 (apps-smmu@15000000) & StreamIDs.
#define SM8250_APPS_SMMU_PHYS           0x15000000ULL
#define SM8250_APPS_SMMU_GR0_SIZE       0x00010000ULL
#define SM8250_SMMU_ID0_OFF             0x0020u
#define SM8250_SMMU_MAX_SMR             128u
#define SM8250_SMMU_SMR(n)              (0x0800u + ((uint32_t)(n) * 4u))
#define SM8250_SMMU_S2CR(n)             (0x0C00u + ((uint32_t)(n) * 4u))
#define SM8250_SMMU_SMR_VALID           (1u << 31)
#define SM8250_SMMU_S2CR_EXIDVALID      (1u << 10)
#define SM8250_SMMU_S2CR_TYPE_TRANS     (0u << 16)
#define SM8250_SMMU_S2CR_TYPE_BYPASS    (1u << 16)
#define SM8250_SMMU_S2CR_TYPE_FAULT     (2u << 16)
#define SM8250_SMMU_S2CR_IDLE_CLEAN     0x00020000u
#define SM8250_PCIE0_SMMU_SID_RC        0x1C00u
#define SM8250_PCIE0_SMMU_SID_EP        0x1C01u
#define SM8250_PCIE0_IOVA_BASE          0xA0000000ULL
#define SM8250_PCIE0_IOVA_SIZE          0x10000000ULL

// Kona TLMM three tiles (sm8250.dtsi: west=0x0f100000, south=0x0f500000, north=0x0f900000).
#define SM8250_TLMM_WEST_PHYS           0x0F100000ULL
#define SM8250_TLMM_SOUTH_PHYS          0x0F500000ULL
#define SM8250_TLMM_NORTH_PHYS          0x0F900000ULL
#define SM8250_TLMM_TILE_SIZE           0x00300000ULL
#define SM8250_TLMM_GPIO_STRIDE         0x1000u
#define SM8250_TLMM_GPIO_CFG_OFF        0x0000u
#define SM8250_TLMM_GPIO_IN_OUT_OFF     0x0004u
#define SM8250_TLMM_CFG_OE              (1u << 9)
#define SM8250_TLMM_CFG_FUNC_MASK       (0xFu << 2)
#define SM8250_TLMM_CFG_PULL_NONE       0u
#define SM8250_TLMM_CFG_PULL_DOWN       1u
#define SM8250_TLMM_CFG_PULL_UP         3u
#define SM8250_TLMM_GPIO_IN_BIT         (1u << 0)
#define SM8250_TLMM_GPIO_OUT_BIT        (1u << 1)

// Per pinctrl-sm8250.c: gpio20 (WLAN_EN), gpio79 (PERST#), gpio80 (CLKREQ) are all in NORTH tile.
#define SM8250_PCIE0_GPIO_PERST         79u   // NORTH, func=0 (gpio)
#define SM8250_PCIE0_GPIO_CLKREQ        80u   // NORTH, func=1 (pci_e0)
#define SM8250_PCIE0_GPIO_WAKE          81u   // NORTH
#define SM8250_CNSS_GPIO_WLAN_EN        20u   // NORTH, func=0 (gpio)
#define SM8250_CNSS_GPIO_BT_EN          21u
#define SM8250_CNSS_GPIO_SW_CTRL        124u

// GCC (0x00100000) registers for PCIe0 GDSC, BCR resets & all 10 clock branches.
#define SM8250_GCC_PHYS                 0x00100000ULL
#define SM8250_GCC_SIZE                 0x000A0000ULL
#define SM8250_GCC_PCIE0_BCR_OFF        0x0006B000u
#define SM8250_GCC_PCIE0_GDSC_OFF       0x0006B004u
#define SM8250_GCC_PCIE0_CFG_AHB_CBCR   0x0006B010u
#define SM8250_GCC_PCIE0_MSTR_AXI_CBCR  0x0006B014u
#define SM8250_GCC_PCIE0_SLV_AXI_CBCR   0x0006B018u
#define SM8250_GCC_PCIE0_SLV_Q2A_CBCR   0x0006B01Cu
#define SM8250_GCC_PCIE0_AUX_CBCR       0x0006B024u
#define SM8250_GCC_PCIE0_LDO_CBCR       0x0006B028u
#define SM8250_GCC_PCIE0_PIPE_CBCR      0x0006B02Cu
#define SM8250_GCC_PCIE0_PHY_BCR_OFF    0x0006C000u
#define SM8250_GCC_PCIE_PHY_REFGEN_CBCR 0x0006F02Cu
#define SM8250_GCC_DDRSS_PCIE_TBU_CBCR  0x0008D058u
#define SM8250_GCC_AGGRE_PCIE_TBU_CBCR  0x0009000Cu
#define SM8250_GCC_APCS_CLK_ENA_VOTE_1  0x00052008u

#define SM8250_GCC_BCR_BLK_ARES         (1u << 0)
#define SM8250_GCC_GDSC_SW_COLLAPSE     (1u << 0)
#define SM8250_GCC_GDSC_PWR_ON          (1u << 31)
#define SM8250_GCC_CBCR_CLK_ENABLE      (1u << 0)
#define SM8250_GCC_CBCR_CLK_OFF         (1u << 31)
#define SM8250_GCC_PCIE0_PIPE_VOTE_BIT  (1u << 4)

// cmd-db (0x80860000) & apps_rsc@18200000 (DRV2 = 0x18220000, tcs_offset = 0xd00) for QCA6390 VRM rails.
#define SM8250_CMD_DB_PHYS              0x80860000ULL
#define SM8250_CMD_DB_SIZE              0x00020000ULL
#define SM8250_CMD_DB_MAGIC             0x0C0330DBu
#define SM8250_APPS_RSC_DRV2_PHYS       0x18220000ULL
#define SM8250_APPS_RSC_DRV2_SIZE       0x00010000ULL
#define SM8250_RSC_TCS_OFFSET           0x0D00u
#define SM8250_RSC_TCS_IRQ_STS          0x0004u
#define SM8250_RSC_TCS_CTRL             0x0014u
#define SM8250_RSC_TCS_CMD_EN           0x0018u
#define SM8250_RSC_TCS_CMD0_MSGID       0x0030u
#define SM8250_RSC_TCS_CMD0_ADDR        0x0034u
#define SM8250_RSC_TCS_CMD0_DATA        0x0038u
#define SM8250_RSC_TCS_CMD_STRIDE       0x0014u
#define SM8250_VRM_VOLTAGE_OFF          0x0000u
#define SM8250_VRM_ENABLE_OFF           0x0004u

// PARF register offsets (relative to SM8250_PCIE0_PARF_PHYS).
#define PCIE_PARF_SYS_CTRL              0x0000u
#define PCIE_PARF_PM_CTRL               0x0020u
#define PCIE_PARF_PCS_DEEMPH            0x0034u
#define PCIE_PARF_PCS_SWING             0x0038u
#define PCIE_PARF_PHY_CTRL              0x0040u
#define PCIE_PARF_PHY_REFCLK            0x004Cu
#define PCIE_PARF_CONFIG_BITS           0x0050u
#define PCIE_PARF_DBI_BASE_ADDR         0x0168u
#define PCIE_PARF_SLV_ADDR_SPACE_SIZE   0x016Cu
#define PCIE_PARF_AXI_MSTR_WR_ADDR_HALT 0x01A8u
#define PCIE_PARF_LTSSM                 0x01B0u
#define PCIE_PARF_SID_OFFSET            0x0234u
#define PCIE_PARF_BDF_TRANSLATE_CFG     0x024Cu
#define PCIE_PARF_DEVICE_TYPE           0x1000u

#define PCIE_PARF_DEVICE_TYPE_RC        0x00000004u
#define PCIE_PARF_PHY_CTRL_PWR_DWN      (1u << 0)
#define PCIE_PARF_PHY_REFCLK_SSP_EN     (1u << 16)
#define PCIE_PARF_SYS_CTRL_CORE_CLK_CGC (1u << 6)
#define PCIE_PARF_SLV_ADDR_SPACE_64M    0x04000000u

// PHY status & power-down offsets (relative to SM8250_PCIE0_PHY_PHYS).
#define PCIE_PHY_STATUS_OFF             0x0814u
#define PCIE_PHY_STATUS_READY_BIT       (1u << 6)
#define PCIE_PHY_POWER_DOWN_OFF         0x0840u
#define SM8250_PCIE0_PHY_SEQ_LEN        99u

// ELBI register offsets (relative to SM8250_PCIE0_ELBI_PHYS).
#define PCIE_ELBI_SYS_CTRL              0x0004u
#define PCIE_ELBI_SYS_CTRL_LTSSM_EN     (1u << 0)
#define PCIE_ELBI_SYS_STTS              0x0008u
#define PCIE_ELBI_XMLH_LINK_UP          (1u << 10)
#define PCIE_ELBI_RDLH_LINK_UP          (1u << 15)

// DWC DM_CORE register offsets (relative to SM8250_PCIE0_DM_CORE_PHYS).
#define PCI_VENDOR_ID_OFF               0x0000u
#define PCI_COMMAND_OFF                 0x0004u
#define PCI_CLASS_REV_OFF               0x0008u
#define PCI_BAR0_OFF                    0x0010u
#define PCI_PRIMARY_BUS_OFF             0x0018u
#define PCI_MEMORY_BASE_OFF             0x0020u
#define PCI_CAP_PTR_OFF                 0x0034u
#define PCIE_MISC_CONTROL_1_OFF         0x08BCu
#define PCIE_DBI_RO_WR_EN               (1u << 0)

#define PCI_COMMAND_IO                  (1u << 0)
#define PCI_COMMAND_MEMORY              (1u << 1)
#define PCI_COMMAND_MASTER              (1u << 2)
#define PCI_COMMAND_INTX_DISABLE        (1u << 10)

// DWC iATU unroll offsets (relative to SM8250_PCIE0_IATU_PHYS).
#define PCIE_IATU_REGION_STRIDE         0x0200u
#define PCIE_IATU_OUTBOUND_CTRL1        0x0000u
#define PCIE_IATU_OUTBOUND_CTRL2        0x0004u
#define PCIE_IATU_OUTBOUND_LWR_BASE     0x0008u
#define PCIE_IATU_OUTBOUND_UPR_BASE     0x000Cu
#define PCIE_IATU_OUTBOUND_LIMIT        0x0010u
#define PCIE_IATU_OUTBOUND_LWR_TARGET   0x0014u
#define PCIE_IATU_OUTBOUND_UPR_TARGET   0x0018u

#define PCIE_IATU_TYPE_MEM              0x00u
#define PCIE_IATU_TYPE_IO               0x02u
#define PCIE_IATU_TYPE_CFG0             0x04u
#define PCIE_IATU_TYPE_CFG1             0x05u
#define PCIE_IATU_CTRL2_ENABLE          (1u << 31)

// Error codes.
#define SM8250_PCIE_OK                  0
#define SM8250_PCIE_ERR_IO              (-5)
#define SM8250_PCIE_ERR_NOMEM           (-12)
#define SM8250_PCIE_ERR_NODEV           (-19)
#define SM8250_PCIE_ERR_PARAM           (-22)
#define SM8250_PCIE_ERR_TIMEOUT         (-110)

enum sm8250_pcie_space {
    SM8250_PCIE_SPACE_PARF = 0,
    SM8250_PCIE_SPACE_PHY,
    SM8250_PCIE_SPACE_DM_CORE,
    SM8250_PCIE_SPACE_ELBI,
    SM8250_PCIE_SPACE_IATU,
    SM8250_PCIE_SPACE_CONF,
    SM8250_PCIE_SPACE_GCC,
    SM8250_PCIE_SPACE_SMMU,
    SM8250_PCIE_SPACE_TLMM_WEST,
    SM8250_PCIE_SPACE_TLMM_SOUTH,
    SM8250_PCIE_SPACE_TLMM_NORTH,
    SM8250_PCIE_SPACE_RSC,
};

struct sm8250_pcie_ops {
    void *ctx;
    uint32_t (*mmio_read32)(void *ctx, enum sm8250_pcie_space space, uint32_t offset);
    void (*mmio_write32)(void *ctx, enum sm8250_pcie_space space, uint32_t offset, uint32_t val);
    int (*gpio_set)(void *ctx, unsigned gpio, int level);
    int (*clock_enable)(void *ctx, int enable);
    int (*regulator_enable)(void *ctx, int enable);
    void (*delay_us)(void *ctx, unsigned us);
};

struct sm8250_pcie {
    const struct sm8250_pcie_ops *ops;
    int initialized;
    int link_up;
    int smmu_configured;
    unsigned smmu_rc_slot;
    unsigned smmu_ep_slot;
    uint32_t last_bdf;
    uint32_t ep_vendor_device;
    uint64_t ep_bar0_phys;
    uint32_t ep_bar0_size;
    uint8_t ep_msi_cap_off;
    uint64_t iova_cursor;
};

int sm8250_cmd_db_lookup_addr(const uint8_t *db, size_t db_bytes, const char *name, uint32_t *out_addr);
int sm8250_rsc_vrm_vote(struct sm8250_pcie *pcie, uint32_t vrm_addr, uint32_t millivolts, int enable);
int sm8250_wlan_power_rails_enable(struct sm8250_pcie *pcie, const uint8_t *cmd_db, size_t cmd_db_bytes, int enable);

int sm8250_pcie_gcc_power_and_clocks(struct sm8250_pcie *pcie, int enable);
int sm8250_pcie_tlmm_config_gpio(struct sm8250_pcie *pcie, enum sm8250_pcie_space tile,
                                 unsigned pin, uint32_t func, uint32_t pull, int output, int level);
int sm8250_pcie_tlmm_set_gpio(struct sm8250_pcie *pcie, enum sm8250_pcie_space tile,
                              unsigned pin, int level);

int sm8250_pcie_smmu_attach_rc_and_ep(struct sm8250_pcie *pcie, uint16_t rc_sid, uint16_t ep_sid,
                                      uint8_t cb_idx, int bypass);
int sm8250_pcie_iova_alloc(struct sm8250_pcie *pcie, size_t size, uint64_t *out_iova);

int sm8250_pcie_init(struct sm8250_pcie *pcie, const struct sm8250_pcie_ops *ops);
void sm8250_pcie_deinit(struct sm8250_pcie *pcie);

int sm8250_pcie_program_iatu_outbound(struct sm8250_pcie *pcie, unsigned idx,
                                      uint8_t type, uint64_t cpu_addr,
                                      uint64_t pci_addr, uint32_t size);

int sm8250_pcie_cfg_read32(struct sm8250_pcie *pcie, uint16_t bdf, uint16_t reg, uint32_t *out);
int sm8250_pcie_cfg_write32(struct sm8250_pcie *pcie, uint16_t bdf, uint16_t reg, uint32_t val);

int sm8250_pcie_enumerate_ep(struct sm8250_pcie *pcie, uint16_t bdf,
                             uint16_t expected_vendor, uint16_t expected_device);

int sm8250_pcie_enable_ep_bar0_and_msi(struct sm8250_pcie *pcie, uint16_t bdf,
                                       uint64_t bar0_pci_addr,
                                       uint64_t msi_doorbell_addr,
                                       uint16_t msi_data_base);

#ifdef __cplusplus
}
#endif

#endif // ENUMA_SM8250_PCIE_H
