// SPDX-License-Identifier: BSD-3-Clause
//
// ALSA topology reader, see sof_tplg.h.

#include "sof_tplg.h"

// ---- byte offsets of the topology structures (ABI 5) ----------------------

// block header
#define HDR_MAGIC 0
#define HDR_ABI 4
#define HDR_TYPE 12
#define HDR_SIZE 16
#define HDR_PAYLOAD_SIZE 24
#define HDR_INDEX 28
#define HDR_COUNT 32
#define HDR_LEN 36
#define TPLG_MAGIC 0x41536F43u // "CoSA"

// private data: size, then bytes
#define PRIV_HDR 4

// dapm widget
#define W_SIZE 0
#define W_ID 4
#define W_NAME 8
#define W_SNAME 52
#define W_NUM_KCONTROLS 124
#define W_PRIV 128

// control header (start of every kcontrol)
#define CTL_TYPE 4 // SOF_TPLG_TYPE_MIXER / BYTES / ENUM
#define CTL_NAME 8
#define CTL_TLV_SIZE 68
#define CTL_TLV_TYPE 72
#define CTL_TLV_SCALE_MIN 76
#define CTL_TLV_SCALE_STEP 80
#define CTL_TLV_SCALE_MUTE 84
#define CTL_LEN 204

// mixer control
#define MC_SIZE 204
#define MC_MIN 208
#define MC_MAX 212
#define MC_NUM_CHANNELS 224
#define MC_PRIV 356
// enum control
#define EC_SIZE 204
#define EC_PRIV 1760
// bytes control
#define BC_SIZE 204
#define BC_PRIV 236

#define TLV_TYPE_DB_SCALE 1

// graph element
#define G_SINK 0
#define G_CONTROL 44
#define G_SOURCE 88
#define G_LEN 132

// pcm
#define PCM_SIZE 0
#define PCM_NAME 4
#define PCM_DAI_NAME 48
#define PCM_ID 92
#define PCM_DAI_ID 96
#define PCM_PLAYBACK 100
#define PCM_CAPTURE 104
#define PCM_CAPS 692
#define CAPS_LEN 104
#define CAPS_NAME 4
#define PCM_PRIV 908

// link config
#define L_SIZE 0
#define L_ID 4
#define L_NAME 8
#define L_STREAM_NAME 52
#define L_HW_CONFIG 676
#define L_NUM_HW_CONFIGS 1636
#define L_DEFAULT_HW_CONFIG 1640
#define L_PRIV 1652
#define HWC_LEN 120

// manifest
#define M_SIZE 0
#define M_PRIV 108

// vendor array
#define VA_SIZE 0
#define VA_TYPE 4
#define VA_NUM 8
#define VA_LEN 12
#define VE_UUID_LEN 20
#define VE_STRING_LEN 48
#define VE_VALUE_LEN 8

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void copy_name(char *dst, const uint8_t *src)
{
    uint32_t i;
    for (i = 0; i < SOF_TPLG_NAME_LEN - 1 && src[i]; i++)
        dst[i] = (char)src[i];
    for (; i < SOF_TPLG_NAME_LEN; i++)
        dst[i] = 0;
}

int sof_tplg_name_eq(const char *a, const char *b)
{
    for (uint32_t i = 0; i < SOF_TPLG_NAME_LEN; i++) {
        if (a[i] != b[i])
            return 0;
        if (!a[i])
            return 1;
    }
    return 1;
}

// Is [off, off+len) inside [0, end)?
static int in_range(uint32_t off, uint32_t len, uint32_t end)
{
    return off <= end && len <= end - off;
}

// Read a private blob whose size field sits at `off`; checks it fits `end`.
static int read_priv(const uint8_t *base, uint32_t off, uint32_t end, struct sof_tplg_priv *out)
{
    if (!in_range(off, PRIV_HDR, end))
        return SOF_ERR_INVAL;
    uint32_t sz = rd32(base + off);
    if (!in_range(off + PRIV_HDR, sz, end))
        return SOF_ERR_INVAL;
    out->data = sz ? base + off + PRIV_HDR : 0;
    out->size = sz;
    return SOF_OK;
}

