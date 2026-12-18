// SPDX-License-Identifier: BSD-3-Clause
//
// Portable SOF DSP core for Intel cAVS 1.5 (Gemini Lake / Apollo Lake).
//
// The boot sequence is a port of the Linux kernel's
// sound/soc/sof/intel/hda-loader.c, hda-dsp.c and hda-ipc.c and of
// sound/soc/sof/ipc3.c, all dual licensed (GPL-2.0-only OR BSD-3-Clause)
// and used here under BSD-3-Clause. Copyright(c) 2018 Intel Corporation.

#include <stdarg.h>

#include "sof_dsp.h"
#include "sof_hw_cavs15.h"

// ---------------------------------------------------------------------------
// Tiny formatter (no CRT dependency in the kernel)
// ---------------------------------------------------------------------------

static void fmt_put(char *out, uint32_t size, uint32_t *pos, char c)
{
    if (*pos + 1 < size)
        out[*pos] = c;
    (*pos)++;
}

static void fmt_num(char *out, uint32_t size, uint32_t *pos, uint64_t v, unsigned base,
                    int upper, int width, char pad, int negative)
{
    char buf[24];
    int n = 0;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do {
        buf[n++] = digits[v % base];
        v /= base;
    } while (v && n < (int)sizeof(buf));
    if (negative)
        buf[n++] = '-';
    while (n < width) {
        fmt_put(out, size, pos, pad);
        width--;
    }
    while (n)
        fmt_put(out, size, pos, buf[--n]);
}

static int sof_vformat_impl(char *out, uint32_t size, const char *fmt, va_list ap)
{
    uint32_t pos = 0;
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') {
            fmt_put(out, size, &pos, *p);
            continue;
        }
        p++;
        char pad = ' ';
        int width = 0;
        if (*p == '0') {
            pad = '0';
            p++;
        }
        while (*p >= '0' && *p <= '9') {
            width = width * 10 + (*p - '0');
            p++;
        }
        switch (*p) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s)
                s = "(null)";
            while (*s)
                fmt_put(out, size, &pos, *s++);
            break;
        }
        case 'd': {
            int32_t v = va_arg(ap, int32_t);
            if (v < 0)
                fmt_num(out, size, &pos, (uint64_t)(-(int64_t)v), 10, 0, width, pad, 1);
            else
                fmt_num(out, size, &pos, (uint64_t)v, 10, 0, width, pad, 0);
            break;
        }
        case 'u':
            fmt_num(out, size, &pos, va_arg(ap, uint32_t), 10, 0, width, pad, 0);
            break;
        case 'x':
        case 'X':
            fmt_num(out, size, &pos, va_arg(ap, uint32_t), 16, *p == 'X', width, pad, 0);
            break;
        case '%':
            fmt_put(out, size, &pos, '%');
            break;
        case '\0':
            p--;
            break;
        default:
            fmt_put(out, size, &pos, '?');
            break;
        }
    }
    if (size)
        out[pos < size ? pos : size - 1] = '\0';
    return (int)pos;
}

extern "C" int sof_format(char *out, uint32_t out_size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = sof_vformat_impl(out, out_size, fmt, ap);
    va_end(ap);
    return n;
}

static void sof_log(struct sof_dsp *dsp, const char *fmt, ...)
{
    if (!dsp->hal.log)
        return;
    char line[192];
    va_list ap;
    va_start(ap, fmt);
    sof_vformat_impl(line, sizeof(line), fmt, ap);
    va_end(ap);
    dsp->hal.log(dsp->hal.ctx, line);
}

// ---------------------------------------------------------------------------
// MMIO helpers
// ---------------------------------------------------------------------------

static inline uint32_t rd(struct sof_dsp *dsp, uint32_t off)
{
    return dsp->hal.read32(dsp->hal.ctx, off);
}

static inline void wr(struct sof_dsp *dsp, uint32_t off, uint32_t v)
{
    dsp->hal.write32(dsp->hal.ctx, off, v);
}

static inline void update_bits(struct sof_dsp *dsp, uint32_t off, uint32_t mask, uint32_t value)
{
    uint32_t old = rd(dsp, off);
    uint32_t nv = (old & ~mask) | (value & mask);
    if (nv != old)
        wr(dsp, off, nv);
}

