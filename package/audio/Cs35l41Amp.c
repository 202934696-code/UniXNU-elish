// SPDX-License-Identifier: BSD-2-Clause-Patent
// Cirrus Logic CS35L41 smart speaker amplifier driver layer for enuma (Xiaomi Pad 5 Pro 5G, SM8250-AC).
#include "Cs35l41Amp.h"
#include <string.h>

// Exact 8-amp board mapping from enuma fdt-live.dts:
//   i2c@984000 (wrap0 SE1): BRH@40, BLH@41 (right_channel), BRL@42, BLL@43
//   i2c@98c000 (wrap0 SE3): TRH@40, TLH@41, TLL@42 (right_channel), TRL@43
const struct cs35l41_board_desc enuma_cs35l41_board_table[ENUMA_CS35L41_COUNT] = {
    { "BRH", ENUMA_CS35L41_BUS_SOUTH, 0x40u,  6u,  CS35L41_TLMM_NORTH,   7u, 0u, 0u, 0u },
    { "BLH", ENUMA_CS35L41_BUS_SOUTH, 0x41u, 62u,  CS35L41_TLMM_SOUTH,  67u, 1u, 1u, 1u },
    { "BRL", ENUMA_CS35L41_BUS_SOUTH, 0x42u, 69u,  CS35L41_TLMM_SOUTH, 100u, 2u, 2u, 0u },
    { "BLL", ENUMA_CS35L41_BUS_SOUTH, 0x43u, 49u,  CS35L41_TLMM_SOUTH, 126u, 3u, 3u, 0u },
    { "TRH", ENUMA_CS35L41_BUS_NORTH, 0x40u, 50u,  CS35L41_TLMM_SOUTH,  27u, 4u, 4u, 0u },
    { "TLH", ENUMA_CS35L41_BUS_NORTH, 0x41u, 78u,  CS35L41_TLMM_SOUTH,  92u, 5u, 5u, 0u },
    { "TLL", ENUMA_CS35L41_BUS_NORTH, 0x42u, 30u,  CS35L41_TLMM_SOUTH, 112u, 6u, 6u, 1u },
    { "TRL", ENUMA_CS35L41_BUS_NORTH, 0x43u, 144u, CS35L41_TLMM_WEST,  129u, 7u, 7u, 0u },
};

static void put_be32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)((v >> 24) & 0xFFu);
    dst[1] = (uint8_t)((v >> 16) & 0xFFu);
    dst[2] = (uint8_t)((v >> 8) & 0xFFu);
    dst[3] = (uint8_t)(v & 0xFFu);
}

static uint32_t get_be32(const uint8_t *src)
{
    return ((uint32_t)src[0] << 24) |
           ((uint32_t)src[1] << 16) |
           ((uint32_t)src[2] << 8) |
           (uint32_t)src[3];
}

static int validate_amp(const struct cs35l41_amp *amp)
{
    if (!amp || !amp->bus || !amp->bus->i2c_write || !amp->bus->i2c_read) {
        return CS35L41_ERR_PARAM;
    }
    if (amp->board.i2c_addr < 0x40u || amp->board.i2c_addr > 0x43u) {
        return CS35L41_ERR_PARAM;
    }
    return CS35L41_OK;
}

int cs35l41_reg_read32(const struct cs35l41_amp *amp, uint32_t reg, uint32_t *out_val)
{
    uint8_t addr_buf[4];
    uint8_t val_buf[4];
    int rc = validate_amp(amp);
    if (rc != CS35L41_OK || !out_val) {
        return CS35L41_ERR_PARAM;
    }
    put_be32(addr_buf, reg);
    rc = amp->bus->i2c_write(amp->bus->ctx, amp->board.bus_id,
                             amp->board.i2c_addr, addr_buf, sizeof(addr_buf), 1);
    if (rc != 0) {
        return CS35L41_ERR_IO;
    }
    rc = amp->bus->i2c_read(amp->bus->ctx, amp->board.bus_id,
                            amp->board.i2c_addr, val_buf, sizeof(val_buf));
    if (rc != 0) {
        return CS35L41_ERR_IO;
    }
    *out_val = get_be32(val_buf);
    return CS35L41_OK;
}

