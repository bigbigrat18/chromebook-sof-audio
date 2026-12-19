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

// Allocate the audio buffer as DMA memory of the HDA controller (a common
// buffer from its DMA adapter, so the IOMMU maps it), point the host DMA at
// it and send PCM_PARAMS. *mdl describes it for PortCls and stays owned by
// the stream.
NTSTATUS OsofStreamAllocBuffer(POSOF_STREAM stream, ULONG size, PMDL *mdl);

// Stop DMA, PCM_FREE, free the buffer. Also done by OsofStreamClose.
void OsofStreamFreeBuffer(POSOF_STREAM stream);

// KSSTATE transitions: RUN starts DMA + firmware (+ speaker amp), PAUSE
// pauses, STOP stops and rewinds the position to 0.
NTSTATUS OsofStreamSetState(POSOF_STREAM stream, KSSTATE state);

// Byte offset of the DMA in the buffer. Callable at DISPATCH_LEVEL.
ULONG OsofStreamPosition(POSOF_STREAM stream);

// Diagnostics: loudest sample seen in the buffer while it ran (capture).
void OsofStreamNotePeak(POSOF_STREAM stream, ULONG peak);

void OsofStreamClose(POSOF_STREAM stream);

// Sleep / wake of the DSP side, called from the adapter power manager.
void OsofPowerDown(PVOID adapter);
void OsofPowerUp(PVOID adapter);

// wavert.cpp: register the adapter power manager (IAdapterPowerManagement)
// that calls OsofPowerDown/OsofPowerUp on device power changes.
NTSTATUS OsofRegisterPower(PDEVICE_OBJECT DeviceObject, PVOID adapter);

// wavert.cpp: create, register and connect the "Wave" + "Topology"
// subdevices (render) and, with `capture`, "WaveCapture" +
// "TopologyCapture". Returns the render result; the capture one goes to
// *captureStatus (a failed capture pair leaves render working).
NTSTATUS OsofInstallSubdevices(PDEVICE_OBJECT DeviceObject, PIRP Irp, PRESOURCELIST ResourceList,
                               PVOID adapter, BOOLEAN capture, NTSTATUS *captureStatus);