// Linux "update_bits_forced": always write, needed for write-1-to-clear bits.
static inline void update_bits_forced(struct sof_dsp *dsp, uint32_t off, uint32_t mask, uint32_t value)
{
    uint32_t old = rd(dsp, off);
    wr(dsp, off, (old & ~mask) | (value & mask));
}

// Poll until (read(off) & mask) == want. Returns SOF_OK or SOF_ERR_TIMEOUT,
// and the last value read in *last if given.
static int poll_mask(struct sof_dsp *dsp, uint32_t off, uint32_t mask, uint32_t want,
                     uint32_t timeout_us, uint32_t *last)
{
    uint32_t waited = 0;
    for (;;) {
        uint32_t v = rd(dsp, off);
        if (last)
            *last = v;
        if ((v & mask) == want)
            return SOF_OK;
        if (waited >= timeout_us)
            return SOF_ERR_TIMEOUT;
        dsp->hal.delay_us(dsp->hal.ctx, CAVS_POLL_INTERVAL_US);
        waited += CAVS_POLL_INTERVAL_US;
    }
}

static int poll_rom_state(struct sof_dsp *dsp, uint32_t state, uint32_t timeout_us)
{
    uint32_t waited = 0;
    for (;;) {
        uint32_t v = rd(dsp, CAVS_SRAM_REG_ROM_STATUS);
        dsp->last_rom_status = v;
        if (CAVS_FSR_STATE(v) == state)
            return SOF_OK;
        if (waited >= timeout_us)
            return SOF_ERR_TIMEOUT;
        dsp->hal.delay_us(dsp->hal.ctx, CAVS_POLL_INTERVAL_US);
        waited += CAVS_POLL_INTERVAL_US;
    }
}

extern "C" void sof_mailbox_read(struct sof_dsp *dsp, uint32_t offset, void *dst, uint32_t bytes)
{
    uint8_t *d = (uint8_t *)dst;
    uint32_t i = 0;
    for (; i + 4 <= bytes; i += 4) {
        uint32_t v = rd(dsp, offset + i);
        sof_memcpy(d + i, &v, 4);
    }
    if (i < bytes) {
        uint32_t v = rd(dsp, offset + i);
        sof_memcpy(d + i, &v, bytes - i);
    }
}

extern "C" void sof_mailbox_write(struct sof_dsp *dsp, uint32_t offset, const void *src, uint32_t bytes)
{
    const uint8_t *s = (const uint8_t *)src;
    uint32_t i = 0;
    for (; i + 4 <= bytes; i += 4) {
        uint32_t v;
        sof_memcpy(&v, s + i, 4);
        wr(dsp, offset + i, v);
    }
    if (i < bytes) {
        uint32_t v = 0;
        sof_memcpy(&v, s + i, bytes - i);
        wr(dsp, offset + i, v);
    }
}

// ---------------------------------------------------------------------------
// Core power / reset (hda-dsp.c)
// ---------------------------------------------------------------------------

static int core_reset_enter(struct sof_dsp *dsp, uint32_t cm)
{
    uint32_t v = 0;
    update_bits(dsp, CAVS_REG_ADSPCS, CAVS_ADSPCS_CRST(cm), CAVS_ADSPCS_CRST(cm));
    int ret = poll_mask(dsp, CAVS_REG_ADSPCS, CAVS_ADSPCS_CRST(cm), CAVS_ADSPCS_CRST(cm),
                        CAVS_RESET_TIMEOUT_US, &v);
    if (ret)
        sof_log(dsp, "core reset enter timeout, mask %x adspcs %08x", cm, v);
    return ret;
}

static int core_reset_leave(struct sof_dsp *dsp, uint32_t cm)
{
    uint32_t v = 0;
    update_bits(dsp, CAVS_REG_ADSPCS, CAVS_ADSPCS_CRST(cm), 0);
    int ret = poll_mask(dsp, CAVS_REG_ADSPCS, CAVS_ADSPCS_CRST(cm), 0, CAVS_RESET_TIMEOUT_US, &v);
    if (ret)
        sof_log(dsp, "core reset leave timeout, mask %x adspcs %08x", cm, v);
    return ret;
}

