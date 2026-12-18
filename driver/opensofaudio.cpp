// SPDX-License-Identifier: BSD-3-Clause
//
// OpenSOF Audio: free, open-source Windows driver for the Intel audio DSP
// on Chromebooks, using Sound Open Firmware.
//
// Milestone 2: bind to the DSP child of sklhdaudbus, boot SOF firmware,
// load the board's topology and build the speaker pipeline (PCM 0) in the
// DSP, reporting every step in the registry (Device Parameters). No audio
// endpoints yet.

#include <ntddk.h>
#include <initguid.h>
#include <portcls.h>
#include <ntstrsafe.h>

#include "adsp_bus.h"
#include "sof_dsp.h"
#include "sof_hw_cavs15.h"
#include "sof_pipe.h"
#include "opensof_stream.h"

#define OSOF_POOL_TAG 'FOSO'
#define OSOF_FW_DIR L"\\SystemRoot\\System32\\drivers\\opensof\\"
#define OSOF_LOG_SIZE 8192
#define OSOF_TPLG_NAME L"sof-glk-da7219.tplg"
#define OSOF_SPEAKER_PCM 0
#define OSOF_NOT_RUN 1

typedef struct _OSOF_CONTEXT {
    PDEVICE_OBJECT Pdo;
    BOOLEAN HaveBus;
    ADSP_BUS_INTERFACE Bus;
    ADSP_PCI_BAR HdaBar;
    ADSP_PCI_BAR AdspBar;
    PUCHAR Ppcap;
    ADSP_NHLT_INFO Nhlt;
    BOOLEAN PoweredD0;
    BOOLEAN GprocEnabled;

    // code loader
    HANDLE ClStream;
    PVOID ClBuffer;
    ULONG ClSize;

    struct sof_dsp Dsp;
    LONG IpcPing;  // result of the post-boot IPC round trip (1 = not run)

    // topology (Tplg points into TplgFile, keep both)
    PVOID TplgFile;
    ULONG TplgFileSize;
    struct sof_tplg *Tplg;
    LONG TplgStatus;          // 1 = not run
    struct sof_pipe SpkPipe;
    LONG SpkPipeStatus;       // 1 = not run
    LONG BeepStatus;          // 1 = not run
    NTSTATUS BootStatus;
    KMUTEX IpcLock;           // serialises IPC + stream control after boot
    POSOF_STREAM ActiveStream;
    BOOLEAN EndpointsInstalled;
    NTSTATUS EndpointStatus;
    ULONG StreamStarts;
    LONG StreamLastError;
    ULONG BeepPosFirst;       // DMA position samples during the beep
    ULONG BeepPosLast;

    // boot log, NUL separated lines (REG_MULTI_SZ is built from it)
    char Log[OSOF_LOG_SIZE];
    ULONG LogLen;
} OSOF_CONTEXT, *POSOF_CONTEXT;

static POSOF_CONTEXT GetContext(PDEVICE_OBJECT Fdo)
{
    return (POSOF_CONTEXT)((PUCHAR)Fdo->DeviceExtension + PORT_CLASS_DEVICE_EXTENSION_SIZE);
}

// ---------------------------------------------------------------------------
// Logging (DbgPrint + in-memory log that ends up in the registry)
// ---------------------------------------------------------------------------

static void LogLine(POSOF_CONTEXT ctx, const char *line)
{
    DbgPrintEx(DPFLTR_IHVAUDIO_ID, DPFLTR_ERROR_LEVEL, "opensof: %s\n", line);
    size_t len = strlen(line);
    if (ctx->LogLen + len + 2 >= OSOF_LOG_SIZE)
        return;
    RtlCopyMemory(&ctx->Log[ctx->LogLen], line, len);
    ctx->LogLen += (ULONG)len;
    ctx->Log[ctx->LogLen++] = '\0';
}

static void Logf(POSOF_CONTEXT ctx, const char *fmt, ...)
{
    char line[192];
    va_list ap;
    va_start(ap, fmt);
    RtlStringCbVPrintfA(line, sizeof(line), fmt, ap);
    va_end(ap);
    LogLine(ctx, line);
}

// ---------------------------------------------------------------------------
// Registry diagnostics: HKLM\SYSTEM\CurrentControlSet\Enum\<instance>\Device Parameters
// ---------------------------------------------------------------------------

static void RegSetString(HANDLE key, PCWSTR name, const char *ascii)
{
    WCHAR buf[128];
    ULONG i = 0;
    for (; ascii[i] && i < 127; i++)
        buf[i] = (WCHAR)(UCHAR)ascii[i];
    buf[i] = L'\0';
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, name);
    ZwSetValueKey(key, &us, 0, REG_SZ, buf, (i + 1) * sizeof(WCHAR));
}

static void RegSetDword(HANDLE key, PCWSTR name, ULONG value)
{
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, name);
    ZwSetValueKey(key, &us, 0, REG_DWORD, &value, sizeof(value));
}

// Read a DWORD from Device Parameters (e.g. OpenSofBootBeep), or `def`.
static ULONG RegGetDword(POSOF_CONTEXT ctx, PCWSTR name, ULONG def)
{
    HANDLE key = NULL;
    if (!NT_SUCCESS(IoOpenDeviceRegistryKey(ctx->Pdo, PLUGPLAY_REGKEY_DEVICE, KEY_READ, &key)))
        return def;
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, name);
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    ULONG len = 0;
    ULONG value = def;
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    if (NT_SUCCESS(ZwQueryValueKey(key, &us, KeyValuePartialInformation, buf, sizeof(buf), &len)) &&
        info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
        RtlCopyMemory(&value, info->Data, sizeof(ULONG));
    ZwClose(key);
    return value;
}

