// SPDX-License-Identifier: BSD-2-Clause-Patent
// QCA6390 (ath11k PCIe) BHI/BHIe, MHI v1.0, QRTR, QMI WLFW, CE, HTC & WMI implementation.
#include "Qca6390Wifi.h"
#include <string.h>

#define MHI_POLL_LIMIT          500u
#define BHI_POLL_LIMIT          500u
#define QRTR_HDR_V1_SIZE        32u
#define QRTR_CTRL_PKT_SIZE      20u

#define CTRL_SEG_CHAN_OFF       0x0000u
#define CTRL_SEG_EVT_OFF        0x0800u
#define CTRL_SEG_CMD_RING_OFF   0x0900u
#define CTRL_SEG_EVT0_RING_OFF  0x0C00u
#define CTRL_SEG_EVT1_RING_OFF  0x0E00u
#define CTRL_SEG_TOTAL_SIZE     0x1000u

static uint32_t bar0_rd32(const struct qca6390_wifi *dev, uint32_t off) {
    return dev->ops->bar0_read32(dev->ops->ctx, off);
}

static void bar0_wr32(const struct qca6390_wifi *dev, uint32_t off, uint32_t val) {
    dev->ops->bar0_write32(dev->ops->ctx, off, val);
}

static void delay_ms(const struct qca6390_wifi *dev, unsigned ms) {
    if (dev->ops->delay_ms) {
        dev->ops->delay_ms(dev->ops->ctx, ms);
    }
}

static uint16_t get_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_le64(uint8_t *p, uint64_t v) {
    put_le32(p, (uint32_t)(v & 0xFFFFFFFFu));
    put_le32(p + 4u, (uint32_t)(v >> 32));
}

static int validate_dev(const struct qca6390_wifi *dev) {
    if (!dev || !dev->ops || !dev->ops->bar0_read32 || !dev->ops->bar0_write32) {
        return QCA6390_ERR_PARAM;
    }
    return QCA6390_OK;
}

int qca6390_wifi_init(struct qca6390_wifi *dev, const struct qca6390_bus_ops *ops, uint32_t mhi_base) {
    if (!dev || !ops || !ops->bar0_read32 || !ops->bar0_write32) {
        return QCA6390_ERR_PARAM;
    }
    memset(dev, 0, sizeof(*dev));
    dev->ops = ops;
    dev->mhi_base = (mhi_base != 0u) ? mhi_base : QCA6390_DEFAULT_MHI_BASE;

    uint32_t reglen = bar0_rd32(dev, dev->mhi_base + MHI_REGLEN_OFF);
    if (reglen == 0u || reglen == 0xFFFFFFFFu) {
        return QCA6390_ERR_NODEV;
    }

    dev->mhi_ver = bar0_rd32(dev, dev->mhi_base + MHI_VER_OFF);
    uint32_t bhi_off = bar0_rd32(dev, dev->mhi_base + MHI_BHI_OFFSET_REG);
    dev->bhi_base = (bhi_off != 0u && bhi_off != 0xFFFFFFFFu) ? bhi_off : (dev->mhi_base + 0x0200u);
    uint32_t bhie_off = bar0_rd32(dev, dev->mhi_base + MHI_BHIE_OFFSET_REG);
    dev->bhie_base = (bhie_off != 0u && bhie_off != 0xFFFFFFFFu) ? bhie_off : (dev->bhi_base + 0x0100u);

    uint32_t ee = bar0_rd32(dev, dev->bhi_base + BHI_EXECENV_OFF);
    dev->exec_env = (enum mhi_ee)ee;

    uint32_t st = bar0_rd32(dev, dev->mhi_base + MHI_STATUS_OFF);
    dev->mhi_state = (enum mhi_state)((st & MHI_STATUS_STATE_MASK) >> MHI_STATUS_STATE_SHIFT);
    dev->initialized = 1;
    return QCA6390_OK;
}

void qca6390_wifi_deinit(struct qca6390_wifi *dev) {
    if (!dev) return;
    if (dev->ops && dev->ops->dma_free) {
        if (dev->ipcr_tx_pkt.cpu) dev->ops->dma_free(dev->ops->ctx, &dev->ipcr_tx_pkt);
        if (dev->ce_wmi_rx.ring.cpu) dev->ops->dma_free(dev->ops->ctx, &dev->ce_wmi_rx.ring);
        if (dev->ce_wmi_tx.ring.cpu) dev->ops->dma_free(dev->ops->ctx, &dev->ce_wmi_tx.ring);
        if (dev->bhie_vec_buf.cpu) dev->ops->dma_free(dev->ops->ctx, &dev->bhie_vec_buf);
        if (dev->fw_buf.cpu) dev->ops->dma_free(dev->ops->ctx, &dev->fw_buf);
        if (dev->ipcr_rx_ring.cpu) dev->ops->dma_free(dev->ops->ctx, &dev->ipcr_rx_ring);
        if (dev->ipcr_tx_ring.cpu) dev->ops->dma_free(dev->ops->ctx, &dev->ipcr_tx_ring);
        if (dev->ctrl_seg.cpu) dev->ops->dma_free(dev->ops->ctx, &dev->ctrl_seg);
    }
    memset(&dev->ipcr_tx_pkt, 0, sizeof(dev->ipcr_tx_pkt));
    memset(&dev->ce_wmi_rx, 0, sizeof(dev->ce_wmi_rx));
    memset(&dev->ce_wmi_tx, 0, sizeof(dev->ce_wmi_tx));
    memset(&dev->bhie_vec_buf, 0, sizeof(dev->bhie_vec_buf));
    memset(&dev->fw_buf, 0, sizeof(dev->fw_buf));
    memset(&dev->ipcr_rx_ring, 0, sizeof(dev->ipcr_rx_ring));
    memset(&dev->ipcr_tx_ring, 0, sizeof(dev->ipcr_tx_ring));
    memset(&dev->ctrl_seg, 0, sizeof(dev->ctrl_seg));
    dev->initialized = 0;
    dev->ipcr_ready = 0;
}