// Walk the kcontrols after a widget. Returns bytes consumed or < 0.
static int parse_kcontrols(const uint8_t *p, uint32_t avail, struct sof_tplg_widget *w)
{
    uint32_t off = 0;
    for (uint32_t k = 0; k < w->num_kcontrols; k++) {
        const uint8_t *c = p + off;
        uint32_t left = avail - off;
        if (left < CTL_LEN)
            return SOF_ERR_INVAL;
        uint32_t kind = rd32(c + CTL_TYPE);
        uint32_t fixed, priv_off;
        if (kind == SOF_TPLG_TYPE_MIXER) {
            priv_off = MC_PRIV;
        } else if (kind == SOF_TPLG_TYPE_ENUM) {
            priv_off = EC_PRIV;
        } else if (kind == SOF_TPLG_TYPE_BYTES) {
            priv_off = BC_PRIV;
        } else {
            return SOF_ERR_INVAL;
        }
        if (left < priv_off + PRIV_HDR)
            return SOF_ERR_INVAL;
        // own size field follows the control header for all three kinds
        fixed = rd32(c + MC_SIZE);
        if (fixed < priv_off + PRIV_HDR)
            return SOF_ERR_INVAL;
        uint32_t psize = rd32(c + priv_off);
        if (!in_range(fixed, psize, left))
            return SOF_ERR_INVAL;

        if (kind == SOF_TPLG_TYPE_MIXER && !w->has_volume) {
            struct sof_tplg_volume *v = &w->volume;
            w->has_volume = 1;
            copy_name(v->name, c + CTL_NAME);
            v->min = rd32(c + MC_MIN);
            v->max = rd32(c + MC_MAX);
            v->num_channels = rd32(c + MC_NUM_CHANNELS);
            if (rd32(c + CTL_TLV_SIZE) && rd32(c + CTL_TLV_TYPE) == TLV_TYPE_DB_SCALE) {
                v->has_tlv = 1;
                v->tlv_min_db = (int32_t)rd32(c + CTL_TLV_SCALE_MIN) / 100;
                v->tlv_step = (int32_t)(rd32(c + CTL_TLV_SCALE_STEP) & 0xffff);
                v->tlv_mute = rd32(c + CTL_TLV_SCALE_MUTE) ? 1 : 0;
            }
        }
        off += fixed + psize;
    }
    return (int)off;
}

static int parse_widgets(struct sof_tplg *t, const uint8_t *p, uint32_t size, uint32_t count,
                         uint32_t index)
{
    uint32_t off = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (!in_range(off, W_PRIV + PRIV_HDR, size))
            return SOF_ERR_INVAL;
        const uint8_t *e = p + off;
        uint32_t wsize = rd32(e + W_SIZE);
        if (wsize < W_PRIV + PRIV_HDR || !in_range(off, wsize, size))
            return SOF_ERR_INVAL;
        if (t->num_widgets >= SOF_TPLG_MAX_WIDGETS)
            return SOF_ERR_NOMEM;
        struct sof_tplg_widget *w = &t->widgets[t->num_widgets];
        sof_memset(w, 0, sizeof(*w));
        w->id = rd32(e + W_ID);
        w->index = index;
        w->comp_id = t->num_widgets;
        copy_name(w->name, e + W_NAME);
        copy_name(w->sname, e + W_SNAME);
        w->num_kcontrols = rd32(e + W_NUM_KCONTROLS);
        if (read_priv(p, off + W_PRIV, size, &w->priv) < 0)
            return SOF_ERR_INVAL;
        off += wsize + w->priv.size;
        if (w->num_kcontrols) {
            int used = parse_kcontrols(p + off, size - off, w);
            if (used < 0)
                return used;
            off += (uint32_t)used;
        }
        t->num_widgets++;
    }
    return SOF_OK;
}