static int core_stall_reset(struct sof_dsp *dsp, uint32_t cm)
{
    update_bits(dsp, CAVS_REG_ADSPCS, CAVS_ADSPCS_CSTALL(cm), CAVS_ADSPCS_CSTALL(cm));
    return core_reset_enter(dsp, cm);
}

static int core_is_enabled(struct sof_dsp *dsp, uint32_t cm)
{
    uint32_t v = rd(dsp, CAVS_REG_ADSPCS);
    return (v & CAVS_ADSPCS_CPA(cm)) == CAVS_ADSPCS_CPA(cm) &&
           (v & CAVS_ADSPCS_SPA(cm)) == CAVS_ADSPCS_SPA(cm) &&
           !(v & CAVS_ADSPCS_CRST(cm)) && !(v & CAVS_ADSPCS_CSTALL(cm));
}

static int core_power_up(struct sof_dsp *dsp, uint32_t cm)
{
    uint32_t v = 0;
    cm &= CAVS_HOST_MANAGED_CORES_MASK;
    if (!cm)
        return SOF_OK;
    update_bits(dsp, CAVS_REG_ADSPCS, CAVS_ADSPCS_SPA(cm), CAVS_ADSPCS_SPA(cm));
    int ret = poll_mask(dsp, CAVS_REG_ADSPCS, CAVS_ADSPCS_CPA(cm), CAVS_ADSPCS_CPA(cm),
                        CAVS_RESET_TIMEOUT_US, &v);
    if (ret)
        sof_log(dsp, "core power up timeout, mask %x adspcs %08x", cm, v);
    return ret;
}

static int core_power_down(struct sof_dsp *dsp, uint32_t cm)
{
    uint32_t v = 0;
    update_bits(dsp, CAVS_REG_ADSPCS, CAVS_ADSPCS_SPA(cm), 0);
    int ret = poll_mask(dsp, CAVS_REG_ADSPCS, CAVS_ADSPCS_CPA(cm), 0, CAVS_PD_TIMEOUT_US, &v);
    if (ret)
        sof_log(dsp, "core power down timeout, mask %x adspcs %08x", cm, v);
    return ret;
}

static int core_run(struct sof_dsp *dsp, uint32_t cm)
{
    int ret = core_reset_leave(dsp, cm);
    if (ret)
        return ret;
    update_bits(dsp, CAVS_REG_ADSPCS, CAVS_ADSPCS_CSTALL(cm), 0);
    if (!core_is_enabled(dsp, cm)) {
        sof_log(dsp, "core start failed, mask %x adspcs %08x", cm, rd(dsp, CAVS_REG_ADSPCS));
        core_stall_reset(dsp, cm);
        return SOF_ERR_IO;
    }
    return SOF_OK;
}

static int core_reset_power_down(struct sof_dsp *dsp, uint32_t cm)
{
    cm &= CAVS_HOST_MANAGED_CORES_MASK;
    if (!cm)
        return SOF_OK;
    int ret = core_stall_reset(dsp, cm);
    if (ret)
        return ret;
    ret = core_power_down(dsp, cm);
    if (ret)
        return ret;
    if (core_is_enabled(dsp, cm))
        return SOF_ERR_IO;
    return SOF_OK;
}

extern "C" void sof_dsp_power_down(struct sof_dsp *dsp)
{
    // mask IPC interrupts before the cores go away
    update_bits(dsp, CAVS_REG_ADSPIC, CAVS_ADSPIC_IPC, 0);
    update_bits(dsp, CAVS_REG_HIPCCTL, CAVS_HIPCCTL_DONE | CAVS_HIPCCTL_BUSY, 0);
    core_reset_power_down(dsp, CAVS_HOST_MANAGED_CORES_MASK);
    dsp->booted = 0;
}

// ---------------------------------------------------------------------------
// Boot (hda-loader.c)
// ---------------------------------------------------------------------------