static void WriteDiagnostics(POSOF_CONTEXT ctx, NTSTATUS bootStatus)
{
    HANDLE key = NULL;
    NTSTATUS status = IoOpenDeviceRegistryKey(ctx->Pdo, PLUGPLAY_REGKEY_DEVICE, KEY_WRITE, &key);
    if (!NT_SUCCESS(status)) {
        DbgPrintEx(DPFLTR_IHVAUDIO_ID, DPFLTR_ERROR_LEVEL, "opensof: cannot open device key %x\n", status);
        return;
    }

    const struct sof_dsp *dsp = &ctx->Dsp;
    char tmp[96];

    RegSetString(key, L"OpenSofBootStage", sof_stage_name(dsp->stage));
    RegSetDword(key, L"OpenSofBootStatus", (ULONG)bootStatus);
    RegSetDword(key, L"OpenSofSofError", (ULONG)dsp->last_error);
    RegSetDword(key, L"OpenSofRomStatus", dsp->last_rom_status);
    RegSetDword(key, L"OpenSofRomError", dsp->last_rom_error);
    RegSetDword(key, L"OpenSofBootAttempts", dsp->boot_attempts);
    RegSetDword(key, L"OpenSofIpcPing", (ULONG)ctx->IpcPing);
    RegSetDword(key, L"OpenSofTplgStatus", (ULONG)ctx->TplgStatus);
    RegSetDword(key, L"OpenSofSpeakerPipe", (ULONG)ctx->SpkPipeStatus);
    RegSetDword(key, L"OpenSofSpeakerPipeMsgs", ctx->SpkPipe.msgs_sent);
    RegSetDword(key, L"OpenSofBeep", (ULONG)ctx->BeepStatus);
    RegSetDword(key, L"OpenSofEndpoints", (ULONG)ctx->EndpointStatus);
    RegSetDword(key, L"OpenSofStreamStarts", ctx->StreamStarts);
    RegSetDword(key, L"OpenSofStreamLastError", (ULONG)ctx->StreamLastError);
    if (ctx->Tplg && ctx->TplgStatus == SOF_OK) {
        RtlStringCbPrintfA(tmp, sizeof(tmp), "%u widgets, %u routes, %u pcms, %u links",
                           ctx->Tplg->num_widgets, ctx->Tplg->num_routes, ctx->Tplg->num_pcms,
                           ctx->Tplg->num_links);
        RegSetString(key, L"OpenSofTplg", tmp);
    } else {
        RegSetString(key, L"OpenSofTplg", "");
    }
    if (ctx->SpkPipeStatus != SOF_OK && ctx->SpkPipeStatus != OSOF_NOT_RUN) {
        RtlStringCbPrintfA(tmp, sizeof(tmp), "cmd %08x at %s", ctx->SpkPipe.failed_cmd,
                           ctx->SpkPipe.failed_name);
        RegSetString(key, L"OpenSofSpeakerPipeFailed", tmp);
    } else {
        RegSetString(key, L"OpenSofSpeakerPipeFailed", "");
    }
    if (dsp->booted) {
        const struct sof_ipc_fw_version *v = &dsp->fw_ready.version;
        char tag[7];
        RtlCopyMemory(tag, v->tag, 6);
        tag[6] = '\0';
        RtlStringCbPrintfA(tmp, sizeof(tmp), "%u.%u.%u build %u (%s) ABI %u.%u.%u", v->major, v->minor,
                           v->micro, v->build, tag, SOF_ABI_VERSION_MAJOR(v->abi_version),
                           SOF_ABI_VERSION_MINOR(v->abi_version), SOF_ABI_VERSION_PATCH(v->abi_version));
        RegSetString(key, L"OpenSofFirmwareVersion", tmp);
    }

    // log as REG_MULTI_SZ
    SIZE_T wcount = (SIZE_T)ctx->LogLen + 1;
    PWCHAR wlog = (PWCHAR)ExAllocatePool2(POOL_FLAG_PAGED, wcount * sizeof(WCHAR), OSOF_POOL_TAG);
    if (wlog) {
        for (ULONG i = 0; i < ctx->LogLen; i++)
            wlog[i] = (WCHAR)(UCHAR)ctx->Log[i];
        wlog[ctx->LogLen] = L'\0';
        UNICODE_STRING us;
        RtlInitUnicodeString(&us, L"OpenSofBootLog");
        ZwSetValueKey(key, &us, 0, REG_MULTI_SZ, wlog, (ULONG)(wcount * sizeof(WCHAR)));
        ExFreePoolWithTag(wlog, OSOF_POOL_TAG);
    }
    ZwClose(key);
}

// ---------------------------------------------------------------------------
// Bus interface
// ---------------------------------------------------------------------------

