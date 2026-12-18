// SPDX-License-Identifier: BSD-3-Clause
//
// SOF IPC3 ABI subset needed by this driver.
//
// Derived from the Linux kernel headers include/sound/sof/header.h,
// include/sound/sof/info.h, topology.h, dai.h, dai-intel.h, stream.h and
// include/uapi/sound/sof/abi.h, which are dual
// licensed (GPL-2.0 OR BSD-3-Clause); used here under BSD-3-Clause.
// Copyright(c) 2018 Intel Corporation.

#pragma once

#include "sof_types.h"

// --- ABI version this driver was written against ---
#define SOF_ABI_MAJOR 3
#define SOF_ABI_MINOR 23
#define SOF_ABI_PATCH 1
#define SOF_ABI_VERSION_MAJOR(v) (((v) >> 24) & 0xFFu)
#define SOF_ABI_VERSION_MINOR(v) (((v) >> 12) & 0xFFFu)
#define SOF_ABI_VERSION_PATCH(v) ((v) & 0xFFFu)

// --- Command encoding ---
#define SOF_GLB_TYPE_SHIFT 28
#define SOF_GLB_TYPE_MASK (0xFu << SOF_GLB_TYPE_SHIFT)
#define SOF_GLB_TYPE(x) ((uint32_t)(x) << SOF_GLB_TYPE_SHIFT)
#define SOF_CMD_TYPE_SHIFT 16
#define SOF_CMD_TYPE_MASK (0xFFFu << SOF_CMD_TYPE_SHIFT)
#define SOF_CMD_TYPE(x) ((uint32_t)(x) << SOF_CMD_TYPE_SHIFT)

#define SOF_IPC_GLB_REPLY SOF_GLB_TYPE(0x1u)
#define SOF_IPC_GLB_COMPOUND SOF_GLB_TYPE(0x2u)
#define SOF_IPC_GLB_TPLG_MSG SOF_GLB_TYPE(0x3u)
#define SOF_IPC_GLB_PM_MSG SOF_GLB_TYPE(0x4u)
#define SOF_IPC_GLB_COMP_MSG SOF_GLB_TYPE(0x5u)
#define SOF_IPC_GLB_STREAM_MSG SOF_GLB_TYPE(0x6u)
#define SOF_IPC_FW_READY SOF_GLB_TYPE(0x7u)
#define SOF_IPC_GLB_DAI_MSG SOF_GLB_TYPE(0x8u)
#define SOF_IPC_GLB_TRACE_MSG SOF_GLB_TYPE(0x9u)

#define SOF_IPC_TPLG_COMP_NEW SOF_CMD_TYPE(0x001)
#define SOF_IPC_TPLG_COMP_FREE SOF_CMD_TYPE(0x002)
#define SOF_IPC_TPLG_COMP_CONNECT SOF_CMD_TYPE(0x003)
#define SOF_IPC_TPLG_PIPE_NEW SOF_CMD_TYPE(0x010)
#define SOF_IPC_TPLG_PIPE_FREE SOF_CMD_TYPE(0x011)
#define SOF_IPC_TPLG_PIPE_CONNECT SOF_CMD_TYPE(0x012)
#define SOF_IPC_TPLG_PIPE_COMPLETE SOF_CMD_TYPE(0x013)
#define SOF_IPC_TPLG_BUFFER_NEW SOF_CMD_TYPE(0x020)
#define SOF_IPC_TPLG_BUFFER_FREE SOF_CMD_TYPE(0x021)

#define SOF_IPC_PM_CTX_SAVE SOF_CMD_TYPE(0x001)
#define SOF_IPC_PM_CTX_SIZE SOF_CMD_TYPE(0x003)
#define SOF_IPC_PM_GATE SOF_CMD_TYPE(0x008)

#define SOF_IPC_DAI_CONFIG SOF_CMD_TYPE(0x001)