int cs35l41_reg_write32(const struct cs35l41_amp *amp, uint32_t reg, uint32_t val)
{
    uint8_t pkt[8];
    int rc = validate_amp(amp);
    if (rc != CS35L41_OK) {
        return rc;
    }
    put_be32(&pkt[0], reg);
    put_be32(&pkt[4], val);
    rc = amp->bus->i2c_write(amp->bus->ctx, amp->board.bus_id,
                             amp->board.i2c_addr, pkt, sizeof(pkt), 0);
    return (rc == 0) ? CS35L41_OK : CS35L41_ERR_IO;
}

int cs35l41_reg_update_bits(const struct cs35l41_amp *amp, uint32_t reg,
                            uint32_t mask, uint32_t val)
{
    uint32_t cur = 0;
    int rc = cs35l41_reg_read32(amp, reg, &cur);
    if (rc != CS35L41_OK) {
        return rc;
    }
    uint32_t next = (cur & ~mask) | (val & mask);
    if (next == cur) {
        return CS35L41_OK;
    }
    return cs35l41_reg_write32(amp, reg, next);
}

void cs35l41_init_defaults(struct cs35l41_amp *amp,
                           const struct cs35l41_board_desc *board,
                           const struct cs35l41_bus_ops *bus)
{
    if (!amp || !board) {
        return;
    }
    memset(amp, 0, sizeof(*amp));
    amp->board = *board;
    amp->bus = bus;
    amp->boost_peak_ma = 4000u;
    amp->boost_ind_nh = 1000u;
    amp->boost_cap_uf = 15u;
    amp->temp_warn_thresh = 3u;
    amp->asp_sdout_hiz = 3u;
    amp->muted = 1u;
    amp->stereo_mode = 0u;
    amp->vol_db_q8 = (int16_t)(-12 * 256); // -12.0 dB safe initial level
}

int cs35l41_probe(struct cs35l41_amp *amp)
{
    uint32_t devid = 0;
    uint32_t revid = 0;
    uint32_t irq_sts = 0;
    int rc = validate_amp(amp);
    if (rc != CS35L41_OK) {
        return rc;
    }

    rc = cs35l41_reg_read32(amp, CS35L41_REG_DEVID, &devid);
    if (rc != CS35L41_OK) {
        return rc;
    }
    if ((devid & CS35L41_DEVID_MASK) != CS35L41_CHIP_ID) {
        amp->probed = 0u;
        return CS35L41_ERR_ID;
    }

    rc = cs35l41_reg_read32(amp, CS35L41_REG_REVID, &revid);
    if (rc != CS35L41_OK) {
        return rc;
    }

    // Soft reset to known baseline and wait for OTP_BOOT_DONE.
    rc = cs35l41_reg_write32(amp, CS35L41_REG_SFT_RESET, CS35L41_SFT_RESET_VAL);
    if (rc != CS35L41_OK) {
        return rc;
    }
    if (amp->bus->delay_us) {
        amp->bus->delay_us(amp->bus->ctx, 3000u);
    }

    int boot_ok = 0;
    for (unsigned i = 0; i < 20u; ++i) {
        rc = cs35l41_reg_read32(amp, CS35L41_REG_IRQ1_STATUS4, &irq_sts);
        if (rc == CS35L41_OK && (irq_sts & CS35L41_OTP_BOOT_DONE_BIT)) {
            boot_ok = 1;
            break;
        }
        if (amp->bus->delay_us) {
            amp->bus->delay_us(amp->bus->ctx, 1000u);
        }
    }
    if (!boot_ok) {
        return CS35L41_ERR_TIMEOUT;
    }

    amp->dev_id = devid;
    amp->rev_id = revid;
    amp->probed = 1u;
    amp->powered = 0u;
    return CS35L41_OK;
}

static uint32_t sample_rate_to_fs_code(uint32_t sample_rate_hz)
{
    switch (sample_rate_hz) {
    case 44100u: return 0x0Bu;
    case 48000u: return 0x0Cu;
    case 96000u: return 0x0Eu;
    default:     return 0xFFu;
    }
}

