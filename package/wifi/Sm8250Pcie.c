// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8250 (kona) PCIe0 Root Complex, GCC/GDSC, TLMM, QMP PHY, SMMU, cmd-db/RPMh & DWC iATU/ECAM HAL for enuma.
#include "Sm8250Pcie.h"
#include <string.h>

#define PCIE_PHY_POLL_LIMIT   1000u
#define PCIE_LINK_POLL_LIMIT  2000u
#define GCC_POLL_LIMIT        500u
#define RSC_POLL_LIMIT        500u
#define PCI_CAP_ID_MSI        0x05u

struct pcie_phy_reg_val {
    uint16_t off;
    uint8_t val;
    uint8_t delay_us;
};

// Complete 99-entry qcom,phy-sequence verified from .cache/firmware/dtb/sm8250-xiaomi-enuma.dts:11770.
static const struct pcie_phy_reg_val k_sm8250_pcie0_phy_seq[SM8250_PCIE0_PHY_SEQ_LEN] = {
    { 0x840u, 0x03u, 0u }, { 0x094u, 0x08u, 0u }, { 0x154u, 0x34u, 0u }, { 0x16Cu, 0x08u, 0u },
    { 0x058u, 0x0Fu, 0u }, { 0x0A4u, 0x42u, 0u }, { 0x110u, 0x24u, 0u }, { 0x11Cu, 0x03u, 0u },
    { 0x118u, 0xB4u, 0u }, { 0x10Cu, 0x02u, 0u }, { 0x1BCu, 0x11u, 0u }, { 0x0BCu, 0x82u, 0u },
    { 0x0D4u, 0x03u, 0u }, { 0x0D0u, 0x55u, 0u }, { 0x0CCu, 0x55u, 0u }, { 0x0B0u, 0x1Au, 0u },
    { 0x0ACu, 0x0Au, 0u }, { 0x0C4u, 0x68u, 0u }, { 0x0E0u, 0x02u, 0u }, { 0x0DCu, 0xAAu, 0u },
    { 0x0D8u, 0xABu, 0u }, { 0x0B8u, 0x34u, 0u }, { 0x0B4u, 0x14u, 0u }, { 0x158u, 0x01u, 0u },
    { 0x074u, 0x06u, 0u }, { 0x07Cu, 0x16u, 0u }, { 0x084u, 0x36u, 0u }, { 0x078u, 0x06u, 0u },
    { 0x080u, 0x16u, 0u }, { 0x088u, 0x36u, 0u }, { 0x1B0u, 0x1Eu, 0u }, { 0x1ACu, 0xCAu, 0u },
    { 0x1B8u, 0x18u, 0u }, { 0x1B4u, 0xA2u, 0u }, { 0x050u, 0x07u, 0u }, { 0x010u, 0x01u, 0u },
    { 0x01Cu, 0x31u, 0u }, { 0x020u, 0x01u, 0u }, { 0x024u, 0xDEu, 0u }, { 0x028u, 0x07u, 0u },
    { 0x030u, 0x4Cu, 0u }, { 0x034u, 0x06u, 0u }, { 0x29Cu, 0x12u, 0u }, { 0x284u, 0x35u, 0u },
    { 0x23Cu, 0x11u, 0u }, { 0x51Cu, 0x03u, 0u }, { 0x518u, 0x1Cu, 0u }, { 0x524u, 0x1Eu, 0u },
    { 0x4E8u, 0x00u, 0u }, { 0x4ECu, 0x0Eu, 0u }, { 0x4F0u, 0x4Au, 0u }, { 0x4F4u, 0x0Fu, 0u },
    { 0x5B4u, 0x04u, 0u }, { 0x434u, 0x7Fu, 0u }, { 0x444u, 0x70u, 0u }, { 0x510u, 0x17u, 0u },
    { 0x4D4u, 0x04u, 0u }, { 0x4D8u, 0x07u, 0u }, { 0x598u, 0xD4u, 0u }, { 0x59Cu, 0x54u, 0u },
    { 0x5A0u, 0xDBu, 0u }, { 0x5A4u, 0x3Bu, 0u }, { 0x5A8u, 0x31u, 0u }, { 0x584u, 0x24u, 0u },
    { 0x588u, 0xE4u, 0u }, { 0x58Cu, 0xECu, 0u }, { 0x590u, 0x3Bu, 0u }, { 0x594u, 0x36u, 0u },
    { 0x570u, 0x3Fu, 0u }, { 0x574u, 0x3Fu, 0u }, { 0x578u, 0xFFu, 0u }, { 0x57Cu, 0x7Fu, 0u },
    { 0x580u, 0x14u, 0u }, { 0x4FCu, 0x00u, 0u }, { 0x4F8u, 0xC0u, 0u }, { 0x460u, 0x30u, 0u },
    { 0x464u, 0x00u, 0u }, { 0x5BCu, 0x0Cu, 0u }, { 0x4DCu, 0x1Bu, 0u }, { 0x408u, 0x0Cu, 0u },
    { 0x414u, 0x03u, 0u }, { 0x5B8u, 0x30u, 0u }, { 0x9A4u, 0x01u, 0u }, { 0xC90u, 0x00u, 0u },
    { 0xC40u, 0x01u, 0u }, { 0xC48u, 0x01u, 0u }, { 0xC50u, 0x00u, 0u }, { 0xCB4u, 0x33u, 0u },
    { 0xCBCu, 0x00u, 0u }, { 0xCE0u, 0x58u, 0u }, { 0xCA4u, 0x0Fu, 0u }, { 0x048u, 0x90u, 0u },
    { 0xC1Cu, 0xC1u, 0u }, { 0x988u, 0x77u, 0u }, { 0x998u, 0x0Bu, 0u }, { 0x8DCu, 0x0Du, 0u },
    { 0x9ECu, 0x12u, 0u }, { 0x800u, 0x00u, 0u }, { 0x844u, 0x03u, 0u },
};