int qca6390_bhi_load_firmware(struct qca6390_wifi *dev, const void *fw_data, size_t fw_size) {
    int rc = validate_dev(dev);
    if (rc != QCA6390_OK || !dev->initialized) return QCA6390_ERR_PARAM;
    if (!fw_data || fw_size == 0u || fw_size > 0x01000000u) return QCA6390_ERR_PARAM;
    if (!dev->ops->dma_alloc || !dev->ops->dma_free) return QCA6390_ERR_PARAM;

    if (dev->fw_buf.cpu) {
        dev->ops->dma_free(dev->ops->ctx, &dev->fw_buf);
        memset(&dev->fw_buf, 0, sizeof(dev->fw_buf));
    }

    rc = dev->ops->dma_alloc(dev->ops->ctx, fw_size, &dev->fw_buf);
    if (rc != 0 || !dev->fw_buf.cpu) {
        return QCA6390_ERR_NOMEM;
    }
    memcpy(dev->fw_buf.cpu, fw_data, fw_size);

    bar0_wr32(dev, dev->bhi_base + BHI_INTVEC_OFF, 0u);
    bar0_wr32(dev, dev->bhi_base + BHI_IMGADDR_LOW_OFF, (uint32_t)(dev->fw_buf.iova & 0xFFFFFFFFu));
    bar0_wr32(dev, dev->bhi_base + BHI_IMGADDR_HIGH_OFF, (uint32_t)(dev->fw_buf.iova >> 32));
    bar0_wr32(dev, dev->bhi_base + BHI_IMGSIZE_OFF, (uint32_t)fw_size);
    bar0_wr32(dev, dev->bhi_base + BHI_IMGTXDB_OFF, 1u);

    for (unsigned i = 0; i < BHI_POLL_LIMIT; ++i) {
        uint32_t st = bar0_rd32(dev, dev->bhi_base + BHI_STATUS_OFF);
        uint32_t masked = st & BHI_STATUS_MASK;
        if (masked == BHI_STATUS_SUCCESS) {
            dev->exec_env = (enum mhi_ee)bar0_rd32(dev, dev->bhi_base + BHI_EXECENV_OFF);
            return QCA6390_OK;
        }
        if (masked == BHI_STATUS_ERROR) {
            return QCA6390_ERR_IO;
        }
        delay_ms(dev, 5u);
    }
    return QCA6390_ERR_TIMEOUT;
}

int qca6390_bhie_load_segments(struct qca6390_wifi *dev, const void *fw_data, size_t fw_size) {
    int rc = validate_dev(dev);
    if (rc != QCA6390_OK || !dev->initialized) return QCA6390_ERR_PARAM;
    if (!fw_data || fw_size == 0u || fw_size > 0x02000000u) return QCA6390_ERR_PARAM;
    if (!dev->ops->dma_alloc || !dev->ops->dma_free) return QCA6390_ERR_PARAM;

    if (dev->fw_buf.cpu) {
        dev->ops->dma_free(dev->ops->ctx, &dev->fw_buf);
        memset(&dev->fw_buf, 0, sizeof(dev->fw_buf));
    }
    if (dev->bhie_vec_buf.cpu) {
        dev->ops->dma_free(dev->ops->ctx, &dev->bhie_vec_buf);
        memset(&dev->bhie_vec_buf, 0, sizeof(dev->bhie_vec_buf));
    }

    rc = dev->ops->dma_alloc(dev->ops->ctx, fw_size, &dev->fw_buf);
    if (rc != 0 || !dev->fw_buf.cpu) return QCA6390_ERR_NOMEM;
    memcpy(dev->fw_buf.cpu, fw_data, fw_size);

    size_t nseg = (fw_size + BHIE_MAX_SEG_SIZE - 1u) / BHIE_MAX_SEG_SIZE;
    size_t vec_bytes = nseg * sizeof(struct bhie_vec_entry);
    rc = dev->ops->dma_alloc(dev->ops->ctx, vec_bytes, &dev->bhie_vec_buf);
    if (rc != 0 || !dev->bhie_vec_buf.cpu) return QCA6390_ERR_NOMEM;

    struct bhie_vec_entry *vecs = (struct bhie_vec_entry *)dev->bhie_vec_buf.cpu;
    size_t rem = fw_size;
    size_t off = 0u;
    for (size_t i = 0; i < nseg; ++i) {
        size_t chunk = (rem > BHIE_MAX_SEG_SIZE) ? BHIE_MAX_SEG_SIZE : rem;
        vecs[i].addr = dev->fw_buf.iova + off;
        vecs[i].size = (uint64_t)chunk;
        off += chunk;
        rem -= chunk;
    }

    bar0_wr32(dev, dev->bhie_base + BHIE_TXVECADDR_LOW_OFF,
              (uint32_t)(dev->bhie_vec_buf.iova & 0xFFFFFFFFu));
    bar0_wr32(dev, dev->bhie_base + BHIE_TXVECADDR_HIGH_OFF,
              (uint32_t)(dev->bhie_vec_buf.iova >> 32));
    bar0_wr32(dev, dev->bhie_base + BHIE_TXVECSIZE_OFF, (uint32_t)vec_bytes);
    bar0_wr32(dev, dev->bhie_base + BHIE_TXVECDB_OFF, 1u);

    for (unsigned i = 0; i < BHI_POLL_LIMIT; ++i) {
        uint32_t st = bar0_rd32(dev, dev->bhie_base + BHIE_TXVECSTATUS_OFF);
        uint32_t code = st >> BHIE_TXVECSTATUS_STATUS_SHIFT;
        if (code == BHIE_TXVECSTATUS_COMPLETE) {
            dev->exec_env = (enum mhi_ee)bar0_rd32(dev, dev->bhi_base + BHI_EXECENV_OFF);
            return QCA6390_OK;
        }
        if (code == 2u) { // ERROR
            return QCA6390_ERR_IO;
        }
        delay_ms(dev, 5u);
    }
    return QCA6390_ERR_TIMEOUT;
}

