// SPDX-License-Identifier: BSD-3-Clause
//
// Glue between the PortCls WaveRT miniport (wavert.cpp) and the DSP side
// (opensofaudio.cpp). The miniport never touches IPC or the bus directly.

#pragma once

#include <ntddk.h>
#include <ks.h>

typedef struct _OSOF_STREAM OSOF_STREAM, *POSOF_STREAM;

// Fixed speaker format for now: what the speaker pipeline's host
// component (PCM 0) is fed with.
#define OSOF_SPK_RATE 48000
#define OSOF_SPK_CHANNELS 2
#define OSOF_SPK_BITS 16

// Open the speaker playback stream: grabs an HDA host DMA stream from the
// bus. `adapter` is the context passed to OsofInstallSubdevices.
NTSTATUS OsofStreamOpen(PVOID adapter, POSOF_STREAM *stream);

// Point the host DMA at a physically contiguous buffer and send PCM_PARAMS.
NTSTATUS OsofStreamSetBuffer(POSOF_STREAM stream, PHYSICAL_ADDRESS pa, ULONG size);

// Drop the buffer (PCM_FREE, stream cleanup).
void OsofStreamClearBuffer(POSOF_STREAM stream);

// KSSTATE transitions: RUN starts DMA + firmware + amp, PAUSE pauses,
// STOP stops and rewinds the position to 0.
NTSTATUS OsofStreamSetState(POSOF_STREAM stream, KSSTATE state);

// Byte offset of the DMA in the buffer. Callable at DISPATCH_LEVEL.
ULONG OsofStreamPosition(POSOF_STREAM stream);

void OsofStreamClose(POSOF_STREAM stream);

// wavert.cpp: create and register the "Wave" and "Topology" subdevices
// and connect them.
NTSTATUS OsofInstallSubdevices(PDEVICE_OBJECT DeviceObject, PIRP Irp, PRESOURCELIST ResourceList,
                               PVOID adapter);
