// SPDX-License-Identifier: BSD-2-Clause-Patent
// Novatek NT36523 SPI host-download and 65-byte point-report decoder.
// Protocol flow follows ShengNovatekTouch/NvtProtocol.c (Apache-2.0) adapted for NT36523.
#include "Nvt36523.h"
#include <string.h>

#define EVENT_HOST_CMD         0x50u
#define EVENT_RESET_COMPLETE   0x60u
#define EVENT_FWINFO           0x78u
#define RESET_STATE_INIT       0xA0u
#define RESET_STATE_MAX        0xAFu
#define HOST_CMD_ENABLE_FW_CRC 0xAEu

static int bus_write(struct nvt36523_chip *c, size_t len) {
    if (len > NVT36523_TRANSFER_LEN + 1) return NVT36523_ERR_PARAM;
    c->scratch[0] |= 0x80u;
    return c->bus->xfer(c->bus->ctx, c->scratch, NULL, len) ? NVT36523_ERR_BUS : 0;
}

static void delay_ms(struct nvt36523_chip *c, unsigned ms) {
    if (c->bus->delay_ms) c->bus->delay_ms(c->bus->ctx, ms);
}

int nvt36523_set_page(struct nvt36523_chip *c, uint32_t addr) {
    c->scratch[0] = 0xFFu;
    c->scratch[1] = (uint8_t)((addr >> 15) & 0xFFu);
    c->scratch[2] = (uint8_t)((addr >> 7) & 0xFFu);
    return bus_write(c, 3);
}

int nvt36523_write(struct nvt36523_chip *c, uint32_t addr, const uint8_t *data, size_t len) {
    if (!len || len > NVT36523_TRANSFER_LEN) return NVT36523_ERR_PARAM;
    int r = nvt36523_set_page(c, addr);
    if (r) return r;
    c->scratch[0] = (uint8_t)(addr & 0x7Fu);
    memcpy(c->scratch + 1, data, len);
    return bus_write(c, len + 1);
}

int nvt36523_write_byte(struct nvt36523_chip *c, uint32_t addr, uint8_t value) {
    return nvt36523_write(c, addr, &value, 1);
}

static int read_at(struct nvt36523_chip *c, uint32_t offset7, uint8_t *out, size_t len) {
    if (!len || len > NVT36523_READ_MAX) return NVT36523_ERR_PARAM;
    memset(c->scratch, 0, len + 2);
    c->scratch[0] = (uint8_t)(offset7 & 0x7Fu);
    if (c->bus->xfer(c->bus->ctx, c->scratch, c->rxbuf, len + 2)) return NVT36523_ERR_BUS;
    memcpy(out, c->rxbuf + 2, len);
    return 0;
}

int nvt36523_read(struct nvt36523_chip *c, uint32_t addr, uint8_t *out, size_t len) {
    int r = nvt36523_set_page(c, addr);
    if (r) return r;
    return read_at(c, addr & 0x7Fu, out, len);
}

uint32_t nvt36523_crc32_words(const uint8_t *data, size_t len, size_t avail) {
    uint32_t checksum = 0xFFFFFFFFu;
    size_t words = (len + 4) / 4;
    for (size_t i = 0; i < words; ++i) {
        uint32_t w = 0;
        for (unsigned b = 0; b < 4; ++b) {
            size_t at = i * 4 + b;
            if (at < avail) w |= (uint32_t)data[at] << (24 - 8 * b);
        }
        checksum ^= w;
        for (unsigned j = 0; j < 32; ++j)
            checksum = (checksum & 0x80000000u) ? ((checksum << 1) ^ 0x04C11DB7u) : (checksum << 1);
    }
    return checksum;
}

static int word_at(const uint8_t *d, size_t size, size_t pos, uint32_t *out) {
    if (pos > size || size - pos < 4) return NVT36523_ERR_FW;
    *out = (uint32_t)d[pos] | ((uint32_t)d[pos + 1] << 8) |
           ((uint32_t)d[pos + 2] << 16) | ((uint32_t)d[pos + 3] << 24);
    return 0;
}

