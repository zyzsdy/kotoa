// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <windows.h>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <string>

// Local-session, single writer, multiple read-only subscribers. No audio is
// written to a file. IPC names are versioned along with the packet layout.
namespace kotoa::obslink {
constexpr unsigned rate = 48000, frames = 240, buses = 4, slots = 32;
constexpr uint64_t blockNs = 5000000;
using Word = std::atomic<uint64_t>;
static_assert(Word::is_always_lock_free && sizeof(Word) == 8);
struct Frame {
    float left, right;
};
using Audio = std::array<Frame, frames>;

inline uint64_t nowNs() noexcept {
    LARGE_INTEGER n{}, f{};
    QueryPerformanceCounter(&n);
    QueryPerformanceFrequency(&f);
    return n.QuadPart / f.QuadPart * 1000000000ull + n.QuadPart % f.QuadPart * 1000000000ull / f.QuadPart;
}
inline std::wstring name(unsigned bus, const wchar_t* suffix) {
    // Isolate integration tests (including child processes) from a real
    // broadcast running in this session. Normal launches use the default.
    static const std::wstring prefix = [] {
        std::wstring base = L"Local\\Kotoa.Audio.1.";
        wchar_t text[32]{};
        const auto n = GetEnvironmentVariableW(L"KOTOA_OBS_TEST_ID", text, 32);
        if (n && n < 32 && std::wstring(text).find_first_not_of(L"0123456789") == std::wstring::npos)
            base += L"test." + std::wstring(text) + L".";
        return base;
    }();
    return prefix + std::to_wstring(bus) + suffix;
}
struct Slot {
    Word number, time;
    std::array<Word, frames> audio;
};
struct Stream {
    Word generation, published;
    std::array<Slot, slots> packets;
};
struct Object {
    HANDLE h{};
    Object() = default;
    Object(const Object&) = delete;
    void reset(HANDLE value = nullptr) noexcept {
        if (h) CloseHandle(h);
        h = value;
    }
    ~Object() { reset(); }
};

class Publisher {
    Object exclusive, file;
    Stream* stream{};
    unsigned activeBus{};
    uint64_t sequence{}, epoch{}; // audio thread only
  public:
    ~Publisher() {
        if (stream) {
            stop();
            UnmapViewOfFile(stream);
        }
    }
    bool start(unsigned bus) {
        if (!bus || bus > buses || (stream && activeBus != bus)) return false;
        if (!stream) {
            exclusive.reset();
            file.reset();
            exclusive.reset(CreateMutexW(nullptr, FALSE, name(bus, L".writer").c_str()));
            if (!exclusive.h || GetLastError() == ERROR_ALREADY_EXISTS) {
                exclusive.reset();
                return false;
            }
            file.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Stream),
                                          name(bus, L".pcm").c_str()));
            if (!file.h) return false;
            stream = static_cast<Stream*>(MapViewOfFile(file.h, FILE_MAP_WRITE, 0, 0, sizeof(Stream)));
            if (!stream) return false;
            activeBus = bus;
            stream->generation.store(0);
            // Touch the shared pages here, never fault in the entire ring on
            // first playback. Readers may retain a mapping across restarts.
            for (auto& packet : stream->packets) {
                packet.number.store(0);
                for (auto& sample : packet.audio) sample.store(0, std::memory_order_relaxed);
            }
        }
        stream->published.store(0);
        stream->generation.store(nowNs());
        return true;
    }
    void stop() noexcept {
        if (stream) stream->generation.store(0);
    }
    void send(const float* left, const float* right) noexcept {
        if (!stream) return;
        const auto gen = stream->generation.load();
        if (!gen) return;
        if (epoch != gen) {
            epoch = gen;
            sequence = 0;
        }
        const auto n = ++sequence;
        auto& p = stream->packets[n % slots];
        p.number.store(0);
        p.time.store(nowNs(), std::memory_order_relaxed);
        for (unsigned i = 0; i < frames; ++i)
            p.audio[i].store(std::bit_cast<uint64_t>(Frame{left[i], right[i]}), std::memory_order_relaxed);
        if (stream->generation.load() != gen) return;
        p.number.store(n, std::memory_order_release);
        stream->published.store(n, std::memory_order_release);
    }
    static bool listening(unsigned bus) {
        Object flag;
        flag.reset(OpenEventW(SYNCHRONIZE, FALSE, name(bus, L".reader").c_str()));
        return flag.h != nullptr;
    }
};

class Subscriber {
    Object file, flag;
    const Stream* stream{};
    unsigned bus{};
    uint64_t generation{}, cursor{};

  public:
    ~Subscriber() { close(); }
    void close() noexcept {
        if (stream) UnmapViewOfFile(stream);
        stream = nullptr;
        file.reset();
        flag.reset();
        bus = 0;
        cursor = generation = 0;
    }
    bool connect(unsigned target) {
        if (bus != target) close();
        if (!target || target > buses) return false;
        if (!flag.h) {
            flag.reset(CreateEventW(nullptr, TRUE, FALSE, name(target, L".reader").c_str()));
            bus = target;
        }
        if (!stream) {
            file.reset(OpenFileMappingW(FILE_MAP_READ, FALSE, name(target, L".pcm").c_str()));
            if (file.h)
                stream =
                    static_cast<const Stream*>(MapViewOfFile(file.h, FILE_MAP_READ, 0, 0, sizeof(Stream)));
        }
        return stream != nullptr;
    }
    // Single pass: never wait for a producer, or deliver the same packet twice.
    bool receive(Audio& dest, uint64_t& stamp) noexcept {
        if (!stream) return false;
        const auto gen = stream->generation.load(std::memory_order_acquire);
        const auto latest = stream->published.load(std::memory_order_acquire);
        if (!gen || !latest) return false;
        if (gen != generation || cursor > latest || latest - cursor > 12) {
            // When the source was waiting for a writer, keep its first
            // syllable through the 50 ms discovery interval. After a long
            // stall, skip directly to live audio.
            cursor = gen != generation && latest <= 12 ? 0 : latest - 1;
            generation = gen;
        }
        if (cursor == latest) return false;
        const auto n = ++cursor;
        const auto& p = stream->packets[n % slots];
        if (p.number.load(std::memory_order_acquire) != n) return false;
        stamp = p.time.load(std::memory_order_relaxed);
        for (unsigned i = 0; i < frames; ++i)
            dest[i] = std::bit_cast<Frame>(p.audio[i].load(std::memory_order_relaxed));
        std::atomic_thread_fence(std::memory_order_acquire);
        const auto now = nowNs();
        return stamp <= now && now - stamp < 80000000 && stamp >= gen &&
               p.number.load(std::memory_order_relaxed) == n && stream->generation.load() == gen;
    }
};
} // namespace kotoa::obslink