static uint32_t rd32(const struct sm8250_pcie *pcie, enum sm8250_pcie_space space, uint32_t off) {
    return pcie->ops->mmio_read32(pcie->ops->ctx, space, off);
}

static void wr32(const struct sm8250_pcie *pcie, enum sm8250_pcie_space space, uint32_t off, uint32_t val) {
    pcie->ops->mmio_write32(pcie->ops->ctx, space, off, val);
}

static void delay_us(const struct sm8250_pcie *pcie, unsigned us) {
    if (pcie->ops->delay_us) {
        pcie->ops->delay_us(pcie->ops->ctx, us);
    }
}

static uint16_t le16_at(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t le32_at(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int validate_pcie(const struct sm8250_pcie *pcie) {
    if (!pcie || !pcie->ops || !pcie->ops->mmio_read32 || !pcie->ops->mmio_write32) {
        return SM8250_PCIE_ERR_PARAM;
    }
    return SM8250_PCIE_OK;
}

// --- cmd-db (0x80860000) & apps_rsc@18200000 VRM voting ---

static int cmd_db_id_eq(const uint8_t *id, const char *name) {
    for (unsigned i = 0; i < 8u; ++i) {
        if (id[i] != (uint8_t)name[i]) return 0;
        if (!name[i]) return 1;
    }
    return 1;
}

int sm8250_cmd_db_lookup_addr(const uint8_t *db, size_t db_bytes, const char *name, uint32_t *out_addr) {
    if (!db || !name || !out_addr || db_bytes < 144u) return SM8250_PCIE_ERR_PARAM;
    if (le32_at(db + 4u) != SM8250_CMD_DB_MAGIC) return SM8250_PCIE_ERR_IO;

    for (unsigned s = 0; s < 8u; ++s) {
        const uint8_t *rec = db + 8u + s * 16u;
        uint16_t slv_id = le16_at(rec + 0u);
        uint16_t hdr_off = le16_at(rec + 2u);
        uint16_t cnt = le16_at(rec + 6u);
        if (slv_id == 0u) break;

        size_t entries_at = 144u + (size_t)hdr_off;
        if (entries_at > db_bytes || (size_t)cnt * 24u > db_bytes - entries_at) {
            return SM8250_PCIE_ERR_IO;
        }
        for (uint16_t i = 0; i < cnt; ++i) {
            const uint8_t *ent = db + entries_at + (size_t)i * 24u;
            if (cmd_db_id_eq(ent, name)) {
                *out_addr = le32_at(ent + 16u);
                return SM8250_PCIE_OK;
            }
        }
    }
    return SM8250_PCIE_ERR_NODEV;
}

int sm8250_rsc_vrm_vote(struct sm8250_pcie *pcie, uint32_t vrm_addr, uint32_t millivolts, int enable) {
    int rc = validate_pcie(pcie);
    if (rc != SM8250_PCIE_OK || vrm_addr == 0u) return SM8250_PCIE_ERR_PARAM;

    const uint32_t tcs = SM8250_RSC_TCS_OFFSET;
    uint32_t ncmds = (millivolts > 0u && enable) ? 2u : 1u;

    // Clear IRQ status and program AMC commands (msg_id: write=1, response_req=1, len=8 -> 0x00010108).
    wr32(pcie, SM8250_PCIE_SPACE_RSC, tcs + SM8250_RSC_TCS_IRQ_STS, 1u);
    wr32(pcie, SM8250_PCIE_SPACE_RSC, tcs + SM8250_RSC_TCS_CMD0_MSGID, 0x00010108u);
    wr32(pcie, SM8250_PCIE_SPACE_RSC, tcs + SM8250_RSC_TCS_CMD0_ADDR, vrm_addr + SM8250_VRM_ENABLE_OFF);
    wr32(pcie, SM8250_PCIE_SPACE_RSC, tcs + SM8250_RSC_TCS_CMD0_DATA, enable ? 1u : 0u);

    if (ncmds == 2u) {
        wr32(pcie, SM8250_PCIE_SPACE_RSC, tcs + SM8250_RSC_TCS_CMD0_MSGID + SM8250_RSC_TCS_CMD_STRIDE, 0x00010108u);
        wr32(pcie, SM8250_PCIE_SPACE_RSC, tcs + SM8250_RSC_TCS_CMD0_ADDR + SM8250_RSC_TCS_CMD_STRIDE,
             vrm_addr + SM8250_VRM_VOLTAGE_OFF);
        wr32(pcie, SM8250_PCIE_SPACE_RSC, tcs + SM8250_RSC_TCS_CMD0_DATA + SM8250_RSC_TCS_CMD_STRIDE, millivolts);
    }

    wr32(pcie, SM8250_PCIE_SPACE_RSC, tcs + SM8250_RSC_TCS_CMD_EN, (1u << ncmds) - 1u);
    wr32(pcie, SM8250_PCIE_SPACE_RSC, tcs + SM8250_RSC_TCS_CTRL, (1u << 16) | 1u); // AMC trigger

    for (unsigned i = 0; i < RSC_POLL_LIMIT; ++i) {
        if (rd32(pcie, SM8250_PCIE_SPACE_RSC, tcs + SM8250_RSC_TCS_IRQ_STS) & 1u) {
            wr32(pcie, SM8250_PCIE_SPACE_RSC, tcs + SM8250_RSC_TCS_IRQ_STS, 1u);
            return SM8250_PCIE_OK;
        }
        delay_us(pcie, 10u);
    }
    return SM8250_PCIE_ERR_TIMEOUT;
}

int sm8250_wlan_power_rails_enable(struct sm8250_pcie *pcie, const uint8_t *cmd_db, size_t cmd_db_bytes, int enable) {
    struct wlan_rail {
        const char *name;
        uint32_t mv;
    };
    // Verified against sm8250-xiaomi-enuma.dts (qcom,cnss-qca6390@b0000000).
    static const struct wlan_rail k_rails[] = {
        { "smpa6", 950u  }, // vdd-wlan-aon / vdd-wlan-dig
        { "smpa4", 1800u }, // vdd-wlan-io
        { "smpa5", 1900u }, // vdd-wlan-rfa1
        { "smpc8", 1350u }, // vdd-wlan-rfa2
        { "smpf2", 0u    }, // pm8009_s2 (qcom,cmd_db_name = "smpf2")
    };
    int rc = validate_pcie(pcie);
    if (rc != SM8250_PCIE_OK) return rc;

    for (size_t i = 0; i < sizeof(k_rails) / sizeof(k_rails[0]); ++i) {
        uint32_t addr = 0u;
        rc = sm8250_cmd_db_lookup_addr(cmd_db, cmd_db_bytes, k_rails[i].name, &addr);
        if (rc != SM8250_PCIE_OK) return rc;
        rc = sm8250_rsc_vrm_vote(pcie, addr, k_rails[i].mv, enable);
        if (rc != SM8250_PCIE_OK) return rc;
    }
    return SM8250_PCIE_OK;
}

// --- GCC GDSC, BCR resets & all 10 PCIe0 clock branches ---

static int enable_cbcr(const struct sm8250_pcie *pcie, uint32_t cbcr_off, int wait_halt) {
    uint32_t val = rd32(pcie, SM8250_PCIE_SPACE_GCC, cbcr_off);
    val |= SM8250_GCC_CBCR_CLK_ENABLE;
    wr32(pcie, SM8250_PCIE_SPACE_GCC, cbcr_off, val);
    if (!wait_halt) return SM8250_PCIE_OK;

    for (unsigned i = 0; i < GCC_POLL_LIMIT; ++i) {
        if ((rd32(pcie, SM8250_PCIE_SPACE_GCC, cbcr_off) & SM8250_GCC_CBCR_CLK_OFF) == 0u) {
            return SM8250_PCIE_OK;
        }
        delay_us(pcie, 10u);
    }
    return SM8250_PCIE_ERR_TIMEOUT;
}

int sm8250_pcie_gcc_power_and_clocks(struct sm8250_pcie *pcie, int enable) {
    int rc = validate_pcie(pcie);
    if (rc != SM8250_PCIE_OK) return rc;

    if (!enable) {
        uint32_t vote = rd32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_APCS_CLK_ENA_VOTE_1);
        wr32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_APCS_CLK_ENA_VOTE_1,
             vote & ~SM8250_GCC_PCIE0_PIPE_VOTE_BIT);
        wr32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_PCIE0_BCR_OFF, SM8250_GCC_BCR_BLK_ARES);
        wr32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_PCIE0_PHY_BCR_OFF, SM8250_GCC_BCR_BLK_ARES);
        uint32_t gdsc = rd32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_PCIE0_GDSC_OFF);
        wr32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_PCIE0_GDSC_OFF, gdsc | SM8250_GCC_GDSC_SW_COLLAPSE);
        return SM8250_PCIE_OK;
    }

    uint32_t gdsc = rd32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_PCIE0_GDSC_OFF);
    wr32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_PCIE0_GDSC_OFF, gdsc & ~SM8250_GCC_GDSC_SW_COLLAPSE);
    int gdsc_on = 0;
    for (unsigned i = 0; i < GCC_POLL_LIMIT; ++i) {
        if (rd32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_PCIE0_GDSC_OFF) & SM8250_GCC_GDSC_PWR_ON) {
            gdsc_on = 1;
            break;
        }
        delay_us(pcie, 10u);
    }
    if (!gdsc_on) return SM8250_PCIE_ERR_TIMEOUT;

    wr32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_PCIE0_BCR_OFF, SM8250_GCC_BCR_BLK_ARES);
    wr32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_PCIE0_PHY_BCR_OFF, SM8250_GCC_BCR_BLK_ARES);
    delay_us(pcie, 20u);
    wr32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_PCIE0_PHY_BCR_OFF, 0u);
    wr32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_PCIE0_BCR_OFF, 0u);

    // Enable all GCC PCIe0 + TBU + PHY REFGEN + LDO clock branches.
    static const uint32_t cbcr_regs[] = {
        SM8250_GCC_AGGRE_PCIE_TBU_CBCR,
        SM8250_GCC_DDRSS_PCIE_TBU_CBCR,
        SM8250_GCC_PCIE_PHY_REFGEN_CBCR,
        SM8250_GCC_PCIE0_CFG_AHB_CBCR,
        SM8250_GCC_PCIE0_MSTR_AXI_CBCR,
        SM8250_GCC_PCIE0_SLV_AXI_CBCR,
        SM8250_GCC_PCIE0_SLV_Q2A_CBCR,
        SM8250_GCC_PCIE0_AUX_CBCR,
        SM8250_GCC_PCIE0_LDO_CBCR,
    };
    for (size_t i = 0; i < sizeof(cbcr_regs) / sizeof(cbcr_regs[0]); ++i) {
        rc = enable_cbcr(pcie, cbcr_regs[i], 1);
        if (rc != SM8250_PCIE_OK) return rc;
    }

    uint32_t vote = rd32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_APCS_CLK_ENA_VOTE_1);
    wr32(pcie, SM8250_PCIE_SPACE_GCC, SM8250_GCC_APCS_CLK_ENA_VOTE_1,
         vote | SM8250_GCC_PCIE0_PIPE_VOTE_BIT);
    (void)enable_cbcr(pcie, SM8250_GCC_PCIE0_PIPE_CBCR, 0);
    return SM8250_PCIE_OK;
}