int nvt36523_fw_parse(struct nvt36523_fw *fw, const uint8_t *d, size_t size) {
    memset(fw, 0, sizeof(*fw));
    fw->data = d;
    fw->size = size;
    uint32_t end = 0;
    if (!d || size < 0x40 || word_at(d, size, 0, &end) || end < 0x30 || end > size)
        return NVT36523_ERR_FW;
    fw->cascade_2nd_header = (d[0x20] & 0x02u) >> 1;
    unsigned info_sec_num = 0;
    uint32_t pos = 0x30;
    if (fw->cascade_2nd_header) {
        while (pos < end / 2) { ++info_sec_num; pos += 0x10; }
        info_sec_num += 1;
    } else {
        while (pos < end) { ++info_sec_num; pos += 0x10; }
    }
    unsigned ovly_info = (d[0x28] & 0x10u) >> 4;
    unsigned ovly_sec_num = ovly_info ? (d[0x28] & 0x0Fu) : 0;
    const unsigned ilm_dlm_num = 2;
    unsigned partition = ilm_dlm_num + ovly_sec_num + info_sec_num;
    if (partition > NVT36523_MAX_PARTITIONS) return NVT36523_ERR_FW;
    fw->count = partition;
    int find_bin_header = 0;
    for (unsigned list = 0; list < partition; ++list) {
        struct nvt36523_fw_part *p = &fw->part[list];
        if (list < ilm_dlm_num) {
            if (word_at(d, size, list * 12, &p->bin_addr) ||
                word_at(d, size, 4 + list * 12, &p->sram_addr) ||
                word_at(d, size, 8 + list * 12, &p->size))
                return NVT36523_ERR_FW;
            if ((uint64_t)p->bin_addr + p->size > size) return NVT36523_ERR_FW;
            p->crc = nvt36523_crc32_words(d + p->bin_addr, p->size, size - p->bin_addr);
        } else if (list < ilm_dlm_num + info_sec_num) {
            if (!find_bin_header) pos = 0x30 + 0x10 * (list - ilm_dlm_num);
            else if (fw->cascade_2nd_header) pos = end - 0x10;
            if (word_at(d, size, pos, &p->sram_addr) ||
                word_at(d, size, pos + 4, &p->size) ||
                word_at(d, size, pos + 8, &p->bin_addr) ||
                word_at(d, size, pos + 12, &p->crc))
                return NVT36523_ERR_FW;
            if (p->bin_addr < end && p->size != 0) find_bin_header = 1;
        } else {
            pos = fw->part[1].bin_addr + 0x10 * (list - ilm_dlm_num - info_sec_num);
            if (word_at(d, size, pos, &p->sram_addr) ||
                word_at(d, size, pos + 4, &p->size) ||
                word_at(d, size, pos + 8, &p->bin_addr) ||
                word_at(d, size, pos + 12, &p->crc))
                return NVT36523_ERR_FW;
        }
        if ((uint64_t)p->bin_addr + p->size > size) return NVT36523_ERR_FW;
    }
    return 0;
}

static int bootloader_reset(struct nvt36523_chip *c) {
    int r = nvt36523_write_byte(c, NVT36523_SWRST_N8_ADDR, 0x69u);
    delay_ms(c, 5);
    if (!r) r = nvt36523_write_byte(c, 0x3F310u, 0x00u);
    return r;
}

static int write_3(struct nvt36523_chip *c, uint32_t addr, uint32_t v) {
    uint8_t b[3] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16) };
    return nvt36523_write(c, addr, b, 3);
}

static int write_4(struct nvt36523_chip *c, uint32_t addr, uint32_t v) {
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    return nvt36523_write(c, addr, b, 4);
}

static int write_sram(struct nvt36523_chip *c, const uint8_t *fw, uint32_t sram, uint32_t size, uint32_t bin) {
    while (size) {
        uint32_t len = size < NVT36523_TRANSFER_LEN ? size : NVT36523_TRANSFER_LEN;
        int r = nvt36523_write(c, sram, fw + bin, len);
        if (r) return r;
        sram += NVT36523_TRANSFER_LEN;
        bin += NVT36523_TRANSFER_LEN;
        if (size <= NVT36523_TRANSFER_LEN) break;
        size -= NVT36523_TRANSFER_LEN;
    }
    return 0;
}

