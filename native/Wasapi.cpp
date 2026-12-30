// SPDX-License-Identifier: AGPL-3.0-only
#include "Wasapi.h"
#include "Devices.h"
#include "Timing.h"
#include <ks.h>
#include <ksmedia.h>
#include <wrl/client.h>
#include <bit>
#include <cstring>

namespace kotoa {
WasapiPcm::WasapiPcm(unsigned rate, unsigned channels, unsigned bits, unsigned precision, bool ieee,
                     bool extended)
    : bytes(bits / 8), valid(precision), floating(ieee) {
    const WORD stride = WORD(bytes * channels);
    const WORD tag = ieee ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
    wave.Format = {WORD(extended ? WAVE_FORMAT_EXTENSIBLE : tag),
                   WORD(channels),
                   rate,
                   rate * stride,
                   stride,
                   WORD(bits),
                   0};
    if (extended) {
        wave.Format.cbSize = sizeof(wave) - sizeof(WAVEFORMATEX);
        wave.Samples.wValidBitsPerSample = WORD(precision);
        wave.dwChannelMask = channels == 1 ? KSAUDIO_SPEAKER_MONO : KSAUDIO_SPEAKER_STEREO;
        wave.SubFormat = ieee ? KSDATAFORMAT_SUBTYPE_IEEE_FLOAT : KSDATAFORMAT_SUBTYPE_PCM;
    }
}
float WasapiPcm::decode(const BYTE* data) const noexcept {
    uint32_t raw = 0;
    std::memcpy(&raw, data, bytes);
    if (floating) {
        const float sample = std::bit_cast<float>(raw);
        return std::isfinite(sample) ? sample : 0.f;
    }
    const int32_t sample = int32_t(raw << (32 - 8 * bytes)) >> (32 - valid);
    return float(sample) / float(1u << (valid - 1));
}
void WasapiPcm::encode(BYTE* data, float value) const noexcept {
    const float x = std::isfinite(value) ? std::clamp(value, -1.f, 1.f) : 0.f;
    uint32_t raw;
    if (floating)
        raw = std::bit_cast<uint32_t>(x);
    else {
        const double scale = double(1u << (valid - 1));
        const auto sample = int32_t(std::min(scale - 1., std::round(x * scale)));
        raw = uint32_t(sample) << (8 * bytes - valid);
    }
    std::memcpy(data, &raw, bytes);
}
WasapiPcm::Pair WasapiPcm::read(const BYTE* frame) const noexcept {
    const auto left = decode(frame);
    return {left, wave.Format.nChannels == 1 ? left : decode(frame + bytes)};
}
void WasapiPcm::write(BYTE* frame, Pair value) const noexcept {
    if (wave.Format.nChannels == 1)
        encode(frame, .5f * (value.l + value.r));
    else {
        encode(frame, value.l);
        encode(frame + bytes, value.r);
    }
}

namespace {
using Microsoft::WRL::ComPtr;
void check(HRESULT hr) {
    if (FAILED(hr)) throw hr;
}
WasapiPcm negotiate(IAudioClient& client, unsigned preferredChannels) {
    struct Encoding {
        unsigned bits, valid;
        bool floating = false;
    };
    constexpr Encoding formats[] = {{32, 32, true}, {32, 32}, {32, 24}, {24, 24},
                                    {16, 16},       {32, 16}, {24, 20}, {32, 20}};
    const unsigned first = preferredChannels == 1 ? 1 : 2;
    // Preserve the endpoint layout before trying a channel change. Test both
    // descriptors because some drivers accept only the plain PCM header.
    for (unsigned channels : {first, 3u - first})
        for (unsigned rate : {48000u, 44100u, 96000u, 88200u, 192000u, 176400u})
            for (const auto& e : formats)
                for (bool extended : {true, false}) {
                    if (!extended && e.bits != e.valid) continue;
                    WasapiPcm pcm{rate, channels, e.bits, e.valid, e.floating, extended};
                    const auto hr =
                        client.IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &pcm.wave.Format, nullptr);
                    if (hr == S_OK) return pcm;
                    if (hr != AUDCLNT_E_UNSUPPORTED_FORMAT && hr != E_INVALIDARG) check(hr);
                }
    throw HRESULT(AUDCLNT_E_UNSUPPORTED_FORMAT);
}

UINT32 initialize(ComPtr<IAudioClient>& client, const ActivateClient& activate, const WAVEFORMATEX& format,
                  int requestedMs) {
    REFERENCE_TIME minimum{};
    check(client->GetDevicePeriod(nullptr, &minimum));
    if (minimum <= 0) throw HRESULT(AUDCLNT_E_INVALID_DEVICE_PERIOD);
    REFERENCE_TIME period = std::max(minimum, REFERENCE_TIME(requestedMs) * 10000);
    const auto start = [&] {
        return client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period,
                                  period, &format, nullptr);
    };
    const auto hr = start();
    UINT32 frames{};
    if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
        check(client->GetBufferSize(&frames));
        if (!frames) throw HRESULT(AUDCLNT_E_BUFFER_SIZE_ERROR);
        // A failed Initialize can leave this client unusable. Re-activate
        // the same endpoint with the next supported integral frame count.
        client.Reset();
        period = (10000000LL * frames + format.nSamplesPerSec / 2) / format.nSamplesPerSec;
        check(activate(client.GetAddressOf()));
        check(start());
    } else
        check(hr);
    check(client->GetBufferSize(&frames));
    if (!frames || uint64_t(frames) * clockRate > uint64_t(3072) * format.nSamplesPerSec)
        throw HRESULT(AUDCLNT_E_BUFFER_SIZE_ERROR);
    return frames;
}