#define SOF_IPC_STREAM_PCM_PARAMS SOF_CMD_TYPE(0x001)
#define SOF_IPC_STREAM_PCM_PARAMS_REPLY SOF_CMD_TYPE(0x002)
#define SOF_IPC_STREAM_PCM_FREE SOF_CMD_TYPE(0x003)
#define SOF_IPC_STREAM_TRIG_START SOF_CMD_TYPE(0x004)
#define SOF_IPC_STREAM_TRIG_STOP SOF_CMD_TYPE(0x005)
#define SOF_IPC_STREAM_TRIG_PAUSE SOF_CMD_TYPE(0x006)
#define SOF_IPC_STREAM_TRIG_RELEASE SOF_CMD_TYPE(0x007)
#define SOF_IPC_STREAM_POSITION SOF_CMD_TYPE(0x00a)

#define SOF_IPC_COMP_SET_VALUE SOF_CMD_TYPE(0x001)
#define SOF_IPC_COMP_GET_VALUE SOF_CMD_TYPE(0x002)

// component types (enum sof_comp_type)
#define SOF_COMP_HOST 1
#define SOF_COMP_DAI 2
#define SOF_COMP_VOLUME 5
#define SOF_COMP_MIXER 6
#define SOF_COMP_BUFFER 12

// frame formats (enum sof_ipc_frame)
#define SOF_IPC_FRAME_S16_LE 0
#define SOF_IPC_FRAME_S24_4LE 1
#define SOF_IPC_FRAME_S32_LE 2
#define SOF_IPC_FRAME_FLOAT 3

#define SOF_IPC_STREAM_PLAYBACK 0
#define SOF_IPC_STREAM_CAPTURE 1

// DAI types (enum sof_ipc_dai_type)
#define SOF_DAI_INTEL_NONE 0
#define SOF_DAI_INTEL_SSP 1
#define SOF_DAI_INTEL_DMIC 2
#define SOF_DAI_INTEL_HDA 3

// DAI format bits
#define SOF_DAI_FMT_I2S 1
#define SOF_DAI_FMT_FORMAT_MASK 0x000f
#define SOF_DAI_FMT_NB_NF (0 << 8)
#define SOF_DAI_FMT_NB_IF (2 << 8)
#define SOF_DAI_FMT_IB_NF (3 << 8)
#define SOF_DAI_FMT_IB_IF (4 << 8)
#define SOF_DAI_FMT_CBP_CFP (0 << 12)
#define SOF_DAI_FMT_CBC_CFP (2 << 12)
#define SOF_DAI_FMT_CBP_CFC (3 << 12)
#define SOF_DAI_FMT_CBC_CFC (4 << 12)
#define SOF_DAI_CONFIG_FLAGS_NONE 0
#define SOF_DAI_CONFIG_FLAGS_HW_PARAMS SOF_BIT(0)
#define SOF_DAI_CONFIG_FLAGS_HW_FREE SOF_BIT(1)

#define SOF_UUID_SIZE 16

#define SOF_IPC_MSG_MAX_SIZE 384
#define SOF_IPC_MAX_ELEMS 16

// Panic messages from the DSP carry this magic in HIPCT
#define SOF_IPC_PANIC_MAGIC 0x0dead000u
#define SOF_IPC_PANIC_MAGIC_MASK 0x0ffff000u

SOF_PACKED_BEGIN

struct sof_ipc_hdr {
    uint32_t size;
} SOF_PACKED;

struct sof_ipc_cmd_hdr {
    uint32_t size;
    uint32_t cmd;
} SOF_PACKED;

struct sof_ipc_reply {
    struct sof_ipc_cmd_hdr hdr;
    int32_t error;
} SOF_PACKED;

struct sof_ipc_fw_version {
    struct sof_ipc_hdr hdr;
    uint16_t major;
    uint16_t minor;
    uint16_t micro;
    uint16_t build;
    uint8_t date[12];
    uint8_t time[10];
    uint8_t tag[6];
    uint32_t abi_version;
    uint32_t src_hash;
    uint32_t reserved[3];
} SOF_PACKED;

struct sof_ipc_fw_ready {
    struct sof_ipc_cmd_hdr hdr;
    uint32_t dspbox_offset;
    uint32_t hostbox_offset;
    uint32_t dspbox_size;
    uint32_t hostbox_size;
    struct sof_ipc_fw_version version;
    uint64_t flags;
    uint32_t reserved[4];
} SOF_PACKED;