static int write_firmware(struct nvt36523_chip *c, const struct nvt36523_fw *fw) {
    for (unsigned i = 0; i < fw->count; ++i) {
        const struct nvt36523_fw_part *p = &fw->part[i];
        if (!p->size) continue;
        uint32_t size = p->size + 1;
        if ((uint64_t)p->bin_addr + size > fw->size) size = p->size;
        int r = write_sram(c, fw->data, p->sram_addr, size, p->bin_addr);
        if (r) return r;
    }
    return 0;
}

static int wait_auto_copy(struct nvt36523_chip *c) {
    for (unsigned i = 0; i < 200; ++i) {
        uint8_t v = 0xFFu;
        int r = nvt36523_read(c, 0x3F7F1u, &v, 1);
        if (r) return r;
        if (!v) return 0;
        delay_ms(c, 1);
    }
    return NVT36523_ERR_TIMEOUT;
}

int nvt36523_identify(struct nvt36523_chip *c) {
    int r = nvt36523_write_byte(c, NVT36523_ENG_RST_ADDR, 0x5Au);
    if (r) return r;
    delay_ms(c, 10);
    uint8_t id[6] = {0};
    for (unsigned retry = 0; retry < 5; ++retry) {
        if ((r = bootloader_reset(c))) return r;
        if ((r = nvt36523_set_page(c, NVT36523_CHIP_VER_TRIM_ADDR))) return r;
        memset(c->scratch, 0, 7);
        c->scratch[0] = (uint8_t)(NVT36523_CHIP_VER_TRIM_ADDR & 0x7Fu);
        if ((r = bus_write(c, 7))) return r;
        if ((r = read_at(c, NVT36523_CHIP_VER_TRIM_ADDR & 0x7Fu, id, 6))) return r;
        memcpy(c->id, id, 6);
        if (id[3] == 0x23u && id[4] == 0x65u) return 0;
        delay_ms(c, 10);
    }
    return NVT36523_ERR_CHIP;
}

int nvt36523_download_firmware(struct nvt36523_chip *c, const struct nvt36523_fw *fw) {
    if (!fw || fw->count < 2 || !fw->part[0].size || !fw->part[1].size)
        return NVT36523_ERR_PARAM;
    int ret = 0;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        c->dl_attempt = attempt + 1;
#define STAGE(n, expr) do { c->dl_stage = (n); if ((ret = (expr))) { c->dl_rc = ret; goto next; } } while (0)
        STAGE(1, bootloader_reset(c));
        STAGE(2, write_3(c, NVT36523_ILM_DES_ADDR, fw->part[0].sram_addr));
        STAGE(2, write_3(c, NVT36523_ILM_LENGTH_ADDR, fw->part[0].size));
        STAGE(2, write_4(c, NVT36523_G_ILM_CHECKSUM_ADDR, fw->part[0].crc));
        STAGE(2, write_3(c, NVT36523_DLM_DES_ADDR, fw->part[1].sram_addr));
        STAGE(2, write_3(c, NVT36523_DLM_LENGTH_ADDR, fw->part[1].size));
        STAGE(2, write_4(c, NVT36523_G_DLM_CHECKSUM_ADDR, fw->part[1].crc));
        if (fw->cascade_2nd_header) {
            STAGE(3, nvt36523_write_byte(c, NVT36523_TX_AUTO_COPY_EN, 0x69u));
            STAGE(4, write_firmware(c, fw));
            STAGE(5, wait_auto_copy(c));
        } else {
            STAGE(4, write_firmware(c, fw));
        }
        {
            uint8_t crc_en = 0;
            STAGE(6, nvt36523_read(c, 0x3F30Eu, &crc_en, 1));
            STAGE(6, nvt36523_write_byte(c, 0x3F30Eu, (uint8_t)(crc_en | 0x80u)));
            uint8_t clear[7] = {0};
            STAGE(6, nvt36523_write(c, NVT36523_EVENT_BUF_ADDR + EVENT_RESET_COMPLETE, clear, sizeof(clear)));
            STAGE(6, nvt36523_write_byte(c, NVT36523_EVENT_BUF_ADDR + EVENT_HOST_CMD, HOST_CMD_ENABLE_FW_CRC));
        }
        STAGE(7, nvt36523_write_byte(c, NVT36523_BOOT_RDY_ADDR, 1));
        delay_ms(c, 5);
        c->dl_stage = 8;
        ret = NVT36523_ERR_TIMEOUT;
        for (unsigned retry = 0; retry <= 20; ++retry) {
            uint8_t b[5] = {0};
            int r = nvt36523_read(c, NVT36523_EVENT_BUF_ADDR + EVENT_RESET_COMPLETE, b, 5);
            if (r) { ret = r; c->dl_rc = r; goto next; }
            memcpy(c->dl_reset_state, b, 5);
            if (b[0] >= RESET_STATE_INIT && b[0] <= RESET_STATE_MAX) {
                c->dl_stage = 0;
                c->dl_rc = 0;
                return 0;
            }
            delay_ms(c, 10);
        }
        c->dl_rc = ret;
next:   ;
#undef STAGE
    }
    return ret ? ret : NVT36523_ERR_TIMEOUT;
}