static uint32_t bclk_hz_to_pll_refclk_code(uint32_t bclk_hz)
{
    switch (bclk_hz) {
    case 1536000u:  return CS35L41_PLL_REFCLK_1P536MHZ;
    case 3072000u:  return 0x11u;
    case 6144000u:  return 0x16u;
    case 12288000u: return CS35L41_PLL_REFCLK_12P288MHZ;
    default:        return 0xFFu;
    }
}

int cs35l41_configure_clocks(struct cs35l41_amp *amp, uint32_t sample_rate_hz,
                             uint8_t nslots, uint8_t slot_width_bits)
{
    int rc = validate_amp(amp);
    if (rc != CS35L41_OK || !amp->probed) {
        return CS35L41_ERR_PARAM;
    }
    uint32_t fs_code = sample_rate_to_fs_code(sample_rate_hz);
    if (fs_code == 0xFFu || nslots == 0u || slot_width_bits == 0u) {
        return CS35L41_ERR_PARAM;
    }
    uint32_t bclk_hz = sample_rate_hz * (uint32_t)nslots * (uint32_t)slot_width_bits;
    uint32_t refclk_code = bclk_hz_to_pll_refclk_code(bclk_hz);
    if (refclk_code == 0xFFu) {
        return CS35L41_ERR_PARAM;
    }

    // PLL_CLK_CTRL: closed-loop PLL driven by BCLK (refclk_sel = 0), refclk enabled.
    uint32_t pll_val = CS35L41_PLL_REFCLK_EN_BIT | ((refclk_code & 0x3Fu) << 3);
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_PLL_CLK_CTRL,
                                 CS35L41_PLL_OPENLOOP_BIT | CS35L41_PLL_REFCLK_EN_BIT |
                                 CS35L41_PLL_REFCLK_FREQ_MASK | CS35L41_PLL_REFCLK_SEL_MASK,
                                 pll_val);
    if (rc != CS35L41_OK) return rc;

    // GLOBAL_CLK_CTRL: set GLOBAL_FS and normal PLL mode.
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_GLOBAL_CLK_CTRL,
                                 CS35L41_GLOBAL_FS_MASK | CS35L41_PLL_MODE_MASK,
                                 fs_code | CS35L41_PLL_MODE_NORMAL);
    if (rc != CS35L41_OK) return rc;

    // DSP_CLK_CTRL: enable internal DSP clock divider (default 1:1).
    return cs35l41_reg_update_bits(amp, CS35L41_REG_DSP_CLK_CTRL, 0x3u, 0x0u);
}

static uint32_t boost_peak_ma_to_reg(uint16_t peak_ma)
{
    if (peak_ma < 1600u) peak_ma = 1600u;
    if (peak_ma > 4500u) peak_ma = 4500u;
    return (uint32_t)((peak_ma - 1600u) / 50u) & 0x3Fu;
}

int cs35l41_configure_boost_and_gpio(struct cs35l41_amp *amp)
{
    int rc = validate_amp(amp);
    if (rc != CS35L41_OK || !amp->probed) {
        return CS35L41_ERR_PARAM;
    }

    uint32_t peak_code = boost_peak_ma_to_reg(amp->boost_peak_ma);
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_BSTCVRT_PEAK_CUR, 0x3Fu, peak_code);
    if (rc != CS35L41_OK) return rc;

    // Class-H boost converter target voltage control (5.0V headroom baseline).
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_BSTCVRT_VCTRL1, 0xFFu, 0x28u);
    if (rc != CS35L41_OK) return rc;

    // GPIO2 configured as output with src-select = 4 (from fdt-live.dts cirrus,gpio-config2).
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_GPIO_PAD_CONTROL, (1u << 1), (1u << 1));
    if (rc != CS35L41_OK) return rc;
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_GPIO2_CTRL1, 0x1Fu, 0x04u);
    if (rc != CS35L41_OK) return rc;

    // ASP SDOUT Hi-Z in unused TDM slots (cirrus,asp-sdout-hiz = 3).
    uint32_t hiz_bits = (uint32_t)(amp->asp_sdout_hiz & 0x3u);
    return cs35l41_reg_update_bits(amp, CS35L41_REG_ASP_CONTROL3, 0x3u, hiz_bits);
}

