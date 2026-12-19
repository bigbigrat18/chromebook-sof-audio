// SPDX-License-Identifier: BSD-3-Clause
//
// Glue between the PortCls WaveRT miniport (wavert.cpp) and the DSP side
// (opensofaudio.cpp). The miniport never touches IPC or the bus directly.

#pragma once

#include <ntddk.h>
#include <ks.h>

typedef struct _OSOF_STREAM OSOF_STREAM, *POSOF_STREAM;

// Fixed format for now, both directions: what the host components of the
// pipelines are fed with / produce.
#define OSOF_RATE 48000
#define OSOF_CHANNELS 2
#define OSOF_BITS 16

// Open the render (speakers/headphones) or capture (internal/headset mic)
// stream: grabs an HDA host DMA stream from the bus. `adapter` is the
// context passed to OsofInstallSubdevices. One stream per direction.
NTSTATUS OsofStreamOpen(PVOID adapter, BOOLEAN capture, POSOF_STREAM *stream);

// Point the host DMA at a physically contiguous buffer and send PCM_PARAMS.
NTSTATUS OsofStreamSetBuffer(POSOF_STREAM stream, PHYSICAL_ADDRESS pa, ULONG size);

// Drop the buffer (PCM_FREE, stream cleanup).
void OsofStreamClearBuffer(POSOF_STREAM stream);

// KSSTATE transitions: RUN starts DMA + firmware (+ speaker amp), PAUSE
// pauses, STOP stops and rewinds the position to 0.
NTSTATUS OsofStreamSetState(POSOF_STREAM stream, KSSTATE state);

// Byte offset of the DMA in the buffer. Callable at DISPATCH_LEVEL.
ULONG OsofStreamPosition(POSOF_STREAM stream);

// Diagnostics: loudest sample seen in the buffer while it ran (capture).
void OsofStreamNotePeak(POSOF_STREAM stream, ULONG peak);

void OsofStreamClose(POSOF_STREAM stream);

// wavert.cpp: create, register and connect the "Wave" + "Topology"
// subdevices (render) and, with `capture`, "WaveCapture" +
// "TopologyCapture". Returns the render result; the capture one goes to
// *captureStatus (a failed capture pair leaves render working).
NTSTATUS OsofInstallSubdevices(PDEVICE_OBJECT DeviceObject, PIRP Irp, PRESOURCELIST ResourceList,
                               PVOID adapter, BOOLEAN capture, NTSTATUS *captureStatus);