extern "C" const char *sof_stage_name(enum sof_boot_stage stage)
{
    switch (stage) {
    case SOF_STAGE_NONE: return "none";
    case SOF_STAGE_MANIFEST: return "manifest";
    case SOF_STAGE_CL_PREPARE: return "cl_prepare";
    case SOF_STAGE_CORE_POWER: return "core_power";
    case SOF_STAGE_CORE_RUN: return "core_run";
    case SOF_STAGE_ROM_IPC_DONE: return "rom_ipc_done";
    case SOF_STAGE_ROM_INIT_DONE: return "rom_init_done";
    case SOF_STAGE_FW_ENTERED: return "fw_entered";
    case SOF_STAGE_FW_READY: return "fw_ready";
    case SOF_STAGE_BOOTED: return "booted";
    }
    return "?";
}

static void reach(struct sof_dsp *dsp, enum sof_boot_stage s)
{
    if (s > dsp->stage)
        dsp->stage = s;
}

extern "C" void sof_dsp_init(struct sof_dsp *dsp, const struct sof_hal *hal)
{
    sof_memset(dsp, 0, sizeof(*dsp));
    dsp->hal = *hal;
    dsp->dsp_box.offset = CAVS_MBOX_UPLINK_OFFSET;
}

extern "C" int sof_fw_ext_manifest_size(const void *fw, uint32_t size)
{
    struct sof_ext_man_header head;
    if (size < sizeof(head))
        return SOF_ERR_INVAL;
    sof_memcpy(&head, fw, sizeof(head));
    if (head.magic != SOF_EXT_MAN_MAGIC_NUMBER)
        return 0;
    if (head.full_size >= size || head.full_size < sizeof(head))
        return SOF_ERR_INVAL;
    return (int)head.full_size;
}

static void ssp_set_cbp_cfp(struct sof_dsp *dsp)
{
    // DSP is powered up: put all SSPs in clock consumer / codec provider mode
    for (uint32_t i = 0; i < CAVS_SSP_COUNT; i++) {
        uint32_t off = CAVS_SSP_BASE_OFFSET + i * CAVS_SSP_DEV_MEM_SIZE + CAVS_SSP_SSC1_OFFSET;
        update_bits(dsp, off, CAVS_SSP_SET_CBP_CFP, CAVS_SSP_SET_CBP_CFP);
    }
}

// cl_dsp_init() for a cold boot
static int cl_dsp_init(struct sof_dsp *dsp, uint32_t stream_tag)
{
    int ret;
    uint32_t v = 0;

    // step 1: power up all host managed cores
    ret = core_power_up(dsp, CAVS_HOST_MANAGED_CORES_MASK);
    if (ret)
        goto err;
    reach(dsp, SOF_STAGE_CORE_POWER);

    ssp_set_cbp_cfp(dsp);

    // step 2: ROM_CONTROL with purge, pointing the ROM at our stream
    wr(dsp, CAVS_REG_HIPCI,
       CAVS_HIPCI_BUSY | CAVS_ROM_IPC_CONTROL | CAVS_ROM_IPC_PURGE_FW | ((stream_tag - 1) << 9));

    // step 3: take core 0 out of reset and unstall it
    ret = core_run(dsp, CAVS_INIT_CORE_MASK);
    if (ret)
        goto err;
    reach(dsp, SOF_STAGE_CORE_RUN);

    // step 4: wait for the ROM to acknowledge (DONE in HIPCIE)
    ret = poll_mask(dsp, CAVS_REG_HIPCIE, CAVS_HIPCIE_DONE, CAVS_HIPCIE_DONE, CAVS_INIT_TIMEOUT_US, &v);
    if (ret) {
        sof_log(dsp, "timeout waiting for ROM IPC done, hipcie %08x", v);
        goto err;
    }
    // clear DONE (write 1)
    update_bits_forced(dsp, CAVS_REG_HIPCIE, CAVS_HIPCIE_DONE, CAVS_HIPCIE_DONE);
    reach(dsp, SOF_STAGE_ROM_IPC_DONE);

    // step 5: power down cores that are no longer needed
    ret = core_reset_power_down(dsp, CAVS_HOST_MANAGED_CORES_MASK & ~CAVS_INIT_CORE_MASK);
    if (ret) {
        sof_log(dsp, "secondary core power down failed");
        goto err;
    }

    // step 6: IPC interrupts are enabled in HIPCCTL only. ADSPIC is left
    // off during boot because this driver polls; the IRQ path is enabled
    // later by the OS layer once its handler is registered.
    update_bits(dsp, CAVS_REG_HIPCCTL, CAVS_HIPCCTL_DONE | CAVS_HIPCCTL_BUSY,
                CAVS_HIPCCTL_DONE | CAVS_HIPCCTL_BUSY);

    // step 7: wait for ROM init
    ret = poll_rom_state(dsp, CAVS_FSR_STATE_INIT_DONE, CAVS_ROM_INIT_TIMEOUT_US);
    if (ret) {
        sof_log(dsp, "timeout waiting for ROM init, status %08x", dsp->last_rom_status);
        goto err;
    }
    reach(dsp, SOF_STAGE_ROM_INIT_DONE);
    return SOF_OK;

err:
    dsp->last_rom_status = rd(dsp, CAVS_SRAM_REG_ROM_STATUS);
    dsp->last_rom_error = rd(dsp, CAVS_SRAM_REG_ROM_ERROR);
    sof_log(dsp, "cl_dsp_init failed %d: adspcs %08x rom_status %08x rom_error %08x", ret,
            rd(dsp, CAVS_REG_ADSPCS), dsp->last_rom_status, dsp->last_rom_error);
    core_reset_power_down(dsp, CAVS_HOST_MANAGED_CORES_MASK);
    return ret;
}

