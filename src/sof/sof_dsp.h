// SPDX-License-Identifier: BSD-3-Clause
//
// Portable SOF DSP core for Intel cAVS 1.5 (Gemini Lake / Apollo Lake).
//
// The core owns the boot sequence and IPC3 transport. Everything that is
// OS-specific (MMIO, DMA, delays, logging) goes through sof_hal, so the same
// code runs inside the Windows kernel driver and in Linux unit tests against
// a simulated DSP.

#pragma once

#include "sof_types.h"
#include "sof_ipc3.h"

#ifdef __cplusplus
extern "C" {
#endif

struct sof_hal {
    void *ctx;

    // MMIO on the ADSP BAR (BAR4). Offsets are byte offsets.
    uint32_t (*read32)(void *ctx, uint32_t offset);
    void (*write32)(void *ctx, uint32_t offset, uint32_t value);

    // Sleep (PASSIVE_LEVEL on Windows). Must be >= the requested time.
    void (*delay_us)(void *ctx, uint32_t us);

    // One already-formatted log line, no trailing newline.
    void (*log)(void *ctx, const char *line);

    // Code loader DMA: allocate a host DMA buffer, copy `size` bytes of
    // firmware into it, claim a host output stream and program it with the
    // code-loader format. Returns SOF_OK and the HDA stream tag (1-based).
    int (*cl_prepare)(void *ctx, const void *fw, uint32_t size, uint32_t *stream_tag);
    // Start (1) / stop (0) the code loader stream.
    int (*cl_trigger)(void *ctx, int start);
    // Release the code loader stream and buffer. Safe to call twice.
    void (*cl_cleanup)(void *ctx);
};

struct sof_mailbox {
    uint32_t offset;
    uint32_t size;
};

enum sof_boot_stage {
    SOF_STAGE_NONE = 0,
    SOF_STAGE_MANIFEST,
    SOF_STAGE_CL_PREPARE,
    SOF_STAGE_CORE_POWER,
    SOF_STAGE_CORE_RUN,
    SOF_STAGE_ROM_IPC_DONE,
    SOF_STAGE_ROM_INIT_DONE,
    SOF_STAGE_FW_ENTERED,
    SOF_STAGE_FW_READY,
    SOF_STAGE_BOOTED,
};

struct sof_dsp {
    struct sof_hal hal;

    enum sof_boot_stage stage;     // furthest stage reached
    uint32_t last_rom_status;      // last FSR read
    uint32_t last_rom_error;
    uint32_t boot_attempts;
    int last_error;

    struct sof_ipc_fw_ready fw_ready;
    struct sof_mailbox dsp_box;    // DSP -> host ("upbox"/inbox)
    struct sof_mailbox host_box;   // host -> DSP ("downbox"/outbox)
    struct sof_mailbox stream_box;
    struct sof_mailbox debug_box;
    uint32_t exception_offset;
    int booted;

    // memory windows described by the firmware image's extended manifest
    // (newer firmware no longer repeats them in the FW_READY mailbox)
    struct sof_ipc_window man_windows;
    int have_man_windows;
};

// Initialise the structure. Copies the HAL.
void sof_dsp_init(struct sof_dsp *dsp, const struct sof_hal *hal);

// Size of the extended manifest at the start of a .ri image (0 if none,
// negative on error). The DSP is loaded with the bytes after it.
int sof_fw_ext_manifest_size(const void *fw, uint32_t size);

// Parse the extended manifest elements we need (memory windows).
// Called by sof_dsp_boot; exposed for tests.
int sof_fw_parse_ext_manifest(struct sof_dsp *dsp, const void *fw, uint32_t size);

// Full cold boot: ROM init, code-loader DMA, wait for FW_READY.
// Runs at PASSIVE level. Interrupts are not needed (everything is polled).
int sof_dsp_boot(struct sof_dsp *dsp, const void *fw, uint32_t size);

// Power down all cores (used on failure, stop and D3).
void sof_dsp_power_down(struct sof_dsp *dsp);

// Synchronous IPC3 transaction (polled). `msg` starts with sof_ipc_cmd_hdr.
// `reply` receives up to reply_size bytes; returns the DSP's error code or
// a SOF_ERR_* value.
int sof_ipc3_tx(struct sof_dsp *dsp, const void *msg, uint32_t msg_size,
                void *reply, uint32_t reply_size, uint32_t timeout_us);

// Handle a pending DSP-initiated message (polled). Returns 1 if one was
// handled, 0 if none was pending, negative on error.
int sof_ipc3_poll_rx(struct sof_dsp *dsp);

// Mailbox helpers (BAR4-relative offsets, 32-bit accesses).
void sof_mailbox_read(struct sof_dsp *dsp, uint32_t offset, void *dst, uint32_t bytes);
void sof_mailbox_write(struct sof_dsp *dsp, uint32_t offset, const void *src, uint32_t bytes);

// Human readable name of a stage (for logs / registry).
const char *sof_stage_name(enum sof_boot_stage stage);

// Minimal printf-style formatter used for logs (no CRT dependency).
// Supports %s %d %u %x %X with optional zero-pad width (e.g. %08x), and %%.
int sof_format(char *out, uint32_t out_size, const char *fmt, ...);

#ifdef __cplusplus
}
#endif