// --- TLMM ---

int sm8250_pcie_tlmm_config_gpio(struct sm8250_pcie *pcie, enum sm8250_pcie_space tile,
                                 unsigned pin, uint32_t func, uint32_t pull, int output, int level) {
    int rc = validate_pcie(pcie);
    if (rc != SM8250_PCIE_OK || pin >= 181u) return SM8250_PCIE_ERR_PARAM;
    if (tile != SM8250_PCIE_SPACE_TLMM_WEST &&
        tile != SM8250_PCIE_SPACE_TLMM_SOUTH &&
        tile != SM8250_PCIE_SPACE_TLMM_NORTH) {
        return SM8250_PCIE_ERR_PARAM;
    }

    uint32_t base = (uint32_t)pin * SM8250_TLMM_GPIO_STRIDE;
    if (output) {
        wr32(pcie, tile, base + SM8250_TLMM_GPIO_IN_OUT_OFF,
             level ? SM8250_TLMM_GPIO_OUT_BIT : 0u);
    }
    uint32_t cfg = ((func & 0xFu) << 2) | (pull & 0x3u) | (output ? SM8250_TLMM_CFG_OE : 0u);
    wr32(pcie, tile, base + SM8250_TLMM_GPIO_CFG_OFF, cfg);
    return SM8250_PCIE_OK;
}

