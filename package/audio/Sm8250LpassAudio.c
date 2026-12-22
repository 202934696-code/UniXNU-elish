// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8250-AC LPASS / ADSP / SMEM / GLINK / IPCC / PIL / APR / Q6AFE / Q6ASM implementation.
#include "Sm8250LpassAudio.h"
#include <string.h>

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint16_t get_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t get_le64(const uint8_t *p)
{
    return (uint64_t)get_le32(&p[0]) | ((uint64_t)get_le32(&p[4]) << 32);
}

// ---------------------------------------------------------------------------
// Memory Barriers, IPCC Doorbell, TLMM Pinmux & TZ PAS SMC
// ---------------------------------------------------------------------------

static inline void mb_dsb(void)
{
#ifdef __aarch64__
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

void sm8250_ipcc_ring_doorbell(volatile uint32_t *ipcc_base,
                               uint32_t client_id, uint32_t signal_id)
{
    if (!ipcc_base) return;
    uint32_t val = ((client_id & 0xFFFFu) << 16) | (signal_id & 0xFFFFu);
    mb_dsb();
    ipcc_base[SM8250_IPCC_REG_SEND_ID / 4u] = val;
    mb_dsb();
}

void sm8250_tlmm_config_pin(volatile uint32_t *tile_base, uint32_t gpio,
                            uint32_t func, uint32_t pull, uint32_t drv_val,
                            int oe, int out_high)
{
    if (!tile_base) return;
    uint32_t base_word = (gpio * SM8250_TLMM_GPIO_STRIDE) / 4u;
    if (oe) {
        tile_base[base_word + (SM8250_TLMM_GPIO_IN_OUT_OFF / 4u)] = out_high ? (1u << 1) : 0u;
    }
    uint32_t cfg = (pull & 0x3u) |
                   ((func & 0xFu) << 2) |
                   ((drv_val & 0x7u) << 6) |
                   (oe ? (1u << 9) : 0u);
    tile_base[base_word + (SM8250_TLMM_GPIO_CFG_OFF / 4u)] = cfg;
    mb_dsb();
}

int sm8250_tlmm_config_tert_tdm(volatile uint32_t *tlmm_west_base, int active)
{
    if (!tlmm_west_base) return LPASS_ERR_PARAM;
    if (active) {
        // From fdt-live.dts tert_tdm: func=1 (mi2s2_*), drv=8mA (3), bias-disable (0)
        sm8250_tlmm_config_pin(tlmm_west_base, ENUMA_TERT_TDM_GPIO_SCK,  1u, 0u, 3u, 1, 1);
        sm8250_tlmm_config_pin(tlmm_west_base, ENUMA_TERT_TDM_GPIO_WS,   1u, 0u, 3u, 1, 1);
        sm8250_tlmm_config_pin(tlmm_west_base, ENUMA_TERT_TDM_GPIO_DIN,  1u, 0u, 3u, 0, 0);
        sm8250_tlmm_config_pin(tlmm_west_base, ENUMA_TERT_TDM_GPIO_DOUT, 1u, 0u, 3u, 0, 0);
    } else {
        // Sleep state: func=0 (gpio), drv=2mA (0), pull-down (1)
        sm8250_tlmm_config_pin(tlmm_west_base, ENUMA_TERT_TDM_GPIO_SCK,  0u, 1u, 0u, 0, 0);
        sm8250_tlmm_config_pin(tlmm_west_base, ENUMA_TERT_TDM_GPIO_WS,   0u, 1u, 0u, 0, 0);
        sm8250_tlmm_config_pin(tlmm_west_base, ENUMA_TERT_TDM_GPIO_DIN,  0u, 1u, 0u, 0, 0);
        sm8250_tlmm_config_pin(tlmm_west_base, ENUMA_TERT_TDM_GPIO_DOUT, 0u, 1u, 0u, 0, 0);
    }
    return LPASS_OK;
}

int64_t sm8250_tz_smc_default(void *ctx, uint32_t func_id, uint64_t a1,
                              uint64_t a2, uint64_t a3, uint64_t a4)
{
    (void)ctx;
#ifdef __aarch64__
    register uint64_t x0 __asm__("x0") = func_id;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    register uint64_t x4 __asm__("x4") = a4;
    __asm__ volatile("smc #0"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4)
                     :
                     : "x5", "x6", "x7", "memory");
    return (int64_t)x0;
#else
    (void)func_id; (void)a1; (void)a2; (void)a3; (void)a4;
    return LPASS_ERR_STATE;
#endif
}

static int pas_call(const struct sm8250_pas_ops *pas, uint32_t func_id,
                    uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4)
{
    int64_t (*fn)(void *, uint32_t, uint64_t, uint64_t, uint64_t, uint64_t) =
        (pas && pas->smc_call) ? pas->smc_call : sm8250_tz_smc_default;
    void *ctx = pas ? pas->ctx : NULL;
    int64_t res = fn(ctx, func_id, a1, a2, a3, a4);
    return (res == 0) ? LPASS_OK : LPASS_ERR_IO;
}

int sm8250_pas_init_image(const struct sm8250_pas_ops *pas, uint32_t pas_id,
                          uint64_t mdt_phys)
{
    if (mdt_phys == 0ULL) return LPASS_ERR_PARAM;
    return pas_call(pas, TZ_PIL_INIT_ID, (uint64_t)pas_id, mdt_phys, 0ULL, 0ULL);
}

int sm8250_pas_mem_setup(const struct sm8250_pas_ops *pas, uint32_t pas_id,
                         uint64_t region_phys, uint64_t region_size)
{
    if (region_phys == 0ULL || region_size == 0ULL) return LPASS_ERR_PARAM;
    return pas_call(pas, TZ_PIL_MEM_ID, (uint64_t)pas_id, region_phys, region_size, 0ULL);
}

int sm8250_pas_auth_and_reset(const struct sm8250_pas_ops *pas, uint32_t pas_id)
{
    return pas_call(pas, TZ_PIL_AUTH_RESET_ID, (uint64_t)pas_id, 0ULL, 0ULL, 0ULL);
}

int sm8250_pas_shutdown(const struct sm8250_pas_ops *pas, uint32_t pas_id)
{
    return pas_call(pas, TZ_PIL_SHUTDOWN_ID, (uint64_t)pas_id, 0ULL, 0ULL, 0ULL);
}

// ---------------------------------------------------------------------------
// SMEM TOC & Partition Lookup
// ---------------------------------------------------------------------------

