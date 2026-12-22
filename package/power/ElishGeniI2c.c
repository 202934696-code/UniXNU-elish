// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal polled-FIFO 8-bit I2C helper over Qualcomm QUPv3 GENI SE for enuma (SM8250-AC).
#include "ElishGeniI2c.h"

#define GENI_STATUS_M_ACTIVE        (1u << 0)
#define GENI_M_OPCODE_SHIFT         27u
#define GENI_I2C_OP_WRITE           1u
#define GENI_I2C_OP_READ            2u
#define GENI_I2C_SLV_ADDR_SHIFT     9u
#define GENI_I2C_STOP_STRETCH       (1u << 2)

#define GENI_M_CMD_CANCEL           (1u << 2)
#define GENI_M_CMD_ABORT            (1u << 1)

#define GENI_M_CMD_DONE             (1u << 0)
#define GENI_M_CMD_OVERRUN          (1u << 1)
#define GENI_M_ILLEGAL_CMD          (1u << 2)
#define GENI_M_CMD_FAILURE          (1u << 3)
#define GENI_M_CMD_CANCEL_DONE      (1u << 4)
#define GENI_M_CMD_ABORT_DONE       (1u << 5)
#define GENI_M_GP_IRQ_1_NACK        (1u << 10)
#define GENI_M_GP_IRQ_3_PROTO       (1u << 12)
#define GENI_M_GP_IRQ_4_ARB_LOST    (1u << 13)
#define GENI_M_RX_FIFO_RD_ERR       (1u << 24)
#define GENI_M_RX_FIFO_WR_ERR       (1u << 25)
#define GENI_M_TX_FIFO_RD_ERR       (1u << 28)
#define GENI_M_TX_FIFO_WR_ERR       (1u << 29)

#define GENI_I2C_M_ERR_MASK (GENI_M_CMD_OVERRUN | GENI_M_ILLEGAL_CMD | GENI_M_CMD_FAILURE | \
                             GENI_M_GP_IRQ_1_NACK | GENI_M_GP_IRQ_3_PROTO | GENI_M_GP_IRQ_4_ARB_LOST | \
                             GENI_M_RX_FIFO_RD_ERR | GENI_M_RX_FIFO_WR_ERR | \
                             GENI_M_TX_FIFO_RD_ERR | GENI_M_TX_FIFO_WR_ERR)

// 4x 8-bit bytes per 32-bit FIFO word, little-endian byte order.
#define GENI_PACK_8BIT_CFG0         0x0007f8feu
#define GENI_PACK_8BIT_CFG1         0x000ffefeu
#define GENI_RX_FIFO_WC_MASK        0x01ffffffu
#define GENI_DEFAULT_POLL_LIMIT     5000u

static uint32_t se_rd(struct elish_geni_i2c *bus, uint32_t reg)
{
    return bus->se.rd(bus->se.ctx, reg);
}

static void se_wr(struct elish_geni_i2c *bus, uint32_t reg, uint32_t val)
{
    bus->se.wr(bus->se.ctx, reg, val);
}

static void se_delay(struct elish_geni_i2c *bus, unsigned us)
{
    if (bus->se.delay_us)
        bus->se.delay_us(bus->se.ctx, us);
}

int elish_geni_i2c_enable_clocks(const struct elish_geni_io *gcc, unsigned wrap, unsigned se)
{
    if (!gcc || !gcc->rd || !gcc->wr || wrap > 1u || se > 7u)
        return GENI_I2C_ERR_PARAM;

    uint32_t vote_mask;
    uint32_t halt_regs[2];
    if (wrap == 0u) {
        // wrap0: m_ahb(6), s_ahb(7), core(8), core_2x(9), s0..s7(10..17)
        vote_mask = (1u << 6) | (1u << 7) | (1u << 8) | (1u << 9) | (1u << (10u + se));
        halt_regs[0] = ELISH_GCC_QUPV3_WRAP0_M_AHB;
        halt_regs[1] = ELISH_GCC_QUPV3_WRAP0_S0_CBCR + se * ELISH_GCC_QUPV3_SE_CBCR_STRIDE;
    } else {
        // wrap1: core(18), core_2x(19), m_ahb(20), s_ahb(21), s0..s7(22..29)
        vote_mask = (1u << 18) | (1u << 19) | (1u << 20) | (1u << 21) | (1u << (22u + se));
        halt_regs[0] = ELISH_GCC_QUPV3_WRAP1_M_AHB;
        halt_regs[1] = ELISH_GCC_QUPV3_WRAP1_S0_CBCR + se * ELISH_GCC_QUPV3_SE_CBCR_STRIDE;
    }

    uint32_t cur = gcc->rd(gcc->ctx, ELISH_GCC_APCS_CLK_ENA_VOTE_1);
    gcc->wr(gcc->ctx, ELISH_GCC_APCS_CLK_ENA_VOTE_1, cur | vote_mask);

    // Poll only non-HWCG m_ahb + SE CBCRs (s_ahb is HWCG-gated while idle).
    for (unsigned r = 0; r < 2u; ++r) {
        int ready = 0;
        for (unsigned i = 0; i < 2000u; ++i) {
            if ((gcc->rd(gcc->ctx, halt_regs[r]) & (1u << 31)) == 0u) {
                ready = 1;
                break;
            }
            if (gcc->delay_us)
                gcc->delay_us(gcc->ctx, 10u);
        }
        if (!ready)
            return GENI_I2C_ERR_TIMEOUT;
    }
    return 0;
}

