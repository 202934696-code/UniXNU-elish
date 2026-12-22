// SPDX-License-Identifier: BSD-2-Clause-Patent
// Cirrus Logic CS35L41 smart speaker amplifier driver layer for enuma (Xiaomi Pad 5 Pro 5G, SM8250-AC).
// Hardware: 8x CS35L41 across QUPv3 wrap0 SE1 (i2c@984000, 0x40..0x43) and SE3 (i2c@98c000, 0x40..0x43),
//           routed over Tertiary TDM (TLMM WEST GPIO 133/134/135/137).
#ifndef ENUMA_CS35L41_AMP_H
#define ENUMA_CS35L41_AMP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ENUMA_CS35L41_COUNT             8u
#define ENUMA_CS35L41_BUS_SOUTH         0u  // i2c@984000 (QUPv3 wrap0 SE1)
#define ENUMA_CS35L41_BUS_NORTH         1u  // i2c@98c000 (QUPv3 wrap0 SE3)

enum cs35l41_tlmm_tile {
    CS35L41_TLMM_WEST  = 0,  // 0x0F100000
    CS35L41_TLMM_SOUTH = 1,  // 0x0F500000
    CS35L41_TLMM_NORTH = 2,  // 0x0F900000
};

// CS35L41 32-bit register addresses (Big-Endian on I2C wire).
#define CS35L41_REG_DEVID               0x00000000u
#define CS35L41_REG_REVID               0x00000004u
#define CS35L41_REG_FABID               0x00000008u
#define CS35L41_REG_RELID               0x0000000Cu
#define CS35L41_REG_SFT_RESET           0x00000020u

#define CS35L41_REG_PWR_CTRL1           0x00002014u
#define CS35L41_REG_PWR_CTRL2           0x00002018u
#define CS35L41_REG_PWR_CTRL3           0x0000201Cu

#define CS35L41_REG_PLL_CLK_CTRL        0x00002C04u
#define CS35L41_REG_DSP_CLK_CTRL        0x00002C08u
#define CS35L41_REG_GLOBAL_CLK_CTRL     0x00002C0Cu

#define CS35L41_REG_DTEMP_WARN_THLD     0x00003018u

#define CS35L41_REG_BSTCVRT_VCTRL1      0x00003800u
#define CS35L41_REG_BSTCVRT_VCTRL2      0x00003804u
#define CS35L41_REG_BSTCVRT_PEAK_CUR    0x0000380Cu

#define CS35L41_REG_ASP_ENABLES1        0x00004800u
#define CS35L41_REG_ASP_CONTROL1        0x00004804u
#define CS35L41_REG_ASP_CONTROL2        0x00004808u
#define CS35L41_REG_ASP_CONTROL3        0x0000480Cu
#define CS35L41_REG_ASP_FRAME_CONTROL1  0x00004810u
#define CS35L41_REG_ASP_FRAME_CONTROL5  0x00004820u
#define CS35L41_REG_ASP_DATA_CONTROL1   0x00004830u
#define CS35L41_REG_ASP_DATA_CONTROL5   0x00004840u

#define CS35L41_REG_DAC_PCM1_SRC        0x00004C00u
#define CS35L41_REG_AMP_DIG_VOL_CTRL    0x00006000u
#define CS35L41_REG_AMP_GAIN_CTRL       0x0000600Cu

#define CS35L41_REG_GPIO_PAD_CONTROL    0x0000C004u
#define CS35L41_REG_GPIO2_CTRL1         0x0000C018u

#define CS35L41_REG_IRQ1_STATUS1        0x00010008u
#define CS35L41_REG_IRQ1_STATUS4        0x00010014u
#define CS35L41_REG_IRQ1_MASK1          0x00010020u

#define CS35L41_DEVID_MASK              0x00FFFFFFu
#define CS35L41_CHIP_ID                 0x00035A40u
#define CS35L41_SFT_RESET_VAL           0x5A000000u
#define CS35L41_OTP_BOOT_DONE_BIT       (1u << 1)

