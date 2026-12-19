// SPDX-License-Identifier: BSD-3-Clause
//
// Topology parser and IPC3 pipeline builder tests against the real fleex
// topology (sof-glk-da7219.tplg). No DSP: IPCs go to a recorder.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "../src/sof/sof_pipe.h"

static int g_failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                           \
        }                                                                           \
    } while (0)

static std::vector<uint8_t> read_file(const char *path) {
    std::vector<uint8_t> d;
    FILE *f = std::fopen(path, "rb");
    if (!f)
        return d;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    d.resize((size_t)n);
    if (std::fread(d.data(), 1, d.size(), f) != d.size())
        d.clear();
    std::fclose(f);
    return d;
}

struct Recorder {
    std::vector<std::vector<uint8_t>> msgs;
    int fail_at = -1;
};

static int rec_send(void *ctx, const void *msg, uint32_t size) {
    auto *r = static_cast<Recorder *>(ctx);
    const uint8_t *b = static_cast<const uint8_t *>(msg);
    r->msgs.emplace_back(b, b + size);
    return (int)r->msgs.size() - 1 == r->fail_at ? -22 : 0;
}

template <typename T> static T as(const std::vector<uint8_t> &m) {
    T v{};
    std::memcpy(&v, m.data(), m.size() < sizeof(T) ? m.size() : sizeof(T));
    return v;
}

static uint32_t cmd_of(const std::vector<uint8_t> &m) { return as<sof_ipc_cmd_hdr>(m).cmd; }

static void test_parse(const sof_tplg *t) {
    CHECK(t->num_pcms == 6);
    CHECK(t->num_links == 6);
    CHECK(t->num_routes == 28);
    CHECK(t->num_widgets == 60);

    const sof_tplg_pcm *spk = sof_tplg_find_pcm(t, 0);
    CHECK(spk && std::strcmp(spk->pcm_name, "Speakers") == 0);
    CHECK(spk && spk->playback == 1 && spk->capture == 0);
    CHECK(spk && std::strcmp(spk->caps_name[0], "Passthrough Playback 0") == 0);
    const sof_tplg_pcm *hs = sof_tplg_find_pcm(t, 1);
    CHECK(hs && std::strcmp(hs->pcm_name, "Headset") == 0 && hs->capture == 1);
    CHECK(sof_tplg_find_pcm(t, 99) != nullptr);

    const sof_tplg_widget *pga = sof_tplg_find_widget(t, "PGA1.0");
    CHECK(pga && pga->id == SOF_DAPM_PGA && pga->index == 1);
    CHECK(pga && pga->has_volume && pga->volume.max == 32 && pga->volume.num_channels == 2);
    CHECK(pga && pga->volume.tlv_min_db == -64 && pga->volume.tlv_step == 200 && pga->volume.tlv_mute);
    CHECK(pga && std::strcmp(pga->volume.name, "1 Master Playback Volume") == 0);

    const sof_tplg_widget *dai = sof_tplg_find_widget(t, "SSP1.OUT");
    CHECK(dai && dai->id == SOF_DAPM_DAI_IN && std::strcmp(dai->sname, "SSP1-Codec") == 0);
    const char *ty = dai ? sof_tplg_token_str(&dai->priv, SOF_TKN_DAI_TYPE) : nullptr;
    CHECK(ty && std::strcmp(ty, "SSP") == 0);
    uint32_t v = 0;
    CHECK(dai && sof_tplg_token_u32(&dai->priv, SOF_TKN_DAI_INDEX, &v) == 0 && v == 1);
    CHECK(dai && sof_tplg_token_u32(&dai->priv, 999999, &v) == SOF_ERR_NODEV);

    const sof_tplg_link *l = sof_tplg_find_link(t, "SSP1-Codec");
    CHECK(l && l->num_hw_configs == 1);
    CHECK(l && l->hw_config[0].fsync_rate == 48000 && l->hw_config[0].bclk_rate == 1536000);
    CHECK(l && l->hw_config[0].mclk_rate == 19200000 && l->hw_config[0].tdm_slots == 2);
}

