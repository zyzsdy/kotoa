# Kotoa 同类产品调研

2026-12-27 查阅产品官网、手册和开发文档。以下为资料对照，尚未做同机延迟或稳定性实测。

## 从开播前的三个问题出发

1. 观众、自己、连麦对方分别能听到什么？
2. 给人声换一个降噪插件，需要改几处？能不能单独让耳机里的音乐小一点？
3. 连麦对方听到回声，能不能从会议麦克风逆向找到多余的那条线？

| 产品 | 已有做法 | Kotoa 的取舍 |
| --- | --- | --- |
| [Voicemeeter Banana](https://vb-audio.com/Voicemeeter/banana.htm) | 3 路物理和 2 路虚拟输入，输出同样是 3+2，按钮选择总线 | 保留一路信号能去多个目的地的直观操作。面板从空白或模板开始，按需增加节点。 |
| [Elgato Wave Link](https://www.elgato.com/us/en/s/wave-link-app) | 来源和目标混音构成矩阵，可为直播、VOD 和通话配置不同混音，支持 Windows VST3 和 macOS AU | 需要能按目的地追溯来源，特别是判断会议麦克风是否混入了会议回传。 |
| [Routling](https://routling.com/) | 与目标最近。画布连线、独立线增益、线上插件链、虚拟设备、应用捕获、延迟检查 | 把插件放在混音器内部。一次处理的人声可分给直播与会议，只有不同的处理需求才分叉建新混音器。 |
| [Gig Performer](https://gigperformer.com/docs/GP6/UserGuide/wiring-view.html) | 插件和设备都有可接线端口，支持一对多 | 把串联隐含在有序插件列表里，辅助输入仍能直接接线，减少普通链路占用的画布面积。 |
| [Loopback](https://www.rogueamoeba.com/loopback/) | macOS 上把应用和物理来源组合成虚拟音频设备，支持虚拟通路和监听 | 需要区分外部软件选择的系统端点和 Kotoa 内部信号方向，监听可单独路由。 |

## Windows 接入路线

- [WASAPI 进程回环](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/)能按进程树捕获声音，原有播放仍在继续。它不能单独给会议软件增加一个可选的录音设备。若同时开启回环和直通，要提示重复监听。
- [VB-CABLE](https://vb-audio.com/Cable/)把播放端音频转到录音端，可作对照测试。[TVirtAudio](https://www.thesycon.com/eng/virtual_audiodriver.shtml)提供创建与销毁端点和私有流的 SDK。项目已选自研，原型不要求安装这两种产品。
- [Microsoft Simple Audio Sample](https://github.com/microsoft/Windows-driver-samples/blob/main/audio/simpleaudiosample/README.md)演示虚拟扬声器和麦克风的 WaveRT 路径。[SysVAD](https://learn.microsoft.com/en-us/samples/microsoft/windows-driver-samples/sysvad-virtual-audio-device-driver-sample/)可参考多端点实现。样例能枚举设备和音频能跨进程送达需要分别验证。
- 驱动可先离线编译。内核加载、系统端点枚举、OBS 和腾讯会议互通需在隔离的 Windows 测试环境验收。公开分发前按[微软驱动签名说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/driver-signing-offerings)核对 HLK、签名和发布渠道。
