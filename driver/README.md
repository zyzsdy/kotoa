# Kotoa Virtual Audio · Windows x64 驱动原型

**未签名，未加载验证。** 不要在日常使用或直播的电脑上安装。0.2 版的物理设备、应用进程捕获、OBS 插件、VB-CABLE 和 Banana 模式都能在没有这个驱动的情况下工作。仅验证四入四出时需要在隔离测试环境完成测试签名和安装，并在 Kotoa 里切到「Kotoa 测试驱动」。构建脚本只生成文件，不修改系统驱动、证书或启动选项。

## 结构

- 单个 `Root\KotoaAudio` 适配器注册 8 对 PortCls WaveRT 与 Topology 子设备。Play 1–4 为 Windows 播放方向，Mic 1–4 为录音方向。每端为 48,000 Hz、立体声、有符号 16 位 PCM。第一版按共享模式设计，每个 Wave 过滤器向系统音频引擎提供一条流。
- `Stream.cpp` 使用系统计时器模拟循环缓冲位置。通知与位置查询共用样本游标。按时间差和余数推进样本，分配缓冲后检查 MDL 实际大小。可能等待的定时器与缓冲释放在被动级别执行。
- `Adapter.cpp` 提供独占控制设备 `\\.\KotoaAudioBridge`。ACL 向系统、管理员及交互登录用户授予相应访问权。当前原型没有把访问限制到特定用户态可执行程序，也没有多用户隔离。只在无敏感音频的专用环境中验证。
- `Transport.h` 定义固定长 7,696 字节、无指针、带版本号的双向缓冲包。用户态每 5 ms 读取各 Play 的 240 帧，同时提交各 Mic 的 240 帧。方向、长度、使能位和版本均受约束。驱动不自动把同编号的 Play 复制到 Mic。
- `Channel.h` 为每端维护独立的 4,096 帧队列。未挂接、缺数据或关闭桥接时补零。允许短暂积累，避免持续播放过期数据。队列欠载、溢出与活动位随包返回。运行中的处理图、插件和跨采样率转换都在用户态。

## 离线构建与检查

在源码根目录使用 PowerShell 和 VS 2022 x64 工具链。

```powershell
& '.\scripts\Driver.ps1'
& '.\scripts\Build.ps1' -Driver -Check -Package
```

第一条命令可以单独编译和检查驱动，第二条完成桌面、离线测试与分包。首次构建使用 NuGet 下载 WDK 及其 SDK 依赖。产物为 `build\driver\package\KotoaAudio.sys`、`KotoaAudio.inf` 和 `KotoaAudio.cat`。检查包括 InfVerif 的 Windows 与硬件兼容模式、ApiValidator、Inf2Cat。成功生成目录文件仍需后续签名。

`virtual_matrix.exe --self-test` 仅运行内存模拟。与实际驱动共用通道传输逻辑，要求正确连接通过、故意对调第一个 Mic 的左右声道被检出、断开后静音。它不调用 Windows 音频客户端，也不加载内核驱动。

## 专用测试机验收

以下步骤**尚未执行**。在有还原点的独立 Windows x64 测试环境中，由驱动测试人员完成合规签名与测试部署。不要把个人麦克风、会议或直播设备转接进测试环境。

1. 确认只有一个 Kotoa 适配器，设备管理器无启动错误。保留默认名称，核对声音面板的 4 个 Play 与 4 个 Mic。检查未启动 Kotoa 时所有 Mic 静音。
2. 关闭桌面宿主和其他音频程序。在驱动测试包的根目录运行下列命令。工具检查桥接名称、应用可见的端点名称和适配器标识。缺少或重复任一设备都会退出，不回退到默认设备。

   ```powershell
   & '.\virtual_matrix.exe' --in-isolated-vm
   ```

   工具会实际打开 8 条虚拟流，播放约 −30 dBFS 的独立左右声道测量信号。它将 Play 2、3、4、1 依次转给 Mic 1、2、3、4，核对全部流同时运行、各频率相对幅度和关闭桥接后的静音。请保存输出与退出码。通过标准包括其他通道测试频率幅度低于目标频率的 10%，关闭桥接 300 ms 后采样峰值低于 0.0001。该检查只定位明显串音，不能替代音质或稳定性测试。
3. 关闭工具，在桌面宿主把「日常连麦直播」另存为测试副本。点左下角的后端名称选择「Kotoa 测试驱动」。在设备绑定中将会议麦克风改为 Kotoa Mic 2，直播间改为 Kotoa Mic 1，会议回传改为 Kotoa Play 2。在画布中逐路确认采集和输出。仅在此驱动测试中，暂时禁用 Kotoa 的 OBS 音频源，改为在 OBS 只采集 Mic 1，会议应用使用 Mic 2 和 Play 2。逐路启用绑定的真实来源，核对只有目标端收到其声音。观察双客户端打开、共享模式音量、重采样、静音和应用重启行为。
4. 覆盖主程序退出、进程异常终止、设备停用和移除、休眠与恢复、音频服务重启以及重复创建和销毁流。记录设备端点 ID、无数据时的输出、通知与位置单调性、丢帧、CPU、池内存和时延。
5. 继续做 Driver Verifier、HLK、长期运行与签名审核。检查 ACL 和同机多会话访问策略。所有这些项目通过前，保持测试包和桌面包独立。

## 实现参考

- WDK 包恢复按 [Microsoft 的 NuGet 安装说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/install-the-wdk-using-nuget)组织。
- 子设备、引脚和名称参考 [音频端点构建规则](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-endpoint-builder-algorithm)及[端点友好名称](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/friendly-names-for-audio-endpoint-devices)。
- 流的生命周期参考 [NewStream](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/portcls/nf-portcls-iminiportwavert-newstream)、[AllocatePagesForMdl](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/portcls/nf-portcls-iportwavertstream-allocatepagesformdl)、[FreeAudioBuffer](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/portcls/nf-portcls-iminiportwavertstream-freeaudiobuffer)。
- 清理路径参考 [ExDeleteTimer](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-exdeletetimer) 与 [IoQueueWorkItem](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-ioqueueworkitem) 的调用级别要求。
