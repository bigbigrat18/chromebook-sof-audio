// SPDX-License-Identifier: BSD-3-Clause
//
// IPC3 pipeline construction, see sof_pipe.h.
//
// The token-to-field mapping and the volume gain math mirror the Linux SOF
// driver (sound/soc/sof/ipc3-topology.c and topology.c, dual licensed
// GPL-2.0 OR BSD-3-Clause; used here under BSD-3-Clause).
// Copyright(c) 2018-2022 Intel Corporation.

#include "sof_pipe.h"

#define VOL_TWENTIETH_ROOT_OF_TEN 73533u // Q1.16
#define VOL_FORTIETH_ROOT_OF_TEN 69419u  // Q1.16
#define VOL_HALF_DB_STEP 50
#define VOLUME_FWL 16

// ---- volume math ------------------------------------------------------------

static uint32_t vol_shift_64(uint64_t i, uint32_t x)
{
    if (x > 32)
        x = 32;
    if (x == 0)
        return (uint32_t)i;
    return (uint32_t)(((i >> (x - 1)) + 1) >> 1);
}

static uint32_t vol_pow32(uint32_t a, int exp, uint32_t fwl)
{
    uint32_t power = 1u << fwl;
    int iter = exp < 0 ? -exp : exp;

    if (exp == 0)
        return power;
    for (int i = 0; i < iter; i++)
        power = vol_shift_64((uint64_t)power * a, fwl);
    if (exp > 0)
        return power;
    if (!power)
        return 0xffffffffu;
    return (uint32_t)(((uint64_t)1 << (fwl << 1)) / power);
}

uint32_t sof_vol_gain(uint32_t value, int32_t tlv_min_db, int32_t tlv_step, uint32_t tlv_mute)
{
    if (value == 0 && tlv_mute)
        return 0;

    int db = tlv_min_db + (int32_t)(value * (uint32_t)tlv_step) / 100;
    uint32_t gain = vol_pow32(VOL_TWENTIETH_ROOT_OF_TEN, db, VOLUME_FWL);

    // same expression as Linux (it only fires for a 0.5 dB step)
    int32_t f_step = tlv_step - (tlv_step / 100);
    if (f_step == VOL_HALF_DB_STEP && (value & 1))
        gain = vol_shift_64((uint64_t)gain * VOL_FORTIETH_ROOT_OF_TEN, VOLUME_FWL);
    return gain;
}

// ---- helpers ------------------------------------------------------------------

static void set_name(char *dst, const char *src)
{
    uint32_t i = 0;
    for (; i < SOF_TPLG_NAME_LEN - 1 && src && src[i]; i++)
        dst[i] = src[i];
    for (; i < SOF_TPLG_NAME_LEN; i++)
        dst[i] = 0;
}

static int str_eq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

// token value, or `def` when the topology doesn't set it
static uint32_t tok(const struct sof_tplg_priv *p, uint32_t token, uint32_t def)
{
    uint32_t v;
    return sof_tplg_token_u32(p, token, &v) == SOF_OK ? v : def;
}

static int frame_format(const char *s, uint32_t *out)
{
    if (!s)
        return SOF_OK; // keep the default (S16_LE)
    if (str_eq(s, "s16le"))
        *out = SOF_IPC_FRAME_S16_LE;
    else if (str_eq(s, "s24le"))
        *out = SOF_IPC_FRAME_S24_4LE;
    else if (str_eq(s, "s32le"))
        *out = SOF_IPC_FRAME_S32_LE;
    else if (str_eq(s, "float"))
        *out = SOF_IPC_FRAME_FLOAT;
    else
        return SOF_ERR_INVAL;
    return SOF_OK;
}

static int dai_type(const char *s, uint32_t *out)
{
    if (!s)
        return SOF_ERR_INVAL;
    if (str_eq(s, "SSP"))
        *out = SOF_DAI_INTEL_SSP;
    else if (str_eq(s, "DMIC"))
        *out = SOF_DAI_INTEL_DMIC;
    else if (str_eq(s, "HDA"))
        *out = SOF_DAI_INTEL_HDA;
    else
        return SOF_ERR_INVAL;
    return SOF_OK;
}