enum sof_ipc_ext_data {
    SOF_IPC_EXT_UNUSED = 0,
    SOF_IPC_EXT_WINDOW = 1,
    SOF_IPC_EXT_CC_INFO = 2,
    SOF_IPC_EXT_PROBE_INFO = 3,
    SOF_IPC_EXT_USER_ABI_INFO = 4,
};

struct sof_ipc_ext_data_hdr {
    struct sof_ipc_cmd_hdr hdr;
    uint32_t type;
} SOF_PACKED;

enum sof_ipc_region {
    SOF_IPC_REGION_DOWNBOX = 0,
    SOF_IPC_REGION_UPBOX,
    SOF_IPC_REGION_TRACE,
    SOF_IPC_REGION_DEBUG,
    SOF_IPC_REGION_STREAM,
    SOF_IPC_REGION_REGS,
    SOF_IPC_REGION_EXCEPTION,
};

struct sof_ipc_window_elem {
    struct sof_ipc_hdr hdr;
    uint32_t type;
    uint32_t id;
    uint32_t flags;
    uint32_t size;
    uint32_t offset;
} SOF_PACKED;

struct sof_ipc_window {
    struct sof_ipc_ext_data_hdr ext_hdr;
    uint32_t num_windows;
    struct sof_ipc_window_elem window[SOF_IPC_MAX_ELEMS];
} SOF_PACKED;

// Extended manifest at the start of a .ri firmware file (stripped before load)
#define SOF_EXT_MAN_MAGIC_NUMBER 0x6e614d58u  // "XMan"
struct sof_ext_man_header {
    uint32_t magic;
    uint32_t full_size;
    uint32_t header_size;
    uint32_t header_version;
} SOF_PACKED;

enum sof_ext_man_elem_type {
    SOF_EXT_MAN_ELEM_FW_VERSION = 0,
    SOF_EXT_MAN_ELEM_WINDOW = 1,
    SOF_EXT_MAN_ELEM_CC_VERSION = 2,
    SOF_EXT_MAN_ELEM_PROBE_INFO = 3,
    SOF_EXT_MAN_ELEM_DBG_ABI = 4,
    SOF_EXT_MAN_ELEM_CONFIG_DATA = 5,
    SOF_EXT_MAN_ELEM_PLATFORM_CONFIG_DATA = 6,
};

struct sof_ext_man_elem_header {
    uint32_t type;
    uint32_t size;  // including this header
} SOF_PACKED;

// --- topology messages (topology.h) ---
struct sof_ipc_comp {
    struct sof_ipc_cmd_hdr hdr;
    uint32_t id;
    uint32_t type;
    uint32_t pipeline_id;
    uint32_t core;
    uint32_t ext_data_length; // bytes of extended data (UUID) after the struct
} SOF_PACKED;

struct sof_ipc_comp_config {
    struct sof_ipc_cmd_hdr hdr;
    uint32_t periods_sink;
    uint32_t periods_source;
    uint32_t reserved1;
    uint32_t frame_fmt;
    uint32_t xrun_action;
    uint32_t reserved[2];
} SOF_PACKED;

struct sof_ipc_comp_host {
    struct sof_ipc_comp comp;
    struct sof_ipc_comp_config config;
    uint32_t direction;
    uint32_t no_irq;
    uint32_t dmac_config;
} SOF_PACKED;

struct sof_ipc_comp_dai {
    struct sof_ipc_comp comp;
    struct sof_ipc_comp_config config;
    uint32_t direction;
    uint32_t dai_index;
    uint32_t type;
    uint32_t reserved;
} SOF_PACKED;

struct sof_ipc_comp_mixer {
    struct sof_ipc_comp comp;
    struct sof_ipc_comp_config config;
} SOF_PACKED;

struct sof_ipc_comp_volume {
    struct sof_ipc_comp comp;
    struct sof_ipc_comp_config config;
    uint32_t channels;
    uint32_t min_value;
    uint32_t max_value;
    uint32_t ramp;
    uint32_t initial_ramp;
} SOF_PACKED;

