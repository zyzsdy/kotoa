// SPDX-License-Identifier: AGPL-3.0-only
#include "Kernel.h"

namespace kotoa::wdk {
namespace {
// These reference strings and per-pin name GUIDs are also registered by
// KotoaAudio.inf. Pin 0 is the host pin on WaveRT and the jack on Topology.
WCHAR waveNames[count][24] = {L"WavePlay1", L"WavePlay2", L"WavePlay3", L"WavePlay4",
                              L"WaveMic1",  L"WaveMic2",  L"WaveMic3",  L"WaveMic4"};
WCHAR topoNames[count][24] = {L"TopoPlay1", L"TopoPlay2", L"TopoPlay3", L"TopoPlay4",
                              L"TopoMic1",  L"TopoMic2",  L"TopoMic3",  L"TopoMic4"};
constexpr GUID pinName(unsigned i) {
    return {0xad850901u + i, 0xb18c, 0x4158, {0x88, 0xa9, 0xfb, 0x39, 0xdb, 0x18, 0xcd, 0x61}};
}
constexpr GUID names[count] = {pinName(0), pinName(1), pinName(2), pinName(3),
                               pinName(4), pinName(5), pinName(6), pinName(7)};
KSDATARANGE_AUDIO range = {{sizeof(range), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
                            STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM),
                            STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX)},
                           2,
                           16,
                           16,
                           transport::rate,
                           transport::rate};
KSDATARANGE analog = {sizeof(analog),
                      0,
                      0,
                      0,
                      STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
                      STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG),
                      STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE)};
PKSDATARANGE pcmRanges[] = {&range.DataRange};
PKSDATARANGE analogRanges[] = {&analog};
constexpr ULONG bytes = sizeof(transport::Frame);

void fillFormat(KSDATAFORMAT_WAVEFORMATEXTENSIBLE& data) {
    RtlZeroMemory(&data, sizeof(data));
    data.DataFormat = range.DataRange;
    data.DataFormat.FormatSize = sizeof(data);
    data.DataFormat.SampleSize = bytes;
    auto& fmt = data.WaveFormatExt;
    fmt.Format = {WAVE_FORMAT_EXTENSIBLE, 2, transport::rate, transport::rate * bytes, bytes, 16, 22};
    fmt.Samples.wValidBitsPerSample = 16;
    fmt.dwChannelMask = KSAUDIO_SPEAKER_STEREO;
    fmt.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
}
NTSTATUS basic(PPCPROPERTY_REQUEST request) {
    if (request->ValueSize < sizeof(ULONG)) return STATUS_BUFFER_TOO_SMALL;
    const auto flags = request->PropertyItem->Flags;
    if (request->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION)) {
        auto* desc = static_cast<PKSPROPERTY_DESCRIPTION>(request->Value);
        RtlZeroMemory(desc, sizeof(*desc));
        desc->AccessFlags = flags;
        desc->DescriptionSize = sizeof(*desc);
        desc->PropTypeSet.Set = KSPROPTYPESETID_General;
        desc->PropTypeSet.Id = VT_ILLEGAL;
        request->ValueSize = sizeof(*desc);
    } else {
        *static_cast<PULONG>(request->Value) = flags;
        request->ValueSize = sizeof(ULONG);
    }
    return STATUS_SUCCESS;
}
bool pinZero(PPCPROPERTY_REQUEST request) {
    return request->Instance && request->InstanceSize >= sizeof(ULONG) &&
           *static_cast<PULONG>(request->Instance) == 0;
}
NTSTATUS propose(PPCPROPERTY_REQUEST request) {
    if (request->Verb & KSPROPERTY_TYPE_BASICSUPPORT) return basic(request);
    if (!pinZero(request)) return STATUS_INVALID_PARAMETER;
    if (request->ValueSize < sizeof(KSDATAFORMAT_WAVEFORMATEX)) return STATUS_BUFFER_TOO_SMALL;
    auto* value = static_cast<PKSDATAFORMAT>(request->Value);
    if (!value || value->FormatSize > request->ValueSize) return STATUS_INVALID_PARAMETER;
    return accepts(value) ? STATUS_SUCCESS : STATUS_NO_MATCH;
}
NTSTATUS jack(PPCPROPERTY_REQUEST request) {
    if (request->Verb & KSPROPERTY_TYPE_BASICSUPPORT) return basic(request);
    if (!pinZero(request)) return STATUS_INVALID_PARAMETER;
    constexpr unsigned length = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION);
    if (!request->ValueSize) {
        request->ValueSize = length;
        return STATUS_BUFFER_OVERFLOW;
    }
    if (request->ValueSize < length) return STATUS_BUFFER_TOO_SMALL;
    auto* head = static_cast<PKSMULTIPLE_ITEM>(request->Value);
    head->Size = length;
    head->Count = 1;
    auto* item = reinterpret_cast<PKSJACK_DESCRIPTION>(head + 1);
    *item = {KSAUDIO_SPEAKER_STEREO,    0,   eConnTypeOtherDigital, eGeoLocNotApplicable, eGenLocInternal,
             ePortConnIntegratedDevice, TRUE};
    request->ValueSize = length;
    return STATUS_SUCCESS;
}

