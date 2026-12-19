// SPDX-License-Identifier: BSD-3-Clause
//
// Headset jack detection through the DA7219 HID collection, see
// opensof_jack.h.

#include <ntddk.h>
#include <ntstrsafe.h>
#include <initguid.h>
#include <wdmguid.h>
#include <hidclass.h>
#include <hidusage.h>
#include <hidpi.h>

#include "opensof_jack.h"

#define JACK_TAG 'kJSO'
#define DA7219_HID_VID 0x2DCF
#define DA7219_HID_PID 0x7219
#define DA7219_VENDOR_PAGE 0xFF00
#define DA7219_REPORT_SPECKEYS 0x02
#define DA7219_CODE_JACK_TYPE 0x01
#define JACK_REPORT_MAX 64

// exported by ntoskrnl, declared in ntifs.h (which this file doesn't use)
extern "C" NTSYSAPI NTSTATUS NTAPI ZwCreateEvent(PHANDLE EventHandle, ACCESS_MASK DesiredAccess,
                                                 POBJECT_ATTRIBUTES ObjectAttributes, EVENT_TYPE EventType,
                                                 BOOLEAN InitialState);

struct _OSOF_JACK {
    OSOF_JACK_CHANGED Changed;
    OSOF_JACK_LOG Log;
    PVOID Ctx;
    PVOID PnpEntry;
    KEVENT Stop;
    KEVENT Rescan;
    PKTHREAD Thread;
    volatile LONG Connected;
    PUCHAR Report;  // nonpaged read buffer
    IO_STATUS_BLOCK Iosb;  // outlives any I/O this thread issues
};

static void JackLogf(POSOF_JACK j, const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    RtlStringCbVPrintfA(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (j->Log)
        j->Log(j->Ctx, line);
}

// IOCTL on a handle opened for overlapped I/O: wait for it here. HID
// class answers the collection IOCTLs itself, without the device.
static NTSTATUS SyncIoctl(POSOF_JACK j, HANDLE h, HANDLE evt, PKEVENT evtObj, ULONG code, PVOID out,
                          ULONG outLen)
{
    KeClearEvent(evtObj);
    NTSTATUS status = ZwDeviceIoControlFile(h, evt, NULL, NULL, &j->Iosb, code, NULL, 0, out, outLen);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(evtObj, Executive, KernelMode, FALSE, NULL);
        status = j->Iosb.Status;
    }
    return status;
}

// Is this open HID collection the DA7219 vendor collection? Returns its
// input report length, or 0.
static ULONG ProbeCollection(POSOF_JACK j, HANDLE h, HANDLE evt, PKEVENT evtObj)
{
    HID_COLLECTION_INFORMATION info;
    RtlZeroMemory(&info, sizeof(info));
    NTSTATUS status = SyncIoctl(j, h, evt, evtObj, IOCTL_HID_GET_COLLECTION_INFORMATION, &info, sizeof(info));
    if (!NT_SUCCESS(status) || info.VendorID != DA7219_HID_VID || info.ProductID != DA7219_HID_PID)
        return 0;
    if (info.DescriptorSize == 0 || info.DescriptorSize > 64 * 1024)
        return 0;

    PVOID ppd = ExAllocatePool2(POOL_FLAG_NON_PAGED, info.DescriptorSize, JACK_TAG);
    if (!ppd)
        return 0;
    ULONG len = 0;
    status = SyncIoctl(j, h, evt, evtObj, IOCTL_HID_GET_COLLECTION_DESCRIPTOR, ppd, info.DescriptorSize);
    if (NT_SUCCESS(status)) {
        HIDP_CAPS caps;
        RtlZeroMemory(&caps, sizeof(caps));
        if (HidP_GetCaps((PHIDP_PREPARSED_DATA)ppd, &caps) == HIDP_STATUS_SUCCESS &&
            caps.UsagePage == DA7219_VENDOR_PAGE && caps.InputReportByteLength >= 3)
            len = caps.InputReportByteLength;
    }
    ExFreePoolWithTag(ppd, JACK_TAG);
    return len;
}

