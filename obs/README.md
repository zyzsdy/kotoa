# Kotoa 音频源 · OBS Studio x64

Kotoa 0.3.0 在本机提供 OBS 1 至 OBS 4 四条独立的 48 kHz 立体声通路。插件不需要虚拟声卡。已用 Windows 版 OBS Studio 32.0.1 的 libobs 实测。请先退出 OBS，再安装或升级。

## 从 Kotoa 安装

在左下角打开「音频连接与虚拟后端 → 安装 OBS 插件」，核对位置后点「安装插件」。标准安装的 OBS 32 使用下方的 64bit 目录。针对 OBS 33 起的新布局，安装按钮把 DLL 放在插件根目录。程序通过注册表和安装文件的版本信息选择位置，不申请提权，不覆盖已有目录。如果提示无写入权限、需要升级或使用便携版，请看下面的手动步骤。

## 手动安装与升级

1. 在桌面包中打开 `obs`，复制整个 `kotoa-audio` 文件夹到 `%ProgramData%\obs-studio\plugins`。缺少的目录可以自行创建。请保留文件夹名，避免嵌套两层同名目录。
2. [OBS 32 的插件路径](https://obsproject.com/kb/plugins-guide)应为 `%ProgramData%\obs-studio\plugins\kotoa-audio\bin\64bit\kotoa-audio.dll`。使用[新版布局](https://obsproject.com/kb/legacy-plugin-developer-info)时，将 DLL 移到 `kotoa-audio` 根目录，和 `data` 同级。新版便携 OBS 的插件目录是该 OBS 根目录下的 `plugins`。升级前将原 `kotoa-audio` 文件夹备份到插件搜索路径以外，只加载一份 DLL。
3. 重开 OBS，在「来源」点「＋」添加「Kotoa 音频源」，选 OBS 1。Kotoa 里选「OBS 直播间」并确认绑定 OBS 1，首次连接时点「确认发送」。两边可任意先后启动。
4. 关闭 OBS 中重复采集同一声音的桌面音频和麦克风。需要多轨时，在 Kotoa 添加不同编号的输出，OBS 分别添加相同编号的来源，再在高级音频属性里分配轨道。

## 排查与移除

- 选中画布输出检查连接。显示「已连接」表示同一 Windows 会话有该编号的接收器，OBS 是否启用来源、是否静音、推流轨道是否勾选仍由 OBS 决定。
- 停止对应输出、切换场景或退出程序后，插件停止接收。只使用 OBS 插件时无需安装任何虚拟驱动。
- 卸载时关闭 OBS，移除相应来源和仅属于此插件的目录。不会修改 OBS 配置或安装驱动。
- 插件使用本地命名共享内存。获得该映射读取权限的同会话程序也能读取发送中的音频。请只在可信的本地会话启用输出。
