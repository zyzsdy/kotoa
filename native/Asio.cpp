// SPDX-License-Identifier: AGPL-3.0-only
#include "Devices.h"
#include "Timing.h"
#include <mutex>
#include <optional>
#include "AsioPcm.h"

namespace kotoa {
namespace {
constexpr int maxAsioFrames = 2048;
constexpr int maxChannels = 256;
Id prefix(Kind kind) {
    return kind == Kind::source ? "asio:in:" : "asio:out:";
}
Id canonical(const GUID& guid) {
    wchar_t name[40]{};
    StringFromGUID2(guid, name, 40);
    return Text(name).toStdString();
}
Text regText(HKEY parent, const wchar_t* key, const wchar_t* field) {
    wchar_t value[512]{};
    DWORD bytes = sizeof(value);
    if (RegGetValueW(parent, key, field, RRF_RT_REG_SZ, nullptr, value, &bytes) != ERROR_SUCCESS) return {};
    return Text(value);
}

struct Layout {
    std::vector<AsioEndpoint> endpoints;
    int preferred{}, rate{};
    std::set<int> sizes, rates;
};
struct Route {
    std::shared_ptr<Port> port;
    uint64_t connection;
    bool operator==(const Route&) const = default;
};
struct Request {
    AsioDriver driver;
    bool panel{};
    std::vector<Route> routes;
    AsioConfig config;
    uint64_t serial{};
};
struct Result {
    std::optional<Layout> layout;
    int frames{}, input = -1, output = -1;
    Text error;
};
using Publish = std::function<void(Result)>;

// A registered driver can fault synchronously even in init (observed with
// rthdasio64.dll). Limit SEH to the actual ABI call. Keep C++ unwinding,
// diagnostics, and all host-owned cleanup outside that boundary.
struct CallResult {
    long value{};
    DWORD fault{};
};
template <class Fn> CallResult callWithSEH(const Fn& fn) {
    __try {
        return {long(fn()), 0};
    } __except (GetExceptionCode() == 0xe06d7363 ? EXCEPTION_CONTINUE_SEARCH : EXCEPTION_EXECUTE_HANDLER) {
        return {0, GetExceptionCode()};
    }
}
template <class Fn> CallResult foreignCall(const Fn& fn) noexcept {
    try {
        return callWithSEH(fn);
    } catch (...) {
        return {0, 0xe06d7363};
    }
}
Text driverFault(const char* method, DWORD code) {
    return Text::fromUTF8("ASIO 驱动异常 · ") + method + " 0x" + Text::toHexString(int(code)).toUpperCase();
}
template <class Fn> long invokeDriver(const char* method, const Fn& fn) {
    const auto result = foreignCall(fn);
    if (result.fault) throw GraphError(driverFault(method, result.fault).toStdString());
    return result.value;
}
void checkCleanup(Text& error, const char* method, CallResult result) {
    if (error.isNotEmpty()) return;
    if (result.fault)
        error = driverFault(method, result.fault);
    else if (result.value != ASE_OK)
        error = Text::fromUTF8("ASIO 驱动异常 · ") + method + " " + Text(int(result.value));
}
struct DriverHandle {
    IASIO* ptr{};
    Text& cleanupError;
    ~DriverHandle() {
        if (!ptr) return;
        const auto released = foreignCall([&] { return ptr->Release(); });
        if (released.fault) checkCleanup(cleanupError, "Release", released);
    }
};

void check(long code, const char* message) {
    if (code != ASE_OK) throw GraphError(std::string(message) + " · " + std::to_string(code));
}
Text channelName(const char* data, int length) {
    if (juce::CharPointer_UTF8::isValidString(data, length)) return Text::fromUTF8(data, length);
    wchar_t name[64]{};
    const int chars = MultiByteToWideChar(CP_ACP, 0, data, length, name, 64);
    return Text(name, size_t(chars));
}
Id channelKey(const ASIOChannelInfo& channel) {
    const int len = int(strnlen(channel.name, sizeof(channel.name)));
    return len ? Text::toHexString(channel.name, len, 0).toStdString() : "-";
}
Layout describe(IASIO& driver, const AsioDriver& info) {
    Layout result;
    ASIOSampleRate rate{};
    if (invokeDriver("getSampleRate", [&] { return driver.getSampleRate(&rate); }) == ASE_OK && rate > 0 &&
        rate < 1000000 && std::trunc(rate) == rate)
        result.rate = int(rate);
    for (const int candidate : asioRates)
        if (result.rate == candidate ||
            invokeDriver("canSampleRate", [&] { return driver.canSampleRate(candidate); }) == ASE_OK)
            result.rates.insert(candidate);
    long ins{}, outs{}, low{}, high{}, preferred{}, step{};
    check(invokeDriver("getChannels", [&] { return driver.getChannels(&ins, &outs); }), "ASIO 通道查询失败");
    if (ins < 0 || outs < 0 || ins > maxChannels || outs > maxChannels || (!ins && !outs))
        throw GraphError("ASIO 通道数量无效");
    check(invokeDriver("getBufferSize", [&] { return driver.getBufferSize(&low, &high, &preferred, &step); }),
          "ASIO 缓冲查询失败");
    if (low < 1 || high < low || preferred < low || preferred > high || step < -1)
        throw GraphError("ASIO 缓冲范围无效");
    result.preferred = preferred;
    for (int n = low; n <= std::min<long>(high, maxAsioFrames); ++n) {
        // -1 means doubling from the reported minimum. A positive step
        // includes non-standard settings, e.g. 80 or 112 samples.
        if (n == preferred || (step == -1 && n % low == 0 && std::has_single_bit(unsigned(n / low))) ||
            (step > 0 && (n - low) % step == 0))
            result.sizes.insert(n);
    }
    for (auto kind : {Kind::source, Kind::destination}) {
        const bool input = kind == Kind::source;
        const int count = input ? ins : outs;
        std::vector<ASIOChannelInfo> channels(count);
        for (int i = 0; i < count; ++i) {
            auto& channel = channels[i];
            channel.channel = i;
            channel.isInput = input;
            check(invokeDriver("getChannelInfo", [&] { return driver.getChannelInfo(&channel); }),
                  "ASIO 通道查询失败");
        }
        const auto add = [&](int first, int width) {
            AsioEndpoint endpoint{prefix(kind) + info.id + ":" + std::to_string(first),
                                  kind,
                                  Text(first + 1),
                                  first,
                                  width,
                                  result.rate};
            if (width == 2) endpoint.name += "/" + Text(first + 2);
            juce::StringArray names;
            for (int i = first; i < first + width; ++i) {
                const auto& channel = channels[i];
                const auto len = int(strnlen(channel.name, sizeof(channel.name)));
                // Bind the exact channel names as well as indices. Aggregate
                // drivers can silently renumber devices after a panel edit.
                endpoint.id += ":" + channelKey(channel);
                const auto label = channelName(channel.name, len).trim();
                // ASIO4ALL 2.14 advertises dummy channels for a missing direction.
                if (info.id == "{232685C6-6548-49D8-846D-4141A3EF7560}" &&
                    label.startsWithIgnoreCase("Not Connected "))
                    return;
                if (label.isNotEmpty()) names.addIfNotAlreadyThere(label);
            }
            if (!names.isEmpty()) endpoint.name += " " + names.joinIntoString(" / ");
            endpoint.name += Text::fromUTF8(" · ") + info.name;
            result.endpoints.push_back(std::move(endpoint));
        };
        // Never pair across a hardware group boundary (e.g. analog / ADAT).
        for (int i = 0; i + 1 < count;) {
            if (channels[i].channelGroup == channels[i + 1].channelGroup) {
                add(i, 2);
                i += 2;
            } else
                ++i;
        }
        for (int i = 0; i < count; ++i) add(i, 1);
    }
    if (result.endpoints.empty()) throw GraphError("ASIO 未启用可用通道，请检查驱动面板");
    return result;
}

struct Binding {
    Route route;
    int index, count;
    Block block;
    Converter converter;
    bool live() const noexcept {
        return route.port->ready && route.port->connection.load() == route.connection;
    }
};

// IASIO has no callback context. One stream owns these entry points until
// stop and disposeBuffers have returned. No control lock is taken on callback.
struct Stream {
    IASIO& driver;
    RenderClock& clock;
    const Request& request;
    std::atomic<uint64_t>& serial;
    std::atomic<unsigned>& xruns;
    Text& cleanupError;
    std::vector<ASIOBufferInfo> buffers;
    std::vector<AsioPcm> formats;
    std::vector<Binding> bindings;
    std::atomic<bool> reset{}, latencyChanged{};
    std::atomic<unsigned> callbacks{};
    std::atomic<DWORD> outputFault{};
    int frames{}, rate{};
    uint64_t position{};
    std::atomic<bool> initialized{};
    bool prepared{}, started{}, outputReady{};
    static inline std::atomic<Stream*> owner{};
    static inline std::atomic<unsigned> entering{};

