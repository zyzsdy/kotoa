// SPDX-License-Identifier: AGPL-3.0-only
// A test-only DLL, kept out of the application. Mirrors the documented C ABI.
// No registry access, installed VB software, audio hardware or UI required.
#include <windows.h>
#include <cstring>
#include <cstdint>

namespace {
using Handler = long(WINAPI*)(void*, long, void*, long);
Handler callback{};
void* context{};
int scenario{}, code{};
struct Buffer {
    long hz, count, reads, writes;
    float* in[128];
    float* out[128];
};
void record(int event) {
    code = code * 10 + event;
}
void process() {
    Buffer io{scenario == 8 ? 96000 : 48000, 128, 62, 40};
    float data[102][128]{};
    for (int i = 0; i < 62; ++i) io.in[i] = data[i];
    for (int i = 0; i < 40; ++i) io.out[i] = data[i + 62];
    io.in[22][0] = .25f;
    io.in[46][0] = .5f;
    io.out[24][0] = .375f;
    if (callback(context, 20, &io, 0) || io.out[0][0] != .25f || io.out[24][0] != 0) code = -100;
}
} // namespace
#define API extern "C" __declspec(dllexport) long WINAPI
API TestScenario(int id) {
    scenario = id;
    callback = nullptr;
    context = nullptr;
    code = 0;
    return 0;
}
API TestHistory() {
    return code;
}
API VBVMR_Login() {
    record(1);
    if (scenario == 7) return -1;
    return scenario == 0 || scenario == 6 ? 1 : 0;
}
API VBVMR_RunVoicemeeter(long type) {
    record(type == 2 ? 2 : 9);
    return scenario == 6 ? -1 : 0;
}
API VBVMR_IsParametersDirty() {
    if (callback && scenario == 5) return -1;
    return 0;
}
API VBVMR_GetVoicemeeterType(long* type) {
    *type = scenario == 2 ? 3 : 2;
    return 0;
}
API VBVMR_AudioCallbackRegister(long mode, Handler fn, void* ctx, char* name) {
    record(3);
    if (!fn || !ctx || !name || std::strcmp(name, "Kotoa") || mode != 4) return -1;
    if (scenario == 3) return 1;
    callback = fn;
    context = ctx;
    return 0;
}
API VBVMR_AudioCallbackStart() {
    record(4);
    if (scenario == 4 || !callback) return -1;
    callback(context, 1, nullptr, 0);
    process();
    return 0;
}
API VBVMR_AudioCallbackStop() {
    record(5);
    callback(context, 2, nullptr, 0);
    return 0;
}
API VBVMR_AudioCallbackUnregister() {
    record(6);
    callback = nullptr;
    return 0;
}
API VBVMR_Logout() {
    record(7);
    return 0;
}
