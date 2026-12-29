// SPDX-License-Identifier: AGPL-3.0-only
// Real libobs, no OBS profiles, desktop capture, microphone or audio monitor.
#include "AudioLink.h"
#include "Timing.h"
#include <obs.h>
#include <cstdio>
#include <filesystem>

using namespace kotoa::obslink;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                             \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (false)
struct Sink {
    std::atomic<unsigned> left{}, right{}, invalid{}, packets{};
    uint64_t last{};
    static void capture(void* ctx, obs_source_t*, const audio_data* data, bool) {
        auto& sink = *static_cast<Sink*>(ctx);
        if (!data || !data->data[0] || !data->data[1] ||
            (data->frames != frames && data->frames != AUDIO_OUTPUT_FRAMES &&
             data->frames != AUDIO_OUTPUT_FRAMES - frames) ||
            data->timestamp <= sink.last) {
            ++sink.invalid;
            return;
        }
        sink.last = data->timestamp;
        auto* a = reinterpret_cast<const float*>(data->data[0]);
        auto* b = reinterpret_cast<const float*>(data->data[1]);
        if (data->frames != frames) {
            for (unsigned i = 0; i < data->frames; ++i)
                if (a[i] != 0 || b[i] != 0) ++sink.invalid;
            return;
        }
        for (unsigned i = 0; i < frames; ++i) {
            if (a[i] == .125f && b[i] == -.25f)
                ++sink.left;
            else if (a[i] == -.25f && b[i] == .125f)
                ++sink.right;
            else
                ++sink.invalid;
        }
        ++sink.packets;
    }
};

struct Mixer {
    std::atomic<unsigned> first{}, second{}, unexpected{}, mutedTrack{};
    static void output(void* ctx, size_t track, audio_data* data) {
        auto& mixer = *static_cast<Mixer*>(ctx);
        if (!data || !data->data[0] || !data->data[1]) {
            ++mixer.unexpected;
            return;
        }
        auto* a = reinterpret_cast<const float*>(data->data[0]);
        auto* b = reinterpret_cast<const float*>(data->data[1]);
        for (unsigned i = 0; i < data->frames; ++i) {
            if (track == 1) ++mixer.mutedTrack;
            if (a[i] == 0 && b[i] == 0) continue;
            if (track != 0)
                ++mixer.unexpected;
            else if (a[i] == .125f && b[i] == -.25f)
                ++mixer.first;
            else if (a[i] == -.25f && b[i] == .125f)
                ++mixer.second;
            else
                ++mixer.unexpected;
        }
    }
};

