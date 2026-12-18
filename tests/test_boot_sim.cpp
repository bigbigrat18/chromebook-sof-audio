// SPDX-License-Identifier: BSD-3-Clause
//
// Runs the portable SOF boot + IPC code against a simulated cAVS 1.5 DSP.
// The simulator models just enough of the ROM / firmware handshake to check
// that the driver performs the steps in the right order with the right
// register values.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../src/sof/sof_dsp.h"
#include "../src/sof/sof_pipe.h"
#include "../src/sof/sof_hw_cavs15.h"

static int g_failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                           \
        }                                                                           \
    } while (0)

struct SimDsp {
    std::vector<uint8_t> bar = std::vector<uint8_t>(0xE0000, 0);
    uint32_t rom_tag = 0;
    bool rom_pending = false;
    bool rom_done = false;
    bool cl_prepared = false;
    bool cl_running = false;
    std::vector<uint8_t> cl_payload;
    uint32_t cl_tag = 3;
    int ipc_tx_count = 0;
    std::vector<std::vector<uint8_t>> tx_msgs; // every host -> FW message
    int fail_tx_at = -1;                       // reply with an error to this message
    bool fail_rom = false;       // ROM never acknowledges
    bool bad_abi = false;        // FW reports an incompatible ABI
    bool mailbox_windows = true; // FW repeats its windows after FW_READY (older FW)
    std::vector<std::string> log;

    uint32_t r(uint32_t off) const {
        uint32_t v;
        std::memcpy(&v, &bar[off], 4);
        return v;
    }
    void w(uint32_t off, uint32_t v) { std::memcpy(&bar[off], &v, 4); }

    void stage_fw_ready() {
        sof_ipc_fw_ready fr{};
        fr.hdr.size = sizeof(fr);
        fr.hdr.cmd = SOF_IPC_FW_READY;
        fr.version.major = 2;
        fr.version.minor = 14;
        fr.version.micro = 0;
        fr.version.build = 1;
        std::memcpy(fr.version.tag, "glksim", 6);
        fr.version.abi_version = ((bad_abi ? 4u : 3u) << 24) | (23u << 12) | 1u;
        std::memcpy(&bar[CAVS_MBOX_UPLINK_OFFSET], &fr, sizeof(fr));

        if (!mailbox_windows) {
            // like SOF 2.2 on fleex: nothing useful after fw_ready
            w(CAVS_MBOX_UPLINK_OFFSET + sizeof(fr) + 4, 0);
            w(CAVS_REG_HIPCT, r(CAVS_REG_HIPCT) | CAVS_HIPCT_BUSY);
            return;
        }
        // window descriptor right after fw_ready
        sof_ipc_window win{};
        win.num_windows = 3;
        uint32_t wsize = sizeof(sof_ipc_ext_data_hdr) + 4 + 3 * sizeof(sof_ipc_window_elem);
        win.ext_hdr.hdr.cmd = SOF_IPC_FW_READY;
        win.ext_hdr.hdr.size = wsize;
        win.ext_hdr.type = SOF_IPC_EXT_WINDOW;
        win.window[0] = {{sizeof(sof_ipc_window_elem)}, SOF_IPC_REGION_UPBOX, 0, 0, 0x1000, 0x1000};
        win.window[1] = {{sizeof(sof_ipc_window_elem)}, SOF_IPC_REGION_DOWNBOX, 1, 0, 0x1000, 0};
        win.window[2] = {{sizeof(sof_ipc_window_elem)}, SOF_IPC_REGION_STREAM, 2, 0, 0x1000, 0};
        std::memcpy(&bar[CAVS_MBOX_UPLINK_OFFSET + sizeof(fr)], &win, wsize);
        // terminator: next header is not FW_READY
        w(CAVS_MBOX_UPLINK_OFFSET + sizeof(fr) + wsize + 4, 0);

        w(CAVS_REG_HIPCT, r(CAVS_REG_HIPCT) | CAVS_HIPCT_BUSY);
    }