int qca6390_mhi_power_up(struct qca6390_wifi *dev) {
    int rc = validate_dev(dev);
    if (rc != QCA6390_OK || !dev->initialized) return QCA6390_ERR_PARAM;
    if (!dev->ops->dma_alloc) return QCA6390_ERR_PARAM;

    if (!dev->ctrl_seg.cpu) {
        rc = dev->ops->dma_alloc(dev->ops->ctx, CTRL_SEG_TOTAL_SIZE, &dev->ctrl_seg);
        if (rc != 0 || !dev->ctrl_seg.cpu) return QCA6390_ERR_NOMEM;
    }
    memset(dev->ctrl_seg.cpu, 0, CTRL_SEG_TOTAL_SIZE);

    uint32_t st = bar0_rd32(dev, dev->mhi_base + MHI_STATUS_OFF);
    if (st & MHI_STATUS_SYSERR_MASK) {
        dev->mhi_state = MHI_STATE_SYS_ERR;
        return QCA6390_ERR_IO;
    }

    bar0_wr32(dev, dev->mhi_base + MHI_CTRL_OFF, MHI_CTRL_RESET_MASK);
    int ready = 0;
    for (unsigned i = 0; i < MHI_POLL_LIMIT; ++i) {
        st = bar0_rd32(dev, dev->mhi_base + MHI_STATUS_OFF);
        if (st & MHI_STATUS_SYSERR_MASK) {
            dev->mhi_state = MHI_STATE_SYS_ERR;
            return QCA6390_ERR_IO;
        }
        if ((st & MHI_STATUS_RESET_MASK) == 0u && (st & MHI_STATUS_READY_MASK) != 0u) {
            ready = 1;
            break;
        }
        delay_ms(dev, 5u);
    }
    if (!ready) return QCA6390_ERR_TIMEOUT;

    uint32_t mhicfg = ((uint32_t)QCA6390_MHI_NUM_EVENT_RINGS << 16) | 0x0001u;
    bar0_wr32(dev, dev->mhi_base + MHI_CFG_OFF, mhicfg);

    uint64_t cca = dev->ctrl_seg.iova + CTRL_SEG_CHAN_OFF;
    uint64_t eca = dev->ctrl_seg.iova + CTRL_SEG_EVT_OFF;
    uint64_t crc = dev->ctrl_seg.iova + CTRL_SEG_CMD_RING_OFF;

    bar0_wr32(dev, dev->mhi_base + MHI_ADDR_LOW_OFF, (uint32_t)(dev->ctrl_seg.iova & 0xFFFFFFFFu));
    bar0_wr32(dev, dev->mhi_base + MHI_ADDR_HIGH_OFF, (uint32_t)(dev->ctrl_seg.iova >> 32));
    bar0_wr32(dev, dev->mhi_base + MHI_CCABAP_LOWER_OFF, (uint32_t)(cca & 0xFFFFFFFFu));
    bar0_wr32(dev, dev->mhi_base + MHI_CCABAP_HIGHER_OFF, (uint32_t)(cca >> 32));
    bar0_wr32(dev, dev->mhi_base + MHI_ECABAP_LOWER_OFF, (uint32_t)(eca & 0xFFFFFFFFu));
    bar0_wr32(dev, dev->mhi_base + MHI_ECABAP_HIGHER_OFF, (uint32_t)(eca >> 32));
    bar0_wr32(dev, dev->mhi_base + MHI_CRCBAP_LOWER_OFF, (uint32_t)(crc & 0xFFFFFFFFu));
    bar0_wr32(dev, dev->mhi_base + MHI_CRCBAP_HIGHER_OFF, (uint32_t)(crc >> 32));

    struct mhi_event_ctxt *ectxt =
        (struct mhi_event_ctxt *)((uint8_t *)dev->ctrl_seg.cpu + CTRL_SEG_EVT_OFF);
    for (uint32_t er = 0; er < QCA6390_MHI_NUM_EVENT_RINGS; ++er) {
        uint64_t rbase = dev->ctrl_seg.iova + (er == 0u ? CTRL_SEG_EVT0_RING_OFF : CTRL_SEG_EVT1_RING_OFF);
        ectxt[er].intmod = 0u;
        ectxt[er].ertype = 1u;
        ectxt[er].msivec = er + 1u;
        ectxt[er].rbase = rbase;
        ectxt[er].rlen = (uint64_t)QCA6390_MHI_RING_ELEMENTS * sizeof(struct mhi_ring_elem);
        ectxt[er].rp = rbase;
        ectxt[er].wp = rbase;
    }

    bar0_wr32(dev, dev->mhi_base + MHI_CTRL_OFF,
              ((uint32_t)MHI_STATE_M0 << MHI_CTRL_STATE_SHIFT) | MHI_CTRL_READY_MASK);

    for (unsigned i = 0; i < MHI_POLL_LIMIT; ++i) {
        st = bar0_rd32(dev, dev->mhi_base + MHI_STATUS_OFF);
        if (st & MHI_STATUS_SYSERR_MASK) {
            dev->mhi_state = MHI_STATE_SYS_ERR;
            return QCA6390_ERR_IO;
        }
        enum mhi_state cur = (enum mhi_state)((st & MHI_STATUS_STATE_MASK) >> MHI_STATUS_STATE_SHIFT);
        if (cur == MHI_STATE_M0) {
            dev->mhi_state = MHI_STATE_M0;
            return QCA6390_OK;
        }
        delay_ms(dev, 5u);
    }
    return QCA6390_ERR_TIMEOUT;
}

