// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8250-AC LPASS / ADSP / SMEM / GLINK / IPCC / PIL / APR / Q6AFE / Q6ASM layer for enuma.
// Hardware evidence from enuma fdt-live.dts:
//   - qcom,lpass@17300000 (PAS id=1, firmware="adsp", smem-id=0x1a7)
//   - pil_adsp_region@8bb00000 (size=0x02500000)
//   - smem_region@80900000 (size=0x00200000)
//   - qcom,ipcc@408000 (APPS->ADSP mbox client=3, signal=0, remote-pid=2)
//   - qcom,glink adsp ("lpass" / "apr_audio_svc")
//   - qcom,msm-dai-tdm-tert-rx (group=0x9120, ports=0x9020/0x9022) & tert-tx (0x9021/0x9023)
//   - LPI TLMM tert_tdm: GPIO 133 (mi2s2_sck), 135 (mi2s2_ws), 134 (mi2s2_data0), 137 (mi2s2_data1)
#ifndef ENUMA_SM8250_LPASS_AUDIO_H
#define ENUMA_SM8250_LPASS_AUDIO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// SM8250 LPASS / SMEM / PIL / IPCC physical addresses (from fdt-live.dts)
#define SM8250_LPASS_PIL_PHYS           0x17300000ULL
#define SM8250_LPASS_PIL_SIZE           0x00000100ULL
#define SM8250_LPASS_PAS_ID             1u
#define SM8250_LPASS_SMEM_ID            0x1A7u
#define SM8250_LPASS_REMOTE_PID         2u

#define SM8250_SMEM_PHYS                0x80900000ULL
#define SM8250_SMEM_SIZE                0x00200000ULL
#define SM8250_PIL_ADSP_PHYS            0x8BB00000ULL
#define SM8250_PIL_ADSP_SIZE            0x02500000ULL

#define SM8250_IPCC_PHYS                0x00408000ULL
#define SM8250_IPCC_SIZE                0x00001000ULL
#define SM8250_IPCC_CLIENT_LPASS        3u
#define SM8250_IPCC_SIGNAL_GLINK        0u
#define SM8250_IPCC_REG_SEND_ID         0x000Cu

// SM8250 TLMM tile physical addresses (from pinctrl@f000000 & pinctrl-sm8250)
#define SM8250_TLMM_WEST_PHYS           0x0F100000ULL
#define SM8250_TLMM_SOUTH_PHYS          0x0F500000ULL
#define SM8250_TLMM_NORTH_PHYS          0x0F900000ULL
#define SM8250_TLMM_TILE_SIZE           0x00100000ULL
#define SM8250_TLMM_GPIO_STRIDE         0x00001000u
#define SM8250_TLMM_GPIO_CFG_OFF        0x0000u
#define SM8250_TLMM_GPIO_IN_OUT_OFF     0x0004u

// Tertiary TDM TLMM WEST pins (from fdt-live.dts tert_tdm)
#define ENUMA_TERT_TDM_GPIO_SCK         133u
#define ENUMA_TERT_TDM_GPIO_DIN         134u
#define ENUMA_TERT_TDM_GPIO_WS          135u
#define ENUMA_TERT_TDM_GPIO_DOUT        137u

// TZ PAS (Peripheral Authentication Service) SMC IDs (AArch64 fast call)
#define TZ_PIL_INIT_ID                  0xC2000201u
#define TZ_PIL_MEM_ID                   0xC2000202u
#define TZ_PIL_AUTH_RESET_ID            0xC2000205u
#define TZ_PIL_SHUTDOWN_ID              0xC2000206u

