// SPDX-License-Identifier: BSD-3-Clause
//
// Interface exposed by CoolStar's sklhdaudbus HD Audio bus driver to the
// Audio DSP child device (hardware ID CSAUDIO\ADSP&CTLR_VEN_xxxx&CTLR_DEV_xxxx).
//
// This must stay binary compatible with sklhdaudbus/adsp.h from
// https://github.com/coolstar/sklhdaudbus (Copyright 2024 CoolStar,
// BSD-3-Clause). Only the layout is reproduced here.

#pragma once

#include <ntddk.h>
#include <hdaudio.h>

// {752A2CAE-3455-4D18-A184-8B34B22632CE}
DEFINE_GUID(GUID_ADSP_BUS_INTERFACE,
    0x752a2cae, 0x3455, 0x4d18, 0xa1, 0x84, 0x8b, 0x34, 0xb2, 0x26, 0x32, 0xce);

#define ADSP_BUS_INTERFACE_VERSION 1

// Same layout as sklhdaudbus' _PCI_BAR
typedef struct _ADSP_PCI_BAR {
    union {
        PVOID Base;
        UINT8 *baseptr;
    } Base;
    ULONG Len;
} ADSP_PCI_BAR, *PADSP_PCI_BAR;

typedef struct _ADSP_NHLT_INFO {
    PVOID nhlt;
    UINT64 nhltSz;
} ADSP_NHLT_INFO, *PADSP_NHLT_INFO;

// Blob returned in ADSP_NHLT_INFO when ACPI has no NHLT but has a _DSD with
// SOF topology names (sklhdaudbus/sof-tplg.h).
#define ADSP_SOFTPLG_MAGIC '$SOF'
typedef struct _ADSP_SOF_TPLG {
    UINT32 magic;
    UINT32 length;
    char speaker_tplg[32];
    char hp_tplg[32];
    char dmic_tplg[32];
} ADSP_SOF_TPLG, *PADSP_SOF_TPLG;

typedef NTSTATUS (*PADSP_GET_RESOURCES)(PVOID Context, PADSP_PCI_BAR HdaBar, PADSP_PCI_BAR AdspBar,
                                        PVOID *Ppcap, PADSP_NHLT_INFO NhltInfo,
                                        BUS_INTERFACE_STANDARD *PciConfig);
typedef NTSTATUS (*PADSP_SET_POWER_STATE)(PVOID Context, DEVICE_POWER_STATE NewPowerState);
typedef BOOL (*PADSP_INTERRUPT_CALLBACK)(PVOID CallbackContext);
typedef NTSTATUS (*PADSP_REGISTER_INTERRUPT)(PVOID Context, PADSP_INTERRUPT_CALLBACK Callback,
                                             PVOID CallbackContext);
typedef NTSTATUS (*PADSP_UNREGISTER_INTERRUPT)(PVOID Context);
typedef NTSTATUS (*PADSP_GET_STREAM)(PVOID Context, HDAUDIO_STREAM_FORMAT StreamFormat,
                                     PHANDLE Handle, UINT8 *StreamTag);
typedef NTSTATUS (*PADSP_FREE_STREAM)(PVOID Context, HANDLE Handle);
typedef NTSTATUS (*PADSP_PREPARE_STREAM)(PVOID Context, HANDLE Handle, unsigned int ByteSize,
                                         int NumBlocks, PVOID *BdlBuf);
typedef NTSTATUS (*PADSP_CLEANUP_STREAM)(PVOID Context, HANDLE Handle);
typedef UINT32 (*PADSP_STREAM_POSITION)(PVOID Context, HANDLE Handle);
typedef void (*PADSP_START_STOP_STREAM)(PVOID Context, HANDLE Handle, BOOL Start);
typedef void (*PADSP_ENABLE_SPIB)(PVOID Context, HANDLE Handle, UINT32 Value);
typedef void (*PADSP_DISABLE_SPIB)(PVOID Context, HANDLE Handle);

typedef struct _ADSP_BUS_INTERFACE {
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;

    UINT16 CtlrDevId;
    PADSP_GET_RESOURCES GetResources;
    PADSP_SET_POWER_STATE SetDSPPowerState;
    PADSP_REGISTER_INTERRUPT RegisterInterrupt;
    PADSP_UNREGISTER_INTERRUPT UnregisterInterrupt;
    PADSP_GET_STREAM GetRenderStream;
    PADSP_GET_STREAM GetCaptureStream;
    PADSP_FREE_STREAM FreeStream;
    PADSP_PREPARE_STREAM PrepareDSP;
    PADSP_CLEANUP_STREAM CleanupDSP;
    PADSP_START_STOP_STREAM TriggerDSP;
    PADSP_STREAM_POSITION StreamPosition;
    PADSP_ENABLE_SPIB DSPEnableSPIB;
    PADSP_DISABLE_SPIB DSPDisableSPIB;
} ADSP_BUS_INTERFACE, *PADSP_BUS_INTERFACE;

// HDA buffer descriptor list entry (sklhdaudbus HDAC_BDLENTRY)
typedef struct _ADSP_BDL_ENTRY {
    UINT32 lowAddr;
    UINT32 highAddr;
    UINT32 len;
    UINT32 ioc;
} ADSP_BDL_ENTRY, *PADSP_BDL_ENTRY;

// Processing pipe capability registers, relative to the PPCAP pointer
#define ADSP_PP_PPCTL 0x04
#define ADSP_PPCTL_PIE (1u << 31)
#define ADSP_PPCTL_GPROCEN (1u << 30)
