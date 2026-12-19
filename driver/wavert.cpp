// SPDX-License-Identifier: BSD-3-Clause
//
// PortCls WaveRT + topology miniports.
//
// Render ("Speakers"):
//   Wave:      [0] render sink pin (48 kHz, 16-bit, stereo PCM) -> [1] bridge
//   Topology:  [0] bridge -> [1] bridge, category Speaker
//   wave pin 1 is physically connected to topology pin 0.
// Capture ("Microphone"):
//   Topology:  [0] bridge, category Microphone -> [1] bridge
//   Wave:      [0] bridge -> [1] capture sink pin (48 kHz, 16-bit, stereo)
//   topology pin 1 is physically connected to wave pin 0.
//
// Each direction is one endpoint; the driver moves it between pipelines
// (speakers/headphones, internal/headset mic) when the jack changes. All
// DSP work goes through opensof_stream.h.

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

template <class T, class A, class B> static T *OsofNew(A a, B b)
{
    void *mem = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(T), OSOF_RT_TAG);
    return mem ? new (mem, OsofNewTag{}) T(a, b) : NULL;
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
        OSOF_CHANNELS,
        OSOF_BITS,
        OSOF_BITS,
        OSOF_RATE,
        OSOF_RATE,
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

// --- capture ---

static PCPIN_DESCRIPTOR g_WaveCapPins[] = {
    // 0: bridge from the topology filter
    {0, 0, 0, NULL,
     {0, NULL, 0, NULL, SIZEOF_ARRAY(g_BridgeRangePtrs), g_BridgeRangePtrs, KSPIN_DATAFLOW_IN,
      KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, NULL, 0}},
    // 1: capture stream to the audio engine
    {1, 1, 0, NULL,
     {0, NULL, 0, NULL, SIZEOF_ARRAY(g_StreamRangePtrs), g_StreamRangePtrs, KSPIN_DATAFLOW_OUT,
      KSPIN_COMMUNICATION_SINK, &KSCATEGORY_AUDIO, NULL, 0}},
};
static GUID g_WaveCapCategories[] = {
    STATICGUIDOF(KSCATEGORY_AUDIO), STATICGUIDOF(KSCATEGORY_CAPTURE), STATICGUIDOF(KSCATEGORY_REALTIME)};
static PCFILTER_DESCRIPTOR g_WaveCapFilter = {
    0, NULL, sizeof(PCPIN_DESCRIPTOR), SIZEOF_ARRAY(g_WaveCapPins), g_WaveCapPins,
    sizeof(PCNODE_DESCRIPTOR), 0, NULL, SIZEOF_ARRAY(g_WaveConnections), g_WaveConnections,
    SIZEOF_ARRAY(g_WaveCapCategories), g_WaveCapCategories};

static PCPIN_DESCRIPTOR g_TopoCapPins[] = {
    // 0: the microphones
    {0, 0, 0, NULL,
     {0, NULL, 0, NULL, SIZEOF_ARRAY(g_BridgeRangePtrs), g_BridgeRangePtrs, KSPIN_DATAFLOW_IN,
      KSPIN_COMMUNICATION_NONE, &KSNODETYPE_MICROPHONE, NULL, 0}},
    // 1: bridge to the wave filter
    {0, 0, 0, NULL,
     {0, NULL, 0, NULL, SIZEOF_ARRAY(g_BridgeRangePtrs), g_BridgeRangePtrs, KSPIN_DATAFLOW_OUT,
      KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, NULL, 0}},
};
static PCFILTER_DESCRIPTOR g_TopoCapFilter = {
    0, NULL, sizeof(PCPIN_DESCRIPTOR), SIZEOF_ARRAY(g_TopoCapPins), g_TopoCapPins,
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
            ext->Samples.wValidBitsPerSample != OSOF_BITS)
            return FALSE;
    } else if (wfx->wFormatTag != WAVE_FORMAT_PCM) {
        return FALSE;
    }
    return wfx->nChannels == OSOF_CHANNELS && wfx->nSamplesPerSec == OSOF_RATE &&
           wfx->wBitsPerSample == OSOF_BITS;
}