// Keep the drift FIFO at 48 kHz. Count from the hardware cursor, not from a
// rounded block length, so 44.1 kHz and odd periods cannot accumulate error.
struct Transfer {
    Port& port;
    const WasapiPcm& pcm;
    bool capture;
    int rate;
    Converter converter;
    uint64_t position{};
    Block hardware, graph;
    ClockFifo::Pair pairs[maxBlock];

    Transfer(Port& target, const WasapiPcm& format)
        : port(target), pcm(format), capture(port.kind == Kind::source),
          rate(int(pcm.wave.Format.nSamplesPerSec)),
          converter(capture ? rate : clockRate, capture ? clockRate : rate) {}

    void process(BYTE* data, int frames) noexcept {
        const int stride = pcm.wave.Format.nBlockAlign;
        const int limit = std::min(maxBlock, maxBlock * rate / clockRate);
        while (frames > 0) {
            const int n = frames / ((frames + limit - 1) / limit);
            const auto start = position * clockRate / rate;
            const auto count = int((position + n) * clockRate / rate - start);
            if (capture) {
                auto& raw = rate == clockRate ? graph : hardware;
                for (int i = 0; i < n; ++i) {
                    const auto value = data ? pcm.read(data + i * stride) : ClockFifo::Pair{};
                    raw[0][i] = value.l;
                    raw[1][i] = value.r;
                }
                if (rate != clockRate) {
                    graph.clear(count);
                    converter.addAt(hardware, n, graph, count, 2, position, start);
                }
                for (int i = 0; i < count; ++i) pairs[i] = {graph[0][i], graph[1][i]};
                port.fifo.push(pairs, count);
            } else {
                if (count) port.fifo.take(pairs, count);
                if (rate == clockRate) {
                    for (int i = 0; i < n; ++i) pcm.write(data + i * stride, pairs[i]);
                } else {
                    for (int i = 0; i < count; ++i) {
                        graph[0][i] = pairs[i].l;
                        graph[1][i] = pairs[i].r;
                    }
                    hardware.clear(n);
                    converter.addAt(graph, count, hardware, n, 2, start, position);
                    for (int i = 0; i < n; ++i)
                        pcm.write(data + i * stride, {hardware[0][i], hardware[1][i]});
                }
            }
            if (data) data += n * stride;
            frames -= n;
            position += n;
        }
    }
};

struct Running {
    Port& port;
    IAudioClient& client;
    RenderClock* fastClock;
    Running(Port& p, IAudioClient& c, RenderClock* clock) : port(p), client(c), fastClock(clock) {
        if (fastClock) ++fastClock->fastOutputs;
    }
    ~Running() {
        port.ready = port.running = false;
        if (fastClock) --fastClock->fastOutputs;
        client.Stop();
    }
};
} // namespace