static int parse_graph(struct sof_tplg *t, const uint8_t *p, uint32_t size, uint32_t count,
                       uint32_t index)
{
    if ((uint64_t)count * G_LEN > size)
        return SOF_ERR_INVAL;
    for (uint32_t i = 0; i < count; i++) {
        if (t->num_routes >= SOF_TPLG_MAX_ROUTES)
            return SOF_ERR_NOMEM;
        const uint8_t *e = p + i * G_LEN;
        struct sof_tplg_route *r = &t->routes[t->num_routes++];
        r->index = index;
        copy_name(r->sink, e + G_SINK);
        copy_name(r->control, e + G_CONTROL);
        copy_name(r->source, e + G_SOURCE);
    }
    return SOF_OK;
}

static int parse_pcms(struct sof_tplg *t, const uint8_t *p, uint32_t size, uint32_t count)
{
    uint32_t off = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (!in_range(off, PCM_PRIV + PRIV_HDR, size))
            return SOF_ERR_INVAL;
        const uint8_t *e = p + off;
        uint32_t esize = rd32(e + PCM_SIZE);
        if (esize < PCM_PRIV + PRIV_HDR || !in_range(off, esize, size))
            return SOF_ERR_INVAL;
        struct sof_tplg_priv priv;
        if (read_priv(p, off + PCM_PRIV, size, &priv) < 0)
            return SOF_ERR_INVAL;
        if (t->num_pcms >= SOF_TPLG_MAX_PCMS)
            return SOF_ERR_NOMEM;
        struct sof_tplg_pcm *pcm = &t->pcms[t->num_pcms++];
        pcm->pcm_id = rd32(e + PCM_ID);
        pcm->dai_id = rd32(e + PCM_DAI_ID);
        pcm->playback = rd32(e + PCM_PLAYBACK);
        pcm->capture = rd32(e + PCM_CAPTURE);
        copy_name(pcm->pcm_name, e + PCM_NAME);
        copy_name(pcm->dai_name, e + PCM_DAI_NAME);
        copy_name(pcm->caps_name[0], e + PCM_CAPS + CAPS_NAME);
        copy_name(pcm->caps_name[1], e + PCM_CAPS + CAPS_LEN + CAPS_NAME);
        off += esize + priv.size;
    }
    return SOF_OK;
}

static int parse_links(struct sof_tplg *t, const uint8_t *p, uint32_t size, uint32_t count)
{
    uint32_t off = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (!in_range(off, L_PRIV + PRIV_HDR, size))
            return SOF_ERR_INVAL;
        const uint8_t *e = p + off;
        uint32_t esize = rd32(e + L_SIZE);
        if (esize < L_PRIV + PRIV_HDR || !in_range(off, esize, size))
            return SOF_ERR_INVAL;
        if (t->num_links >= SOF_TPLG_MAX_LINKS)
            return SOF_ERR_NOMEM;
        struct sof_tplg_link *l = &t->links[t->num_links];
        sof_memset(l, 0, sizeof(*l));
        if (read_priv(p, off + L_PRIV, size, &l->priv) < 0)
            return SOF_ERR_INVAL;
        l->id = rd32(e + L_ID);
        copy_name(l->name, e + L_NAME);
        copy_name(l->stream_name, e + L_STREAM_NAME);
        l->num_hw_configs = rd32(e + L_NUM_HW_CONFIGS);
        if (l->num_hw_configs > SOF_TPLG_MAX_HW_CONFIGS)
            return SOF_ERR_INVAL;
        l->default_hw_config_id = rd32(e + L_DEFAULT_HW_CONFIG);
        for (uint32_t h = 0; h < l->num_hw_configs; h++) {
            const uint8_t *c = e + L_HW_CONFIG + h * HWC_LEN;
            struct sof_tplg_hw_config *hc = &l->hw_config[h];
            hc->id = rd32(c + 4);
            hc->fmt = rd32(c + 8);
            hc->clock_gated = c[12];
            hc->invert_bclk = c[13];
            hc->invert_fsync = c[14];
            hc->bclk_provider = c[15];
            hc->fsync_provider = c[16];
            hc->mclk_direction = c[17];
            hc->mclk_rate = rd32(c + 20);
            hc->bclk_rate = rd32(c + 24);
            hc->fsync_rate = rd32(c + 28);
            hc->tdm_slots = rd32(c + 32);
            hc->tdm_slot_width = rd32(c + 36);
            hc->tx_slots = rd32(c + 40);
            hc->rx_slots = rd32(c + 44);
        }
        t->num_links++;
        off += esize + l->priv.size;
    }
    return SOF_OK;
}