// Walk the present HID interfaces and open the DA7219 vendor collection.
static HANDLE FindDa7219(POSOF_JACK j, HANDLE evt, PKEVENT evtObj, ULONG *reportLen)
{
    PWSTR list = NULL;
    NTSTATUS status = IoGetDeviceInterfaces(&GUID_DEVINTERFACE_HID, NULL, 0, &list);
    if (!NT_SUCCESS(status) || !list)
        return NULL;

    HANDLE found = NULL;
    for (PWSTR name = list; *name && !found; name += wcslen(name) + 1) {
        UNICODE_STRING us;
        RtlInitUnicodeString(&us, name);
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, &us, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        HANDLE h = NULL;
        IO_STATUS_BLOCK iosb;
        // no FILE_SYNCHRONOUS_IO_*: reads stay cancellable from this thread
        status = ZwCreateFile(&h, GENERIC_READ, &oa, &iosb, NULL, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              FILE_OPEN, FILE_NON_DIRECTORY_FILE, NULL, 0);
        if (!NT_SUCCESS(status))
            continue;  // e.g. keyboards, which the system opens exclusively
        ULONG len = ProbeCollection(j, h, evt, evtObj);
        if (len) {
            found = h;
            *reportLen = len < JACK_REPORT_MAX ? len : JACK_REPORT_MAX;
            JackLogf(j, "jack: DA7219 HID collection found (report %u bytes)", len);
        } else {
            ZwClose(h);
        }
    }
    ExFreePool(list);
    return found;
}

// Read reports until stopped (TRUE, a read may still be pending) or the
// device goes away (FALSE).
static BOOLEAN ReadLoop(POSOF_JACK j, HANDLE h, HANDLE evt, PKEVENT evtObj, ULONG reportLen)
{
    PVOID waits[2] = {&j->Stop, evtObj};
    for (;;) {
        LARGE_INTEGER offset;
        offset.QuadPart = 0;
        KeClearEvent(evtObj);
        RtlZeroMemory(j->Report, JACK_REPORT_MAX);
        NTSTATUS status = ZwReadFile(h, evt, NULL, NULL, &j->Iosb, j->Report, reportLen, &offset, NULL);
        if (status == STATUS_PENDING) {
            NTSTATUS w = KeWaitForMultipleObjects(2, waits, WaitAny, Executive, KernelMode, FALSE, NULL, NULL);
            if (w == STATUS_WAIT_0)
                return TRUE;
            status = j->Iosb.Status;
        }
        if (!NT_SUCCESS(status)) {
            JackLogf(j, "jack: HID read failed %08x", status);
            return FALSE;
        }
        if (j->Report[0] == DA7219_REPORT_SPECKEYS && j->Report[1] == DA7219_CODE_JACK_TYPE) {
            ULONG type = j->Report[2];
            JackLogf(j, "jack: type %u", type);
            j->Changed(j->Ctx, type);
        }
    }
}