int qca6390_mhi_setup_ipcr_rings(struct qca6390_wifi *dev) {
    int rc = validate_dev(dev);
    if (rc != QCA6390_OK || !dev->initialized || !dev->ctrl_seg.cpu) {
        return QCA6390_ERR_PARAM;
    }
    if (dev->mhi_state != MHI_STATE_M0) {
        return QCA6390_ERR_IO;
    }

    const size_t ring_bytes = (size_t)QCA6390_MHI_RING_ELEMENTS * sizeof(struct mhi_ring_elem);
    if (!dev->ipcr_tx_ring.cpu) {
        rc = dev->ops->dma_alloc(dev->ops->ctx, ring_bytes, &dev->ipcr_tx_ring);
        if (rc != 0 || !dev->ipcr_tx_ring.cpu) return QCA6390_ERR_NOMEM;
    }
    if (!dev->ipcr_rx_ring.cpu) {
        rc = dev->ops->dma_alloc(dev->ops->ctx, ring_bytes, &dev->ipcr_rx_ring);
        if (rc != 0 || !dev->ipcr_rx_ring.cpu) return QCA6390_ERR_NOMEM;
    }
    memset(dev->ipcr_tx_ring.cpu, 0, ring_bytes);
    memset(dev->ipcr_rx_ring.cpu, 0, ring_bytes);

    struct mhi_chan_ctxt *chans =
        (struct mhi_chan_ctxt *)((uint8_t *)dev->ctrl_seg.cpu + CTRL_SEG_CHAN_OFF);

    chans[MHI_CHAN_IPCR_OUT].chcfg = 0x00000001u;
    chans[MHI_CHAN_IPCR_OUT].chtype = 1u;
    chans[MHI_CHAN_IPCR_OUT].erindex = 1u;
    chans[MHI_CHAN_IPCR_OUT].rbase = dev->ipcr_tx_ring.iova;
    chans[MHI_CHAN_IPCR_OUT].rlen = (uint64_t)ring_bytes;
    chans[MHI_CHAN_IPCR_OUT].rp = dev->ipcr_tx_ring.iova;
    chans[MHI_CHAN_IPCR_OUT].wp = dev->ipcr_tx_ring.iova;

    chans[MHI_CHAN_IPCR_IN].chcfg = 0x00000001u;
    chans[MHI_CHAN_IPCR_IN].chtype = 2u;
    chans[MHI_CHAN_IPCR_IN].erindex = 1u;
    chans[MHI_CHAN_IPCR_IN].rbase = dev->ipcr_rx_ring.iova;
    chans[MHI_CHAN_IPCR_IN].rlen = (uint64_t)ring_bytes;
    chans[MHI_CHAN_IPCR_IN].rp = dev->ipcr_rx_ring.iova;
    chans[MHI_CHAN_IPCR_IN].wp = dev->ipcr_rx_ring.iova;

    dev->ipcr_ready = 1;
    return QCA6390_OK;
}

static void select_bar0_window(struct qca6390_wifi *dev, uint32_t soc_addr) {
    uint32_t base = soc_addr & ~QCA6390_PCIE_WINDOW_MASK;
    if (dev->remap_window_base != base) {
        bar0_wr32(dev, QCA6390_PCIE_REMAP_CTRL_OFF,
                  QCA6390_PCIE_REMAP_ENABLE | ((base >> 19) & 0x3FFu));
        (void)bar0_rd32(dev, QCA6390_PCIE_REMAP_CTRL_OFF);
        dev->remap_window_base = base;
    }
}

uint32_t qca6390_bar0_remap_read32(struct qca6390_wifi *dev, uint32_t soc_addr) {
    if (validate_dev(dev) != QCA6390_OK) return 0xFFFFFFFFu;
    if (soc_addr < QCA6390_PCIE_WINDOW_START) return bar0_rd32(dev, soc_addr);
    select_bar0_window(dev, soc_addr);
    return bar0_rd32(dev, QCA6390_PCIE_WINDOW_START + (soc_addr & QCA6390_PCIE_WINDOW_MASK));
}

void qca6390_bar0_remap_write32(struct qca6390_wifi *dev, uint32_t soc_addr, uint32_t val) {
    if (validate_dev(dev) != QCA6390_OK) return;
    if (soc_addr < QCA6390_PCIE_WINDOW_START) {
        bar0_wr32(dev, soc_addr, val);
        return;
    }
    select_bar0_window(dev, soc_addr);
    bar0_wr32(dev, QCA6390_PCIE_WINDOW_START + (soc_addr & QCA6390_PCIE_WINDOW_MASK), val);
}

int qca6390_mhi_poll_event(struct qca6390_wifi *dev, uint32_t er_idx, struct mhi_ring_elem *out_elem) {
    int rc = validate_dev(dev);
    if (rc != QCA6390_OK || !dev->ctrl_seg.cpu || er_idx >= QCA6390_MHI_NUM_EVENT_RINGS || !out_elem) {
        return QCA6390_ERR_PARAM;
    }
    struct mhi_event_ctxt *ectxt =
        &((struct mhi_event_ctxt *)((uint8_t *)dev->ctrl_seg.cpu + CTRL_SEG_EVT_OFF))[er_idx];
    if (ectxt->rp == ectxt->wp) return QCA6390_ERR_TIMEOUT;

    uint64_t off = ectxt->rp - ectxt->rbase;
    if (off >= ectxt->rlen || (off % sizeof(struct mhi_ring_elem)) != 0u) return QCA6390_ERR_PROTO;

    uint32_t ring_base_off = (er_idx == 0u) ? CTRL_SEG_EVT0_RING_OFF : CTRL_SEG_EVT1_RING_OFF;
    const struct mhi_ring_elem *elem =
        (const struct mhi_ring_elem *)((uint8_t *)dev->ctrl_seg.cpu + ring_base_off + off);
    *out_elem = *elem;

    uint64_t next_rp = ectxt->rp + sizeof(struct mhi_ring_elem);
    if (next_rp >= ectxt->rbase + ectxt->rlen) next_rp = ectxt->rbase;
    ectxt->rp = next_rp;
    bar0_wr32(dev, dev->mhi_base + MHI_ERDB_BASE_OFF + er_idx * 8u, (uint32_t)(next_rp & 0xFFFFFFFFu));
    bar0_wr32(dev, dev->mhi_base + MHI_ERDB_BASE_OFF + er_idx * 8u + 4u, (uint32_t)(next_rp >> 32));
    return QCA6390_OK;
}