int sm8250_smem_find_partition(const uint8_t *smem_base, size_t smem_size,
                               uint16_t host0, uint16_t host1,
                               uint32_t *out_offset, uint32_t *out_size)
{
    if (!smem_base || !out_offset || !out_size || smem_size < 0x1000u) {
        return LPASS_ERR_PARAM;
    }
    size_t toc_off = smem_size - 0x1000u;
    const uint8_t *toc = smem_base + toc_off;
    // TOC header (32B): magic(4), version(4), num_entries(4), reserved[5](20)
    if (get_le32(&toc[0]) != SMEM_TOC_MAGIC) {
        return LPASS_ERR_PROTO;
    }
    uint32_t num_entries = get_le32(&toc[8]);
    if (num_entries > SMEM_TOC_MAX_ENTRIES || 32u + num_entries * 16u > 0x1000u) {
        return LPASS_ERR_PROTO;
    }

    for (uint32_t i = 0; i < num_entries; ++i) {
        const uint8_t *e = toc + 32u + i * 16u;
        uint32_t off = get_le32(&e[0]);
        uint32_t sz = get_le32(&e[4]);
        uint16_t e_h0 = get_le16(&e[12]);
        uint16_t e_h1 = get_le16(&e[14]);
        int match = ((e_h0 == host0 && e_h1 == host1) ||
                     (e_h0 == host1 && e_h1 == host0));
        if (match) {
            if ((uint64_t)off + (uint64_t)sz > (uint64_t)toc_off) {
                return LPASS_ERR_PROTO;
            }
            *out_offset = off;
            *out_size = sz;
            return LPASS_OK;
        }
    }
    return LPASS_ERR_NOENT;
}

int sm8250_smem_find_item(const uint8_t *part_base, size_t part_size,
                          uint16_t item_id, uint32_t *out_offset,
                          uint32_t *out_size)
{
    // Partition header (32B): magic(4) "$PRT", host0(2), host1(2), size(4), offset_free_uncached(4), ...
    if (!part_base || !out_offset || !out_size || part_size < 32u) {
        return LPASS_ERR_PARAM;
    }
    if (get_le32(&part_base[0]) != SMEM_PART_MAGIC) {
        return LPASS_ERR_PROTO;
    }
    uint32_t free_uncached = get_le32(&part_base[12]);
    if (free_uncached < 32u || (size_t)free_uncached > part_size) {
        free_uncached = (uint32_t)part_size;
    }

    // Walk uncached entries from offset 32: entry hdr (16B): padding(2), item(2), size(4), ...
    size_t pos = 32u;
    while (pos + 16u <= (size_t)free_uncached) {
        uint16_t cur_item = get_le16(&part_base[pos + 2u]);
        uint32_t data_sz = get_le32(&part_base[pos + 4u]);
        uint16_t pad_data = get_le16(&part_base[pos + 8u]);
        if (cur_item == 0u && data_sz == 0u) {
            break;
        }
        size_t payload_off = pos + 16u;
        size_t step = 16u + (size_t)data_sz + (size_t)pad_data;
        if (step < 16u || pos + step > part_size) {
            return LPASS_ERR_PROTO;
        }
        if (cur_item == item_id) {
            if (payload_off + (size_t)data_sz > part_size) {
                return LPASS_ERR_PROTO;
            }
            *out_offset = (uint32_t)payload_off;
            *out_size = data_sz;
            return LPASS_OK;
        }
        pos += step;
    }
    return LPASS_ERR_NOENT;
}

// ---------------------------------------------------------------------------
// GLINK SMEM Ring Transport
// ---------------------------------------------------------------------------

static uint32_t align8_u32(uint32_t v)
{
    return (v + 7u) & ~7u;
}

static uint32_t ring_used(uint32_t head, uint32_t tail, uint32_t size)
{
    return (head >= tail) ? (head - tail) : (size - tail + head);
}

static uint32_t ring_free(uint32_t head, uint32_t tail, uint32_t size)
{
    // Keep 1 byte (or 8 bytes) slack to distinguish full from empty.
    uint32_t used = ring_used(head, tail, size);
    return (size > used + 8u) ? (size - used - 8u) : 0u;
}

static void ring_copy_in(uint8_t *fifo, uint32_t size, uint32_t *head,
                         const uint8_t *src, uint32_t len)
{
    uint32_t pos = *head;
    uint32_t first = size - pos;
    if (first > len) first = len;
    memcpy(fifo + pos, src, first);
    if (len > first) {
        memcpy(fifo, src + first, len - first);
    }
    *head = (pos + len) % size;
}

static void ring_copy_out(const uint8_t *fifo, uint32_t size, uint32_t *tail,
                          uint8_t *dst, uint32_t len)
{
    uint32_t pos = *tail;
    uint32_t first = size - pos;
    if (first > len) first = len;
    if (dst) {
        memcpy(dst, fifo + pos, first);
        if (len > first) {
            memcpy(dst + first, fifo, len - first);
        }
    }
    *tail = (pos + len) % size;
}

int glink_smem_ring_init(struct glink_smem_ring *ring,
                         volatile uint32_t *desc_base,
                         uint8_t *tx_fifo, uint32_t tx_size,
                         const uint8_t *rx_fifo, uint32_t rx_size)
{
    if (!ring || !tx_fifo || !rx_fifo || tx_size < 64u || rx_size < 64u) {
        return LPASS_ERR_PARAM;
    }
    if ((tx_size & 7u) != 0u || (rx_size & 7u) != 0u) {
        return LPASS_ERR_PARAM;
    }
    memset(ring, 0, sizeof(*ring));
    ring->tx_fifo = tx_fifo;
    ring->tx_size = tx_size;
    ring->rx_fifo = rx_fifo;
    ring->rx_size = rx_size;
    if (desc_base) {
        // Qualcomm SMEM GLINK native xprt descriptor: [0]=tx_tail, [1]=tx_head, [2]=rx_tail, [3]=rx_head
        ring->tx_tail_ptr = &desc_base[0];
        ring->tx_head_ptr = &desc_base[1];
        ring->rx_tail_ptr = &desc_base[2];
        ring->rx_head_ptr = &desc_base[3];
    } else {
        ring->tx_tail_ptr = &ring->tx_tail;
        ring->tx_head_ptr = &ring->tx_head;
        ring->rx_tail_ptr = &ring->rx_tail;
        ring->rx_head_ptr = &ring->rx_head;
    }
    return LPASS_OK;
}