static void apply_windows(struct sof_dsp *dsp, const struct sof_ipc_window *w, const char *src)
{
    uint32_t n = w->num_windows > SOF_IPC_MAX_ELEMS ? SOF_IPC_MAX_ELEMS : w->num_windows;
    for (uint32_t i = 0; i < n; i++) {
        const struct sof_ipc_window_elem *e = &w->window[i];
        uint32_t off = CAVS_SRAM_WINDOW_OFFSET(e->id) + e->offset;
        switch (e->type) {
        case SOF_IPC_REGION_UPBOX:
            dsp->dsp_box.offset = off;
            dsp->dsp_box.size = e->size;
            break;
        case SOF_IPC_REGION_DOWNBOX:
            dsp->host_box.offset = off;
            dsp->host_box.size = e->size;
            break;
        case SOF_IPC_REGION_STREAM:
            dsp->stream_box.offset = off;
            dsp->stream_box.size = e->size;
            break;
        case SOF_IPC_REGION_DEBUG:
            dsp->debug_box.offset = off;
            dsp->debug_box.size = e->size;
            break;
        case SOF_IPC_REGION_EXCEPTION:
            dsp->exception_offset = off;
            break;
        default:
            break;
        }
        sof_log(dsp, "%s window type %u id %u offset %x size %x", src, e->type, e->id, off, e->size);
    }
}

// Parse ext data that follows sof_ipc_fw_ready in the mailbox.
// Returns 1 if a window descriptor was found there.
static int parse_ext_data(struct sof_dsp *dsp, uint32_t offset)
{
    int found = 0;
    for (int guard = 0; guard < 16; guard++) {
        struct sof_ipc_ext_data_hdr eh;
        sof_mailbox_read(dsp, offset, &eh, sizeof(eh));
        if (eh.hdr.cmd != SOF_IPC_FW_READY || eh.hdr.size < sizeof(eh) || eh.hdr.size > 4096)
            break;
        if (eh.type == SOF_IPC_EXT_WINDOW && eh.hdr.size <= sizeof(struct sof_ipc_window)) {
            struct sof_ipc_window w;
            sof_memset(&w, 0, sizeof(w));
            sof_mailbox_read(dsp, offset, &w, eh.hdr.size);
            apply_windows(dsp, &w, "mailbox");
            found = 1;
        } else {
            sof_log(dsp, "ext data type %u size %u", eh.type, eh.hdr.size);
        }
        offset += eh.hdr.size;
    }
    return found;
}