static void test_vol_gain() {
    CHECK(sof_vol_gain(0, -64, 200, 1) == 0);       // muted bottom step
    CHECK(sof_vol_gain(32, -64, 200, 1) == 65536);  // 0 dB
    uint32_t m6 = sof_vol_gain(29, -64, 200, 1);    // -6 dB ~ 0.501
    CHECK(m6 > 32700 && m6 < 32950);
    uint32_t p6 = sof_vol_gain(35, -64, 200, 1);    // +6 dB ~ 1.995
    CHECK(p6 > 130000 && p6 < 131000);
}

static void test_speaker_pipeline(const sof_tplg *t) {
    Recorder rec;
    sof_pipe p;
    CHECK(sof_pipe_setup_pcm(&p, t, 0, SOF_IPC_STREAM_PLAYBACK, 2, rec_send, &rec) == 0);
    CHECK(p.complete == 1);
    CHECK(p.pipeline_id == 1);
    CHECK(p.dai_type == SOF_DAI_INTEL_SSP && p.dai_index == 1);

    // PIPE_NEW, host, PGA, BUF, BUF, DAI, DAI_CONFIG, 4x CONNECT, PIPE_COMPLETE
    CHECK(rec.msgs.size() == 12);
    if (rec.msgs.size() != 12)
        return;
    const uint32_t T = SOF_IPC_GLB_TPLG_MSG;
    const uint32_t expect[12] = {
        T | SOF_IPC_TPLG_PIPE_NEW,     T | SOF_IPC_TPLG_COMP_NEW,     T | SOF_IPC_TPLG_COMP_NEW,
        T | SOF_IPC_TPLG_BUFFER_NEW,   T | SOF_IPC_TPLG_BUFFER_NEW,   T | SOF_IPC_TPLG_COMP_NEW,
        SOF_IPC_GLB_DAI_MSG | SOF_IPC_DAI_CONFIG,
        T | SOF_IPC_TPLG_COMP_CONNECT, T | SOF_IPC_TPLG_COMP_CONNECT, T | SOF_IPC_TPLG_COMP_CONNECT,
        T | SOF_IPC_TPLG_COMP_CONNECT, T | SOF_IPC_TPLG_PIPE_COMPLETE};
    for (int i = 0; i < 12; i++) {
        CHECK(cmd_of(rec.msgs[i]) == expect[i]);
        CHECK(as<sof_ipc_cmd_hdr>(rec.msgs[i]).size == rec.msgs[i].size());
    }

    const sof_tplg_widget *w_host = sof_tplg_find_widget(t, "PCM0P");
    const sof_tplg_widget *w_pga = sof_tplg_find_widget(t, "PGA1.0");
    const sof_tplg_widget *w_b0 = sof_tplg_find_widget(t, "BUF1.0");
    const sof_tplg_widget *w_b1 = sof_tplg_find_widget(t, "BUF1.1");
    const sof_tplg_widget *w_dai = sof_tplg_find_widget(t, "SSP1.OUT");
    const sof_tplg_widget *w_sched = sof_tplg_find_widget(t, "PIPELINE.1.SSP1.OUT");

    auto pn = as<sof_ipc_pipe_new>(rec.msgs[0]);
    CHECK(pn.pipeline_id == 1 && pn.comp_id == w_sched->comp_id);
    CHECK(pn.sched_id == w_dai->comp_id);  // scheduled by the DAI
    CHECK(pn.period == 1000 && pn.priority == 0 && pn.period_mips == 5000);
    CHECK(pn.core == 0 && pn.frames_per_sched == 0 && pn.time_domain == 1);

    auto host = as<sof_ipc_comp_host>(rec.msgs[1]);
    CHECK(rec.msgs[1].size() == sizeof(host) + SOF_UUID_SIZE);
    CHECK(host.comp.id == w_host->comp_id && host.comp.type == SOF_COMP_HOST);
    CHECK(host.comp.pipeline_id == 1 && host.comp.ext_data_length == SOF_UUID_SIZE);
    CHECK(host.config.hdr.size == sizeof(sof_ipc_comp_config));
    CHECK(host.config.periods_sink == 2 && host.config.periods_source == 0);
    CHECK(host.config.frame_fmt == SOF_IPC_FRAME_S16_LE);
    CHECK(host.direction == SOF_IPC_STREAM_PLAYBACK);
    CHECK(p.host_comp_id == w_host->comp_id);

    auto vol = as<sof_ipc_comp_volume>(rec.msgs[2]);
    CHECK(vol.comp.type == SOF_COMP_VOLUME && vol.comp.id == w_pga->comp_id);
    CHECK(vol.config.frame_fmt == SOF_IPC_FRAME_S32_LE);
    CHECK(vol.config.periods_sink == 2 && vol.config.periods_source == 2);
    CHECK(vol.channels == 2 && vol.min_value == 0 && vol.max_value == 65536);
    CHECK(vol.ramp == 2 && vol.initial_ramp == 20);
    CHECK(p.pga_comp_id == w_pga->comp_id);

    auto b0 = as<sof_ipc_buffer>(rec.msgs[3]);
    CHECK(rec.msgs[3].size() == sizeof(b0));  // no UUID on buffers
    CHECK(b0.comp.id == w_b0->comp_id && b0.comp.type == SOF_COMP_BUFFER);
    CHECK(b0.size == 768 && b0.caps == 113 && b0.comp.ext_data_length == 0);

    auto dai = as<sof_ipc_comp_dai>(rec.msgs[5]);
    CHECK(dai.comp.type == SOF_COMP_DAI && dai.comp.id == w_dai->comp_id);
    CHECK(dai.type == SOF_DAI_INTEL_SSP && dai.dai_index == 1 && dai.direction == 0);
    CHECK(dai.config.frame_fmt == SOF_IPC_FRAME_S16_LE);
    CHECK(dai.config.periods_sink == 0 && dai.config.periods_source == 2);

    auto dc = as<sof_ipc_dai_config>(rec.msgs[6]);
    CHECK(rec.msgs[6].size() == SOF_IPC_DAI_CONFIG_SIZE);
    CHECK(dc.type == SOF_DAI_INTEL_SSP && dc.dai_index == 1);
    // I2S, normal clocks, codec (MAX98357A) is consumer of both clocks
    CHECK(dc.format == (SOF_DAI_FMT_I2S | SOF_DAI_FMT_NB_NF | SOF_DAI_FMT_CBC_CFC));
    CHECK(dc.flags == SOF_DAI_CONFIG_FLAGS_HW_PARAMS);
    CHECK(dc.ssp.mclk_rate == 19200000 && dc.ssp.bclk_rate == 1536000 && dc.ssp.fsync_rate == 48000);
    CHECK(dc.ssp.tdm_slots == 2 && dc.ssp.tdm_slot_width == 16 && dc.ssp.sample_valid_bits == 16);
    CHECK(dc.ssp.tx_slots == 3 && dc.ssp.rx_slots == 3);
    CHECK(dc.ssp.mclk_id == 1 && dc.ssp.mclk_direction == 1);
    CHECK(dc.ssp.quirks == 0 && dc.ssp.clks_control == 0);

    // routes: PCM0P->BUF1.0, BUF1.0->PGA1.0, PGA1.0->BUF1.1, BUF1.1->SSP1.OUT
    uint32_t want[4][2] = {{w_host->comp_id, w_b0->comp_id}, {w_b0->comp_id, w_pga->comp_id},
                           {w_pga->comp_id, w_b1->comp_id}, {w_b1->comp_id, w_dai->comp_id}};
    for (int i = 0; i < 4; i++) {
        auto c = as<sof_ipc_pipe_comp_connect>(rec.msgs[7 + i]);
        CHECK(c.source_id == want[i][0] && c.sink_id == want[i][1]);
    }
    CHECK(as<sof_ipc_pipe_ready>(rec.msgs[11]).comp_id == w_sched->comp_id);

    // free: components/buffers in reverse, then the pipeline
    rec.msgs.clear();
    CHECK(sof_pipe_free(&p, rec_send, &rec) == 0);
    CHECK(rec.msgs.size() == 6);
    if (rec.msgs.size() == 6) {
        CHECK(cmd_of(rec.msgs[0]) == (T | SOF_IPC_TPLG_COMP_FREE));
        CHECK(as<sof_ipc_free>(rec.msgs[0]).id == w_dai->comp_id);
        CHECK(cmd_of(rec.msgs[1]) == (T | SOF_IPC_TPLG_BUFFER_FREE));
        CHECK(cmd_of(rec.msgs[5]) == (T | SOF_IPC_TPLG_PIPE_FREE));
        CHECK(as<sof_ipc_free>(rec.msgs[5]).id == w_sched->comp_id);
    }
    rec.msgs.clear();
    CHECK(sof_pipe_free(&p, rec_send, &rec) == 0);  // idempotent
    CHECK(rec.msgs.empty());
}