static uint32_t rd_ptr(volatile uint32_t *p)
{
    mb_dsb();
    return *p;
}

static void wr_ptr(volatile uint32_t *p, uint32_t v)
{
    mb_dsb();
    *p = v;
    mb_dsb();
}

static int glink_push_cmd(struct glink_smem_ring *ring, uint16_t cmd,
                          uint16_t param1, uint32_t param2,
                          const uint8_t *extra, uint32_t extra_len)
{
    uint32_t total = GLINK_HDR_SIZE + extra_len;
    uint32_t aligned = align8_u32(total);
    uint32_t tx_head = rd_ptr(ring->tx_head_ptr);
    uint32_t tx_tail = rd_ptr(ring->tx_tail_ptr);
    if (tx_head >= ring->tx_size || tx_tail >= ring->tx_size) {
        return LPASS_ERR_PROTO;
    }
    if (ring_free(tx_head, tx_tail, ring->tx_size) < aligned) {
        return LPASS_ERR_NOMEM;
    }
    uint8_t hdr[GLINK_HDR_SIZE];
    memset(hdr, 0, sizeof(hdr));
    put_le16(&hdr[0], cmd);
    put_le16(&hdr[2], param1);
    put_le32(&hdr[4], param2);
    ring_copy_in(ring->tx_fifo, ring->tx_size, &tx_head, hdr, GLINK_HDR_SIZE);
    if (extra_len > 0u && extra) {
        ring_copy_in(ring->tx_fifo, ring->tx_size, &tx_head, extra, extra_len);
    }
    uint32_t pad = aligned - total;
    if (pad > 0u) {
        uint8_t zeros[8] = {0};
        ring_copy_in(ring->tx_fifo, ring->tx_size, &tx_head, zeros, pad);
    }
    wr_ptr(ring->tx_head_ptr, tx_head);
    return LPASS_OK;
}

int glink_smem_send_version(struct glink_smem_ring *ring, uint32_t version,
                            uint32_t features)
{
    if (!ring) return LPASS_ERR_PARAM;
    return glink_push_cmd(ring, GLINK_CMD_VERSION, (uint16_t)version,
                          features, NULL, 0u);
}

int glink_smem_send_open(struct glink_smem_ring *ring, uint32_t local_cid,
                         const char *chan_name)
{
    if (!ring || !chan_name) return LPASS_ERR_PARAM;
    size_t nlen = strlen(chan_name) + 1u;
    if (nlen > 64u) return LPASS_ERR_PARAM;
    ring->local_cid = local_cid;
    return glink_push_cmd(ring, GLINK_CMD_OPEN, (uint16_t)local_cid,
                          (uint32_t)nlen, (const uint8_t *)chan_name, (uint32_t)nlen);
}

int glink_smem_send_rx_intent(struct glink_smem_ring *ring, uint32_t intent_id,
                              uint32_t size)
{
    if (!ring || size == 0u) return LPASS_ERR_PARAM;
    uint8_t payload[8];
    put_le32(&payload[0], size);
    put_le32(&payload[4], intent_id);
    ring->local_intent_id = intent_id;
    return glink_push_cmd(ring, GLINK_CMD_RX_INTENT, (uint16_t)ring->local_cid,
                          0u, payload, sizeof(payload));
}

int glink_smem_send_tx_data(struct glink_smem_ring *ring, const uint8_t *apr_pkt,
                            size_t len)
{
    if (!ring || !apr_pkt || len == 0u || len > 4096u) return LPASS_ERR_PARAM;
    if (!ring->channel_open) return LPASS_ERR_STATE;

    uint8_t meta[8];
    put_le32(&meta[0], ring->remote_intent_id);
    put_le32(&meta[4], (uint32_t)len);

    uint32_t total = GLINK_HDR_SIZE + (uint32_t)sizeof(meta) + (uint32_t)len;
    uint32_t aligned = align8_u32(total);
    uint32_t tx_head = rd_ptr(ring->tx_head_ptr);
    uint32_t tx_tail = rd_ptr(ring->tx_tail_ptr);
    if (tx_head >= ring->tx_size || tx_tail >= ring->tx_size) {
        return LPASS_ERR_PROTO;
    }
    if (ring_free(tx_head, tx_tail, ring->tx_size) < aligned) {
        return LPASS_ERR_NOMEM;
    }

    uint8_t hdr[GLINK_HDR_SIZE];
    memset(hdr, 0, sizeof(hdr));
    put_le16(&hdr[0], GLINK_CMD_TX_DATA);
    put_le16(&hdr[2], (uint16_t)ring->local_cid);
    put_le32(&hdr[4], (uint32_t)len);
    put_le32(&hdr[8], 0u);

    ring_copy_in(ring->tx_fifo, ring->tx_size, &tx_head, hdr, GLINK_HDR_SIZE);
    ring_copy_in(ring->tx_fifo, ring->tx_size, &tx_head, meta, sizeof(meta));
    ring_copy_in(ring->tx_fifo, ring->tx_size, &tx_head, apr_pkt, (uint32_t)len);
    uint32_t pad = aligned - total;
    if (pad > 0u) {
        uint8_t zeros[8] = {0};
        ring_copy_in(ring->tx_fifo, ring->tx_size, &tx_head, zeros, pad);
    }
    wr_ptr(ring->tx_head_ptr, tx_head);
    return LPASS_OK;
}

