# 0.3.0 · 音频连接与验证

[快速上手](quick-start.md) · [OBS 安装](../obs/README.md) · [测试驱动](../driver/README.md) · [组件许可](../THIRD_PARTY.md)

![Kotoa 桌面端的音频连接面板与会议麦克风绑定](screenshots/connections.png)

## 从应用声音到两份混音

「日常连麦直播」使用一只麦克风和两个应用来源。播放器与腾讯会议照常向耳机播放，Kotoa 在 Windows 音频引擎处分别捕获它们。人声、音乐和会议回传送入直播母带，OBS 插件接收 `obs:1`。会议上行 `mic:1` 只接人声。应用回传不会自动接入同一个会议的上行。新用户的默认场景会尝试绑定 Windows 默认录音设备和默认物理播放设备。若耳机已经播放应用原声，请在采集相同应用前停止这一路监听，或改用独立设备。

- [Session.cpp](../native/Session.cpp) 启动时先枚举设备，再加载场景并连接设备。首次使用时自动连接已绑定的 WASAPI 设备。默认录音设备可以是 Voicemeeter 的混音输出，当前后端管理的端点不会被重复接入。已识别的虚拟线缆不自动用于监听输出。正常退出时保存连接和紧急总静音状态到 `connections.json`。下次启动时核对场景、后端和端点，并为应用进程额外核对 PID 与创建时间。停止的端点保持停止，安全模式、设备重新插入、切换场景和更换后端都需要逐路确认。
- [ProcessCapture.cpp](../native/ProcessCapture.cpp) 合并有窗口的应用和 WASAPI 播放会话。以可执行文件完整路径识别来源，独立同名实例再用 PID 和创建时间区分。通过 [Windows 应用回环接口](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/)捕获目标及子进程。支持 Build 20348 起的系统。进程结束、目标无效或访问失败时停止采集，禁止回退到默认设备或全桌面。浏览器标签、应用内部不同音轨和受保护内容无法保证分别捕获。
- [Devices.cpp](../native/Devices.cpp) 在单独线程打开共享模式 WASAPI 端点。枚举、场景绑定和真正打开音频流分开执行。应用音频、物理设备与 OBS 输出在三种后端下均可配合使用。后端管理的原始端点不会同时列为普通输入和输出，避免绕过逻辑路由造成回授。
- [物理设备格式](https://learn.microsoft.com/en-us/windows/win32/coreaudio/pkey-audioengine-deviceformat)来自 Windows 的共享模式端点属性。只读取属性不会启动采集。连接时用 [GetMixFormat](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-getmixformat) 判断音频引擎声道数，也可在端点未提供属性时补充显示。应用请求 48 kHz 浮点流。单声道输入在进入路由图前复制到双侧，单声道输出在所有引用求和后取左右平均。两声道及以上设备请求立体声流，交给 WASAPI 做格式转换。
- [声道控制](../engine/Graph.cpp) 在每张设备卡片单独生效。双声道麦克风的原始峰值在提取或合并之前测量。报告两个声道的接口可能只接了一支话筒，短时间一侧安静也可能是正常的立体声内容，因此不根据静音自动改路由。
- [场景存储](../web/src/sceneStore.ts) 先备份再迁移可辨识的 0.1 预设。原始副本在 WebView2 本地存储的 `kotoa.scenes.v1.v01.<时间>`。保留自定义的测试驱动路由。当前后端保存在场景的 `backend` 中，切换时释放旧连接，保留节点、插件和连线，等待逐路授权。

| 场景后端 | Kotoa 输入 | Kotoa 输出 | 运行条件 |
| --- | --- | --- | --- |
| `cable`（默认） | 应用或物理来源 | `mic:1` 写 CABLE Input，对端读 CABLE Output | 用户单独安装随附的标准原包 |
| `banana` | `play:1/2` 为 V1 / V2 | `mic:1/2` 为 B1 / B2 | 用户安装 Banana，Kotoa 调用 Remote API |
| `native` | `play:1..4` 为 Kotoa Play | `mic:1..4` 为 Kotoa Mic | 隔离测试机，独立驱动需测试签名 |
| 所有后端 | — | `obs:1..4` 在 OBS 里选相同编号 | 随附的 Kotoa 音频源插件 |

### VB-CABLE

标准包来自 [VB-Audio](https://www.vb-cable.com/)。`scripts/Package.ps1` 校验 `VBCABLE_Driver_Pack46.zip` 的 SHA-256 为 `bc44e8974191a5a2427d6c979e2dab08dbb09925f3f435dfa2f0ba3e45b6eb90`，单独放入桌面分发包。没有解包重签、安装服务或自动安装。捐赠软件欢迎支持作者，专业部署需要按[厂商许可](https://vb-audio.com/Services/licensing.htm)支付授权费用。

识别依据来自原包 x64 INF 的引脚信息、适配器名称和端点描述。仅在唯一的标准发送端存在时开放 `mic:1`，打开前再次验证。CABLE In 16 Ch 与附加的 A/B/C/D 不会被当作标准发送端。安装后请在腾讯会议核对录音端也已启用。端点名称被修改、绑定失效或驱动不存在时，检查设备属性并刷新。

### Voicemeeter Banana

[Banana.cpp](../native/Banana.cpp) 只从本机注册的 Voicemeeter 安装目录加载 `VoicemeeterRemote64.dll`。首次确认虚拟路由后登录，必要时启动 Banana 并等待连接。核对运行版本为 Banana 后注册 [Remote API](https://download.vb-audio.com/Download_CABLE/VoicemeeterRemoteAPI.pdf) MAIN 回调。支持 44.1 / 48 kHz、每次最多 2048 帧。

- 标准布局有 62 个读通道和 40 个写通道。V1 和 V2 分别取下标 6、14 开始的左右声道。A1–A3 保留原混音，B1、B2 用 Kotoa 的左右声道覆盖写入下标 24、32 开始的两路。未使用的环绕声道、未启用或紧急静音的 B 路写零。
- 与其他版本或 MAIN 客户端冲突时拒绝接管。遇到格式变化、断连或回调超时，停止流、注销回调并登出，等待手动重试。不改写 Banana 持久参数或 Windows 默认端点。
- 根据 [Banana 手册](https://vb-audio.com/Voicemeeter/VoicemeeterBanana_UserManual.pdf#page=95)，未设置 A1 时可使用内部时钟。若已有 A1 指向断开的硬件，Banana 引擎可能无法启动。检查原硬件连接后再重试。
- 在连接期间单独停止一路会保持该路静音。全部停止、切换后端、退出或连接失效时，**Banana 会恢复它自身的路由**，此后 Kotoa 的总静音不再控制 B1/B2。开始或结束接管前先在通话应用中静音。原有 A 路若启用了监听仍会播放。

### OBS

[插件](../obs/Source.cpp) 通过 [OBS 音频源接口](https://docs.obsproject.com/reference-sources)注册 `kotoa_audio`，提供 48 kHz 双声道浮点 PCM。每路用当前 Windows 会话中的独立共享内存，固定单个发送端，允许多个接收器。每包 240 帧，32 个槽位。接收端对代号、序列号和 QPC 时间戳做校验，丢弃过期包，避免重连后播放上一段。只有确认发送后才会向映射写入声音。

已连接表示存在相同编号的接收器，不代表场景选中、轨道开启或来源已解除静音。同一会话下获得该映射访问权限的其他应用也能读取音频，请在可信的本机会话中使用。录制或推流由用户在 OBS 内控制。

## 麦克风短促断续的定位

本机用 UGREEN USB MIC-CM592 做输入、Realtek USB Audio 扬声器做输出。探针按 48 kHz 每 5 ms 处理 240 帧，取出麦克风缓冲立即丢弃，向扬声器写全零。没有把录音写入文件、转发给插件或监听回放。以下为同一设备上不同实现的独立计时，时长不同。

| 实现 | 计划时长 | 实际耗时 | 输入异常 | 输出异常 |
| --- | ---: | ---: | ---: | ---: |
| 旧周期定时器和旧队列 | 20 s | 21 270.423 ms | 19（含首包标记） | 126 |
| 只改为按绝对时间调度 | 25 s | 25 000.374 ms | 1（首包标记） | 0 |
| 新时钟、按设备周期预缓冲并分开计数 | 60 s | 60 000.489 ms | 0，另有 1 个首包标记 | 0 |
| 最终复测，使用系统报告的设备周期并在断流边界平滑过渡 | 60 s | 60 000.066 ms | 0，另有 1 个首包标记 | 0 |

旧实现 4000 次唤醒平均约 5.318 ms。即使没有一次超过原有的 9 ms 延迟告警阈值，处理 20 秒音频仍多用了 1.27 秒。设备会继续按真实时间传输数据，采集队列不断积压，播放队列则被耗尽。原有速率校正上限为 ±1500 ppm（0.15%），无法吸收这种累计偏差。跳过一段输入或突然补零会产生短促断续。扩大缓冲只能推迟这类问题的出现。

在不接设备的 10 ms 周期模拟中，旧定时器运行 12000 块耗时 63 476.11 ms，出现 48 次输入溢出和 342 次输出欠载。只更换调度方式后用时 60 000.146 ms，两项均为零。这与实机计时一致。测试检验了音频时钟与传输连续性，未采集真人朗读做主观听感比较，也不能排除声学、电气或外部插件问题。

### 改动和诊断

- [Timing.h](../native/Timing.h) 用单调高精度时钟确定每个 5 ms 周期的绝对截止时间，按剩余时间单次等待。短调度抖动可以追赶，长时间挂起后重新定位，避免补播旧音频。
- [ClockFifo.h](../engine/ClockFifo.h) 维持按设备包长确定的预缓冲，用小幅速率校正跟随设备。设备报告不连续时标记真实包边界。丢包、过载跳读和欠载恢复用 96 帧（48 kHz 时约 2 ms）的短淡变减小突跳。代价是需要排队预缓冲，画布显示的图内延迟不包含这段时间。
- 「引擎与设备」显示音频时钟迟到次数、各端点的缓冲帧数、校正 ppm、欠载、溢出和设备断流。首个 WASAPI 包携带的不连续标记单列。重新确认端点后重新计数。若仍有噪声，先看说话时是否有计数增长，再比较关掉噪声门、旁通 VST 插件 和停掉重复监听后的结果。

## 复测

运行 `scripts/Build.ps1 -Check -Driver -Package`。常规套件只用合成输入，不打开物理麦克风、扬声器、虚拟驱动或用户的 OBS 配置。

| 项目 | 已覆盖 | 待实装验证 |
| --- | --- | --- |
| 音频图 | 两个真实前端预设的主路、回传隔离、侧链、预推子和监听 | 真人通话、直播听感 |
| 缓冲 | ±250 ppm 各 30 分钟模拟，10 ms 突发和抖动，240 个不连续位置，溢出和欠载恢复，5 s 实时节拍 | 不同 USB 控制器、长时间录制负载 |
| 进程捕获 | 真实 Windows 回环，独立测试进程，校验 96 000 帧、997 Hz 反相双声道，退出时停止 | 目标会议客户端和具体播放器 |
| VB-CABLE | 原包校验、x64 驱动目录签名核对、端点正反例和反馈保护 | 安装与会议软件双端互通 |
| Banana | 模拟 x64 Remote DLL 的 9 个场景，6 组采样率与回调块长，V1/V2 分离、B 路隔离、A 路透传、紧急静音 | 实际安装、首次启动与外部 B1/B2 录音 |
| OBS | 32.0.1 的真实 libobs 加载 DLL，跨进程发送、检查来源和最终混音轨、通道切换、重连、关闭、安装目录与覆盖保护。另测四路同时发送和一路双接收 | OBS 图形界面录制、33 及以上版本宿主 |
| 自研驱动 | 编译、INF 与 API 验证、生成 CAT、内存中四入四出隔离 | 专用测试机签名、安装、加载与热插拔 |

### 需要明确设备名称的可选探针

在源码根目录使用下列命令。仅在设备所有者同意后运行。第一条只检验时序，第二条使用指定播放端运行单独测试进程，发送约 5 秒峰值为 −114 dBFS 的测试信号，并只捕获该进程。两条命令都不改变音量和系统默认设备。没有唯一匹配时直接退出。

```powershell
& '.\build\desktop\audio_probe.exe' --silent-timing '麦克风 (UGREEN USB MIC-CM592)' '扬声器 (Realtek USB Audio)' 60
& '.\build\desktop\process_probe.exe' --test-app '扬声器 (Realtek USB Audio)'
```

### OBS 混音验证

需要本机已安装 x64 OBS 和可用的 D3D11。CTest 找不到运行库时不会注册 `obs-integration`，可在配置阶段传入 `-DKOTOA_OBS_BIN=...`。测试通过临时会话名隔离 IPC，在构建目录中测试插件安装路径。libobs 在空白离屏画布上混音，不加载用户的场景，不打开系统录音、视频捕获或监听设备。

实测只看来源回调可能漏掉 OBS 的首尾截断。Kotoa 的 240 帧发送包小于 libobs 混音器的 1024 帧处理块。插件在一段音频开始时补上前置的 784 帧静音，结束时追加一个混音块的静音，让 OBS 读完不足一块的声音。10 轮短测试均在第一条混音轨收到 72 000 帧。另一次 60 秒测试共发送 12 000 包，混音轨收到 2 880 000 帧，未分配的第二轨始终静音。可运行下列命令复测长版本。

```powershell
$oldPath = $env:Path
try {
    $env:Path = "$env:ProgramFiles\obs-studio\bin\64bit;$oldPath"
    & '.\build\desktop\obs_tests.exe' '.\build\desktop\kotoa-audio.dll' --long
} finally { $env:Path = $oldPath }
```
