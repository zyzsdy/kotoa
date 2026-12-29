// SPDX-License-Identifier: AGPL-3.0-only
#include "ProcessCapture.h"
#include "Timing.h"
#include <audioclientactivationparams.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <wrl.h>
#include <algorithm>
#include <map>
#include <set>

namespace kotoa {
using namespace Microsoft::WRL;

bool supportsAppAudio() noexcept {
    static const bool supported = [] {
        using GetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
        auto version =
            reinterpret_cast<GetVersionFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
        OSVERSIONINFOW os{sizeof(OSVERSIONINFOW)};
        return version && version(&os) == 0 && os.dwBuildNumber >= 20348;
    }();
    return supported;
}

AppTarget describeApp(DWORD pid) {
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
    if (!process.value || WaitForSingleObject(process, 0) != WAIT_TIMEOUT) return {};
    FILETIME start{}, exit{}, kernel{}, user{};
    DWORD size = 1024;
    wchar_t path[1024]{};
    if (!GetProcessTimes(process, &start, &exit, &kernel, &user) ||
        !QueryFullProcessImageNameW(process, 0, path, &size))
        return {};
    return {path, pid, (uint64_t(start.dwHighDateTime) << 32) | start.dwLowDateTime};
}

namespace {
// Session discovery includes background players. Window discovery also lets
// users bind a paused application before it opens its first audio stream.
void addSessions(std::map<DWORD, bool>& candidates) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDeviceCollection> devices;
    UINT count{};
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&enumerator))) ||
        FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices)) ||
        FAILED(devices->GetCount(&count)))
        return;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        ComPtr<IAudioSessionManager2> manager;
        ComPtr<IAudioSessionEnumerator> sessions;
        int total{};
        if (FAILED(devices->Item(i, &device)) ||
            FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(manager.GetAddressOf()))) ||
            FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&total)))
            continue;
        for (int j = 0; j < total; ++j) {
            ComPtr<IAudioSessionControl> session;
            ComPtr<IAudioSessionControl2> control;
            AudioSessionState state{};
            DWORD pid{};
            if (SUCCEEDED(sessions->GetSession(j, &session)) && SUCCEEDED(session.As(&control)) &&
                SUCCEEDED(control->GetProcessId(&pid)) && pid && SUCCEEDED(control->GetState(&state)) &&
                state != AudioSessionStateExpired)
                candidates[pid] |= state == AudioSessionStateActive;
        }
    }
}

class Completion final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IActivateAudioInterfaceCompletionHandler, FtmBase> {
  public:
    Handle done{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    HRESULT result = E_PENDING;
    ComPtr<IAudioClient> activated;
    STDMETHODIMP ActivateCompleted(IActivateAudioInterfaceAsyncOperation* op) override {
        ComPtr<IUnknown> unknown;
        HRESULT activation{};
        result = op->GetActivateResult(&activation, &unknown);
        if (SUCCEEDED(result)) result = activation;
        if (SUCCEEDED(result)) result = unknown ? unknown.As(&activated) : E_NOINTERFACE;
        SetEvent(done);
        return S_OK;
    }
};
} // namespace

std::vector<AppTarget> discoverApps() {
    if (!supportsAppAudio()) return {};
    std::map<DWORD, bool> candidates;
    EnumWindows(
        [](HWND hwnd, LPARAM arg) -> BOOL {
            if (IsWindowVisible(hwnd) && GetWindowTextLengthW(hwnd) > 0 && !GetWindow(hwnd, GW_OWNER)) {
                DWORD pid{};
                GetWindowThreadProcessId(hwnd, &pid);
                if (pid) reinterpret_cast<std::map<DWORD, bool>*>(arg)->try_emplace(pid, false);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&candidates));
    addSessions(candidates);
    // Collapse same-executable child renderers into the application root.
    // Never promote an unrelated parent (e.g. Explorer) to capture target.
    std::map<DWORD, DWORD> parent;
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{sizeof(entry)};
    if (Process32FirstW(snapshot, &entry)) {
        do {
            parent[entry.th32ProcessID] = entry.th32ParentProcessID;
        } while (Process32NextW(snapshot, &entry));
    }
    const auto self = GetCurrentProcessId();
    // Capturing a launcher above Kotoa would include Kotoa's own render
    // streams (and potentially most of the desktop) in the process tree.
    std::set<DWORD> feedback{self};
    auto child = describeApp(self);
    while (child.pid && parent.contains(child.pid) && feedback.size() < 32) {
        const DWORD pid = parent.at(child.pid);
        if (!pid || feedback.contains(pid)) break;
        auto launcher = describeApp(pid);
        if (!launcher.pid || launcher.created > child.created) break;
        feedback.insert(pid);
        child = std::move(launcher);
    }
    std::map<DWORD, AppTarget> roots;
    for (auto [pid, playing] : candidates) {
        if (feedback.contains(pid)) continue;
        auto app = describeApp(pid);
        if (!app.pid) continue;
        for (unsigned depth = 0; depth < 32 && parent.contains(app.pid); ++depth) {
            const auto ancestor = parent.at(app.pid);
            if (!ancestor || ancestor == app.pid) break;
            auto other = describeApp(ancestor);
            if (!other.pid || other.created > app.created || _wcsicmp(other.image.c_str(), app.image.c_str()))
                break;
            app = std::move(other);
        }
        if (feedback.contains(app.pid)) continue;
        auto& saved = roots.try_emplace(app.pid, app).first->second;
        saved.playing |= playing;
    }
    std::vector<AppTarget> result;
    for (auto& [pid, app] : roots) result.push_back(std::move(app));
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        if (a.playing != b.playing) return a.playing > b.playing;
        return a.image < b.image;
    });
    return result;
}

HRESULT activateApp(DWORD pid, IAudioClient** client, std::stop_token stop) {
    if (!pid || pid == GetCurrentProcessId() || !supportsAppAudio()) return E_INVALIDARG;
    auto completion = Make<Completion>();
    if (!completion || !completion->done.value) return E_OUTOFMEMORY;
    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.TargetProcessId = pid;
    params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
    PROPVARIANT options{};
    options.vt = VT_BLOB;
    options.blob.cbSize = sizeof(params);
    options.blob.pBlobData = reinterpret_cast<BYTE*>(&params);
    ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    const HRESULT hr =
        ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &options,
                                    completion.Get(), &operation);
    if (FAILED(hr)) return hr;
    for (int i = 0; i < 250 && !stop.stop_requested(); ++i) {
        if (WaitForSingleObject(completion->done, 20) == WAIT_OBJECT_0) {
            if (FAILED(completion->result)) return completion->result;
            *client = completion->activated.Detach();
            return S_OK;
        }
    }
    return HRESULT_FROM_WIN32(stop.stop_requested() ? ERROR_CANCELLED : ERROR_TIMEOUT);
}
} // namespace kotoa