// PWR_CTRL1 / PWR_CTRL2 bits
#define CS35L41_GLOBAL_EN_MASK          (1u << 0)
#define CS35L41_BST_EN_MASK             (0x3u << 4)
#define CS35L41_BST_EN_ENABLE           (0x2u << 4)
#define CS35L41_AMP_EN_MASK             (1u << 0)

// PLL_CLK_CTRL / GLOBAL_CLK_CTRL bits
#define CS35L41_PLL_OPENLOOP_BIT        (1u << 11)
#define CS35L41_PLL_REFCLK_EN_BIT       (1u << 10)
#define CS35L41_PLL_REFCLK_FREQ_MASK    (0x3Fu << 3)
#define CS35L41_PLL_REFCLK_SEL_MASK     (0x7u << 0)
#define CS35L41_PLL_REFCLK_12P288MHZ    0x1Cu
#define CS35L41_PLL_REFCLK_1P536MHZ     0x09u
#define CS35L41_GLOBAL_FS_MASK          0x1Fu
#define CS35L41_PLL_MODE_MASK           (0x3u << 8)
#define CS35L41_PLL_MODE_NORMAL         (0x0u << 8)

// IRQ1_MASK1 / STATUS1 fault bits (0 = unmasked)
#define CS35L41_IRQ1_AMP_SHORT_ERR      (1u << 31)
#define CS35L41_IRQ1_BST_OVP_ERR        (1u << 7)
#define CS35L41_IRQ1_BST_SHORT_ERR      (1u << 6)
#define CS35L41_IRQ1_TEMP_ERR           (1u << 2)
#define CS35L41_IRQ1_TEMP_WARN          (1u << 1)
#define CS35L41_IRQ1_FAULT_MASK         (CS35L41_IRQ1_AMP_SHORT_ERR | \
                                         CS35L41_IRQ1_BST_OVP_ERR | \
                                         CS35L41_IRQ1_BST_SHORT_ERR | \
                                         CS35L41_IRQ1_TEMP_ERR | \
                                         CS35L41_IRQ1_TEMP_WARN)

// ASP_ENABLES1 bits
#define CS35L41_ASP_TX1_EN              (1u << 0)
#define CS35L41_ASP_TX2_EN              (1u << 1)
#define CS35L41_ASP_RX1_EN              (1u << 16)

// ASP_CONTROL2 format values (bits 10:8 = ASP_FMT)
#define CS35L41_ASP_FMT_TDM             0u
#define CS35L41_ASP_FMT_I2S             2u

// Digital volume: 0x000 = 0 dB, 0.125 dB/step (11-bit two's complement in bits 13:3).
#define CS35L41_VOL_STEP_MIN            (-816)
#define CS35L41_VOL_STEP_MAX            96
#define CS35L41_VOL_MUTE_RAW            0x400u

// Error codes
#define CS35L41_OK                      0
#define CS35L41_ERR_PARAM               (-22)
#define CS35L41_ERR_IO                  (-5)
#define CS35L41_ERR_ID                  (-19)
#define CS35L41_ERR_TIMEOUT             (-110)

struct cs35l41_bus_ops {
    void *ctx;
    int (*i2c_write)(void *ctx, uint8_t bus_id, uint8_t addr7,
                     const uint8_t *buf, size_t len, int stop_stretch);
    int (*i2c_read)(void *ctx, uint8_t bus_id, uint8_t addr7,
                    uint8_t *buf, size_t len);
    int (*gpio_set_output)(void *ctx, enum cs35l41_tlmm_tile tile,
                           uint8_t gpio, int level);
    void (*delay_us)(void *ctx, unsigned us);
};

struct cs35l41_board_desc {
    const char *prefix;             // e.g. "BRH", "BLH", "BRL", "BLL", "TRH", "TLH", "TRL", "TLL"
    uint8_t bus_id;                 // ENUMA_CS35L41_BUS_SOUTH or ENUMA_CS35L41_BUS_NORTH
    uint8_t i2c_addr;               // 0x40..0x43
    uint8_t reset_gpio;             // TLMM GPIO number from fdt-live.dts
    enum cs35l41_tlmm_tile reset_tile; // SM8250 TLMM tile owning reset_gpio
    uint8_t irq_gpio;               // TLMM GPIO number from fdt-live.dts
    uint8_t tdm_rx_slot;            // 0..7 (discrete 8-channel TDM)
    uint8_t tdm_tx_slot;            // 0..7 (IV-sense feedback slot)
    uint8_t right_channel;          // 1 if cirrus,right-channel-amp
};