const PCPROPERTY_ITEM waveProps[] = {{&KSPROPSETID_Pin, KSPROPERTY_PIN_PROPOSEDATAFORMAT,
                                      PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, propose}};
const PCPROPERTY_ITEM topoProps[] = {{&KSPROPSETID_Jack, KSPROPERTY_JACK_DESCRIPTION,
                                      PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT, jack}};
DEFINE_PCAUTOMATION_TABLE_PROP(waveAuto, waveProps);
DEFINE_PCAUTOMATION_TABLE_PROP(topoAuto, topoProps);

template <class Interface, class Concrete> class Filter : public Interface {
    volatile LONG refs = 1;
    PCPIN_DESCRIPTOR pins[2]{};
    PCCONNECTION_DESCRIPTOR connections[2]{};
    PCNODE_DESCRIPTOR convert{};
    PCFILTER_DESCRIPTOR filter{};

  protected:
    const unsigned index;
    const bool capture, wave;

    Filter(unsigned number, bool waveFilter) : index(number), capture(number >= 4), wave(waveFilter) {
        for (ULONG i = 0; i < 2; ++i) {
            auto& pin = pins[i];
            auto& desc = pin.KsPinDescriptor;
            const bool host = wave && i == 0;
            const bool jackPin = !wave && i == 0;
            pin.MaxGlobalInstanceCount = pin.MaxFilterInstanceCount = host ? 1 : 0;
            desc.DataRangesCount = 1;
            desc.DataRanges = host ? pcmRanges : analogRanges;
            desc.DataFlow = ((i == 0) == (capture == wave)) ? KSPIN_DATAFLOW_OUT : KSPIN_DATAFLOW_IN;
            desc.Communication = host ? KSPIN_COMMUNICATION_SINK : KSPIN_COMMUNICATION_NONE;
            desc.Category =
                jackPin ? (capture ? &KSNODETYPE_MICROPHONE : &KSNODETYPE_SPEAKER) : &KSCATEGORY_AUDIO;
            desc.Name = jackPin ? &names[number] : nullptr;
        }
        const ULONG input = pins[0].KsPinDescriptor.DataFlow == KSPIN_DATAFLOW_IN ? 0 : 1;
        filter.PinSize = sizeof(PCPIN_DESCRIPTOR);
        filter.PinCount = 2;
        filter.Pins = pins;
        filter.NodeSize = sizeof(PCNODE_DESCRIPTOR);
        filter.AutomationTable = wave ? &waveAuto : &topoAuto;
        filter.Connections = connections;
        if (wave) {
            convert.Type = capture ? &KSNODETYPE_ADC : &KSNODETYPE_DAC;
            filter.Nodes = &convert;
            filter.NodeCount = 1;
            filter.ConnectionCount = 2;
            connections[0] = {PCFILTER_NODE, input, 0, 1};
            connections[1] = {0, 0, PCFILTER_NODE, 1 - input};
        } else {
            filter.ConnectionCount = 1;
            connections[0] = {PCFILTER_NODE, input, PCFILTER_NODE, 1 - input};
        }
    }

  public:
    STDMETHODIMP_(NTSTATUS) QueryInterface(REFIID id, void** value) override {
        *value = nullptr;
        if (!equal(id, IID_IUnknown) && !equal(id, IID_IMiniport) &&
            !equal(id, wave ? IID_IMiniportWaveRT : IID_IMiniportTopology))
            return STATUS_NOINTERFACE;
        *value = static_cast<Interface*>(this);
        AddRef();
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs); }
    STDMETHODIMP_(ULONG) Release() override {
        const auto remaining = InterlockedDecrement(&refs);
        if (!remaining) destroy(static_cast<Concrete*>(this));
        return remaining;
    }
    STDMETHODIMP_(NTSTATUS) GetDescription(PPCFILTER_DESCRIPTOR* value) override {
        *value = &filter;
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS)
    DataRangeIntersection(ULONG pin, PKSDATARANGE input, PKSDATARANGE, ULONG length, PVOID output,
                          PULONG required) override {
        if (!wave || pin != 0 || input->FormatSize < sizeof(KSDATARANGE_AUDIO)) return STATUS_NOT_IMPLEMENTED;
        const auto* data = reinterpret_cast<PKSDATARANGE_AUDIO>(input);
        if (data->MaximumChannels < 2 || data->MinimumBitsPerSample > 16 || data->MaximumBitsPerSample < 16 ||
            data->MinimumSampleFrequency > transport::rate || data->MaximumSampleFrequency < transport::rate)
            return STATUS_NO_MATCH;
        *required = sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
        if (!length) return STATUS_BUFFER_OVERFLOW;
        if (length < *required) return STATUS_BUFFER_TOO_SMALL;
        if (!output) return STATUS_INVALID_PARAMETER;
        fillFormat(*static_cast<PKSDATAFORMAT_WAVEFORMATEXTENSIBLE>(output));
        return STATUS_SUCCESS;
    }
};
class Wave final : public Filter<IMiniportWaveRT, Wave> {
    PDEVICE_OBJECT adapter;