int sm8250_pcie_tlmm_set_gpio(struct sm8250_pcie *pcie, enum sm8250_pcie_space tile,
                              unsigned pin, int level) {
    int rc = validate_pcie(pcie);
    if (rc != SM8250_PCIE_OK || pin >= 181u) return SM8250_PCIE_ERR_PARAM;
    uint32_t base = (uint32_t)pin * SM8250_TLMM_GPIO_STRIDE;
    wr32(pcie, tile, base + SM8250_TLMM_GPIO_IN_OUT_OFF,
         level ? SM8250_TLMM_GPIO_OUT_BIT : 0u);
    return SM8250_PCIE_OK;
}

// --- SMMU-500 dynamic free-slot allocation (never overwrites UFS or other active slots) ---

static int smmu_slot_is_valid(uint32_t id0, uint32_t smr, uint32_t s2cr) {
    int exids = (int)((id0 >> 8) & 1u);
    return exids ? ((s2cr & SM8250_SMMU_S2CR_EXIDVALID) != 0u)
                 : ((smr & SM8250_SMMU_SMR_VALID) != 0u);
}

int sm8250_pcie_smmu_attach_rc_and_ep(struct sm8250_pcie *pcie, uint16_t rc_sid, uint16_t ep_sid,
                                      uint8_t cb_idx, int bypass) {
    int rc = validate_pcie(pcie);
    if (rc != SM8250_PCIE_OK) return rc;

    uint32_t id0 = rd32(pcie, SM8250_PCIE_SPACE_SMMU, SM8250_SMMU_ID0_OFF);
    unsigned nsmr = id0 & 0xFFu;
    if (nsmr == 0u || nsmr > SM8250_SMMU_MAX_SMR) nsmr = SM8250_SMMU_MAX_SMR;
    int exids = (int)((id0 >> 8) & 1u);

    // 1. Pre-clear idle S2CR(n) slots (0x000203FF -> 0x00020000), matching EnumaGpuStage1.cpp.
    for (unsigned n = 0u; n < nsmr; ++n) {
        uint32_t s2cr = rd32(pcie, SM8250_PCIE_SPACE_SMMU, SM8250_SMMU_S2CR(n));
        if (((s2cr >> 16) & 3u) == 2u && s2cr != SM8250_SMMU_S2CR_IDLE_CLEAN) {
            wr32(pcie, SM8250_PCIE_SPACE_SMMU, SM8250_SMMU_S2CR(n), SM8250_SMMU_S2CR_IDLE_CLEAN);
        }
    }

    // 2. Scan for 2 free faulted slots (never touch valid/active slots such as UFS).
    unsigned slots[2] = { 0u, 0u };
    unsigned found = 0u;
    for (unsigned n = 0u; n < nsmr && found < 2u; ++n) {
        uint32_t smr = rd32(pcie, SM8250_PCIE_SPACE_SMMU, SM8250_SMMU_SMR(n));
        uint32_t s2cr = rd32(pcie, SM8250_PCIE_SPACE_SMMU, SM8250_SMMU_S2CR(n));
        if (!smmu_slot_is_valid(id0, smr, s2cr) && ((s2cr >> 16) & 3u) == 2u) {
            slots[found++] = n;
        }
    }
    if (found < 2u) return SM8250_PCIE_ERR_NOMEM;

    const uint16_t sids[2] = { rc_sid, ep_sid };
    for (unsigned i = 0u; i < 2u; ++i) {
        uint32_t smr_val = (exids ? 0u : SM8250_SMMU_SMR_VALID) | (uint32_t)sids[i];
        uint32_t s2cr_val = (bypass ? SM8250_SMMU_S2CR_TYPE_BYPASS
                                    : (SM8250_SMMU_S2CR_TYPE_TRANS | (uint32_t)cb_idx)) |
                            (exids ? SM8250_SMMU_S2CR_EXIDVALID : 0u);
        wr32(pcie, SM8250_PCIE_SPACE_SMMU, SM8250_SMMU_SMR(slots[i]), smr_val);
        wr32(pcie, SM8250_PCIE_SPACE_SMMU, SM8250_SMMU_S2CR(slots[i]), s2cr_val);
    }

    pcie->smmu_rc_slot = slots[0];
    pcie->smmu_ep_slot = slots[1];
    pcie->smmu_configured = 1;
    return SM8250_PCIE_OK;
}

