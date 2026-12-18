// SPDX-License-Identifier: BSD-3-Clause
//
// Minimal ALSA topology (.tplg) reader for SOF topologies.
//
// The binary layout below is the public ALSA topology format (version 5),
// written from the format's documented field offsets. Only what an IPC3
// host needs is kept: DAPM widgets (with their SOF vendor tuples and any
// volume control), graph routes, PCMs and back-end DAI links.
//
// No allocation and no C library: the caller owns one sof_tplg (about
// 40 KB, so put it on the heap) and the file buffer, which must stay
// alive while the sof_tplg is used, because tuple data points into it.

#ifndef OPENSOF_SOF_TPLG_H
#define OPENSOF_SOF_TPLG_H

#include "sof_types.h"

#define SOF_TPLG_NAME_LEN 44
#define SOF_TPLG_MAX_WIDGETS 128
#define SOF_TPLG_MAX_ROUTES 160
#define SOF_TPLG_MAX_PCMS 16
#define SOF_TPLG_MAX_LINKS 16
#define SOF_TPLG_MAX_HW_CONFIGS 8

// block types
#define SOF_TPLG_TYPE_MIXER 1
#define SOF_TPLG_TYPE_BYTES 2
#define SOF_TPLG_TYPE_ENUM 3
#define SOF_TPLG_TYPE_DAPM_GRAPH 4
#define SOF_TPLG_TYPE_DAPM_WIDGET 5
#define SOF_TPLG_TYPE_DAI_LINK 6
#define SOF_TPLG_TYPE_PCM 7
#define SOF_TPLG_TYPE_MANIFEST 8
#define SOF_TPLG_TYPE_BACKEND_LINK 10
#define SOF_TPLG_TYPE_DAI 12

// DAPM widget ids
#define SOF_DAPM_MIXER 3
#define SOF_DAPM_PGA 4
#define SOF_DAPM_AIF_IN 11
#define SOF_DAPM_AIF_OUT 12
#define SOF_DAPM_DAI_IN 13
#define SOF_DAPM_DAI_OUT 14
#define SOF_DAPM_BUFFER 16
#define SOF_DAPM_SCHEDULER 17
#define SOF_DAPM_EFFECT 18
#define SOF_DAPM_SRC 20

// vendor tuple types
#define SOF_TPLG_TUPLE_UUID 0
#define SOF_TPLG_TUPLE_STRING 1
#define SOF_TPLG_TUPLE_BOOL 2
#define SOF_TPLG_TUPLE_BYTE 3
#define SOF_TPLG_TUPLE_WORD 4
#define SOF_TPLG_TUPLE_SHORT 5

// SOF vendor tokens (uapi/sound/sof/tokens.h numbering)
#define SOF_TKN_BUF_SIZE 100
#define SOF_TKN_BUF_CAPS 101
#define SOF_TKN_BUF_FLAGS 102
#define SOF_TKN_DAI_TYPE 154
#define SOF_TKN_DAI_INDEX 155
#define SOF_TKN_DAI_DIRECTION 156
#define SOF_TKN_SCHED_PERIOD 200
#define SOF_TKN_SCHED_PRIORITY 201
#define SOF_TKN_SCHED_MIPS 202
#define SOF_TKN_SCHED_CORE 203
#define SOF_TKN_SCHED_FRAMES 204
#define SOF_TKN_SCHED_TIME_DOMAIN 205
#define SOF_TKN_SCHED_DYNAMIC_PIPELINE 206
#define SOF_TKN_VOLUME_RAMP_STEP_TYPE 250
#define SOF_TKN_VOLUME_RAMP_STEP_MS 251
#define SOF_TKN_PCM_DMAC_CONFIG 353
#define SOF_TKN_COMP_PERIOD_SINK_COUNT 400
#define SOF_TKN_COMP_PERIOD_SOURCE_COUNT 401
#define SOF_TKN_COMP_FORMAT 402
#define SOF_TKN_COMP_CORE_ID 404
#define SOF_TKN_COMP_UUID 405
#define SOF_TKN_INTEL_SSP_CLKS_CONTROL 500
#define SOF_TKN_INTEL_SSP_MCLK_ID 501
#define SOF_TKN_INTEL_SSP_SAMPLE_BITS 502
#define SOF_TKN_INTEL_SSP_FRAME_PULSE_WIDTH 503
#define SOF_TKN_INTEL_SSP_QUIRKS 504
#define SOF_TKN_INTEL_SSP_TDM_PADDING_PER_SLOT 505
#define SOF_TKN_INTEL_SSP_BCLK_DELAY 506
#define SOF_TKN_INTEL_DMIC_DRIVER_VERSION 600
#define SOF_TKN_INTEL_DMIC_CLK_MIN 601
#define SOF_TKN_INTEL_DMIC_CLK_MAX 602
#define SOF_TKN_INTEL_DMIC_DUTY_MIN 603
#define SOF_TKN_INTEL_DMIC_DUTY_MAX 604
#define SOF_TKN_INTEL_DMIC_NUM_PDM_ACTIVE 605
#define SOF_TKN_INTEL_DMIC_SAMPLE_RATE 608
#define SOF_TKN_INTEL_DMIC_FIFO_WORD_LENGTH 609
#define SOF_TKN_INTEL_DMIC_UNMUTE_RAMP_TIME_MS 610
#define SOF_TKN_INTEL_DMIC_PDM_CTRL_ID 700
#define SOF_TKN_INTEL_DMIC_PDM_MIC_A_ENABLE 701
#define SOF_TKN_INTEL_DMIC_PDM_MIC_B_ENABLE 702
#define SOF_TKN_INTEL_DMIC_PDM_POLARITY_A 703
#define SOF_TKN_INTEL_DMIC_PDM_POLARITY_B 704
#define SOF_TKN_INTEL_DMIC_PDM_CLK_EDGE 705
#define SOF_TKN_INTEL_DMIC_PDM_SKEW 706