  public:
    Wave(unsigned n, PDEVICE_OBJECT device) : Filter(n, true), adapter(device) {}
    STDMETHODIMP_(NTSTATUS) Init(PUNKNOWN, PRESOURCELIST, PPORTWAVERT) override { return STATUS_SUCCESS; }
    STDMETHODIMP_(NTSTATUS) GetDeviceDescription(PDEVICE_DESCRIPTION d) override {
        RtlZeroMemory(d, sizeof(*d));
        d->Version = DEVICE_DESCRIPTION_VERSION;
        d->Master = TRUE;
        d->ScatterGather = TRUE;
        d->Dma32BitAddresses = TRUE;
        d->InterfaceType = Internal;
        d->MaximumLength = 64 * 1024;
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS)
    NewStream(PMINIPORTWAVERTSTREAM* result, PPORTWAVERTSTREAM port, ULONG pin, BOOLEAN recording,
              PKSDATAFORMAT format) override {
        *result = nullptr;
        if (pin != 0 || !!recording != capture || !accepts(format)) return STATUS_NO_MATCH;
        return openStream(index, result, port, adapter);
    }
};
class Topology final : public Filter<IMiniportTopology, Topology> {
  public:
    Topology(unsigned n, PDEVICE_OBJECT) : Filter(n, false) {}
    STDMETHODIMP_(NTSTATUS) Init(PUNKNOWN, PRESOURCELIST, PPORTTOPOLOGY) override { return STATUS_SUCCESS; }
};

template <class Miniport>
NTSTATUS bind(PDEVICE_OBJECT device, PIRP irp, PRESOURCELIST resources, unsigned index, REFCLSID cls,
              PWSTR name, PPORT& port) {
    auto result = PcNewPort(&port, cls);
    if (!NT_SUCCESS(result)) return result;
    auto* mini = allocate<Miniport>(index, device);
    if (!mini) return STATUS_INSUFFICIENT_RESOURCES;
    result = port->Init(device, irp, mini, nullptr, resources);
    mini->Release();
    if (!NT_SUCCESS(result)) return result;
    return PcRegisterSubdevice(device, name, port);
}
} // namespace

bool accepts(PKSDATAFORMAT data) {
    if (!data || data->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX) ||
        !equal(data->MajorFormat, KSDATAFORMAT_TYPE_AUDIO) ||
        !equal(data->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) ||
        !equal(data->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX))
        return false;
    const auto& fmt = reinterpret_cast<PKSDATAFORMAT_WAVEFORMATEX>(data)->WaveFormatEx;
    if (fmt.nChannels != 2 || fmt.nSamplesPerSec != transport::rate || fmt.wBitsPerSample != 16 ||
        fmt.nBlockAlign != bytes || fmt.nAvgBytesPerSec != bytes * transport::rate)
        return false;
    if (fmt.wFormatTag == WAVE_FORMAT_PCM) return fmt.cbSize == 0;
    if (fmt.wFormatTag != WAVE_FORMAT_EXTENSIBLE || fmt.cbSize != 22 ||
        data->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE))
        return false;
    const auto& ext = reinterpret_cast<PKSDATAFORMAT_WAVEFORMATEXTENSIBLE>(data)->WaveFormatExt;
    return equal(ext.SubFormat, KSDATAFORMAT_SUBTYPE_PCM) && ext.Samples.wValidBitsPerSample == 16 &&
           (!ext.dwChannelMask || ext.dwChannelMask == KSAUDIO_SPEAKER_STEREO);
}

NTSTATUS registerPair(PDEVICE_OBJECT device, PIRP irp, PRESOURCELIST resources, unsigned index) {
    if (index >= count) return STATUS_INVALID_PARAMETER;
    PPORT wave = nullptr, topo = nullptr;
    auto status = bind<Topology>(device, irp, resources, index, CLSID_PortTopology, topoNames[index], topo);
    if (NT_SUCCESS(status))
        status = bind<Wave>(device, irp, resources, index, CLSID_PortWaveRT, waveNames[index], wave);
    if (NT_SUCCESS(status))
        status = index < 4 ? PcRegisterPhysicalConnection(device, wave, 1, topo, 1)
                           : PcRegisterPhysicalConnection(device, topo, 1, wave, 1);
    if (wave) wave->Release();
    if (topo) topo->Release();
    return status;
}
} // namespace kotoa::wdk