static NTSTATUS QueryBusInterface(POSOF_CONTEXT ctx)
{
    KEVENT event;
    IO_STATUS_BLOCK iosb;
    KeInitializeEvent(&event, NotificationEvent, FALSE);

    // Ask the PDO (the sklhdaudbus child) directly; it answers through
    // WdfDeviceAddQueryInterface.
    PDEVICE_OBJECT target = ctx->Pdo;
    ObReferenceObject(target);
    PIRP irp = IoBuildSynchronousFsdRequest(IRP_MJ_PNP, target, NULL, 0, NULL, &event, &iosb);
    if (!irp) {
        ObDereferenceObject(target);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;

    RtlZeroMemory(&ctx->Bus, sizeof(ctx->Bus));
    PIO_STACK_LOCATION sl = IoGetNextIrpStackLocation(irp);
    sl->MinorFunction = IRP_MN_QUERY_INTERFACE;
    sl->Parameters.QueryInterface.InterfaceType = &GUID_ADSP_BUS_INTERFACE;
    sl->Parameters.QueryInterface.Size = sizeof(ADSP_BUS_INTERFACE);
    sl->Parameters.QueryInterface.Version = ADSP_BUS_INTERFACE_VERSION;
    sl->Parameters.QueryInterface.Interface = (PINTERFACE)&ctx->Bus;
    sl->Parameters.QueryInterface.InterfaceSpecificData = NULL;

    NTSTATUS status = IoCallDriver(target, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
        status = iosb.Status;
    }
    ObDereferenceObject(target);

    if (NT_SUCCESS(status) && (ctx->Bus.Size < sizeof(ADSP_BUS_INTERFACE) || !ctx->Bus.GetResources))
        status = STATUS_NOT_SUPPORTED;
    return status;
}

// ---------------------------------------------------------------------------
// HAL for the portable SOF core
// ---------------------------------------------------------------------------

static uint32_t HalRead32(void *c, uint32_t off)
{
    POSOF_CONTEXT ctx = (POSOF_CONTEXT)c;
    if (off + 4 > ctx->AdspBar.Len)
        return 0xFFFFFFFF;
    return READ_REGISTER_ULONG((volatile ULONG *)(ctx->AdspBar.Base.baseptr + off));
}

static void HalWrite32(void *c, uint32_t off, uint32_t v)
{
    POSOF_CONTEXT ctx = (POSOF_CONTEXT)c;
    if (off + 4 > ctx->AdspBar.Len)
        return;
    WRITE_REGISTER_ULONG((volatile ULONG *)(ctx->AdspBar.Base.baseptr + off), v);
}

static void HalDelayUs(void *c, uint32_t us)
{
    UNREFERENCED_PARAMETER(c);
    if (us <= 1000) {
        KeStallExecutionProcessor(us);
    } else {
        LARGE_INTEGER t;
        t.QuadPart = -(LONGLONG)us * 10;
        KeDelayExecutionThread(KernelMode, FALSE, &t);
    }
}

static void HalLog(void *c, const char *line)
{
    LogLine((POSOF_CONTEXT)c, line);
}

static void HalClCleanup(void *c);

static int HalClPrepare(void *c, const void *fw, uint32_t size, uint32_t *streamTag)
{
    POSOF_CONTEXT ctx = (POSOF_CONTEXT)c;
    PHYSICAL_ADDRESS low, high, boundary;
    low.QuadPart = 0;
    high.QuadPart = 0xFFFFFFFF;  // stay below 4 GB, like the bus does for BDLs
    boundary.QuadPart = 0;

    ctx->ClBuffer = MmAllocateContiguousMemorySpecifyCache(size, low, high, boundary, MmCached);
    if (!ctx->ClBuffer) {
        Logf(ctx, "cl: cannot allocate %u bytes of DMA memory", size);
        return SOF_ERR_NOMEM;
    }
    ctx->ClSize = size;
    RtlCopyMemory(ctx->ClBuffer, fw, size);

    HDAUDIO_STREAM_FORMAT fmt;
    RtlZeroMemory(&fmt, sizeof(fmt));
    fmt.SampleRate = 48000;  // with 32-bit/1ch this is HDA format 0x40
    fmt.ValidBitsPerSample = 32;
    fmt.ContainerSize = 32;
    fmt.NumberOfChannels = 1;

    UINT8 tag = 0;
    NTSTATUS status = ctx->Bus.GetRenderStream(ctx->Bus.Context, fmt, &ctx->ClStream, &tag);
    if (!NT_SUCCESS(status)) {
        Logf(ctx, "cl: GetRenderStream failed %08x", status);
        ctx->ClStream = NULL;
        HalClCleanup(c);
        return SOF_ERR_IO;
    }

    PADSP_BDL_ENTRY bdl = NULL;
    status = ctx->Bus.PrepareDSP(ctx->Bus.Context, ctx->ClStream, size, 2, (PVOID *)&bdl);
    if (!NT_SUCCESS(status) || !bdl) {
        Logf(ctx, "cl: PrepareDSP failed %08x", status);
        HalClCleanup(c);
        return SOF_ERR_IO;
    }

    // two BDL entries covering the buffer (HDA needs at least two);
    // the split point is kept 128-byte aligned
    PHYSICAL_ADDRESS pa = MmGetPhysicalAddress(ctx->ClBuffer);
    ULONG first = (size / 2) & ~127u;
    if (first == 0)
        first = size;
    ULONG second = size - first;
    bdl[0].lowAddr = pa.LowPart;
    bdl[0].highAddr = (UINT32)pa.HighPart;
    bdl[0].len = first;
    bdl[0].ioc = second ? 0 : 1;
    PHYSICAL_ADDRESS pa2;
    pa2.QuadPart = pa.QuadPart + first;
    bdl[1].lowAddr = pa2.LowPart;
    bdl[1].highAddr = (UINT32)pa2.HighPart;
    bdl[1].len = second;
    bdl[1].ioc = 1;
    KeMemoryBarrier();

    if (ctx->Bus.DSPEnableSPIB)
        ctx->Bus.DSPEnableSPIB(ctx->Bus.Context, ctx->ClStream, size);

    Logf(ctx, "cl: buffer pa %08x%08x size %u split %u/%u tag %u", (ULONG)pa.HighPart, pa.LowPart,
         size, first, second, tag);
    *streamTag = tag;
    return SOF_OK;
}

static int HalClTrigger(void *c, int start)
{
    POSOF_CONTEXT ctx = (POSOF_CONTEXT)c;
    if (!ctx->ClStream)
        return SOF_ERR_IO;
    ctx->Bus.TriggerDSP(ctx->Bus.Context, ctx->ClStream, start ? TRUE : FALSE);
    return SOF_OK;
}

static void HalClCleanup(void *c)
{
    POSOF_CONTEXT ctx = (POSOF_CONTEXT)c;
    if (ctx->ClStream) {
        if (ctx->Bus.DSPDisableSPIB)
            ctx->Bus.DSPDisableSPIB(ctx->Bus.Context, ctx->ClStream);
        ctx->Bus.CleanupDSP(ctx->Bus.Context, ctx->ClStream);
        NTSTATUS status = ctx->Bus.FreeStream(ctx->Bus.Context, ctx->ClStream);
        if (!NT_SUCCESS(status))
            Logf(ctx, "cl: FreeStream failed %08x", status);
        ctx->ClStream = NULL;
    }
    if (ctx->ClBuffer) {
        MmFreeContiguousMemory(ctx->ClBuffer);
        ctx->ClBuffer = NULL;
        ctx->ClSize = 0;
    }
}

// ---------------------------------------------------------------------------
// Firmware file
// ---------------------------------------------------------------------------

static NTSTATUS LoadFile(POSOF_CONTEXT ctx, PCWSTR name, PVOID *data, ULONG *size)
{
    WCHAR path[260];
    RtlStringCbCopyW(path, sizeof(path), OSOF_FW_DIR);
    RtlStringCbCatW(path, sizeof(path), name);

    UNICODE_STRING us;
    RtlInitUnicodeString(&us, path);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    HANDLE h;
    IO_STATUS_BLOCK iosb;
    NTSTATUS status = ZwCreateFile(&h, GENERIC_READ | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                                   FILE_SHARE_READ, FILE_OPEN,
                                   FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(status)) {
        Logf(ctx, "cannot open %ws: %08x", path, status);
        return status;
    }

    FILE_STANDARD_INFORMATION info;
    status = ZwQueryInformationFile(h, &iosb, &info, sizeof(info), FileStandardInformation);
    if (!NT_SUCCESS(status) || info.EndOfFile.QuadPart <= 0 || info.EndOfFile.QuadPart > 8 * 1024 * 1024) {
        Logf(ctx, "bad size for %ws: %08x", path, status);
        ZwClose(h);
        return NT_SUCCESS(status) ? STATUS_INVALID_IMAGE_FORMAT : status;
    }

    ULONG len = (ULONG)info.EndOfFile.QuadPart;
    PVOID buf = ExAllocatePool2(POOL_FLAG_PAGED, len, OSOF_POOL_TAG);
    if (!buf) {
        ZwClose(h);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    LARGE_INTEGER offset;
    offset.QuadPart = 0;
    status = ZwReadFile(h, NULL, NULL, NULL, &iosb, buf, len, &offset, NULL);
    ZwClose(h);
    if (!NT_SUCCESS(status) || iosb.Information != len) {
        Logf(ctx, "read of %ws failed: %08x", path, status);
        ExFreePoolWithTag(buf, OSOF_POOL_TAG);
        return NT_SUCCESS(status) ? STATUS_END_OF_FILE : status;
    }
    *data = buf;
    *size = len;
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// Start / stop
// ---------------------------------------------------------------------------

static void SetGprocen(POSOF_CONTEXT ctx, BOOLEAN enable)
{
    if (!ctx->Ppcap)
        return;
    volatile ULONG *ppctl = (volatile ULONG *)(ctx->Ppcap + ADSP_PP_PPCTL);
    ULONG v = READ_REGISTER_ULONG(ppctl);
    if (enable)
        v |= ADSP_PPCTL_GPROCEN;
    else
        v &= ~(ADSP_PPCTL_GPROCEN | ADSP_PPCTL_PIE);
    WRITE_REGISTER_ULONG(ppctl, v);
    ctx->GprocEnabled = enable;
}

// ---------------------------------------------------------------------------
// Topology + speaker pipeline
// ---------------------------------------------------------------------------

static const char *IpcName(uint32_t cmd)
{
    switch (cmd) {
    case SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_PIPE_NEW: return "PIPE_NEW";
    case SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_PIPE_COMPLETE: return "PIPE_COMPLETE";
    case SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_PIPE_FREE: return "PIPE_FREE";
    case SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_COMP_NEW: return "COMP_NEW";
    case SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_COMP_FREE: return "COMP_FREE";
    case SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_COMP_CONNECT: return "COMP_CONNECT";
    case SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_BUFFER_NEW: return "BUFFER_NEW";
    case SOF_IPC_GLB_TPLG_MSG | SOF_IPC_TPLG_BUFFER_FREE: return "BUFFER_FREE";
    case SOF_IPC_GLB_DAI_MSG | SOF_IPC_DAI_CONFIG: return "DAI_CONFIG";
    case SOF_IPC_GLB_STREAM_MSG | SOF_IPC_STREAM_PCM_PARAMS: return "PCM_PARAMS";
    case SOF_IPC_GLB_STREAM_MSG | SOF_IPC_STREAM_PCM_FREE: return "PCM_FREE";
    case SOF_IPC_GLB_STREAM_MSG | SOF_IPC_STREAM_TRIG_START: return "TRIG_START";
    case SOF_IPC_GLB_STREAM_MSG | SOF_IPC_STREAM_TRIG_STOP: return "TRIG_STOP";
    case SOF_IPC_GLB_STREAM_MSG | SOF_IPC_STREAM_TRIG_PAUSE: return "TRIG_PAUSE";
    case SOF_IPC_GLB_STREAM_MSG | SOF_IPC_STREAM_TRIG_RELEASE: return "TRIG_RELEASE";
    default: return "?";
    }
}

// sof_pipe send hook: one IPC, logged with what it was and what came back
static int PipeSend(void *c, const void *msg, uint32_t size)
{
    POSOF_CONTEXT ctx = (POSOF_CONTEXT)c;
    struct sof_ipc_cmd_hdr h;
    RtlCopyMemory(&h, msg, sizeof(h));
    uint32_t id = 0;
    if (size >= 12)
        RtlCopyMemory(&id, (const UCHAR *)msg + 8, sizeof(id));
    int ret = sof_ipc3_tx(&ctx->Dsp, msg, size, NULL, 0, 100000);
    Logf(ctx, "  %s (%08x) size %u id %u -> %d", IpcName(h.cmd), h.cmd, size, id, ret);
    return ret;
}

static void PlayBootBeep(POSOF_CONTEXT ctx);

static void SetUpSpeakerPipeline(POSOF_CONTEXT ctx)
{
    if (ctx->IpcPing != 0) {
        Logf(ctx, "skipping topology: IPC ping failed");
        return;
    }

    NTSTATUS status = LoadFile(ctx, OSOF_TPLG_NAME, &ctx->TplgFile, &ctx->TplgFileSize);
    if (!NT_SUCCESS(status)) {
        ctx->TplgStatus = SOF_ERR_NODEV;
        return;
    }
    ctx->Tplg = (struct sof_tplg *)ExAllocatePool2(POOL_FLAG_PAGED, sizeof(struct sof_tplg), OSOF_POOL_TAG);
    if (!ctx->Tplg) {
        ctx->TplgStatus = SOF_ERR_NOMEM;
        return;
    }
    ctx->TplgStatus = sof_tplg_parse(ctx->Tplg, ctx->TplgFile, ctx->TplgFileSize);
    if (ctx->TplgStatus != SOF_OK) {
        Logf(ctx, "topology parse failed: %d", ctx->TplgStatus);
        return;
    }
    Logf(ctx, "topology: %u widgets, %u routes, %u pcms, %u links", ctx->Tplg->num_widgets,
         ctx->Tplg->num_routes, ctx->Tplg->num_pcms, ctx->Tplg->num_links);

    const struct sof_tplg_pcm *pcm = sof_tplg_find_pcm(ctx->Tplg, OSOF_SPEAKER_PCM);
    Logf(ctx, "speaker pipeline: pcm %u '%s'", OSOF_SPEAKER_PCM, pcm ? pcm->pcm_name : "(missing)");
    ctx->SpkPipeStatus = sof_pipe_setup_pcm(&ctx->SpkPipe, ctx->Tplg, OSOF_SPEAKER_PCM,
                                            SOF_IPC_STREAM_PLAYBACK, CAVS_CORES_NUM, PipeSend, ctx);
    if (ctx->SpkPipeStatus == SOF_OK) {
        const struct sof_ipc_dai_ssp_params *ssp = &ctx->SpkPipe.dai_config.ssp;
        Logf(ctx, "speaker pipeline %u ready: host comp %u, DAI SSP%u fmt %04x, %u Hz, %u x %u bit, bclk %u",
             ctx->SpkPipe.pipeline_id, ctx->SpkPipe.host_comp_id, ctx->SpkPipe.dai_index,
             ctx->SpkPipe.dai_config.format, ssp->fsync_rate, ssp->tdm_slots, ssp->tdm_slot_width,
             ssp->bclk_rate);
        // off by default now that Windows can play through the endpoint;
        // set Device Parameters\OpenSofBootBeep = 1 to hear it again
        if (RegGetDword(ctx, L"OpenSofBootBeep", 0))
            PlayBootBeep(ctx);
    } else {
        Logf(ctx, "speaker pipeline failed: %d (cmd %08x at %s)", ctx->SpkPipeStatus,
             ctx->SpkPipe.failed_cmd, ctx->SpkPipe.failed_name);
    }
}

// ---------------------------------------------------------------------------
// Boot beep: proves the whole speaker path (host DMA -> DSP -> SSP1 -> amp)
// without a Windows endpoint. 1 kHz, -12 dBFS, ~1.5 s, s16 stereo 48 kHz.
// ---------------------------------------------------------------------------

// CoolStar codec/amp drivers listen on this callback (see max98357a)
typedef enum { CsEpDSP, CsEpSpeaker, CsEpHeadphone, CsEpMicArray, CsEpMicJack } CS_EP_TYPE;
typedef enum { CsEpRegister, CsEpStart, CsEpStop, CsEpOverrideFormat } CS_EP_REQUEST;
typedef struct {
    UINT32 argSz;
    CS_EP_TYPE endpointType;
    CS_EP_REQUEST endpointRequest;
    union {
        struct {
            UINT16 channels, frequency, bitsPerSample, validBitsPerSample;
            BOOL force32BitOutputContainer;
        } formatOverride;
    };
} CS_AUDIO_ARG;

static void CsAudioNotify(POSOF_CONTEXT ctx, CS_EP_TYPE type, CS_EP_REQUEST req)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attr;
    PCALLBACK_OBJECT cb = NULL;
    RtlInitUnicodeString(&name, L"\\CallBack\\CsAudioCallbackAPI");
    InitializeObjectAttributes(&attr, &name, OBJ_KERNEL_HANDLE | OBJ_OPENIF | OBJ_CASE_INSENSITIVE, NULL, NULL);
    NTSTATUS status = ExCreateCallback(&cb, &attr, TRUE, TRUE);
    if (!NT_SUCCESS(status)) {
        Logf(ctx, "CsAudio callback unavailable: %08x", status);
        return;
    }
    CS_AUDIO_ARG arg;
    RtlZeroMemory(&arg, sizeof(arg));
    arg.argSz = sizeof(arg);
    arg.endpointType = type;
    arg.endpointRequest = req;
    ExNotifyCallback(cb, &arg, NULL);
    ObDereferenceObject(cb);
}

static void SleepMs(ULONG ms)
{
    LARGE_INTEGER t;
    t.QuadPart = -10000LL * ms;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

static int StreamIpc(POSOF_CONTEXT ctx, uint32_t cmd, uint32_t comp_id)
{
    struct sof_ipc_stream m;
    m.hdr.size = sizeof(m);
    m.hdr.cmd = SOF_IPC_GLB_STREAM_MSG | cmd;
    m.comp_id = comp_id;
    return PipeSend(ctx, &m, sizeof(m));
}

// one 1 kHz cycle is 48 frames; a quarter-wave table keeps us off floating point
static const SHORT g_QuarterSine[13] = {0, 1069, 2120, 3135, 4096, 4987, 5793,
                                        6502, 7094, 7568, 7913, 8122, 8192};

static SHORT Sine48(ULONG i)
{
    i %= 48;
    if (i <= 12) return g_QuarterSine[i];
    if (i <= 24) return g_QuarterSine[24 - i];
    if (i <= 36) return (SHORT)-g_QuarterSine[i - 24];
    return (SHORT)-g_QuarterSine[48 - i];
}

static void PlayBootBeep(POSOF_CONTEXT ctx)
{
    const ULONG frames = 4800;              // 100 ms, a whole number of cycles
    const ULONG size = frames * 4;           // s16 stereo
    const ULONG period = size / 2;
    HANDLE stream = NULL;
    PVOID buf = NULL;
    BOOLEAN params = FALSE, running = FALSE, amp = FALSE;
    int ret = SOF_ERR_IO;
    uint32_t host = ctx->SpkPipe.host_comp_id;

    Logf(ctx, "boot beep: 1 kHz on PCM 0");
    PHYSICAL_ADDRESS low, high, boundary;
    low.QuadPart = 0;
    high.QuadPart = 0xFFFFFFFF;
    boundary.QuadPart = 0;
    buf = MmAllocateContiguousMemorySpecifyCache(size, low, high, boundary, MmCached);
    if (!buf) {
        ret = SOF_ERR_NOMEM;
        goto out;
    }
    {
        SHORT *pcm = (SHORT *)buf;
        for (ULONG i = 0; i < frames; i++)
            pcm[2 * i] = pcm[2 * i + 1] = Sine48(i);
    }

    {
        HDAUDIO_STREAM_FORMAT fmt;
        RtlZeroMemory(&fmt, sizeof(fmt));
        fmt.SampleRate = 48000;
        fmt.ValidBitsPerSample = 16;
        fmt.ContainerSize = 16;
        fmt.NumberOfChannels = 2;
        UINT8 tag = 0;
        NTSTATUS status = ctx->Bus.GetRenderStream(ctx->Bus.Context, fmt, &stream, &tag);
        if (!NT_SUCCESS(status)) {
            Logf(ctx, "beep: GetRenderStream failed %08x", status);
            stream = NULL;
            goto out;
        }
        PADSP_BDL_ENTRY bdl = NULL;
        status = ctx->Bus.PrepareDSP(ctx->Bus.Context, stream, size, 2, (PVOID *)&bdl);
        if (!NT_SUCCESS(status) || !bdl) {
            Logf(ctx, "beep: PrepareDSP failed %08x", status);
            goto out;
        }
        PHYSICAL_ADDRESS pa = MmGetPhysicalAddress(buf);
        for (ULONG b = 0; b < 2; b++) {
            PHYSICAL_ADDRESS e;
            e.QuadPart = pa.QuadPart + (LONGLONG)b * period;
            bdl[b].lowAddr = e.LowPart;
            bdl[b].highAddr = (UINT32)e.HighPart;
            bdl[b].len = period;
            bdl[b].ioc = 1;
        }
        KeMemoryBarrier();
        Logf(ctx, "beep: host stream tag %u, buffer %u bytes", tag, size);

        struct sof_ipc_pcm_params pp;
        RtlZeroMemory(&pp, sizeof(pp));
        pp.hdr.size = sizeof(pp);
        pp.hdr.cmd = SOF_IPC_GLB_STREAM_MSG | SOF_IPC_STREAM_PCM_PARAMS;
        pp.comp_id = host;
        pp.params.hdr.size = sizeof(pp.params);
        pp.params.buffer.pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
        pp.params.buffer.size = size;
        pp.params.direction = SOF_IPC_STREAM_PLAYBACK;
        pp.params.frame_fmt = SOF_IPC_FRAME_S16_LE;
        pp.params.buffer_fmt = SOF_IPC_BUFFER_INTERLEAVED;
        pp.params.rate = 48000;
        pp.params.stream_tag = tag;
        pp.params.channels = 2;
        pp.params.sample_valid_bytes = 2;
        pp.params.sample_container_bytes = 2;
        pp.params.host_period_bytes = period;
        pp.params.no_stream_position = 1;
        struct sof_ipc_pcm_params_reply rep;
        RtlZeroMemory(&rep, sizeof(rep));
        ret = sof_ipc3_tx(&ctx->Dsp, &pp, sizeof(pp), &rep, sizeof(rep), 100000);
        Logf(ctx, "  PCM_PARAMS comp %u tag %u -> %d (reply comp %u posn_offset %x)", host, tag, ret,
             rep.comp_id, rep.posn_offset);
        if (ret < 0)
            goto out;
        params = TRUE;
    }

    CsAudioNotify(ctx, CsEpSpeaker, CsEpStart);
    amp = TRUE;

    // like Linux for playback: host DMA RUN first, then the firmware trigger
    ctx->Bus.TriggerDSP(ctx->Bus.Context, stream, TRUE);
    running = TRUE;
    ret = StreamIpc(ctx, SOF_IPC_STREAM_TRIG_START, host);
    if (ret < 0)
        goto out;

    for (ULONG t = 0; t < 15; t++) {
        SleepMs(100);
        sof_ipc3_poll_rx(&ctx->Dsp);
        ULONG pos = ctx->Bus.StreamPosition ? ctx->Bus.StreamPosition(ctx->Bus.Context, stream) : 0;
        if (t == 0)
            ctx->BeepPosFirst = pos;
        ctx->BeepPosLast = pos;
        if (t % 5 == 0 || t == 14)
            Logf(ctx, "  t=%u00ms dma pos %u", t + 1, pos);
    }
    ret = StreamIpc(ctx, SOF_IPC_STREAM_TRIG_STOP, host);

out:
    if (running)
        ctx->Bus.TriggerDSP(ctx->Bus.Context, stream, FALSE);
    if (amp)
        CsAudioNotify(ctx, CsEpSpeaker, CsEpStop);
    if (params) {
        int r = StreamIpc(ctx, SOF_IPC_STREAM_PCM_FREE, host);
        if (ret == SOF_OK)
            ret = r;
    }
    if (stream) {
        ctx->Bus.CleanupDSP(ctx->Bus.Context, stream);
        ctx->Bus.FreeStream(ctx->Bus.Context, stream);
    }
    if (buf)
        MmFreeContiguousMemory(buf);
    ctx->BeepStatus = ret;
    Logf(ctx, "boot beep done: %d", ret);
}

// ---------------------------------------------------------------------------
// Speaker stream backend for the WaveRT miniport (opensof_stream.h)
// ---------------------------------------------------------------------------

struct _OSOF_STREAM {
    POSOF_CONTEXT Ctx;
    HANDLE Hda;          // bus host DMA stream
    UINT8 Tag;
    PHYSICAL_ADDRESS Pa;
    ULONG Size;
    BOOLEAN HaveBuffer;  // BDL programmed + PCM_PARAMS accepted
    BOOLEAN DmaRunning;
    BOOLEAN FwStarted;   // TRIG_START sent and not yet stopped
    BOOLEAN AmpOn;
    BOOLEAN Dead;        // hardware went away under us
    KSSTATE State;
};

static void LockIpc(POSOF_CONTEXT ctx)
{
    KeWaitForSingleObject(&ctx->IpcLock, Executive, KernelMode, FALSE, NULL);
}

static void UnlockIpc(POSOF_CONTEXT ctx)
{
    KeReleaseMutex(&ctx->IpcLock, FALSE);
}

static void StreamNote(POSOF_STREAM s, int err)
{
    if (err < 0)
        s->Ctx->StreamLastError = err;
}

// PrepareDSP + BDL + PCM_PARAMS for the current buffer. Lock held.
static int StreamProgram(POSOF_STREAM s)
{
    POSOF_CONTEXT ctx = s->Ctx;
    PADSP_BDL_ENTRY bdl = NULL;
    NTSTATUS status = ctx->Bus.PrepareDSP(ctx->Bus.Context, s->Hda, s->Size, 2, (PVOID *)&bdl);
    if (!NT_SUCCESS(status) || !bdl) {
        Logf(ctx, "stream: PrepareDSP failed %08x", status);
        return SOF_ERR_IO;
    }
    ULONG half = s->Size / 2;
    for (ULONG b = 0; b < 2; b++) {
        PHYSICAL_ADDRESS e;
        e.QuadPart = s->Pa.QuadPart + (LONGLONG)b * half;
        bdl[b].lowAddr = e.LowPart;
        bdl[b].highAddr = (UINT32)e.HighPart;
        bdl[b].len = half;
        bdl[b].ioc = 1;
    }
    KeMemoryBarrier();

    struct sof_ipc_pcm_params pp;
    RtlZeroMemory(&pp, sizeof(pp));
    pp.hdr.size = sizeof(pp);
    pp.hdr.cmd = SOF_IPC_GLB_STREAM_MSG | SOF_IPC_STREAM_PCM_PARAMS;
    pp.comp_id = ctx->SpkPipe.host_comp_id;
    pp.params.hdr.size = sizeof(pp.params);
    pp.params.buffer.pages = (s->Size + PAGE_SIZE - 1) / PAGE_SIZE;
    pp.params.buffer.size = s->Size;
    pp.params.direction = SOF_IPC_STREAM_PLAYBACK;
    pp.params.frame_fmt = SOF_IPC_FRAME_S16_LE;
    pp.params.buffer_fmt = SOF_IPC_BUFFER_INTERLEAVED;
    pp.params.rate = OSOF_SPK_RATE;
    pp.params.stream_tag = s->Tag;
    pp.params.channels = OSOF_SPK_CHANNELS;
    pp.params.sample_valid_bytes = OSOF_SPK_BITS / 8;
    pp.params.sample_container_bytes = OSOF_SPK_BITS / 8;
    pp.params.host_period_bytes = half;
    pp.params.no_stream_position = 1;
    struct sof_ipc_pcm_params_reply rep;
    RtlZeroMemory(&rep, sizeof(rep));
    int ret = sof_ipc3_tx(&ctx->Dsp, &pp, sizeof(pp), &rep, sizeof(rep), 100000);
    Logf(ctx, "stream: PCM_PARAMS tag %u size %u -> %d", s->Tag, s->Size, ret);
    if (ret < 0) {
        ctx->Bus.CleanupDSP(ctx->Bus.Context, s->Hda);
        return ret;
    }
    s->HaveBuffer = TRUE;
    return SOF_OK;
}

// Undo StreamProgram. Lock held.
static void StreamUnprogram(POSOF_STREAM s)
{
    POSOF_CONTEXT ctx = s->Ctx;
    if (!s->HaveBuffer)
        return;
    StreamNote(s, StreamIpc(ctx, SOF_IPC_STREAM_PCM_FREE, ctx->SpkPipe.host_comp_id));
    ctx->Bus.CleanupDSP(ctx->Bus.Context, s->Hda);
    s->HaveBuffer = FALSE;
}

// Stop everything that is moving. Lock held.
static void StreamHalt(POSOF_STREAM s)
{
    POSOF_CONTEXT ctx = s->Ctx;
    if (s->FwStarted) {
        StreamNote(s, StreamIpc(ctx, SOF_IPC_STREAM_TRIG_STOP, ctx->SpkPipe.host_comp_id));
        s->FwStarted = FALSE;
    }
    if (s->DmaRunning) {
        ctx->Bus.TriggerDSP(ctx->Bus.Context, s->Hda, FALSE);
        s->DmaRunning = FALSE;
    }
    if (s->AmpOn) {
        CsAudioNotify(ctx, CsEpSpeaker, CsEpStop);
        s->AmpOn = FALSE;
    }
}

NTSTATUS OsofStreamOpen(PVOID adapter, POSOF_STREAM *out)
{
    POSOF_CONTEXT ctx = (POSOF_CONTEXT)adapter;
    *out = NULL;
    POSOF_STREAM s = (POSOF_STREAM)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s), OSOF_POOL_TAG);
    if (!s)
        return STATUS_INSUFFICIENT_RESOURCES;
    s->Ctx = ctx;
    s->State = KSSTATE_STOP;

    LockIpc(ctx);
    NTSTATUS status = STATUS_DEVICE_NOT_READY;
    if (ctx->HaveBus && ctx->Dsp.booted && ctx->SpkPipe.complete && !ctx->ActiveStream) {
        HDAUDIO_STREAM_FORMAT fmt;
        RtlZeroMemory(&fmt, sizeof(fmt));
        fmt.SampleRate = OSOF_SPK_RATE;
        fmt.ValidBitsPerSample = OSOF_SPK_BITS;
        fmt.ContainerSize = OSOF_SPK_BITS;
        fmt.NumberOfChannels = OSOF_SPK_CHANNELS;
        status = ctx->Bus.GetRenderStream(ctx->Bus.Context, fmt, &s->Hda, &s->Tag);
        if (NT_SUCCESS(status))
            ctx->ActiveStream = s;
    } else if (ctx->ActiveStream) {
        status = STATUS_DEVICE_BUSY;
    }
    Logf(ctx, "stream: open -> %08x (tag %u)", status, s->Tag);
    UnlockIpc(ctx);

    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(s, OSOF_POOL_TAG);
        return status;
    }
    *out = s;
    return STATUS_SUCCESS;
}

