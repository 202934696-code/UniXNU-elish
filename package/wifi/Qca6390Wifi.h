// SPDX-License-Identifier: BSD-2-Clause-Patent
// QCA6390 (ath11k PCIe) BHI/BHIe, MHI v1.0, QRTR, QMI WLFW, CE, HTC & WMI protocol layer for enuma.
#ifndef ENUMA_QCA6390_WIFI_H
#define ENUMA_QCA6390_WIFI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QCA6390_PCI_VENDOR_ID           0x17CBu
#define QCA6390_PCI_DEVICE_ID           0x1101u
#define QCA6390_DEFAULT_BDF             0x0100u
#define QCA6390_DEFAULT_MHI_BASE        0x0100u

// MHI MMIO register offsets (relative to mhi_base in BAR0).
#define MHI_REGLEN_OFF                  0x0000u
#define MHI_VER_OFF                     0x0008u
#define MHI_CFG_OFF                     0x0010u
#define MHI_ADDR_LOW_OFF                0x0018u
#define MHI_ADDR_HIGH_OFF               0x001Cu
#define MHI_BHI_OFFSET_REG              0x0024u
#define MHI_BHIE_OFFSET_REG             0x0028u
#define MHI_CTRL_OFF                    0x0038u
#define MHI_STATUS_OFF                  0x0048u
#define MHI_CCABAP_LOWER_OFF            0x0058u
#define MHI_CCABAP_HIGHER_OFF           0x005Cu
#define MHI_ECABAP_LOWER_OFF            0x0068u
#define MHI_ECABAP_HIGHER_OFF           0x006Cu
#define MHI_CRCBAP_LOWER_OFF            0x0078u
#define MHI_CRCBAP_HIGHER_OFF           0x007Cu
#define MHI_CRDB_LOWER_OFF              0x0088u
#define MHI_CRDB_HIGHER_OFF             0x008Cu

#define MHI_CTRL_READY_MASK             (1u << 0)
#define MHI_CTRL_RESET_MASK             (1u << 1)
#define MHI_CTRL_STATE_SHIFT            8u
#define MHI_CTRL_STATE_MASK             (0xFFu << MHI_CTRL_STATE_SHIFT)

#define MHI_STATUS_RESET_MASK           (1u << 0)
#define MHI_STATUS_READY_MASK           (1u << 2)
#define MHI_STATUS_STATE_SHIFT          8u
#define MHI_STATUS_STATE_MASK           (0xFFu << MHI_STATUS_STATE_SHIFT)
#define MHI_STATUS_SYSERR_MASK          (1u << 16)

// BHI register offsets (relative to bhi_base in BAR0).
#define BHI_VERSION_OFF                 0x0000u
#define BHI_IMGADDR_LOW_OFF             0x0008u
#define BHI_IMGADDR_HIGH_OFF            0x000Cu
#define BHI_IMGSIZE_OFF                 0x0010u
#define BHI_IMGTXDB_OFF                 0x0018u
#define BHI_INTVEC_OFF                  0x0020u
#define BHI_EXECENV_OFF                 0x0028u
#define BHI_STATUS_OFF                  0x002Cu
#define BHI_ERRCODE_OFF                 0x0030u

#define BHI_STATUS_MASK                 0xC0000000u
#define BHI_STATUS_SUCCESS              0x80000000u
#define BHI_STATUS_ERROR                0xC0000000u

// BHIe register offsets (relative to bhie_base in BAR0).
#define BHIE_TXVECADDR_LOW_OFF          0x002Cu
#define BHIE_TXVECADDR_HIGH_OFF         0x0030u
#define BHIE_TXVECSIZE_OFF              0x0034u
#define BHIE_TXVECDB_OFF                0x003Cu
#define BHIE_TXVECSTATUS_OFF            0x0044u
#define BHIE_TXVECSTATUS_STATUS_SHIFT   30u
#define BHIE_TXVECSTATUS_COMPLETE       3u
#define BHIE_MAX_SEG_SIZE               0x00080000u  // 512KB per BHIe segment

enum mhi_state {
    MHI_STATE_RESET   = 0,
    MHI_STATE_READY   = 1,
    MHI_STATE_M0      = 2,
    MHI_STATE_M1      = 3,
    MHI_STATE_M2      = 4,
    MHI_STATE_M3      = 5,
    MHI_STATE_SYS_ERR = 0xFF,
};