void runExclusiveWasapi(Port& port, std::stop_token stop, unsigned preferredChannels,
                        const ActivateClient& activate) {
    if (!validExclusivePeriod(port.exclusiveMs)) throw HRESULT(E_INVALIDARG);
    Handle event(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!event.value) throw HRESULT(HRESULT_FROM_WIN32(GetLastError()));
    std::stop_callback wake(stop, [&] { SetEvent(event); });
    ComPtr<IAudioClient> client;
    check(activate(client.GetAddressOf()));
    const auto pcm = negotiate(*client.Get(), preferredChannels);
    const auto& format = pcm.wave.Format;
    if (stop.stop_requested()) return;
    const auto frames = initialize(client, activate, format, port.exclusiveMs);
    const auto period =
        unsigned((uint64_t(frames) * clockRate + format.nSamplesPerSec - 1) / format.nSamplesPerSec);
    check(client->SetEventHandle(event));
    Transfer transfer(port, pcm);
    ComPtr<IAudioCaptureClient> reader;
    ComPtr<IAudioRenderClient> writer;
    if (transfer.capture)
        check(client->GetService(IID_PPV_ARGS(&reader)));
    else {
        check(client->GetService(IID_PPV_ARGS(&writer)));
        port.fifo.discard();
        // Prime with exactly one silent period before starting the device.
        BYTE* raw{};
        check(writer->GetBuffer(frames, &raw));
        check(writer->ReleaseBuffer(frames, AUDCLNT_BUFFERFLAGS_SILENT));
    }
    port.mixFormat = DeviceFormat{format.nSamplesPerSec, format.nChannels};
    port.periodFrames = frames;
    port.streamBits = pcm.valid;
    port.floatingPoint = pcm.floating;
    REFERENCE_TIME latency{};
    if (SUCCEEDED(client->GetStreamLatency(&latency)) && latency >= 0 && latency <= 100000000)
        port.streamLatencyUs = int(latency / 10);
    const bool fast = !transfer.capture && port.exclusiveMs == 0 && period <= RenderClock::normalFrames;
    port.fifo.setPeriod(period, transfer.capture ? ClockFifo::Mode::exclusiveCapture
                                : fast           ? ClockFifo::Mode::fastMonitor
                                                 : ClockFifo::Mode::exclusivePlayback);
    AudioPriority priority;
    if (stop.stop_requested()) return;
    check(client->Start());
    Running stream{port, *client.Get(), fast ? port.renderClock : nullptr};
    if (stop.stop_requested()) return;
    port.ready = port.running = true;
    port.opening = false;
    bool first = true;
    unsigned misses = 0;
    while (!stop.stop_requested()) {
        const auto result = WaitForSingleObject(event, 500);
        if (stop.stop_requested()) break;
        if (result != WAIT_OBJECT_0) throw HRESULT(AUDCLNT_E_DEVICE_INVALIDATED);
        // Exclusive event mode exchanges a full packet per event. Shared-only
        // GetNextPacketSize and render padding are deliberately not queried.
        BYTE* raw{};
        DWORD flags{};
        UINT32 count{};
        const auto hr = reader ? reader->GetBuffer(&raw, &count, &flags, nullptr, nullptr)
                               : writer->GetBuffer(frames, &raw);
        if (hr == AUDCLNT_E_BUFFER_ERROR || hr == AUDCLNT_S_BUFFER_EMPTY) {
            if (hr == AUDCLNT_E_BUFFER_ERROR) {
                if (reader)
                    port.fifo.markDiscontinuity();
                else {
                    ++port.fifo.errors;
                    ++port.fifo.underruns;
                }
                transfer.converter.reset();
            }
            if (++misses >= 8) throw HRESULT(AUDCLNT_E_BUFFER_ERROR);
            continue;
        }
        check(hr);
        misses = 0;
        if (reader) {
            if (count != frames || (!raw && !(flags & AUDCLNT_BUFFERFLAGS_SILENT))) {
                reader->ReleaseBuffer(0);
                throw HRESULT(AUDCLNT_E_BUFFER_SIZE_ERROR);
            }
            if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) {
                if (first)
                    ++port.initialGap;
                else {
                    transfer.converter.reset();
                    port.fifo.markDiscontinuity();
                }
            }
            first = false;
            transfer.process(flags & AUDCLNT_BUFFERFLAGS_SILENT ? nullptr : raw, int(count));
            check(reader->ReleaseBuffer(count));
        } else {
            bool silent = !port.ready || port.panic || !raw;
            if (!silent) transfer.process(raw, int(frames));
            silent = silent || port.panic || !port.ready || stop.stop_requested();
            if (silent) {
                port.fifo.discard();
                transfer.converter.reset();
            }
            check(writer->ReleaseBuffer(frames, silent ? AUDCLNT_BUFFERFLAGS_SILENT : 0));
            if (!raw) throw HRESULT(AUDCLNT_E_BUFFER_ERROR);
        }
    }
}
const char* exclusiveError(unsigned code) noexcept {
    switch (HRESULT(code)) {
    case AUDCLNT_E_DEVICE_IN_USE:
        return "独占失败，设备正被占用。请关闭占用它的应用或选择共享模式";
    case AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED:
        return "独占失败，请在 Windows 设备高级属性中允许独占，或选择共享模式";
    case AUDCLNT_E_UNSUPPORTED_FORMAT:
        return "独占失败，驱动不支持可用的单声道或立体声格式。请选择共享模式";
    case AUDCLNT_E_DEVICE_INVALIDATED:
    case AUDCLNT_E_RESOURCES_INVALIDATED:
        return "独占流已断开，请检查设备后重新连接";
    case AUDCLNT_E_BUFFER_ERROR:
    case AUDCLNT_E_INVALID_DEVICE_PERIOD:
    case AUDCLNT_E_BUFFER_SIZE_ERROR:
    case AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED:
    case AUDCLNT_E_CPUUSAGE_EXCEEDED:
        return "独占缓冲失败，请增大缓冲周期或选择共享模式";
    default:
        return "WASAPI 独占失败，请检查设备或选择共享模式";
    }
}
} // namespace kotoa