int qca6390_mhi_start_channel(struct qca6390_wifi *dev, uint32_t chan_id) {
    int rc = validate_dev(dev);
    if (rc != QCA6390_OK || !dev->ctrl_seg.cpu || chan_id >= QCA6390_MHI_MAX_CHANNELS) {
        return QCA6390_ERR_PARAM;
    }
    if (dev->mhi_state != MHI_STATE_M0) return QCA6390_ERR_IO;

    struct mhi_ring_elem *cmd_ring =
        (struct mhi_ring_elem *)((uint8_t *)dev->ctrl_seg.cpu + CTRL_SEG_CMD_RING_OFF);
    uint32_t idx = dev->cmd_ring_wp % QCA6390_MHI_RING_ELEMENTS;
    cmd_ring[idx].ptr = 0u;
    cmd_ring[idx].dword[0] = 0u;
    cmd_ring[idx].dword[1] = (chan_id << 24) | (MHI_CMD_START_CHAN << 16);

    dev->cmd_ring_wp = (idx + 1u) % QCA6390_MHI_RING_ELEMENTS;
    uint64_t wp_iova = dev->ctrl_seg.iova + CTRL_SEG_CMD_RING_OFF +
                       (uint64_t)dev->cmd_ring_wp * sizeof(struct mhi_ring_elem);
    bar0_wr32(dev, dev->mhi_base + MHI_CRDB_LOWER_OFF, (uint32_t)(wp_iova & 0xFFFFFFFFu));
    bar0_wr32(dev, dev->mhi_base + MHI_CRDB_HIGHER_OFF, (uint32_t)(wp_iova >> 32));

    struct mhi_ring_elem ev;
    for (unsigned i = 0; i < MHI_POLL_LIMIT; ++i) {
        if (qca6390_mhi_poll_event(dev, 0u, &ev) == QCA6390_OK) {
            return QCA6390_OK;
        }
        delay_ms(dev, 2u);
    }
    return QCA6390_ERR_TIMEOUT;
}

int qca6390_mhi_send_ipcr(struct qca6390_wifi *dev, const void *data, size_t len) {
    int rc = validate_dev(dev);
    if (rc != QCA6390_OK || !dev->ipcr_ready || !data || len == 0u || len > 4096u) {
        return QCA6390_ERR_PARAM;
    }
    if (!dev->ipcr_tx_pkt.cpu) {
        rc = dev->ops->dma_alloc(dev->ops->ctx, 4096u, &dev->ipcr_tx_pkt);
        if (rc != 0 || !dev->ipcr_tx_pkt.cpu) return QCA6390_ERR_NOMEM;
    }
    memcpy(dev->ipcr_tx_pkt.cpu, data, len);

    struct mhi_ring_elem *ring = (struct mhi_ring_elem *)dev->ipcr_tx_ring.cpu;
    uint32_t idx = dev->ipcr_tx_wp % QCA6390_MHI_RING_ELEMENTS;
    ring[idx].ptr = dev->ipcr_tx_pkt.iova;
    ring[idx].dword[0] = (uint32_t)len;
    ring[idx].dword[1] = (1u << 16); // IEOT

    dev->ipcr_tx_wp = (idx + 1u) % QCA6390_MHI_RING_ELEMENTS;
    uint64_t wp_iova = dev->ipcr_tx_ring.iova + (uint64_t)dev->ipcr_tx_wp * sizeof(struct mhi_ring_elem);
    struct mhi_chan_ctxt *chans =
        (struct mhi_chan_ctxt *)((uint8_t *)dev->ctrl_seg.cpu + CTRL_SEG_CHAN_OFF);
    chans[MHI_CHAN_IPCR_OUT].wp = wp_iova;

    bar0_wr32(dev, dev->mhi_base + MHI_CHDB_BASE_OFF + MHI_CHAN_IPCR_OUT * 8u,
              (uint32_t)(wp_iova & 0xFFFFFFFFu));
    bar0_wr32(dev, dev->mhi_base + MHI_CHDB_BASE_OFF + MHI_CHAN_IPCR_OUT * 8u + 4u,
              (uint32_t)(wp_iova >> 32));
    return QCA6390_OK;
}

int qca6390_qrtr_encode_hello(uint8_t *buf, size_t cap, size_t *out_len, uint32_t node_id) {
    if (!buf || !out_len || cap < QRTR_HDR_V1_SIZE + QRTR_CTRL_PKT_SIZE) {
        return QCA6390_ERR_PARAM;
    }
    memset(buf, 0, QRTR_HDR_V1_SIZE + QRTR_CTRL_PKT_SIZE);
    put_le32(buf + 0u,  QRTR_VERSION_1);
    put_le32(buf + 4u,  QRTR_TYPE_HELLO);
    put_le32(buf + 8u,  node_id);
    put_le32(buf + 12u, QRTR_PORT_CTRL);
    put_le32(buf + 16u, 0u);
    put_le32(buf + 20u, QRTR_CTRL_PKT_SIZE);
    put_le32(buf + 24u, 0xFFFFFFFFu);
    put_le32(buf + 28u, QRTR_PORT_CTRL);
    put_le32(buf + QRTR_HDR_V1_SIZE, QRTR_TYPE_HELLO);
    *out_len = QRTR_HDR_V1_SIZE + QRTR_CTRL_PKT_SIZE;
    return QCA6390_OK;
}

