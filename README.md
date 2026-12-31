# Kotoa

**Windows x64 · 0.4.0**　[快速上手](docs/quick-start.md) · [OBS 插件](obs/README.md) · [音频后端与验证](docs/07-audio-backends.md) · [测试驱动](driver/README.md)

用一张图把麦克风、音乐、游戏和连麦声音送给观众、耳机和会议软件。每个混音器都有独立的采样率、声道布局、插件链和主推子。点击目的地即可反查它实际接入的主路和侧链。

![Kotoa 桌面程序的路由画布](docs/screenshots/canvas.png)

截图来自隔离的桌面自动化验证。采集和播放在验证期间保持静音。

## 运行

**[下载 Kotoa v0.4.0 安装程序](https://github.com/zyzsdy/kotoa/releases/download/v0.4.0/Kotoa-Setup-0.4.0-x64.exe)** · [ZIP 解压版、源码和 SHA-256 校验值](https://github.com/zyzsdy/kotoa/releases/tag/v0.4.0)

运行 `Kotoa-Setup-0.4.0-x64.exe`，默认安装到当前用户的 `%LOCALAPPDATA%\Programs\Kotoa`，无需管理员权限。也可以选择其他可写的空文件夹。安装完成后从开始菜单打开 Kotoa。升级时先退出 Kotoa，再运行新版安装程序，自动沿用原目录。卸载会保留场景与设置。

使用 ZIP 时请完整解压，再打开 `Kotoa\Kotoa.exe`。两种方式均需要 [Microsoft Edge WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/)。[应用音频捕获](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/)需要 Windows 内部版本 20348 或更高，推荐 Windows 11。

**首次在场景中使用设备时，请先确认采集或发声。** 第一次打开「日常连麦直播」时，程序会尝试绑定 Windows 默认录音设备和默认物理播放设备。请先核对设备、监听音量和发送目标。切回已配置的场景时，Kotoa 会恢复已确认且仍匹配的连接。左下角可打开[音频连接与虚拟后端](docs/screenshots/connections.png)。详细步骤见[快速上手](docs/quick-start.md)。

| 场景 | 连接方式 |
| --- | --- |
| 仅使用物理设备、应用和 OBS | 在左下角「音频连接」中选择「不使用虚拟音频」，也可单独关闭 ASIO。两项设置都随场景保存 |
| 普通耳机低延迟监听 | 在「监听输出」的设备绑定里选择 [WASAPI 独占](docs/quick-start.md#用-wasapi-独占模式监听)。麦克风可单独选择共享或独占，OBS 保留独立的直播混音 |
| 专业声卡低延迟监听 | 在[添加节点 → ASIO](docs/quick-start.md#用-asio-声卡低延迟监听)中启用 ASIO 并选择厂商 x64 驱动，读取单声道和立体声通道，配置场景采样率和缓冲 |
| 直播与录制 | 从 Kotoa 安装随附的 x64 插件，在 OBS 添加「Kotoa 音频源」并选 OBS 1。可用四路，无需安装虚拟声卡 |
| 腾讯会议与直播同时使用 | 默认后端 VB-CABLE。独立安装随附的标准原包，在腾讯会议选麦克风 `CABLE Output`。默认只有人声送到会议，来宾声音进入 OBS |
| 另需两对虚拟端点 | 自行安装 [Voicemeeter Banana](https://vb-audio.com/Voicemeeter/banana.htm)，在 Kotoa 切至 Banana。首次确认后通过 Remote API 连接 V1/V2 并接管 B1/B2 |
| 开源版四入四出测试 | 在专用测试系统中对独立包完成测试签名并安装，选择「Kotoa 测试驱动」 |

标准 [VB-CABLE](https://www.vb-cable.com/) 和 [Voicemeeter Banana](https://www.voicemeeter.com/) 是 VB-Audio 的捐赠软件，欢迎捐赠。专业用途需要购买许可，参见 [VB-Audio 许可与分发规则](https://vb-audio.com/Services/licensing.htm)。桌面包只附原版标准 VB-CABLE ZIP，不自动安装或修改系统默认设备。

## 画布和混音

- 在空白处按住左键拖动画布，按住 Ctrl 滚动滚轮缩放。按住 Ctrl 点击多个节点即可多选。
- 拖动推子或旋钮、滚动滚轮或按方向键时，按住 Shift 可微调。推子每步微调 0.1 dB，置顶悬浮条的滚轮操作也适用。
- 选中连线，在右侧调节发送量（0–100%）或更改取点。主路和侧链可分别调节，发送量越小，线条越淡，最低保留 35% 不透明度。引擎同时检查主路与侧链的环路。
- 可在 44.1 / 48 kHz、单声道和立体声之间路由。引擎在汇合点对齐重采样与插件报告的延迟，用 10 ms 淡变处理常规切换。
- 物理设备卡片自动跟随声道格式。麦克风只有一侧有声时，直接在卡片上选择该侧。单耳监听时，在耳机卡片上选择「合并」。[设备格式与声道选择](docs/quick-start.md#麦克风和耳机的声道)
- 混音器上的 **M** 静音推子后信号，**S** 可以同时独奏多个通道。**独奏会影响所有输出，包括 OBS 和会议。** 点击底部的独奏计数可一次取消全部独奏。
- 普通混音器卡片提供声相、立体声宽度、左右互换和极性反转。点击标题左侧的绿点可直通整个混音器，推子后静音和每条连线的发送量仍然有效。
- 内置噪声门限、EQ、侧链压缩器、母带限幅器和单声道合并。单击插件名称调整参数，设置随场景保存。[混音器和内置插件](docs/quick-start.md#混音器和内置插件)
- 默认扫描和加载本机 x64 VST3 效果器，可在「全局设置 → VST 插件」启用 VST2。可打开原生编辑器，按场景保存插件状态。
- 点击混音器标题旁的图钉，将通道固定到直播控台。默认按画布从上到下、每行从左到右排列。控台自动锁定路由，仍可左右拖动卡片顶部的手柄排序。手动顺序随场景保存，置顶悬浮条按相同顺序显示通道，支持调节音量、静音、独奏和紧急总静音。
- 在[直播控台](docs/quick-start.md#在直播控台监视响度)选择一路推子后混音器或输出，控台与悬浮条同步显示短时响度、真峰值和最近 60 秒的响度曲线。「悬浮条通道」可以单独选择显示哪些混音器。
- 同款插件在采样率、声道和侧链布局相同的场景之间共用实例，各场景分别保存参数、旁通和推子设置。切换时复用两边都已确认的相同设备连接。可在场景菜单中另存副本或删除场景。删除最后一个场景时会新建空白场景。

| [逆向溯源](docs/screenshots/trace.png) | [直播控台](docs/screenshots/live.png) | [悬浮条](docs/screenshots/mini.png) |
| --- | --- | --- |
| 查看会议链路，检查回传风险 | 面向开播时的通道与输出监视 | 独立置顶小窗 |

**当前验证范围**　已验证 UGREEN / Realtek 的 WASAPI 共享模式收发时钟、真实进程回环和 OBS 32.0.1 的 libobs 插件接收。WASAPI 独占已用模拟驱动验证收发和监听分路，实际设备兼容性和往返延迟待实测。ASIO 已覆盖模拟多通道驱动和本机 ASIO4ALL 静音回调，厂商声卡的实际通道映射、往返延迟和听感待硬件验证。VB-CABLE 完成原包和识别逻辑检查，Banana 使用模拟 Remote DLL 做回调与连接测试。实际会议通话、Banana 实装和自研驱动加载仍需现场验证。第三方插件和 ASIO 驱动在宿主进程内运行。正式开播前请先做一段本地录制。

## 全局设置

拖动顶栏的 Kotoa 图标或空白区域移动窗口。把鼠标停在图标上可以查看操作名称。点击右上角的全局设置按钮可打开以下页面。

- **常规**　选择浅色、深色或跟随系统，切换简体中文、English 和日本語。主题和语言默认跟随系统。也可在这里选择本机用户目录。
- **[快捷键与外部控制](docs/shortcuts.md)**　通过后台键盘、XInput 手柄、Stream Deck、OSC 或 WebSocket 操作混音器、插件、场景与窗口。支持按住说话、临时调整、循环和一键多动作。网络默认关闭。
- **VST 插件**　启用或停用 VST2，管理扫描目录，查看跳过的模块及原因。添加效果器时可按厂商或分类浏览，用星标、侧链和备注筛选。参阅[插件设置和排查](docs/quick-start.md#使用-vst2-和-vst3)。
- **[关于与更新](docs/screenshots/about.png)**　查看版本、许可与开源致谢。点击「检查更新」时才访问 [GitHub 最新正式版](https://github.com/zyzsdy/kotoa/releases/latest)，从网页重定向读取版本标签。仅提示有无更新，由用户自行下载。

## 在 Windows 从源码构建

本轮环境为 Visual Studio 2022、MSVC x64、Windows SDK、CMake 3.29、Ninja、PowerShell 7、Node.js 24、npm 11 和 Microsoft Edge。安装 VS 的「使用 C++ 的桌面开发」及 CMake 工具。构建脚本自动进入开发环境，按锁文件恢复 npm 包，使用 NuGet 获取 WebView2 SDK 和 Boost 头文件，按 SHA-256 校验 JUCE 和 FST。第一次构建需要联网。

在项目根目录运行以下任一命令。

```powershell
# 桌面程序，输出 build\desktop\Kotoa.exe
& '.\scripts\Build.ps1'

# 单独构建 Stream Deck 插件，输出 build\com.zyzsdy.kotoa.streamDeckPlugin
Push-Location 'streamdeck'
try { npm ci; npm run pack -- --force --no-update-check } finally { Pop-Location }

# 构建桌面、NSIS 安装器、ZIP 解压版和项目源码包
& '.\scripts\Build.ps1' -Package

# 同时执行自动化测试
& '.\scripts\Build.ps1' -Check -Package

# 加上独立的 WDK 离线构建和未签名测试包
& '.\scripts\Build.ps1' -Check -Package -Driver
```

- `-SkipRestore` 复用已恢复的 `.deps` 和 `web\node_modules`。可在 `.deps` 缓存 `JUCE-9.0.7.zip`、`FST-v0.177.0.zip`、`obs-studio-32.0.1.zip` 和打包所需的 `VBCABLE_Driver_Pack46.zip`。构建会核对 SHA-256。用 `-Jobs 4` 等选项限制并行编译数量。
- `-Check` 运行 Vitest、Edge 中的 Playwright、CTest 和隐藏的原生窗口测试。后者将截图和状态写至可执行文件旁的 `validation`，使用独立资料目录。有本地 OBS 时额外测试插件，非标准位置可在 CMake 中指定 `KOTOA_OBS_BIN`。配合 `-Package` 还会解压桌面 ZIP 复测。真实麦克风与进程回环探针需[单独运行](docs/07-audio-backends.md)。
- `-SidechainPlugin '完整的本地 VST 压缩器路径'` 可额外运行已安装的外部侧链压缩器测试。该测试按 Pro-C 2 的参数名选择外部输入，其他效果器可能需要专用配置。
- `ctest --test-dir 'build/desktop' -R '^scene-switching$' --output-on-failure` 用模拟设备和本地测试插件核对多场景实例数量、参数恢复、切换回滚和设备确认记录。
- `ctest --test-dir 'build/desktop' -R '^vst2-host$' --output-on-failure` 使用本地构建的 VST2 和 VST3 测试插件验证扫描、外壳子插件、音频处理、播放位置及场景状态。用 `& '.\build\desktop\vst_tests.exe' '完整的插件路径' --effect 'WLM Meter Stereo'` 可在独立进程中离线检查已安装的指定效果器。
- `-Package` 需要 [NSIS 3](https://nsis.sourceforge.io/Download)（已验证 3.13）。脚本在 `.deps\nsis`、默认安装目录或 PATH 查找 `makensis.exe`。产物和 `SHA256SUMS.txt` 写入 `out`。安装器和解压版使用同一份文件清单。
- 在未安装 Kotoa 的干净测试账户中，可单独运行 `& '.\scripts\Test-Installer.ps1' -Version '0.4.0'`。它会实际安装、升级和卸载，检查当前用户的注册表、开始菜单、文件哈希与用户文件保留情况。可用 `-PreviousSetup` 指定旧版安装程序的完整路径做跨版本验证。
- `-Driver` 会下载 WDK NuGet 包并编译内核组件，不会安装、签名、改证书或改启动项。

### 只开发界面

```powershell
Push-Location -LiteralPath '.\web'
npm ci
npm run dev
Pop-Location
```

在终端显示的本机地址打开预览。浏览器可以编辑、保存和测试画布交互，浏览器的场景存储与桌面程序分开。实时音频、电平、原生插件窗口和悬浮条需要桌面宿主。

### 只开发可移植引擎

```powershell
cmake -S . -B 'build/engine' -DKOTOA_DESKTOP=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build 'build/engine' --config Release
ctest --test-dir 'build/engine' -C Release --output-on-failure
```

## 源码导航

| 目录 | 内容 |
| --- | --- |
| [engine](engine/) | 独立 C++20 音频图、状态化重采样、延迟补偿、内置处理和时钟缓冲 |
| [native](native/) | Win32 与 WebView2，ASIO、WASAPI、进程回环、Banana Remote API、VST2 / VST3 宿主、音频线程 |
| [obs](obs/) | OBS 音频源插件、共享内存协议与安装说明 |
| [web/src](web/src/) | React、TypeScript、SVG 画布，场景模型、状态同步和三种视图 |
| [driver](driver/) | WDM PortCls WaveRT 虚拟声卡、INF 和私有传输协议 |
| [tests](tests/) 与 [web/tests](web/tests/) | 引擎、桌面、传输、插件、场景与操作测试 |
| [scripts](scripts/) | 本地依赖恢复、编译、测试与打包 |
| [docs](docs/) | 原始设计、开发现状及实机截图 |

代码采用 [AGPL-3.0-only](LICENSE)。第三方组件和字体声明见 [THIRD_PARTY.md](THIRD_PARTY.md)。