// SMEM TOC / Partition constants (Qualcomm SMEM v12)
#define SMEM_TOC_OFFSET                 (SM8250_SMEM_SIZE - 0x1000u)
#define SMEM_TOC_MAGIC                  0x434F5424u  // "$TOC"
#define SMEM_TOC_MAX_ENTRIES            32u
#define SMEM_PTABLE_MAGIC               0x4D454D24u  // "$MEM" (legacy) / 0x54525024 "$PRT"
#define SMEM_PART_MAGIC                 0x54525024u  // "$PRT"
#define SMEM_HOST_APPS                  0u
#define SMEM_HOST_ADSP                  2u
#define SMEM_ITEM_GLINK_XPRT_DESC       478u
#define SMEM_ITEM_GLINK_TX_FIFO         479u
#define SMEM_ITEM_GLINK_RX_FIFO         480u

// GLINK native SMEM transport protocol
#define SM8250_GLINK_LABEL_LPASS        "lpass"
#define SM8250_APR_GLINK_CHANNEL        "apr_audio_svc"
#define GLINK_HDR_SIZE                  16u
#define GLINK_CMD_VERSION               0u
#define GLINK_CMD_VERSION_ACK           1u
#define GLINK_CMD_OPEN                  2u
#define GLINK_CMD_CLOSE                 3u
#define GLINK_CMD_OPEN_ACK              4u
#define GLINK_CMD_RX_INTENT             5u
#define GLINK_CMD_RX_DONE               6u
#define GLINK_CMD_TX_DATA               9u
#define GLINK_CMD_TX_DATA_CONT          10u

// PIL ELF constants
#define PIL_MAX_SEGMENTS                32u

// APR v2 constants
#define APR_PKT_VER                     0x0u
#define APR_HDR_SIZE                    20u
#define APR_HDR_LEN_WORDS               (APR_HDR_SIZE / 4u)
#define APR_MSG_TYPE_SEQ_CMD            0x0u
#define APR_MSG_TYPE_EVENT              0x1u
#define APR_MSG_TYPE_CMD_RSP            0x2u

#define APR_DOMAIN_ADSP                 0x04u
#define APR_DOMAIN_APPS                 0x05u
#define APR_SVC_ADSP_CORE               0x03u
#define APR_SVC_ADSP_AFE                0x04u
#define APR_SVC_ADSP_ASM                0x07u
#define APR_SVC_ADSP_ADM                0x08u

// Q6AFE Tertiary TDM Port IDs (from fdt-live.dts qcom,msm-dai-tdm-tert-rx/tx)
#define AFE_PORT_ID_TERTIARY_TDM_RX_0   0x9020u
#define AFE_PORT_ID_TERTIARY_TDM_TX_0   0x9021u
#define AFE_PORT_ID_TERTIARY_TDM_RX_1   0x9022u
#define AFE_PORT_ID_TERTIARY_TDM_TX_1   0x9023u
#define AFE_TDM_GROUP_ID_TERT_RX        0x9120u
#define AFE_TDM_GROUP_ID_TERT_TX        0x9121u

// Q6AFE opcodes & param IDs
#define AFE_PORT_CMD_DEVICE_START       0x000100E5u
#define AFE_PORT_CMD_DEVICE_STOP        0x000100E6u
#define AFE_PORT_CMD_SET_PARAM_V2       0x000100EFu
#define AFE_MODULE_AUDIO_DEV_INTERFACE  0x00010200u
#define AFE_PARAM_ID_TDM_CONFIG         0x0001029Du
#define AFE_API_VERSION_TDM_CONFIG      0x1u

// Q6ASM opcodes & memory map commands
#define ASM_STREAM_CMD_CLOSE            0x00010BCDu
#define ASM_CMD_SHARED_MEM_MAP_REGIONS  0x00010D92u
#define ASM_CMDRSP_SHARED_MEM_MAP_REGIONS 0x00010D93u
#define ASM_CMD_SHARED_MEM_UNMAP_REGIONS 0x00010D94u
#define ASM_DATA_EVENT_WRITE_DONE_V2    0x00010D99u
#define ASM_SESSION_CMD_RUN_V2          0x00010DAAu
#define ASM_DATA_CMD_WRITE_V2           0x00010DABu
#define ASM_STREAM_CMD_OPEN_WRITE_V3    0x00010DB3u
#define ASM_BASIC_RSP_RESULT            0x000110E8u