// generic component header + optional UUID extension
static int comp_init(struct sof_ipc_comp *c, uint32_t ipc_size, uint32_t type,
                     const struct sof_tplg_widget *w, uint32_t core)
{
    c->hdr.size = ipc_size;
    c->hdr.cmd = SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_COMP_NEW;
    c->id = w->comp_id;
    c->type = type;
    c->pipeline_id = w->index;
    c->core = core;

    const uint8_t *uuid = sof_tplg_token_uuid(&w->priv, SOF_TKN_COMP_UUID);
    if (uuid) {
        int nonzero = 0;
        for (uint32_t i = 0; i < SOF_UUID_SIZE; i++)
            nonzero |= uuid[i];
        if (nonzero) {
            if (ipc_size + SOF_UUID_SIZE > SOF_IPC_MSG_MAX_SIZE)
                return SOF_ERR_INVAL;
            sof_memcpy((uint8_t *)c + ipc_size, uuid, SOF_UUID_SIZE);
            c->ext_data_length = SOF_UUID_SIZE;
            c->hdr.size = ipc_size + SOF_UUID_SIZE;
        }
    }
    return SOF_OK;
}

static int comp_config(struct sof_ipc_comp_config *cfg, const struct sof_tplg_widget *w)
{
    uint32_t fmt = SOF_IPC_FRAME_S16_LE;
    cfg->hdr.size = sizeof(*cfg);
    cfg->periods_sink = tok(&w->priv, SOF_TKN_COMP_PERIOD_SINK_COUNT, cfg->periods_sink);
    cfg->periods_source = tok(&w->priv, SOF_TKN_COMP_PERIOD_SOURCE_COUNT, cfg->periods_source);
    int ret = frame_format(sof_tplg_token_str(&w->priv, SOF_TKN_COMP_FORMAT), &fmt);
    cfg->frame_fmt = fmt;
    return ret;
}

static uint32_t widget_core(const struct sof_tplg_widget *w, uint32_t pipe_core, uint32_t num_cores)
{
    uint32_t core = pipe_core;
    core = tok(&w->priv, SOF_TKN_COMP_CORE_ID, core);
    return core < num_cores ? core : 0;
}

// ---- DAI config ----------------------------------------------------------------

static int build_ssp_config(struct sof_ipc_dai_config *cfg, const struct sof_tplg_link *l)
{
    const struct sof_tplg_hw_config *hw = &l->hw_config[0];
    for (uint32_t i = 0; i < l->num_hw_configs; i++)
        if (l->hw_config[i].id == l->default_hw_config_id)
            hw = &l->hw_config[i];

    cfg->format = (uint16_t)(hw->fmt & SOF_DAI_FMT_FORMAT_MASK);

    // clock directions are relative to the codec
    if (hw->bclk_provider == SOF_TPLG_BCLK_CP)
        cfg->format |= hw->fsync_provider == SOF_TPLG_FSYNC_CP ? SOF_DAI_FMT_CBP_CFP : SOF_DAI_FMT_CBP_CFC;
    else
        cfg->format |= hw->fsync_provider == SOF_TPLG_FSYNC_CP ? SOF_DAI_FMT_CBC_CFP : SOF_DAI_FMT_CBC_CFC;
    if (hw->invert_bclk)
        cfg->format |= hw->invert_fsync ? SOF_DAI_FMT_IB_IF : SOF_DAI_FMT_IB_NF;
    else
        cfg->format |= hw->invert_fsync ? SOF_DAI_FMT_NB_IF : SOF_DAI_FMT_NB_NF;

    struct sof_ipc_dai_ssp_params *ssp = &cfg->ssp;
    ssp->clks_control = tok(&l->priv, SOF_TKN_INTEL_SSP_CLKS_CONTROL, ssp->clks_control);
    ssp->mclk_id = (uint16_t)tok(&l->priv, SOF_TKN_INTEL_SSP_MCLK_ID, ssp->mclk_id);
    ssp->sample_valid_bits = tok(&l->priv, SOF_TKN_INTEL_SSP_SAMPLE_BITS, ssp->sample_valid_bits);
    ssp->frame_pulse_width = (uint16_t)tok(&l->priv, SOF_TKN_INTEL_SSP_FRAME_PULSE_WIDTH, ssp->frame_pulse_width);
    ssp->quirks = tok(&l->priv, SOF_TKN_INTEL_SSP_QUIRKS, ssp->quirks);
    ssp->tdm_per_slot_padding_flag = (uint16_t)tok(&l->priv, SOF_TKN_INTEL_SSP_TDM_PADDING_PER_SLOT, ssp->tdm_per_slot_padding_flag);
    ssp->bclk_delay = tok(&l->priv, SOF_TKN_INTEL_SSP_BCLK_DELAY, ssp->bclk_delay);

    ssp->mclk_rate = hw->mclk_rate;
    ssp->bclk_rate = hw->bclk_rate;
    ssp->fsync_rate = hw->fsync_rate;
    ssp->tdm_slots = hw->tdm_slots;
    ssp->tdm_slot_width = (uint16_t)hw->tdm_slot_width;
    ssp->mclk_direction = hw->mclk_direction;
    ssp->rx_slots = hw->rx_slots;
    ssp->tx_slots = hw->tx_slots;

    if (ssp->fsync_rate < 8000 || ssp->fsync_rate > 192000)
        return SOF_ERR_INVAL;
    if (ssp->tdm_slots < 1 || ssp->tdm_slots > 8)
        return SOF_ERR_INVAL;
    return SOF_OK;
}

