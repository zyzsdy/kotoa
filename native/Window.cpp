// SPDX-License-Identifier: AGPL-3.0-only
#include "Session.h"
#include "Shortcuts.h"
#include "Profile.h"
#include "Updates.h"
#include <future>
#include <shobjidl.h>
#include "ObsInstall.h"
#include <windows.h>
#include <windowsx.h>
#include <wtsapi32.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <wrl.h>
#include <WebView2.h>

namespace kotoa {
namespace {
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
constexpr auto mainUri = L"https://kotoa.internal/index.html";
constexpr auto miniUri = L"https://kotoa.internal/index.html?mini";
constexpr auto trayEvent = WM_APP + 14;
constexpr auto pickFolderEvent = WM_APP + 15;
constexpr COLORREF frameOutline = RGB(96, 102, 112);

int border(HWND hwnd) {
    return IsZoomed(hwnd) ? 0 : MulDiv(4, GetDpiForWindow(hwnd), 96);
}

bool applySystemFrame(HWND hwnd) {
    constexpr auto corners = DWMWCP_ROUND;
    return SUCCEEDED(
               DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners))) &&
           SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &frameOutline, sizeof(frameOutline)));
}

File pickDirectory(HWND owner, const File& initial) {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return {};
    dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT);
    ComPtr<IShellItem> folder, picked;
    if (initial.isDirectory() &&
        SUCCEEDED(SHCreateItemFromParsingName(initial.getFullPathName().toWideCharPointer(), nullptr,
                                              IID_PPV_ARGS(&folder))))
        dialog->SetFolder(folder.Get());
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&picked))) return {};
    PWSTR path = nullptr;
    if (FAILED(picked->GetDisplayName(SIGDN_FILESYSPATH, &path))) return {};
    const File result{Text(path)};
    CoTaskMemFree(path);
    return result;
}

struct Surface {
    HWND hwnd = nullptr;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> web;
    bool loaded = false;
    void resize() {
        RECT rect{};
        if (controller && GetClientRect(hwnd, &rect)) {
            if (IsIconic(hwnd)) return;
            if (!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE)) {
                const int d = border(hwnd);
                InflateRect(&rect, -d, -d);
            }
            controller->put_Bounds(rect);
            controller->NotifyParentWindowPositionChanged();
        }
    }
    void send(const Value& value) const {
        if (web && loaded) web->PostWebMessageAsJson(json(value).toWideCharPointer());
    }
    void close() {
        loaded = false;
        if (controller) controller->Close();
        web.Reset();
        controller.Reset();
    }
};
struct Desktop {
    HINSTANCE instance;
    const bool smoke;
    bool safe;
    File directory = File::getSpecialLocation(File::currentExecutableFile).getParentDirectory();
    Profile storage{smoke ? directory.getChildFile("validation") : dataFolder()};
    File profile = storage.current;
    bool dark = true, dragRegions = false, systemFrame = false;
    Text locale =
        Text(juce::SystemStats::getDisplayLanguage()).upToFirstOccurrenceOf("-", false, true).toLowerCase();

    // These errors can occur before the WebView or its translations exist.
    void fatal(const char* zh, const char* en, const char* ja) {
        report(Text::fromUTF8(locale == "zh" ? zh : locale == "ja" ? ja : en));
    }
    std::future<Release> update;
    Profile::Choice choice = Profile::Choice::invalid;
    int lastMaximized = -1;
    void windowState() {
        const int maximized = IsZoomed(main.hwnd) ? 1 : 0;
        if (maximized == lastMaximized) return;
        lastMaximized = maximized;
        main.send(object({{"type", "windowState"},
                          {"maximized", bool(maximized)},
                          {"dragRegions", dragRegions},
                          {"profile", profile.getFullPathName()},
                          {"profileFallback", storage.fallback},
                          {"defaultProfile", storage.base.getFullPathName()}}));
    }
    File marker = profile.getChildFile("session.running");
    File screenshots = directory.getChildFile("validation");
    ComPtr<ICoreWebView2Environment> environment;
    Surface main, mini;
    std::unique_ptr<Session> session;
    std::unique_ptr<Shortcuts> shortcuts;
    bool locked = false, asleep = false;
    NOTIFYICONDATAW tray{};
    bool barVisible = false, horizontal = false, running = true, trayAdded = false;
    int pinCount = 0, exitCode = 0;
    bool barMonitor = false;
    int opacity = 249, opacityGoal = 249;
    ULONGLONG started = GetTickCount64(), readyAt = 0;
    int phase = 0, captured = 0, telemetry = 0;
    bool hasLevels = false, acknowledged = false, capturedMini = false;

