// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal polled-FIFO 8-bit I2C helper over Qualcomm QUPv3 GENI SE for enuma (SM8250-AC).
#ifndef ELISH_GENI_I2C_H
#define ELISH_GENI_I2C_H

#include <stddef.h>
#include <stdint.h>

// GENI SE register offsets (matching UniXNU/drivers/QcomGeniSpi/GeniSpi.h).
#define GENI_I2C_SE_STATUS              0x040u
#define GENI_I2C_FW_REVISION_RO         0x068u
#define GENI_I2C_SE_DMA_MODE_EN         0x258u
#define GENI_I2C_SE_TX_PACKING_CFG0     0x260u
#define GENI_I2C_SE_TX_PACKING_CFG1     0x264u
#define GENI_I2C_SE_TX_TRANS_LEN        0x26cu
#define GENI_I2C_SE_RX_TRANS_LEN        0x270u
#define GENI_I2C_SE_RX_PACKING_CFG0     0x284u
#define GENI_I2C_SE_RX_PACKING_CFG1     0x288u
#define GENI_I2C_SE_M_CMD0              0x600u
#define GENI_I2C_SE_M_CMD_CTRL_REG      0x604u
#define GENI_I2C_SE_M_IRQ_STATUS        0x610u
#define GENI_I2C_SE_M_IRQ_EN            0x614u
#define GENI_I2C_SE_M_IRQ_CLEAR         0x618u
#define GENI_I2C_SE_TX_FIFOn            0x700u
#define GENI_I2C_SE_RX_FIFOn            0x780u
#define GENI_I2C_SE_TX_FIFO_STATUS      0x800u
#define GENI_I2C_SE_RX_FIFO_STATUS      0x804u
#define GENI_I2C_SE_TX_WATERMARK_REG    0x80cu
#define GENI_I2C_SE_RX_WATERMARK_REG    0x810u
#define GENI_I2C_SE_IRQ_EN              0xe1cu

// SM8250 GCC QUPv3 clock vote/CBCR offsets (from GCC base 0x00100000).
#define ELISH_GCC_BASE_PHYS             0x00100000ULL
#define ELISH_GCC_SIZE                  0x00080000ULL
#define ELISH_GCC_APCS_CLK_ENA_VOTE_1   0x52008u
#define ELISH_GCC_QUPV3_WRAP0_M_AHB     0x17004u
#define ELISH_GCC_QUPV3_WRAP0_S0_CBCR   0x1701cu
#define ELISH_GCC_QUPV3_WRAP1_M_AHB     0x18004u
#define ELISH_GCC_QUPV3_WRAP1_S0_CBCR   0x1801cu
#define ELISH_GCC_QUPV3_SE_CBCR_STRIDE  0x0012cu

#define GENI_I2C_PROTO_I2C              3u

#define GENI_I2C_ERR_PARAM              (-22)
#define GENI_I2C_ERR_PROTO              (-71)
#define GENI_I2C_ERR_TIMEOUT            (-110)
#define GENI_I2C_ERR_NACK               (-6)
#define GENI_I2C_ERR_IO                 (-5)

struct elish_geni_io {
    void *ctx;
    uint32_t (*rd)(void *ctx, uint32_t reg);
    void (*wr)(void *ctx, uint32_t reg, uint32_t val);
    void (*delay_us)(void *ctx, unsigned us);
};

struct elish_geni_i2c {
    struct elish_geni_io se;
    unsigned poll_limit;
    uint32_t last_irq;
};

int elish_geni_i2c_enable_clocks(const struct elish_geni_io *gcc, unsigned wrap, unsigned se);
int elish_geni_i2c_init(struct elish_geni_i2c *bus);
int elish_geni_i2c_write(struct elish_geni_i2c *bus, uint8_t addr7,
                         const uint8_t *buf, size_t len, int stop_stretch);
int elish_geni_i2c_read(struct elish_geni_i2c *bus, uint8_t addr7,
                        uint8_t *buf, size_t len);
int elish_geni_i2c_reg_write8(struct elish_geni_i2c *bus, uint8_t addr7,
                              uint8_t reg, uint8_t val);
int elish_geni_i2c_reg_read(struct elish_geni_i2c *bus, uint8_t addr7,
                            uint8_t reg, uint8_t *buf, size_t len);
int elish_geni_i2c_reg_read16_le(struct elish_geni_i2c *bus, uint8_t addr7,
                                 uint8_t reg, uint16_t *out);

#endif // ELISH_GENI_I2C_H