static int build_dmic_config(struct sof_pipe *p, struct sof_ipc_dai_config *cfg, const struct sof_tplg_link *l)
{
    const struct sof_tplg_hw_config *hw = &l->hw_config[0];
    for (uint32_t i = 0; i < l->num_hw_configs; i++)
        if (l->hw_config[i].id == l->default_hw_config_id)
            hw = &l->hw_config[i];
    cfg->format = (uint16_t)hw->fmt; // Linux passes the link format through as is

    struct sof_ipc_dai_dmic_params *d = &cfg->dmic;
    d->driver_ipc_version = tok(&l->priv, SOF_TKN_INTEL_DMIC_DRIVER_VERSION, 0);
    d->pdmclk_min = tok(&l->priv, SOF_TKN_INTEL_DMIC_CLK_MIN, 0);
    d->pdmclk_max = tok(&l->priv, SOF_TKN_INTEL_DMIC_CLK_MAX, 0);
    d->fifo_fs = tok(&l->priv, SOF_TKN_INTEL_DMIC_SAMPLE_RATE, 0);
    d->duty_min = (uint16_t)tok(&l->priv, SOF_TKN_INTEL_DMIC_DUTY_MIN, 0);
    d->duty_max = (uint16_t)tok(&l->priv, SOF_TKN_INTEL_DMIC_DUTY_MAX, 0);
    d->num_pdm_active = tok(&l->priv, SOF_TKN_INTEL_DMIC_NUM_PDM_ACTIVE, 0);
    d->fifo_bits = (uint16_t)tok(&l->priv, SOF_TKN_INTEL_DMIC_FIFO_WORD_LENGTH, 0);
    d->unmute_ramp_time = tok(&l->priv, SOF_TKN_INTEL_DMIC_UNMUTE_RAMP_TIME_MS, 0);

    if (d->num_pdm_active < 1 || d->num_pdm_active > SOF_DAI_INTEL_DMIC_NUM_CTRL)
        return SOF_ERR_INVAL;
    if (d->fifo_fs < 8000 || d->fifo_fs > 96000 || (d->fifo_bits != 16 && d->fifo_bits != 32))
        return SOF_ERR_INVAL;

    // board policy: a subset of the controllers
    uint32_t first = p->opts.dmic_first_pdm;
    if (first >= d->num_pdm_active)
        return SOF_ERR_INVAL;
    uint32_t count = d->num_pdm_active - first;
    if (p->opts.dmic_max_pdm && count > p->opts.dmic_max_pdm)
        count = p->opts.dmic_max_pdm;
    d->num_pdm_active = count;

    // one vendor array per PDM controller, each led by its controller id
    p->dai_channels = 0;
    for (uint32_t i = 0; i < d->num_pdm_active; i++) {
        struct sof_tplg_priv a;
        if (sof_tplg_token_array(&l->priv, SOF_TKN_INTEL_DMIC_PDM_CTRL_ID, first + i, &a) != SOF_OK)
            return SOF_ERR_INVAL;
        struct sof_ipc_dai_dmic_pdm_ctrl *c = &d->pdm[i];
        c->id = (uint16_t)tok(&a, SOF_TKN_INTEL_DMIC_PDM_CTRL_ID, 0);
        c->enable_mic_a = (uint16_t)tok(&a, SOF_TKN_INTEL_DMIC_PDM_MIC_A_ENABLE, 0);
        c->enable_mic_b = (uint16_t)tok(&a, SOF_TKN_INTEL_DMIC_PDM_MIC_B_ENABLE, 0);
        c->polarity_mic_a = (uint16_t)tok(&a, SOF_TKN_INTEL_DMIC_PDM_POLARITY_A, 0);
        c->polarity_mic_b = (uint16_t)tok(&a, SOF_TKN_INTEL_DMIC_PDM_POLARITY_B, 0);
        c->clk_edge = (uint16_t)tok(&a, SOF_TKN_INTEL_DMIC_PDM_CLK_EDGE, 0);
        c->skew = (uint16_t)tok(&a, SOF_TKN_INTEL_DMIC_PDM_SKEW, 0);
        p->dai_channels += (c->enable_mic_a ? 1 : 0) + (c->enable_mic_b ? 1 : 0);
    }
    return SOF_OK;
}