static void test_headset_pipelines(const sof_tplg *t) {
    Recorder rec;
    sof_pipe p;
    CHECK(sof_pipe_setup_pcm(&p, t, 1, SOF_IPC_STREAM_PLAYBACK, 2, rec_send, &rec) == 0);
    CHECK(p.pipeline_id == 2 && p.dai_index == 2);
    CHECK(p.dai_config.ssp.bclk_rate == 1920000 && p.dai_config.ssp.tdm_slot_width == 20);

    sof_pipe c;
    rec.msgs.clear();
    CHECK(sof_pipe_setup_pcm(&c, t, 1, SOF_IPC_STREAM_CAPTURE, 2, rec_send, &rec) == 0);
    CHECK(c.pipeline_id == 3 && c.dai_index == 2);
    auto host = as<sof_ipc_comp_host>(rec.msgs[1]);
    CHECK(host.direction == SOF_IPC_STREAM_CAPTURE);
}

static void test_dmic_pipeline(const sof_tplg *t) {
    Recorder rec;
    sof_pipe p;
    CHECK(sof_pipe_setup_pcm(&p, t, 99, SOF_IPC_STREAM_CAPTURE, 2, rec_send, &rec) == 0);
    CHECK(p.pipeline_id == 4 && p.dai_type == SOF_DAI_INTEL_DMIC && p.dai_index == 0);
    const sof_ipc_dai_config *cfg = nullptr;
    for (auto &m : rec.msgs)
        if (cmd_of(m) == (SOF_IPC_GLB_DAI_MSG | SOF_IPC_DAI_CONFIG))
            cfg = reinterpret_cast<const sof_ipc_dai_config *>(m.data());
    CHECK(cfg != nullptr);
    if (cfg) {
        CHECK(cfg->hdr.size == SOF_IPC_DAI_CONFIG_SIZE);
        CHECK(cfg->type == SOF_DAI_INTEL_DMIC && cfg->dai_index == 0);
        const sof_ipc_dai_dmic_params &d = cfg->dmic;
        CHECK(d.driver_ipc_version == 1);
        CHECK(d.pdmclk_min == 2400000 && d.pdmclk_max == 4800000);
        CHECK(d.duty_min == 40 && d.duty_max == 60);
        CHECK(d.fifo_fs == 48000 && d.fifo_bits == 32);
        CHECK(d.num_pdm_active == 2 && d.unmute_ramp_time == 400);
        CHECK(d.pdm[0].id == 0 && d.pdm[0].enable_mic_a == 1 && d.pdm[0].enable_mic_b == 1);
        CHECK(d.pdm[1].id == 1 && d.pdm[1].enable_mic_a == 1 && d.pdm[1].enable_mic_b == 1);
        CHECK(d.pdm[2].id == 0 && d.pdm[2].enable_mic_a == 0);
    }
    CHECK(p.complete);
    CHECK(p.dai_channels == 4);

    // board policy: just the first controller -> 2 mics
    sof_pipe_opts o{};
    o.dmic_max_pdm = 1;
    rec.msgs.clear();
    sof_pipe q;
    CHECK(sof_pipe_setup_pcm_ex(&q, t, 99, SOF_IPC_STREAM_CAPTURE, 2, &o, rec_send, &rec) == 0);
    CHECK(q.dai_channels == 2 && q.dai_config.dmic.num_pdm_active == 1);
    CHECK(q.dai_config.dmic.pdm[0].id == 0 && q.dai_config.dmic.pdm[1].enable_mic_a == 0);
    o.dmic_first_pdm = 1;
    CHECK(sof_pipe_setup_pcm_ex(&q, t, 99, SOF_IPC_STREAM_CAPTURE, 2, &o, rec_send, &rec) == 0);
    CHECK(q.dai_channels == 2 && q.dai_config.dmic.pdm[0].id == 1);
    o.dmic_first_pdm = 2;
    CHECK(sof_pipe_setup_pcm_ex(&q, t, 99, SOF_IPC_STREAM_CAPTURE, 2, &o, rec_send, &rec) == SOF_ERR_INVAL);
}

