// SPDX-License-Identifier: BSD-3-Clause
//
// SOF IPC3 ABI subset needed by this driver.
//
// Derived from the Linux kernel headers include/sound/sof/header.h,
// include/sound/sof/info.h and include/uapi/sound/sof/abi.h, which are dual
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
#define SOF_IPC_STREAM_POSITION SOF_CMD_TYPE(0x00a)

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

SOF_PACKED_END

#ifdef __cplusplus
static_assert(sizeof(struct sof_ipc_cmd_hdr) == 8, "abi");
static_assert(sizeof(struct sof_ipc_reply) == 12, "abi");
static_assert(sizeof(struct sof_ipc_fw_version) == 60, "abi");
static_assert(sizeof(struct sof_ipc_fw_ready) == 108, "abi");
static_assert(sizeof(struct sof_ipc_window_elem) == 24, "abi");
#endif