int glink_smem_poll_rx(struct glink_smem_ring *ring, uint8_t *out_apr,
                       size_t cap, size_t *out_apr_len, uint16_t *out_cmd)
{
    if (!ring || !out_apr_len || !out_cmd) return LPASS_ERR_PARAM;
    *out_apr_len = 0u;
    uint32_t rx_head = rd_ptr(ring->rx_head_ptr);
    uint32_t rx_tail = rd_ptr(ring->rx_tail_ptr);
    if (rx_head >= ring->rx_size || rx_tail >= ring->rx_size) {
        return LPASS_ERR_PROTO;
    }
    if (ring_used(rx_head, rx_tail, ring->rx_size) < GLINK_HDR_SIZE) {
        return LPASS_ERR_NOENT;
    }

    uint8_t hdr[GLINK_HDR_SIZE];
    ring_copy_out(ring->rx_fifo, ring->rx_size, &rx_tail, hdr, GLINK_HDR_SIZE);
    uint16_t cmd = get_le16(&hdr[0]);
    uint16_t param1 = get_le16(&hdr[2]);
    uint32_t param2 = get_le32(&hdr[4]);
    *out_cmd = cmd;

    if (cmd == GLINK_CMD_VERSION_ACK) {
        ring->version_acked = 1u;
        wr_ptr(ring->rx_tail_ptr, rx_tail);
        return LPASS_OK;
    }
    if (cmd == GLINK_CMD_OPEN_ACK) {
        ring->remote_cid = param1;
        ring->channel_open = 1u;
        wr_ptr(ring->rx_tail_ptr, rx_tail);
        return LPASS_OK;
    }
    if (cmd == GLINK_CMD_RX_INTENT) {
        if (ring_used(rx_head, rx_tail, ring->rx_size) < 8u) {
            return LPASS_ERR_PROTO;
        }
        uint8_t meta[8];
        ring_copy_out(ring->rx_fifo, ring->rx_size, &rx_tail, meta, sizeof(meta));
        ring->remote_intent_size = get_le32(&meta[0]);
        ring->remote_intent_id = get_le32(&meta[4]);
        ring->remote_intent_ready = 1u;
        wr_ptr(ring->rx_tail_ptr, rx_tail);
        return LPASS_OK;
    }
    if (cmd == GLINK_CMD_TX_DATA) {
        if (ring_used(rx_head, rx_tail, ring->rx_size) < 8u) {
            return LPASS_ERR_PROTO;
        }
        uint8_t meta[8];
        ring_copy_out(ring->rx_fifo, ring->rx_size, &rx_tail, meta, sizeof(meta));
        uint32_t data_len = param2;
        uint32_t total = GLINK_HDR_SIZE + 8u + data_len;
        uint32_t aligned = align8_u32(total);
        uint32_t rem = aligned - (GLINK_HDR_SIZE + 8u);
        if (data_len == 0u || data_len > cap || !out_apr ||
            ring_used(rx_head, rx_tail, ring->rx_size) < rem) {
            return LPASS_ERR_PROTO;
        }
        ring_copy_out(ring->rx_fifo, ring->rx_size, &rx_tail, out_apr, data_len);
        uint32_t pad = aligned - total;
        if (pad > 0u) {
            ring_copy_out(ring->rx_fifo, ring->rx_size, &rx_tail, NULL, pad);
        }
        wr_ptr(ring->rx_tail_ptr, rx_tail);
        *out_apr_len = data_len;
        return LPASS_OK;
    }
    wr_ptr(ring->rx_tail_ptr, rx_tail);
    return LPASS_OK;
}

int glink_smem_handshake(struct glink_smem_ring *ring, uint32_t local_cid,
                         const char *chan_name,
                         void (*ring_doorbell)(void *), void *doorbell_ctx,
                         unsigned max_polls)
{
    if (!ring || !chan_name) return LPASS_ERR_PARAM;

    int rc = glink_smem_send_version(ring, 1u, 0u);
    if (rc != LPASS_OK) return rc;
    if (ring_doorbell) ring_doorbell(doorbell_ctx);

    uint8_t tmp[64];
    size_t tmp_len = 0;
    uint16_t cmd = 0;
    for (unsigned i = 0; i < max_polls && !ring->version_acked; ++i) {
        (void)glink_smem_poll_rx(ring, tmp, sizeof(tmp), &tmp_len, &cmd);
    }
    if (!ring->version_acked) return LPASS_ERR_STATE;

    rc = glink_smem_send_open(ring, local_cid, chan_name);
    if (rc != LPASS_OK) return rc;
    rc = glink_smem_send_rx_intent(ring, 1u, 4096u);
    if (rc != LPASS_OK) return rc;
    if (ring_doorbell) ring_doorbell(doorbell_ctx);

    for (unsigned i = 0; i < max_polls && (!ring->channel_open || !ring->remote_intent_ready); ++i) {
        (void)glink_smem_poll_rx(ring, tmp, sizeof(tmp), &tmp_len, &cmd);
    }
    return (ring->channel_open && ring->remote_intent_ready) ? LPASS_OK : LPASS_ERR_STATE;
}

// ---------------------------------------------------------------------------
// ADSP PIL ELF32/ELF64 .mdt Segment Planner
// ---------------------------------------------------------------------------

int pil_elf_plan_segments(const uint8_t *mdt_buf, size_t mdt_len,
                          uint64_t region_phys, uint64_t region_size,
                          struct pil_elf_plan *out_plan)
{
    if (!mdt_buf || !out_plan || mdt_len < 52u || region_size == 0u) {
        return LPASS_ERR_PARAM;
    }
    if (mdt_buf[0] != 0x7Fu || mdt_buf[1] != 'E' ||
        mdt_buf[2] != 'L' || mdt_buf[3] != 'F') {
        return LPASS_ERR_PROTO;
    }
    uint8_t ei_class = mdt_buf[4];
    if (ei_class != 1u && ei_class != 2u) {
        return LPASS_ERR_PROTO;
    }

    memset(out_plan, 0, sizeof(*out_plan));
    out_plan->elf_class = ei_class;
    out_plan->min_paddr = UINT64_MAX;

    uint64_t phoff = 0;
    uint16_t phentsize = 0;
    uint16_t phnum = 0;
    if (ei_class == 1u) {
        if (mdt_len < 52u) return LPASS_ERR_PROTO;
        out_plan->entry_addr = get_le32(&mdt_buf[24]);
        phoff = get_le32(&mdt_buf[28]);
        phentsize = get_le16(&mdt_buf[42]);
        phnum = get_le16(&mdt_buf[44]);
        if (phentsize < 32u) return LPASS_ERR_PROTO;
    } else {
        if (mdt_len < 64u) return LPASS_ERR_PROTO;
        out_plan->entry_addr = get_le64(&mdt_buf[24]);
        phoff = get_le64(&mdt_buf[32]);
        phentsize = get_le16(&mdt_buf[54]);
        phnum = get_le16(&mdt_buf[56]);
        if (phentsize < 56u) return LPASS_ERR_PROTO;
    }

    if (phnum == 0u || phnum > PIL_MAX_SEGMENTS) {
        return LPASS_ERR_PROTO;
    }
    uint64_t ph_table_bytes = (uint64_t)phnum * (uint64_t)phentsize;
    if (phoff > mdt_len || ph_table_bytes > mdt_len - phoff) {
        return LPASS_ERR_PROTO;
    }

    uint64_t region_end = region_phys + region_size;
    if (region_end < region_phys) {
        return LPASS_ERR_PARAM;
    }