int cs35l41_configure_thermal_and_irq(struct cs35l41_amp *amp)
{
    int rc = validate_amp(amp);
    if (rc != CS35L41_OK || !amp->probed) {
        return CS35L41_ERR_PARAM;
    }

    // Program die temperature warning threshold (3 = 125C from fdt-live.dts).
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_DTEMP_WARN_THLD,
                                 0x7u, (uint32_t)(amp->temp_warn_thresh & 0x7u));
    if (rc != CS35L41_OK) return rc;

    // Clear any latched status flags, then unmask thermal/boost/short-circuit IRQs (0 = unmasked).
    rc = cs35l41_reg_write32(amp, CS35L41_REG_IRQ1_STATUS1, CS35L41_IRQ1_FAULT_MASK);
    if (rc != CS35L41_OK) return rc;

    return cs35l41_reg_update_bits(amp, CS35L41_REG_IRQ1_MASK1,
                                   CS35L41_IRQ1_FAULT_MASK, 0u);
}

int cs35l41_read_irq_status(const struct cs35l41_amp *amp, uint32_t *out_status1)
{
    return cs35l41_reg_read32(amp, CS35L41_REG_IRQ1_STATUS1, out_status1);
}

int cs35l41_clear_irq_status(const struct cs35l41_amp *amp, uint32_t mask)
{
    return cs35l41_reg_write32(amp, CS35L41_REG_IRQ1_STATUS1, mask);
}

int cs35l41_configure_tdm(struct cs35l41_amp *amp, uint32_t sample_rate_hz,
                          uint8_t slot_width_bits, uint8_t word_width_bits)
{
    int rc = validate_amp(amp);
    if (rc != CS35L41_OK || !amp->probed) {
        return CS35L41_ERR_PARAM;
    }
    if (amp->board.tdm_rx_slot >= 8u || amp->board.tdm_tx_slot >= 8u) {
        return CS35L41_ERR_PARAM;
    }
    if (sample_rate_to_fs_code(sample_rate_hz) == 0xFFu) {
        return CS35L41_ERR_PARAM;
    }
    if (slot_width_bits != 16u && slot_width_bits != 24u && slot_width_bits != 32u) {
        return CS35L41_ERR_PARAM;
    }
    if (word_width_bits != 16u && word_width_bits != 24u && word_width_bits != 32u) {
        return CS35L41_ERR_PARAM;
    }
    if (word_width_bits > slot_width_bits) {
        return CS35L41_ERR_PARAM;
    }

    // ASP_CONTROL1: BCLK frequency code (0x24 = 12.288 MHz for 48kHz*8*32).
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_ASP_CONTROL1, 0x3Fu, 0x24u);
    if (rc != CS35L41_OK) return rc;

    // ASP_CONTROL2: TDM format (0), RX/TX width in bits [31:24] / [23:16].
    uint32_t asp_ctrl2 = ((uint32_t)slot_width_bits << 24) |
                         ((uint32_t)slot_width_bits << 16) |
                         (CS35L41_ASP_FMT_TDM << 8);
    rc = cs35l41_reg_write32(amp, CS35L41_REG_ASP_CONTROL2, asp_ctrl2);
    if (rc != CS35L41_OK) return rc;

    // ASP_DATA_CONTROL1/5: PCM word width.
    uint32_t width_val = ((uint32_t)(word_width_bits - 1u) & 0x3Fu);
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_ASP_DATA_CONTROL1, 0x3Fu, width_val);
    if (rc != CS35L41_OK) return rc;
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_ASP_DATA_CONTROL5, 0x3Fu, width_val);
    if (rc != CS35L41_OK) return rc;

    // Discrete 8-slot TDM (0..7) or stereo L/R channel binding via DTS right_channel.
    uint8_t rx_slot = amp->stereo_mode ? (amp->board.right_channel ? 1u : 0u)
                                       : amp->board.tdm_rx_slot;
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_ASP_FRAME_CONTROL5,
                                 0x3Fu, (uint32_t)rx_slot);
    if (rc != CS35L41_OK) return rc;
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_ASP_FRAME_CONTROL1,
                                 0x3Fu, (uint32_t)amp->board.tdm_tx_slot);
    if (rc != CS35L41_OK) return rc;

    // Route DAC PCM1 input from ASP RX1 (0x08) and enable zero-cross gain (17.5 dB = 0x0E << 5).
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_DAC_PCM1_SRC, 0x3Fu, 0x08u);
    if (rc != CS35L41_OK) return rc;
    rc = cs35l41_reg_update_bits(amp, CS35L41_REG_AMP_GAIN_CTRL,
                                 0x3FFu, (0x0Eu << 5) | (1u << 0));
    if (rc != CS35L41_OK) return rc;

    // Enable ASP RX1 and TX1.
    return cs35l41_reg_update_bits(amp, CS35L41_REG_ASP_ENABLES1,
                                   CS35L41_ASP_RX1_EN | CS35L41_ASP_TX1_EN,
                                   CS35L41_ASP_RX1_EN | CS35L41_ASP_TX1_EN);
}

