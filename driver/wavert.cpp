// SPDX-License-Identifier: BSD-3-Clause
//
// PortCls WaveRT + topology miniports for the speaker endpoint.
//
//   Wave filter:      [0] render sink pin (48 kHz, 16-bit, stereo PCM)
//                      -> [1] bridge pin
//   Topology filter:  [0] bridge pin -> [1] bridge pin, category Speaker
//
// The wave bridge pin is physically connected to topology pin 0, which is
// what makes Windows build a "Speakers" render endpoint. All DSP work goes
// through opensof_stream.h.

#include <ntddk.h>
#include <portcls.h>
#include <ksmedia.h>

#include "opensof_stream.h"

#define OSOF_RT_TAG 'tRSO'

// ---------------------------------------------------------------------------
// tiny allocation helpers (no global operator new in the kernel)
// ---------------------------------------------------------------------------

struct OsofNewTag {};
inline void *operator new(size_t, void *where, OsofNewTag) { return where; }
inline void operator delete(void *, void *, OsofNewTag) {}

// The compiler references the sized global delete from deleting destructors
// in the interface vtables. We never delete through it (OsofDelete frees),
// but it must exist for the link.
void __cdecl operator delete(void *p, size_t)
{
    if (p)
        ExFreePoolWithTag(p, OSOF_RT_TAG);
}

template <class T, class A> static T *OsofNew(A arg)
{
    void *mem = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(T), OSOF_RT_TAG);
    return mem ? new (mem, OsofNewTag{}) T(arg) : NULL;
}

template <class T> static void OsofDelete(T *p)
{
    p->~T();
    ExFreePoolWithTag(p, OSOF_RT_TAG);
}

// ---------------------------------------------------------------------------
// descriptors
// ---------------------------------------------------------------------------

static KSDATARANGE_AUDIO g_StreamRanges[] = {
    {
        {sizeof(KSDATARANGE_AUDIO), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
         STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM), STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX)},
        OSOF_SPK_CHANNELS,
        OSOF_SPK_BITS,
        OSOF_SPK_BITS,
        OSOF_SPK_RATE,
        OSOF_SPK_RATE,
    },
};
static PKSDATARANGE g_StreamRangePtrs[] = {PKSDATARANGE(&g_StreamRanges[0])};

static KSDATARANGE g_BridgeRanges[] = {
    {sizeof(KSDATARANGE), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
     STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG), STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE)},
};
static PKSDATARANGE g_BridgeRangePtrs[] = {&g_BridgeRanges[0]};

static PCPIN_DESCRIPTOR g_WavePins[] = {
    // 0: render stream from the audio engine
    {1, 1, 0, NULL,
     {0, NULL, 0, NULL, SIZEOF_ARRAY(g_StreamRangePtrs), g_StreamRangePtrs, KSPIN_DATAFLOW_IN,
      KSPIN_COMMUNICATION_SINK, &KSCATEGORY_AUDIO, NULL, 0}},
    // 1: bridge to the topology filter
    {0, 0, 0, NULL,
     {0, NULL, 0, NULL, SIZEOF_ARRAY(g_BridgeRangePtrs), g_BridgeRangePtrs, KSPIN_DATAFLOW_OUT,
      KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, NULL, 0}},
};
static PCCONNECTION_DESCRIPTOR g_WaveConnections[] = {
    {PCFILTER_NODE, 0, PCFILTER_NODE, 1},
};
static GUID g_WaveCategories[] = {
    STATICGUIDOF(KSCATEGORY_AUDIO), STATICGUIDOF(KSCATEGORY_RENDER), STATICGUIDOF(KSCATEGORY_REALTIME)};
static PCFILTER_DESCRIPTOR g_WaveFilter = {
    0, NULL, sizeof(PCPIN_DESCRIPTOR), SIZEOF_ARRAY(g_WavePins), g_WavePins,
    sizeof(PCNODE_DESCRIPTOR), 0, NULL, SIZEOF_ARRAY(g_WaveConnections), g_WaveConnections,
    SIZEOF_ARRAY(g_WaveCategories), g_WaveCategories};