    for (uint16_t i = 0; i < phnum; ++i) {
        const uint8_t *ph = mdt_buf + phoff + (size_t)i * (size_t)phentsize;
        uint32_t p_type = get_le32(&ph[0]);
        if (p_type != 1u) { // PT_LOAD
            continue;
        }
        uint64_t offset, paddr, filesz, memsz;
        uint32_t flags;
        if (ei_class == 1u) {
            offset = get_le32(&ph[4]);
            paddr = get_le32(&ph[12]);
            filesz = get_le32(&ph[16]);
            memsz = get_le32(&ph[20]);
            flags = get_le32(&ph[24]);
        } else {
            flags = get_le32(&ph[4]);
            offset = get_le64(&ph[8]);
            paddr = get_le64(&ph[24]);
            filesz = get_le64(&ph[32]);
            memsz = get_le64(&ph[40]);
        }
        if (filesz > memsz || memsz == 0u) {
            return LPASS_ERR_PROTO;
        }
        if (paddr < region_phys || paddr >= region_end || memsz > region_end - paddr) {
            return LPASS_ERR_PROTO;
        }
        struct pil_elf_seg *s = &out_plan->segs[out_plan->seg_count++];
        s->seg_index = i;
        s->file_offset = offset;
        s->paddr = paddr;
        s->filesz = filesz;
        s->memsz = memsz;
        s->flags = flags;
        if (paddr < out_plan->min_paddr) out_plan->min_paddr = paddr;
        if (paddr + memsz > out_plan->max_paddr) out_plan->max_paddr = paddr + memsz;
    }
    return (out_plan->seg_count > 0u) ? LPASS_OK : LPASS_ERR_PROTO;
}

// ---------------------------------------------------------------------------
// APR v2 & Q6AFE / Q6ASM Builders
// ---------------------------------------------------------------------------

uint16_t apr_make_hdr_field(uint8_t msg_type, uint8_t hdr_bytes)
{
    uint16_t words = (uint16_t)((hdr_bytes / 4u) & 0x0Fu);
    uint16_t type = (uint16_t)(msg_type & 0x03u);
    return (uint16_t)(APR_PKT_VER | (words << 4) | (type << 8));
}

int apr_encode_packet(uint8_t *out, size_t cap, const struct apr_pkt_hdr *hdr,
                      const void *payload, size_t payload_len, size_t *out_len)
{
    if (!out || !hdr || !out_len) {
        return LPASS_ERR_PARAM;
    }
    if (payload_len > 0u && !payload) {
        return LPASS_ERR_PARAM;
    }
    if (payload_len > (size_t)(UINT16_MAX - APR_HDR_SIZE)) {
        return LPASS_ERR_PARAM;
    }
    size_t total = APR_HDR_SIZE + payload_len;
    if (total > cap) {
        return LPASS_ERR_NOMEM;
    }

    put_le16(&out[0], hdr->hdr_field);
    put_le16(&out[2], (uint16_t)total);
    out[4] = hdr->src_svc;
    out[5] = hdr->src_domain;
    put_le16(&out[6], hdr->src_port);
    out[8] = hdr->dest_svc;
    out[9] = hdr->dest_domain;
    put_le16(&out[10], hdr->dest_port);
    put_le32(&out[12], hdr->token);
    put_le32(&out[16], hdr->opcode);

    if (payload_len > 0u) {
        memcpy(&out[APR_HDR_SIZE], payload, payload_len);
    }
    *out_len = total;
    return LPASS_OK;
}

int apr_decode_header(const uint8_t *pkt, size_t len, struct apr_pkt_hdr *out_hdr)
{
    if (!pkt || !out_hdr) {
        return LPASS_ERR_PARAM;
    }
    if (len < APR_HDR_SIZE) {
        return LPASS_ERR_PROTO;
    }
    uint16_t hdr_field = get_le16(&pkt[0]);
    uint16_t pkt_size = get_le16(&pkt[2]);
    uint16_t hdr_words = (hdr_field >> 4) & 0x0Fu;
    if ((hdr_field & 0x0Fu) != APR_PKT_VER || hdr_words < APR_HDR_LEN_WORDS) {
        return LPASS_ERR_PROTO;
    }
    if (pkt_size < APR_HDR_SIZE || (size_t)pkt_size > len) {
        return LPASS_ERR_PROTO;
    }

    out_hdr->hdr_field = hdr_field;
    out_hdr->pkt_size = pkt_size;
    out_hdr->src_svc = pkt[4];
    out_hdr->src_domain = pkt[5];
    out_hdr->src_port = get_le16(&pkt[6]);
    out_hdr->dest_svc = pkt[8];
    out_hdr->dest_domain = pkt[9];
    out_hdr->dest_port = get_le16(&pkt[10]);
    out_hdr->token = get_le32(&pkt[12]);
    out_hdr->opcode = get_le32(&pkt[16]);
    return LPASS_OK;
}

static struct apr_pkt_hdr make_adsp_hdr(uint8_t dest_svc, uint16_t dest_port,
                                        uint16_t src_port, uint32_t token,
                                        uint32_t opcode)
{
    struct apr_pkt_hdr h;
    memset(&h, 0, sizeof(h));
    h.hdr_field = apr_make_hdr_field(APR_MSG_TYPE_SEQ_CMD, APR_HDR_SIZE);
    h.src_svc = dest_svc;
    h.src_domain = APR_DOMAIN_APPS;
    h.src_port = src_port;
    h.dest_svc = dest_svc;
    h.dest_domain = APR_DOMAIN_ADSP;
    h.dest_port = dest_port;
    h.token = token;
    h.opcode = opcode;
    return h;
}

int q6afe_build_tdm_set_param(uint8_t *out, size_t cap, uint32_t token,
                              const struct q6afe_tdm_cfg *cfg, size_t *out_len)
{
    if (!cfg) return LPASS_ERR_PARAM;
    if (cfg->sample_rate == 0u || cfg->num_channels == 0u ||
        cfg->nslots_per_frame == 0u || cfg->slot_width == 0u) {
        return LPASS_ERR_PARAM;
    }

    uint8_t payload[52];
    memset(payload, 0, sizeof(payload));
    put_le16(&payload[0], cfg->port_id);
    put_le32(&payload[4], 24u + 12u);

    put_le32(&payload[16], AFE_MODULE_AUDIO_DEV_INTERFACE);
    put_le32(&payload[20], AFE_PARAM_ID_TDM_CONFIG);
    put_le16(&payload[24], 24u);

    put_le32(&payload[28], AFE_API_VERSION_TDM_CONFIG);
    put_le16(&payload[32], cfg->num_channels);
    put_le16(&payload[34], cfg->bit_width);
    put_le32(&payload[36], cfg->sample_rate);
    put_le16(&payload[40], AFE_TDM_DATA_FORMAT_LINEAR);
    put_le16(&payload[42], cfg->sync_mode);
    put_le16(&payload[44], cfg->sync_src);
    put_le16(&payload[46], cfg->nslots_per_frame);
    put_le16(&payload[48], cfg->slot_width);
    put_le16(&payload[50], (uint16_t)(cfg->slot_mask & 0xFFFFu));

    struct apr_pkt_hdr hdr = make_adsp_hdr(APR_SVC_ADSP_AFE, 0u, 0u,
                                           token, AFE_PORT_CMD_SET_PARAM_V2);
    return apr_encode_packet(out, cap, &hdr, payload, sizeof(payload), out_len);
}