static uint32_t encode_vol_q8_to_reg(int16_t db_q8)
{
    int32_t steps = (db_q8 >= 0) ? ((db_q8 + 16) / 32) : ((db_q8 - 16) / 32);
    if (steps < CS35L41_VOL_STEP_MIN) steps = CS35L41_VOL_STEP_MIN;
    if (steps > CS35L41_VOL_STEP_MAX) steps = CS35L41_VOL_STEP_MAX;
    uint32_t raw11 = (uint32_t)steps & 0x7FFu;
    return (raw11 << 3);
}

int cs35l41_set_volume_db_q8(struct cs35l41_amp *amp, int16_t db_q8)
{
    int rc = validate_amp(amp);
    if (rc != CS35L41_OK || !amp->probed) {
        return CS35L41_ERR_PARAM;
    }
    amp->vol_db_q8 = db_q8;
    if (amp->muted) {
        return CS35L41_OK;
    }
    uint32_t reg_val = encode_vol_q8_to_reg(db_q8);
    return cs35l41_reg_update_bits(amp, CS35L41_REG_AMP_DIG_VOL_CTRL,
                                   (0x7FFu << 3), reg_val);
}

int cs35l41_set_mute(struct cs35l41_amp *amp, int mute)
{
    int rc = validate_amp(amp);
    if (rc != CS35L41_OK || !amp->probed) {
        return CS35L41_ERR_PARAM;
    }
    amp->muted = mute ? 1u : 0u;
    uint32_t reg_val = amp->muted ? (CS35L41_VOL_MUTE_RAW << 3)
                                  : encode_vol_q8_to_reg(amp->vol_db_q8);
    return cs35l41_reg_update_bits(amp, CS35L41_REG_AMP_DIG_VOL_CTRL,
                                   (0x7FFu << 3), reg_val);
}

int cs35l41_set_power(struct cs35l41_amp *amp, int enable)
{
    int rc = validate_amp(amp);
    if (rc != CS35L41_OK || !amp->probed) {
        return CS35L41_ERR_PARAM;
    }
    if (enable) {
        rc = cs35l41_reg_update_bits(amp, CS35L41_REG_PWR_CTRL2,
                                     CS35L41_BST_EN_MASK | CS35L41_AMP_EN_MASK,
                                     CS35L41_BST_EN_ENABLE | CS35L41_AMP_EN_MASK);
        if (rc != CS35L41_OK) return rc;
        rc = cs35l41_reg_update_bits(amp, CS35L41_REG_PWR_CTRL1,
                                     CS35L41_GLOBAL_EN_MASK, CS35L41_GLOBAL_EN_MASK);
        if (rc != CS35L41_OK) return rc;
        amp->powered = 1u;
    } else {
        rc = cs35l41_reg_update_bits(amp, CS35L41_REG_PWR_CTRL1,
                                     CS35L41_GLOBAL_EN_MASK, 0u);
        if (rc != CS35L41_OK) return rc;
        rc = cs35l41_reg_update_bits(amp, CS35L41_REG_PWR_CTRL2,
                                     CS35L41_BST_EN_MASK | CS35L41_AMP_EN_MASK, 0u);
        if (rc != CS35L41_OK) return rc;
        amp->powered = 0u;
    }
    return CS35L41_OK;
}