static int build_dai_config(struct sof_pipe *p, const struct sof_tplg *t,
                            const struct sof_tplg_widget *w)
{
    const struct sof_tplg_link *l = sof_tplg_find_link(t, w->sname);
    if (!l || !l->num_hw_configs)
        return SOF_ERR_NODEV;

    struct sof_ipc_dai_config *cfg = &p->dai_config;
    sof_memset(cfg, 0, sizeof(*cfg));
    cfg->hdr.size = sizeof(*cfg);
    cfg->hdr.cmd = SOF_IPC_GLB_DAI_MSG | SOF_IPC_DAI_CONFIG;
    uint32_t type = SOF_DAI_INTEL_NONE;
    if (dai_type(sof_tplg_token_str(&l->priv, SOF_TKN_DAI_TYPE), &type) < 0)
        return SOF_ERR_INVAL;
    cfg->type = type;
    cfg->dai_index = p->dai_index;
    // set during widget setup, as Linux does for the FE hw_params case
    cfg->flags = SOF_DAI_CONFIG_FLAGS_HW_PARAMS;

    int ret;
    switch (cfg->type) {
    case SOF_DAI_INTEL_SSP:
        ret = build_ssp_config(cfg, l);
        p->dai_channels = cfg->ssp.tdm_slots;
        return ret;
    case SOF_DAI_INTEL_DMIC:
        return build_dmic_config(p, cfg, l);
    default:
        return SOF_ERR_INVAL; // HDA links are not handled yet
    }
}

// ---- sending -----------------------------------------------------------------

static int send_msg(struct sof_pipe *p, sof_pipe_send_fn send, void *ctx, const void *msg,
                    const char *what)
{
    struct sof_ipc_cmd_hdr h;
    sof_memcpy(&h, msg, sizeof(h));
    p->msgs_sent++;
    int ret = send(ctx, msg, h.size);
    if (ret < 0) {
        p->failed_cmd = h.cmd;
        set_name(p->failed_name, what);
    }
    return ret;
}

static void track(struct sof_pipe *p, uint32_t id, uint32_t free_cmd)
{
    if (p->num_created < SOF_PIPE_MAX_WIDGETS) {
        p->created_id[p->num_created] = id;
        p->created_cmd[p->num_created] = free_cmd;
        p->num_created++;
    }
}