int q6afe_build_port_cmd(uint8_t *out, size_t cap, uint32_t token,
                         uint16_t port_id, uint32_t opcode, size_t *out_len)
{
    uint8_t payload[4];
    memset(payload, 0, sizeof(payload));
    put_le16(&payload[0], port_id);
    struct apr_pkt_hdr hdr = make_adsp_hdr(APR_SVC_ADSP_AFE, 0u, 0u, token, opcode);
    return apr_encode_packet(out, cap, &hdr, payload, sizeof(payload), out_len);
}

static uint16_t make_asm_port(uint16_t session_id, uint16_t stream_id)
{
    return (uint16_t)(((session_id & 0xFFu) << 8) | (stream_id & 0xFFu));
}

int q6asm_build_mem_map_regions(uint8_t *out, size_t cap, uint32_t token,
                                uint16_t session_id, uint64_t phys_addr,
                                uint32_t size_bytes, size_t *out_len)
{
    if (phys_addr == 0ULL || size_bytes == 0u) return LPASS_ERR_PARAM;
    // avs_cmd_shared_mem_map_regions_t (16B) + avs_shared_map_region_payload_t (16B) = 32B
    uint8_t payload[32];
    memset(payload, 0, sizeof(payload));
    put_le16(&payload[0], 0u);          // mem_pool_id = ADSP_MEMORY_MAP_SHMEM8_4K_POOL
    put_le16(&payload[2], 1u);          // num_regions = 1
    put_le32(&payload[4], 0u);          // property_flag = 0 (physical)
    put_le32(&payload[16], (uint32_t)(phys_addr & 0xFFFFFFFFu));
    put_le32(&payload[20], (uint32_t)((phys_addr >> 32) & 0xFFFFFFFFu));
    put_le32(&payload[24], size_bytes);

    uint16_t port = make_asm_port(session_id, 0u);
    struct apr_pkt_hdr hdr = make_adsp_hdr(APR_SVC_ADSP_ASM, port, port,
                                           token, ASM_CMD_SHARED_MEM_MAP_REGIONS);
    return apr_encode_packet(out, cap, &hdr, payload, sizeof(payload), out_len);
}

int q6asm_build_mem_unmap_regions(uint8_t *out, size_t cap, uint32_t token,
                                  uint16_t session_id, uint32_t mem_map_handle,
                                  size_t *out_len)
{
    if (mem_map_handle == 0u) return LPASS_ERR_PARAM;
    uint8_t payload[4];
    put_le32(&payload[0], mem_map_handle);
    uint16_t port = make_asm_port(session_id, 0u);
    struct apr_pkt_hdr hdr = make_adsp_hdr(APR_SVC_ADSP_ASM, port, port,
                                           token, ASM_CMD_SHARED_MEM_UNMAP_REGIONS);
    return apr_encode_packet(out, cap, &hdr, payload, sizeof(payload), out_len);
}

int q6asm_build_open_write_v3(uint8_t *out, size_t cap, uint32_t token,
                              uint16_t session_id, uint16_t stream_id,
                              uint32_t sample_rate, uint16_t channels,
                              uint16_t bits_per_sample, size_t *out_len)
{
    if (sample_rate == 0u || channels == 0u ||
        (bits_per_sample != 16u && bits_per_sample != 24u && bits_per_sample != 32u)) {
        return LPASS_ERR_PARAM;
    }

    uint8_t payload[52];
    memset(payload, 0, sizeof(payload));
    put_le16(&payload[6], bits_per_sample);
    put_le32(&payload[8], 0x00010BE5u);
    put_le32(&payload[12], 0x00010C57u);

    put_le16(&payload[24], channels);
    put_le16(&payload[26], bits_per_sample);
    put_le32(&payload[28], sample_rate);
    put_le16(&payload[32], 1u);
    for (uint16_t i = 0; i < channels && i < 8u; ++i) {
        payload[36u + i] = (uint8_t)(i + 1u);
    }

    uint16_t port = make_asm_port(session_id, stream_id);
    struct apr_pkt_hdr hdr = make_adsp_hdr(APR_SVC_ADSP_ASM, port, port,
                                           token, ASM_STREAM_CMD_OPEN_WRITE_V3);
    return apr_encode_packet(out, cap, &hdr, payload, sizeof(payload), out_len);
}

int q6asm_build_run_v2(uint8_t *out, size_t cap, uint32_t token,
                       uint16_t session_id, uint16_t stream_id, size_t *out_len)
{
    uint8_t payload[16];
    memset(payload, 0, sizeof(payload));
    uint16_t port = make_asm_port(session_id, stream_id);
    struct apr_pkt_hdr hdr = make_adsp_hdr(APR_SVC_ADSP_ASM, port, port,
                                           token, ASM_SESSION_CMD_RUN_V2);
    return apr_encode_packet(out, cap, &hdr, payload, sizeof(payload), out_len);
}

int q6asm_build_write_v2(uint8_t *out, size_t cap, uint32_t token,
                         uint16_t session_id, uint16_t stream_id,
                         uint32_t mem_map_handle, uint64_t phys_addr,
                         uint32_t size_bytes, uint32_t flags, size_t *out_len)
{
    if (size_bytes == 0u || phys_addr == 0ULL) {
        return LPASS_ERR_PARAM;
    }
    uint8_t payload[32];
    memset(payload, 0, sizeof(payload));
    put_le32(&payload[0], (uint32_t)(phys_addr & 0xFFFFFFFFu));
    put_le32(&payload[4], (uint32_t)((phys_addr >> 32) & 0xFFFFFFFFu));
    put_le32(&payload[8], mem_map_handle);
    put_le32(&payload[12], size_bytes);
    put_le32(&payload[24], flags);

    uint16_t port = make_asm_port(session_id, stream_id);
    struct apr_pkt_hdr hdr = make_adsp_hdr(APR_SVC_ADSP_ASM, port, port,
                                           token, ASM_DATA_CMD_WRITE_V2);
    return apr_encode_packet(out, cap, &hdr, payload, sizeof(payload), out_len);
}