static PCPIN_DESCRIPTOR g_TopoPins[] = {
    // 0: bridge from the wave filter
    {0, 0, 0, NULL,
     {0, NULL, 0, NULL, SIZEOF_ARRAY(g_BridgeRangePtrs), g_BridgeRangePtrs, KSPIN_DATAFLOW_IN,
      KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, NULL, 0}},
    // 1: the physical speakers
    {0, 0, 0, NULL,
     {0, NULL, 0, NULL, SIZEOF_ARRAY(g_BridgeRangePtrs), g_BridgeRangePtrs, KSPIN_DATAFLOW_OUT,
      KSPIN_COMMUNICATION_NONE, &KSNODETYPE_SPEAKER, NULL, 0}},
};
static PCCONNECTION_DESCRIPTOR g_TopoConnections[] = {
    {PCFILTER_NODE, 0, PCFILTER_NODE, 1},
};
static GUID g_TopoCategories[] = {STATICGUIDOF(KSCATEGORY_AUDIO), STATICGUIDOF(KSCATEGORY_TOPOLOGY)};
static PCFILTER_DESCRIPTOR g_TopoFilter = {
    0, NULL, sizeof(PCPIN_DESCRIPTOR), SIZEOF_ARRAY(g_TopoPins), g_TopoPins,
    sizeof(PCNODE_DESCRIPTOR), 0, NULL, SIZEOF_ARRAY(g_TopoConnections), g_TopoConnections,
    SIZEOF_ARRAY(g_TopoCategories), g_TopoCategories};

// Is this the one format we play?
static BOOLEAN FormatSupported(PKSDATAFORMAT f)
{
    if (!f || f->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX) ||
        !IsEqualGUIDAligned(f->MajorFormat, KSDATAFORMAT_TYPE_AUDIO) ||
        !IsEqualGUIDAligned(f->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX))
        return FALSE;
    PWAVEFORMATEX wfx = &((PKSDATAFORMAT_WAVEFORMATEX)f)->WaveFormatEx;
    if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        if (f->FormatSize < sizeof(KSDATAFORMAT) + sizeof(WAVEFORMATEXTENSIBLE))
            return FALSE;
        PWAVEFORMATEXTENSIBLE ext = (PWAVEFORMATEXTENSIBLE)wfx;
        if (!IsEqualGUIDAligned(ext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) ||
            ext->Samples.wValidBitsPerSample != OSOF_SPK_BITS)
            return FALSE;
    } else if (wfx->wFormatTag != WAVE_FORMAT_PCM) {
        return FALSE;
    }
    return wfx->nChannels == OSOF_SPK_CHANNELS && wfx->nSamplesPerSec == OSOF_SPK_RATE &&
           wfx->wBitsPerSample == OSOF_SPK_BITS;
}

// ---------------------------------------------------------------------------
// WaveRT stream
// ---------------------------------------------------------------------------

class COsofStream : public IMiniportWaveRTStream
{
public:
    explicit COsofStream(POSOF_STREAM s) : m_Ref(1), m_Stream(s), m_PortStream(NULL), m_Mdl(NULL) {}

    STDMETHODIMP_(NTSTATUS) QueryInterface(REFIID riid, PVOID *ppv)
    {
        if (IsEqualGUIDAligned(riid, IID_IUnknown) || IsEqualGUIDAligned(riid, IID_IMiniportWaveRTStream)) {
            *ppv = PVOID(PMINIPORTWAVERTSTREAM(this));
            AddRef();
            return STATUS_SUCCESS;
        }
        *ppv = NULL;
        return STATUS_INVALID_PARAMETER;
    }
    STDMETHODIMP_(ULONG) AddRef() { return (ULONG)InterlockedIncrement(&m_Ref); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG r = InterlockedDecrement(&m_Ref);
        if (r == 0)
            OsofDelete(this);
        return (ULONG)r;
    }

    void Attach(PPORTWAVERTSTREAM ps)
    {
        m_PortStream = ps;
        ps->AddRef();
    }