struct sof_ipc_buffer {
    struct sof_ipc_comp comp;
    uint32_t size;
    uint32_t caps;
    uint32_t flags;
    uint32_t reserved;
} SOF_PACKED;

struct sof_ipc_free {
    struct sof_ipc_cmd_hdr hdr;
    uint32_t id;
} SOF_PACKED;

struct sof_ipc_pipe_new {
    struct sof_ipc_cmd_hdr hdr;
    uint32_t comp_id;
    uint32_t pipeline_id;
    uint32_t sched_id;
    uint32_t core;
    uint32_t period;
    uint32_t priority;
    uint32_t period_mips;
    uint32_t frames_per_sched;
    uint32_t xrun_limit_usecs;
    uint32_t time_domain;
} SOF_PACKED;

struct sof_ipc_pipe_ready {
    struct sof_ipc_cmd_hdr hdr;
    uint32_t comp_id;
} SOF_PACKED;

struct sof_ipc_pipe_comp_connect {
    struct sof_ipc_cmd_hdr hdr;
    uint32_t source_id;
    uint32_t sink_id;
} SOF_PACKED;

// --- DAI config (dai.h, dai-intel.h) ---
struct sof_ipc_dai_ssp_params {
    struct sof_ipc_hdr hdr;
    uint16_t reserved1;
    uint16_t mclk_id;
    uint32_t mclk_rate;
    uint32_t fsync_rate;
    uint32_t bclk_rate;
    uint32_t tdm_slots;
    uint32_t rx_slots;
    uint32_t tx_slots;
    uint32_t sample_valid_bits;
    uint16_t tdm_slot_width;
    uint16_t reserved2;
    uint32_t mclk_direction;
    uint16_t frame_pulse_width;
    uint16_t tdm_per_slot_padding_flag;
    uint32_t clks_control;
    uint32_t quirks;
    uint32_t bclk_delay;
} SOF_PACKED;

// DMIC: one entry per 2-channel PDM controller (dai-intel.h)
#define SOF_DAI_INTEL_DMIC_NUM_CTRL 4
struct sof_ipc_dai_dmic_pdm_ctrl {
    struct sof_ipc_hdr hdr;
    uint16_t id;
    uint16_t enable_mic_a;
    uint16_t enable_mic_b;
    uint16_t polarity_mic_a;
    uint16_t polarity_mic_b;
    uint16_t clk_edge;
    uint16_t skew;
    uint16_t reserved[3];
} SOF_PACKED;

struct sof_ipc_dai_dmic_params {
    struct sof_ipc_hdr hdr;
    uint32_t driver_ipc_version;
    uint32_t pdmclk_min;
    uint32_t pdmclk_max;
    uint32_t fifo_fs;
    uint32_t reserved_1;
    uint16_t fifo_bits;
    uint16_t fifo_bits_b;
    uint16_t duty_min;
    uint16_t duty_max;
    uint32_t num_pdm_active;
    uint32_t wake_up_time;
    uint32_t min_clock_on_time;
    uint32_t unmute_ramp_time;
    uint32_t reserved[5];
    struct sof_ipc_dai_dmic_pdm_ctrl pdm[SOF_DAI_INTEL_DMIC_NUM_CTRL];
} SOF_PACKED;

// The firmware's struct ends in a union whose biggest member (DMIC params)
// makes the whole message 216 bytes; Linux always sends the full size.
#define SOF_IPC_DAI_CONFIG_SIZE 216
struct sof_ipc_dai_config {
    struct sof_ipc_cmd_hdr hdr;
    uint32_t type;
    uint32_t dai_index;
    uint16_t format;
    uint8_t group_id;
    uint8_t flags;
    uint32_t reserved[8];
    union {
        struct sof_ipc_dai_ssp_params ssp;
        struct sof_ipc_dai_dmic_params dmic;
        uint8_t raw[SOF_IPC_DAI_CONFIG_SIZE - 52];
    };
} SOF_PACKED;

