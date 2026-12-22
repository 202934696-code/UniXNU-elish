// SPDX-License-Identifier: BSD-2-Clause-Patent
// Novatek NT36523 SPI host-download and 65-byte point-report protocol for enuma (Xiaomi Pad 5 Pro 5G).
#ifndef ENUMA_NVT36523_H
#define ENUMA_NVT36523_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NVT36523_TRANSFER_LEN     (63 * 1024)
#define NVT36523_READ_MAX         256
#define NVT36523_MAX_PARTITIONS   64
#define NVT36523_POINT_DATA_LEN   65
#define NVT36523_MAX_FINGERS      10

// NativeHidInput.cpp expects X in [0, 30479] and Y in [0, 20319].
#define NVT36523_HID_X_MAX        30480
#define NVT36523_HID_Y_MAX        20320

// Default enuma display panel resolution (portrait 1600x2560).
#define NVT36523_DEFAULT_PANEL_W  1600
#define NVT36523_DEFAULT_PANEL_H  2560

// NT36523 memory map (verified against enuma DTB: swrst-n8-addr=0x3f0fe, spi-rd-fast-addr=0x3f310).
#define NVT36523_ENG_RST_ADDR        0x7FFF80u
#define NVT36523_CHIP_VER_TRIM_ADDR  0x03F004u
#define NVT36523_SWRST_N8_ADDR       0x03F0FEu
#define NVT36523_EVENT_BUF_ADDR      0x02FE00u
#define NVT36523_BOOT_RDY_ADDR       0x03F10Du
#define NVT36523_TX_AUTO_COPY_EN     0x03F7E8u
#define NVT36523_ILM_DES_ADDR        0x03F128u
#define NVT36523_ILM_LENGTH_ADDR     0x03F118u
#define NVT36523_DLM_DES_ADDR        0x03F12Cu
#define NVT36523_DLM_LENGTH_ADDR     0x03F130u
#define NVT36523_G_ILM_CHECKSUM_ADDR 0x03F100u
#define NVT36523_G_DLM_CHECKSUM_ADDR 0x03F104u
#define NVT36523_R_ILM_CHECKSUM_ADDR 0x03F120u
#define NVT36523_R_DLM_CHECKSUM_ADDR 0x03F124u
#define NVT36523_BLD_ILM_DLM_CRC     0x03F133u

#define NVT36523_ERR_BUS     (-5)
#define NVT36523_ERR_FW      (-8)
#define NVT36523_ERR_CHIP    (-19)
#define NVT36523_ERR_PARAM   (-22)
#define NVT36523_ERR_TIMEOUT (-110)

struct nvt36523_bus {
    void *ctx;
    int (*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len);
    void (*delay_ms)(void *ctx, unsigned ms);
};

struct nvt36523_fw_part {
    uint32_t bin_addr;
    uint32_t sram_addr;
    uint32_t size;
    uint32_t crc;
};

struct nvt36523_fw {
    const uint8_t *data;
    size_t size;
    unsigned count;
    int cascade_2nd_header;
    struct nvt36523_fw_part part[NVT36523_MAX_PARTITIONS];
};

struct nvt36523_fw_info {
    uint8_t fw_ver;
    uint8_t fw_type;
    uint8_t x_num;
    uint8_t y_num;
    uint16_t abs_x_max;
    uint16_t abs_y_max;
    uint16_t pid;
};

struct nvt36523_chip {
    const struct nvt36523_bus *bus;
    uint8_t *scratch;   // at least NVT36523_TRANSFER_LEN + 8 bytes
    uint8_t *rxbuf;     // at least NVT36523_READ_MAX + 2 bytes
    uint8_t id[6];
    unsigned dl_attempt;
    unsigned dl_stage;
    int dl_rc;
    uint8_t dl_reset_state[5];
};

struct nvt36523_contact {
    int id;   // 1..10
    int x;    // mapped to 0..NVT36523_HID_X_MAX-1
    int y;    // mapped to 0..NVT36523_HID_Y_MAX-1
};

uint32_t nvt36523_crc32_words(const uint8_t *data, size_t len, size_t avail);
int nvt36523_fw_parse(struct nvt36523_fw *fw, const uint8_t *data, size_t size);

int nvt36523_set_page(struct nvt36523_chip *c, uint32_t addr);
int nvt36523_write(struct nvt36523_chip *c, uint32_t addr, const uint8_t *data, size_t len);
int nvt36523_write_byte(struct nvt36523_chip *c, uint32_t addr, uint8_t value);
int nvt36523_read(struct nvt36523_chip *c, uint32_t addr, uint8_t *out, size_t len);

int nvt36523_identify(struct nvt36523_chip *c);
int nvt36523_download_firmware(struct nvt36523_chip *c, const struct nvt36523_fw *fw);
int nvt36523_get_fw_info(struct nvt36523_chip *c, struct nvt36523_fw_info *info);
int nvt36523_read_point_data(struct nvt36523_chip *c, uint8_t out[NVT36523_POINT_DATA_LEN]);

// Decode 65-byte NT36523 point report into active contacts mapped to NativeHidInput coordinates.
// Returns number of active contacts (0..NVT36523_MAX_FINGERS).
unsigned nvt36523_decode_points(const uint8_t buf[NVT36523_POINT_DATA_LEN],
                                uint16_t panel_w, uint16_t panel_h,
                                struct nvt36523_contact out[NVT36523_MAX_FINGERS]);

#ifdef __cplusplus
}
#endif

#endif