// clock provider values in hw_config
#define SOF_TPLG_BCLK_CP 0  // codec provides bclk
#define SOF_TPLG_FSYNC_CP 0 // codec provides fsync

// Vendor private data blob attached to a topology object.
struct sof_tplg_priv {
    const uint8_t *data;
    uint32_t size;
};

// Volume (mixer) control attached to a PGA widget.
struct sof_tplg_volume {
    char name[SOF_TPLG_NAME_LEN];
    uint32_t min;          // lowest step
    uint32_t max;          // highest step
    uint32_t num_channels;
    int has_tlv;
    int32_t tlv_min_db;    // dB (the file stores 0.01 dB; already divided)
    int32_t tlv_step;      // 0.01 dB units
    uint32_t tlv_mute;     // step 0 means mute
};

struct sof_tplg_widget {
    uint32_t id;        // SOF_DAPM_*
    uint32_t index;     // pipeline id (block index)
    uint32_t comp_id;   // id we give the firmware
    char name[SOF_TPLG_NAME_LEN];
    char sname[SOF_TPLG_NAME_LEN];
    struct sof_tplg_priv priv;
    uint32_t num_kcontrols;
    int has_volume;
    struct sof_tplg_volume volume;
};

struct sof_tplg_route {
    uint32_t index;
    char sink[SOF_TPLG_NAME_LEN];
    char control[SOF_TPLG_NAME_LEN];
    char source[SOF_TPLG_NAME_LEN];
};

struct sof_tplg_pcm {
    uint32_t pcm_id;
    uint32_t dai_id;
    uint32_t playback;
    uint32_t capture;
    char pcm_name[SOF_TPLG_NAME_LEN];
    char dai_name[SOF_TPLG_NAME_LEN];
    char caps_name[2][SOF_TPLG_NAME_LEN]; // [0] playback, [1] capture
};

struct sof_tplg_hw_config {
    uint32_t id;
    uint32_t fmt;          // SND_SOC_DAIFMT_* low bits (I2S = 1 ...)
    uint8_t clock_gated;
    uint8_t invert_bclk;
    uint8_t invert_fsync;
    uint8_t bclk_provider;
    uint8_t fsync_provider;
    uint8_t mclk_direction;
    uint32_t mclk_rate;
    uint32_t bclk_rate;
    uint32_t fsync_rate;
    uint32_t tdm_slots;
    uint32_t tdm_slot_width;
    uint32_t tx_slots;
    uint32_t rx_slots;
};

struct sof_tplg_link {
    uint32_t id;
    char name[SOF_TPLG_NAME_LEN];
    char stream_name[SOF_TPLG_NAME_LEN];
    uint32_t num_hw_configs;
    uint32_t default_hw_config_id;
    struct sof_tplg_hw_config hw_config[SOF_TPLG_MAX_HW_CONFIGS];
    struct sof_tplg_priv priv;
};

struct sof_tplg {
    uint32_t num_widgets;
    uint32_t num_routes;
    uint32_t num_pcms;
    uint32_t num_links;
    uint32_t num_blocks;
    uint32_t abi;              // topology file ABI version (5)
    struct sof_tplg_priv manifest;
    struct sof_tplg_widget widgets[SOF_TPLG_MAX_WIDGETS];
    struct sof_tplg_route routes[SOF_TPLG_MAX_ROUTES];
    struct sof_tplg_pcm pcms[SOF_TPLG_MAX_PCMS];
    struct sof_tplg_link links[SOF_TPLG_MAX_LINKS];
};

// Parse a whole .tplg file. Returns SOF_OK, SOF_ERR_INVAL for a malformed
// file, or SOF_ERR_NOMEM if it has more objects than the fixed tables hold.
int sof_tplg_parse(struct sof_tplg *t, const void *data, uint32_t size);

const struct sof_tplg_widget *sof_tplg_find_widget(const struct sof_tplg *t, const char *name);
const struct sof_tplg_widget *sof_tplg_find_widget_sname(const struct sof_tplg *t, uint32_t id,
                                                         const char *sname);
const struct sof_tplg_pcm *sof_tplg_find_pcm(const struct sof_tplg *t, uint32_t pcm_id);
const struct sof_tplg_link *sof_tplg_find_link(const struct sof_tplg *t, const char *name);

// Token lookup: first occurrence in any vendor array of the blob.
// Return SOF_OK, or SOF_ERR_NODEV if the token is not present.
int sof_tplg_token_u32(const struct sof_tplg_priv *p, uint32_t token, uint32_t *out);
// The n-th (0-based) vendor array of the blob that contains `token`, as a
// blob of its own: for objects that repeat, like DMIC PDM controllers.
int sof_tplg_token_array(const struct sof_tplg_priv *p, uint32_t token, uint32_t n,
                         struct sof_tplg_priv *out);
const char *sof_tplg_token_str(const struct sof_tplg_priv *p, uint32_t token);
const uint8_t *sof_tplg_token_uuid(const struct sof_tplg_priv *p, uint32_t token);

// Bounded string compare of two fixed-size names.
int sof_tplg_name_eq(const char *a, const char *b);

const char *sof_dapm_name(uint32_t id);

#endif
