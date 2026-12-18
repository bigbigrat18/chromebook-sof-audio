// SPDX-License-Identifier: BSD-3-Clause
//
// Headset jack detection.
//
// CoolStar's DA7219 codec driver reports plug/unplug as a HID input report
// on a vendor-defined collection (VID 2DCF, PID 7219, usage page FF00):
//   [0] report id 2, [1] control code 1 (jack type), [2] jack type
// where the jack type is 0 (nothing) or 3 (headset: headphones + mic).
// A system thread finds that collection, keeps a read pending on it and
// calls back on every change.

#pragma once

#include <ntddk.h>

#define OSOF_JACK_HEADPHONE 0x1
#define OSOF_JACK_MICROPHONE 0x2

typedef struct _OSOF_JACK OSOF_JACK, *POSOF_JACK;

// Called at PASSIVE_LEVEL from the jack thread.
typedef void (*OSOF_JACK_CHANGED)(PVOID ctx, ULONG jackType);
typedef void (*OSOF_JACK_LOG)(PVOID ctx, const char *line);

NTSTATUS OsofJackStart(PDRIVER_OBJECT driver, OSOF_JACK_CHANGED changed, OSOF_JACK_LOG log, PVOID ctx,
                       POSOF_JACK *out);

// Stops the thread and waits for it. PASSIVE_LEVEL.
void OsofJackStop(POSOF_JACK jack);

// TRUE once the DA7219 HID collection is open.
BOOLEAN OsofJackConnected(POSOF_JACK jack);