extern "C" int sof_fw_parse_ext_manifest(struct sof_dsp *dsp, const void *fw, uint32_t size)
{
    const uint8_t *base = (const uint8_t *)fw;
    struct sof_ext_man_header head;
    if (size < sizeof(head))
        return SOF_ERR_INVAL;
    sof_memcpy(&head, base, sizeof(head));
    if (head.magic != SOF_EXT_MAN_MAGIC_NUMBER)
        return 0;
    if (head.full_size > size || head.header_size > head.full_size || head.header_size < sizeof(head))
        return SOF_ERR_INVAL;
    if ((head.header_version >> 24) != 1) {
        sof_log(dsp, "unsupported ext manifest version %x", head.header_version);
        return SOF_ERR_INVAL;
    }

    uint32_t off = head.header_size;
    uint32_t remaining = head.full_size - head.header_size;
    while (remaining > sizeof(struct sof_ext_man_elem_header)) {
        struct sof_ext_man_elem_header eh;
        sof_memcpy(&eh, base + off, sizeof(eh));
        if (eh.size < sizeof(eh) || eh.size > remaining) {
            sof_log(dsp, "bad ext manifest element type %u size %u", eh.type, eh.size);
            return SOF_ERR_INVAL;
        }
        if (eh.type == SOF_EXT_MAN_ELEM_WINDOW) {
            uint32_t wsize = eh.size - (uint32_t)sizeof(eh);
            if (wsize > sizeof(dsp->man_windows))
                wsize = sizeof(dsp->man_windows);
            sof_memset(&dsp->man_windows, 0, sizeof(dsp->man_windows));
            sof_memcpy(&dsp->man_windows, base + off + sizeof(eh), wsize);
            if (dsp->man_windows.num_windows && dsp->man_windows.num_windows <= SOF_IPC_MAX_ELEMS)
                dsp->have_man_windows = 1;
        }
        off += eh.size;
        remaining -= eh.size;
    }
    return (int)head.full_size;
}

static void host_done(struct sof_dsp *dsp)
{
    // tell the DSP we consumed its message: clear BUSY (W1C), unmask BUSY irq
    update_bits_forced(dsp, CAVS_REG_HIPCT, CAVS_HIPCT_BUSY, CAVS_HIPCT_BUSY);
    update_bits(dsp, CAVS_REG_HIPCCTL, CAVS_HIPCCTL_BUSY, CAVS_HIPCCTL_BUSY);
}

static int handle_fw_ready(struct sof_dsp *dsp)
{
    sof_mailbox_read(dsp, CAVS_MBOX_UPLINK_OFFSET, &dsp->fw_ready, sizeof(dsp->fw_ready));
    const struct sof_ipc_fw_version *v = &dsp->fw_ready.version;
    char tag[7];
    sof_memcpy(tag, v->tag, 6);
    tag[6] = '\0';
    sof_log(dsp, "FW_READY: version %u.%u.%u build %u tag %s abi %u.%u.%u", v->major, v->minor,
            v->micro, v->build, tag, SOF_ABI_VERSION_MAJOR(v->abi_version),
            SOF_ABI_VERSION_MINOR(v->abi_version), SOF_ABI_VERSION_PATCH(v->abi_version));

    if (SOF_ABI_VERSION_MAJOR(v->abi_version) != SOF_ABI_MAJOR) {
        sof_log(dsp, "incompatible firmware ABI major %u", SOF_ABI_VERSION_MAJOR(v->abi_version));
        return SOF_ERR_PROTO;
    }

    if (!parse_ext_data(dsp, CAVS_MBOX_UPLINK_OFFSET + sizeof(struct sof_ipc_fw_ready))) {
        if (dsp->have_man_windows)
            apply_windows(dsp, &dsp->man_windows, "manifest");
    }
    if (!dsp->host_box.size || !dsp->dsp_box.size) {
        sof_log(dsp, "firmware did not describe IPC mailboxes");
        return SOF_ERR_PROTO;
    }
    sof_log(dsp, "mailbox: dsp->host %x (+%x) host->dsp %x (+%x)", dsp->dsp_box.offset,
            dsp->dsp_box.size, dsp->host_box.offset, dsp->host_box.size);
    return SOF_OK;
}