static void geni_i2c_recover(struct elish_geni_i2c *bus)
{
    se_wr(bus, GENI_I2C_SE_M_CMD_CTRL_REG, GENI_M_CMD_CANCEL);
    for (unsigned i = 0; i < 1000u; ++i) {
        if (se_rd(bus, GENI_I2C_SE_M_IRQ_STATUS) & GENI_M_CMD_CANCEL_DONE)
            break;
        se_delay(bus, 10u);
    }
    if (se_rd(bus, GENI_I2C_SE_STATUS) & GENI_STATUS_M_ACTIVE) {
        se_wr(bus, GENI_I2C_SE_M_CMD_CTRL_REG, GENI_M_CMD_ABORT);
        for (unsigned i = 0; i < 1000u; ++i) {
            if (se_rd(bus, GENI_I2C_SE_M_IRQ_STATUS) & GENI_M_CMD_ABORT_DONE)
                break;
            se_delay(bus, 10u);
        }
    }
    se_wr(bus, GENI_I2C_SE_M_IRQ_CLEAR, 0xffffffffu);
}

int elish_geni_i2c_init(struct elish_geni_i2c *bus)
{
    if (!bus || !bus->se.rd || !bus->se.wr)
        return GENI_I2C_ERR_PARAM;
    if (!bus->poll_limit)
        bus->poll_limit = GENI_DEFAULT_POLL_LIMIT;

    uint32_t fw = se_rd(bus, GENI_I2C_FW_REVISION_RO);
    uint32_t proto = (fw >> 8) & 0xffu;
    if (proto != GENI_I2C_PROTO_I2C)
        return GENI_I2C_ERR_PROTO;

    if (se_rd(bus, GENI_I2C_SE_STATUS) & GENI_STATUS_M_ACTIVE)
        geni_i2c_recover(bus);

    se_wr(bus, GENI_I2C_SE_DMA_MODE_EN, 0u);
    se_wr(bus, GENI_I2C_SE_TX_PACKING_CFG0, GENI_PACK_8BIT_CFG0);
    se_wr(bus, GENI_I2C_SE_TX_PACKING_CFG1, GENI_PACK_8BIT_CFG1);
    se_wr(bus, GENI_I2C_SE_RX_PACKING_CFG0, GENI_PACK_8BIT_CFG0);
    se_wr(bus, GENI_I2C_SE_RX_PACKING_CFG1, GENI_PACK_8BIT_CFG1);
    se_wr(bus, GENI_I2C_SE_TX_WATERMARK_REG, 0u);
    se_wr(bus, GENI_I2C_SE_RX_WATERMARK_REG, 0u);
    se_wr(bus, GENI_I2C_SE_M_IRQ_EN, 0u);
    se_wr(bus, GENI_I2C_SE_IRQ_EN, 0u);
    se_wr(bus, GENI_I2C_SE_M_IRQ_CLEAR, 0xffffffffu);
    bus->last_irq = 0u;
    return 0;
}

static int wait_cmd_done(struct elish_geni_i2c *bus)
{
    uint32_t irq = 0u;
    for (unsigned i = 0; i < bus->poll_limit; ++i) {
        irq = se_rd(bus, GENI_I2C_SE_M_IRQ_STATUS);
        if (irq & (GENI_M_CMD_DONE | GENI_I2C_M_ERR_MASK))
            break;
        se_delay(bus, 10u);
    }
    bus->last_irq = irq;
    se_wr(bus, GENI_I2C_SE_M_IRQ_CLEAR, irq ? irq : 0xffffffffu);

    if (!(irq & (GENI_M_CMD_DONE | GENI_I2C_M_ERR_MASK))) {
        geni_i2c_recover(bus);
        return GENI_I2C_ERR_TIMEOUT;
    }
    if (irq & GENI_M_GP_IRQ_1_NACK) {
        if (se_rd(bus, GENI_I2C_SE_STATUS) & GENI_STATUS_M_ACTIVE)
            geni_i2c_recover(bus);
        return GENI_I2C_ERR_NACK;
    }
    if (irq & GENI_I2C_M_ERR_MASK) {
        if (se_rd(bus, GENI_I2C_SE_STATUS) & GENI_STATUS_M_ACTIVE)
            geni_i2c_recover(bus);
        return GENI_I2C_ERR_IO;
    }
    return 0;
}