int q6asm_build_close(uint8_t *out, size_t cap, uint32_t token,
                      uint16_t session_id, uint16_t stream_id, size_t *out_len)
{
    uint16_t port = make_asm_port(session_id, stream_id);
    struct apr_pkt_hdr hdr = make_adsp_hdr(APR_SVC_ADSP_ASM, port, port,
                                           token, ASM_STREAM_CMD_CLOSE);
    return apr_encode_packet(out, cap, &hdr, NULL, 0u, out_len);
}

// ---------------------------------------------------------------------------
// High-Level LPASS Audio Lifecycle
// ---------------------------------------------------------------------------

static int send_apr_and_notify(struct sm8250_lpass_audio *ctx,
                               const uint8_t *pkt, size_t len)
{
    if (!ctx || !ctx->ops || !ctx->ops->send_apr) {
        return LPASS_ERR_PARAM;
    }
    int rc = ctx->ops->send_apr(ctx->ops->ctx, pkt, len);
    if (rc != 0) {
        return LPASS_ERR_IO;
    }
    ctx->apr_tx_count++;
    if (ctx->ops->ring_ipcc) {
        ctx->ops->ring_ipcc(ctx->ops->ctx, SM8250_IPCC_CLIENT_LPASS,
                            SM8250_IPCC_SIGNAL_GLINK);
    }
    return LPASS_OK;
}

void sm8250_lpass_audio_init(struct sm8250_lpass_audio *ctx,
                             const struct sm8250_lpass_transport_ops *ops)
{
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->ops = ops;
    ctx->state = LPASS_STATE_UNINIT;
    ctx->next_token = 1u;
    ctx->asm_session_id = 1u;
    ctx->asm_stream_id = 1u;
    ctx->tdm.port_id = AFE_PORT_ID_TERTIARY_TDM_RX_0;
    ctx->tdm.sample_rate = 48000u;
    ctx->tdm.bit_width = 16u;
    ctx->tdm.num_channels = 8u;
    ctx->tdm.nslots_per_frame = 8u;
    ctx->tdm.slot_width = 32u;
    ctx->tdm.slot_mask = 0xFFu;
    ctx->tdm.sync_mode = AFE_TDM_SYNC_SHORT;
    ctx->tdm.sync_src = AFE_TDM_SYNC_SRC_INTERNAL;
    ctx->tdm.invert_sync = 1u;
    ctx->tdm.data_delay = 1u;
}

int sm8250_lpass_audio_bringup(struct sm8250_lpass_audio *ctx)
{
    if (!ctx || !ctx->ops || !ctx->ops->pil_boot_adsp || !ctx->ops->glink_open) {
        return LPASS_ERR_PARAM;
    }
    int rc = ctx->ops->pil_boot_adsp(ctx->ops->ctx);
    if (rc != 0) {
        return LPASS_ERR_IO;
    }
    ctx->state = LPASS_STATE_PIL_READY;

    rc = ctx->ops->glink_open(ctx->ops->ctx, SM8250_GLINK_LABEL_LPASS,
                              SM8250_APR_GLINK_CHANNEL);
    if (rc != 0) {
        return LPASS_ERR_IO;
    }
    ctx->state = LPASS_STATE_GLINK_OPEN;
    ctx->state = LPASS_STATE_APR_READY;
    return LPASS_OK;
}

int sm8250_lpass_audio_start_tdm(struct sm8250_lpass_audio *ctx,
                                 const struct q6afe_tdm_cfg *cfg)
{
    if (!ctx || !cfg) return LPASS_ERR_PARAM;
    if (ctx->state < LPASS_STATE_APR_READY) return LPASS_ERR_STATE;

    uint8_t pkt[128];
    size_t len = 0;
    int rc = q6afe_build_tdm_set_param(pkt, sizeof(pkt), ctx->next_token++, cfg, &len);
    if (rc != LPASS_OK) return rc;
    rc = send_apr_and_notify(ctx, pkt, len);
    if (rc != LPASS_OK) return rc;

    rc = q6afe_build_port_cmd(pkt, sizeof(pkt), ctx->next_token++,
                              cfg->port_id, AFE_PORT_CMD_DEVICE_START, &len);
    if (rc != LPASS_OK) return rc;
    rc = send_apr_and_notify(ctx, pkt, len);
    if (rc != LPASS_OK) return rc;

    ctx->tdm = *cfg;
    ctx->state = LPASS_STATE_AFE_STARTED;
    return LPASS_OK;
}

int sm8250_lpass_audio_map_pcm_buffer(struct sm8250_lpass_audio *ctx,
                                      uint64_t phys_addr, uint32_t size_bytes)
{
    if (!ctx) return LPASS_ERR_PARAM;
    if (ctx->state < LPASS_STATE_APR_READY) return LPASS_ERR_STATE;

    uint8_t pkt[96];
    size_t len = 0;
    int rc = q6asm_build_mem_map_regions(pkt, sizeof(pkt), ctx->next_token++,
                                         ctx->asm_session_id, phys_addr,
                                         size_bytes, &len);
    if (rc != LPASS_OK) return rc;
    return send_apr_and_notify(ctx, pkt, len);
}

int sm8250_lpass_audio_unmap_pcm_buffer(struct sm8250_lpass_audio *ctx)
{
    if (!ctx) return LPASS_ERR_PARAM;
    if (ctx->mem_map_handle == 0u) return LPASS_OK;

    uint8_t pkt[64];
    size_t len = 0;
    int rc = q6asm_build_mem_unmap_regions(pkt, sizeof(pkt), ctx->next_token++,
                                           ctx->asm_session_id,
                                           ctx->mem_map_handle, &len);
    if (rc != LPASS_OK) return rc;
    ctx->mem_map_handle = 0u;
    return send_apr_and_notify(ctx, pkt, len);
}