extern "C" int sof_ipc3_poll_rx(struct sof_dsp *dsp)
{
    uint32_t hipct = rd(dsp, CAVS_REG_HIPCT);
    if (!(hipct & CAVS_HIPCT_BUSY))
        return 0;

    int ret = 1;
    if ((hipct & SOF_IPC_PANIC_MAGIC_MASK) == SOF_IPC_PANIC_MAGIC) {
        uint32_t hipcte = rd(dsp, CAVS_REG_HIPCTE);
        sof_log(dsp, "DSP PANIC code %08x ext %08x rom_status %08x", hipct & CAVS_HIPCT_MSG_MASK,
                hipcte & CAVS_HIPCTE_MSG_MASK, rd(dsp, CAVS_SRAM_REG_ROM_STATUS));
        ret = SOF_ERR_IO;
    } else {
        struct sof_ipc_cmd_hdr hdr;
        sof_mailbox_read(dsp, dsp->dsp_box.offset, &hdr, sizeof(hdr));
        uint32_t glb = hdr.cmd & SOF_GLB_TYPE_MASK;
        if (glb == SOF_IPC_FW_READY) {
            if (!dsp->booted) {
                int r = handle_fw_ready(dsp);
                if (r == SOF_OK) {
                    reach(dsp, SOF_STAGE_FW_READY);
                    dsp->booted = 1;
                } else {
                    ret = r;
                }
            }
        } else {
            sof_log(dsp, "rx msg cmd %08x size %u", hdr.cmd, hdr.size);
        }
    }
    host_done(dsp);
    return ret;
}

extern "C" int sof_dsp_boot(struct sof_dsp *dsp, const void *fw, uint32_t size)
{
    int ret;
    uint32_t tag = 0;

    dsp->stage = SOF_STAGE_NONE;
    dsp->booted = 0;
    dsp->last_error = 0;
    dsp->dsp_box.offset = CAVS_MBOX_UPLINK_OFFSET;
    dsp->dsp_box.size = 0;
    dsp->host_box.offset = dsp->host_box.size = 0;

    dsp->have_man_windows = 0;
    int man = sof_fw_parse_ext_manifest(dsp, fw, size);
    if (man < 0) {
        sof_log(dsp, "bad firmware extended manifest");
        dsp->last_error = man;
        return man;
    }
    reach(dsp, SOF_STAGE_MANIFEST);
    const uint8_t *payload = (const uint8_t *)fw + man;
    uint32_t payload_size = size - (uint32_t)man;
    sof_log(dsp, "firmware %u bytes, ext manifest %u, payload %u, manifest windows %u", size,
            (uint32_t)man, payload_size, dsp->have_man_windows ? dsp->man_windows.num_windows : 0);

    ret = dsp->hal.cl_prepare(dsp->hal.ctx, payload, payload_size, &tag);
    if (ret) {
        sof_log(dsp, "code loader prepare failed %d", ret);
        dsp->last_error = ret;
        return ret;
    }
    reach(dsp, SOF_STAGE_CL_PREPARE);
    sof_log(dsp, "code loader stream tag %u", tag);

    for (dsp->boot_attempts = 1; dsp->boot_attempts <= CAVS_FW_BOOT_ATTEMPTS; dsp->boot_attempts++) {
        sof_log(dsp, "ROM init attempt %u", dsp->boot_attempts);
        ret = cl_dsp_init(dsp, tag);
        if (!ret)
            break;
    }
    if (ret) {
        dsp->boot_attempts = CAVS_FW_BOOT_ATTEMPTS;
        sof_log(dsp, "DSP init failed after %u attempts", CAVS_FW_BOOT_ATTEMPTS);
        goto cleanup;
    }

    // copy firmware via the code loader DMA and wait for FW_ENTERED
    ret = dsp->hal.cl_trigger(dsp->hal.ctx, 1);
    if (ret) {
        sof_log(dsp, "code loader start failed %d", ret);
        goto cleanup;
    }
    ret = poll_rom_state(dsp, CAVS_FSR_STATE_FW_ENTERED, CAVS_BASEFW_TIMEOUT_US);
    {
        int r2 = dsp->hal.cl_trigger(dsp->hal.ctx, 0);
        if (!ret)
            ret = r2;
    }
    if (ret) {
        sof_log(dsp, "firmware download failed %d, rom_status %08x rom_error %08x", ret,
                dsp->last_rom_status, rd(dsp, CAVS_SRAM_REG_ROM_ERROR));
        goto cleanup;
    }
    reach(dsp, SOF_STAGE_FW_ENTERED);
    sof_log(dsp, "firmware entered, waiting for FW_READY");

cleanup:
    dsp->hal.cl_cleanup(dsp->hal.ctx);
    if (ret)
        goto fail;

    // wait for the FW_READY message (polled)
    {
        uint32_t waited = 0;
        const uint32_t timeout_us = 2000000;
        while (!dsp->booted) {
            int r = sof_ipc3_poll_rx(dsp);
            if (r < 0) {
                ret = r;
                goto fail;
            }
            if (dsp->booted)
                break;
            if (waited >= timeout_us) {
                sof_log(dsp, "timeout waiting for FW_READY, rom_status %08x hipct %08x",
                        rd(dsp, CAVS_SRAM_REG_ROM_STATUS), rd(dsp, CAVS_REG_HIPCT));
                ret = SOF_ERR_TIMEOUT;
                goto fail;
            }
            dsp->hal.delay_us(dsp->hal.ctx, 1000);
            waited += 1000;
        }
    }
    reach(dsp, SOF_STAGE_BOOTED);
    sof_log(dsp, "DSP booted");
    return SOF_OK;

fail:
    dsp->last_error = ret;
    core_reset_power_down(dsp, CAVS_HOST_MANAGED_CORES_MASK);
    return ret;
}