int sof_tplg_parse(struct sof_tplg *t, const void *data, uint32_t size)
{
    const uint8_t *base = (const uint8_t *)data;
    uint32_t off = 0;

    sof_memset(t, 0, sizeof(*t));
    if (!data || size < HDR_LEN)
        return SOF_ERR_INVAL;

    while (off < size) {
        if (!in_range(off, HDR_LEN, size))
            return SOF_ERR_INVAL;
        const uint8_t *h = base + off;
        if (rd32(h + HDR_MAGIC) != TPLG_MAGIC)
            return SOF_ERR_INVAL;
        uint32_t hsize = rd32(h + HDR_SIZE);
        uint32_t psize = rd32(h + HDR_PAYLOAD_SIZE);
        if (hsize < HDR_LEN || !in_range(off, hsize, size) || !in_range(off + hsize, psize, size))
            return SOF_ERR_INVAL;
        uint32_t type = rd32(h + HDR_TYPE);
        uint32_t index = rd32(h + HDR_INDEX);
        uint32_t count = rd32(h + HDR_COUNT);
        const uint8_t *pl = h + hsize;
        int ret = SOF_OK;

        t->abi = rd32(h + HDR_ABI);
        switch (type) {
        case SOF_TPLG_TYPE_DAPM_WIDGET:
            ret = parse_widgets(t, pl, psize, count, index);
            break;
        case SOF_TPLG_TYPE_DAPM_GRAPH:
            ret = parse_graph(t, pl, psize, count, index);
            break;
        case SOF_TPLG_TYPE_PCM:
            ret = parse_pcms(t, pl, psize, count);
            break;
        case SOF_TPLG_TYPE_BACKEND_LINK:
            ret = parse_links(t, pl, psize, count);
            break;
        case SOF_TPLG_TYPE_MANIFEST:
            if (psize >= M_PRIV + PRIV_HDR)
                ret = read_priv(pl, M_PRIV, psize, &t->manifest);
            break;
        default:
            // standalone controls, DAIs, FE links: not needed for IPC3 setup
            break;
        }
        if (ret < 0)
            return ret;
        t->num_blocks++;
        off += hsize + psize;
    }
    return SOF_OK;
}

const struct sof_tplg_widget *sof_tplg_find_widget(const struct sof_tplg *t, const char *name)
{
    for (uint32_t i = 0; i < t->num_widgets; i++)
        if (sof_tplg_name_eq(t->widgets[i].name, name))
            return &t->widgets[i];
    return 0;
}

const struct sof_tplg_widget *sof_tplg_find_widget_sname(const struct sof_tplg *t, uint32_t id,
                                                         const char *sname)
{
    for (uint32_t i = 0; i < t->num_widgets; i++)
        if (t->widgets[i].id == id && sof_tplg_name_eq(t->widgets[i].sname, sname))
            return &t->widgets[i];
    return 0;
}

const struct sof_tplg_pcm *sof_tplg_find_pcm(const struct sof_tplg *t, uint32_t pcm_id)
{
    for (uint32_t i = 0; i < t->num_pcms; i++)
        if (t->pcms[i].pcm_id == pcm_id)
            return &t->pcms[i];
    return 0;
}

const struct sof_tplg_link *sof_tplg_find_link(const struct sof_tplg *t, const char *name)
{
    for (uint32_t i = 0; i < t->num_links; i++)
        if (sof_tplg_name_eq(t->links[i].name, name))
            return &t->links[i];
    return 0;
}

