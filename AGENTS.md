# CueFrame

## 在用户电脑上部署

用户已长期授权在本机安装和启动 CueFrame 新版。每次本地新版验收通过后，默认直接安装、启动并核验，无需再次询问。用户当次明确要求暂缓时按当次要求执行。优先用已验收版本的 `plugin/bin/CueFrame.exe --cli install`，让开始菜单指向独立的用户程序目录，保留各助手已有连接。升级遇到录制、未保存画板、草稿或等待回执时，保护当前工作，等安全后接管。本机安装与公开发布分别处理。

给其他电脑部署正式版时，优先使用仓库根目录的 `Install.cmd` 或单独下载并运行官方 `tools/bootstrap.ps1`。读取安装回执，按 README「交给助手安装」使用当前宿主的标准 MCP stdio 或 CLI 验证。无需编译或强制安装 Codex。已有 MCP 设置只合并 CueFrame 项，不能清空其他项。若有采集或草稿，保留当前操作。普通部署不启用本地开发渠道。

## 交互约定

目标是一次视听表达。保留宿主原有听写和语音入口。同一功能只保留一个清晰入口。桌面气泡常驻，直接提供截图、录屏、识别视频链接、画板和设置。右键气泡访问本地素材。只有内嵌助手面板保留首页。同一桌面只允许一个交互实例。重复启动复用它，新版本替换老版本。保护录制和未保存的素材，保留各助手已有的 stdio 连接。用户确认后才把素材交给对应面板，禁止按最后活跃会话猜测目标。

## 入口

- Windows 桌面用 `src/main.cpp`、`src/studio.cpp`、`src/overlay.cpp`。快捷键在 `src/keys.cpp`，文件生命周期在 `src/storage.cpp`。
- `src/tray.cpp` 管理通知区域图标。常驻气泡和各工具窗口使用 `WS_EX_TOOLWINDOW`。`src/studio_bubble.cpp` 使用 DirectComposition 呈现 G.A.T.E 的透明圆角，原生窗口不要重复裁边。`src/studio_tools.cpp` 按需打开独立设置、历史及画板，复用同一个 WebView2 环境。各工具独立关闭。最小化、Alt+F4、取消框选及完成复制均回到可见的置顶气泡，保留快捷键和气泡位置。日常操作中只有通知区域右键菜单可退出。单实例升级仍走受保护的接管流程。框选确认后的暗幕单独铺在工具条和画布后面，开始录制前撤掉，不能写进素材。
- `src/instance.cpp` 负责跨版本启动互斥和窗口复用。`--cli status` 的 `window` 反映实际窗口状态。`--cli open bubble` 和 `cueframe_open` 的 `view=bubble` 共用找回逻辑。重复打开时，保留已选画面与笔迹，录制中只找回工具条。未确认可见之前不要回报打开成功。`src/controls.cpp` 给 CLI 和 MCP 共用。管理接口只处理用户授权的内容。历史页与 CLI、MCP 共用清理清单和文件版本校验。桌面批量清理只覆盖所有未固定项，不受列表分页影响，保留草稿、固定项和未登记的旧素材。缩略图只按需读取本机文件，及时释放媒体句柄。
- 截图模式在选区内部双击、Enter 和相机共用同一完成流程。录屏双击准备区开始，停止时等 MP4 封装完成。`src/studio.cpp` 先按保留期保存，再由 `src/clipboard.cpp` 复制。普通完成不弹出预览或保存确认，不向会话传递素材。历史里的“复制”同样不写入路径文本。仅显式“加入当前对话”可交付草稿。
- `src/recorder.cpp` 统一时间线，`src/audio.cpp` 负责 WASAPI 和试听，`src/media.cpp` 负责 Media Foundation，`src/window_capture.cpp` 只采目标窗口。`src/region_capture.cpp` 只在固定区域的录制流里过滤 CueFrame 自己的工具。禁止在产品窗口设置全局捕获排除，远程用户会看不见仍可点击的控件。
- 托盘「拍摄 CueFrame」只创建一条独立的旁拍工具条。保持原窗口可操作，旁拍只过滤自身，主录过滤两组控件。共用原生采样线程，各自计时和编码。旁拍复制不切换主窗口、不改面板回执或主录快捷键。用 `--overlay` 验交互和锁屏，`--clipboard` 验素材隔离，`--affinity` 验两种停止顺序与解码前的画面。
- 普通录制的眼睛开关只影响本次 MP4。采集源继续过滤工具窗口，由 `Timeline` 在标注之后合成工具条的独立画面和提示。保持采集边界不变，禁止把合成结果写回冻结底图、放大镜或 PNG。用 `--overlay` 和 `tests/measure_media.py` 验证开关、拖动和导出画面。
- 标注工具条在 `src/toolbar.cpp`，颜色和笔触弹层在 `src/brush_panel.cpp`。按键与窗口事件由 `src/overlay.cpp` 分派。手势在 `src/gesture.cpp` 判断，`src/ink.cpp` 负责逐笔设置、计时和撤销。录制线程只取可见笔迹快照。弹层须同时进入固定区域过滤清单和可选的工具条合成，不得捕获额外桌面区域。
- `src/plugin.cpp` 的 stdio 服务和 WebView2 共用 `plugin/ui/Index.html`、`view.js`、`style.css` 和 `app.js`。`view.js` 负责控件组装，`app.js` 负责状态与消息。MCP Apps 的 ui/message 必须带 send=false，草稿能力不可用时退回复制。
- 先变更 CMake 项目版本并构建，再同步 `plugin/plugin.json`。本地市场已指向此仓，提前改清单可能缓存旧二进制。发布升级后从开始菜单启动新版，核实单实例接管。禁止按进程名批量终止，不能打断录制或丢弃用户草稿。