int qca6390_qrtr_parse_packet(const uint8_t *buf, size_t len, struct qca6390_qrtr_msg *out) {
    if (!buf || !out || len < QRTR_HDR_V1_SIZE) {
        return QCA6390_ERR_PARAM;
    }
    memset(out, 0, sizeof(*out));
    uint32_t ver = get_le32(buf + 0u);
    if (ver != QRTR_VERSION_1) return QCA6390_ERR_PROTO;

    uint32_t type = get_le32(buf + 4u);
    uint32_t size = get_le32(buf + 20u);
    if ((size_t)size > len - QRTR_HDR_V1_SIZE) return QCA6390_ERR_PROTO;

    out->version = (uint8_t)ver;
    out->type = (uint8_t)type;
    out->src_node = get_le32(buf + 8u);
    out->src_port = get_le32(buf + 12u);
    out->flags = (uint8_t)(get_le32(buf + 16u) & 0xFFu);
    out->size = size;
    out->dst_node = get_le32(buf + 24u);
    out->dst_port = get_le32(buf + 28u);
    out->payload = (size > 0u) ? (buf + QRTR_HDR_V1_SIZE) : NULL;

    if ((type == QRTR_TYPE_NEW_SERVER || type == QRTR_TYPE_DEL_SERVER) && size >= 12u) {
        out->ctrl_service = get_le32(out->payload + 4u);
        out->ctrl_instance = get_le32(out->payload + 8u);
    }
    return QCA6390_OK;
}

// --- QMI WLFW (Service 0x45) ---

void qca6390_qmi_wlfw_init(struct qca6390_qmi_wlfw *qmi, uint32_t wlfw_node, uint32_t wlfw_port,
                           uint64_t msa_addr, uint32_t msa_size) {
    if (!qmi) return;
    memset(qmi, 0, sizeof(*qmi));
    qmi->state = QMI_WLFW_STATE_IND_REG;
    qmi->txn_id = 1u;
    qmi->wlfw_node = wlfw_node;
    qmi->wlfw_port = wlfw_port;
    qmi->msa_addr = msa_addr;
    qmi->msa_size = msa_size;
}

static size_t append_tlv_u8(uint8_t *p, uint8_t type, uint8_t val) {
    p[0] = type;
    put_le16(p + 1u, 1u);
    p[3] = val;
    return 4u;
}

static size_t append_tlv_u32(uint8_t *p, uint8_t type, uint32_t val) {
    p[0] = type;
    put_le16(p + 1u, 4u);
    put_le32(p + 3u, val);
    return 7u;
}

static size_t append_tlv_u64(uint8_t *p, uint8_t type, uint64_t val) {
    p[0] = type;
    put_le16(p + 1u, 8u);
    put_le64(p + 3u, val);
    return 11u;
}

static size_t append_tlv_bytes(uint8_t *p, uint8_t type, const uint8_t *data, uint16_t len) {
    p[0] = type;
    put_le16(p + 1u, len);
    if (len > 0u && data) memcpy(p + 3u, data, len);
    return 3u + (size_t)len;
}

int qca6390_qmi_wlfw_build_next_req(struct qca6390_qmi_wlfw *qmi, const uint8_t *bdf_data, size_t bdf_size,
                                    uint8_t *out_buf, size_t cap, size_t *out_len) {
    if (!qmi || !out_buf || !out_len || cap < 128u) return QCA6390_ERR_PARAM;

    uint16_t msg_id = 0u;
    size_t pos = QMI_HDR_SIZE;

    switch (qmi->state) {
    case QMI_WLFW_STATE_IND_REG:
        msg_id = QMI_WLFW_IND_REG_MSG_ID;
        pos += append_tlv_u8(out_buf + pos, 0x10u, 1u); // fw_ready_enable
        pos += append_tlv_u8(out_buf + pos, 0x12u, 1u); // msa_ready_enable
        pos += append_tlv_u8(out_buf + pos, 0x13u, 1u); // pin_connect_result_enable
        break;
    case QMI_WLFW_STATE_HOST_CAP:
        msg_id = QMI_WLFW_HOST_CAP_MSG_ID;
        pos += append_tlv_u8(out_buf + pos, 0x10u, 1u); // num_clients
        pos += append_tlv_u32(out_buf + pos, 0x11u, 1u); // wake_msi
        break;
    case QMI_WLFW_STATE_MSA_INFO:
        msg_id = QMI_WLFW_MSA_INFO_MSG_ID;
        pos += append_tlv_u64(out_buf + pos, 0x01u, qmi->msa_addr);
        pos += append_tlv_u32(out_buf + pos, 0x02u, qmi->msa_size);
        break;
    case QMI_WLFW_STATE_MSA_READY:
        msg_id = QMI_WLFW_MSA_READY_MSG_ID;
        pos += append_tlv_u8(out_buf + pos, 0x10u, 1u); // msa_ready
        break;
    case QMI_WLFW_STATE_BDF_DOWNLOAD: {
        msg_id = QMI_WLFW_BDF_DOWNLOAD_MSG_ID;
        qmi->bdf_total = (uint32_t)bdf_size;
        uint32_t rem = (bdf_size > qmi->bdf_offset) ? (uint32_t)(bdf_size - qmi->bdf_offset) : 0u;
        uint16_t chunk = (rem > 2048u) ? 2048u : (uint16_t)rem;
        if (pos + 32u + chunk > cap) return QCA6390_ERR_NOMEM;
        uint8_t is_end = (qmi->bdf_offset + chunk >= bdf_size) ? 1u : 0u;
        pos += append_tlv_u8(out_buf + pos, 0x01u, 1u); // valid
        pos += append_tlv_u8(out_buf + pos, 0x10u, is_end);
        pos += append_tlv_u32(out_buf + pos, 0x11u, qmi->bdf_total);
        if (chunk > 0u && bdf_data) {
            pos += append_tlv_bytes(out_buf + pos, 0x12u, bdf_data + qmi->bdf_offset, chunk);
        }
        qmi->bdf_offset += chunk;
        break;
    }
    case QMI_WLFW_STATE_CAL_REPORT:
        msg_id = QMI_WLFW_CAL_REPORT_MSG_ID;
        pos += append_tlv_u8(out_buf + pos, 0x10u, 0u); // cal_file_available=0
        break;
    case QMI_WLFW_STATE_WLAN_CFG:
        msg_id = QMI_WLFW_WLAN_CFG_MSG_ID;
        pos += append_tlv_u32(out_buf + pos, 0x10u, 1u); // host_version
        break;
    case QMI_WLFW_STATE_WLAN_MODE:
        msg_id = QMI_WLFW_WLAN_MODE_MSG_ID;
        pos += append_tlv_u32(out_buf + pos, 0x01u, 0u); // mode = MISSION (0)
        break;
    default:
        return QCA6390_ERR_PROTO;
    }

    out_buf[0] = QMI_CTL_REQUEST;
    put_le16(out_buf + 1u, qmi->txn_id++);
    put_le16(out_buf + 3u, msg_id);
    put_le16(out_buf + 5u, (uint16_t)(pos - QMI_HDR_SIZE));
    *out_len = pos;
    return QCA6390_OK;
}