// Find a token; returns a pointer to the element's value (after the token
// word) and its tuple type, or null.
static const uint8_t *find_token(const struct sof_tplg_priv *p, uint32_t token, uint32_t *type_out)
{
    uint32_t off = 0;
    if (!p || !p->data)
        return 0;
    while (in_range(off, VA_LEN, p->size)) {
        const uint8_t *a = p->data + off;
        uint32_t asize = rd32(a + VA_SIZE);
        uint32_t type = rd32(a + VA_TYPE);
        uint32_t num = rd32(a + VA_NUM);
        if (asize < VA_LEN || !in_range(off, asize, p->size))
            return 0;
        uint32_t elen;
        switch (type) {
        case SOF_TPLG_TUPLE_UUID: elen = VE_UUID_LEN; break;
        case SOF_TPLG_TUPLE_STRING: elen = VE_STRING_LEN; break;
        case SOF_TPLG_TUPLE_BOOL: case SOF_TPLG_TUPLE_BYTE:
        case SOF_TPLG_TUPLE_WORD: case SOF_TPLG_TUPLE_SHORT: elen = VE_VALUE_LEN; break;
        default: return 0; // not a vendor tuple blob (e.g. raw bytes data)
        }
        if ((uint64_t)num * elen > asize - VA_LEN)
            return 0;
        for (uint32_t i = 0; i < num; i++) {
            const uint8_t *el = a + VA_LEN + i * elen;
            if (rd32(el) == token) {
                *type_out = type;
                return el + 4;
            }
        }
        off += asize;
    }
    return 0;
}

int sof_tplg_token_array(const struct sof_tplg_priv *p, uint32_t token, uint32_t n,
                         struct sof_tplg_priv *out)
{
    uint32_t off = 0;
    if (!p || !p->data)
        return SOF_ERR_NODEV;
    while (in_range(off, VA_LEN, p->size)) {
        const uint8_t *a = p->data + off;
        uint32_t asize = rd32(a + VA_SIZE);
        if (asize < VA_LEN || !in_range(off, asize, p->size))
            return SOF_ERR_NODEV;
        struct sof_tplg_priv one;
        one.data = a;
        one.size = asize;
        uint32_t type;
        if (find_token(&one, token, &type)) {
            if (n == 0) {
                *out = one;
                return SOF_OK;
            }
            n--;
        }
        off += asize;
    }
    return SOF_ERR_NODEV;
}

int sof_tplg_token_u32(const struct sof_tplg_priv *p, uint32_t token, uint32_t *out)
{
    uint32_t type;
    const uint8_t *v = find_token(p, token, &type);
    if (!v || type < SOF_TPLG_TUPLE_BOOL)
        return SOF_ERR_NODEV;
    *out = rd32(v);
    return SOF_OK;
}

const char *sof_tplg_token_str(const struct sof_tplg_priv *p, uint32_t token)
{
    uint32_t type;
    const uint8_t *v = find_token(p, token, &type);
    if (!v || type != SOF_TPLG_TUPLE_STRING)
        return 0;
    // the element is 44 chars; make sure it is terminated within them
    for (uint32_t i = 0; i < SOF_TPLG_NAME_LEN; i++)
        if (!v[i])
            return (const char *)v;
    return 0;
}

const uint8_t *sof_tplg_token_uuid(const struct sof_tplg_priv *p, uint32_t token)
{
    uint32_t type;
    const uint8_t *v = find_token(p, token, &type);
    return (v && type == SOF_TPLG_TUPLE_UUID) ? v : 0;
}

const char *sof_dapm_name(uint32_t id)
{
    switch (id) {
    case SOF_DAPM_MIXER: return "mixer";
    case SOF_DAPM_PGA: return "pga";
    case SOF_DAPM_AIF_IN: return "aif_in";
    case SOF_DAPM_AIF_OUT: return "aif_out";
    case SOF_DAPM_DAI_IN: return "dai_in";
    case SOF_DAPM_DAI_OUT: return "dai_out";
    case SOF_DAPM_BUFFER: return "buffer";
    case SOF_DAPM_SCHEDULER: return "scheduler";
    case SOF_DAPM_EFFECT: return "effect";
    case SOF_DAPM_SRC: return "src";
    default: return "?";
    }
}