    STDMETHODIMP_(NTSTATUS) SetFormat(PKSDATAFORMAT DataFormat)
    {
        return FormatSupported(DataFormat) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
    }

    STDMETHODIMP_(NTSTATUS) SetState(KSSTATE State) { return OsofStreamSetState(m_Stream, State); }

    STDMETHODIMP_(NTSTATUS) GetPosition(PKSAUDIO_POSITION Position)
    {
        ULONG pos = OsofStreamPosition(m_Stream);
        Position->PlayOffset = pos;
        Position->WriteOffset = pos;
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(NTSTATUS) AllocateAudioBuffer(ULONG RequestedSize, PMDL *AudioBufferMdl, ULONG *ActualSize,
                                                ULONG *OffsetFromFirstPage, MEMORY_CACHING_TYPE *CacheType)
    {
        // two equal BDL halves, each a multiple of 128 bytes (and of the 4-byte frame)
        ULONG size = (RequestedSize + 255) & ~255u;
        if (size < 1024)
            size = 1024;
        PHYSICAL_ADDRESS low, high;
        low.QuadPart = 0;
        high.QuadPart = 0xFFFFFFFF;
        PMDL mdl = m_PortStream->AllocateContiguousPagesForMdl(low, high, size);
        if (!mdl)
            return STATUS_INSUFFICIENT_RESOURCES;
        PHYSICAL_ADDRESS pa = m_PortStream->GetPhysicalPageAddress(mdl, 0);
        NTSTATUS status = OsofStreamSetBuffer(m_Stream, pa, size);
        if (!NT_SUCCESS(status)) {
            m_PortStream->FreePagesFromMdl(mdl);
            return status;
        }
        m_Mdl = mdl;
        *AudioBufferMdl = mdl;
        *ActualSize = size;
        *OffsetFromFirstPage = 0;
        *CacheType = MmCached;
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(VOID) FreeAudioBuffer(PMDL AudioBufferMdl, ULONG BufferSize)
    {
        UNREFERENCED_PARAMETER(BufferSize);
        OsofStreamClearBuffer(m_Stream);
        if (AudioBufferMdl)
            m_PortStream->FreePagesFromMdl(AudioBufferMdl);
        m_Mdl = NULL;
    }

    STDMETHODIMP_(VOID) GetHWLatency(PKSRTAUDIO_HWLATENCY hwLatency)
    {
        hwLatency->FifoSize = 768;  // one DSP host buffer
        hwLatency->ChipsetDelay = 0;
        hwLatency->CodecDelay = 0;
    }

    STDMETHODIMP_(NTSTATUS) GetPositionRegister(PKSRTAUDIO_HWREGISTER Register)
    {
        UNREFERENCED_PARAMETER(Register);
        return STATUS_NOT_SUPPORTED;
    }

    STDMETHODIMP_(NTSTATUS) GetClockRegister(PKSRTAUDIO_HWREGISTER Register)
    {
        UNREFERENCED_PARAMETER(Register);
        return STATUS_NOT_SUPPORTED;
    }

    ~COsofStream()
    {
        if (m_Stream)
            OsofStreamClose(m_Stream);
        if (m_PortStream)
            m_PortStream->Release();
    }
private:
    LONG m_Ref;
    POSOF_STREAM m_Stream;
    PPORTWAVERTSTREAM m_PortStream;
    PMDL m_Mdl;
};

// ---------------------------------------------------------------------------
// WaveRT miniport
// ---------------------------------------------------------------------------

class COsofWave : public IMiniportWaveRT
{
public:
    explicit COsofWave(PVOID adapter) : m_Ref(1), m_Adapter(adapter) {}

    STDMETHODIMP_(NTSTATUS) QueryInterface(REFIID riid, PVOID *ppv)
    {
        if (IsEqualGUIDAligned(riid, IID_IUnknown) || IsEqualGUIDAligned(riid, IID_IMiniport) ||
            IsEqualGUIDAligned(riid, IID_IMiniportWaveRT)) {
            *ppv = PVOID(PMINIPORTWAVERT(this));
            AddRef();
            return STATUS_SUCCESS;
        }
        *ppv = NULL;
        return STATUS_INVALID_PARAMETER;
    }
    STDMETHODIMP_(ULONG) AddRef() { return (ULONG)InterlockedIncrement(&m_Ref); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG r = InterlockedDecrement(&m_Ref);
        if (r == 0)
            OsofDelete(this);
        return (ULONG)r;
    }

    STDMETHODIMP_(NTSTATUS) GetDescription(PPCFILTER_DESCRIPTOR *Description)
    {
        *Description = &g_WaveFilter;
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(NTSTATUS) DataRangeIntersection(ULONG PinId, PKSDATARANGE DataRange,
                                                  PKSDATARANGE MatchingDataRange, ULONG OutputBufferLength,
                                                  PVOID ResultantFormat, PULONG ResultantFormatLength)
    {
        UNREFERENCED_PARAMETER(PinId);
        UNREFERENCED_PARAMETER(DataRange);
        UNREFERENCED_PARAMETER(MatchingDataRange);
        UNREFERENCED_PARAMETER(OutputBufferLength);
        UNREFERENCED_PARAMETER(ResultantFormat);
        UNREFERENCED_PARAMETER(ResultantFormatLength);
        return STATUS_NOT_IMPLEMENTED;  // PortCls' default handler is fine for one fixed range
    }

    STDMETHODIMP_(NTSTATUS) Init(PUNKNOWN UnknownAdapter, PRESOURCELIST ResourceList, PPORTWAVERT Port)
    {
        UNREFERENCED_PARAMETER(UnknownAdapter);
        UNREFERENCED_PARAMETER(ResourceList);
        UNREFERENCED_PARAMETER(Port);
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(NTSTATUS) NewStream(PMINIPORTWAVERTSTREAM *Stream, PPORTWAVERTSTREAM PortStream, ULONG Pin,
                                      BOOLEAN Capture, PKSDATAFORMAT DataFormat)
    {
        *Stream = NULL;
        if (Pin != 0 || Capture)
            return STATUS_INVALID_PARAMETER;
        if (!FormatSupported(DataFormat))
            return STATUS_NO_MATCH;

        POSOF_STREAM s = NULL;
        NTSTATUS status = OsofStreamOpen(m_Adapter, &s);
        if (!NT_SUCCESS(status))
            return status;
        COsofStream *obj = OsofNew<COsofStream>(s);
        if (!obj) {
            OsofStreamClose(s);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        obj->Attach(PortStream);
        *Stream = obj;  // our reference goes to the caller
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(NTSTATUS) GetDeviceDescription(PDEVICE_DESCRIPTION DeviceDescription)
    {
        RtlZeroMemory(DeviceDescription, sizeof(*DeviceDescription));
        DeviceDescription->Version = DEVICE_DESCRIPTION_VERSION;
        DeviceDescription->Master = TRUE;
        DeviceDescription->ScatterGather = TRUE;
        DeviceDescription->Dma32BitAddresses = TRUE;
        DeviceDescription->InterfaceType = PCIBus;
        DeviceDescription->MaximumLength = 0xFFFFFFFF;
        return STATUS_SUCCESS;
    }

    ~COsofWave() {}

private:
    LONG m_Ref;
    PVOID m_Adapter;
};

// ---------------------------------------------------------------------------
// Topology miniport
// ---------------------------------------------------------------------------

class COsofTopo : public IMiniportTopology
{
public:
    explicit COsofTopo(PVOID adapter) : m_Ref(1) { UNREFERENCED_PARAMETER(adapter); }

    STDMETHODIMP_(NTSTATUS) QueryInterface(REFIID riid, PVOID *ppv)
    {
        if (IsEqualGUIDAligned(riid, IID_IUnknown) || IsEqualGUIDAligned(riid, IID_IMiniport) ||
            IsEqualGUIDAligned(riid, IID_IMiniportTopology)) {
            *ppv = PVOID(PMINIPORTTOPOLOGY(this));
            AddRef();
            return STATUS_SUCCESS;
        }
        *ppv = NULL;
        return STATUS_INVALID_PARAMETER;
    }
    STDMETHODIMP_(ULONG) AddRef() { return (ULONG)InterlockedIncrement(&m_Ref); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG r = InterlockedDecrement(&m_Ref);
        if (r == 0)
            OsofDelete(this);
        return (ULONG)r;
    }

    STDMETHODIMP_(NTSTATUS) GetDescription(PPCFILTER_DESCRIPTOR *Description)
    {
        *Description = &g_TopoFilter;
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(NTSTATUS) DataRangeIntersection(ULONG PinId, PKSDATARANGE DataRange,
                                                  PKSDATARANGE MatchingDataRange, ULONG OutputBufferLength,
                                                  PVOID ResultantFormat, PULONG ResultantFormatLength)
    {
        UNREFERENCED_PARAMETER(PinId);
        UNREFERENCED_PARAMETER(DataRange);
        UNREFERENCED_PARAMETER(MatchingDataRange);
        UNREFERENCED_PARAMETER(OutputBufferLength);
        UNREFERENCED_PARAMETER(ResultantFormat);
        UNREFERENCED_PARAMETER(ResultantFormatLength);
        return STATUS_NOT_IMPLEMENTED;
    }

    STDMETHODIMP_(NTSTATUS) Init(PUNKNOWN UnknownAdapter, PRESOURCELIST ResourceList, PPORTTOPOLOGY Port)
    {
        UNREFERENCED_PARAMETER(UnknownAdapter);
        UNREFERENCED_PARAMETER(ResourceList);
        UNREFERENCED_PARAMETER(Port);
        return STATUS_SUCCESS;
    }

    ~COsofTopo() {}

private:
    LONG m_Ref;
};

// ---------------------------------------------------------------------------
// subdevice registration
// ---------------------------------------------------------------------------

static NTSTATUS InstallSubdevice(PDEVICE_OBJECT DeviceObject, PIRP Irp, PRESOURCELIST ResourceList,
                                 PCWSTR Name, REFCLSID PortClass, PUNKNOWN Miniport, PUNKNOWN *OutPort)
{
    PPORT port = NULL;
    NTSTATUS status = PcNewPort(&port, PortClass);
    if (!NT_SUCCESS(status))
        return status;
    status = port->Init(DeviceObject, Irp, Miniport, NULL, ResourceList);
    if (NT_SUCCESS(status))
        status = PcRegisterSubdevice(DeviceObject, (PWSTR)Name, port);
    if (!NT_SUCCESS(status)) {
        port->Release();
        return status;
    }
    *OutPort = port;
    return STATUS_SUCCESS;
}

NTSTATUS OsofInstallSubdevices(PDEVICE_OBJECT DeviceObject, PIRP Irp, PRESOURCELIST ResourceList,
                               PVOID adapter)
{
    PUNKNOWN wavePort = NULL, topoPort = NULL;
    NTSTATUS status;

    COsofTopo *topo = OsofNew<COsofTopo>(adapter);
    COsofWave *wave = OsofNew<COsofWave>(adapter);
    if (!topo || !wave) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto out;
    }

    status = InstallSubdevice(DeviceObject, Irp, ResourceList, L"Topology", CLSID_PortTopology,
                              PUNKNOWN(PMINIPORTTOPOLOGY(topo)), &topoPort);
    if (!NT_SUCCESS(status))
        goto out;
    status = InstallSubdevice(DeviceObject, Irp, ResourceList, L"Wave", CLSID_PortWaveRT,
                              PUNKNOWN(PMINIPORTWAVERT(wave)), &wavePort);
    if (!NT_SUCCESS(status))
        goto out;

    // wave bridge pin 1 -> topology bridge pin 0
    status = PcRegisterPhysicalConnection(DeviceObject, wavePort, 1, topoPort, 0);

out:
    if (wavePort)
        wavePort->Release();
    if (topoPort)
        topoPort->Release();
    if (wave)
        wave->Release();
    if (topo)
        topo->Release();
    return status;
}