static int setup_widget(struct sof_pipe *p, const struct sof_tplg *t, const struct sof_tplg_widget *w,
                        uint32_t pipe_core, uint32_t num_cores, sof_pipe_send_fn send, void *ctx)
{
    union {
        struct sof_ipc_comp comp;
        struct sof_ipc_comp_host host;
        struct sof_ipc_comp_dai dai;
        struct sof_ipc_comp_volume vol;
        struct sof_ipc_comp_mixer mixer;
        struct sof_ipc_buffer buf;
        uint8_t raw[SOF_IPC_MSG_MAX_SIZE];
    } m;
    uint32_t core = widget_core(w, pipe_core, num_cores);
    int ret;

    sof_memset(&m, 0, sizeof(m));
    switch (w->id) {
    case SOF_DAPM_AIF_IN:
    case SOF_DAPM_AIF_OUT:
        ret = comp_init(&m.comp, sizeof(m.host), SOF_COMP_HOST, w, core);
        if (ret == SOF_OK)
            ret = comp_config(&m.host.config, w);
        m.host.direction = w->id == SOF_DAPM_AIF_OUT ? SOF_IPC_STREAM_CAPTURE : SOF_IPC_STREAM_PLAYBACK;
        m.host.dmac_config = tok(&w->priv, SOF_TKN_PCM_DMAC_CONFIG, m.host.dmac_config);
        break;

    case SOF_DAPM_PGA:
        ret = comp_init(&m.comp, sizeof(m.vol), SOF_COMP_VOLUME, w, core);
        if (ret == SOF_OK)
            ret = comp_config(&m.vol.config, w);
        m.vol.ramp = tok(&w->priv, SOF_TKN_VOLUME_RAMP_STEP_TYPE, m.vol.ramp);
        m.vol.initial_ramp = tok(&w->priv, SOF_TKN_VOLUME_RAMP_STEP_MS, m.vol.initial_ramp);
        if (w->has_volume && w->volume.has_tlv) {
            const struct sof_tplg_volume *v = &w->volume;
            m.vol.channels = v->num_channels;
            m.vol.min_value = sof_vol_gain(v->min, v->tlv_min_db, v->tlv_step, v->tlv_mute);
            m.vol.max_value = sof_vol_gain(v->max, v->tlv_min_db, v->tlv_step, v->tlv_mute);
        }
        p->pga_comp_id = w->comp_id;
        break;

    case SOF_DAPM_MIXER:
        ret = comp_init(&m.comp, sizeof(m.mixer), SOF_COMP_MIXER, w, core);
        if (ret == SOF_OK)
            ret = comp_config(&m.mixer.config, w);
        break;

    case SOF_DAPM_BUFFER:
        // buffers carry no UUID
        m.buf.comp.hdr.size = sizeof(m.buf);
        m.buf.comp.hdr.cmd = SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_BUFFER_NEW;
        m.buf.comp.id = w->comp_id;
        m.buf.comp.type = SOF_COMP_BUFFER;
        m.buf.comp.pipeline_id = w->index;
        m.buf.comp.core = core;
        m.buf.size = tok(&w->priv, SOF_TKN_BUF_SIZE, m.buf.size);
        m.buf.caps = tok(&w->priv, SOF_TKN_BUF_CAPS, m.buf.caps);
        m.buf.flags = tok(&w->priv, SOF_TKN_BUF_FLAGS, m.buf.flags);
        ret = SOF_OK;
        break;

    case SOF_DAPM_DAI_IN:
    case SOF_DAPM_DAI_OUT:
        ret = comp_init(&m.comp, sizeof(m.dai), SOF_COMP_DAI, w, core);
        if (ret == SOF_OK)
            ret = comp_config(&m.dai.config, w);
        if (ret == SOF_OK) {
            uint32_t type = SOF_DAI_INTEL_NONE;
            ret = dai_type(sof_tplg_token_str(&w->priv, SOF_TKN_DAI_TYPE), &type);
            m.dai.type = type;
        }
        m.dai.dai_index = tok(&w->priv, SOF_TKN_DAI_INDEX, m.dai.dai_index);
        m.dai.direction = tok(&w->priv, SOF_TKN_DAI_DIRECTION, m.dai.direction);
        p->dai_comp_id = w->comp_id;
        p->dai_type = m.dai.type;
        p->dai_index = m.dai.dai_index;
        if (ret == SOF_OK)
            ret = build_dai_config(p, t, w);
        break;

    default:
        ret = SOF_ERR_INVAL; // effects, SRC, ...: not needed on fleex yet
        break;
    }
    if (ret < 0) {
        set_name(p->failed_name, w->name);
        return ret;
    }

    ret = send_msg(p, send, ctx, &m, w->name);
    if (ret < 0)
        return ret;
    track(p, w->comp_id, SOF_IPC_GLB_TPLG_MSG |
          (w->id == SOF_DAPM_BUFFER ? SOF_IPC_TPLG_BUFFER_FREE : SOF_IPC_TPLG_COMP_FREE));

    if (w->id == SOF_DAPM_DAI_IN || w->id == SOF_DAPM_DAI_OUT) {
        ret = send_msg(p, send, ctx, &p->dai_config, w->sname);
        if (ret < 0)
            return ret;
    }
    return SOF_OK;
}