enum mhi_ee {
    MHI_EE_PBL  = 0,
    MHI_EE_SBL  = 1,
    MHI_EE_AMSS = 2,
    MHI_EE_RDDM = 3,
    MHI_EE_FP   = 4,
};

#define MHI_CHAN_LOOPBACK_OUT           0u
#define MHI_CHAN_LOOPBACK_IN            1u
#define MHI_CHAN_DIAG_OUT               4u
#define MHI_CHAN_DIAG_IN                5u
#define MHI_CHAN_IPCR_OUT               20u
#define MHI_CHAN_IPCR_IN                21u
#define QCA6390_MHI_MAX_CHANNELS        30u
#define QCA6390_MHI_NUM_EVENT_RINGS     2u
#define QCA6390_MHI_RING_ELEMENTS       32u

// QRTR v1 constants.
#define QRTR_VERSION_1                  1u
#define QRTR_PORT_CTRL                  0xFFFFFFFEu
#define QRTR_TYPE_DATA                  1u
#define QRTR_TYPE_HELLO                 2u
#define QRTR_TYPE_BYE                   3u
#define QRTR_TYPE_NEW_SERVER            4u
#define QRTR_TYPE_DEL_SERVER            5u
#define QRTR_TYPE_NEW_LOOKUP            7u

// QMI WLFW (Service 0x45) constants.
#define QCA6390_WLFW_SERVICE_ID         0x00000045u
#define QMI_CTL_REQUEST                 0x00u
#define QMI_CTL_RESPONSE                0x02u
#define QMI_CTL_INDICATION              0x04u
#define QMI_HDR_SIZE                    7u
#define QMI_RESULT_SUCCESS              0x0000u
#define QMI_RESULT_FAILURE              0x0001u

#define QMI_WLFW_IND_REG_MSG_ID         0x0020u
#define QMI_WLFW_WLAN_MODE_MSG_ID       0x0022u
#define QMI_WLFW_MSA_INFO_MSG_ID        0x0024u
#define QMI_WLFW_BDF_DOWNLOAD_MSG_ID    0x0025u
#define QMI_WLFW_MSA_READY_MSG_ID       0x0026u
#define QMI_WLFW_CAL_REPORT_MSG_ID      0x002Bu
#define QMI_WLFW_HOST_CAP_MSG_ID        0x0034u
#define QMI_WLFW_WLAN_CFG_MSG_ID        0x0036u

enum qca6390_qmi_state {
    QMI_WLFW_STATE_INIT = 0,
    QMI_WLFW_STATE_IND_REG,
    QMI_WLFW_STATE_HOST_CAP,
    QMI_WLFW_STATE_MSA_INFO,
    QMI_WLFW_STATE_MSA_READY,
    QMI_WLFW_STATE_BDF_DOWNLOAD,
    QMI_WLFW_STATE_CAL_REPORT,
    QMI_WLFW_STATE_WLAN_CFG,
    QMI_WLFW_STATE_WLAN_MODE,
    QMI_WLFW_STATE_READY,
    QMI_WLFW_STATE_ERROR,
};

// QCA6390 BAR0 sliding 512KB window remap (0x80000..0xFFFFF) for SoC CE registers (0x00A00000).
#define QCA6390_PCIE_REMAP_CTRL_OFF     0x0000310Cu
#define QCA6390_PCIE_REMAP_ENABLE       (1u << 31)
#define QCA6390_PCIE_WINDOW_START       0x00080000u
#define QCA6390_PCIE_WINDOW_MASK        0x0007FFFFu
#define QCA6390_CE_SOC_BASE             0x00A00000u
#define QCA6390_CE_PIPE_STRIDE          0x00001000u
#define QCA6390_CE_SRNG_SRC_HP_OFF      0x00000400u
#define QCA6390_CE_SRNG_DST_HP_OFF      0x00000404u

// Copy Engine (CE) SRNG constants for QCA6390.
#define QCA6390_CE_COUNT                12u
#define QCA6390_CE_SRC_RING_NELEM       32u
#define QCA6390_CE_DST_RING_NELEM       32u
#define QCA6390_CE_WMI_TX_PIPE          3u
#define QCA6390_CE_WMI_RX_PIPE          2u
#define QCA6390_CE_HTT_RX_PIPE          1u