    void write32(uint32_t off, uint32_t v) {
        switch (off) {
        case CAVS_REG_ADSPCS: {
            // CPA follows SPA immediately
            uint32_t spa = (v >> 16) & 0xff;
            v = (v & ~(0xffu << 24)) | (spa << 24);
            w(off, v);
            break;
        }
        case CAVS_REG_HIPCI:
            if (!rom_done && (v & CAVS_ROM_IPC_CONTROL)) {
                rom_tag = ((v >> 9) & 0x1f) + 1;
                rom_pending = (v & CAVS_ROM_IPC_PURGE_FW) && (v & CAVS_HIPCI_BUSY);
                w(off, v);
            } else if (rom_done && (v & CAVS_HIPCI_BUSY)) {
                // host -> FW message: reply with success in the same box
                uint32_t hostbox = CAVS_SRAM_WINDOW_OFFSET(1);
                uint32_t msz = r(hostbox);
                if (msz > 0x2000)
                    msz = 0x2000;
                tx_msgs.emplace_back(&bar[hostbox], &bar[hostbox] + msz);
                sof_ipc_reply rep{};
                rep.hdr.size = sizeof(rep);
                rep.hdr.cmd = SOF_IPC_GLB_REPLY;
                rep.error = ipc_tx_count == fail_tx_at ? -22 : 0;
                ipc_tx_count++;
                std::memcpy(&bar[hostbox], &rep, sizeof(rep));
                w(CAVS_REG_HIPCIE, r(CAVS_REG_HIPCIE) | CAVS_HIPCIE_DONE);
                w(off, 0);
            } else {
                w(off, v);
            }
            break;
        case CAVS_REG_HIPCIE:
            // DONE is write-1-to-clear
            w(off, r(off) & ~(v & CAVS_HIPCIE_DONE));
            break;
        case CAVS_REG_HIPCT:
            w(off, r(off) & ~(v & CAVS_HIPCT_BUSY));
            break;
        default:
            w(off, v);
            break;
        }

        // ROM reacts once core 0 is powered, out of reset and running
        uint32_t cs = r(CAVS_REG_ADSPCS);
        bool core0_running = (cs & CAVS_ADSPCS_CPA(1)) && !(cs & CAVS_ADSPCS_CRST(1)) &&
                             !(cs & CAVS_ADSPCS_CSTALL(1));
        if (rom_pending && core0_running && !fail_rom) {
            rom_pending = false;
            w(CAVS_REG_HIPCIE, r(CAVS_REG_HIPCIE) | CAVS_HIPCIE_DONE);
            w(CAVS_REG_HIPCI, 0);
            w(CAVS_SRAM_REG_ROM_STATUS, CAVS_FSR_STATE_INIT_DONE);
        }
    }
};

static uint32_t hal_read32(void *ctx, uint32_t off) { return static_cast<SimDsp *>(ctx)->r(off); }
static void hal_write32(void *ctx, uint32_t off, uint32_t v) { static_cast<SimDsp *>(ctx)->write32(off, v); }
static void hal_delay(void *, uint32_t) {}
static void hal_log(void *ctx, const char *line) {
    static_cast<SimDsp *>(ctx)->log.emplace_back(line);
    if (std::getenv("SOF_TEST_VERBOSE"))
        std::printf("  [dsp] %s\n", line);
}
static int hal_cl_prepare(void *ctx, const void *fw, uint32_t size, uint32_t *tag) {
    auto *s = static_cast<SimDsp *>(ctx);
    s->cl_payload.assign((const uint8_t *)fw, (const uint8_t *)fw + size);
    s->cl_prepared = true;
    *tag = s->cl_tag;
    return 0;
}
static int hal_cl_trigger(void *ctx, int start) {
    auto *s = static_cast<SimDsp *>(ctx);
    if (start) {
        if (!s->cl_prepared || s->r(CAVS_SRAM_REG_ROM_STATUS) != CAVS_FSR_STATE_INIT_DONE ||
            s->rom_tag != s->cl_tag)
            return -1;
        s->cl_running = true;
        s->rom_done = true;
        s->w(CAVS_SRAM_REG_ROM_STATUS, CAVS_FSR_STATE_FW_ENTERED);
        s->stage_fw_ready();
    } else {
        s->cl_running = false;
    }
    return 0;
}
static void hal_cl_cleanup(void *ctx) { static_cast<SimDsp *>(ctx)->cl_prepared = false; }