struct cs35l41_amp {
    struct cs35l41_board_desc board;
    const struct cs35l41_bus_ops *bus;
    uint32_t dev_id;
    uint32_t rev_id;
    uint16_t boost_peak_ma;         // 4000 mA from DTS
    uint16_t boost_ind_nh;          // 1000 nH from DTS
    uint8_t boost_cap_uf;           // 15 uF from DTS
    uint8_t temp_warn_thresh;       // 3 from DTS
    uint8_t asp_sdout_hiz;          // 3 from DTS
    uint8_t probed;
    uint8_t muted;
    uint8_t powered;
    uint8_t stereo_mode;            // 0 = discrete 8-slot TDM (0..7), 1 = stereo L/R slot binding
    int16_t vol_db_q8;              // signed Q8.8 dB
};

extern const struct cs35l41_board_desc enuma_cs35l41_board_table[ENUMA_CS35L41_COUNT];

// Low-level 32-bit Big-Endian register I/O (with stop_stretch=1 on read address phase).
int cs35l41_reg_read32(const struct cs35l41_amp *amp, uint32_t reg, uint32_t *out_val);
int cs35l41_reg_write32(const struct cs35l41_amp *amp, uint32_t reg, uint32_t val);
int cs35l41_reg_update_bits(const struct cs35l41_amp *amp, uint32_t reg,
                            uint32_t mask, uint32_t val);

// Hardware reset release for all 8 amps
int cs35l41_array_release_resets(const struct cs35l41_bus_ops *bus);

// Single-amp operations.
void cs35l41_init_defaults(struct cs35l41_amp *amp,
                           const struct cs35l41_board_desc *board,
                           const struct cs35l41_bus_ops *bus);
int cs35l41_probe(struct cs35l41_amp *amp);
int cs35l41_configure_clocks(struct cs35l41_amp *amp, uint32_t sample_rate_hz,
                             uint8_t nslots, uint8_t slot_width_bits);
int cs35l41_configure_boost_and_gpio(struct cs35l41_amp *amp);
int cs35l41_configure_thermal_and_irq(struct cs35l41_amp *amp);
int cs35l41_configure_tdm(struct cs35l41_amp *amp, uint32_t sample_rate_hz,
                          uint8_t slot_width_bits, uint8_t word_width_bits);
int cs35l41_read_irq_status(const struct cs35l41_amp *amp, uint32_t *out_status1);
int cs35l41_clear_irq_status(const struct cs35l41_amp *amp, uint32_t mask);
int cs35l41_set_volume_db_q8(struct cs35l41_amp *amp, int16_t db_q8);
int cs35l41_set_mute(struct cs35l41_amp *amp, int mute);
int cs35l41_set_power(struct cs35l41_amp *amp, int enable);

// 8-amp array helpers.
int cs35l41_array_init_and_probe(struct cs35l41_amp amps[ENUMA_CS35L41_COUNT],
                                 const struct cs35l41_bus_ops *bus,
                                 unsigned *probed_count);
int cs35l41_array_configure_all(struct cs35l41_amp amps[ENUMA_CS35L41_COUNT],
                                uint32_t sample_rate_hz,
                                uint8_t slot_width_bits,
                                uint8_t word_width_bits);
int cs35l41_array_set_volume_db_q8(struct cs35l41_amp amps[ENUMA_CS35L41_COUNT],
                                   int16_t db_q8);
int cs35l41_array_set_mute(struct cs35l41_amp amps[ENUMA_CS35L41_COUNT], int mute);
int cs35l41_array_set_power(struct cs35l41_amp amps[ENUMA_CS35L41_COUNT], int enable);

#ifdef __cplusplus
}
#endif

#endif // ENUMA_CS35L41_AMP_H