int sm8250_pcie_iova_alloc(struct sm8250_pcie *pcie, size_t size, uint64_t *out_iova) {
    if (!pcie || size == 0u || !out_iova) return SM8250_PCIE_ERR_PARAM;
    if (pcie->iova_cursor == 0u) {
        pcie->iova_cursor = SM8250_PCIE0_IOVA_BASE;
    }
    uint64_t aligned = ((uint64_t)size + 0xFFFull) & ~0xFFFull;
    if (pcie->iova_cursor + aligned > SM8250_PCIE0_IOVA_BASE + SM8250_PCIE0_IOVA_SIZE) {
        return SM8250_PCIE_ERR_NOMEM;
    }
    *out_iova = pcie->iova_cursor;
    pcie->iova_cursor += aligned;
    return SM8250_PCIE_OK;
}

int sm8250_pcie_program_iatu_outbound(struct sm8250_pcie *pcie, unsigned idx,
                                      uint8_t type, uint64_t cpu_addr,
                                      uint64_t pci_addr, uint32_t size) {
    int rc = validate_pcie(pcie);
    if (rc != SM8250_PCIE_OK || idx >= 8u || size == 0u) {
        return SM8250_PCIE_ERR_PARAM;
    }

    uint32_t base = idx * PCIE_IATU_REGION_STRIDE;
    uint64_t limit = cpu_addr + (uint64_t)(size - 1u);

    wr32(pcie, SM8250_PCIE_SPACE_IATU, base + PCIE_IATU_OUTBOUND_LWR_BASE, (uint32_t)(cpu_addr & 0xFFFFFFFFu));
    wr32(pcie, SM8250_PCIE_SPACE_IATU, base + PCIE_IATU_OUTBOUND_UPR_BASE, (uint32_t)(cpu_addr >> 32));
    wr32(pcie, SM8250_PCIE_SPACE_IATU, base + PCIE_IATU_OUTBOUND_LIMIT, (uint32_t)(limit & 0xFFFFFFFFu));
    wr32(pcie, SM8250_PCIE_SPACE_IATU, base + PCIE_IATU_OUTBOUND_LWR_TARGET, (uint32_t)(pci_addr & 0xFFFFFFFFu));
    wr32(pcie, SM8250_PCIE_SPACE_IATU, base + PCIE_IATU_OUTBOUND_UPR_TARGET, (uint32_t)(pci_addr >> 32));
    wr32(pcie, SM8250_PCIE_SPACE_IATU, base + PCIE_IATU_OUTBOUND_CTRL1, (uint32_t)type & 0x1Fu);
    wr32(pcie, SM8250_PCIE_SPACE_IATU, base + PCIE_IATU_OUTBOUND_CTRL2, PCIE_IATU_CTRL2_ENABLE);

    (void)rd32(pcie, SM8250_PCIE_SPACE_IATU, base + PCIE_IATU_OUTBOUND_CTRL2);
    return SM8250_PCIE_OK;
}