int cs35l41_array_release_resets(const struct cs35l41_bus_ops *bus)
{
    if (!bus || !bus->gpio_set_output) {
        return CS35L41_ERR_PARAM;
    }
    for (unsigned i = 0; i < ENUMA_CS35L41_COUNT; ++i) {
        const struct cs35l41_board_desc *b = &enuma_cs35l41_board_table[i];
        int rc = bus->gpio_set_output(bus->ctx, b->reset_tile, b->reset_gpio, 0);
        if (rc != 0) return CS35L41_ERR_IO;
    }
    if (bus->delay_us) {
        bus->delay_us(bus->ctx, 2000u);
    }
    for (unsigned i = 0; i < ENUMA_CS35L41_COUNT; ++i) {
        const struct cs35l41_board_desc *b = &enuma_cs35l41_board_table[i];
        int rc = bus->gpio_set_output(bus->ctx, b->reset_tile, b->reset_gpio, 1);
        if (rc != 0) return CS35L41_ERR_IO;
    }
    if (bus->delay_us) {
        bus->delay_us(bus->ctx, 3000u);
    }
    return CS35L41_OK;
}

int cs35l41_array_init_and_probe(struct cs35l41_amp amps[ENUMA_CS35L41_COUNT],
                                 const struct cs35l41_bus_ops *bus,
                                 unsigned *probed_count)
{
    if (!amps || !bus) {
        return CS35L41_ERR_PARAM;
    }
    unsigned ok = 0;
    int first_err = CS35L41_OK;
    for (unsigned i = 0; i < ENUMA_CS35L41_COUNT; ++i) {
        cs35l41_init_defaults(&amps[i], &enuma_cs35l41_board_table[i], bus);
        int rc = cs35l41_probe(&amps[i]);
        if (rc == CS35L41_OK) {
            ok++;
        } else if (first_err == CS35L41_OK) {
            first_err = rc;
        }
    }
    if (probed_count) {
        *probed_count = ok;
    }
    return (ok == ENUMA_CS35L41_COUNT) ? CS35L41_OK : first_err;
}

int cs35l41_array_configure_all(struct cs35l41_amp amps[ENUMA_CS35L41_COUNT],
                                uint32_t sample_rate_hz,
                                uint8_t slot_width_bits,
                                uint8_t word_width_bits)
{
    if (!amps) return CS35L41_ERR_PARAM;
    for (unsigned i = 0; i < ENUMA_CS35L41_COUNT; ++i) {
        int rc = cs35l41_configure_clocks(&amps[i], sample_rate_hz,
                                          ENUMA_CS35L41_COUNT, slot_width_bits);
        if (rc != CS35L41_OK) return rc;
        rc = cs35l41_configure_boost_and_gpio(&amps[i]);
        if (rc != CS35L41_OK) return rc;
        rc = cs35l41_configure_thermal_and_irq(&amps[i]);
        if (rc != CS35L41_OK) return rc;
        rc = cs35l41_configure_tdm(&amps[i], sample_rate_hz, slot_width_bits, word_width_bits);
        if (rc != CS35L41_OK) return rc;
    }
    return CS35L41_OK;
}

int cs35l41_array_set_volume_db_q8(struct cs35l41_amp amps[ENUMA_CS35L41_COUNT],
                                   int16_t db_q8)
{
    if (!amps) return CS35L41_ERR_PARAM;
    for (unsigned i = 0; i < ENUMA_CS35L41_COUNT; ++i) {
        int rc = cs35l41_set_volume_db_q8(&amps[i], db_q8);
        if (rc != CS35L41_OK) return rc;
    }
    return CS35L41_OK;
}

int cs35l41_array_set_mute(struct cs35l41_amp amps[ENUMA_CS35L41_COUNT], int mute)
{
    if (!amps) return CS35L41_ERR_PARAM;
    for (unsigned i = 0; i < ENUMA_CS35L41_COUNT; ++i) {
        int rc = cs35l41_set_mute(&amps[i], mute);
        if (rc != CS35L41_OK) return rc;
    }
    return CS35L41_OK;
}

int cs35l41_array_set_power(struct cs35l41_amp amps[ENUMA_CS35L41_COUNT], int enable)
{
    if (!amps) return CS35L41_ERR_PARAM;
    for (unsigned i = 0; i < ENUMA_CS35L41_COUNT; ++i) {
        int rc = cs35l41_set_power(&amps[i], enable);
        if (rc != CS35L41_OK) return rc;
    }
    return CS35L41_OK;
}