// MHI Command & Doorbell constants.
#define MHI_ERDB_BASE_OFF               0x0090u
#define MHI_CHDB_BASE_OFF               0x00A0u
#define MHI_CMD_START_CHAN              16u

// HTC & WMI constants (ath11k).
#define HTC_MSG_READY_ID                0x0001u
#define HTC_MSG_CONNECT_SERVICE_ID      0x0002u
#define HTC_MSG_CONNECT_SERVICE_RESP_ID 0x0003u
#define HTC_MSG_SETUP_COMPLETE_EX_ID    0x0005u
#define HTC_SVC_WMI_CONTROL             0x0100u
#define HTC_SVC_HTT_DATA_MSG            0x0300u

#define WMI_INIT_CMDID                  0x1001u
#define WMI_START_SCAN_CMDID            0x3001u

// Error codes.
#define QCA6390_OK                      0
#define QCA6390_ERR_IO                  (-5)
#define QCA6390_ERR_NOMEM               (-12)
#define QCA6390_ERR_NODEV               (-19)
#define QCA6390_ERR_PARAM               (-22)
#define QCA6390_ERR_PROTO               (-71)
#define QCA6390_ERR_TIMEOUT             (-110)

struct mhi_chan_ctxt {
    uint32_t chcfg;
    uint32_t chtype;
    uint32_t erindex;
    uint32_t rsvd0;
    uint64_t rbase;
    uint64_t rlen;
    uint64_t rp;
    uint64_t wp;
    uint64_t rsvd1[2];
};

struct mhi_event_ctxt {
    uint32_t intmod;
    uint32_t ertype;
    uint32_t msivec;
    uint32_t rsvd0;
    uint64_t rbase;
    uint64_t rlen;
    uint64_t rp;
    uint64_t wp;
    uint64_t rsvd1[2];
};

struct mhi_ring_elem {
    uint64_t ptr;
    uint32_t dword[2];
};

struct bhie_vec_entry {
    uint64_t addr;
    uint64_t size;
};

struct ath11k_ce_srng_src_desc {
    uint32_t buffer_addr_low;
    uint32_t buffer_addr_high;
    uint32_t info0;
    uint32_t info1;
};

struct ath11k_ce_srng_dst_desc {
    uint32_t buffer_addr_low;
    uint32_t buffer_addr_high;
    uint32_t info0;
    uint32_t info1;
};

struct qca6390_dma_buf {
    void *cpu;
    uint64_t iova;
    size_t size;
    void *handle;
    void *map_handle;
};

struct qca6390_bus_ops {
    void *ctx;
    uint32_t (*bar0_read32)(void *ctx, uint32_t offset);
    void (*bar0_write32)(void *ctx, uint32_t offset, uint32_t val);
    int (*dma_alloc)(void *ctx, size_t size, struct qca6390_dma_buf *out);
    void (*dma_free)(void *ctx, struct qca6390_dma_buf *buf);
    void (*delay_ms)(void *ctx, unsigned ms);
};

struct qca6390_qrtr_msg {
    uint8_t version;
    uint8_t type;
    uint8_t flags;
    uint32_t src_node;
    uint32_t src_port;
    uint32_t dst_node;
    uint32_t dst_port;
    uint32_t size;
    uint32_t ctrl_service;
    uint32_t ctrl_instance;
    const uint8_t *payload;
};

struct qca6390_qmi_wlfw {
    enum qca6390_qmi_state state;
    uint16_t txn_id;
    uint32_t wlfw_node;
    uint32_t wlfw_port;
    uint64_t msa_addr;
    uint32_t msa_size;
    uint32_t bdf_offset;
    uint32_t bdf_total;
    int last_result;
};

struct qca6390_ce_pipe {
    uint32_t pipe_id;
    uint32_t nentries;
    uint32_t hp;
    uint32_t tp;
    uint32_t hp_reg_off;
    uint32_t tp_reg_off;
    struct qca6390_dma_buf ring;
};

struct qca6390_htc_state {
    uint8_t wmi_eid;
    uint8_t htt_eid;
    uint16_t max_msg_size;
    int ready;
};