int sm8250_pcie_init(struct sm8250_pcie *pcie, const struct sm8250_pcie_ops *ops) {
    if (!pcie || !ops || !ops->mmio_read32 || !ops->mmio_write32) {
        return SM8250_PCIE_ERR_PARAM;
    }
    memset(pcie, 0, sizeof(*pcie));
    pcie->ops = ops;
    pcie->last_bdf = 0xFFFFFFFFu;
    pcie->iova_cursor = SM8250_PCIE0_IOVA_BASE;

    if (ops->regulator_enable) {
        int rc = ops->regulator_enable(ops->ctx, 1);
        if (rc != 0) return rc;
    }
    if (ops->clock_enable) {
        int rc = ops->clock_enable(ops->ctx, 1);
        if (rc != 0) return rc;
    }

    if (ops->gpio_set) {
        (void)ops->gpio_set(ops->ctx, SM8250_PCIE0_GPIO_CLKREQ, 1);
        (void)ops->gpio_set(ops->ctx, SM8250_CNSS_GPIO_WLAN_EN, 1);
        (void)ops->gpio_set(ops->ctx, SM8250_PCIE0_GPIO_PERST, 0);
    }
    delay_us(pcie, 1000u);

    uint32_t val = rd32(pcie, SM8250_PCIE_SPACE_PARF, PCIE_PARF_SYS_CTRL);
    val |= PCIE_PARF_SYS_CTRL_CORE_CLK_CGC;
    wr32(pcie, SM8250_PCIE_SPACE_PARF, PCIE_PARF_SYS_CTRL, val);

    wr32(pcie, SM8250_PCIE_SPACE_PARF, PCIE_PARF_DEVICE_TYPE, PCIE_PARF_DEVICE_TYPE_RC);
    wr32(pcie, SM8250_PCIE_SPACE_PARF, PCIE_PARF_DBI_BASE_ADDR, (uint32_t)SM8250_PCIE0_DM_CORE_PHYS);
    wr32(pcie, SM8250_PCIE_SPACE_PARF, PCIE_PARF_SLV_ADDR_SPACE_SIZE, PCIE_PARF_SLV_ADDR_SPACE_64M);
    wr32(pcie, SM8250_PCIE_SPACE_PARF, PCIE_PARF_SID_OFFSET, SM8250_PCIE0_SMMU_SID_RC);
    // Map EP BDF 0x0100 -> StreamID 0x1C01 in PARF_BDF_TRANSLATE_CFG.
    wr32(pcie, SM8250_PCIE_SPACE_PARF, PCIE_PARF_BDF_TRANSLATE_CFG,
         ((uint32_t)SM8250_PCIE0_SMMU_SID_EP << 16) | 0x0100u);

    val = rd32(pcie, SM8250_PCIE_SPACE_PARF, PCIE_PARF_PHY_CTRL);
    val &= ~PCIE_PARF_PHY_CTRL_PWR_DWN;
    wr32(pcie, SM8250_PCIE_SPACE_PARF, PCIE_PARF_PHY_CTRL, val);

    val = rd32(pcie, SM8250_PCIE_SPACE_PARF, PCIE_PARF_PHY_REFCLK);
    val |= PCIE_PARF_PHY_REFCLK_SSP_EN;
    wr32(pcie, SM8250_PCIE_SPACE_PARF, PCIE_PARF_PHY_REFCLK, val);

    // Program complete 99-entry QMP PCIe0 PHY sequence and poll PCS_READY.
    for (size_t i = 0; i < SM8250_PCIE0_PHY_SEQ_LEN; ++i) {
        wr32(pcie, SM8250_PCIE_SPACE_PHY, k_sm8250_pcie0_phy_seq[i].off,
             k_sm8250_pcie0_phy_seq[i].val);
        if (k_sm8250_pcie0_phy_seq[i].delay_us) {
            delay_us(pcie, k_sm8250_pcie0_phy_seq[i].delay_us);
        }
    }

    int phy_ready = 0;
    for (unsigned i = 0; i < PCIE_PHY_POLL_LIMIT; ++i) {
        uint32_t st = rd32(pcie, SM8250_PCIE_SPACE_PHY, PCIE_PHY_STATUS_OFF);
        if ((st & PCIE_PHY_STATUS_READY_BIT) == 0u) {
            phy_ready = 1;
            break;
        }
        delay_us(pcie, 100u);
    }
    if (!phy_ready) return SM8250_PCIE_ERR_TIMEOUT;

    uint32_t misc = rd32(pcie, SM8250_PCIE_SPACE_DM_CORE, PCIE_MISC_CONTROL_1_OFF);
    wr32(pcie, SM8250_PCIE_SPACE_DM_CORE, PCIE_MISC_CONTROL_1_OFF, misc | PCIE_DBI_RO_WR_EN);
    wr32(pcie, SM8250_PCIE_SPACE_DM_CORE, PCI_PRIMARY_BUS_OFF, 0x00010100u);
    uint32_t mem_base_lim = ((uint32_t)((SM8250_PCIE0_MEM_PHYS + SM8250_PCIE0_MEM_SIZE - 1u) >> 16) << 16) |
                            ((uint32_t)(SM8250_PCIE0_MEM_PHYS >> 16) & 0xFFF0u);
    wr32(pcie, SM8250_PCIE_SPACE_DM_CORE, PCI_MEMORY_BASE_OFF, mem_base_lim);
    wr32(pcie, SM8250_PCIE_SPACE_DM_CORE, PCI_COMMAND_OFF,
         PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER | PCI_COMMAND_IO);
    wr32(pcie, SM8250_PCIE_SPACE_DM_CORE, PCIE_MISC_CONTROL_1_OFF, misc & ~PCIE_DBI_RO_WR_EN);

    if (ops->gpio_set) {
        (void)ops->gpio_set(ops->ctx, SM8250_PCIE0_GPIO_PERST, 1);
    }
    delay_us(pcie, 20000u);

    uint32_t elbi_ctrl = rd32(pcie, SM8250_PCIE_SPACE_ELBI, PCIE_ELBI_SYS_CTRL);
    wr32(pcie, SM8250_PCIE_SPACE_ELBI, PCIE_ELBI_SYS_CTRL, elbi_ctrl | PCIE_ELBI_SYS_CTRL_LTSSM_EN);

    for (unsigned i = 0; i < PCIE_LINK_POLL_LIMIT; ++i) {
        uint32_t stts = rd32(pcie, SM8250_PCIE_SPACE_ELBI, PCIE_ELBI_SYS_STTS);
        if ((stts & (PCIE_ELBI_XMLH_LINK_UP | PCIE_ELBI_RDLH_LINK_UP)) ==
            (PCIE_ELBI_XMLH_LINK_UP | PCIE_ELBI_RDLH_LINK_UP)) {
            pcie->link_up = 1;
            break;
        }
        delay_us(pcie, 100u);
    }
    if (!pcie->link_up) return SM8250_PCIE_ERR_TIMEOUT;

    int rc = sm8250_pcie_program_iatu_outbound(pcie, 0u, PCIE_IATU_TYPE_MEM,
                                               SM8250_PCIE0_MEM_PHYS,
                                               SM8250_PCIE0_MEM_PHYS,
                                               (uint32_t)SM8250_PCIE0_MEM_SIZE);
    if (rc != SM8250_PCIE_OK) return rc;

    pcie->initialized = 1;
    return SM8250_PCIE_OK;
}

