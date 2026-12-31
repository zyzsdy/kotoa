# Kotoa 0.4.0 · 组件与许可

Kotoa 本项目代码选择 [GNU Affero General Public License v3.0](LICENSE)（`AGPL-3.0-only`）。桌面包的 `licenses` 文件夹保留了运行时组件的上游声明。源码包中的版本、下载方式和校验值见 `CMakeLists.txt`、`native/PluginHost.cmake`、`obs/Plugin.cmake`、`scripts/Dependencies.ps1`、`scripts/Package.ps1` 及 `web/package-lock.json`。

## 外部音频软件

- **VB-CABLE** 是 VB-Audio Software 提供的捐赠软件（donationware）。来源为 [www.vb-cable.com](https://www.vb-cable.com/)，欢迎捐赠支持作者。桌面包中的 `VB-CABLE/VBCABLE_Driver_Pack46.zip` 是[官方标准包](https://download.vb-audio.com/Download_CABLE/VBCABLE_Driver_Pack46.zip)的原样副本，版权和许可均归原作者。程序不自动安装。Kotoa 的源码许可不适用于这个独立归档。没有附带 VB-CABLE A+B 或 C+D。
- **Voicemeeter Banana** 是 VB-Audio 的捐赠软件。来源为 [www.voicemeeter.com](https://www.voicemeeter.com/)，欢迎捐赠。用户自行安装。Kotoa 按 [Remote API 文档](https://download.vb-audio.com/Download_CABLE/VoicemeeterRemoteAPI.pdf)动态调用已安装的 x64 DLL，桌面包没有附带 Voicemeeter、Remote DLL 或 SDK。
- [VB-Audio 的许可与分发条件](https://vb-audio.com/Services/licensing.htm)适用于上述产品。专业用途需购买相应许可。在员工或最终用户无法自行识别产品或支持作者的专业环境中分发时，分发方须按部署数量购买许可。参见 [VB-Audio 商店](https://shop.vb-audio.com/)。
- **OBS Studio** 由用户安装。Kotoa 音频源使用 [libobs 32.0.1](https://github.com/obsproject/obs-studio/tree/32.0.1/libobs) 的公开接口编译，运行时由 OBS 加载。OBS 的 GPL 声明见 `licenses/OBS/COPYING`。桌面包仅提供本项目的插件和说明，源码在对应版本源码包的 `obs/` 目录。

## 桌面宿主与界面

| 组件 | 项目中的用途 | 上游声明 |
| --- | --- | --- |
| [Boost 1.87.0](https://www.nuget.org/packages/boost/1.87.0) | Asio 和 Beast 头文件，用于 OSC 及 WebSocket | [Boost Software License 1.0](https://www.boost.org/LICENSE_1_0.txt) |
| [Stream Deck](https://docs.elgato.com/streamdeck/sdk/references/websocket/plugin/) | 独立插件使用 Stream Deck 提供的 Node.js 运行环境和 WebSocket 接口。Elgato CLI 与 ws 仅用于开发和测试 | 开发依赖见 `streamdeck/package-lock.json`，未随插件分发 |
| [JUCE 9.0.7](https://github.com/juce-framework/JUCE/releases/tag/9.0.7) | VST2 / VST3 宿主和插件编辑器 | 本项目采用 AGPLv3 选项。见 `licenses/JUCE/LICENSE.md`，框架所含依赖见同目录 `JUCE.spdx.json` |
| [FST 0.177.0](https://git.iem.at/zmoelnig/FST/-/tree/v0.177.0) | 为 JUCE 提供 VST2 兼容接口头文件 | GPL-3.0-or-later，见 `licenses/FST/LICENSE` 和 `licenses/FST/README.md` |
| [Steinberg VST3 SDK](https://github.com/steinbergmedia/vst3sdk) | 使用 JUCE 随附的 SDK | `licenses/VST3/LICENSE.txt`，MIT |
| [Steinberg ASIO SDK](https://www.steinberg.net/developers/) | JUCE 所附的 ASIO 接口头文件，用于与用户安装的声卡驱动通信 | 本项目采用 GPLv3 选项，见 `licenses/ASIO/LICENSE.txt`。[GPLv3 全文](https://www.gnu.org/licenses/gpl-3.0.html)随包保存在 `licenses/FST/LICENSE` |
| [Microsoft.Web.WebView2](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.4443.33) | WebView2 接口与静态加载器 | `licenses/WebView2/LICENSE.txt` 和 `NOTICE.txt` |
| [React、React DOM 和 Scheduler](https://github.com/facebook/react) | 画布和控台组件 | 各自目录中的 `LICENSE`，MIT |
| [Lucide React](https://lucide.dev/) | 界面图标 | `licenses/lucide-react/LICENSE`，含 ISC 与 MIT 声明 |
| [Plus Jakarta Sans](https://github.com/tokotype/PlusJakartaSans) 和 [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono) | 本地界面字体，使用 Fontsource Variable 包 | `licenses/@fontsource-variable` 下各自的 SIL Open Font License 1.1 |

ASIO 是 Steinberg Media Technologies GmbH 的商标。Kotoa 不附带声卡厂商的 ASIO 驱动或 ASIO4ALL。

构建脚本 `native/PluginHost.cmake` 在构建目录生成适配后的 FST 头文件，补齐 JUCE 使用的结构布局和操作码。脚本还生成两份调整后的 JUCE 头文件，让 VST2 的构造和回调使用同一个外壳子插件 ID，旧版处理接口在音频块长度变化时复用预分配缓冲区。VST3 扫描先读取分类，在初始化组件前排除乐器。构建不需要 Steinberg VST2 SDK。

Microsoft Edge WebView2 Runtime 由系统环境提供。构建工具与 WDK 通过各自安装渠道取得。用户安装的第三方插件、预设和音频内容不包含在 Kotoa 包内。文档中的产品名称用于说明测试与互通场景。Windows 安装程序由 [NSIS 3.13](https://nsis.sourceforge.io/) 生成，使用 Modern UI 2 和 LZMA 压缩，许可见 [NSIS COPYING](https://nsis.sourceforge.io/License)。对应的安装脚本位于源码包的 `scripts` 目录。桌面包不含 Kotoa 实验性内核驱动。