NTSTATUS OsofStreamSetBuffer(POSOF_STREAM s, PHYSICAL_ADDRESS pa, ULONG size)
{
    POSOF_CONTEXT ctx = s->Ctx;
    LockIpc(ctx);
    int ret = SOF_ERR_NODEV;
    if (!s->Dead) {
        StreamUnprogram(s);
        s->Pa = pa;
        s->Size = size;
        ret = StreamProgram(s);
    }
    StreamNote(s, ret);
    UnlockIpc(ctx);
    return ret == SOF_OK ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

void OsofStreamClearBuffer(POSOF_STREAM s)
{
    POSOF_CONTEXT ctx = s->Ctx;
    LockIpc(ctx);
    if (!s->Dead) {
        StreamHalt(s);
        StreamUnprogram(s);
    }
    UnlockIpc(ctx);
}

NTSTATUS OsofStreamSetState(POSOF_STREAM s, KSSTATE state)
{
    POSOF_CONTEXT ctx = s->Ctx;
    uint32_t host = ctx->SpkPipe.host_comp_id;
    int ret = SOF_OK;

    LockIpc(ctx);
    if (s->Dead) {
        UnlockIpc(ctx);
        return state == KSSTATE_STOP ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
    }
    switch (state) {
    case KSSTATE_RUN:
        if (!s->HaveBuffer) {
            ret = SOF_ERR_INVAL;
            break;
        }
        if (!s->AmpOn) {
            CsAudioNotify(ctx, CsEpSpeaker, CsEpStart);
            s->AmpOn = TRUE;
        }
        // playback: host DMA first, then the firmware
        ctx->Bus.TriggerDSP(ctx->Bus.Context, s->Hda, TRUE);
        s->DmaRunning = TRUE;
        if (!s->FwStarted) {
            ret = StreamIpc(ctx, SOF_IPC_STREAM_TRIG_START, host);
            if (ret == SOF_OK) {
                s->FwStarted = TRUE;
                ctx->StreamStarts++;
            }
        } else {
            ret = StreamIpc(ctx, SOF_IPC_STREAM_TRIG_RELEASE, host);
        }
        break;

    case KSSTATE_PAUSE:
        if (s->State == KSSTATE_RUN) {
            // firmware first, then the host DMA
            ret = StreamIpc(ctx, SOF_IPC_STREAM_TRIG_PAUSE, host);
            ctx->Bus.TriggerDSP(ctx->Bus.Context, s->Hda, FALSE);
            s->DmaRunning = FALSE;
        }
        break;

    case KSSTATE_STOP:
        if (s->FwStarted || s->DmaRunning) {
            StreamHalt(s);
            // rewind: a fresh BDL/PCM_PARAMS puts the position back to 0
            if (s->HaveBuffer) {
                StreamUnprogram(s);
                ret = StreamProgram(s);
            }
        }
        break;

    default:  // ACQUIRE
        break;
    }
    if (ret == SOF_OK)
        s->State = state;
    StreamNote(s, ret);
    UnlockIpc(ctx);

    if (ret != SOF_OK)
        WriteDiagnostics(ctx, ctx->BootStatus);
    return ret == SOF_OK ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

ULONG OsofStreamPosition(POSOF_STREAM s)
{
    POSOF_CONTEXT ctx = s->Ctx;
    if (s->Dead || !s->HaveBuffer || !s->Size || !ctx->Bus.StreamPosition)
        return 0;
    return ctx->Bus.StreamPosition(ctx->Bus.Context, s->Hda) % s->Size;
}

// Release bus resources of a stream. Lock held.
static void StreamRelease(POSOF_STREAM s)
{
    POSOF_CONTEXT ctx = s->Ctx;
    if (s->Dead)
        return;
    StreamHalt(s);
    StreamUnprogram(s);
    ctx->Bus.FreeStream(ctx->Bus.Context, s->Hda);
    s->Dead = TRUE;
}

void OsofStreamClose(POSOF_STREAM s)
{
    POSOF_CONTEXT ctx = s->Ctx;
    LockIpc(ctx);
    StreamRelease(s);
    if (ctx->ActiveStream == s)
        ctx->ActiveStream = NULL;
    Logf(ctx, "stream: closed (starts so far %u, last error %d)", ctx->StreamStarts, ctx->StreamLastError);
    UnlockIpc(ctx);
    WriteDiagnostics(ctx, ctx->BootStatus);
    ExFreePoolWithTag(s, OSOF_POOL_TAG);
}

static void FreeTopology(POSOF_CONTEXT ctx)
{
    if (ctx->SpkPipe.pipeline_created && ctx->Dsp.booted)
        sof_pipe_free(&ctx->SpkPipe, PipeSend, ctx);
    if (ctx->Tplg) {
        ExFreePoolWithTag(ctx->Tplg, OSOF_POOL_TAG);
        ctx->Tplg = NULL;
    }
    if (ctx->TplgFile) {
        ExFreePoolWithTag(ctx->TplgFile, OSOF_POOL_TAG);
        ctx->TplgFile = NULL;
    }
}

static NTSTATUS BootDsp(POSOF_CONTEXT ctx)
{
    NTSTATUS status = QueryBusInterface(ctx);
    if (!NT_SUCCESS(status)) {
        Logf(ctx, "ADSP bus interface not available (%08x). Is sklhdaudbus installed?", status);
        return status;
    }
    ctx->HaveBus = TRUE;
    Logf(ctx, "bus interface v%u, controller dev id %04x", ctx->Bus.Version, ctx->Bus.CtlrDevId);

    BUS_INTERFACE_STANDARD pciCfg;
    RtlZeroMemory(&pciCfg, sizeof(pciCfg));
    PVOID ppcap = NULL;
    status = ctx->Bus.GetResources(ctx->Bus.Context, &ctx->HdaBar, &ctx->AdspBar, &ppcap, &ctx->Nhlt, &pciCfg);
    if (!NT_SUCCESS(status) || !ctx->AdspBar.Base.Base || !ppcap) {
        Logf(ctx, "GetResources failed %08x (adsp bar %p, ppcap %p)", status, ctx->AdspBar.Base.Base, ppcap);
        return NT_SUCCESS(status) ? STATUS_DEVICE_CONFIGURATION_ERROR : status;
    }
    ctx->Ppcap = (PUCHAR)ppcap;
    Logf(ctx, "HDA BAR len %x, ADSP BAR len %x", ctx->HdaBar.Len, ctx->AdspBar.Len);
    if (ctx->AdspBar.Len == 0) {
        // GLK's ADSP BAR is 1 MB; the bus may not record the length
        ctx->AdspBar.Len = 0x100000;
        Logf(ctx, "ADSP BAR length unknown, assuming %x", ctx->AdspBar.Len);
    }

    if (ctx->Nhlt.nhlt && ctx->Nhlt.nhltSz >= 4) {
        const UINT32 magic = *(const UINT32 *)ctx->Nhlt.nhlt;
        if (magic == ADSP_SOFTPLG_MAGIC && ctx->Nhlt.nhltSz >= sizeof(ADSP_SOF_TPLG)) {
            PADSP_SOF_TPLG t = (PADSP_SOF_TPLG)ctx->Nhlt.nhlt;
            char spk[33], hp[33], dmic[33];
            RtlCopyMemory(spk, t->speaker_tplg, 32);
            RtlCopyMemory(hp, t->hp_tplg, 32);
            RtlCopyMemory(dmic, t->dmic_tplg, 32);
            spk[32] = hp[32] = dmic[32] = '\0';
            Logf(ctx, "ACPI SOF topology hints: speaker '%s' hp '%s' dmic '%s'", spk, hp, dmic);
        } else {
            Logf(ctx, "ACPI NHLT present, %u bytes, magic %08x", (ULONG)ctx->Nhlt.nhltSz, magic);
        }
    } else {
        Logf(ctx, "no NHLT / topology hints from ACPI");
    }

    status = ctx->Bus.SetDSPPowerState(ctx->Bus.Context, PowerDeviceD0);
    if (!NT_SUCCESS(status)) {
        Logf(ctx, "SetDSPPowerState(D0) failed %08x", status);
        return status;
    }
    ctx->PoweredD0 = TRUE;

    SetGprocen(ctx, TRUE);

    PVOID fw = NULL;
    ULONG fwSize = 0;
    status = LoadFile(ctx, L"sof-glk.ri", &fw, &fwSize);
    if (!NT_SUCCESS(status))
        return status;

    struct sof_hal hal;
    RtlZeroMemory(&hal, sizeof(hal));
    hal.ctx = ctx;
    hal.read32 = HalRead32;
    hal.write32 = HalWrite32;
    hal.delay_us = HalDelayUs;
    hal.log = HalLog;
    hal.cl_prepare = HalClPrepare;
    hal.cl_trigger = HalClTrigger;
    hal.cl_cleanup = HalClCleanup;
    sof_dsp_init(&ctx->Dsp, &hal);

    Logf(ctx, "pre-boot: adspcs %08x ppctl %08x rom_status %08x", HalRead32(ctx, CAVS_REG_ADSPCS),
         READ_REGISTER_ULONG((volatile ULONG *)(ctx->Ppcap + ADSP_PP_PPCTL)),
         HalRead32(ctx, CAVS_SRAM_REG_ROM_STATUS));

    int ret = sof_dsp_boot(&ctx->Dsp, fw, fwSize);
    ExFreePoolWithTag(fw, OSOF_POOL_TAG);

    if (ret != SOF_OK) {
        Logf(ctx, "SOF boot failed: %d at stage %s", ret, sof_stage_name(ctx->Dsp.stage));
        return STATUS_DEVICE_NOT_READY;
    }

    // Prove the host->DSP->host IPC path with a harmless message: the
    // firmware answers PM_CTX_SIZE with an empty success reply.
    struct sof_ipc_cmd_hdr ping;
    ping.size = sizeof(ping);
    ping.cmd = SOF_IPC_GLB_PM_MSG | SOF_IPC_PM_CTX_SIZE;
    struct sof_ipc_reply reply;
    RtlZeroMemory(&reply, sizeof(reply));
    ctx->IpcPing = sof_ipc3_tx(&ctx->Dsp, &ping, sizeof(ping), &reply, sizeof(reply), 100000);
    Logf(ctx, "IPC ping: result %d, reply cmd %08x size %u", ctx->IpcPing, reply.hdr.cmd, reply.hdr.size);

    SetUpSpeakerPipeline(ctx);
    return STATUS_SUCCESS;
}

static void StopDsp(POSOF_CONTEXT ctx)
{
    if (ctx->ActiveStream) {
        LockIpc(ctx);
        if (ctx->ActiveStream)
            StreamRelease(ctx->ActiveStream);
        UnlockIpc(ctx);
    }
    FreeTopology(ctx);
    if (!ctx->HaveBus)
        return;
    if (ctx->Dsp.hal.read32)
        sof_dsp_power_down(&ctx->Dsp);
    HalClCleanup(ctx);
    if (ctx->GprocEnabled)
        SetGprocen(ctx, FALSE);
    if (ctx->PoweredD0) {
        ctx->Bus.SetDSPPowerState(ctx->Bus.Context, PowerDeviceD3);
        ctx->PoweredD0 = FALSE;
    }
    if (ctx->Bus.InterfaceDereference)
        ctx->Bus.InterfaceDereference(ctx->Bus.Context);
    ctx->HaveBus = FALSE;
}

static NTSTATUS StartDevice(PDEVICE_OBJECT DeviceObject, PIRP Irp, PRESOURCELIST ResourceList)
{
    PAGED_CODE();

    POSOF_CONTEXT ctx = GetContext(DeviceObject);
    ctx->LogLen = 0;
    ctx->IpcPing = OSOF_NOT_RUN;
    ctx->TplgStatus = OSOF_NOT_RUN;
    ctx->SpkPipeStatus = OSOF_NOT_RUN;
    ctx->BeepStatus = OSOF_NOT_RUN;
    ctx->EndpointStatus = OSOF_NOT_RUN;
    ctx->StreamStarts = 0;
    ctx->StreamLastError = 0;
    RtlZeroMemory(&ctx->SpkPipe, sizeof(ctx->SpkPipe));
    Logf(ctx, "OpenSOF Audio starting (milestone 3: Speakers endpoint)");

    NTSTATUS bootStatus = BootDsp(ctx);
    ctx->BootStatus = bootStatus;

    if (NT_SUCCESS(bootStatus) && ctx->SpkPipeStatus == SOF_OK && !ctx->EndpointsInstalled) {
        ctx->EndpointStatus = OsofInstallSubdevices(DeviceObject, Irp, ResourceList, ctx);
        ctx->EndpointsInstalled = NT_SUCCESS(ctx->EndpointStatus);
        Logf(ctx, "Speakers endpoint: %08x", ctx->EndpointStatus);
    }
    WriteDiagnostics(ctx, bootStatus);

    if (!NT_SUCCESS(bootStatus)) {
        // Keep the device started so the diagnostics can be read and the
        // driver can be updated without a reboot. Release the hardware.
        StopDsp(ctx);
    }
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// Driver entry / PnP
// ---------------------------------------------------------------------------

static DRIVER_ADD_DEVICE AddDevice;
static DRIVER_DISPATCH PnpHandler;
static DRIVER_UNLOAD DriverUnload;
static PDRIVER_UNLOAD g_PortclsUnload;

static NTSTATUS AddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT PhysicalDeviceObject)
{
    PAGED_CODE();
    NTSTATUS status = PcAddAdapterDevice(DriverObject, PhysicalDeviceObject, (PCPFNSTARTDEVICE)StartDevice,
                                         4, PORT_CLASS_DEVICE_EXTENSION_SIZE + sizeof(OSOF_CONTEXT));
    if (!NT_SUCCESS(status))
        return status;

    // PcAddAdapterDevice attaches the new FDO to the top of the PDO's stack
    PDEVICE_OBJECT fdo = PhysicalDeviceObject->AttachedDevice;
    while (fdo && fdo->DriverObject != DriverObject)
        fdo = fdo->AttachedDevice;
    if (!fdo)
        return STATUS_UNSUCCESSFUL;

    POSOF_CONTEXT ctx = GetContext(fdo);
    RtlZeroMemory(ctx, sizeof(*ctx));
    ctx->Pdo = PhysicalDeviceObject;
    KeInitializeMutex(&ctx->IpcLock, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS PnpHandler(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    switch (sl->MinorFunction) {
    case IRP_MN_STOP_DEVICE:
    case IRP_MN_SURPRISE_REMOVAL:
    case IRP_MN_REMOVE_DEVICE:
        StopDsp(GetContext(DeviceObject));
        break;
    default:
        break;
    }
    return PcDispatchIrp(DeviceObject, Irp);
}

static void DriverUnload(PDRIVER_OBJECT DriverObject)
{
    if (g_PortclsUnload)
        g_PortclsUnload(DriverObject);
}

extern "C" DRIVER_INITIALIZE DriverEntry;

extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NTSTATUS status = PcInitializeAdapterDriver(DriverObject, RegistryPath, (PDRIVER_ADD_DEVICE)AddDevice);
    if (!NT_SUCCESS(status))
        return status;
    DriverObject->MajorFunction[IRP_MJ_PNP] = PnpHandler;
    g_PortclsUnload = DriverObject->DriverUnload;
    DriverObject->DriverUnload = DriverUnload;
    DbgPrintEx(DPFLTR_IHVAUDIO_ID, DPFLTR_ERROR_LEVEL, "opensof: driver loaded\n");
    return STATUS_SUCCESS;
}