static sof_hal make_hal(SimDsp *s) {
    sof_hal h{};
    h.ctx = s;
    h.read32 = hal_read32;
    h.write32 = hal_write32;
    h.delay_us = hal_delay;
    h.log = hal_log;
    h.cl_prepare = hal_cl_prepare;
    h.cl_trigger = hal_cl_trigger;
    h.cl_cleanup = hal_cl_cleanup;
    return h;
}

static std::vector<uint8_t> make_fake_fw() {
    std::vector<uint8_t> fw(0x300 + 4096, 0xAB);
    sof_ext_man_header h{SOF_EXT_MAN_MAGIC_NUMBER, 0x300, 16, 0x01000000};
    std::memcpy(fw.data(), &h, sizeof(h));
    // one empty config element filling the rest of the manifest
    std::memset(fw.data() + 16, 0, 0x300 - 16);
    sof_ext_man_elem_header e{SOF_EXT_MAN_ELEM_CONFIG_DATA, 0x300 - 16};
    std::memcpy(fw.data() + 16, &e, sizeof(e));
    return fw;
}

static void test_happy_path() {
    SimDsp sim;
    sof_hal hal = make_hal(&sim);
    sof_dsp dsp;
    sof_dsp_init(&dsp, &hal);
    auto fw = make_fake_fw();

    int ret = sof_dsp_boot(&dsp, fw.data(), (uint32_t)fw.size());
    CHECK(ret == 0);
    CHECK(dsp.booted == 1);
    CHECK(dsp.stage == SOF_STAGE_BOOTED);
    CHECK(sim.cl_payload.size() == 4096);          // manifest stripped
    CHECK(sim.cl_payload[0] == 0xAB);
    CHECK(sim.rom_tag == sim.cl_tag);               // ROM pointed at our stream
    CHECK(!sim.cl_prepared);                        // cleaned up
    CHECK(!sim.cl_running);                         // DMA stopped
    CHECK(dsp.fw_ready.version.major == 2);
    CHECK(dsp.dsp_box.offset == CAVS_SRAM_WINDOW_OFFSET(0) + 0x1000);
    CHECK(dsp.host_box.offset == CAVS_SRAM_WINDOW_OFFSET(1));
    CHECK(dsp.stream_box.offset == CAVS_SRAM_WINDOW_OFFSET(2));
    CHECK((sim.r(CAVS_REG_HIPCT) & CAVS_HIPCT_BUSY) == 0);  // FW_READY acked
    // core 1 powered down, core 0 running
    uint32_t cs = sim.r(CAVS_REG_ADSPCS);
    CHECK((cs & CAVS_ADSPCS_CPA(1)) != 0);
    CHECK((cs & CAVS_ADSPCS_CPA(2)) == 0);
    // all SSPs set to consumer mode
    for (uint32_t i = 0; i < CAVS_SSP_COUNT; i++)
        CHECK((sim.r(CAVS_SSP_BASE_OFFSET + i * CAVS_SSP_DEV_MEM_SIZE + CAVS_SSP_SSC1_OFFSET) &
               CAVS_SSP_SET_CBP_CFP) == CAVS_SSP_SET_CBP_CFP);

    // IPC round trip after boot
    sof_ipc_cmd_hdr msg{sizeof(sof_ipc_cmd_hdr), SOF_IPC_GLB_PM_MSG};
    sof_ipc_reply rep{};
    ret = sof_ipc3_tx(&dsp, &msg, sizeof(msg), &rep, sizeof(rep), 10000);
    CHECK(ret == 0);
    CHECK(sim.ipc_tx_count == 1);
    CHECK(rep.hdr.cmd == SOF_IPC_GLB_REPLY);
    CHECK((sim.r(CAVS_REG_HIPCIE) & CAVS_HIPCIE_DONE) == 0);

    sof_dsp_power_down(&dsp);
    CHECK((sim.r(CAVS_REG_ADSPCS) & CAVS_ADSPCS_CPA(3)) == 0);
}