// ---------------------------------------------------------------------------
// IPC3 TX (polled)
// ---------------------------------------------------------------------------

extern "C" int sof_ipc3_tx(struct sof_dsp *dsp, const void *msg, uint32_t msg_size,
                           void *reply, uint32_t reply_size, uint32_t timeout_us)
{
    if (!dsp->booted)
        return SOF_ERR_NODEV;
    if (msg_size > dsp->host_box.size || msg_size < sizeof(struct sof_ipc_cmd_hdr))
        return SOF_ERR_INVAL;

    // the DSP must not still be busy with a previous message
    if (rd(dsp, CAVS_REG_HIPCI) & CAVS_HIPCI_BUSY) {
        sof_log(dsp, "ipc tx: DSP still busy");
        return SOF_ERR_IO;
    }

    sof_mailbox_write(dsp, dsp->host_box.offset, msg, msg_size);
    wr(dsp, CAVS_REG_HIPCI, CAVS_HIPCI_BUSY);

    uint32_t waited = 0;
    for (;;) {
        // service DSP-initiated messages while we wait (e.g. position updates)
        sof_ipc3_poll_rx(dsp);
        if (rd(dsp, CAVS_REG_HIPCIE) & CAVS_HIPCIE_DONE)
            break;
        if (waited >= timeout_us) {
            struct sof_ipc_cmd_hdr h;
            sof_memcpy(&h, msg, sizeof(h));
            sof_log(dsp, "ipc tx timeout cmd %08x", h.cmd);
            return SOF_ERR_TIMEOUT;
        }
        dsp->hal.delay_us(dsp->hal.ctx, 100);
        waited += 100;
    }

    struct sof_ipc_reply r;
    sof_mailbox_read(dsp, dsp->host_box.offset, &r, sizeof(r));
    int ret = r.error;
    if (reply && reply_size) {
        uint32_t n = reply_size;
        if (r.hdr.size && r.hdr.size < n)
            n = r.hdr.size;
        if (n > dsp->host_box.size)
            n = dsp->host_box.size;
        sof_mailbox_read(dsp, dsp->host_box.offset, reply, n);
    }

    // set DONE (W1C) and unmask the DONE interrupt
    update_bits_forced(dsp, CAVS_REG_HIPCIE, CAVS_HIPCIE_DONE, CAVS_HIPCIE_DONE);
    update_bits(dsp, CAVS_REG_HIPCCTL, CAVS_HIPCCTL_DONE, CAVS_HIPCCTL_DONE);

    if (ret < 0) {
        struct sof_ipc_cmd_hdr h;
        sof_memcpy(&h, msg, sizeof(h));
        sof_log(dsp, "ipc cmd %08x failed: %d", h.cmd, ret);
    }
    return ret;
}
