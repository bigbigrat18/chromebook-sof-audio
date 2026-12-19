// SPDX-License-Identifier: BSD-3-Clause
//
// IPC3 pipeline construction from a parsed topology.
//
// For one PCM stream this sends what the Linux SOF driver sends when it sets
// up a static IPC3 pipeline: PIPE_NEW, one COMP_NEW / BUFFER_NEW per widget
// (and DAI_CONFIG right after the DAI component), COMP_CONNECT for every
// buffer route and finally PIPE_COMPLETE. Message layouts and token handling
// follow sound/soc/sof/ipc3-topology.c.

#ifndef OPENSOF_SOF_PIPE_H
#define OPENSOF_SOF_PIPE_H

#include "sof_ipc3.h"
#include "sof_tplg.h"

#define SOF_PIPE_MAX_WIDGETS 16

// Send one IPC and wait for the reply. Return < 0 on a transport error or
// when the firmware's reply carries an error.
typedef int (*sof_pipe_send_fn)(void *ctx, const void *msg, uint32_t size);

// Board policy knobs, all 0 = take the topology as is.
struct sof_pipe_opts {
    // Use at most this many DMIC PDM controllers (2 mics each), starting
    // with controller index dmic_first_pdm in the topology's list. The
    // firmware wants the PCM channel count to equal the enabled mics.
    uint32_t dmic_max_pdm;
    uint32_t dmic_first_pdm;
};

struct sof_pipe {
    uint32_t pcm_id;
    uint32_t direction;        // SOF_IPC_STREAM_PLAYBACK / CAPTURE
    uint32_t pipeline_id;      // topology index
    uint32_t sched_comp_id;    // PIPE_NEW comp id
    uint32_t host_comp_id;     // stream id for PCM_PARAMS / trigger
    uint32_t dai_comp_id;
    uint32_t pga_comp_id;      // 0xffffffff if the pipeline has no PGA
    uint32_t dai_type;         // SOF_DAI_INTEL_*
    uint32_t dai_index;        // e.g. 1 for SSP1
    struct sof_ipc_dai_config dai_config;
    uint32_t dai_channels;     // DMIC: enabled mics; SSP: TDM slots
    struct sof_pipe_opts opts;

    // what is live in the DSP, in creation order (freed in reverse)
    uint32_t num_created;
    uint32_t created_id[SOF_PIPE_MAX_WIDGETS];
    uint32_t created_cmd[SOF_PIPE_MAX_WIDGETS];
    int pipeline_created;
    int complete;

    // diagnostics
    uint32_t msgs_sent;
    uint32_t failed_cmd;
    char failed_name[SOF_TPLG_NAME_LEN];
};

#define SOF_PIPE_NO_COMP 0xffffffffu

// Build the pipeline that serves `pcm_id` in `direction`. num_cores is the
// number of DSP cores (pipelines asking for a core beyond it go to core 0).
// On failure everything created so far is freed again.
int sof_pipe_setup_pcm(struct sof_pipe *p, const struct sof_tplg *t, uint32_t pcm_id,
                       uint32_t direction, uint32_t num_cores, sof_pipe_send_fn send, void *ctx);
int sof_pipe_setup_pcm_ex(struct sof_pipe *p, const struct sof_tplg *t, uint32_t pcm_id,
                          uint32_t direction, uint32_t num_cores, const struct sof_pipe_opts *opts,
                          sof_pipe_send_fn send, void *ctx);

// Free everything sof_pipe_setup_pcm created. Safe to call twice.
int sof_pipe_free(struct sof_pipe *p, sof_pipe_send_fn send, void *ctx);

// Linear gain (Q16.16) for a volume step, as the Linux SOF driver computes it
// from a dB-scale TLV: tlv_min_db in dB, tlv_step in 0.01 dB.
uint32_t sof_vol_gain(uint32_t value, int32_t tlv_min_db, int32_t tlv_step, uint32_t tlv_mute);

#endif