## 参考画板

- 视频链接识别在 src/studio_recognition.cpp。仅本机气泡按钮和用户快捷键可按次读取剪贴板。先验证公开链接并识别元数据，失败时在气泡旁反馈。识别成功复用画板卡片，不自动下载视频。快捷键槽 6 兼容既有六项。用合成文本测试，禁止读取用户真实剪贴板。可单独跑 CueFrameChecks.exe --board-tools recognize 验证公开视频与失效网址。
- 画板有独立窗口，保持气泡尺寸和普通采集流程。气泡、历史、预览与 `cueframe_open` 的 `view=board` 进入同一工作区。只有从画板内部发起的采集才隐藏画板并自动回填。普通采集保留可见画板。正在加入的素材、未保存内容和原有对话草稿都要保护。
- `board/` 的桌面交互通过 CMake 生成的 RCDATA 编入两个宿主。只在首次打开画板时加载，内嵌助手面板不接触素材或本机文件桥。改动后须重新构建。来源导入、文档、片段、网络、可选组件分别由 `src/board_*.cpp` 承担。
- 内部帧号从 1 开始，选段包含两端。右键单项操作绑定被点击的素材。索引和定位完成前不能展示片段的原片起始画面。保存会打包整条原片，复制片段或导出片段只包含指定范围。只读兼容导入不自动写回、不自动跟随外部路径，重开链接卡片不联网。
- 在 `-Checks` 构建后，依次运行 `python -B -X utf8 tests/board_ui.py`、`tests/board_host.py`、`tests/board_media.py`、`tests/board_storage.py`、`tests/board_pur.py`，以及 `build/Release/CueFrameLinkChecks.exe`、`build/Release/CueFrameChecks.exe --board-tools offline`。真实下载测试为单独的 `--board-tools video`、`--board-tools links`、`--board-tools public`。实测画板和图像留在 `build/Release/check/board-host`，不随安装包分发。

## 在线更新和发布

- 本地渠道只在显式启用的 Windows 账户生效。验收新版本后，在隔离树运行 `pwsh -File tools/prepare-release.ps1`，确认发布回执和实际版本。不要自动启用其他机器或把渠道开关、候选清单和 ZIP 提交到仓库。应用只读固定目录，点击后重新校验来源、版本、大小和哈希，复用正式版的解包、忙碌保护和单实例接管。用 `tests/local_channel.ps1`、`tests/updates.py`、`--web` 和 `tests/ui.py` 验证。
- `src/update_network.cpp` 只读 EmberVers/CueFrame 的最新正式版。点击更新时再次核对版本。禁止从 WebView、命令行或设置接收下载地址、安装路径、校验值或脚本。应用内的自动检查默认每天一次，下载按钮由用户点击触发。此设置仅控制应用自身的在线检查和下载，不影响助手按本项目授权直接安装新版。
- `src/update.cpp` 与 `tools/package.ps1` 共用 `tools/package-files.txt`，校验 ZIP 与文件后分目录保存，窗口 ready 后才切换入口。旧版用已知清单解压，变更便携包文件集合前先考虑升级兼容。禁止覆盖源码、便携根目录、Codex 缓存或中断 stdio。更新时 `src/studio_updates.cpp` 在点击和下载完成时都要核对采集、试听、草稿和对话状态。
- `pwsh -File tools/prepare-release.ps1` 在本地构建和验证，不发版。发布要先明确获准，再在已验收的 `Dev` 上手动运行 `.github/workflows/release.yml`，核对最终分支、标签、Release、匿名下载与 `python tests/updates.py --online --require-current`。若流程中断，核实草稿和提交后用相同版本重试。不要重写已发布的标签。