    struct Access {
        Stream* stream;
        Access() noexcept {
            ++entering;
            stream = owner.load();
        }
        ~Access() { --entering; }
    };
    static void switchBuffer(long index, ASIOBool) noexcept {
        Access access;
        if (auto* s = access.stream) s->process(index);
    }
    static ASIOTime* switchTime(ASIOTime* time, long index, ASIOBool) noexcept {
        Access access;
        if (auto* s = access.stream) {
            if (time && ((time->timeInfo.flags & kClockSourceChanged) ||
                         ((time->timeInfo.flags & kSampleRateValid) && time->timeInfo.sampleRate != s->rate)))
                s->reset = true;
            s->process(index);
        }
        return time;
    }
    static void rateChanged(ASIOSampleRate rate) noexcept {
        Access access;
        if (access.stream && rate != access.stream->rate) access.stream->reset = true;
    }
    static long message(long selector, long value, void*, double*) noexcept {
        if (selector == kAsioSelectorSupported)
            return value == kAsioResetRequest || value == kAsioBufferSizeChange ||
                   value == kAsioResyncRequest || value == kAsioLatenciesChanged ||
                   value == kAsioEngineVersion || value == kAsioOverload || value == kAsioSupportsTimeInfo;
        if (selector == kAsioEngineVersion) return 2;
        if (selector == kAsioSupportsTimeInfo) return 1;
        Access access;
        auto* s = access.stream;
        if (!s) return 0;
        switch (selector) {
        case kAsioOverload:
            ++s->xruns;
            return 1;
        case kAsioLatenciesChanged:
            s->latencyChanged = true;
            return 1;
        case kAsioResetRequest:
        case kAsioBufferSizeChange:
        case kAsioResyncRequest:
            s->reset = true;
            return 1;
        default:
            return 0;
        }
    }
    ASIOCallbacks handlers{switchBuffer, rateChanged, message, switchTime};