static void test_rom_never_answers() {
    SimDsp sim;
    sim.fail_rom = true;
    sof_hal hal = make_hal(&sim);
    sof_dsp dsp;
    sof_dsp_init(&dsp, &hal);
    auto fw = make_fake_fw();
    int ret = sof_dsp_boot(&dsp, fw.data(), (uint32_t)fw.size());
    CHECK(ret == SOF_ERR_TIMEOUT);
    CHECK(dsp.boot_attempts == CAVS_FW_BOOT_ATTEMPTS);
    CHECK(dsp.stage == SOF_STAGE_CORE_RUN);
    CHECK(!dsp.booted);
    CHECK(!sim.cl_prepared);
    CHECK((sim.r(CAVS_REG_ADSPCS) & CAVS_ADSPCS_CPA(3)) == 0);  // powered off again
}

static void test_bad_abi() {
    SimDsp sim;
    sim.bad_abi = true;
    sof_hal hal = make_hal(&sim);
    sof_dsp dsp;
    sof_dsp_init(&dsp, &hal);
    auto fw = make_fake_fw();
    int ret = sof_dsp_boot(&dsp, fw.data(), (uint32_t)fw.size());
    CHECK(ret == SOF_ERR_PROTO);
    CHECK(!dsp.booted);
}

static void test_real_firmware_manifest(const char *path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        std::printf("  (skipping real firmware check, %s not found)\n", path);
        return;
    }
    std::vector<uint8_t> fw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    int man = sof_fw_ext_manifest_size(fw.data(), (uint32_t)fw.size());
    std::printf("  %s: %zu bytes, ext manifest %d bytes\n", path, fw.size(), man);
    CHECK(man > 0);
    CHECK((size_t)man < fw.size());

    // and the whole boot against the simulator with the real image, with the
    // firmware behaving like the one on the real Chromebook: no windows in
    // the FW_READY mailbox, so they must come from the image's manifest
    SimDsp sim;
    sim.mailbox_windows = false;
    sof_hal hal = make_hal(&sim);
    sof_dsp dsp;
    sof_dsp_init(&dsp, &hal);
    CHECK(sof_dsp_boot(&dsp, fw.data(), (uint32_t)fw.size()) == 0);
    CHECK(sim.cl_payload.size() == fw.size() - (size_t)man);
    CHECK(dsp.have_man_windows == 1);
    CHECK(dsp.man_windows.num_windows == 7);
    CHECK(dsp.dsp_box.offset == 0x81000 && dsp.dsp_box.size == 0x1000);
    CHECK(dsp.host_box.offset == 0xa0000 && dsp.host_box.size == 0x2000);
    CHECK(dsp.stream_box.offset == 0xc1000 && dsp.stream_box.size == 0x1000);
    CHECK(dsp.debug_box.offset == 0xc0000);
    CHECK(dsp.exception_offset == 0xc0800);

    // IPC works with the manifest mailboxes
    sof_ipc_cmd_hdr msg{sizeof(sof_ipc_cmd_hdr), SOF_IPC_GLB_PM_MSG};
    sof_ipc_reply rep{};
    CHECK(sof_ipc3_tx(&dsp, &msg, sizeof(msg), &rep, sizeof(rep), 10000) == 0);
    CHECK(rep.hdr.cmd == SOF_IPC_GLB_REPLY);
}

static void test_no_windows_anywhere() {
    // fake image without a window element and FW without mailbox windows:
    // must fail cleanly with SOF_ERR_PROTO (what milestone 1 hit on hardware)
    SimDsp sim;
    sim.mailbox_windows = false;
    sof_hal hal = make_hal(&sim);
    sof_dsp dsp;
    sof_dsp_init(&dsp, &hal);
    auto fw = make_fake_fw();
    CHECK(sof_dsp_boot(&dsp, fw.data(), (uint32_t)fw.size()) == SOF_ERR_PROTO);
    CHECK(dsp.stage == SOF_STAGE_FW_ENTERED);
}

static void test_bad_manifest() {
    SimDsp sim;
    sof_hal hal = make_hal(&sim);
    sof_dsp dsp;
    sof_dsp_init(&dsp, &hal);
    auto fw = make_fake_fw();
    sof_ext_man_elem_header e{SOF_EXT_MAN_ELEM_CONFIG_DATA, 0xFFFF};  // overruns
    std::memcpy(fw.data() + 16, &e, sizeof(e));
    CHECK(sof_dsp_boot(&dsp, fw.data(), (uint32_t)fw.size()) == SOF_ERR_INVAL);
    CHECK(!sim.cl_prepared);
}