    Desktop(HINSTANCE h, bool automated, bool forceSafe) : instance(h), smoke(automated), safe(forceSafe) {}
    ~Desktop() {
        running = false;
        if (shortcuts) {
            if (!smoke) WTSUnRegisterSessionNotification(main.hwnd);
            shortcuts.reset();
        }
        if (trayAdded) Shell_NotifyIconW(NIM_DELETE, &tray);
        if (session && !session->shutdown() && !exitCode)
            fatal("连接或插件状态保存失败。请检查用户目录。下次启动将进入安全模式。",
                  "Could not save connections or plug-in states. Check your user folder. Kotoa will start in "
                  "safe mode next time.",
                  "接続またはプラグインの状態を保存できません。ユーザーフォルダーを確認してください。次回はセ"
                  "ーフモードで起動します。");
        session.reset();
        mini.close();
        main.close();
        if (mini.hwnd && IsWindow(mini.hwnd)) DestroyWindow(mini.hwnd);
        if (main.hwnd && IsWindow(main.hwnd)) DestroyWindow(main.hwnd);
        environment.Reset();
        if (!smoke && !exitCode && readyAt) marker.deleteFile();
    }
    void report(const Text& text, int code = 1) {
        exitCode = code;
        if (smoke)
            screenshots.getChildFile("status.txt").replaceWithText(text);
        else
            MessageBoxW(main.hwnd, text.toWideCharPointer(), L"Kotoa", MB_ICONERROR);
        PostQuitMessage(code);
    }
    static LRESULT CALLBACK dispatch(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* app = reinterpret_cast<Desktop*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            app = static_cast<Desktop*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        }
        if (!app || !app->running) return DefWindowProcW(hwnd, msg, wp, lp);
        const bool isMini = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE) != 0;
        auto& surface = isMini ? app->mini : app->main;
        switch (msg) {
        case WM_NCCALCSIZE:
            if (!isMini) {
                if (wp && IsZoomed(hwnd)) {
                    auto* box = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                    MONITORINFO monitor{sizeof(monitor)};
                    if (GetMonitorInfoW(MonitorFromRect(&box->rgrc[0], MONITOR_DEFAULTTONEAREST), &monitor))
                        box->rgrc[0] = monitor.rcWork;
                }
                return 0;
            }
            break;
        case WM_NCHITTEST:
            if (!isMini) {
                RECT rect{};
                GetWindowRect(hwnd, &rect);
                const auto d = border(hwnd);
                const auto x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
                if (x < rect.left + d)
                    return y < rect.top + 3 * d       ? HTTOPLEFT
                           : y >= rect.bottom - 3 * d ? HTBOTTOMLEFT
                                                      : HTLEFT;
                if (x >= rect.right - d)
                    return y < rect.top + 3 * d       ? HTTOPRIGHT
                           : y >= rect.bottom - 3 * d ? HTBOTTOMRIGHT
                                                      : HTRIGHT;
                if (y < rect.top + d)
                    return x < rect.left + 3 * d ? HTTOPLEFT : x >= rect.right - 3 * d ? HTTOPRIGHT : HTTOP;
                if (y >= rect.bottom - d)
                    return x < rect.left + 3 * d     ? HTBOTTOMLEFT
                           : x >= rect.right - 3 * d ? HTBOTTOMRIGHT
                                                     : HTBOTTOM;
                return HTCLIENT;
            }
            break;
        case WM_ERASEBKGND:
            if (!isMini) {
                RECT rect{};
                GetClientRect(hwnd, &rect);
                HDC dc = reinterpret_cast<HDC>(wp);
                const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
                if (!app->systemFrame && !IsZoomed(hwnd)) {
                    const int stroke = MulDiv(1, GetDpiForWindow(hwnd), 96);
                    SetDCBrushColor(dc, frameOutline);
                    FillRect(dc, &rect, brush);
                    InflateRect(&rect, -stroke, -stroke);
                }
                SetDCBrushColor(dc, app->dark ? RGB(21, 25, 33) : RGB(248, 250, 253));
                FillRect(dc, &rect, brush);
                return 1;
            }
            break;
        case WM_MOUSEACTIVATE:
            if (isMini) return MA_NOACTIVATE;
            break;
        case WM_GETMINMAXINFO:
            if (!isMini) {
                auto* limits = reinterpret_cast<MINMAXINFO*>(lp);
                const auto dpi = GetDpiForWindow(hwnd);
                limits->ptMinTrackSize = {MulDiv(1024, dpi, 96), MulDiv(680, dpi, 96)};
                return 0;
            }
            break;
        case WM_DPICHANGED: {
            const auto* r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOACTIVATE | SWP_NOZORDER);
            surface.resize();
            return 0;
        }
        case WM_SIZE:
            if (!isMini && app->main.loaded && wp != SIZE_MINIMIZED) app->windowState();
            if (!isMini && wp == SIZE_MINIMIZED && app->barVisible && app->trayAdded)
                ShowWindow(hwnd, SW_HIDE);
            surface.resize();
            // Repaint the exposed resize margin, including the new edges after shrinking.
            if (!isMini && wp != SIZE_MINIMIZED) InvalidateRect(hwnd, nullptr, TRUE);
            return 0;
        case WM_MOVE:
            if (surface.controller) surface.controller->NotifyParentWindowPositionChanged();
            break;
        case WM_EXITSIZEMOVE:
            if (isMini) app->snapBar();
            break;
        case WM_TIMER:
            if (!isMini) app->tick();
            return 0;
        case WM_INPUT:
            if (!isMini && app->shortcuts) app->shortcuts->raw(reinterpret_cast<void*>(lp));
            break; // DefWindowProc must clean up foreground raw input.
        case WM_INPUT_DEVICE_CHANGE:
            if (!isMini && app->shortcuts && wp == GIDC_REMOVAL) app->shortcuts->keyboardRemoved();
            break;
        case WM_WTSSESSION_CHANGE:
            if (!isMini && app->shortcuts) {
                if (wp == WTS_SESSION_LOCK) app->locked = true;
                if (wp == WTS_SESSION_UNLOCK) app->locked = false;
                app->shortcuts->suspend(app->locked || app->asleep);
            }
            break;
        case WM_POWERBROADCAST:
            if (!isMini && app->session && wp == PBT_APMSUSPEND)
                app->session->suspend(Text::fromUTF8("系统休眠，所有设备已安全静音。唤醒后请逐路确认。"));
            if (!isMini && app->shortcuts && (wp == PBT_APMSUSPEND || wp == PBT_APMRESUMEAUTOMATIC)) {
                app->asleep = wp == PBT_APMSUSPEND;
                app->shortcuts->suspend(app->locked || app->asleep);
            }
            return TRUE;
        case pickFolderEvent:
            if (!isMini && !app->smoke) app->chooseFolder(wp != 0, lp != 0);
            return 0;
        case trayEvent:
            if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) app->restore();
            return 0;
        case WM_CLOSE:
            if (isMini)
                app->toggleBar(false);
            else
                PostQuitMessage(app->exitCode);
            return 0;
        case WM_ENDSESSION:
            if (wp) PostQuitMessage(0);
            break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    void restore() {
        if (smoke) return;
        ShowWindow(main.hwnd, SW_RESTORE);
        SetForegroundWindow(main.hwnd);
    }
    void snapBar() {
        if (!mini.hwnd) return;
        RECT old{};
        GetWindowRect(mini.hwnd, &old);
        MONITORINFO info{sizeof(info)};
        GetMonitorInfoW(MonitorFromWindow(mini.hwnd, MONITOR_DEFAULTTONEAREST), &info);
        auto r = info.rcWork;
        const int d = GetDpiForWindow(mini.hwnd);
        pinCount = session->pins();
        barMonitor = session->monitoring();
        auto w = MulDiv(horizontal ? 164 + pinCount * 180 + (barMonitor ? 206 : 0) : (barMonitor ? 110 : 88),
                        d, 96);
        auto h = MulDiv(horizontal ? 64 : 150 + pinCount * 79 + (barMonitor ? 103 : 0), d, 96);
        w = std::min(w, int(r.right - r.left));
        h = std::min(h, int(r.bottom - r.top));
        auto left = std::clamp(old.left, r.left, r.right - w);
        auto top = std::clamp(old.top, r.top, r.bottom - h);
        if (horizontal)
            top = top + h / 2 > (r.top + r.bottom) / 2 ? r.bottom - h : r.top;
        else
            left = left + w / 2 > (r.left + r.right) / 2 ? r.right - w : r.left;
        SetWindowPos(mini.hwnd, HWND_TOPMOST, left, top, w, h, SWP_NOACTIVATE);
        mini.resize();
    }
    void toggleBar(bool show) {
        if (!mini.hwnd && show) {
            RECT r{};
            GetWindowRect(main.hwnd, &r);
            mini.hwnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
                                        L"KotoaMeterBar", L"Kotoa", WS_POPUP, r.right - 100, r.top + 48, 88,
                                        580, nullptr, nullptr, instance, this);
            if (!mini.hwnd) {
                error([this](const Value& m) { main.send(m); }, Text::fromUTF8("无法创建悬浮条"));
                return;
            }
            SetLayeredWindowAttributes(mini.hwnd, 0, BYTE(opacity), LWA_ALPHA);
            attach(true);
        }
        barVisible = show;
        if (show) {
            snapBar();
            session->miniState(horizontal);
            if (!smoke) {
                ShowWindow(mini.hwnd, SW_SHOWNOACTIVATE);
                if (!trayAdded) trayAdded = !!Shell_NotifyIconW(NIM_ADD, &tray);
            }
        } else {
            ShowWindow(mini.hwnd, SW_HIDE);
            if (trayAdded) {
                Shell_NotifyIconW(NIM_DELETE, &tray);
                trayAdded = false;
            }
            if (!IsWindowVisible(main.hwnd)) restore();
        }
    }
    void chooseFolder(bool userProfile, bool reset) {
        if (!userProfile) {
            const auto dir = pickDirectory(main.hwnd, {});
            if (dir != File{}) session->addPluginFolder(dir);
            return;
        }
        const auto dir = reset ? storage.base : pickDirectory(main.hwnd, profile);
        if (dir == File{}) return;
        choice = storage.choose(dir);
        if (choice == Profile::Choice::invalid || choice == Profile::Choice::same) {
            main.send(
                object({{"type", "error"},
                        {"error", Text::fromUTF8(choice == Profile::Choice::same
                                                     ? "已在使用该目录"
                                                     : "请选择可写的本机空目录或已有的 Kotoa 用户目录")}}));
        } else {
            main.send(object({{"type", "profileChoice"},
                              {"path", dir.getFullPathName()},
                              {"existing", choice == Profile::Choice::existing}}));
        }
    }
    void request(const Value& msg, bool isBar) {
        const auto action = msg["type"].toString();
        if (isBar) {
            if (action == "miniReady") {
                mini.loaded = true;
                session->miniState(horizontal);
            }
            if (action == "restore") {
                restore();
                toggleBar(false);
            }
            if (action == "opacity") opacityGoal = bool(msg["active"]) ? 250 : 166;
            if (action == "dragMini" && !smoke) {
                ReleaseCapture();
                PostMessageW(mini.hwnd, WM_NCLBUTTONDOWN, HTCAPTION, GetMessagePos());
            }
            if (action == "flip") {
                horizontal = !horizontal;
                snapBar();
                session->miniState(horizontal);
            }
            if (action == "miniAction") {
                // Silence at the native boundary even if the main WebView is throttled.
                // Only recovery is delegated to its confirmation dialog.
                if (msg["action"] == "panic" && !session->muted())
                    session->command(object({{"type", "panic"}, {"value", true}}));
                else
                    main.send(msg);
            }
            if (action == "clearClip") session->command(msg);
            return;
        }
        if (!shortcuts && action == "shortcutConfig" && !smoke) {
            error([this](const Value& m) { main.send(m); }, Text::fromUTF8("无法监测系统锁屏，已暂停快捷键"));
            return;
        }
        if (shortcuts) {
            if (action == "shortcutConfig") return shortcuts->configure(msg);
            if (action == "shortcutLearn") return shortcuts->learn(msg["device"].toString());
            if (action == "shortcutTyping") return shortcuts->typing(bool(msg["active"]));
            if (action == "shortcutFeedback") return shortcuts->publish(msg);
            if (action == "shortcutFailed") return shortcuts->failed(str(msg["source"]));
            if (action == "sync" && str(msg["scene"]["id"]) != session->currentScene()) shortcuts->reset();
        }
        if (action == "ready") {
            main.loaded = true;
            if (!smoke) readyAt = GetTickCount64();
            windowState();
            if (storage.fallback)
                error([this](const Value& m) { main.send(m); },
                      Text::fromUTF8("所选用户目录不可用，已打开默认目录并暂停自动连接"));
        }
        if (action == "imported" && !smoke && storage.importFile().existsAsFile()) {
            if (!storage.importFile().deleteFile())
                fatal("无法完成用户数据导入", "Could not complete user data import.",
                      "ユーザーデータの読み込みに失敗しました。");
            return;
        }
        if (action == "appearance") {
            dark = bool(msg["dark"]);
            locale = msg["locale"].toString();
            BOOL value = dark;
            DwmSetWindowAttribute(main.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &value, sizeof(value));
            InvalidateRect(main.hwnd, nullptr, TRUE);
            return;
        }
        if (action == "window" && !smoke) {
            const auto op = msg["action"].toString();
            if (op == "minimize") ShowWindow(main.hwnd, SW_MINIMIZE);
            if (op == "maximize") ShowWindow(main.hwnd, IsZoomed(main.hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            if (op == "close") PostMessageW(main.hwnd, WM_CLOSE, 0, 0);
            if (!dragRegions && op == "drag") {
                ReleaseCapture();
                PostMessageW(main.hwnd, WM_NCLBUTTONDOWN, HTCAPTION, GetMessagePos());
            }
            return;
        }
        if (action == "checkUpdate" && !smoke) {
            if (!update.valid()) {
                try {
                    update = std::async(std::launch::async, checkRelease);
                } catch (const std::system_error&) {
                    main.send(object({{"type", "update"}, {"status", "failed"}, {"tag", ""}}));
                }
            }
            return;
        }
        if ((action == "addFolder" || action == "pickProfile") && !smoke) {
            // A modal shell dialog pumps its own message loop. Run it after
            // the WebView callback unwinds so WebView2 is never re-entered.
            PostMessageW(main.hwnd, pickFolderEvent, action == "pickProfile", bool(msg["reset"]));
            return;
        }
        if (action == "activateProfile" && !smoke) {
            if (choice == Profile::Choice::invalid ||
                storage.selected.getFullPathName() != msg["path"].toString() || !session->flush() ||
                !storage.activate(msg["storage"], choice)) {
                main.send(object({{"type", "error"},
                                  {"error", Text::fromUTF8("无法切换用户目录，请检查目录权限和剩余空间")}}));
            } else {
                PostMessageW(main.hwnd, WM_CLOSE, 0, 0);
            }
            choice = Profile::Choice::invalid;
            return;
        }
        if (action == "mini") {
            toggleBar(!barVisible);
            return;
        }
        if (action == "restore") {
            restore();
            return;
        }
        if (action == "installObs") {
            if (smoke) return;
            const auto result = installObsPlugin(directory.getFullPathName().toWideCharPointer());
            const auto message = Text::fromUTF8(obsInstallMessage(result));
            if (result == ObsInstall::installed)
                main.send(object({{"type", "notice"}, {"message", message}}));
            else
                main.send(object({{"type", "error"}, {"error", message}}));
            return;
        }
        if (action == "openResource") {
            if (smoke) return;
            // Fixed destinations only. No URL, file name or executable comes from the WebView.
            Text target;
            if (msg["id"] == "releases") target = "https://github.com/zyzsdy/kotoa/releases/latest";
            if (msg["id"] == "license") target = "https://www.gnu.org/licenses/agpl-3.0.html";
            if (msg["id"] == "credits") target = directory.getChildFile("THIRD_PARTY.md").getFullPathName();
            if (msg["id"] == "banana") target = "https://vb-audio.com/Voicemeeter/banana.htm";
            if (msg["id"] == "vbweb") target = "https://vb-audio.com/Cable/";
            if (msg["id"] == "cable" || msg["id"] == "obs") {
                const auto folder = directory.getChildFile(msg["id"] == "obs" ? "obs" : "VB-CABLE");
                if (folder.isDirectory())
                    target = folder.getFullPathName();
                else if (msg["id"] == "cable")
                    target = "https://vb-audio.com/Cable/";
            }
            if (target.isEmpty() || INT_PTR(ShellExecuteW(main.hwnd, L"open", target.toWideCharPointer(),
                                                          nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                main.send(object({{"type", "error"},
                                  {"error", Text::fromUTF8("无法打开资源，请查看完整桌面包中的安装说明")}}));
            return;
        }
        if (smoke && (action == "resume" || action == "resumeAsio" || action == "scan" ||
                      action == "inspectAsio" || action == "asioPanel"))
            return;
        session->command(msg);
        if (barVisible && (session->pins() != pinCount || session->monitoring() != barMonitor)) snapBar();
    }
    void send(const Value& value) {
        if (!running) return;
        const auto type = value["type"].toString();
        if (type == "releaseShortcuts") {
            if (shortcuts) shortcuts->reset();
            return;
        }
        if (type == "safety" && bool(value["panic"]) && shortcuts) shortcuts->reset();
        if (type != "miniState") main.send(value);
        if (barVisible && (type == "miniState" || type == "meters")) mini.send(value);
        if (smoke && type == "meters") {
            ++telemetry;
            for (auto& row : *value["levels"].getArray())
                if (row[0] == "obs" && double(row[1]) == -120.) hasLevels = true;
        }
        if (smoke && type == "ack") acknowledged = true;
        if (smoke && (type == "reject" || type == "error")) report(json(value));
    }
    void attach(bool isBar) {
        auto& surface = isBar ? mini : main;
        const auto hr = environment->CreateCoreWebView2Controller(
            surface.hwnd,
            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([this, isBar](
                                                                                    HRESULT result,
                                                                                    ICoreWebView2Controller*
                                                                                        controller)
                                                                                    -> HRESULT {
                if (FAILED(result) || !controller) {
                    fatal("无法创建 WebView2 控件", "Failed to create the WebView2 control.",
                          "WebView2 コントロールを作成できません。");
                    return S_OK;
                }
                auto& s = isBar ? mini : main;
                s.controller = controller;
                controller->get_CoreWebView2(&s.web);
                ComPtr<ICoreWebView2Controller2> c2;
                if (SUCCEEDED(s.controller.As(&c2))) c2->put_DefaultBackgroundColor({255, 15, 17, 21});
                ComPtr<ICoreWebView2Settings> settings;
                s.web->get_Settings(&settings);
                settings->put_AreDefaultContextMenusEnabled(FALSE);
                settings->put_IsStatusBarEnabled(FALSE);
                settings->put_IsZoomControlEnabled(FALSE);
                settings->put_AreDevToolsEnabled(FALSE);
                ComPtr<ICoreWebView2Settings9> settings9;
                if (!isBar && SUCCEEDED(settings.As(&settings9)))
                    dragRegions = SUCCEEDED(settings9->put_IsNonClientRegionSupportEnabled(TRUE));
                ComPtr<ICoreWebView2Settings3> settings3;
                if (SUCCEEDED(settings.As(&settings3)))
                    settings3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
                ComPtr<ICoreWebView2_3> local;
                const auto dir = directory.getChildFile("ui").getFullPathName();
                if (FAILED(s.web.As(&local)) || FAILED(local->SetVirtualHostNameToFolderMapping(
                                                    L"kotoa.internal", dir.toWideCharPointer(),
                                                    COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS))) {
                    fatal("WebView2 无法载入本地界面，请更新运行时",
                          "WebView2 cannot load the local interface. Update the runtime.",
                          "ローカル画面を表示できません。WebView2 ランタイムを更新してください。");
                    return S_OK;
                }
                EventRegistrationToken token{};
                s.web->add_ProcessFailed(
                    Callback<ICoreWebView2ProcessFailedEventHandler>(
                        [this, isBar](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
                            COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                            args->get_ProcessFailedKind(&kind);
                            if (!running || !session) return S_OK;
                            if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
                                kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
                                kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE) {
                                session->suspend(Text::fromUTF8("界面异常，已停止所有外部音频"));
                                if (isBar &&
                                    kind != COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
                                    toggleBar(false);
                                    mini.close();
                                    if (mini.hwnd) DestroyWindow(mini.hwnd);
                                    mini.hwnd = nullptr;
                                } else
                                    fatal(
                                        "控制界面异常，已停止音频。请重启 Kotoa。",
                                        "Interface failure. Audio stopped. Restart Kotoa.",
                                        "画面のエラーにより音声を停止しました。Kotoa を再起動してください。");
                            }
                            return S_OK;
                        })
                        .Get(),
                    &token);
                s.web->add_PermissionRequested(
                    Callback<ICoreWebView2PermissionRequestedEventHandler>(
                        [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
                            args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
                            return S_OK;
                        })
                        .Get(),
                    &token);
                s.web->add_NavigationStarting(
                    Callback<ICoreWebView2NavigationStartingEventHandler>(
                        [this, isBar](ICoreWebView2*,
                                      ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                            LPWSTR uri = nullptr;
                            args->get_Uri(&uri);
                            if ((isBar ? mini : main).loaded || !uri ||
                                wcscmp(uri, isBar ? miniUri : mainUri) != 0)
                                args->put_Cancel(TRUE);
                            CoTaskMemFree(uri);
                            return S_OK;
                        })
                        .Get(),
                    &token);
                s.web->add_NewWindowRequested(
                    Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                        [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                            args->put_Handled(TRUE);
                            return S_OK;
                        })
                        .Get(),
                    &token);
                s.web->add_WebMessageReceived(
                    Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                        [this, isBar](ICoreWebView2*,
                                      ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                            LPWSTR origin = nullptr, payload = nullptr;
                            args->get_Source(&origin);
                            if (origin && wcscmp(origin, isBar ? miniUri : mainUri) == 0 &&
                                SUCCEEDED(args->get_WebMessageAsJson(&payload)) && payload &&
                                wcslen(payload) <= 16 * 1024 * 1024) {
                                const auto msg = juce::JSON::parse(Text(payload));
                                if (msg.isObject()) request(msg, isBar);
                            }
                            CoTaskMemFree(payload);
                            CoTaskMemFree(origin);
                            return S_OK;
                        })
                        .Get(),
                    &token);
                s.resize();
                controller->put_IsVisible(TRUE);
                wchar_t language[LOCALE_NAME_MAX_LENGTH]{};
                LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), language,
                                 LOCALE_NAME_MAX_LENGTH, 0);
                auto init = object(
                    {{"language", smoke ? Text("zh-CN") : Text(language)}, {"dragRegions", dragRegions}});
                if (!isBar && storage.importFile().existsAsFile()) {
                    const auto seed = juce::JSON::parse(storage.importFile());
                    if (!seed.isObject()) {
                        fatal("用户数据导入文件损坏", "User data import file is damaged.",
                              "インポートファイルが破損しています。");
                        return S_OK;
                    }
                    put(init, "storage", seed);
                }
                const auto script = "window.kotoaHost=" + json(init);
                const auto hr = s.web->AddScriptToExecuteOnDocumentCreated(
                    script.toWideCharPointer(),
                    Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
                        [this, isBar](HRESULT status, LPCWSTR) -> HRESULT {
                            if (FAILED(status))
                                fatal("无法加载用户配置", "Cannot load the user profile.",
                                      "ユーザー設定を読み込めません。");
                            else
                                (isBar ? mini : main).web->Navigate(isBar ? miniUri : mainUri);
                            return S_OK;
                        })
                        .Get());
                if (FAILED(hr))
                    fatal("无法初始化用户配置", "Cannot initialize the user profile.",
                          "ユーザー設定を初期化できません。");
                return S_OK;
            }).Get());
        if (FAILED(hr))
            fatal("无法初始化 WebView2 窗口", "Cannot initialize the WebView2 window.",
                  "WebView2 ウィンドウを初期化できません。");
    }
    bool create() {
        if (!directory.getChildFile("ui/index.html").existsAsFile()) {
            fatal("缺少 ui/index.html，请先构建界面并放在 Kotoa.exe 旁。",
                  "Missing ui/index.html. Place the built UI next to Kotoa.exe.",
                  "ui/index.html がありません。ビルドした画面を Kotoa.exe と同じ場所に置いてください。");
            return false;
        }
        profile.createDirectory();
        WNDCLASSEXW cls{sizeof(cls)};
        cls.hInstance = instance;
        cls.lpfnWndProc = dispatch;
        cls.hCursor = LoadCursor(nullptr, IDC_ARROW);
        cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
        if (!cls.hIcon) cls.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        cls.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        cls.lpszClassName = L"KotoaWorkspace";
        if (!RegisterClassExW(&cls)) return false;
        cls.lpszClassName = L"KotoaMeterBar";
        if (!RegisterClassExW(&cls)) return false;
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const auto dpi = GetDpiForSystem();
        RECT r{0, 0, MulDiv(smoke ? 1440 : 1280, dpi, 96), MulDiv(smoke ? 900 : 800, dpi, 96)};
        InflateRect(&r, MulDiv(4, dpi, 96), MulDiv(4, dpi, 96));
        const int w = r.right - r.left, h = r.bottom - r.top;
        main.hwnd = CreateWindowExW(0, L"KotoaWorkspace", L"Kotoa", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                    (work.right + work.left - w) / 2, (work.top + work.bottom - h) / 2, w, h,
                                    nullptr, nullptr, instance, this);
        if (!main.hwnd) return false;
        BOOL frameDark = TRUE;
        DwmSetWindowAttribute(main.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &frameDark, sizeof(frameDark));
        systemFrame = applySystemFrame(main.hwnd);
        tray.cbSize = sizeof(tray);
        tray.hWnd = main.hwnd;
        tray.uID = 1;
        tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        tray.uCallbackMessage = trayEvent;
        tray.hIcon = cls.hIcon;
        wcscpy_s(tray.szTip, L"Kotoa");
        if (!smoke) {
            safe = safe || marker.existsAsFile();
            if (!marker.replaceWithText(KOTOA_VERSION)) {
                fatal("无法写入用户目录，请检查目录权限和剩余空间。",
                      "Cannot write to the user folder. Check folder permissions and free space.",
                      "ユーザーフォルダーに書き込めません。権限と空き容量を確認してください。");
                return false;
            }
        }
        session = std::make_unique<Session>(
            profile, [this](const Value& v) { send(v); }, safe, !smoke && !storage.fallback);
        if (smoke) {
            // No physical input registration in isolated web/host tests.
            shortcuts = std::make_unique<Shortcuts>(*session, [this](const Value& v) { main.send(v); });
        } else if (WTSRegisterSessionNotification(main.hwnd, NOTIFY_FOR_THIS_SESSION)) {
            shortcuts =
                std::make_unique<Shortcuts>(*session, [this](const Value& v) { main.send(v); }, main.hwnd);
        }
        SetTimer(main.hwnd, 1, 15, nullptr);
        if (!smoke)
            ShowWindow(main.hwnd, (w > work.right - work.left || h > work.bottom - work.top) ? SW_MAXIMIZE
                                                                                             : SW_SHOWNORMAL);
        const auto user = profile.getChildFile("WebView").getFullPathName();
        const auto hr = CreateCoreWebView2EnvironmentWithOptions(
            nullptr, user.toWideCharPointer(), nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [this](HRESULT status, ICoreWebView2Environment* env) -> HRESULT {
                    if (FAILED(status) || !env) {
                        fatal("请检查 Microsoft Edge WebView2 Runtime",
                              "Check the Microsoft Edge WebView2 Runtime.",
                              "Microsoft Edge WebView2 Runtime を確認してください。");
                        return S_OK;
                    }
                    environment = env;
                    attach(false);
                    return S_OK;
                })
                .Get());
        if (FAILED(hr))
            fatal("找不到 Microsoft Edge WebView2 Runtime", "Microsoft Edge WebView2 Runtime not found.",
                  "Microsoft Edge WebView2 Runtime が見つかりません。");
        return true;
    }
    void capture(Surface& surface, const Text& filename) {
        ComPtr<IStream> stream;
        const auto file = screenshots.getChildFile(filename).getFullPathName();
        if (FAILED(SHCreateStreamOnFileEx(file.toWideCharPointer(),
                                          STGM_WRITE | STGM_CREATE | STGM_SHARE_EXCLUSIVE,
                                          FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream))) {
            report("capture stream failed");
            return;
        }
        surface.web->CapturePreview(
            COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream.Get(),
            Callback<ICoreWebView2CapturePreviewCompletedHandler>([this, stream](HRESULT result) -> HRESULT {
                if (FAILED(result))
                    report("WebView2 capture failed");
                else {
                    stream->Commit(STGC_DEFAULT);
                    ++captured;
                }
                return S_OK;
            }).Get());
    }
    void tick() {
        if (!session) return;
        if (shortcuts) shortcuts->tick();
        session->tick();
        if (update.valid() && update.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto result = update.get();
            main.send(
                object({{"type", "update"}, {"status", Text(result.status)}, {"tag", Text(result.tag)}}));
        }
        if (barVisible && opacity != opacityGoal) {
            opacity += std::clamp(opacityGoal - opacity, -14, 14);
            SetLayeredWindowAttributes(mini.hwnd, 0, BYTE(opacity), LWA_ALPHA);
        }
        if (!smoke) return;
        const auto now = GetTickCount64();
        if (now - started > 30000) {
            report("timeout phase " + Text(phase) + " telemetry " + Text(telemetry));
            return;
        }
        if (!session->ready() || !acknowledged) return;
        if (!readyAt) readyAt = now;
        const auto age = now - readyAt;
        if (phase == 0 && age > 1300 && hasLevels) {
            RECT window{}, client{};
            GetWindowRect(main.hwnd, &window);
            GetClientRect(main.hwnd, &client);
            wchar_t title[64]{};
            GetWindowTextW(main.hwnd, title, 64);
            if (Text(title) != "Kotoa" || window.right - window.left != client.right ||
                window.bottom - window.top != client.bottom ||
                SendMessageW(main.hwnd, WM_NCHITTEST, 0, MAKELPARAM(window.left + 1, window.top + 1)) !=
                    HTTOPLEFT) {
                report("custom window frame mismatch");
                return;
            }
            capture(main, "canvas.png");
            toggleBar(true);
            phase = 1;
        }
        if (phase == 1 && captured >= 1 && age > 1700) {
            main.send(object({{"type", "capture"}, {"view", "trace"}}));
            phase = 2;
        }
        if (phase == 2 && age > 2200) {
            capture(main, "trace.png");
            phase = 3;
        }
        if (phase == 3 && captured >= 2 && age > 2600) {
            main.send(object({{"type", "capture"}, {"view", "live"}}));
            phase = 4;
        }
        if (phase == 4 && age > 3550) {
            capture(main, "live.png");
            phase = 5;
        }
        if (phase == 5 && mini.loaded && age > 3800) {
            capture(mini, "mini.png");
            phase = 6;
        }
        if (phase == 6 && captured == 4) {
            main.send(object({{"type", "capture"}, {"view", "connections"}}));
            readyAt = now;
            phase = 7;
            return;
        }
        if (phase == 7 && age > 550) {
            capture(main, "connections.png");
            phase = 8;
        }
        if (phase == 8 && captured == 5) {
            main.send(object({{"type", "capture"}, {"view", "general"}}));
            readyAt = now;
            phase = 9;
            return;
        }
        if (phase == 9 && age > 430) {
            capture(main, "settings.png");
            phase = 10;
        }
        if (phase == 10 && captured == 6) {
            main.send(object({{"type", "capture"}, {"view", "plugins"}}));
            readyAt = now;
            phase = 11;
            return;
        }
        if (phase == 11 && age > 430) {
            capture(main, "plugins.png");
            phase = 12;
        }
        if (phase == 12 && captured == 7) {
            main.send(object({{"type", "capture"}, {"view", "about"}}));
            readyAt = now;
            phase = 13;
            return;
        }
        if (phase == 13 && age > 430) {
            capture(main, "about.png");
            phase = 14;
        }
        if (phase == 14 && captured == 8) {
            main.send(object({{"type", "capture"}, {"view", "shortcuts"}}));
            readyAt = now;
            phase = 15;
            return;
        }
        if (phase == 15 && age > 600) {
            capture(main, "shortcuts.png");
            phase = 16;
        }
        if (phase == 16 && captured == 9 && hasLevels && telemetry > 60) {
            report(Text::fromUTF8("OK · frames ") + Text(juce::int64(session->frames())) +
                       Text::fromUTF8(" · meter messages ") + Text(telemetry) +
                       (dragRegions ? " | WebView drag regions" : " | native drag fallback"),
                   0);
            phase = 17;
        }
    }
};
} // namespace

int runDesktop(HINSTANCE instance, bool smoke, bool safe) {
    Desktop app(instance, smoke, safe);
    if (!app.create()) return 2;
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return app.exitCode;
}
} // namespace kotoa