// TDM sync/format constants (matching fdt-live.dts qcom,msm-dai-tdm-tert-rx)
#define AFE_TDM_SYNC_SHORT              0u
#define AFE_TDM_SYNC_LONG               1u
#define AFE_TDM_SYNC_SRC_INTERNAL       1u
#define AFE_TDM_DATA_FORMAT_LINEAR      0u

// Error codes
#define LPASS_OK                        0
#define LPASS_ERR_PARAM                 (-22)
#define LPASS_ERR_STATE                 (-16)
#define LPASS_ERR_IO                    (-5)
#define LPASS_ERR_NOMEM                 (-12)
#define LPASS_ERR_PROTO                 (-71)
#define LPASS_ERR_NOENT                 (-2)

enum sm8250_lpass_state {
    LPASS_STATE_UNINIT = 0,
    LPASS_STATE_PIL_READY,
    LPASS_STATE_GLINK_OPEN,
    LPASS_STATE_APR_READY,
    LPASS_STATE_AFE_STARTED,
    LPASS_STATE_ASM_RUNNING,
};

struct apr_pkt_hdr {
    uint16_t hdr_field;   // [3:0]=ver, [7:4]=hdr_size(words), [9:8]=msg_type
    uint16_t pkt_size;    // total bytes including 20-byte header
    uint8_t src_svc;
    uint8_t src_domain;
    uint16_t src_port;
    uint8_t dest_svc;
    uint8_t dest_domain;
    uint16_t dest_port;
    uint32_t token;
    uint32_t opcode;
};

struct q6afe_tdm_cfg {
    uint16_t port_id;
    uint32_t sample_rate;       // 48000
    uint16_t bit_width;         // 16 or 24
    uint16_t num_channels;      // 8 for 8x CS35L41
    uint16_t nslots_per_frame;  // 8
    uint16_t slot_width;        // 32
    uint32_t slot_mask;         // 0xFF for 8 slots
    uint16_t sync_mode;         // 0 = short sync
    uint16_t sync_src;          // 1 = internal
    uint16_t invert_sync;       // 1 from fdt-live.dts
    uint16_t data_delay;        // 1 from fdt-live.dts
};

struct glink_smem_ring {
    uint8_t *tx_fifo;
    uint32_t tx_size;
    volatile uint32_t *tx_head_ptr; // points into SMEM desc or shadow tx_head
    volatile uint32_t *tx_tail_ptr; // points into SMEM desc or shadow tx_tail
    uint32_t tx_head;
    uint32_t tx_tail;
    const uint8_t *rx_fifo;
    uint32_t rx_size;
    volatile uint32_t *rx_head_ptr; // points into SMEM desc or shadow rx_head
    volatile uint32_t *rx_tail_ptr; // points into SMEM desc or shadow rx_tail
    uint32_t rx_head;
    uint32_t rx_tail;
    uint32_t local_cid;
    uint32_t remote_cid;
    uint32_t local_intent_id;
    uint32_t remote_intent_id;
    uint32_t remote_intent_size;
    uint8_t version_acked;
    uint8_t channel_open;
    uint8_t remote_intent_ready;
};

struct sm8250_pas_ops {
    void *ctx;
    int64_t (*smc_call)(void *ctx, uint32_t func_id, uint64_t a1, uint64_t a2,
                        uint64_t a3, uint64_t a4);
};

struct pil_elf_seg {
    uint32_t seg_index;
    uint64_t file_offset;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint32_t flags;
};

struct pil_elf_plan {
    uint8_t elf_class;          // 1 = ELF32, 2 = ELF64
    uint64_t entry_addr;
    uint64_t min_paddr;
    uint64_t max_paddr;
    uint32_t seg_count;
    struct pil_elf_seg segs[PIL_MAX_SEGMENTS];
};

