// SPDX-License-Identifier: AGPL-3.0-only
#include "Kernel.h"

namespace kotoa::wdk {
namespace {
constexpr ULONG frameSize = sizeof(transport::Frame);
constexpr ULONG maxBytes = 64 * 1024;
constexpr ULONGLONG ticksPerSecond = 10000000;

class Stream final : public IMiniportWaveRTStreamNotification {
    volatile LONG references = 1;
    PPORTWAVERTSTREAM port;
    Endpoint& endpoint;
    const bool capture;
    PIO_WORKITEM cleanup = nullptr;
    PEX_TIMER timer = nullptr;
    PMDL mdl = nullptr;
    transport::Frame* audio = nullptr;
    ULONG frames = 0, cursor = 0, interval = 0;
    ULONGLONG last = 0, fraction = 0;
    KSSTATE state = KSSTATE_STOP;
    PKEVENT notify[8]{};

    static void passiveDestroy(PDEVICE_OBJECT, void* context) { destroy(static_cast<Stream*>(context)); }
    static void onTimer(PEX_TIMER, void* context) {
        auto& stream = *static_cast<Stream*>(context);
        Lock lock(stream.endpoint.guard);
        stream.advance();
    }
    // Advance from elapsed time, not from the number of timer callbacks.
    // Both position polling and notifications share the same cursor.
    void advance() {
        if (!audio || !frames || state != KSSTATE_RUN) return;
        ULONGLONG qpc;
        const auto now = KeQueryInterruptTimePrecise(&qpc);
        const auto elapsed = now - last;
        last = now;
        auto& queue = endpoint.channel;
        if (elapsed > ticksPerSecond / 10) {
            queue.disconnect();
            fraction = 0;
            if (capture) RtlZeroMemory(audio, frames * frameSize);
            return;
        }
        const auto total = elapsed * transport::rate + fraction;
        const auto delta = ULONG(total / ticksPerSecond);
        fraction = total % ticksPerSecond;
        if (!delta) return;
        const bool signal = interval && (cursor % interval + delta >= interval);
        if (queue.attached && now > queue.lastExchange + ticksPerSecond / 10) queue.disconnect();
        ULONG done = delta;
        if (done > frames) {
            cursor = (cursor + done - frames) % frames;
            done = frames;
            queue.reset();
        }
        for (ULONG i = 0; i < done; ++i) {
            if (capture)
                audio[cursor] = queue.capture();
            else
                queue.playback(audio[cursor]);
            if (++cursor == frames) cursor = 0;
        }
        if (signal)
            for (auto* event : notify)
                if (event) KeSetEvent(event, IO_NO_INCREMENT, FALSE);
    }
    NTSTATUS allocateBuffer(ULONG notifications, ULONG requested, PMDL* out, PULONG actual, PULONG offset,
                            MEMORY_CACHING_TYPE* cache) {
        if (requested < 48 * frameSize || requested > maxBytes || notifications > 16 || mdl)
            return STATUS_INVALID_PARAMETER;
        ULONG len = requested / frameSize;
        if (notifications) {
            len -= len % notifications;
            if (len / notifications < 48) return STATUS_INVALID_PARAMETER;
        }
        const auto bytes = len * frameSize;
        PHYSICAL_ADDRESS high;
        high.QuadPart = MAXLONGLONG;
        auto* pages = port->AllocatePagesForMdl(high, bytes);
        if (!pages) return STATUS_INSUFFICIENT_RESOURCES;
        if (MmGetMdlByteCount(pages) < bytes) {
            port->FreePagesFromMdl(pages);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        auto* mapped = static_cast<transport::Frame*>(port->MapAllocatedPages(pages, MmCached));
        if (!mapped) {
            port->FreePagesFromMdl(pages);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlZeroMemory(mapped, MmGetMdlByteCount(pages));
        // Hold the port while its MDL is mapped, including deferred teardown.
        port->AddRef();
        {
            Lock lock(endpoint.guard);
            mdl = pages;
            audio = mapped;
            frames = len;
            cursor = 0;
            interval = notifications ? frames / notifications : 0;
        }
        *out = pages;
        *actual = bytes;
        *offset = 0;
        *cache = MmCached;
        return STATUS_SUCCESS;
    }

  public:
    Stream(unsigned index, PPORTWAVERTSTREAM p, PDEVICE_OBJECT device)
        : port(p), endpoint(endpoints[index]), capture(index >= 4) {
        cleanup = IoAllocateWorkItem(device);
        timer = ExAllocateTimer(onTimer, this, EX_TIMER_HIGH_RESOLUTION);
    }
    ~Stream() {
        if (timer) ExDeleteTimer(timer, TRUE, TRUE, nullptr);
        timer = nullptr;
        if (mdl) FreeAudioBuffer(mdl, 0);
        if (cleanup) IoFreeWorkItem(cleanup);
        InterlockedExchange(&endpoint.inUse, 0);
    }
    bool valid() const { return timer && cleanup; }
    STDMETHODIMP_(NTSTATUS) QueryInterface(REFIID id, void** result) override {
        *result = nullptr;
        if (!equal(id, IID_IUnknown) && !equal(id, IID_IMiniportWaveRTStream) &&
            !equal(id, IID_IMiniportWaveRTStreamNotification))
            return STATUS_NOINTERFACE;
        *result = static_cast<IMiniportWaveRTStreamNotification*>(this);
        AddRef();
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&references); }
    STDMETHODIMP_(ULONG) Release() override {
        const auto remaining = InterlockedDecrement(&references);
        if (!remaining) {
            // ExDeleteTimer(wait=true) and PortCls MDL cleanup can block.
            // Never run them in a DISPATCH_LEVEL release path.
            if (KeGetCurrentIrql() == PASSIVE_LEVEL)
                destroy(this);
            else {
                {
                    Lock lock(endpoint.guard);
                    state = KSSTATE_STOP;
                    endpoint.channel.setActive(false);
                }
                IoQueueWorkItem(cleanup, passiveDestroy, DelayedWorkQueue, this);
            }
        }
        return remaining;
    }
    STDMETHODIMP_(NTSTATUS) SetFormat(PKSDATAFORMAT fmt) override {
        return accepts(fmt) ? STATUS_SUCCESS : STATUS_NO_MATCH;
    }
    STDMETHODIMP_(NTSTATUS) SetState(KSSTATE value) override {
        if (value < KSSTATE_STOP || value > KSSTATE_RUN) return STATUS_INVALID_PARAMETER;
        {
            Lock lock(endpoint.guard);
            if (state == value) return STATUS_SUCCESS;
            if (value == KSSTATE_RUN && (!frames || !audio)) return STATUS_INVALID_DEVICE_STATE;
            advance();
            state = value;
            if (value == KSSTATE_STOP) {
                cursor = 0;
                fraction = 0;
            }
            ULONGLONG qpc;
            last = KeQueryInterruptTimePrecise(&qpc);
            endpoint.channel.setActive(value == KSSTATE_RUN);
        }
        if (value == KSSTATE_RUN)
            ExSetTimer(timer, -10000, 10000, nullptr);
        else
            ExCancelTimer(timer, nullptr);
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS) GetPosition(PKSAUDIO_POSITION pos) override {
        Lock lock(endpoint.guard);
        advance();
        pos->PlayOffset = cursor * frameSize;
        pos->WriteOffset = pos->PlayOffset;
        return STATUS_SUCCESS;
    }
    STDMETHODIMP_(NTSTATUS)
    AllocateAudioBuffer(ULONG request, PMDL* m, PULONG size, PULONG offset,
                        MEMORY_CACHING_TYPE* cache) override {
        return allocateBuffer(0, request, m, size, offset, cache);
    }
    STDMETHODIMP_(NTSTATUS)
    AllocateBufferWithNotification(ULONG notifications, ULONG request, PMDL* m, PULONG size, PULONG offset,
                                   MEMORY_CACHING_TYPE* cache) override {
        if (notifications != 1 && notifications != 2) return STATUS_INVALID_PARAMETER;
        return allocateBuffer(notifications, request, m, size, offset, cache);
    }
    STDMETHODIMP_(void) FreeAudioBuffer(PMDL pages, ULONG) override {
        void* old = nullptr;
        {
            Lock lock(endpoint.guard);
            if (!pages || pages != mdl) return;
            old = audio;
            audio = nullptr;
            mdl = nullptr;
            cursor = frames = interval = 0;
            state = KSSTATE_STOP;
            endpoint.channel.setActive(false);
        }
        if (timer) ExCancelTimer(timer, nullptr);
        port->UnmapAllocatedPages(old, pages);
        port->FreePagesFromMdl(pages);
        port->Release();
    }
    STDMETHODIMP_(void) FreeBufferWithNotification(PMDL pages, ULONG bytes) override {
        FreeAudioBuffer(pages, bytes);
    }
    STDMETHODIMP_(void) GetHWLatency(KSRTAUDIO_HWLATENCY* latency) override {
        latency->ChipsetDelay = 0;
        latency->CodecDelay = 0;
        latency->FifoSize = 2 * transport::quantum * frameSize;
    }
    STDMETHODIMP_(NTSTATUS) GetPositionRegister(KSRTAUDIO_HWREGISTER*) override {
        return STATUS_NOT_SUPPORTED;
    }
    STDMETHODIMP_(NTSTATUS) GetClockRegister(KSRTAUDIO_HWREGISTER*) override { return STATUS_NOT_SUPPORTED; }
    STDMETHODIMP_(NTSTATUS) RegisterNotificationEvent(PKEVENT event) override {
        if (!event) return STATUS_INVALID_PARAMETER;
        Lock lock(endpoint.guard);
        for (auto* item : notify)
            if (item == event) return STATUS_OBJECT_NAME_COLLISION;
        for (auto& item : notify)
            if (!item) {
                item = event;
                return STATUS_SUCCESS;
            }
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    STDMETHODIMP_(NTSTATUS) UnregisterNotificationEvent(PKEVENT event) override {
        if (!event) return STATUS_INVALID_PARAMETER;
        Lock lock(endpoint.guard);
        for (auto& item : notify)
            if (item == event) {
                item = nullptr;
                return STATUS_SUCCESS;
            }
        return STATUS_NOT_FOUND;
    }
};
} // namespace

NTSTATUS openStream(unsigned index, PMINIPORTWAVERTSTREAM* result, PPORTWAVERTSTREAM port,
                    PDEVICE_OBJECT device) {
    *result = nullptr;
    if (index >= count || !port || !device) return STATUS_INVALID_PARAMETER;
    auto& used = endpoints[index].inUse;
    if (InterlockedCompareExchange(&used, 1, 0)) return STATUS_DEVICE_BUSY;
    auto* stream = allocate<Stream>(index, port, device);
    if (!stream) {
        InterlockedExchange(&used, 0);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!stream->valid()) {
        stream->Release();
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *result = stream;
    return STATUS_SUCCESS;
}
} // namespace kotoa::wdk