int nvt36523_get_fw_info(struct nvt36523_chip *c, struct nvt36523_fw_info *info) {
    uint8_t b[38];
    memset(info, 0, sizeof(*info));
    for (int attempt = 0; attempt < 4; ++attempt) {
        int r = nvt36523_read(c, NVT36523_EVENT_BUF_ADDR + EVENT_FWINFO, b, sizeof(b));
        if (r) return r;
        if ((uint8_t)(b[0] + b[1]) != 0xFFu) {
            delay_ms(c, 10);
            continue;
        }
        info->fw_ver = b[0];
        info->x_num = b[2];
        info->y_num = b[3];
        info->abs_x_max = (uint16_t)(((uint16_t)b[4] << 8) | b[5]);
        info->abs_y_max = (uint16_t)(((uint16_t)b[6] << 8) | b[7]);
        info->fw_type = b[13];
        info->pid = (uint16_t)(((uint16_t)b[35] << 8) | b[34]);
        return 0;
    }
    return NVT36523_ERR_FW;
}

int nvt36523_read_point_data(struct nvt36523_chip *c, uint8_t out[NVT36523_POINT_DATA_LEN]) {
    memset(out, 0, NVT36523_POINT_DATA_LEN);
    /* Read 60 bytes (10 fingers x 6B); +2 SPI header = 62B fits in one 64B GENI FIFO. */
    return nvt36523_read(c, NVT36523_EVENT_BUF_ADDR, out, 60);
}

static int scale_axis(uint32_t val, uint16_t panel_max, int hid_max) {
    if (panel_max <= 1) return 0;
    if (val >= panel_max) val = (uint32_t)(panel_max - 1);
    return (int)((uint64_t)val * (uint64_t)(hid_max - 1) / (uint64_t)(panel_max - 1));
}

unsigned nvt36523_decode_points(const uint8_t buf[NVT36523_POINT_DATA_LEN],
                                uint16_t panel_w, uint16_t panel_h,
                                struct nvt36523_contact out[NVT36523_MAX_FINGERS]) {
    if (!buf || !out) return 0;
    if (panel_w <= 1) panel_w = NVT36523_DEFAULT_PANEL_W;
    if (panel_h <= 1) panel_h = NVT36523_DEFAULT_PANEL_H;
    unsigned count = 0;
    for (unsigned i = 0; i < NVT36523_MAX_FINGERS; ++i) {
        const uint8_t *p = buf + i * 6;
        uint8_t id = (uint8_t)(p[0] >> 3);
        uint8_t status = (uint8_t)(p[0] & 0x07u);
        if (id == 0 || id > NVT36523_MAX_FINGERS) continue;
        if (status != 1u && status != 2u) continue;
        uint32_t raw_x = ((uint32_t)p[1] << 4) | ((uint32_t)(p[3] >> 4) & 0x0Fu);
        uint32_t raw_y = ((uint32_t)p[2] << 4) | ((uint32_t)p[3] & 0x0Fu);
        out[count].id = (int)id;
        out[count].x = scale_axis(raw_x, panel_w, NVT36523_HID_X_MAX);
        out[count].y = scale_axis(raw_y, panel_h, NVT36523_HID_Y_MAX);
        ++count;
    }
    return count;
}