static KSTART_ROUTINE JackThread;
static void JackThread(PVOID p)
{
    POSOF_JACK j = (POSOF_JACK)p;
    HANDLE evt = NULL;
    PKEVENT evtObj = NULL;
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS status = ZwCreateEvent(&evt, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE);
    if (NT_SUCCESS(status))
        status = ObReferenceObjectByHandle(evt, EVENT_ALL_ACCESS, *ExEventObjectType, KernelMode,
                                           (PVOID *)&evtObj, NULL);
    if (!NT_SUCCESS(status)) {
        JackLogf(j, "jack: no event: %08x", status);
        goto out;
    }

    for (;;) {
        KeClearEvent(&j->Rescan);
        ULONG reportLen = 0;
        HANDLE h = FindDa7219(j, evt, evtObj, &reportLen);
        if (!h) {
            // wait for a new HID interface (or for the driver to stop)
            PVOID waits[2] = {&j->Stop, &j->Rescan};
            if (KeWaitForMultipleObjects(2, waits, WaitAny, Executive, KernelMode, FALSE, NULL, NULL) ==
                STATUS_WAIT_0)
                break;
            continue;
        }
        InterlockedExchange(&j->Connected, 1);
        BOOLEAN stopped = ReadLoop(j, h, evt, evtObj, reportLen);
        InterlockedExchange(&j->Connected, 0);
        // closing the handle makes HID class complete the pending read;
        // whatever is left is cancelled when this thread exits, which
        // happens before OsofJackStop frees j
        ZwClose(h);
        if (stopped) {
            LARGE_INTEGER t;
            t.QuadPart = -10LL * 1000 * 1000;  // 1 s
            KeWaitForSingleObject(evtObj, Executive, KernelMode, FALSE, &t);
            break;
        }
        j->Changed(j->Ctx, 0);  // codec went away: treat as unplugged
        // avoid spinning if the device fails reads but stays present
        LARGE_INTEGER t;
        t.QuadPart = -10LL * 1000 * 1000;
        if (KeWaitForSingleObject(&j->Stop, Executive, KernelMode, FALSE, &t) == STATUS_SUCCESS)
            break;
    }

out:
    if (evtObj)
        ObDereferenceObject(evtObj);
    if (evt)
        ZwClose(evt);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static DRIVER_NOTIFICATION_CALLBACK_ROUTINE InterfaceArrival;
static NTSTATUS InterfaceArrival(PVOID notification, PVOID context)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION n = (PDEVICE_INTERFACE_CHANGE_NOTIFICATION)notification;
    if (IsEqualGUID(n->Event, GUID_DEVICE_INTERFACE_ARRIVAL))
        KeSetEvent(&((POSOF_JACK)context)->Rescan, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

NTSTATUS OsofJackStart(PDRIVER_OBJECT driver, OSOF_JACK_CHANGED changed, OSOF_JACK_LOG log, PVOID ctx,
                       POSOF_JACK *out)
{
    *out = NULL;
    POSOF_JACK j = (POSOF_JACK)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*j), JACK_TAG);
    if (!j)
        return STATUS_INSUFFICIENT_RESOURCES;
    j->Report = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, JACK_REPORT_MAX, JACK_TAG);
    if (!j->Report) {
        ExFreePoolWithTag(j, JACK_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    j->Changed = changed;
    j->Log = log;
    j->Ctx = ctx;
    KeInitializeEvent(&j->Stop, NotificationEvent, FALSE);
    KeInitializeEvent(&j->Rescan, NotificationEvent, FALSE);

    NTSTATUS status = IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange, 0,
                                                     (PVOID)&GUID_DEVINTERFACE_HID, driver, InterfaceArrival, j,
                                                     &j->PnpEntry);
    if (!NT_SUCCESS(status)) {
        JackLogf(j, "jack: PnP notification failed %08x", status);
        j->PnpEntry = NULL;  // still try the interfaces present now
    }

    HANDLE th = NULL;
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    status = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, &oa, NULL, NULL, JackThread, j);
    if (NT_SUCCESS(status)) {
        status = ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&j->Thread,
                                           NULL);
        ZwClose(th);
        if (!NT_SUCCESS(status)) {
            // cannot wait for it: make it exit; j is leaked on purpose
            // because the thread may still be running on it
            if (j->PnpEntry)
                IoUnregisterPlugPlayNotificationEx(j->PnpEntry);
            KeSetEvent(&j->Stop, IO_NO_INCREMENT, FALSE);
            return status;
        }
    }
    if (!NT_SUCCESS(status)) {
        if (j->PnpEntry)
            IoUnregisterPlugPlayNotificationEx(j->PnpEntry);
        ExFreePoolWithTag(j->Report, JACK_TAG);
        ExFreePoolWithTag(j, JACK_TAG);
        return status;
    }
    *out = j;
    return STATUS_SUCCESS;
}

void OsofJackStop(POSOF_JACK j)
{
    if (!j)
        return;
    if (j->PnpEntry)
        IoUnregisterPlugPlayNotificationEx(j->PnpEntry);  // waits for running callbacks
    KeSetEvent(&j->Stop, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(j->Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(j->Thread);
    ExFreePoolWithTag(j->Report, JACK_TAG);
    ExFreePoolWithTag(j, JACK_TAG);
}

BOOLEAN OsofJackConnected(POSOF_JACK j)
{
    return j && j->Connected ? TRUE : FALSE;
}