void sm8250_pcie_deinit(struct sm8250_pcie *pcie) {
    if (!pcie || !pcie->ops) return;
    if (pcie->ops->gpio_set) {
        (void)pcie->ops->gpio_set(pcie->ops->ctx, SM8250_PCIE0_GPIO_PERST, 0);
        (void)pcie->ops->gpio_set(pcie->ops->ctx, SM8250_CNSS_GPIO_WLAN_EN, 0);
    }
    if (pcie->ops->clock_enable) (void)pcie->ops->clock_enable(pcie->ops->ctx, 0);
    if (pcie->ops->regulator_enable) (void)pcie->ops->regulator_enable(pcie->ops->ctx, 0);
    pcie->initialized = 0;
    pcie->link_up = 0;
}

static int prepare_cfg_window(struct sm8250_pcie *pcie, uint16_t bdf, uint16_t reg) {
    if (!pcie->initialized || !pcie->link_up) return SM8250_PCIE_ERR_NODEV;
    if ((reg & 0x3u) != 0u || reg >= 0x1000u) return SM8250_PCIE_ERR_PARAM;

    uint8_t bus = (uint8_t)(bdf >> 8);
    uint8_t devfn = (uint8_t)(bdf & 0xFFu);
    uint8_t type = (bus <= 1u) ? PCIE_IATU_TYPE_CFG0 : PCIE_IATU_TYPE_CFG1;
    uint64_t pci_target = ((uint64_t)bus << 24) | ((uint64_t)devfn << 16);

    if (pcie->last_bdf != (uint32_t)bdf) {
        int rc = sm8250_pcie_program_iatu_outbound(pcie, 1u, type,
                                                   SM8250_PCIE0_CONF_PHYS, pci_target, 0x10000u);
        if (rc != SM8250_PCIE_OK) return rc;
        pcie->last_bdf = (uint32_t)bdf;
    }
    return SM8250_PCIE_OK;
}

int sm8250_pcie_cfg_read32(struct sm8250_pcie *pcie, uint16_t bdf, uint16_t reg, uint32_t *out) {
    int rc = validate_pcie(pcie);
    if (rc != SM8250_PCIE_OK || !out) return SM8250_PCIE_ERR_PARAM;
    rc = prepare_cfg_window(pcie, bdf, reg);
    if (rc != SM8250_PCIE_OK) return rc;
    *out = rd32(pcie, SM8250_PCIE_SPACE_CONF, reg);
    return SM8250_PCIE_OK;
}

int sm8250_pcie_cfg_write32(struct sm8250_pcie *pcie, uint16_t bdf, uint16_t reg, uint32_t val) {
    int rc = validate_pcie(pcie);
    if (rc != SM8250_PCIE_OK) return rc;
    rc = prepare_cfg_window(pcie, bdf, reg);
    if (rc != SM8250_PCIE_OK) return rc;
    wr32(pcie, SM8250_PCIE_SPACE_CONF, reg, val);
    return SM8250_PCIE_OK;
}

int sm8250_pcie_enumerate_ep(struct sm8250_pcie *pcie, uint16_t bdf,
                             uint16_t expected_vendor, uint16_t expected_device) {
    uint32_t id = 0;
    int rc = sm8250_pcie_cfg_read32(pcie, bdf, PCI_VENDOR_ID_OFF, &id);
    if (rc != SM8250_PCIE_OK) return rc;

    uint16_t vendor = (uint16_t)(id & 0xFFFFu);
    uint16_t device = (uint16_t)(id >> 16);
    if (vendor == 0xFFFFu || vendor == 0x0000u) return SM8250_PCIE_ERR_NODEV;
    if (expected_vendor != 0u && vendor != expected_vendor) return SM8250_PCIE_ERR_NODEV;
    if (expected_device != 0u && device != expected_device) return SM8250_PCIE_ERR_NODEV;
    pcie->ep_vendor_device = id;
    return SM8250_PCIE_OK;
}