static const struct sof_tplg_widget *widget_in_pipe(const struct sof_tplg *t, uint32_t index,
                                                    const char *name)
{
    for (uint32_t i = 0; i < t->num_widgets; i++)
        if (t->widgets[i].index == index && sof_tplg_name_eq(t->widgets[i].name, name))
            return &t->widgets[i];
    return 0;
}

static int is_pipe_member(uint32_t id)
{
    switch (id) {
    case SOF_DAPM_AIF_IN: case SOF_DAPM_AIF_OUT: case SOF_DAPM_PGA: case SOF_DAPM_MIXER:
    case SOF_DAPM_BUFFER: case SOF_DAPM_DAI_IN: case SOF_DAPM_DAI_OUT: case SOF_DAPM_EFFECT:
    case SOF_DAPM_SRC:
        return 1;
    default:
        return 0; // scheduler, plus the virtual "ssp1 Tx"-style codec widgets
    }
}

int sof_pipe_setup_pcm(struct sof_pipe *p, const struct sof_tplg *t, uint32_t pcm_id,
                       uint32_t direction, uint32_t num_cores, sof_pipe_send_fn send, void *ctx)
{
    struct sof_pipe_opts none;
    sof_memset(&none, 0, sizeof(none));
    return sof_pipe_setup_pcm_ex(p, t, pcm_id, direction, num_cores, &none, send, ctx);
}