// ---------------------------------------------------------------------------
// WaveRT stream
// ---------------------------------------------------------------------------

class COsofStream : public IMiniportWaveRTStream
{
public:
    COsofStream(POSOF_STREAM s, BOOLEAN capture)
        : m_Ref(1), m_Stream(s), m_PortStream(NULL), m_Mdl(NULL), m_Size(0), m_Capture(capture),
          m_State(KSSTATE_STOP)
    {
    }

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

    STDMETHODIMP_(NTSTATUS) SetState(KSSTATE State)
    {
        // diagnostics: when a capture stops running, report how loud the
        // last buffer was (all zeros = the DSP delivers silence)
        if (m_Capture && m_State == KSSTATE_RUN && State != KSSTATE_RUN && m_Mdl && m_Size) {
            const SHORT *pcm = (const SHORT *)MmGetSystemAddressForMdlSafe(m_Mdl, NormalPagePriority | MdlMappingNoExecute);
            if (pcm) {
                ULONG peak = 0;
                for (ULONG i = 0; i < m_Size / sizeof(SHORT); i++) {
                    LONG v = pcm[i] < 0 ? -(LONG)pcm[i] : pcm[i];
                    if ((ULONG)v > peak)
                        peak = (ULONG)v;
                }
                OsofStreamNotePeak(m_Stream, peak);
            }
        }
        NTSTATUS status = OsofStreamSetState(m_Stream, State);
        if (NT_SUCCESS(status))
            m_State = State;
        return status;
    }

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
        PMDL mdl = NULL;
        NTSTATUS status = OsofStreamAllocBuffer(m_Stream, size, &mdl);
        if (!NT_SUCCESS(status))
            return status;
        m_Mdl = mdl;
        m_Size = size;
        *AudioBufferMdl = mdl;
        *ActualSize = size;
        *OffsetFromFirstPage = 0;
        *CacheType = MmCached;
        return STATUS_SUCCESS;
    }

    STDMETHODIMP_(VOID) FreeAudioBuffer(PMDL AudioBufferMdl, ULONG BufferSize)
    {
        UNREFERENCED_PARAMETER(BufferSize);
        UNREFERENCED_PARAMETER(AudioBufferMdl);
        OsofStreamFreeBuffer(m_Stream);  // the MDL belongs to the stream
        m_Mdl = NULL;
        m_Size = 0;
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
    ULONG m_Size;
    BOOLEAN m_Capture;
    KSSTATE m_State;
};

// ---------------------------------------------------------------------------
// WaveRT miniport
// ---------------------------------------------------------------------------

class COsofWave : public IMiniportWaveRT
{
public:
    COsofWave(PVOID adapter, BOOLEAN capture) : m_Ref(1), m_Adapter(adapter), m_Capture(capture) {}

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
        *Description = m_Capture ? &g_WaveCapFilter : &g_WaveFilter;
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
        if (Pin != (m_Capture ? 1u : 0u) || Capture != m_Capture)
            return STATUS_INVALID_PARAMETER;
        if (!FormatSupported(DataFormat))
            return STATUS_NO_MATCH;

        POSOF_STREAM s = NULL;
        NTSTATUS status = OsofStreamOpen(m_Adapter, m_Capture, &s);
        if (!NT_SUCCESS(status))
            return status;
        COsofStream *obj = OsofNew<COsofStream>(s, m_Capture);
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
    BOOLEAN m_Capture;
};

// ---------------------------------------------------------------------------
// Topology miniport
// ---------------------------------------------------------------------------