int qca6390_qmi_wlfw_handle_resp(struct qca6390_qmi_wlfw *qmi, const uint8_t *resp_buf, size_t resp_len) {
    if (!qmi || !resp_buf || resp_len < QMI_HDR_SIZE) return QCA6390_ERR_PARAM;
    if (resp_buf[0] != QMI_CTL_RESPONSE) return QCA6390_ERR_PROTO;

    uint16_t msg_id = get_le16(resp_buf + 3u);
    uint16_t msg_len = get_le16(resp_buf + 5u);
    if ((size_t)msg_len > resp_len - QMI_HDR_SIZE) return QCA6390_ERR_PROTO;

    // Parse TLV 0x02 (QMI Result Code: 2 bytes result + 2 bytes error).
    size_t pos = QMI_HDR_SIZE;
    int found_result = 0;
    uint16_t result = QMI_RESULT_FAILURE;
    while (pos + 3u <= QMI_HDR_SIZE + msg_len) {
        uint8_t t = resp_buf[pos];
        uint16_t l = get_le16(resp_buf + pos + 1u);
        if (pos + 3u + l > QMI_HDR_SIZE + msg_len) return QCA6390_ERR_PROTO;
        if (t == 0x02u && l >= 4u) {
            result = get_le16(resp_buf + pos + 3u);
            found_result = 1;
            break;
        }
        pos += 3u + l;
    }
    if (!found_result || result != QMI_RESULT_SUCCESS) {
        qmi->last_result = found_result ? (int)result : -1;
        qmi->state = QMI_WLFW_STATE_ERROR;
        return QCA6390_ERR_IO;
    }
    qmi->last_result = QMI_RESULT_SUCCESS;

    if (qmi->state == QMI_WLFW_STATE_IND_REG && msg_id == QMI_WLFW_IND_REG_MSG_ID) {
        qmi->state = QMI_WLFW_STATE_HOST_CAP;
    } else if (qmi->state == QMI_WLFW_STATE_HOST_CAP && msg_id == QMI_WLFW_HOST_CAP_MSG_ID) {
        qmi->state = QMI_WLFW_STATE_MSA_INFO;
    } else if (qmi->state == QMI_WLFW_STATE_MSA_INFO && msg_id == QMI_WLFW_MSA_INFO_MSG_ID) {
        qmi->state = QMI_WLFW_STATE_MSA_READY;
    } else if (qmi->state == QMI_WLFW_STATE_MSA_READY && msg_id == QMI_WLFW_MSA_READY_MSG_ID) {
        qmi->state = QMI_WLFW_STATE_BDF_DOWNLOAD;
    } else if (qmi->state == QMI_WLFW_STATE_BDF_DOWNLOAD && msg_id == QMI_WLFW_BDF_DOWNLOAD_MSG_ID) {
        if (qmi->bdf_offset >= qmi->bdf_total) {
            qmi->state = QMI_WLFW_STATE_CAL_REPORT;
        }
    } else if (qmi->state == QMI_WLFW_STATE_CAL_REPORT && msg_id == QMI_WLFW_CAL_REPORT_MSG_ID) {
        qmi->state = QMI_WLFW_STATE_WLAN_CFG;
    } else if (qmi->state == QMI_WLFW_STATE_WLAN_CFG && msg_id == QMI_WLFW_WLAN_CFG_MSG_ID) {
        qmi->state = QMI_WLFW_STATE_WLAN_MODE;
    } else if (qmi->state == QMI_WLFW_STATE_WLAN_MODE && msg_id == QMI_WLFW_WLAN_MODE_MSG_ID) {
        qmi->state = QMI_WLFW_STATE_READY;
    } else {
        qmi->state = QMI_WLFW_STATE_ERROR;
        return QCA6390_ERR_PROTO;
    }
    return QCA6390_OK;
}

// --- Copy Engine (CE) SRNG descriptors ---

int qca6390_ce_init_pipe(struct qca6390_wifi *dev, struct qca6390_ce_pipe *pipe,
                         uint32_t pipe_id, uint32_t nentries,
                         uint32_t hp_reg_off, uint32_t tp_reg_off) {
    int rc = validate_dev(dev);
    if (rc != QCA6390_OK || !pipe || nentries == 0u || (nentries & (nentries - 1u)) != 0u) {
        return QCA6390_ERR_PARAM;
    }
    if (!dev->ops->dma_alloc) return QCA6390_ERR_PARAM;

    memset(pipe, 0, sizeof(*pipe));
    size_t ring_bytes = (size_t)nentries * sizeof(struct ath11k_ce_srng_src_desc);
    rc = dev->ops->dma_alloc(dev->ops->ctx, ring_bytes, &pipe->ring);
    if (rc != 0 || !pipe->ring.cpu) return QCA6390_ERR_NOMEM;

    memset(pipe->ring.cpu, 0, ring_bytes);
    pipe->pipe_id = pipe_id;
    pipe->nentries = nentries;
    pipe->hp_reg_off = hp_reg_off;
    pipe->tp_reg_off = tp_reg_off;
    return QCA6390_OK;
}