int sof_pipe_setup_pcm_ex(struct sof_pipe *p, const struct sof_tplg *t, uint32_t pcm_id,
                          uint32_t direction, uint32_t num_cores, const struct sof_pipe_opts *opts,
                          sof_pipe_send_fn send, void *ctx)
{
    sof_memset(p, 0, sizeof(*p));
    p->opts = *opts;
    p->pcm_id = pcm_id;
    p->direction = direction;
    p->pga_comp_id = SOF_PIPE_NO_COMP;
    p->dai_comp_id = SOF_PIPE_NO_COMP;
    if (direction > SOF_IPC_STREAM_CAPTURE || !num_cores)
        return SOF_ERR_INVAL;

    const struct sof_tplg_pcm *pcm = sof_tplg_find_pcm(t, pcm_id);
    if (!pcm || !(direction == SOF_IPC_STREAM_PLAYBACK ? pcm->playback : pcm->capture))
        return SOF_ERR_NODEV;

    // the host component is the AIF widget whose stream name is the PCM caps name
    const struct sof_tplg_widget *host = sof_tplg_find_widget_sname(
        t, direction == SOF_IPC_STREAM_PLAYBACK ? SOF_DAPM_AIF_IN : SOF_DAPM_AIF_OUT,
        pcm->caps_name[direction]);
    if (!host)
        return SOF_ERR_NODEV;
    p->pipeline_id = host->index;
    p->host_comp_id = host->comp_id;

    // scheduler widget of that pipeline
    const struct sof_tplg_widget *sched = 0;
    for (uint32_t i = 0; i < t->num_widgets; i++)
        if (t->widgets[i].id == SOF_DAPM_SCHEDULER && t->widgets[i].index == p->pipeline_id)
            sched = &t->widgets[i];
    if (!sched)
        return SOF_ERR_NODEV;
    const struct sof_tplg_widget *sched_comp = widget_in_pipe(t, p->pipeline_id, sched->sname);
    if (!sched_comp) {
        set_name(p->failed_name, sched->sname);
        return SOF_ERR_NODEV;
    }

    struct sof_ipc_pipe_new pn;
    sof_memset(&pn, 0, sizeof(pn));
    pn.hdr.size = sizeof(pn);
    pn.hdr.cmd = SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_PIPE_NEW;
    pn.comp_id = sched->comp_id;
    pn.pipeline_id = p->pipeline_id;
    pn.sched_id = sched_comp->comp_id;
    pn.period = tok(&sched->priv, SOF_TKN_SCHED_PERIOD, pn.period);
    pn.priority = tok(&sched->priv, SOF_TKN_SCHED_PRIORITY, pn.priority);
    pn.period_mips = tok(&sched->priv, SOF_TKN_SCHED_MIPS, pn.period_mips);
    pn.core = tok(&sched->priv, SOF_TKN_SCHED_CORE, pn.core);
    pn.frames_per_sched = tok(&sched->priv, SOF_TKN_SCHED_FRAMES, pn.frames_per_sched);
    pn.time_domain = tok(&sched->priv, SOF_TKN_SCHED_TIME_DOMAIN, pn.time_domain);
    if (pn.core >= num_cores)
        pn.core = 0;
    p->sched_comp_id = sched->comp_id;

    int ret = send_msg(p, send, ctx, &pn, sched->name);
    if (ret < 0)
        return ret;
    p->pipeline_created = 1;

    // components and buffers, in topology order
    for (uint32_t i = 0; i < t->num_widgets; i++) {
        const struct sof_tplg_widget *w = &t->widgets[i];
        if (w->index != p->pipeline_id || !is_pipe_member(w->id))
            continue;
        if (p->num_created >= SOF_PIPE_MAX_WIDGETS) {
            ret = SOF_ERR_NOMEM;
            goto fail;
        }
        ret = setup_widget(p, t, w, pn.core, num_cores, send, ctx);
        if (ret < 0)
            goto fail;
    }
    if (p->dai_comp_id == SOF_PIPE_NO_COMP) {
        ret = SOF_ERR_NODEV;
        goto fail;
    }

    // IPC3 only connects a buffer to a component; other routes are virtual
    for (uint32_t i = 0; i < t->num_routes; i++) {
        const struct sof_tplg_route *r = &t->routes[i];
        if (r->index != p->pipeline_id)
            continue;
        const struct sof_tplg_widget *src = widget_in_pipe(t, p->pipeline_id, r->source);
        const struct sof_tplg_widget *sink = widget_in_pipe(t, p->pipeline_id, r->sink);
        if (!src || !sink) {
            ret = SOF_ERR_NODEV;
            set_name(p->failed_name, !src ? r->source : r->sink);
            goto fail;
        }
        if (src->id != SOF_DAPM_BUFFER && sink->id != SOF_DAPM_BUFFER)
            continue;

        struct sof_ipc_pipe_comp_connect c;
        c.hdr.size = sizeof(c);
        c.hdr.cmd = SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_COMP_CONNECT;
        c.source_id = src->comp_id;
        c.sink_id = sink->comp_id;
        ret = send_msg(p, send, ctx, &c, sink->name);
        if (ret < 0)
            goto fail;
    }

    {
        struct sof_ipc_pipe_ready ready;
        ready.hdr.size = sizeof(ready);
        ready.hdr.cmd = SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_PIPE_COMPLETE;
        ready.comp_id = sched->comp_id;
        ret = send_msg(p, send, ctx, &ready, sched->name);
        if (ret < 0)
            goto fail;
    }
    p->complete = 1;
    return SOF_OK;

fail:
    {
        // keep the first failure's diagnostics
        uint32_t failed_cmd = p->failed_cmd;
        char failed_name[SOF_TPLG_NAME_LEN];
        sof_memcpy(failed_name, p->failed_name, sizeof(failed_name));
        sof_pipe_free(p, send, ctx);
        p->failed_cmd = failed_cmd;
        sof_memcpy(p->failed_name, failed_name, sizeof(failed_name));
    }
    return ret;
}

int sof_pipe_free(struct sof_pipe *p, sof_pipe_send_fn send, void *ctx)
{
    int first_err = SOF_OK;
    struct sof_ipc_free f;

    while (p->num_created) {
        p->num_created--;
        f.hdr.size = sizeof(f);
        f.hdr.cmd = p->created_cmd[p->num_created];
        f.id = p->created_id[p->num_created];
        int ret = send_msg(p, send, ctx, &f, "free");
        if (ret < 0 && first_err == SOF_OK)
            first_err = ret;
    }
    if (p->pipeline_created) {
        f.hdr.size = sizeof(f);
        f.hdr.cmd = SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_PIPE_FREE;
        f.id = p->sched_comp_id;
        int ret = send_msg(p, send, ctx, &f, "pipe free");
        if (ret < 0 && first_err == SOF_OK)
            first_err = ret;
        p->pipeline_created = 0;
    }
    p->complete = 0;
    return first_err;
}
