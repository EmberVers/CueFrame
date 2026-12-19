# CueFrame

在 Windows 上框选画面，边讲边画。截图双击即复制，录屏停止即复制。可以把截图、动图和视频放在同一张参考画板上对比、加便签、取帧和取段。可独立运行，也能通过标准 MCP 或命令行接入不同助手。

[下载最新版 · Windows x64](https://github.com/EmberVers/CueFrame/releases/latest) · [查看发布记录](https://github.com/EmberVers/CueFrame/releases) · [反馈问题](https://github.com/EmberVers/CueFrame/issues)

![框选中间一行，区外变暗，工具条显示音源、帧率、定格和标注工具。示例使用合成画面。](docs/selection.png)

## 交给助手安装

> 请在这台电脑上安装并启动 https://github.com/EmberVers/CueFrame ，接入当前助手并验证可用。

**给执行安装的 Agent**　Windows x64 上下载仓库的 [tools/bootstrap.ps1](https://raw.githubusercontent.com/EmberVers/CueFrame/Dev/tools/bootstrap.ps1)，检查后在本机用 Windows PowerShell 5.1 或 PowerShell 7 运行。也可以在仓库根目录运行 `Install.cmd`。脚本会获取并校验最新正式包。无需克隆源码、配编译器或安装另一款助手。

安装成功返回 JSON。读取 `mcpConfig` 指向的配置，把其中的 `mcpServers.cueframe` 按当前客户端支持的方式接入，保留现有服务。验证工具列表并只读调用 `cueframe_settings`。不支持 MCP 的助手用返回的 `executable` 执行 `--cli status`。核对 `window.version`、`window.state` 和可见状态。若客户端需重载连接，明确说明。不要为验证而录屏、开启麦克风或读取历史。

## 快速开始

1. 下载最新版的 `win-x64.zip`，完整解压，双击 `Install.cmd`。程序会安装到当前用户的程序目录，创建开始菜单入口并显示气泡。只想便携使用时，直接运行 `plugin\bin\CueFrame.exe`，保留相邻的界面和资源文件。无需安装 Codex 或 FFmpeg。
2. 点「录屏讲解」或「截图标注」，拖动框选或单击吸附窗口。松手后可以微调范围、选择帧率和音源，再开始录制。
3. 截图时双击选区内部、按 Enter 或点相机，直接复制 PNG。录屏时双击选区内部、按 Enter 或点圆形录制键开始，点方形停止键或按完成快捷键复制 MP4。切回目标应用按 Ctrl+V 粘贴。

需要 Windows 10 2004 或更新版本的 x64 系统、系统媒体组件和 WebView2 Runtime。N 版 Windows 还需要媒体功能包。当前程序未做代码签名，可用发布页提供的 SHA-256 校验下载文件。

### 桌面气泡和托盘

- 从左到右依次是拖动柄、截图、录屏、参考画板和设置。拖住点阵移动气泡，位置会自动记住。空闲三秒后气泡稍微变淡，鼠标移入立即恢复。显示器断开后，气泡会移回可见区域。
- 右键气泡选「本地素材」，可预览、复制、固定、清理或加入画板。设置、素材和画板各自独立，点关闭或按 Alt+F4 只关当前工具。再次打开同一工具会复用它，未保存的素材和待确认的回执会保留。
- 框选和录制时，采集工具条接替气泡。设置和素材窗口会暂时让开。完成或取消后气泡回到原位，恢复之前开着的工具。
- 单击通知区域的 CueFrame 图标可找回气泡。要结束程序，先完成当前采集，再右键单击该图标，选择「退出 CueFrame」。
- 在 Windows 开始菜单搜索「CueFrame」可打开已安装的应用。找不到气泡时可以再打开一次。遇到未完成的标注，按 Esc 可继续。录制中重新打开会把工具条移到鼠标附近，保持录制或暂停状态。

### 把工具栏录进视频

录屏时，点雪花左边的眼睛。橙色睁眼会把工具栏、调色板和悬停提示录进 MP4，灰色斜线表示隐藏。开录前、录制中和暂停时都能切换，每次新录屏默认关闭。工具栏移出选区时，视频会把它完整放在画面边缘，保持原来的录制范围。

### 拍摄气泡、面板和框选过程

右键单击托盘图标，选「拍摄 CueFrame」。拖出一块固定范围，或按空格选当前屏幕。框内仍能操作原来的气泡、面板、选区和录制工具条。要演示打开或移动工具窗口，记得把它会出现的位置也框进去。

- 在「旁拍」条上点相机复制 PNG。要保留鼠标悬停时才出现的提示，可按 Ctrl+Shift+F11。这个临时快捷键仅在旁拍打开且按键空闲时可用，悬停相机可核对。
- 点圆形键开始旁录，点方形键结束并复制 MP4。录制过程中也可截取单帧。旁录沿用当前帧率、增益和画质，旁拍条上的麦克风和系统声音只影响本次旁录。仅框选或截图不会开启音频。
- 旁拍只排除自己的边框、工具条和提示，框内出现的其他窗口也会拍进去。普通录制始终排除旁拍条。两边完成的素材都会保留在本地历史，剪贴板保留最近一次复制的内容，按 Ctrl+V 粘贴到想分享的地方。

### 在线更新

从 0.5.0 起，发现新版时，气泡会出现下载箭头。悬停可看版本号，点一下就会校验、安装并重启。没有更新时，下载按钮会自动隐藏。也可在「设置 → 更新」中手动检查或关闭自动检查。

- 0.4.x 及更早版本需手动升级一次。先完成录制，从右下角托盘退出，解压新版 ZIP 并运行 `Install.cmd`。需要 Codex 专用面板时，在原注册目录更新插件。
- 应用运行时默认每天向 [EmberVers/CueFrame 的正式发布页](https://github.com/EmberVers/CueFrame/releases/latest) 检查一次。检查不上传截图、录屏、快捷键或设备信息。只有点击更新才会下载软件。网络故障时可继续采集。
- 优先读取正式版的 `SHA256SUMS.txt`，入口不可用时再查询 GitHub API。下载后核对 SHA-256、包内文件、程序及插件版本。新版放在 `%LOCALAPPDATA%\CueFrame\Updates`，首次加载界面成功后切换默认版本。保留原来的便携目录或 Codex 安装入口，重开时会转入新版。若需要完全离线搬迁，请下载最新版 ZIP。
- 录制、框选、试听、待处理草稿或面板回执会阻止重启。在下载中开始采集时，完成操作后再点一次更新。已打开的 Codex 连接保持运行，新连接使用更新后的程序。Codex 插件清单仍显示注册来源的版本，实际窗口版本可用 `--cli status` 查看。

#### 本地开发渠道（可选）

0.5.5 起，开发者可以在自己的 Windows 账户启用本地渠道。其他用户默认只检查 GitHub 正式版。启用后，「设置 → 更新」会标明「本地开发已开启」。有更高版本时，气泡仍只显示一个下载箭头，悬停可见来源和版本。两个渠道取较高版本，同版本优先正式版。已安装的版本不会被同版本覆盖。

在开发仓库运行以下命令。第一条只需执行一次，第二条在每次准备新版本时执行。普通编译、Git 推送和 CI 都不会发布本机候选包。

```powershell
pwsh -File tools/local-channel.ps1 -Action Enable
pwsh -File tools/prepare-release.ps1
```

打包和更新测试成功后，脚本将 ZIP 和校验信息写入当前账户的 `%LOCALAPPDATA%\CueFrame\Updates\Development`。开启自动检查时，空闲应用约每 15 秒检查本地候选包，GitHub 仍按原频率检查。刚启用时可在设置中点「检查更新」。点击更新才会校验、安装和重启。用 `pwsh -File tools/local-channel.ps1 -Action Disable` 关闭本地渠道，已安装版本不变。

### 接入其他助手

支持标准 MCP stdio 的客户端可以使用安装回执中 `mcpConfig` 指向的文件。程序路径是绝对路径，启动参数为 `--mcp`。便携版可以用 `CueFrame.exe --cli mcp-config` 查看本机配置。如果客户端不支持内嵌面板，调用 `cueframe_open` 并传入 `{"view":"bubble"}` 即可打开原生气泡。安装程序只生成自己的配置文件，不会覆盖任何客户端的设置。

### 接入 Codex（可选）

如需 Codex 专用内嵌面板，安装好 Codex CLI 后，从已安装版本的根目录运行 `powershell.exe -NoProfile -File tools\install.ps1 -NoShortcut` 注册插件。也可在同一目录执行以下命令。若已注册同名来源，沿用原目录，不要重复注册同名 MCP 服务。

```powershell
codex plugin marketplace add .
codex plugin add cueframe@cueframe-local
```

在 Codex 中选择 CueFrame，或请求「打开 CueFrame 面板」。支持插件面板的客户端会在面板和本机窗口显示同一编号。

## 使用

1. 在气泡打开「设置 → 声音」，点「试听」，说一句话，再点「结束」。不到一秒也能保留。对比原声和处理后，或在声音设置调整同一段样本的增益。试听最多 30 秒，样本只保留在内存中。关闭设置会结束试听，再打开仍能播放。
2. 点「录屏讲解」或「截图标注」。单击吸附窗口，拖动选固定区域，空格选当前显示器，Esc 取消。松手后选区外保持变暗。拖动选区内部可移动整块区域，拖边缘或四角可调整大小。选画笔后直接标注，切回抓手即可继续移动。方向键移动，Shift 加方向键调整宽高。开始录制、完成截图或取消后，暗幕会撤掉。工具条上的尺寸按钮可以切换已选窗口的跟随方式。录屏时，框选后可以直接开关麦克风和系统声音，选择 15、30、45 或 60 FPS。这些操作只影响本次录制。
3. CueFrame 仅在自己的录制画面里过滤工具条，远程显示效果也取决于所用的串流软件。如果 Windows 无法单独过滤固定区域，点「重选」，单击目标窗口，确认尺寸下方显示「跟随窗口」。指针工具用于操作桌面，画笔用于在选区里标注。圆形录制键开始录制，方形停止键结束录制。冻结保留声音与笔迹，暂停则去掉这段时间。截图模式也能配音。首次录制前确认麦克风开关和电平。安静录制不会报错，设备或录制故障会单独提示。收到 Windows 锁屏或断开会话通知后会暂停录制，回来后手动继续。
4. 完成后自动复制并按保留期进入历史，气泡回到原位。截图支持粘贴图片和 PNG 文件，录屏支持粘贴 MP4 文件。目标应用需要支持相应的粘贴格式。复制失败时保留素材，可以重试。
5. 从历史打开素材可以预览、重新复制或固定。MP4 通过 Windows 文件剪贴板传递，粘贴前请保留原文件。若目标应用只接收文本，可在历史中点文件夹，再从目录中选择附件。
6. 从 Codex 面板采集不会自动填入草稿或发送消息。要引用历史素材，从面板打开历史，选中后点「加入当前对话」。小截图可直接加入草稿，视频和大图以本机引用加入。提交对话后分析素材可能上传所选文件。

### 参考画板

点气泡上的「参考画板」。直接拖入文件，或按 Ctrl+V 粘贴图片、素材文件和公开视频链接。画板顶部可从历史多选。点画板内的截图或录屏，画板会暂时隐藏，完成后素材会自动加入这张画板。从气泡发起普通采集时，画板保持可见，结果只进入剪贴板和本地历史。历史里的素材可悬停点画板图标加入。画板会保留自己的素材副本，移除画板元素不会删除原件。

| 想做的事 | 操作 |
| --- | --- |
| 移动视野 | 中键拖动或按住 Alt 拖空白，滚轮缩放，A 看全图，F 聚焦所选 |
| 整理素材 | Shift 加选，Ctrl 切换，按住两者减选。拖选框角点等比缩放，右键排列或对齐 |
| 注释与分组 | C 创建注释框。拖标题带走完全落在框内的素材，拖边只改框，删除框保留内容。F2 改名或打标签，Ctrl+N 写便签，Ctrl+G 编组，Ctrl+Shift+G 解除 |
| 同步看片 | 选中多个视频、GIF 或框标题，空格统一播放或暂停，Shift+空格从头开始。画板静音播放，F11 全屏，Tab 隐藏控件 |
| 找到一帧 | 输入帧号按回车。左右键走一帧，按住 Shift 走十帧，Alt 拖动画面逐帧看。悬停预览不改变播放位置 |
| 截取片段 | [ 和 ] 标记起止帧，K 取段。第 24 到 65 帧共 42 帧。上轨调范围，下轨调位置。Alt+X 清除范围，Shift+S 始终取静帧 |
| 复制或导出 | Ctrl+C 复制所选文件，Ctrl+Shift+C 复制当前帧，右键导出 PNG 或片段。只在原片上打标记时，Ctrl+C 仍复制整条原片 |
| 保存与打开 | Ctrl+S 打包，Ctrl+Shift+S 另存，Ctrl+O 打开，Ctrl+K 新建。点文件名可添加到 Windows 的 .frameref 打开方式。F1 查看快捷键 |

**只分享片段时，先按 K，再选中取出的片段复制或导出。** 画板文件会打包完整原片和原声，同一来源去重。链接卡片保留完整网址，分享前请检查参数。画板保留本机草稿，重开暂停播放。没有草稿引用的缓存和复制文件在七天后再次打开画板时清理。需要长期保留的内容请保存到自己的目录。

**兼容导入** 支持读取常见的 .frameref 打包结构和纯 JSON 画板。外链文件需手动重新定位。PureRef 2.1 的内嵌图片、GIF 和基础文字可只读导入，分组按位置展开，裁剪取原图，外链、手绘和复杂样式可能跳过。转换后另存为 .frameref，不写回 .pur。跨软件交换前请保留原文件。

**按需组件** 截图、录屏和基本画板无需安装 FFmpeg。逐帧和导出优先使用已就绪的 FFmpeg 与 FFprobe。缺少组件时可在画板选项里确认下载，程序会校验固定版本和文件摘要。网页卡片使用 yt-dlp。粘贴网页链接时会尝试读取公开信息，选择清晰度后才下载视频，重开画板不访问这些链接。登录、脚本挑战、加密或分片流可能只能保留网址。仅下载有权使用的内容。

### 边讲边画

- 点画笔旁的星光图标切换手势识别，CueFrame 会记住开关。关闭时保留原笔迹。开启时，松手后会尝试把一笔画出的直线、矩形、圆或椭圆规整，画长线后向斜后方回钩可生成箭头。识别不清的线条保留原样。
- 颜色、粗细、不透明度和持续时间只影响新笔迹。色板和滑杆优先向下展开，空间不足时向上展开。粗笔配合 40% 不透明度可用作荧光笔。持续时间可选 1、3、5、10 秒或永久（∞）。每笔从松手时开始计时，录制暂停期间不计时。
- 画布有焦点时，按 Ctrl+Z 撤销，Ctrl+Y 重做。规整后撤销一次会恢复手绘线条，再撤销才移除这一笔。清空标注也能撤销。
- 点眼睛可把工具条和属性面板一起录入 MP4。截图只保存画面和标注。

### 控制

- 气泡 → 设置 → 快捷键。点对应的快捷键栏录入组合，按 Esc 放弃，Backspace 或右侧叉号清除。截图、录屏和画笔默认不占用全局键。气泡常驻期间，启动类快捷键有效。复制、粘贴、撤销等常用编辑键和 Alt + F4 留给原应用。
- 同一个 Windows 桌面只运行一个交互实例。重复启动会找回原气泡，新版启动会让旧版正常退出。录制、试听、未处理的草稿或等待会话回执期间，优先完成当前操作。Codex 的后台连接可各自运行。
- 历史页按需显示截图缩略图和录屏画面。点击一行打开预览，悬停或按 Tab 聚焦可固定、取消固定或删除。列表每次加载 30 项。
- 历史页右上角的扫帚用于「清理未固定」。悬停或用 Tab 聚焦可查看待清理数量和总大小。点扫帚再确认，会永久删除所有未固定的 PNG 和 MP4，包括尚未展开的条目。固定项、未保存草稿和未登记的旧素材会保留。已经复制的文件和本机引用可能失效。
- 录制时默认 Ctrl + Shift + F8 冻结或恢复，F9 配合相同修饰键暂停或继续，F10 配合相同修饰键完成。
- 设置 → 声音可开关音源，选择输入设备、调整麦克风增益、人声增强和系统音量。设置 → 录制可调整帧率、画质、跟随窗口、最长边和指针。设置 → 存储可调整自动清理周期。跟随使用 Windows 窗口捕获，独立弹窗未必属于同一个窗口。固定区域会录下经过选区的任何画面。
- 截图和视频保存在 `%LOCALAPPDATA%\CueFrame\Clips`。默认保存 7 天，可选 1、3、7、14、30、90 天，影响之后的保存。启动、查看历史以及运行时每 15 分钟检查到期项。关闭软件期间不运行清理任务。旧文件、同名替换文件和固定素材不自动删除。
- 预览阶段的临时文件位于 `%LOCALAPPDATA%\CueFrame\Drafts`。主动丢弃会删除本次草稿。若录制意外中断，查看该目录里的 `.part.mp4`。能否恢复取决于是否已写完可播放的分段。

## 用助手管理

支持标准 MCP 的助手可调用 `cueframe_open`，传入 `{"view":"board"}`、`{"view":"settings"}`、`{"view":"history"}` 或 `{"view":"bubble"}`。旧参数 `window` 与 `bubble` 等效。通过 `window.tools` 分别检查各工具是否可见。不支持内嵌面板也能打开本机参考画板。不会自动分享画板或复制其中的文件。

可以直接说「CueFrame 录屏键改成 Ctrl+Alt+R」「把人声增益改成 15 dB」或「清理 CueFrame 未固定的历史」。插件只读取管理所需的文件信息，删除默认保留固定项和旧版素材。只有明确要求时才包含这些素材。未保存的草稿始终排除。

本地命令行可在解压目录或源码目录用 PowerShell 运行。每条命令返回一份 JSON，桌面程序未启动时也能用。

```powershell
$exe = (Resolve-Path .\plugin\bin\CueFrame.exe).Path
& $exe --cli help | ConvertFrom-Json
& $exe --cli status | ConvertFrom-Json
& $exe --cli update check | ConvertFrom-Json
& $exe --cli open bubble | ConvertFrom-Json
& $exe --cli open settings | ConvertFrom-Json
& $exe --cli open history | ConvertFrom-Json
& $exe --cli open board | ConvertFrom-Json
& $exe --cli history list --limit 10 | ConvertFrom-Json
& $exe --cli history clean | ConvertFrom-Json
```

`history clean` 和 `history delete 文件名` 只预览。核对清单后，在相同命令后追加 `--apply 预览返回的token` 才会永久删除。预览变动时旧 token 会失效。清理过期项加 `--expired`，包括固定项加 `--include-pinned`，两者互斥。调整一个键位用 `hotkeys set record Ctrl+Alt+R`，清除它用 `hotkeys clear record`。修改默认设置用 `settings set gain 15` 或 `settings set fps 60`。录制中的参数在下一次录制生效。

## 从源码构建

源码压缩包不含可执行程序。只想使用 CueFrame 时，直接运行仓库根目录的 `Install.cmd` 获取正式版。

安装 Visual Studio 2022 或 2026 的 C++ 桌面开发工作负载、Windows SDK、CMake 和 PowerShell 7。在仓库根目录运行以下命令。

```powershell
pwsh -File tools/build.ps1
.\plugin\bin\CueFrame.exe
```

首次构建会下载 nlohmann/json、miniz 和 Microsoft WebView2 SDK，按 SHA-256 校验。界面使用随仓库提供的 G.A.T.E 运行资源，无需拉取设计系统仓库。可选字体 MiSans 和 Gilroy 只从本机加载，缺少时使用系统字体。

运行 `pwsh -File tools/package.ps1` 可在 `dist` 下生成便携包。开发检查需加 `-Checks` 构建，具体步骤见源码里的 `AGENTS.md`。部分检查使用 Python、Playwright、Chrome、NumPy、OpenCV 和 FFmpeg。

## 发布新版本

维护者把改动推到 `Dev` 后，在 [Actions → 发布 CueFrame](https://github.com/EmberVers/CueFrame/actions/workflows/release.yml) 选择 `Dev`，点 **Run workflow**。可以填一行更新说明。版本号留空会使用尚未发布的项目版本，已有标签时自动递增最后一位。也可以指定更高的三段版本号，例如 `0.6.0`。

工作流构建并测试 Windows x64 包，在同一提交上对齐 `Dev`、`Release` 和版本标签，核对草稿中的 ZIP 和 SHA-256 后才公开。普通推送不会触发发布。发布完成后拉取最新 `Dev`，保留自动生成的版本提交。

## 第三方组件

- 画板可选下载 [FFmpeg Windows essentials](https://github.com/GyanD/codexffmpeg/releases/tag/9.1) 或 [yt-dlp](https://github.com/yt-dlp/yt-dlp/releases/tag/2026.12.12)。二者不在 CueFrame 安装包内。各自的许可随组件保存到本机的 CueFrame/Tools 目录。

- miniz 的许可见 `plugin/assets/miniz-license.txt`。

- nlohmann/json 的许可见 `plugin/assets/json-license.txt`。
- Microsoft WebView2 SDK 的许可与声明见 `plugin/assets/webview2-LICENSE.txt` 和 `plugin/assets/webview2-NOTICE.txt`。
- 公开包不附带字体文件。要安装可选字体，请查阅 [MiSans](https://hyperos.mi.com/font/zh/download/) 和 [Gilroy](https://www.tinkov.info/gilroy.html) 各自的使用条款。