int qca6390_ce_send(struct qca6390_wifi *dev, struct qca6390_ce_pipe *pipe,
                    uint64_t buf_iova, uint16_t len, uint16_t meta_data) {
    int rc = validate_dev(dev);
    if (rc != QCA6390_OK || !pipe || !pipe->ring.cpu || len == 0u) return QCA6390_ERR_PARAM;

    uint32_t next_hp = (pipe->hp + 1u) & (pipe->nentries - 1u);
    if (next_hp == pipe->tp) return QCA6390_ERR_NOMEM;

    struct ath11k_ce_srng_src_desc *desc =
        &((struct ath11k_ce_srng_src_desc *)pipe->ring.cpu)[pipe->hp];
    desc->buffer_addr_low = (uint32_t)(buf_iova & 0xFFFFFFFFu);
    desc->buffer_addr_high = (uint32_t)(buf_iova >> 32);
    desc->info0 = (uint32_t)len;
    desc->info1 = (uint32_t)meta_data;

    pipe->hp = next_hp;
    qca6390_bar0_remap_write32(dev, pipe->hp_reg_off, pipe->hp);
    return QCA6390_OK;
}

int qca6390_ce_recv_submit(struct qca6390_wifi *dev, struct qca6390_ce_pipe *pipe,
                           uint64_t buf_iova, uint16_t cap) {
    int rc = validate_dev(dev);
    if (rc != QCA6390_OK || !pipe || !pipe->ring.cpu || cap == 0u) return QCA6390_ERR_PARAM;

    uint32_t next_hp = (pipe->hp + 1u) & (pipe->nentries - 1u);
    if (next_hp == pipe->tp) return QCA6390_ERR_NOMEM;

    struct ath11k_ce_srng_dst_desc *desc =
        &((struct ath11k_ce_srng_dst_desc *)pipe->ring.cpu)[pipe->hp];
    desc->buffer_addr_low = (uint32_t)(buf_iova & 0xFFFFFFFFu);
    desc->buffer_addr_high = (uint32_t)(buf_iova >> 32);
    desc->info0 = (uint32_t)cap;
    desc->info1 = 0u;

    pipe->hp = next_hp;
    qca6390_bar0_remap_write32(dev, pipe->hp_reg_off, pipe->hp);
    return QCA6390_OK;
}

// --- HTC & WMI ---

int qca6390_htc_encode_connect_svc(uint16_t service_id, uint8_t *buf, size_t cap, size_t *out_len) {
    if (!buf || !out_len || cap < 16u) return QCA6390_ERR_PARAM;
    memset(buf, 0, 16u);
    // HTC frame header (8 bytes): eid=0, flags=0, payload_len=8, ctrl[0..3]=0
    put_le16(buf + 2u, 8u);
    // HTC connect service msg (8 bytes): msg_id, service_id, conn_flags, svc_meta_len
    put_le16(buf + 8u, HTC_MSG_CONNECT_SERVICE_ID);
    put_le16(buf + 10u, service_id);
    *out_len = 16u;
    return QCA6390_OK;
}

int qca6390_htc_parse_connect_resp(struct qca6390_htc_state *htc, uint16_t service_id,
                                   const uint8_t *buf, size_t len) {
    if (!htc || !buf || len < 16u) return QCA6390_ERR_PARAM;
    uint16_t msg_id = get_le16(buf + 8u);
    if (msg_id != HTC_MSG_CONNECT_SERVICE_RESP_ID) return QCA6390_ERR_PROTO;

    uint16_t svc = get_le16(buf + 10u);
    uint8_t status = buf[12];
    uint8_t eid = buf[13];
    uint16_t max_msg = get_le16(buf + 14u);
    if (svc != service_id || status != 0u) return QCA6390_ERR_IO;

    if (service_id == HTC_SVC_WMI_CONTROL) htc->wmi_eid = eid;
    if (service_id == HTC_SVC_HTT_DATA_MSG) htc->htt_eid = eid;
    htc->max_msg_size = max_msg;
    return QCA6390_OK;
}

int qca6390_htc_encode_setup_complete(uint8_t *buf, size_t cap, size_t *out_len) {
    if (!buf || !out_len || cap < 16u) return QCA6390_ERR_PARAM;
    memset(buf, 0, 16u);
    put_le16(buf + 2u, 8u);
    put_le16(buf + 8u, HTC_MSG_SETUP_COMPLETE_EX_ID);
    *out_len = 16u;
    return QCA6390_OK;
}

int qca6390_wmi_encode_init(uint8_t *buf, size_t cap, size_t *out_len, uint32_t abi_ver) {
    if (!buf || !out_len || cap < 16u) return QCA6390_ERR_PARAM;
    memset(buf, 0, 16u);
    put_le32(buf + 0u, WMI_INIT_CMDID);
    put_le32(buf + 4u, abi_ver);
    put_le32(buf + 8u, 1u); // num_host_mem_chunks
    *out_len = 16u;
    return QCA6390_OK;
}

int qca6390_wmi_encode_start_scan(uint8_t *buf, size_t cap, size_t *out_len,
                                  uint32_t scan_id, uint32_t vdev_id, uint32_t freq_mhz) {
    if (!buf || !out_len || cap < 24u) return QCA6390_ERR_PARAM;
    memset(buf, 0, 24u);
    put_le32(buf + 0u, WMI_START_SCAN_CMDID);
    put_le32(buf + 4u, scan_id);
    put_le32(buf + 8u, vdev_id);
    put_le32(buf + 12u, 1u); // num_chan
    put_le32(buf + 16u, freq_mhz);
    *out_len = 24u;
    return QCA6390_OK;
}