struct sm8250_lpass_transport_ops {
    void *ctx;
    int (*pil_boot_adsp)(void *ctx);
    int (*glink_open)(void *ctx, const char *edge, const char *chan);
    int (*send_apr)(void *ctx, const uint8_t *pkt, size_t len);
    int (*recv_apr)(void *ctx, uint8_t *buf, size_t cap, size_t *out_len);
    void (*ring_ipcc)(void *ctx, uint32_t client_id, uint32_t signal_id);
    void (*delay_us)(void *ctx, unsigned us);
};

struct sm8250_lpass_audio {
    const struct sm8250_lpass_transport_ops *ops;
    enum sm8250_lpass_state state;
    struct q6afe_tdm_cfg tdm;
    uint32_t next_token;
    uint16_t asm_session_id;
    uint16_t asm_stream_id;
    uint32_t mem_map_handle;
    uint32_t frames_submitted;
    uint32_t frames_completed;
    uint32_t last_rsp_status;
    uint32_t apr_tx_count;
    uint32_t apr_rx_count;
};

// IPCC doorbell & TLMM pinmux helpers
void sm8250_ipcc_ring_doorbell(volatile uint32_t *ipcc_base,
                               uint32_t client_id, uint32_t signal_id);
void sm8250_tlmm_config_pin(volatile uint32_t *tile_base, uint32_t gpio,
                            uint32_t func, uint32_t pull, uint32_t drv_val,
                            int oe, int out_high);
int sm8250_tlmm_config_tert_tdm(volatile uint32_t *tlmm_west_base, int active);

// TZ PAS PIL SMC helpers
int64_t sm8250_tz_smc_default(void *ctx, uint32_t func_id, uint64_t a1,
                              uint64_t a2, uint64_t a3, uint64_t a4);
int sm8250_pas_init_image(const struct sm8250_pas_ops *pas, uint32_t pas_id,
                          uint64_t mdt_phys);
int sm8250_pas_mem_setup(const struct sm8250_pas_ops *pas, uint32_t pas_id,
                         uint64_t region_phys, uint64_t region_size);
int sm8250_pas_auth_and_reset(const struct sm8250_pas_ops *pas, uint32_t pas_id);
int sm8250_pas_shutdown(const struct sm8250_pas_ops *pas, uint32_t pas_id);

// SMEM TOC & partition lookup
int sm8250_smem_find_partition(const uint8_t *smem_base, size_t smem_size,
                               uint16_t host0, uint16_t host1,
                               uint32_t *out_offset, uint32_t *out_size);
int sm8250_smem_find_item(const uint8_t *part_base, size_t part_size,
                          uint16_t item_id, uint32_t *out_offset,
                          uint32_t *out_size);

// GLINK SMEM ring buffer transport (desc_base = SMEM item 478, or NULL for shadow pointers)
int glink_smem_ring_init(struct glink_smem_ring *ring,
                         volatile uint32_t *desc_base,
                         uint8_t *tx_fifo, uint32_t tx_size,
                         const uint8_t *rx_fifo, uint32_t rx_size);
int glink_smem_send_version(struct glink_smem_ring *ring, uint32_t version,
                            uint32_t features);
int glink_smem_send_open(struct glink_smem_ring *ring, uint32_t local_cid,
                         const char *chan_name);
int glink_smem_send_rx_intent(struct glink_smem_ring *ring, uint32_t intent_id,
                              uint32_t size);
int glink_smem_send_tx_data(struct glink_smem_ring *ring, const uint8_t *apr_pkt,
                            size_t len);
int glink_smem_poll_rx(struct glink_smem_ring *ring, uint8_t *out_apr,
                       size_t cap, size_t *out_apr_len, uint16_t *out_cmd);
int glink_smem_handshake(struct glink_smem_ring *ring, uint32_t local_cid,
                         const char *chan_name,
                         void (*ring_doorbell)(void *), void *doorbell_ctx,
                         unsigned max_polls);

// ADSP PIL ELF32/ELF64 .mdt segment planner
int pil_elf_plan_segments(const uint8_t *mdt_buf, size_t mdt_len,
                          uint64_t region_phys, uint64_t region_size,
                          struct pil_elf_plan *out_plan);