    void clear(long bank) noexcept {
        for (size_t i = 0; i < buffers.size(); ++i)
            if (!buffers[i].isInput) formats[i].clear(buffers[i].buffers[bank], frames);
    }
    bool valid() const noexcept { return !reset && serial.load() == request.serial; }
    void process(long bank) noexcept {
        if (!initialized || (bank != 0 && bank != 1)) {
            reset = true;
            return;
        }
        clear(bank);
        if (!valid()) return;
        const bool rendered = clock.callback(frames, rate, [&](Engine& engine) {
            // Split large hardware buffers in even chunks. Never accumulate
            // small ones, the complete monitoring path runs in this callback.
            Block hardware;
            const int limit = std::min(maxBlock, maxBlock * rate / clockRate);
            for (int offset = 0; offset < frames;) {
                const int remaining = frames - offset;
                const int parts = (remaining + limit - 1) / limit;
                const int n = remaining / parts;
                const auto start = position * clockRate / rate;
                const auto m = int((position + n) * clockRate / rate - start);
                for (auto& b : bindings) {
                    auto& port = *b.route.port;
                    port.asioBlock = &b.block;
                    b.block.clear(m);
                    if (port.kind != Kind::source || !b.live()) continue;
                    Block& raw = rate == clockRate ? b.block : hardware;
                    for (int c = 0; c < b.count; ++c) {
                        const int k = b.index + c;
                        for (int i = 0; i < n; ++i)
                            raw[c][i] = formats[k].read(buffers[k].buffers[bank], offset + i);
                    }
                    if (b.count == 1) std::copy_n(raw[0].data(), n, raw[1].data());
                    if (rate != clockRate) b.converter.addAt(raw, n, b.block, m, 2, position, start);
                }
                engine.process(m);
                for (auto& b : bindings) {
                    auto& port = *b.route.port;
                    port.asioBlock = nullptr;
                    if (port.kind != Kind::destination) continue;
                    if (!b.live() || port.panic) {
                        b.converter.reset();
                        continue;
                    }
                    if (rate != clockRate) {
                        hardware.clear(n);
                        b.converter.addAt(b.block, m, hardware, n, 2, start, position);
                    }
                    const Block& raw = rate == clockRate ? b.block : hardware;
                    for (int c = 0; c < b.count; ++c) {
                        const int k = b.index + c;
                        for (int i = 0; i < n; ++i) {
                            const float x = b.count == 1 ? .5f * (raw[0][i] + raw[1][i]) : raw[c][i];
                            formats[k].write(buffers[k].buffers[bank], offset + i, x);
                        }
                    }
                }
                offset += n;
                position += n;
            }
            if (engine.panic || !valid()) clear(bank);
        });
        if (!rendered && callbacks.load()) ++xruns;
        if (outputReady) {
            const auto signal = foreignCall([&] { return driver.outputReady(); });
            if (signal.fault) {
                outputFault = signal.fault;
                reset = true;
            }
        }
        ++callbacks;
    }