static int transmit(unsigned bus, unsigned total) {
    const bool swapped = bus == 3;
    CHECK(Publisher::listening(bus));
    Publisher output, collision;
    CHECK(output.start(bus));
    CHECK(!collision.start(bus));
    std::array<float, frames> a, b;
    a.fill(.125f);
    b.fill(-.25f);
    kotoa::PeriodicClock tick;
    CHECK(tick.start());
    for (unsigned i = 0; i < total; ++i) {
        CHECK(tick.wait());
        output.send(swapped ? b.data() : a.data(), swapped ? a.data() : b.data());
    }
    Sleep(50);
    output.stop();
    for (int i = 0; i < 5; ++i) output.send(a.data(), b.data());
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 4 && std::wstring(argv[1]) == L"--emit") {
        wchar_t id[32]{};
        CHECK(GetEnvironmentVariableW(L"KOTOA_OBS_TEST_ID", id, 32));
        CHECK(std::wstring(argv[2]) == L"3" || std::wstring(argv[2]) == L"4");
        CHECK(std::wstring(argv[3]) == L"100" || std::wstring(argv[3]) == L"4000");
        return transmit(unsigned(argv[2][0] - L'0'), std::wstring(argv[3]) == L"4000" ? 4000u : 100u);
    }
    CHECK(argc == 2 || (argc == 3 && std::wstring(argv[2]) == L"--long"));
    const unsigned total = argc == 3 ? 4000 : 100;
    const auto dll = std::filesystem::absolute(argv[1]).u8string();
    wchar_t lib[32768]{};
    auto runtime = GetModuleHandleW(L"obs.dll");
    CHECK(runtime && GetModuleFileNameW(runtime, lib, 32768));
    std::filesystem::current_path(std::filesystem::path(lib).parent_path());
    CHECK(SetEnvironmentVariableW(L"KOTOA_OBS_TEST_ID", std::to_wstring(nowNs()).c_str()));
    CHECK(!Publisher::listening(3) && !Publisher::listening(4));
    CHECK(obs_startup("en-US", nullptr, nullptr));
    obs_audio_info info{rate, SPEAKERS_STEREO};
    CHECK(obs_reset_audio(&info));
    // libobs assembles its audio root nodes from active video views. Use
    // an empty, offscreen canvas, with no window, desktop or camera source.
    obs_video_info canvas{};
    canvas.graphics_module = "libobs-d3d11";
    canvas.fps_num = 30;
    canvas.fps_den = 1;
    canvas.base_width = canvas.output_width = 320;
    canvas.base_height = canvas.output_height = 180;
    canvas.output_format = VIDEO_FORMAT_NV12;
    canvas.colorspace = VIDEO_CS_709;
    canvas.range = VIDEO_RANGE_PARTIAL;
    canvas.scale_type = OBS_SCALE_BILINEAR;
    CHECK(obs_reset_video(&canvas) == OBS_VIDEO_SUCCESS);
    obs_module_t* module{};
    CHECK(obs_open_module(&module, reinterpret_cast<const char*>(dll.c_str()), ".") == MODULE_SUCCESS);
    CHECK(obs_init_module(module));
    CHECK(obs_source_get_display_name("kotoa_audio"));
    auto* settings = obs_data_create();
    obs_data_set_int(settings, "bus", 4);
    auto* source = obs_source_create("kotoa_audio", "Kotoa test", settings, nullptr);
    CHECK(source && (obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO));
    Sink sink;
    obs_source_add_audio_capture_callback(source, Sink::capture, &sink);
    Mixer mix;
    obs_source_set_audio_mixers(source, 1);
    obs_set_output_source(1, source);
    audio_convert_info format{rate, AUDIO_FORMAT_FLOAT_PLANAR, SPEAKERS_STEREO, false};
    for (size_t id = 0; id < 2; ++id) obs_add_raw_audio_callback(id, &format, Mixer::output, &mix);
    auto send = [&](unsigned bus) {
        for (int i = 0; i < 200 && !Publisher::listening(bus); ++i) Sleep(5);
        CHECK(Publisher::listening(bus));
        auto count = sink.packets.load();
        wchar_t exe[32768]{};
        CHECK(GetModuleFileNameW(nullptr, exe, 32768));
        std::wstring cmd =
            L"\"" + std::wstring(exe) + L"\" --emit " + std::to_wstring(bus) + L" " + std::to_wstring(total);
        STARTUPINFOW startup{sizeof(STARTUPINFOW)};
        PROCESS_INFORMATION child{};
        CHECK(CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                             &startup, &child));
        kotoa::Handle process(child.hProcess), thread(child.hThread);
        CHECK(WaitForSingleObject(process, total * 5 + 5000) == WAIT_OBJECT_0);
        DWORD exitCode{};
        CHECK(GetExitCodeProcess(process, &exitCode) && !exitCode);
        CHECK(sink.packets == count + total);
        Sleep(30);
        count = sink.packets;
        Sleep(40);
        CHECK(count == sink.packets);
    };
    send(4);
    CHECK(sink.left > 0 && !sink.right);
    send(4); // reconnect a new producer to the retained reader
    obs_data_set_int(settings, "bus", 3);
    obs_source_update(source, settings);
    send(3);
    CHECK(sink.right > 0 && !sink.invalid);
    for (int i = 0; i < 100 && mix.second + 4 < sink.right; ++i) Sleep(10);
    for (size_t id = 0; id < 2; ++id) obs_remove_raw_audio_callback(id, Mixer::output, &mix);
    std::printf("libobs mixer: first=%u second=%u silentTrack=%u unexpected=%u\n", mix.first.load(),
                mix.second.load(), mix.mutedTrack.load(), mix.unexpected.load());
    CHECK(mix.first <= sink.left && mix.second <= sink.right && !mix.unexpected);
    CHECK(mix.first + frames >= sink.left && mix.second + frames >= sink.right &&
          mix.mutedTrack >= 3 * total * frames);
    obs_set_output_source(1, nullptr);
    obs_source_remove_audio_capture_callback(source, Sink::capture, &sink);
    obs_source_release(source);
    obs_data_release(settings);
    obs_wait_for_destroy_queue();
    obs_shutdown();
    CHECK(!Publisher::listening(3) && !Publisher::listening(4));
    std::printf("libobs: %u cross-process stereo packets, restart and bus selection passed\n",
                sink.packets.load());
}