struct qca6390_wifi {
    const struct qca6390_bus_ops *ops;
    uint32_t mhi_base;
    uint32_t bhi_base;
    uint32_t bhie_base;
    uint32_t mhi_ver;
    enum mhi_ee exec_env;
    enum mhi_state mhi_state;
    int initialized;
    int ipcr_ready;
    struct qca6390_dma_buf ctrl_seg;
    struct qca6390_dma_buf ipcr_tx_ring;
    struct qca6390_dma_buf ipcr_rx_ring;
    struct qca6390_dma_buf fw_buf;
    struct qca6390_dma_buf bhie_vec_buf;
    struct qca6390_dma_buf ipcr_tx_pkt;
    uint32_t cmd_ring_wp;
    uint32_t ipcr_tx_wp;
    uint32_t remap_window_base;
    struct qca6390_qmi_wlfw qmi;
    struct qca6390_ce_pipe ce_wmi_tx;
    struct qca6390_ce_pipe ce_wmi_rx;
    struct qca6390_htc_state htc;
};

int qca6390_wifi_init(struct qca6390_wifi *dev, const struct qca6390_bus_ops *ops, uint32_t mhi_base);
void qca6390_wifi_deinit(struct qca6390_wifi *dev);

int qca6390_bhi_load_firmware(struct qca6390_wifi *dev, const void *fw_data, size_t fw_size);
int qca6390_bhie_load_segments(struct qca6390_wifi *dev, const void *fw_data, size_t fw_size);
int qca6390_mhi_power_up(struct qca6390_wifi *dev);
int qca6390_mhi_setup_ipcr_rings(struct qca6390_wifi *dev);
int qca6390_mhi_start_channel(struct qca6390_wifi *dev, uint32_t chan_id);
int qca6390_mhi_poll_event(struct qca6390_wifi *dev, uint32_t er_idx, struct mhi_ring_elem *out_elem);
int qca6390_mhi_send_ipcr(struct qca6390_wifi *dev, const void *data, size_t len);

uint32_t qca6390_bar0_remap_read32(struct qca6390_wifi *dev, uint32_t soc_addr);
void qca6390_bar0_remap_write32(struct qca6390_wifi *dev, uint32_t soc_addr, uint32_t val);

int qca6390_qrtr_encode_hello(uint8_t *buf, size_t cap, size_t *out_len, uint32_t node_id);
int qca6390_qrtr_parse_packet(const uint8_t *buf, size_t len, struct qca6390_qrtr_msg *out);

void qca6390_qmi_wlfw_init(struct qca6390_qmi_wlfw *qmi, uint32_t wlfw_node, uint32_t wlfw_port,
                           uint64_t msa_addr, uint32_t msa_size);
int qca6390_qmi_wlfw_build_next_req(struct qca6390_qmi_wlfw *qmi, const uint8_t *bdf_data, size_t bdf_size,
                                    uint8_t *out_buf, size_t cap, size_t *out_len);
int qca6390_qmi_wlfw_handle_resp(struct qca6390_qmi_wlfw *qmi, const uint8_t *resp_buf, size_t resp_len);

int qca6390_ce_init_pipe(struct qca6390_wifi *dev, struct qca6390_ce_pipe *pipe,
                         uint32_t pipe_id, uint32_t nentries,
                         uint32_t hp_reg_off, uint32_t tp_reg_off);
int qca6390_ce_send(struct qca6390_wifi *dev, struct qca6390_ce_pipe *pipe,
                    uint64_t buf_iova, uint16_t len, uint16_t meta_data);
int qca6390_ce_recv_submit(struct qca6390_wifi *dev, struct qca6390_ce_pipe *pipe,
                           uint64_t buf_iova, uint16_t cap);

int qca6390_htc_encode_connect_svc(uint16_t service_id, uint8_t *buf, size_t cap, size_t *out_len);
int qca6390_htc_parse_connect_resp(struct qca6390_htc_state *htc, uint16_t service_id,
                                   const uint8_t *buf, size_t len);
int qca6390_htc_encode_setup_complete(uint8_t *buf, size_t cap, size_t *out_len);

int qca6390_wmi_encode_init(uint8_t *buf, size_t cap, size_t *out_len, uint32_t abi_ver);
int qca6390_wmi_encode_start_scan(uint8_t *buf, size_t cap, size_t *out_len,
                                  uint32_t scan_id, uint32_t vdev_id, uint32_t freq_mhz);

#ifdef __cplusplus
}
#endif

#endif // ENUMA_QCA6390_WIFI_H
