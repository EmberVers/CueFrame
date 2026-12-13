# 随讲 · CueFrame

在 Windows 上框选画面，边讲边画。麦克风、系统声音、指针和标注按同一条时间线录进 MP4，也可以只截一张 PNG。

[下载 Windows x64 便携包](https://github.com/EmberVers/CueFrame/releases/download/v0.3.4/CueFrame-0.3.4-win-x64.zip) · [查看发布记录](https://github.com/EmberVers/CueFrame/releases) · [反馈问题](https://github.com/EmberVers/CueFrame/issues)

![框选中间一行，区外变暗，工具条显示音源、帧率、定格和标注工具。示例使用合成画面。](docs/selection.png)

## 快速开始

1. 下载便携包，解压到准备长期使用的目录。直接运行 `plugin\bin\CueFrame.exe`，保留相邻的界面和资源文件。独立使用无需安装 Codex 或 FFmpeg。
2. 点「录屏讲解」或「截图标注」，拖动框选或单击吸附窗口。松手后可以微调范围、选择帧率和音源，再开始录制。
3. 录制时点「冻结」可以停住画面继续讲，点「暂停」会同时停下画面和声音。完成后先预览，再决定保存、复制或丢弃。

需要 Windows 10 2004 或更新版本的 x64 系统、系统媒体组件和 WebView2 Runtime。N 版 Windows 还需要媒体功能包。当前程序未做代码签名，可用发布页提供的 SHA-256 校验下载文件。

### 桌面气泡和托盘

- 主窗口和桌面气泡共用一个通知区域图标。点减号收起到托盘，单击图标恢复，右键可切换窗口、收起或退出。收起后仍可使用全局快捷键，取消框选会回到托盘。
- 在 Windows 开始菜单搜索「随讲」可打开已安装的应用。找不到气泡时可以再打开一次。遇到未完成的标注，按 Esc 可继续。录制中重新打开会把工具条移到鼠标附近，保持录制或暂停状态。

### 接入 Codex（可选）

安装好 Codex CLI 后，在解压目录双击 `Install.cmd`，注册本地插件和开始菜单入口。若安装脚本受限，可在解压目录执行以下命令，只注册插件。

```powershell
codex plugin marketplace add .
codex plugin add cueframe@cueframe-local
```

在 Codex 中选择随讲，或请求「打开随讲面板」。支持插件面板的客户端会在面板和本机窗口显示同一编号。

## 使用

1. 首页点「试听」，说一句话，再点「结束」。不到一秒也能保留。对比原声和处理后，或在声音设置调整同一段样本的增益。试听最多 30 秒，留在内存。离开工作流、开始采集或关闭窗口时清除。
2. 点「录屏讲解」或「截图标注」。单击吸附窗口，拖动选固定区域，空格选当前显示器，Esc 取消。松手后选区外保持变暗，可拖边缘、方向键移动或 Shift 加方向键调整宽高。开始录制、完成截图或取消后，暗幕会撤掉。工具条上的尺寸按钮可以切换已选窗口的跟随方式。录屏时，框选后可以直接开关麦克风和系统声音，选择 15、30、45 或 60 FPS。这些操作只影响本次录制。
3. 随讲仅在自己的录制画面里过滤工具条，远程显示效果也取决于所用的串流软件。如果 Windows 无法单独过滤固定区域，点「重选」，单击目标窗口，确认尺寸下方显示「跟随窗口」。箭头指针工具用于操作桌面。画笔、箭头、方框和荧光笔直接画在选区里。临时笔三秒淡出，可撤销或清空。冻结保留声音与笔迹，暂停则去掉这段时间。截图模式也能配音。首次录制前确认麦克风开关和电平。收到 Windows 锁屏或断开会话通知后会暂停录制，回来后手动继续。
4. 「完成」后先预览，可以直接丢弃。视频可拖动进度、调节试听音量或全屏播放，按 Esc 退出全屏。复制图片无需保存。保存按设置保留，图钉固定后不自动过期。取消固定从当天重新计时。
5. 「加入当前对话」将小截图或本地素材引用放入草稿，不会替你发送。独立窗口用「复制给 Codex」，回目标会话粘贴。视频引用需要这台电脑上的原文件仍存在。发送后视频分析可能上传所选文件。长期使用的素材请先固定。

### 控制

- 右上角设置 → 快捷键。点对应的快捷键栏录入组合，按 Esc 放弃，Backspace 或右侧叉号清除。截图、录屏和画笔默认不占用全局键。启动类快捷键在本机窗口运行时有效，收成气泡也能用。复制、粘贴、撤销等常用编辑键和 Alt + F4 留给原应用。
- 同一个 Windows 桌面只保留一个随讲窗口。重复启动会唤起原窗口，新版启动会让旧版正常退出。录制、试听、未处理的草稿或等待会话回执期间，优先完成当前操作。Codex 的后台连接可各自运行。
- 历史里移动到一行，或按 Tab 聚焦，右侧出现图钉和删除按钮。图钉可以固定或取消固定，旧版录屏默认长期保留。点击正文打开预览。删除会要求确认，确认后永久删除本机原文件，已发出的本地文件引用也会失效。
- 录制时默认 Ctrl + Shift + F8 冻结或恢复，F9 配合相同修饰键暂停或继续，F10 配合相同修饰键完成。
- 设置 → 声音可以选择输入设备、修改麦克风增益、人声增强和系统音量。设置 → 录制可以调整跟随窗口、最长边、指针和自动清理周期。帧率、画质、音源开关直接在首页改。跟随使用 Windows 窗口捕获，独立弹窗未必属于同一个窗口。固定区域会录下经过选区的任何画面。
- 截图和视频保存在 `%LOCALAPPDATA%\CueFrame\Clips`。默认保存 7 天，可选 1、3、7、14、30、90 天，影响之后的保存。启动、查看历史以及运行时每 15 分钟检查到期项。关闭软件期间不运行清理任务。旧文件、同名替换文件和固定素材不自动删除。
- 预览阶段的临时文件位于 `%LOCALAPPDATA%\CueFrame\Drafts`。主动丢弃会删除本次草稿。若录制意外中断，查看该目录里的 `.part.mp4`。能否恢复取决于是否已写完可播放的分段。

## 用 Codex 管理

可以直接说「随讲录屏键改成 Ctrl+Alt+R」「把人声增益改成 15 dB」或「清理随讲未固定的历史」。插件只读取管理所需的文件信息，删除默认保留固定项和旧版素材。只有明确要求时才包含这些素材。未保存的草稿始终排除。

本地命令行可在解压目录或源码目录用 PowerShell 运行。每条命令返回一份 JSON，桌面程序未启动时也能用。

```powershell
$exe = (Resolve-Path .\plugin\bin\CueFrame.exe).Path
& $exe --cli help | ConvertFrom-Json
& $exe --cli status | ConvertFrom-Json
& $exe --cli open bubble | ConvertFrom-Json
& $exe --cli open window | ConvertFrom-Json
& $exe --cli history list --limit 10 | ConvertFrom-Json
& $exe --cli history clean | ConvertFrom-Json
```

`history clean` 和 `history delete 文件名` 只预览。核对清单后，在相同命令后追加 `--apply 预览返回的token` 才会永久删除。预览变动时旧 token 会失效。清理过期项加 `--expired`，包括固定项加 `--include-pinned`，两者互斥。调整一个键位用 `hotkeys set record Ctrl+Alt+R`，清除它用 `hotkeys clear record`。修改默认设置用 `settings set gain 15` 或 `settings set fps 60`。录制中的参数在下一次录制生效。

## 从源码构建

源码压缩包不含可执行程序。只想使用随讲时，请下载 [Releases](https://github.com/EmberVers/CueFrame/releases) 里的 `win-x64.zip`。

安装 Visual Studio 2022 或 2026 的 C++ 桌面开发工作负载、Windows SDK、CMake 和 PowerShell 7。在仓库根目录运行以下命令。

```powershell
pwsh -File tools/build.ps1
.\plugin\bin\CueFrame.exe
```

首次构建会下载 nlohmann/json 和 Microsoft WebView2 SDK，按 SHA-256 校验。界面使用随仓库提供的 G.A.T.E 运行资源，无需拉取设计系统仓库。可选字体 MiSans 和 Gilroy 只从本机加载，缺少时使用系统字体。

运行 `pwsh -File tools/package.ps1` 可在 `dist` 下生成便携包。开发检查需加 `-Checks` 构建，具体步骤见源码里的 `AGENTS.md`。部分检查使用 Python、Playwright、Chrome、NumPy、OpenCV 和 FFmpeg。

## 第三方组件

- nlohmann/json 的许可见 `plugin/assets/json-license.txt`。
- Microsoft WebView2 SDK 的许可与声明见 `plugin/assets/webview2-LICENSE.txt` 和 `plugin/assets/webview2-NOTICE.txt`。
- 公开包不附带字体文件。要安装可选字体，请查阅 [MiSans](https://hyperos.mi.com/font/zh/download/) 和 [Gilroy](https://www.tinkov.info/gilroy.html) 各自的使用条款。