static void test_format() {
    char buf[64];
    sof_format(buf, sizeof(buf), "a %s %u %d %x %08X %%", "b", 42u, -7, 0xbeefu, 0xabcu);
    CHECK(std::strcmp(buf, "a b 42 -7 beef 00000ABC %") == 0);
    sof_format(buf, 8, "%s", "truncate me please");
    CHECK(std::strcmp(buf, "truncat") == 0);
}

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

static int dsp_send(void *ctx, const void *msg, uint32_t size) {
    return sof_ipc3_tx(static_cast<sof_dsp *>(ctx), msg, size, nullptr, 0, 10000);
}

// Boot the sim with the real firmware, then build the speaker pipeline from
// the real topology over the real IPC path.
static void test_speaker_pipeline_e2e(const char *fw_path, const char *tplg_path) {
    auto fw = read_file(fw_path);
    auto tp = read_file(tplg_path);
    CHECK(!fw.empty() && !tp.empty());
    if (fw.empty() || tp.empty())
        return;
    SimDsp sim;
    sim.mailbox_windows = false;
    sof_hal hal = make_hal(&sim);
    sof_dsp dsp;
    sof_dsp_init(&dsp, &hal);
    CHECK(sof_dsp_boot(&dsp, fw.data(), (uint32_t)fw.size()) == 0);

    auto *t = new sof_tplg;
    CHECK(sof_tplg_parse(t, tp.data(), (uint32_t)tp.size()) == 0);
    sof_pipe pipe;
    sim.tx_msgs.clear();
    CHECK(sof_pipe_setup_pcm(&pipe, t, 0, SOF_IPC_STREAM_PLAYBACK, 2, dsp_send, &dsp) == 0);
    CHECK(pipe.complete == 1);
    CHECK(sim.tx_msgs.size() == 12);
    if (sim.tx_msgs.size() == 12) {
        auto cmd = [&](size_t i) { uint32_t c; std::memcpy(&c, sim.tx_msgs[i].data() + 4, 4); return c; };
        CHECK(cmd(0) == (SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_PIPE_NEW));
        CHECK(cmd(1) == (SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_COMP_NEW));   // PCM0P
        CHECK(sim.tx_msgs[1].size() == sizeof(sof_ipc_comp_host) + 16);    // + UUID
        CHECK(cmd(5) == (SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_COMP_NEW));   // SSP1.OUT
        CHECK(cmd(6) == (SOF_IPC_GLB_DAI_MSG | SOF_IPC_DAI_CONFIG));
        CHECK(sim.tx_msgs[6].size() == SOF_IPC_DAI_CONFIG_SIZE);
        CHECK(cmd(11) == (SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_PIPE_COMPLETE));
    }

    // tear down: 5 frees + pipe free
    sim.tx_msgs.clear();
    CHECK(sof_pipe_free(&pipe, dsp_send, &dsp) == 0);
    CHECK(sim.tx_msgs.size() == 6);

    // a firmware error mid-way unwinds what was created
    sim.tx_msgs.clear();
    sim.fail_tx_at = sim.ipc_tx_count + 3; // the second COMP_NEW-ish message
    CHECK(sof_pipe_setup_pcm(&pipe, t, 0, SOF_IPC_STREAM_PLAYBACK, 2, dsp_send, &dsp) == -22);
    CHECK(pipe.complete == 0 && pipe.num_created == 0 && pipe.pipeline_created == 0);
    CHECK(sim.tx_msgs.size() == 4 + 2 + 1); // 4 sent (last failed), 2 frees, pipe free
    sim.fail_tx_at = -1;
    delete t;
}

int main(int argc, char **argv) {
    test_format();
    test_happy_path();
    test_rom_never_answers();
    test_bad_abi();
    test_no_windows_anywhere();
    test_bad_manifest();
    const char *fw = argc > 1 ? argv[1] : "firmware/intel/sof/community/sof-glk.ri";
    const char *tplg = argc > 2 ? argv[2] : "firmware/intel/sof-tplg/sof-glk-da7219.tplg";
    test_real_firmware_manifest(fw);
    test_speaker_pipeline_e2e(fw, tplg);
    if (g_failures) {
        std::printf("test_boot_sim: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("test_boot_sim: all passed\n");
    return 0;
}