static void test_errors(const sof_tplg *t) {
    Recorder rec;
    sof_pipe p;
    // no such PCM / direction
    CHECK(sof_pipe_setup_pcm(&p, t, 42, SOF_IPC_STREAM_PLAYBACK, 2, rec_send, &rec) == SOF_ERR_NODEV);
    CHECK(sof_pipe_setup_pcm(&p, t, 0, SOF_IPC_STREAM_CAPTURE, 2, rec_send, &rec) == SOF_ERR_NODEV);
    CHECK(rec.msgs.empty());

    // HDMI (HDA link) config isn't implemented: must unwind cleanly
    CHECK(sof_pipe_setup_pcm(&p, t, 5, SOF_IPC_STREAM_PLAYBACK, 2, rec_send, &rec) == SOF_ERR_INVAL);
    CHECK(p.num_created == 0 && !p.pipeline_created);
    CHECK(std::strcmp(p.failed_name, "HDA3.OUT") == 0);

    // firmware rejects the DAI_CONFIG (7th message): DAI, BUFx2, PGA, host freed + pipe
    rec.msgs.clear();
    rec.fail_at = 6;
    CHECK(sof_pipe_setup_pcm(&p, t, 0, SOF_IPC_STREAM_PLAYBACK, 2, rec_send, &rec) == -22);
    CHECK(p.failed_cmd == (SOF_IPC_GLB_DAI_MSG | SOF_IPC_DAI_CONFIG));
    CHECK(std::strcmp(p.failed_name, "SSP1-Codec") == 0);
    CHECK(rec.msgs.size() == 7 + 5 + 1);
    CHECK(cmd_of(rec.msgs.back()) == (SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_PIPE_FREE));
}