class COsofTopo : public IMiniportTopology
{
public:
    COsofTopo(PVOID adapter, BOOLEAN capture) : m_Ref(1), m_Capture(capture) { UNREFERENCED_PARAMETER(adapter); }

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
        *Description = m_Capture ? &g_TopoCapFilter : &g_TopoFilter;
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
    BOOLEAN m_Capture;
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

// One wave + topology pair, physically connected.
static NTSTATUS InstallPair(PDEVICE_OBJECT DeviceObject, PIRP Irp, PRESOURCELIST ResourceList, PVOID adapter,
                            BOOLEAN capture)
{
    PUNKNOWN wavePort = NULL, topoPort = NULL;
    NTSTATUS status;

    COsofTopo *topo = OsofNew<COsofTopo>(adapter, capture);
    COsofWave *wave = OsofNew<COsofWave>(adapter, capture);
    if (!topo || !wave) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto out;
    }

    status = InstallSubdevice(DeviceObject, Irp, ResourceList, capture ? L"TopologyCapture" : L"Topology",
                              CLSID_PortTopology, PUNKNOWN(PMINIPORTTOPOLOGY(topo)), &topoPort);
    if (!NT_SUCCESS(status))
        goto out;
    status = InstallSubdevice(DeviceObject, Irp, ResourceList, capture ? L"WaveCapture" : L"Wave",
                              CLSID_PortWaveRT, PUNKNOWN(PMINIPORTWAVERT(wave)), &wavePort);
    if (!NT_SUCCESS(status))
        goto out;

    if (capture)  // topology bridge pin 1 -> wave bridge pin 0
        status = PcRegisterPhysicalConnection(DeviceObject, topoPort, 1, wavePort, 0);
    else          // wave bridge pin 1 -> topology bridge pin 0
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

// ---------------------------------------------------------------------------
// Adapter power management: device D-state changes go to the DSP side
// ---------------------------------------------------------------------------

class COsofPower : public IAdapterPowerManagement
{
public:
    COsofPower(PVOID adapter) : m_Ref(1), m_Adapter(adapter), m_State(PowerDeviceD0) {}

    STDMETHODIMP_(NTSTATUS) QueryInterface(REFIID riid, PVOID *ppv)
    {
        if (IsEqualGUIDAligned(riid, IID_IUnknown) || IsEqualGUIDAligned(riid, IID_IAdapterPowerManagement)) {
            *ppv = PVOID(PADAPTERPOWERMANAGEMENT(this));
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

    STDMETHODIMP_(void) PowerChangeState(POWER_STATE NewState)
    {
        DEVICE_POWER_STATE to = NewState.DeviceState;
        if (to == m_State)
            return;
        if (to == PowerDeviceD0)
            OsofPowerUp(m_Adapter);
        else if (m_State == PowerDeviceD0)
            OsofPowerDown(m_Adapter);
        m_State = to;
    }
    STDMETHODIMP_(NTSTATUS) QueryPowerChangeState(POWER_STATE NewStateQuery)
    {
        UNREFERENCED_PARAMETER(NewStateQuery);
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS) QueryDeviceCapabilities(PDEVICE_CAPABILITIES PowerDeviceCaps)
    {
        UNREFERENCED_PARAMETER(PowerDeviceCaps);
        return STATUS_SUCCESS;
    }

    ~COsofPower() {}

private:
    LONG m_Ref;
    PVOID m_Adapter;
    DEVICE_POWER_STATE m_State;
};

NTSTATUS OsofRegisterPower(PDEVICE_OBJECT DeviceObject, PVOID adapter)
{
    COsofPower *pm = OsofNew<COsofPower>(adapter);
    if (!pm)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = PcRegisterAdapterPowerManagement(PUNKNOWN(PADAPTERPOWERMANAGEMENT(pm)), DeviceObject);
    pm->Release();  // PortCls keeps its own reference
    return status;
}

NTSTATUS OsofInstallSubdevices(PDEVICE_OBJECT DeviceObject, PIRP Irp, PRESOURCELIST ResourceList,
                               PVOID adapter, BOOLEAN capture, NTSTATUS *captureStatus)
{
    *captureStatus = STATUS_NOT_FOUND;
    NTSTATUS status = InstallPair(DeviceObject, Irp, ResourceList, adapter, FALSE);
    if (NT_SUCCESS(status) && capture)
        *captureStatus = InstallPair(DeviceObject, Irp, ResourceList, adapter, TRUE);
    return status;
}