int elish_geni_i2c_write(struct elish_geni_i2c *bus, uint8_t addr7,
                         const uint8_t *buf, size_t len, int stop_stretch)
{
    if (!bus || !buf || len == 0u || len > 32u)
        return GENI_I2C_ERR_PARAM;

    se_wr(bus, GENI_I2C_SE_M_IRQ_CLEAR, 0xffffffffu);
    se_wr(bus, GENI_I2C_SE_TX_TRANS_LEN, (uint32_t)len);

    uint32_t params = ((uint32_t)(addr7 & 0x7fu) << GENI_I2C_SLV_ADDR_SHIFT);
    if (stop_stretch)
        params |= GENI_I2C_STOP_STRETCH;
    se_wr(bus, GENI_I2C_SE_M_CMD0, (GENI_I2C_OP_WRITE << GENI_M_OPCODE_SHIFT) | params);

    for (size_t i = 0; i < len; i += 4u) {
        uint32_t word = 0u;
        for (size_t b = 0; b < 4u && (i + b) < len; ++b)
            word |= ((uint32_t)buf[i + b]) << (b * 8u);
        se_wr(bus, GENI_I2C_SE_TX_FIFOn, word);
    }

    return wait_cmd_done(bus);
}

int elish_geni_i2c_read(struct elish_geni_i2c *bus, uint8_t addr7,
                        uint8_t *buf, size_t len)
{
    if (!bus || !buf || len == 0u || len > 32u)
        return GENI_I2C_ERR_PARAM;

    se_wr(bus, GENI_I2C_SE_M_IRQ_CLEAR, 0xffffffffu);
    se_wr(bus, GENI_I2C_SE_RX_TRANS_LEN, (uint32_t)len);

    uint32_t params = ((uint32_t)(addr7 & 0x7fu) << GENI_I2C_SLV_ADDR_SHIFT);
    se_wr(bus, GENI_I2C_SE_M_CMD0, (GENI_I2C_OP_READ << GENI_M_OPCODE_SHIFT) | params);

    int rc = wait_cmd_done(bus);
    if (rc != 0)
        return rc;

    size_t got = 0u;
    size_t words_needed = (len + 3u) / 4u;
    for (size_t w = 0; w < words_needed; ++w) {
        uint32_t rxfs = se_rd(bus, GENI_I2C_SE_RX_FIFO_STATUS);
        if ((rxfs & GENI_RX_FIFO_WC_MASK) == 0u)
            break;
        uint32_t word = se_rd(bus, GENI_I2C_SE_RX_FIFOn);
        for (size_t b = 0; b < 4u && got < len; ++b)
            buf[got++] = (uint8_t)((word >> (b * 8u)) & 0xffu);
    }
    return (got == len) ? 0 : GENI_I2C_ERR_IO;
}

int elish_geni_i2c_reg_write8(struct elish_geni_i2c *bus, uint8_t addr7,
                              uint8_t reg, uint8_t val)
{
    uint8_t pkt[2] = { reg, val };
    return elish_geni_i2c_write(bus, addr7, pkt, sizeof(pkt), 0);
}

int elish_geni_i2c_reg_read(struct elish_geni_i2c *bus, uint8_t addr7,
                            uint8_t reg, uint8_t *buf, size_t len)
{
    int rc = elish_geni_i2c_write(bus, addr7, &reg, 1u, 1);
    if (rc != 0)
        return rc;
    return elish_geni_i2c_read(bus, addr7, buf, len);
}

int elish_geni_i2c_reg_read16_le(struct elish_geni_i2c *bus, uint8_t addr7,
                                 uint8_t reg, uint16_t *out)
{
    if (!out)
        return GENI_I2C_ERR_PARAM;
    uint8_t raw[2] = { 0u, 0u };
    int rc = elish_geni_i2c_reg_read(bus, addr7, reg, raw, sizeof(raw));
    if (rc != 0)
        return rc;
    *out = (uint16_t)((uint16_t)raw[0] | ((uint16_t)raw[1] << 8));
    return 0;
}