    void latencies(Result& result) {
        long in{}, out{};
        const bool ok =
            invokeDriver("getLatencies", [&] { return driver.getLatencies(&in, &out); }) == ASE_OK;
        result.input = ok && in >= 0 ? in : -1;
        result.output = ok && out >= 0 ? out : -1;
    }
    void open(Result& result) {
        const auto& layout = *result.layout;
        rate = layout.rate;
        frames = request.config.frames ? request.config.frames : layout.preferred;
        if (!layout.sizes.contains(frames)) throw GraphError("ASIO 缓冲大小不可用，请重新选择");
        // Allocate each physical channel once, including when a mic is also
        // referenced as one side of a stereo input. Use hardware index order.
        std::map<std::pair<Kind, int>, int> selected;
        for (const auto& route : request.routes) {
            const auto it = std::find_if(layout.endpoints.begin(), layout.endpoints.end(),
                                         [&](const auto& p) { return p.id == route.port->id; });
            if (it == layout.endpoints.end()) throw GraphError("ASIO 通道已变化，请重新绑定");
            const bool input = it->kind == Kind::source;
            bindings.push_back(
                {route, it->first, it->count, {}, {input ? rate : clockRate, input ? clockRate : rate}});
            for (int c = 0; c < it->count; ++c) {
                if (!selected.try_emplace({it->kind, it->first + c}, 0).second && !input)
                    throw GraphError("ASIO 输出通道重叠，请先停止对应的单声道或立体声输出");
            }
        }
        for (auto& [key, index] : selected) {
            index = int(buffers.size());
            buffers.push_back({key.first == Kind::source, key.second});
        }
        for (auto& binding : bindings) binding.index = selected.at({binding.route.port->kind, binding.index});
        Stream* expected = nullptr;
        if (!owner.compare_exchange_strong(expected, this)) throw GraphError("一次只能使用一个 ASIO 驱动");
        check(invokeDriver("createBuffers",
                           [&] {
                               return driver.createBuffers(buffers.data(), long(buffers.size()), frames,
                                                           &handlers);
                           }),
              "ASIO 创建缓冲失败，请检查设备占用和缓冲大小");
        prepared = true;
        for (const auto& [key, index] : selected) {
            const auto& buffer = buffers[index];
            if (bool(buffer.isInput) != (key.first == Kind::source) || buffer.channelNum != key.second)
                throw GraphError("ASIO 通道已变化，请重新绑定");
            if (!buffer.buffers[0] || !buffer.buffers[1]) throw GraphError("ASIO 驱动返回了空缓冲");
            ASIOChannelInfo info{};
            info.isInput = buffer.isInput;
            info.channel = buffer.channelNum;
            check(invokeDriver("getChannelInfo", [&] { return driver.getChannelInfo(&info); }),
                  "ASIO 通道查询失败");
            // Some interfaces expose a new channel map on activation
            // (e.g. optical banks at a double sample rate).
            const auto active = prefix(key.first) + request.driver.id + ":" + std::to_string(key.second) +
                                ":" + channelKey(info);
            if (std::none_of(layout.endpoints.begin(), layout.endpoints.end(),
                             [&](const auto& p) { return p.id == active; }))
                throw GraphError("ASIO 通道已变化，请重新绑定");
            formats.emplace_back(info.type);
        }
        clear(0);
        clear(1);
        ASIOSampleRate activeRate{};
        if (invokeDriver("getSampleRate", [&] { return driver.getSampleRate(&activeRate); }) != ASE_OK ||
            activeRate != rate)
            throw GraphError("ASIO 时钟或设备已变化，请重新确认");
        outputReady = invokeDriver("outputReady", [&] { return driver.outputReady(); }) == ASE_OK;
        latencies(result);
        result.frames = frames;
        if (!valid()) return;
        initialized = true;
        check(invokeDriver("start", [&] { return driver.start(); }), "ASIO 启动失败，请检查设备占用");
        started = true;
    }
    ~Stream() {
        if (owner.load() != this) return;
        reset = true;
        if (started) checkCleanup(cleanupError, "stop", foreignCall([&] { return driver.stop(); }));
        owner = nullptr;
        while (entering.load()) std::this_thread::yield();
        clock.externalFrames = 0;
        if (prepared)
            checkCleanup(cleanupError, "disposeBuffers",
                         foreignCall([&] { return driver.disposeBuffers(); }));
    }
};

struct Apartment {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HWND window = CreateWindowExW(0, L"STATIC", L"Kotoa ASIO", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
    ~Apartment() {
        if (window) DestroyWindow(window);
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};
// Some vendors return from controlPanel while their modeless window is
// still using the driver. Only examine windows on our dedicated ASIO STA.
bool panelVisible(DWORD thread, bool close = false) {
    struct Scan {
        bool close, found;
    } scan{close, false};
    EnumThreadWindows(
        thread,
        [](HWND window, LPARAM data) -> BOOL {
            auto& s = *reinterpret_cast<Scan*>(data);
            if (IsWindowVisible(window)) {
                s.found = true;
                if (s.close) PostMessageW(window, WM_CLOSE, 0, 0);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&scan));
    return scan.found;
}
void waitForWork(HANDLE event, DWORD ms) {
    MsgWaitForMultipleObjects(1, &event, FALSE, ms, QS_ALLINPUT);
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}
void run(const Request& request, const AsioAccess& access, RenderClock* clock, Apartment& sta,
         std::atomic<uint64_t>& serial, std::atomic<unsigned>& xruns, HANDLE wake, Text& cleanupError,
         const Publish& publish) {
    Result result;
    try {
        if (FAILED(sta.hr) || !sta.window) throw GraphError("ASIO 初始化失败");
        DriverHandle handle{nullptr, cleanupError};
        auto& driver = handle.ptr;
        if (access.create) {
            driver = access.create(request.driver.id);
        } else {
            CLSID id;
            check(CLSIDFromString(Text(request.driver.id).toWideCharPointer(), &id), "ASIO 驱动标识无效");
            check(invokeDriver("CoCreateInstance",
                               [&] {
                                   return CoCreateInstance(id, nullptr, CLSCTX_INPROC_SERVER, id,
                                                           reinterpret_cast<void**>(&driver));
                               }),
                  "ASIO 驱动加载失败");
        }
        if (!driver || !invokeDriver("init", [&] { return driver->init(sta.window); }))
            throw GraphError("ASIO 初始化失败");
        if (request.serial != serial) return;
        if (request.panel) {
            check(invokeDriver("controlPanel", [&] { return driver->controlPanel(); }),
                  "无法打开 ASIO 控制面板");
            while (request.serial == serial && panelVisible(GetCurrentThreadId())) waitForWork(wake, 50);
        }
        if (request.serial != serial) return;
        if (!request.routes.empty() && request.config.rate) {
            ASIOSampleRate rate{};
            if (invokeDriver("getSampleRate", [&] { return driver->getSampleRate(&rate); }) != ASE_OK ||
                rate != request.config.rate)
                check(
                    invokeDriver("setSampleRate", [&] { return driver->setSampleRate(request.config.rate); }),
                    "ASIO 无法切换到指定采样率，请检查硬件时钟");
        }
        result.layout = describe(*driver, request.driver);
        if (request.serial != serial) return;
        if (!request.routes.empty()) {
            if (!result.layout->rates.contains(result.layout->rate) ||
                (request.config.rate && result.layout->rate != request.config.rate))
                throw GraphError("ASIO 采样率不可用，请检查硬件时钟");
            if (!clock) throw GraphError("ASIO 初始化失败");
            Stream stream{*driver, *clock, request, serial, xruns, cleanupError};
            stream.open(result);
            auto last = GetTickCount64();
            unsigned count = 0;
            while (request.serial == serial) {
                if (stream.outputFault)
                    throw GraphError(driverFault("outputReady", stream.outputFault).toStdString());
                if (stream.reset) throw GraphError("ASIO 时钟或设备已变化，请重新确认");
                const unsigned current = stream.callbacks;
                if (current != count) {
                    last = GetTickCount64();
                    const bool changed = stream.latencyChanged.exchange(false);
                    if (changed) stream.latencies(result);
                    if (!count || changed) publish(result);
                    count = current;
                } else if (GetTickCount64() - last > 1500) {
                    throw GraphError("ASIO 回调超时，请检查设备占用和连接");
                }
                waitForWork(wake, 20);
            }
            return;
        }
    } catch (const GraphError& error) {
        result.error = Text::fromUTF8(error.what());
    } catch (...) {
        result.error = Text::fromUTF8("ASIO 驱动异常");
    }
    if (cleanupError.isEmpty()) publish(std::move(result));
}
} // namespace

std::vector<AsioDriver> AsioHost::enumerate() {
    std::vector<AsioDriver> result;
    HKEY root{};
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, KEY_READ | KEY_WOW64_64KEY, &root) !=
        ERROR_SUCCESS)
        return result;
    for (DWORD index = 0;; ++index) {
        wchar_t key[256]{};
        DWORD size = 256;
        const auto err = RegEnumKeyExW(root, index, key, &size, nullptr, nullptr, nullptr, nullptr);
        if (err != ERROR_SUCCESS) break;
        const auto clsid = regText(root, key, L"CLSID");
        GUID guid;
        if (!clsid.startsWithChar('{') || FAILED(CLSIDFromString(clsid.toWideCharPointer(), &guid))) continue;
        const auto id = canonical(guid);
        if (std::any_of(result.begin(), result.end(), [&](const auto& d) { return d.id == id; })) continue;
        const auto name = regText(root, key, L"Description");
        result.push_back({id, name.isNotEmpty() ? name : Text(key)});
    }
    RegCloseKey(root);
    return result;
}

Id asioDriverId(const Id& id) {
    const auto pos = id.find('{');
    return pos == Id::npos ? Id{} : id.substr(pos, 38);
}
bool validAsioId(const Id& id, Kind kind) {
    const auto head = prefix(kind);
    if (!id.starts_with(head) || kind == Kind::mixer) return false;
    const auto driver = asioDriverId(id);
    CLSID guid;
    if (driver.size() != 38 || !driver.starts_with('{') ||
        FAILED(CLSIDFromString(Text(driver).toWideCharPointer(), &guid)) || canonical(guid) != driver ||
        !id.starts_with(head + driver + ":"))
        return false;
    const auto parts = juce::StringArray::fromTokens(Text(id.substr(head.size() + 39)), ":", "");
    if (parts.size() < 2 || parts.size() > 3 || parts[0].length() > 3) return false;
    const int first = parts[0].getIntValue();
    if (first < 0 || first + parts.size() - 1 > maxChannels || parts[0] != Text(first)) return false;
    for (int i = 1; i < parts.size(); ++i) {
        const auto& hex = parts[i];
        if (hex != "-" &&
            (hex.isEmpty() || hex.length() > 64 || hex.length() % 2 || !hex.containsOnly("0123456789abcdef")))
            return false;
    }
    return true;
}

struct AsioHost::State {
    RenderClock* clock;
    AsioAccess access;
    std::vector<AsioDriver> drivers;
    std::map<Id, Layout> layouts;
    std::vector<AsioEndpoint> endpoints;
    Request current;
    Result info;
    bool busy{};
    std::atomic<unsigned> xruns{};