static void test_truncated(const std::vector<uint8_t> &file) {
    // every prefix and a few corruptions must be rejected or parsed, never crash
    auto t = std::make_unique<sof_tplg>();
    int ok = 0;
    for (size_t n = 0; n < file.size(); n += 7) {
        std::vector<uint8_t> cut(file.begin(), file.begin() + (long)n);
        if (sof_tplg_parse(t.get(), cut.data(), (uint32_t)cut.size()) == 0)
            ok++;
    }
    CHECK(ok > 0);  // block boundaries parse
    std::vector<uint8_t> bad = file;
    for (size_t off = 0; off + 4 <= bad.size(); off += 97) {
        uint32_t saved;
        std::memcpy(&saved, &bad[off], 4);
        uint32_t junk = 0xfffffff0u;
        std::memcpy(&bad[off], &junk, 4);
        if (sof_tplg_parse(t.get(), bad.data(), (uint32_t)bad.size()) == 0) {
            Recorder rec;
            sof_pipe p;
            sof_pipe_setup_pcm(&p, t.get(), 0, SOF_IPC_STREAM_PLAYBACK, 2, rec_send, &rec);
        }
        std::memcpy(&bad[off], &saved, 4);
    }
    CHECK(sof_tplg_parse(t.get(), nullptr, 0) == SOF_ERR_INVAL);
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "firmware/intel/sof-tplg/sof-glk-da7219.tplg";
    auto file = read_file(path);
    CHECK(!file.empty());
    if (file.empty()) {
        std::printf("test_tplg: cannot read %s\n", path);
        return 1;
    }
    auto t = std::make_unique<sof_tplg>();
    CHECK(sof_tplg_parse(t.get(), file.data(), (uint32_t)file.size()) == 0);

    test_parse(t.get());
    test_vol_gain();
    test_speaker_pipeline(t.get());
    test_headset_pipelines(t.get());
    test_dmic_pipeline(t.get());
    test_errors(t.get());
    test_truncated(file);

    if (g_failures) {
        std::printf("test_tplg: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("test_tplg: all passed\n");
    return 0;
}