int sm8250_lpass_audio_open_and_run_pcm(struct sm8250_lpass_audio *ctx,
                                        uint32_t sample_rate,
                                        uint16_t channels,
                                        uint16_t bits_per_sample)
{
    if (!ctx) return LPASS_ERR_PARAM;
    if (ctx->state < LPASS_STATE_AFE_STARTED) return LPASS_ERR_STATE;

    uint8_t pkt[128];
    size_t len = 0;
    int rc = q6asm_build_open_write_v3(pkt, sizeof(pkt), ctx->next_token++,
                                       ctx->asm_session_id, ctx->asm_stream_id,
                                       sample_rate, channels, bits_per_sample, &len);
    if (rc != LPASS_OK) return rc;
    rc = send_apr_and_notify(ctx, pkt, len);
    if (rc != LPASS_OK) return rc;

    rc = q6asm_build_run_v2(pkt, sizeof(pkt), ctx->next_token++,
                            ctx->asm_session_id, ctx->asm_stream_id, &len);
    if (rc != LPASS_OK) return rc;
    rc = send_apr_and_notify(ctx, pkt, len);
    if (rc != LPASS_OK) return rc;

    ctx->state = LPASS_STATE_ASM_RUNNING;
    return LPASS_OK;
}

int sm8250_lpass_audio_submit_pcm(struct sm8250_lpass_audio *ctx,
                                  uint64_t phys_addr, uint32_t size_bytes)
{
    if (!ctx) return LPASS_ERR_PARAM;
    if (ctx->state != LPASS_STATE_ASM_RUNNING) return LPASS_ERR_STATE;

    uint8_t pkt[96];
    size_t len = 0;
    int rc = q6asm_build_write_v2(pkt, sizeof(pkt), ctx->next_token++,
                                  ctx->asm_session_id, ctx->asm_stream_id,
                                  ctx->mem_map_handle, phys_addr,
                                  size_bytes, 0u, &len);
    if (rc != LPASS_OK) return rc;
    rc = send_apr_and_notify(ctx, pkt, len);
    if (rc != LPASS_OK) return rc;

    ctx->frames_submitted++;
    return LPASS_OK;
}

int sm8250_lpass_audio_handle_apr_rx(struct sm8250_lpass_audio *ctx,
                                     const uint8_t *pkt, size_t len)
{
    if (!ctx || !pkt) return LPASS_ERR_PARAM;
    struct apr_pkt_hdr hdr;
    int rc = apr_decode_header(pkt, len, &hdr);
    if (rc != LPASS_OK) return rc;

    ctx->apr_rx_count++;
    const uint8_t *payload = pkt + APR_HDR_SIZE;
    size_t plen = (size_t)hdr.pkt_size - APR_HDR_SIZE;

    if (hdr.opcode == ASM_BASIC_RSP_RESULT && plen >= 8u) {
        ctx->last_rsp_status = get_le32(&payload[4]);
        return (ctx->last_rsp_status == 0u) ? LPASS_OK : LPASS_ERR_IO;
    }
    if (hdr.opcode == ASM_CMDRSP_SHARED_MEM_MAP_REGIONS && plen >= 4u) {
        ctx->mem_map_handle = get_le32(&payload[0]);
        return (ctx->mem_map_handle != 0u) ? LPASS_OK : LPASS_ERR_IO;
    }
    if (hdr.opcode == ASM_DATA_EVENT_WRITE_DONE_V2 && plen >= 16u) {
        uint32_t status = get_le32(&payload[12]);
        ctx->last_rsp_status = status;
        ctx->frames_completed++;
        return (status == 0u) ? LPASS_OK : LPASS_ERR_IO;
    }
    return LPASS_OK;
}

int sm8250_lpass_audio_stop(struct sm8250_lpass_audio *ctx)
{
    if (!ctx) return LPASS_ERR_PARAM;
    if (ctx->state < LPASS_STATE_AFE_STARTED) return LPASS_OK;

    uint8_t pkt[64];
    size_t len = 0;
    int rc;
    if (ctx->state == LPASS_STATE_ASM_RUNNING) {
        rc = q6asm_build_close(pkt, sizeof(pkt), ctx->next_token++,
                               ctx->asm_session_id, ctx->asm_stream_id, &len);
        if (rc != LPASS_OK) return rc;
        rc = send_apr_and_notify(ctx, pkt, len);
        if (rc != LPASS_OK) return rc;
    }

    rc = q6afe_build_port_cmd(pkt, sizeof(pkt), ctx->next_token++,
                              ctx->tdm.port_id, AFE_PORT_CMD_DEVICE_STOP, &len);
    if (rc != LPASS_OK) return rc;
    rc = send_apr_and_notify(ctx, pkt, len);
    if (rc != LPASS_OK) return rc;

    ctx->state = LPASS_STATE_APR_READY;
    return LPASS_OK;
}

// ---------------------------------------------------------------------------
// Pure-integer 48kHz Multi-Channel S16LE Test Tone Generator
// ---------------------------------------------------------------------------

// 16-entry quarter-wave sine LUT (scaled by 32767)
static const int16_t k_qtr_sine[17] = {
    0, 3212, 6393, 9512, 12539, 15446, 18204, 20787,
    23170, 25329, 27245, 28898, 30273, 31356, 32137, 32609, 32767
};

static int16_t eval_sine_64(uint32_t idx64, int16_t amp)
{
    uint32_t q = (idx64 >> 4) & 3u;
    uint32_t off = idx64 & 15u;
    int32_t s;
    if (q == 0u) {
        s = k_qtr_sine[off];
    } else if (q == 1u) {
        s = k_qtr_sine[16u - off];
    } else if (q == 2u) {
        s = -k_qtr_sine[off];
    } else {
        s = -k_qtr_sine[16u - off];
    }
    return (int16_t)((s * (int32_t)amp) / 32767);
}

int enuma_audio_generate_test_tone_s16(int16_t *pcm_out, size_t frames,
                                       uint16_t channels, uint32_t sample_rate,
                                       uint32_t freq_hz, int16_t amplitude)
{
    if (!pcm_out || frames == 0u || channels == 0u || channels > 8u ||
        sample_rate == 0u || freq_hz == 0u) {
        return LPASS_ERR_PARAM;
    }
    uint32_t phase = 0u;
    uint32_t phase_step = (uint32_t)(((uint64_t)freq_hz << 32) / (uint64_t)sample_rate);
    for (size_t f = 0; f < frames; ++f) {
        int16_t sample = eval_sine_64(phase >> 26, amplitude);
        for (uint16_t ch = 0; ch < channels; ++ch) {
            pcm_out[f * (size_t)channels + (size_t)ch] = sample;
        }
        phase += phase_step;
    }
    return LPASS_OK;
}