static int find_pci_cap(struct sm8250_pcie *pcie, uint16_t bdf, uint8_t target_cap, uint8_t *out_off) {
    uint32_t cap_ptr_reg = 0;
    int rc = sm8250_pcie_cfg_read32(pcie, bdf, PCI_CAP_PTR_OFF, &cap_ptr_reg);
    if (rc != SM8250_PCIE_OK) return rc;

    uint8_t off = (uint8_t)(cap_ptr_reg & 0xFCu);
    for (unsigned step = 0; step < 48u && off >= 0x40u; ++step) {
        uint32_t hdr = 0;
        rc = sm8250_pcie_cfg_read32(pcie, bdf, off, &hdr);
        if (rc != SM8250_PCIE_OK) return rc;
        if ((uint8_t)(hdr & 0xFFu) == target_cap) {
            *out_off = off;
            return SM8250_PCIE_OK;
        }
        off = (uint8_t)((hdr >> 8) & 0xFCu);
    }
    return SM8250_PCIE_ERR_NODEV;
}

int sm8250_pcie_enable_ep_bar0_and_msi(struct sm8250_pcie *pcie, uint16_t bdf,
                                       uint64_t bar0_pci_addr,
                                       uint64_t msi_doorbell_addr,
                                       uint16_t msi_data_base) {
    int rc = validate_pcie(pcie);
    if (rc != SM8250_PCIE_OK) return rc;

    rc = sm8250_pcie_cfg_write32(pcie, bdf, PCI_BAR0_OFF, 0xFFFFFFFFu);
    if (rc != SM8250_PCIE_OK) return rc;
    uint32_t bar_mask = 0;
    rc = sm8250_pcie_cfg_read32(pcie, bdf, PCI_BAR0_OFF, &bar_mask);
    if (rc != SM8250_PCIE_OK) return rc;

    uint32_t is_64bit = ((bar_mask & 0x6u) == 0x4u) ? 1u : 0u;
    uint32_t size_mask = bar_mask & ~0xFu;
    if (size_mask == 0u) return SM8250_PCIE_ERR_IO;
    pcie->ep_bar0_size = (~size_mask) + 1u;

    rc = sm8250_pcie_cfg_write32(pcie, bdf, PCI_BAR0_OFF, (uint32_t)(bar0_pci_addr & 0xFFFFFFFFu));
    if (rc != SM8250_PCIE_OK) return rc;
    if (is_64bit) {
        rc = sm8250_pcie_cfg_write32(pcie, bdf, PCI_BAR0_OFF + 4u, (uint32_t)(bar0_pci_addr >> 32));
        if (rc != SM8250_PCIE_OK) return rc;
    }
    pcie->ep_bar0_phys = bar0_pci_addr;

    uint32_t cmd = 0;
    rc = sm8250_pcie_cfg_read32(pcie, bdf, PCI_COMMAND_OFF, &cmd);
    if (rc != SM8250_PCIE_OK) return rc;
    cmd |= PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER | PCI_COMMAND_INTX_DISABLE;
    rc = sm8250_pcie_cfg_write32(pcie, bdf, PCI_COMMAND_OFF, cmd);
    if (rc != SM8250_PCIE_OK) return rc;

    uint8_t msi_off = 0;
    if (find_pci_cap(pcie, bdf, PCI_CAP_ID_MSI, &msi_off) == SM8250_PCIE_OK) {
        uint32_t msi_ctrl = 0;
        rc = sm8250_pcie_cfg_read32(pcie, bdf, msi_off, &msi_ctrl);
        if (rc != SM8250_PCIE_OK) return rc;
        uint32_t msg_ctrl = (msi_ctrl >> 16) & 0xFFFFu;
        int msi_64bit = (msg_ctrl & (1u << 7)) != 0u;

        rc = sm8250_pcie_cfg_write32(pcie, bdf, (uint16_t)(msi_off + 4u),
                                     (uint32_t)(msi_doorbell_addr & 0xFFFFFFFFu));
        if (rc != SM8250_PCIE_OK) return rc;
        if (msi_64bit) {
            rc = sm8250_pcie_cfg_write32(pcie, bdf, (uint16_t)(msi_off + 8u),
                                         (uint32_t)(msi_doorbell_addr >> 32));
            if (rc != SM8250_PCIE_OK) return rc;
            rc = sm8250_pcie_cfg_write32(pcie, bdf, (uint16_t)(msi_off + 12u), msi_data_base);
        } else {
            rc = sm8250_pcie_cfg_write32(pcie, bdf, (uint16_t)(msi_off + 8u), msi_data_base);
        }
        if (rc != SM8250_PCIE_OK) return rc;

        msi_ctrl |= (1u << 16);
        rc = sm8250_pcie_cfg_write32(pcie, bdf, msi_off, msi_ctrl);
        if (rc != SM8250_PCIE_OK) return rc;
        pcie->ep_msi_cap_off = msi_off;
    }

    return SM8250_PCIE_OK;
}