    // Only the GUI and the driver's STA touch the mailboxes. The callback
    // checks a generation number to silence obsolete routes immediately.
    std::mutex mutex;
    std::optional<Request> pending;
    std::optional<Result> completed;
    std::atomic<uint64_t> serial{};
    Handle wake{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::jthread worker;

    State(RenderClock* c, AsioAccess a) : clock(c), access(std::move(a)) {}
    void shutdown() {
        worker.request_stop();
        ++serial;
        SetEvent(wake);
        if (worker.joinable()) worker.join();
        pending.reset();
        completed.reset();
    }
    ~State() { shutdown(); }
    void work(std::stop_token stop) {
        Apartment sta;
        while (!stop.stop_requested()) {
            std::optional<Request> next;
            {
                std::lock_guard lock(mutex);
                next.swap(pending);
            }
            if (!next) {
                waitForWork(wake, INFINITE);
                continue;
            }
            if (next->driver.id.empty()) continue;
            Text cleanupError;
            run(*next, access, clock, sta, serial, xruns, wake, cleanupError, [&](Result result) {
                std::lock_guard lock(mutex);
                if (serial == next->serial) completed = std::move(result);
            });
            if (cleanupError.isNotEmpty()) {
                // The old stream may still own hardware. Refuse the queued
                // reconfiguration and report the failing method on the UI.
                std::lock_guard lock(mutex);
                pending.reset();
                completed.emplace().error = cleanupError;
            }
        }
    }
    void submit(Request request) {
        if (!wake.value) throw GraphError("ASIO 初始化失败");
        if (!worker.joinable()) worker = std::jthread([this](std::stop_token stop) { work(stop); });
        std::lock_guard lock(mutex);
        request.serial = ++serial;
        if (busy && current.panel) panelVisible(GetThreadId(worker.native_handle()), true);
        current = std::move(request);
        busy = !current.driver.id.empty();
        info = {};
        xruns = 0;
        for (const auto& route : current.routes) {
            auto& port = *route.port;
            port.ready = port.running = false;
            port.opening = true;
            port.startupError.clear();
        }
        completed.reset();
        pending = current;
        SetEvent(wake);
    }
    const AsioDriver* find(const Id& id) const {
        for (const auto& d : drivers)
            if (d.id == id) return &d;
        return nullptr;
    }
    void rebuild() {
        endpoints.clear();
        for (const auto& [_, layout] : layouts)
            endpoints.insert(endpoints.end(), layout.endpoints.begin(), layout.endpoints.end());
    }
};

AsioHost::AsioHost(RenderClock* clock, AsioAccess access)
    : state(std::make_unique<State>(clock, std::move(access))) {}
AsioHost::~AsioHost() = default;

void AsioHost::refresh() {
    auto& s = *state;
    s.drivers = s.access.enumerate ? s.access.enumerate() : enumerate();
    if (std::erase_if(s.layouts, [&](const auto& entry) { return !s.find(entry.first); })) s.rebuild();
    if (!s.current.driver.id.empty() && !s.find(s.current.driver.id)) stop();
}
void AsioHost::inspect(const Id& driver, bool panel) {
    auto& s = *state;
    if (s.busy || !s.current.routes.empty()) throw GraphError("请先停止 ASIO 通道");
    const auto* selected = s.find(driver);
    if (!selected) throw GraphError("未找到 ASIO 驱动");
    s.submit({*selected, panel});
}
void AsioHost::sync(const std::vector<std::shared_ptr<Port>>& ports, AsioConfig config) {
    auto& s = *state;
    if (ports.empty()) {
        if (!s.current.routes.empty()) stop();
        return;
    }
    const auto* driver = s.find(asioDriverId(ports.front()->id));
    if (!driver) throw GraphError("未找到 ASIO 驱动");
    Request request{*driver, false, {}, config};
    std::set<int> outputs;
    for (const auto& port : ports) {
        if (asioDriverId(port->id) != driver->id) throw GraphError("一次只能使用一个 ASIO 驱动");
        if (port->kind == Kind::destination) {
            const auto fields = juce::StringArray::fromTokens(Text(port->id), ":", "");
            const int start = fields[3].getIntValue();
            for (int i = 0; i < fields.size() - 4; ++i)
                if (!outputs.insert(start + i).second)
                    throw GraphError("ASIO 输出通道重叠，请先停止对应的单声道或立体声输出");
        }
        request.routes.push_back({port, port->connection.load()});
    }
    if (request.routes != s.current.routes || config != s.current.config) s.submit(std::move(request));
}
void AsioHost::stop() {
    if (!state->current.driver.id.empty()) state->submit({});
}
void AsioHost::shutdown() {
    stop();
    state->shutdown();
}
bool AsioHost::poll() {
    auto& s = *state;
    std::optional<Result> update;
    {
        std::lock_guard lock(s.mutex);
        update.swap(s.completed);
    }
    if (!update) return false;
    const auto& id = s.current.driver.id;
    if (update->layout) {
        s.layouts.insert_or_assign(id, std::move(*update->layout));
        update->layout.reset();
        s.rebuild();
    } else if (s.layouts.erase(id)) {
        s.rebuild();
    }
    s.info = std::move(*update);
    s.busy = false;
    const bool failed = s.info.error.isNotEmpty();
    for (const auto& route : s.current.routes) {
        auto& port = *route.port;
        if (port.connection != route.connection) continue;
        port.opening = false;
        port.ready = port.running = !failed;
        port.failed = failed;
        port.startupError = s.info.error;
    }
    if (failed) s.current.routes.clear();
    return true;
}
bool AsioHost::available(const Id& device) const {
    const auto driver = asioDriverId(device);
    if (!state->find(driver)) return false;
    // During startup never probe a dormant scene. Every confirmed start
    // rechecks the exact channel identities before creating any buffers.
    return !state->layouts.contains(driver) || std::any_of(state->endpoints.begin(), state->endpoints.end(),
                                                           [&](const auto& p) { return p.id == device; });
}
Id AsioHost::failedDriver() const {
    return state->info.error.isNotEmpty() ? state->current.driver.id : Id{};
}
const std::vector<AsioEndpoint>& AsioHost::channels() const {
    return state->endpoints;
}
unsigned AsioHost::errors() const {
    return state->xruns;
}
Value AsioHost::status() const {
    const auto& s = *state;
    auto drivers = array();
    for (const auto& d : s.drivers) {
        auto item = object({{"id", Text(d.id)}, {"name", d.name}});
        if (auto it = s.layouts.find(d.id); it != s.layouts.end()) {
            const auto& layout = it->second;
            auto sizes = array();
            for (int size : layout.sizes) sizes.append(size);
            put(item, "buffers", sizes);
            auto rates = array();
            for (int rate : layout.rates) rates.append(rate);
            put(item, "rates", rates);
            put(item, "preferred", layout.preferred);
            put(item, "rate", layout.rate);
        }
        drivers.append(item);
    }
    auto result = object({{"drivers", drivers},
                          {"driver", Text(s.current.driver.id)},
                          {"busy", s.busy},
                          {"error", s.info.error},
                          {"xruns", int(errors())}});
    if (!s.busy && !s.current.routes.empty()) {
        put(result, "frames", s.info.frames);
        const auto rate = s.layouts.at(s.current.driver.id).rate;
        put(result, "rate", rate);
        if (rate != clockRate) {
            put(result, "inputSrcMs", 1000. * Converter::delay / rate);
            put(result, "outputSrcMs", 1000. * Converter::delay / clockRate);
        }
        if (s.info.input >= 0) put(result, "inputLatency", s.info.input);
        if (s.info.output >= 0) put(result, "outputLatency", s.info.output);
    }
    return result;
}
} // namespace kotoa