// --- stream messages (stream.h) ---
#define SOF_IPC_MAX_CHANNELS 8
#define SOF_IPC_BUFFER_INTERLEAVED 0

struct sof_ipc_host_buffer {
    struct sof_ipc_hdr hdr;
    uint32_t phy_addr;   // page table (unused with HDA host DMA)
    uint32_t pages;
    uint32_t size;
    uint32_t reserved[3];
} SOF_PACKED;

struct sof_ipc_stream_params {
    struct sof_ipc_hdr hdr;
    struct sof_ipc_host_buffer buffer;
    uint32_t direction;
    uint32_t frame_fmt;
    uint32_t buffer_fmt;
    uint32_t rate;
    uint16_t stream_tag;
    uint16_t channels;
    uint16_t sample_valid_bytes;
    uint16_t sample_container_bytes;
    uint32_t host_period_bytes;
    uint16_t no_stream_position;
    uint8_t cont_update_posn;
    uint8_t reserved0;
    int16_t ext_data_length;
    uint8_t reserved[2];
    uint16_t chmap[SOF_IPC_MAX_CHANNELS];
} SOF_PACKED;

struct sof_ipc_pcm_params {
    struct sof_ipc_cmd_hdr hdr;
    uint32_t comp_id;
    uint32_t flags;
    uint32_t reserved[2];
    struct sof_ipc_stream_params params;
} SOF_PACKED;

struct sof_ipc_pcm_params_reply {
    struct sof_ipc_reply rhdr;
    uint32_t comp_id;
    uint32_t posn_offset;
} SOF_PACKED;

struct sof_ipc_stream {
    struct sof_ipc_cmd_hdr hdr;
    uint32_t comp_id;
} SOF_PACKED;

SOF_PACKED_END

#ifdef __cplusplus
static_assert(sizeof(struct sof_ipc_cmd_hdr) == 8, "abi");
static_assert(sizeof(struct sof_ipc_reply) == 12, "abi");
static_assert(sizeof(struct sof_ipc_fw_version) == 60, "abi");
static_assert(sizeof(struct sof_ipc_fw_ready) == 108, "abi");
static_assert(sizeof(struct sof_ipc_window_elem) == 24, "abi");
static_assert(sizeof(struct sof_ipc_comp) == 28, "abi");
static_assert(sizeof(struct sof_ipc_comp_config) == 36, "abi");
static_assert(sizeof(struct sof_ipc_comp_host) == 76, "abi");
static_assert(sizeof(struct sof_ipc_comp_dai) == 80, "abi");
static_assert(sizeof(struct sof_ipc_comp_mixer) == 64, "abi");
static_assert(sizeof(struct sof_ipc_comp_volume) == 84, "abi");
static_assert(sizeof(struct sof_ipc_buffer) == 44, "abi");
static_assert(sizeof(struct sof_ipc_pipe_new) == 48, "abi");
static_assert(sizeof(struct sof_ipc_pipe_ready) == 12, "abi");
static_assert(sizeof(struct sof_ipc_pipe_comp_connect) == 16, "abi");
static_assert(sizeof(struct sof_ipc_dai_ssp_params) == 60, "abi");
static_assert(sizeof(struct sof_ipc_dai_config) == SOF_IPC_DAI_CONFIG_SIZE, "abi");
static_assert(offsetof(struct sof_ipc_dai_config, ssp) == 52, "abi");
static_assert(sizeof(struct sof_ipc_dai_dmic_pdm_ctrl) == 24, "abi");
static_assert(sizeof(struct sof_ipc_dai_dmic_params) == 164, "abi");
static_assert(offsetof(struct sof_ipc_dai_config, dmic) == 52, "abi");
static_assert(sizeof(struct sof_ipc_host_buffer) == 28, "abi");
static_assert(sizeof(struct sof_ipc_stream_params) == 84, "abi");
static_assert(sizeof(struct sof_ipc_pcm_params) == 108, "abi");
static_assert(sizeof(struct sof_ipc_pcm_params_reply) == 20, "abi");
static_assert(sizeof(struct sof_ipc_stream) == 12, "abi");
#endif