// APR packet helpers
uint16_t apr_make_hdr_field(uint8_t msg_type, uint8_t hdr_bytes);
int apr_encode_packet(uint8_t *out, size_t cap, const struct apr_pkt_hdr *hdr,
                      const void *payload, size_t payload_len, size_t *out_len);
int apr_decode_header(const uint8_t *pkt, size_t len, struct apr_pkt_hdr *out_hdr);

// Q6AFE / Q6ASM payload builders
int q6afe_build_tdm_set_param(uint8_t *out, size_t cap, uint32_t token,
                              const struct q6afe_tdm_cfg *cfg, size_t *out_len);
int q6afe_build_port_cmd(uint8_t *out, size_t cap, uint32_t token,
                         uint16_t port_id, uint32_t opcode, size_t *out_len);
int q6asm_build_mem_map_regions(uint8_t *out, size_t cap, uint32_t token,
                                uint16_t session_id, uint64_t phys_addr,
                                uint32_t size_bytes, size_t *out_len);
int q6asm_build_mem_unmap_regions(uint8_t *out, size_t cap, uint32_t token,
                                  uint16_t session_id, uint32_t mem_map_handle,
                                  size_t *out_len);
int q6asm_build_open_write_v3(uint8_t *out, size_t cap, uint32_t token,
                              uint16_t session_id, uint16_t stream_id,
                              uint32_t sample_rate, uint16_t channels,
                              uint16_t bits_per_sample, size_t *out_len);
int q6asm_build_run_v2(uint8_t *out, size_t cap, uint32_t token,
                       uint16_t session_id, uint16_t stream_id, size_t *out_len);
int q6asm_build_write_v2(uint8_t *out, size_t cap, uint32_t token,
                         uint16_t session_id, uint16_t stream_id,
                         uint32_t mem_map_handle, uint64_t phys_addr,
                         uint32_t size_bytes, uint32_t flags, size_t *out_len);
int q6asm_build_close(uint8_t *out, size_t cap, uint32_t token,
                      uint16_t session_id, uint16_t stream_id, size_t *out_len);

// High-level LPASS audio lifecycle & test-tone PCM generator
void sm8250_lpass_audio_init(struct sm8250_lpass_audio *ctx,
                             const struct sm8250_lpass_transport_ops *ops);
int sm8250_lpass_audio_bringup(struct sm8250_lpass_audio *ctx);
int sm8250_lpass_audio_start_tdm(struct sm8250_lpass_audio *ctx,
                                 const struct q6afe_tdm_cfg *cfg);
int sm8250_lpass_audio_map_pcm_buffer(struct sm8250_lpass_audio *ctx,
                                      uint64_t phys_addr, uint32_t size_bytes);
int sm8250_lpass_audio_unmap_pcm_buffer(struct sm8250_lpass_audio *ctx);
int sm8250_lpass_audio_open_and_run_pcm(struct sm8250_lpass_audio *ctx,
                                        uint32_t sample_rate,
                                        uint16_t channels,
                                        uint16_t bits_per_sample);
int sm8250_lpass_audio_submit_pcm(struct sm8250_lpass_audio *ctx,
                                  uint64_t phys_addr, uint32_t size_bytes);
int sm8250_lpass_audio_handle_apr_rx(struct sm8250_lpass_audio *ctx,
                                     const uint8_t *pkt, size_t len);
int sm8250_lpass_audio_stop(struct sm8250_lpass_audio *ctx);

// Pure-integer 48kHz multi-channel S16LE test tone generator (no libm required).
int enuma_audio_generate_test_tone_s16(int16_t *pcm_out, size_t frames,
                                       uint16_t channels, uint32_t sample_rate,
                                       uint32_t freq_hz, int16_t amplitude);

#ifdef __cplusplus
}
#endif

#endif // ENUMA_SM8250_LPASS_AUDIO_H