## G.A.T.E

- 使用 G.A.T.E 的公开组件，宿主保留布局、录制专用图形和状态绑定。开关、复选框、分段选择、下拉、输入、提示、对话框优先复用公开实现。不要在宿主覆写组件内部结构或另建平替样式。
- 设置分组标题只放图标和名称，点击标题不改变设置。开关放在分组下的独立设置行，试听等操作放在正文里。
- `plugin/ui/gate.js`、`gate.css`、`src/gate_tokens.h` 和图标是同一次生成的快照。`plugin/assets/gate-source.json` 只记录快照编号和输出哈希。上游输入清单留在本机的 `.deps/gate-build/`。日常编译直接校验，不跟随设计库的未完成改动。刷新前核对设计库当前分支及公开入口，勿修改上游。
- Web 滑块经 G.A.T.E 公共入口加载随包 Rust WebAssembly，刷新时检查模块哈希。桌面页面只允许 WebAssembly 编译，不放开 JS eval。内嵌面板把数值编辑交给桌面，避免在受限宿主初始化隐藏的滑块。
- 历史页批量清理用扫帚，单项固定用图钉，单项删除用垃圾桶。通过 `Button` 和 `bindTooltip` 提供辅助名称、悬停和键盘提示。气泡与录制工具条共用 `src/tool_hint.cpp` 在窗外显示提示，不能挡住按钮或抢焦点。
- 更新快照或调整气泡结构和尺寸时，将 `GATE_ROOT` 设为包含 `index.js`、`index.css` 的控件库目录，再运行以下两条命令。`tools/measure-gate.py` 用测试环境的 Python、Playwright 和 Chrome 离线测量公开 Token 与气泡外框，原生端按屏幕 DPI 换算后取整。私用字体与原始说明留在 `plugin/ui/fonts`，禁止放进便携包或内联 MCP 资源。

```powershell
npm install --prefix .deps/gate-build --ignore-scripts --no-audit --no-fund --no-save esbuild@0.27.3 sharp@0.34.5
node tools/sync-gate.mjs "$env:GATE_ROOT"
```

## 协作

- 派单时每回合只做一件事，讲清入口、不能改的地方，并附一个反例。
- 出错时留在原会话，把失败的动作和实际报错直接交给该会话的执行者。反复重读仍没有改动，就把任务拆小。
- 执行者先自查，主会话再在隔离树里从真实入口复验，明确区分没测和通过。

## 验证

在 Dev 运行 `pwsh -File tools/build.ps1 -Checks`。准备合成输入用 `pwsh -File tests/speech.ps1`。依次运行 `build/Release/CueFrameChecks.exe` 的 --sync、--sync-sw、--sync60、--state、--overlay、--clipboard、--web、--audition、--window、--affinity 参数。每次等待退出并检查退出码和 `build/Release/check` 下对应报告。--overlay 在隔离桌面使用合成底图，--window 只捕获测试程序自己的 HWND，--affinity 用自有色块验证外部可见、录制过滤、底图变化和旧版全局排除的负对照，Windows 锁定或色块遮挡时保留失败结果，切勿绕过检查。禁止把用户桌面和麦克风用于自动测试。--clipboard 使用独立的 Shell IDataObject 验证 PNG、位图、文件列表和占用重试，不改用户剪贴板。

- `python tests/measure_media.py` 验证解码后的帧与语音。只在测试环境暴露 FFmpeg，录制进程只需要系统 PATH。
- 依次运行 `python tests/instances.py` 和 `python tests/control.py`。这两个测试在专用窗口类和隔离目录里验证并发启动、升级、会话转交、CLI/MCP 读写及清理。不允许用用户的真实历史和偏好做写入验收。
- `python tests/ui.py` 跑组件交互，`python tests/panel.py` 在模拟宿主里交错投递两份素材。两者都不能替代 Codex 主客户端草稿实测。
- 使用单独的 CODEX_HOME 指向 `build/profile`，执行 `tools/install.ps1 -NoShortcut`，再运行 `python tests/app_server.py`，核对真实 Codex 本地 app-server 的工具、面板资源和调用。不要发出用户消息。
- `tools/package.ps1` 只打包允许分发的运行文件。安装后逐文件核对独立安装目录，复核开始菜单目标和气泡状态。单独验证插件时检查测试配置下的插件缓存。不要提交机器状态、录制素材或构建输出。
