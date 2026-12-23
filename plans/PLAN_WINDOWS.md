# 蛋蛋翻译 Windows 版实施方案（Win11 x64 复刻「无界行笺」）

> 状态：方案与平台差异已定稿，待开工。定稿前不新建或改动任何源码文件。
> 定稿日期：2026-12-23
> 复刻基准：本仓库当前提交 `d78a102` 的 `Sources/Dandan/` 源码（不是 `plans/PLAN_V2.md` 初稿文案）
> 目标平台：Windows 11 x64（自用）；开发语言 C++20（MSVC / Visual Studio 2022）

---

## 1. 目标与硬约束

把 macOS 版「无界行笺」完整移植到 Windows：**界面 UI 与动效 1:1 复刻，不私自改动视觉、文案、节奏与交互语义**；追求低内存、快启动。

- **零第三方运行时依赖**：不使用 Electron、WebView2、Qt、WinUI 3 / Windows App SDK 运行时。运行时仅依赖 Windows 11 系统自带组件：
  - UI 渲染与动画：Direct2D、DirectWrite、DirectComposition、DWM
  - 中文输入法编辑：系统 `RICHEDIT50W`（`msftedit.dll`）
  - 词库：系统 `winsqlite3.dll`（直接打开随包 `ECDICT.sqlite`，不引入第三方 SQLite 源码）
  - 网络：系统 WinHTTP（`winhttp.dll`）
  - 离线 OCR：WinRT `Windows.Media.Ocr`（C++/WinRT 头文件来自系统 SDK）
  - 凭据：Windows Credential Manager（`advapi32.dll`）
  - 划词：UI Automation（`uiautomationcore.dll`）
  - 图标与窗口：Win32 + `Shell_NotifyIcon`
- **联网与 AI 边界原样保留**：
  - 英文短词/短语候选先查本地 ECDICT；未命中或中文/句子走阿里云 `TranslateGeneral`（杭州端点 `https://mt.cn-hangzhou.aliyuncs.com/`，`ACS3-HMAC-SHA256` V3 签名）。
  - `Qwen-MT-Flash`（北京端点 `https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions`）**仅用户显式点击 AI 按钮或按 AI 快捷键触发**；输入停顿、划词、截图 OCR、历史回放永不自动调用 AI；不自动重试、不自动切换模型。
- **隐私底线原样保留**：
  - 凭据只存 Windows Credential Manager（当前用户作用域），不写配置文件、不回填已存密钥。
  - 原文、译文、历史只存内存，最多 10 条成功任务，退出清空；不写日志。
  - 纯 UIA 划词取词：**不模拟 Ctrl+C，不打开/读取/写入系统剪贴板，不增加剪贴板兜底开关**（用户已拍板）。
  - 截图临时 PNG 存本应用专用临时目录（`%TEMP%\Dandan\<随机 GUID>\`），成功、取消、出错均立即删除；启动时只清理本应用遗留的 `%TEMP%\Dandan\` 目录，不碰其他文件；只上传识别出的文字，不上传图片。
- **语言与界面文案**：全部沿用当前 Swift 源码中文文案；除「已确认平台适配项」外，不增删文案、不增加引导弹窗、不增加样例/演示按钮。
- **仓库边界**：全部 Windows 代码放本仓库 `windows/` 子目录，**不修改任何现有 macOS 源码与打包脚本**；Git 提交/推送/安装需单独授权。

---

## 2. 已确认的平台适配决策（仅以下 4 项与 Mac 不同）

| 项 | 拍板结论 | 具体落地 |
| --- | --- | --- |
| 1. 修饰键与热键映射 | `⌘` → `Ctrl`，`⌥` → `Alt`，`⇧` → `Shift` | 窗口内快捷键：`Ctrl+Enter` 主翻译（普通 `Enter` 也主翻译，`Shift+Enter` 换行）、`Ctrl+Shift+Enter` AI 翻译、`Ctrl+Shift+C` 复制主译文、`Ctrl+Alt+C` 复制 AI 译文、`Ctrl+C`（无选中文字时）复制主译文、`Ctrl+L` 翻转方向重翻、`Ctrl+P` 置顶、`Ctrl+[` / `Ctrl+]` 翻历史、`Esc` 逐层退出。默认全局热键：`Alt+Shift+T` 唤起/收起、`Alt+Shift+D` 划词翻译、`Alt+Shift+S` 截图 OCR。 |
| 2. 划词取词 | **严格纯 UIA，不加剪贴板兜底** | 只用 `UIA TextPattern.GetSelection()` 读取选区，提交前复核来源窗口、选区范围与文字未变。取不到时提示 `未检测到选区`，已有草稿和置顶内容保持不变。不模拟复制、不读写剪贴板。 |
| 3. 权限行 | **设置页隐藏权限两行** | 设置「触发」页不绘制「辅助功能」「屏幕录制」两行权限徽标（`accessibilityBadge`、`screenRecordingBadge`），以及依附其上的「重启生效」权限重启按钮（`relaunchButton`）和 `relaunchError` 标签；行距按后续行自然衔接，不留空白占位。「常规」页登录启动直接对应注册表 Run 键开关，不显示 `approveLogin`（`需系统批准 · 去开启`）。除上述隐藏外，其余行顺序、文案、控件位置完全对齐 Mac 版。 |
| 4. 系统与签名 | Windows 11 x64 自用 | 目标最低版本直接定为 Windows 11 x64，无需兼容 Win10 旧版分支。交付便携目录/ZIP（`Dandan.exe` + `ECDICT.sqlite` + 图标与许可证资源），自用默认不做强制代码签名；SmartScreen 首次手动点「仍要运行」，或可选本机自签名证书 `signtool` 签名。 |

### 2.1 快捷键与键位文字显示细则（适配项 1 的排版落法）

- **底栏热键提示**：正常显示实际全局热键文本，如 `Alt+Shift+T`；存在未解决冲突时显示 `快捷键冲突`（`warning` 色，点击直达设置「触发」页）。字号、颜色、位置与 Mac 一致。
- **按钮上的键位后缀**：保留原版「正文 + 次级色键位提示」双层颜色排版（后缀 10.5 DIP、常规字重、68% 透明度）：
  - 主按钮：`翻译 Ctrl+↩`
  - AI 按钮：`AI Ctrl+Shift+↩`
  - 主结果区空结果占位**原样保留源码硬编码文案 `↩ 翻译`**（源码无 `⌘`，字号 `12.5pt` `secondaryText`）；动态过期提示 `按 Ctrl+↩ 更新`（Mac 为 `按 ⌘↩ 更新`，属适配项 1）。
  - 顶栏图标按钮 tooltip 同步替换：`上一条 Ctrl+[`、`下一条 Ctrl+]`、`置顶 Ctrl+P`、`截图 Alt+Shift+S`（显示实际截图热键）、方向胶囊 tooltip `翻转方向 Ctrl+L`。
- 设置「触发」页快捷键录制：按物理键位记录（`WM_KEYDOWN` + `MapVirtualKey` 扫描码区分左右修饰键与否保持 Mac 逻辑：区分 `Ctrl/Alt/Shift` 组合），修饰键组合必须包含 `Ctrl` 或 `Alt`（Windows 上不强制要求含 Win 键，避免系统 Win 组合冲突）；录制中 `Esc` 取消录制、失焦/切换目标/离开页面结束录制；冲突保留旧绑定和旧偏好，三组「恢复默认」先全部试注册成功再原子替换。

---

## 3. 技术架构

### 3.1 选型结论

采用 **C++20（MSVC，`/MT` 静态链接运行时）+ Win32 窗口与消息循环 + Direct2D/DirectWrite/DirectComposition 全自绘视觉与弹簧动画 + 嵌入系统 RichEdit 处理原文输入**。

- **为什么不用原生控件拼界面**：Windows 原生按钮、开关、滚动条默认样式和 WinUI/WPF 默认主题动画无法做到与 AppKit 自定义图层 1:1；自绘可直接使用本文件第 6 节从 Swift 源码提取的精确数值。
- **为什么输入框用 RichEdit 而不是自研编辑器**：中文 IME 组字、候选窗跟随光标、上下选字、拼音/五笔兼容、撤销重做、文本选区是系统级难题。嵌入**去边框、透明背景**的 `RICHEDIT50W` 子窗口，外观绘制成「无外框 15pt 编辑区」，输入法和光标行为由系统保证；通过子类化（`SetWindowSubclass`）拦截 `WM_KEYDOWN`、`WM_IME_COMPOSITION`、`WM_IME_STARTCOMPOSITION`、`WM_IME_ENDCOMPOSITION` 与字符消息，实现与 Mac `TranslationTextView` 完全一致的 `Esc` 优先级和提交/换行规则。
- **为什么结果区自绘文本而不用 RichEdit**：结果区需要「词头 16pt 粗体、音标/词性 12.5pt 次级色、释义 13.5pt、来源行 11pt」的精确混排、行距 4、左侧 2.5px 竖线以及「过期正文改为 secondaryText 色、字体变灰但整体不动画重排」。用 DirectWrite `IDWriteTextLayout` 绘制只读富文本，滚动与命中选区自绘，内存和视觉最可控；文本可选中复制（鼠标拖拽选择高亮使用 `accent` 底色 + `onAccent` 字色，与 Mac `selectedTextAttributes` 一致）。

### 3.2 线程与生命周期模型

- **主线程（UI 线程）**：唯一消息循环（`MsgWaitForMultipleObjectsEx` + `PeekMessage`），承载 Win32 窗口、D2D 绘制、DirectComposition 动画提交、RichEdit 子窗口、UIA 调用与定时器。禁止在 UI 线程做同步网络、同步 OCR、同步 `sqlite3_open` 之外的慢磁盘扫描或凭据磁盘写入之外的阻塞操作（凭据 `CredRead` 微秒级可在主线程或后台，为保险起见放后台线程池执行并回调）。
- **后台并发**：`WinHTTP` 使用异步模式（`WINHTTP_FLAG_ASYNC`），网络回调投递到 UI 线程消息队列执行，所有回填先核对 `taskGeneration`、`direction`、`requestID`（对应 Mac 的任务版本失效规则）。OCR 在后台工作线程运行，完成后回 UI 线程更新 `sourceText` 并触发主翻译。
- **定时器收敛**：只使用一个高精度主定时器（动画运行或 180ms 防抖等待时启用，用 `WM_TIMER` 或 `CreateWaitableTimerEx` 手动唤醒精度）；无动画、窗口隐藏、无防抖时**不运行任何周期定时器**（保证空闲 CPU = 0%）。

### 3.3 动画渲染管线（保证「文字不拉伸」且「可中断继承速度」）

Mac 版同时存在两类动画：
1. **内容图层 transform 动画**（浮窗进出缩放/位移、按钮按压 pop、内容 reveal、分段滑块滑动）：作用在渲染图层矩阵上，不触发文字重排，因此字形绝不被压扁拉伸。
2. **窗口外框尺寸动画**（输入框增高、AI 手风琴展开/收起、错误横幅展开）：Mac 改的是 `NSWindow.frame`（布局尺寸），结果正文区内部尺寸随之重排。

Windows 对应实现：
- **窗口根视觉层 transform**（浮窗进出）：对 DirectComposition 根 `Visual` 设置 `ScaleX/ScaleY` 与 `OffsetY`，配合窗口 `Opacity` 层做淡入淡出；变换锚点按 placement 换算为局部 DIP 坐标（对应 Mac `anchor = (midX, bounds.height)` 或窗口中心）。
- **内部高度动画**（输入区、AI 区、错误横幅）：在 D2D 布局层对「外框容器高度」用三次贝塞尔曲线（180ms `easeOut`）逐帧求值；输入框和结果正文文本在自身容器内按固定宽度排版，滚动偏移在高度不足时裁剪（`PushAxisAlignedClip`），不对文字图层做 `ScaleY`，保证文字零拉伸。AI 展开/收起与 Mac 的流式手风琴一致：AI 分隔线 1px 与 AI 面板同时伸缩，顶边锚定不动，窗口向下增高（触底按定位规则上移）。

---

## 4. macOS → Windows 能力映射表

| 模块 | macOS 实现 | Windows 11 实现要点 | 行为对齐细节 |
| --- | --- | --- | --- |
| 托盘入口 | `NSStatusItem`（模板蛋形剪影） | `Shell_NotifyIconW`（`NIM_ADD`/`NIM_MODIFY`），`WM_TASKBARCREATED` 资源管理器重启后自动重新添加 | 左键点击：未显示→在托盘图标矩形正下方居中偏 6 DIP 弹出；已显示且未 Pin→收起；已 Pin→聚焦并全选。托盘图标使用透明底单色剪影，根据任务栏深浅色选黑/白版本（原版模板图机制） |
| 浮窗形态 | `NSPanel` `.borderless, .nonactivatingPanel`, `level=.floating`, 圆角 14 | `WS_POPUP` + `WS_EX_TOOLWINDOW`；Pin 时 `SetWindowPos(HWND_TOPMOST)`，未 Pin 时 `HWND_TOP` 配合 `SetWindowBand` 不做非公开 API，仅用普通顶层置顶逻辑；圆角用 `DWMWA_WINDOW_CORNER_PREFERENCE = DWMWCP_ROUND`（Win11 原生圆角）或自绘圆角裁剪（自绘圆角半径精确为 14 DIP，优先自绘 `SetWindowRgn`/DC 圆角矩形裁剪 + 自绘 1px `outerBorder` 描边） | 阴影：Mac `NSPanel` 自带柔和阴影；Windows 用 DWM 阴影（保留 `CS_DROPSHADOW` 或 DWM 窗口边框属性让系统投阴影，圆角内填充纯白/深底），确保 1px 外描边颜色精确为 `outerBorder` |
| 不抢焦点与激活 | `.nonactivatingPanel` 但 `canBecomeKey = true` | 划词/浮标点按/OCR 回填：窗口显示与更新内容**不调用 `SetForegroundWindow`**（用 `SW_SHOWNOACTIVATE` / `SetWindowPos(SWP_NOACTIVATE)`）；用户点输入框或按唤起热键 `Alt+Shift+T` 时才 `SetForegroundWindow` + `SetFocus` 到 RichEdit 并全选原文 | 对应 Mac `windowDidResignKey`：未 Pin 时点浮窗外部（监听 `WM_KILLFOCUS` / 全局 `WH_MOUSE_LL` 左键点击在窗外坐标）自动收起；Pin 时点外部不收起 |
| 全屏层级 | `.fullScreenAuxiliary` 跨空间浮出 | 无边框窗口化全屏应用上方可直接浮出；**独占全屏游戏（Exclusive Fullscreen）** Windows DWM 不支持普通 HWND 覆盖（系统机制限制，如实说明） | 多显示器：按目标 placement 所在显示器 `MonitorFromPoint` + `GetMonitorInfoW` 的 `rcWork`（排除任务栏的工作区）计算 `visibleFrame` |
| 拖动与 Pin | 顶栏拖动（按钮/图标区排除），拖动后默认 Pin | 顶栏空白区域左键按下自绘拖拽（用 `WM_NCLBUTTONDOWN`/`HTCAPTION` 或手动 `SetWindowPos` 循环；手动循环跟手性最好，拖动过程中直接 `SetWindowPos` 零延迟） | `pinOnDrag`（默认开）为真时拖动结束自动切 Pin 并播放 pin 图标 pop；Pin 按钮 `activeState = true` 时背景为 `subtle`、图标为 `text` 色实心 pin |
| 三组全局热键 | Carbon `RegisterEventHotKey` 独占 | `RegisterHotKey(hwnd, id, modifiers | MOD_NOREPEAT, vk)` | `MOD_NOREPEAT` 防按住连发；注册失败（`ERROR_HOTKEY_ALREADY_REGISTERED` 或系统保留组合）保留旧热键与旧偏好、标记冲突；三组互相查重；偏好存 `%APPDATA%\Dandan\settings.json`（**只存快捷键、开关项、排除应用列表等非敏感配置，绝不存密钥、原文、译文**） |
| 登录启动 | `SMAppService.mainApp` | `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` 写 `蛋蛋翻译` = `"<exe全路径>"`（`--startup` 参数可静默只起托盘不弹窗） | 设置开关直接读注册表实际值显示，无批准状态 |
| 划词取词 | AX API（不模拟复制） | `IUIAutomation` → 取鼠标光标下或当前焦点元素（`ElementFromPoint` 优先，失败回退 `GetFocusedElement`）→ `GetCurrentPattern(UIA_TextPatternId)` → `GetSelection()` | 需处理 UIA 跨进程 COM 初始化（`CoInitializeEx` MTA 工作线程执行 UIA 查询，避免 UI 线程被目标应用卡死；设超时保护，3 秒无响应放弃并提示 `未检测到选区`）；受密码保护控件（`UIA_IsPasswordPropertyId == true`）直接拒绝取词；文本长度 >5000 UTF-16 单元不提交（与主接口上限一致） |
| 鼠标划词浮标 | AppKit 全局鼠标监听 + 3.5s 超时 | `WH_MOUSE_LL` 监听左键按下/抬起/双击，计算位移 ≥ 8 DIP（换算物理像素阈值）视为拖拽选词；抬起后先 UIA 预检有非空选区再显示 28×28 浮标 | 默认关闭；排除列表默认进程名（不含路径，不区分大小写）：`devenv.exe`、`Code.exe`、`Cursor.exe`、`WindowsTerminal.exe`、`wt.exe`、`Figma.exe`、`Dandan.exe`（用户可在设置增删，排除项存 JSON 配置）；3.5 秒未点自动消失，鼠标移离浮标 > 阈值、窗口外滚轮（`WM_MOUSEWHEEL` 全局消息仅用于关闭浮标，不读内容）、切换前台应用时消失。**只在浮标等待或显示期间安装鼠标钩子，关闭功能或隐藏浮标立即 `UnhookWindowsHookEx`**；不安装键盘钩子（打字关闭浮标用窗口焦点变化或 UIA 焦点变化事件代替，彻底杜绝读取按键） |
| 截图 OCR | `screencapture -i -x` + Vision | 自绘全屏置顶选区覆盖层（每个显示器一个全屏覆盖 HWND，置顶 `WS_EX_TOPMOST`，半透明遮罩 `alpha` 填充，框选区抠亮）→ 十字准星光标与尺寸提示 → `BitBlt` 抓 `HDC` 桌面区域存临时 PNG → WinRT `Windows.Media.Ocr.OcrEngine` 识别 | 进入截图前先记住当前浮窗可见性、位置、Pin 与草稿；未 Pin 的可见浮窗先立即隐藏；取消（`Esc`）或失败恢复原浮窗状态与草稿；识别语言：依次尝试 `zh-Hans`、`en-US`（用 `OcrEngine::TryCreateFromLanguage`，若用户系统只有单一 OCR 语言包则用 `TryCreateFromUserProfileLanguages()`），`MaxImageDimension` 取引擎上限；结果行按 `Words` 的 `BoundingRect` 聚合行、合并同自然段软折行（复用 `TextNormalizer` 的英文连字符 `En-\ngine → Engine` 与空行保留规则）；空识别提示 `未识别到文字`，不发请求、不写历史 |
| 凭据存储 | Keychain（service 隔离） | `CredWriteW`/`CredReadW`/`CredDeleteW`，`CRED_TYPE_GENERIC`，target 名：`Dandan/AlibabaAccessKeyID`、`Dandan/AlibabaAccessKeySecret`、`Dandan/QwenAPIKey`（或合并为一个 JSON blob 存 `Dandan/Credentials` 原子读写，**推荐单条 `Dandan/Credentials` 避免部分写入**） | 三字段独立保存、移除前就地确认、不回填已存密钥（输入框占位 `已保存，输入新值以替换` 语义按源码文案核对）、读取失败在服务页显示重试入口，不影响本地查词 |
| 词库 | 系统 SQLite 只读 | 系统 `winsqlite3.dll`（`LoadLibraryW(L"winsqlite3.dll")` + `GetProcAddress` 绑定所需 `sqlite3_*` 函数，或直接链接 SDK `winsqlite3.lib`） | `SQLITE_OPEN_READONLY`；启动时不打开数据库，首次满足查词条件才打开并常驻复用连接；`PRAGMA query_only = ON`、`PRAGMA cache_size = -2000`（限制 2 MB 页缓存）；SQL 参数绑定照搬 `LocalDictionary.swift`；库文件缺失/损坏/结构不符显示 `词库不可用` + `继续机翻`（仅显式点击才发一次机翻） |
| 网络 | `URLSession`（`timeoutIntervalForRequest = 15`、`timeoutIntervalForResource = 30`） | WinHTTP 异步会话：`WinHttpSetTimeouts` 设 `resolve=15000ms, connect=15000ms, send=15000ms, receive=30000ms`，并加一个 30s 一次性总超时定时器到期取消请求句柄（对齐 `timeoutIntervalForResource = 30`）；TLS 1.2/1.3 系统默认；支持取消 `WinHttpCloseHandle` 请求句柄 | 单次原文上限 `5000` UTF-16 单元，超限本地直接报错不发送（文案照源码 `阿里云单次最多 5000 个 UTF-16 单元，请缩短原文`）；请求取消只保证 UI 不接纳晚到结果（取消不代表服务端未计费）；错误映射文案（401/403 鉴权、模型不可用 `modelnotfound` 等）逐行移植 `TranslationClient.swift` 的错误说明分支 |

---

## 5. 核心业务逻辑移植清单（与 Mac 源码逐条对应）

以下逻辑用纯标准 C++20 写在 `windows/src/core/`，不依赖 Win32 头文件，可在 Mac 上用 `clang++` 编译并跑离线单元测试：

1. **候选词判定 `isCandidate`**（已核对 `LocalDictionary.swift:32–44`）：去首尾空白与换行（whitespacesAndNewlines）后非空且字符数 ≤ 48；逐字符白名单仅允许：`a-z/A-Z`（同时标记 `hasLetter = true`）、`0-9`、半角空格（`0x20`）、直撇号（`'` `0x27`）、连字符（`-` `0x2D`）、加号（`+` `0x2B`）、井号（`#` `0x23`）、弯撇号（`’` `U+2019`），其余任何字符（含中文、内部换行、标点）一律返回 false。最终返回 `hasLetter && split(' ', 忽略空段).count <= 4`（即非空词组数 ≤ 4）。查询时把 `’` 归一为 `'`；词形还原查 `exchange` 明确原形，最多一次，不递归猜测词根。
2. **方向判定与锁定**：默认自动；含汉字（CJK Unicode 区间按 `TranslationViewController.swift` 顶部集合：`0x3400...0x4DBF`、`0x4E00...0x9FFF`、`0xF900...0xFAFF`、`0x2F800...0x2FA1F`、`0x30000...0x3134F`、`0x31350...0x323AF`、`0x323B0...0x3347F`）译为英文，否则译为中文。点击胶囊或 `Ctrl+L` 临时锁定反方向并重翻主结果；更换原文解除锁定；翻历史恢复该次实际方向与锁定状态。锁定态方向胶囊显示 5 DIP 圆点 + 1px 描边（见规格表 `PillButton`）。
3. **输入即查防抖**：非 IME 组字态（`WM_IME_COMPOSITION` 期间 `isComposing = true`，`WM_IME_ENDCOMPOSITION` 结束后才重新计时）、开关开启、`isCandidate` 满足 → 启动 180ms 单次定时器，只查本地 ECDICT；查到直接更新主结果栏（来源 `离线 · ECDICT`），查不到保持本地不发联网。任何编辑、合行、换向、清空、切历史、新划词/截图均取消延迟查词与在途请求。
4. **主翻译路由**：`翻译` 按钮 / `Ctrl+Enter` / 普通 `Enter` / 快捷键划词成功 / OCR 成功 → 先取消旧任务递增版本号；英译中候选且词库可用：命中 ECDICT 直接出离线结果（不发网络），未收录走阿里云；词库故障进入「待显式继续」态，只有点击 `继续机翻` 才发当前这一次机翻（编辑、换向、切任务后该入口失效）。非候选直接走阿里云。主翻译永不自动触发 AI。
5. **AI 独立通道**：仅 `AI` 按钮 / `Ctrl+Shift+↩` 触发；更新 AI 栏时不清空主栏，不改变主栏新旧状态；同一栏提交进行中重复触发不重复发送；切换服务取消前一请求。
6. **双结果归属与过期**：两栏各自记录对应的原文版本 `sourceVersion` 与方向 `direction`。原文编辑后保留旧结果，来源旁显示黄色 `待更新`、动作条状态显示 `按 Ctrl+↩ 更新`，对应栏 `复制` 按钮**隐藏**且复制快捷键无效；更新一栏不影响另一栏；新返回的那一栏滚回顶部（另一栏滚动位置不动）。清空同时清掉结果、错误、方向锁定与未完成操作。
7. **历史与草稿**：最多 10 条成功提交任务（即时本地查词不入栈）。`Ctrl+[` 往回翻：离开当前未提交草稿前暂存草稿原文、光标位置、方向锁定与双栏状态，翻到末端可恢复草稿；浏览历史只读回放、不发请求；修改历史原文后再提交按新任务追加；同一任务追加 AI 或重翻更新该条，不重复占名额。关闭浮窗保留会话，退出进程清空。
8. **首次外部取词/截图确认**：首次由划词或 OCR 自动填充原文且处于待确认态时，动作条右侧出现 `继续翻译`（见第 10 条状态机），点击确认后才发本次主翻译；局部编辑、合行、换向保留确认状态；全选替换或清空重输视为手动输入。具体持久化标记键名与「手动输入」的判定边界在写 `core/` 时逐行对照 `TranslationViewController.swift` 与 `AppPreferences.swift` 的 `externalAutoTranslateConfirmed` 相关逻辑，保证行为等价。
9. **合行**（`TranslationViewController.swift:713` 已核对）：工具条仅当原文含 `\n` 时显示 `合行`；点击调用 `TextNormalizer.mergeLines` 合并自然段软折行（若结果与原文相同直接返回、不触发任何请求）。有变化时替换全文并将光标移到文本末尾（保留撤销上下文）：**若当前处于待确认态（`awaitingConfirmation`）则只刷新界面不发请求；否则立即调用主翻译 `translatePrimary`**（走主翻译路由，绝不自动调用 AI）。
10. **首次外部内容确认与动作条状态机**（`TranslationViewController.swift:845–875` 已核对）：
    - 待确认态（`pending && captureTask == nil && recovery == nil`，首次外部取词/截图后）：状态区显示 `statusMessage.isEmpty ? "首次使用" : statusMessage`，右侧 `statusActionButton` 标题 `继续翻译`，仅当 `hasText` 为真时显示；用户点击后才发本次主翻译。
    - 请求进行中（`activeTask != nil` 或 `isRecognizing`）：显示呼吸圆点 + `statusLabel`（OCR 识别中显示 `captureStatus`，AI 请求中 `AI 翻译中…`，否则 `翻译中…`，均 `11pt` `secondaryText` 色）+ `取消` 按钮。
    - 非请求非待确认但有 `statusMessage`：文字颜色为 `recovery == nil ? AppColors.error : AppColors.warning`；右侧恢复按钮按 `recovery` 分别为 `继续机翻`（`machineOnly`）、`去配置`（`openServices`）；Mac 的 `openPermission`（`去开启`）权限恢复分支在 Windows 不存在、永不触发。

---

## 6. 像素与动效对照规格表（从 Swift 源码逐项提取，唯一视觉开发依据）

> 单位约定：Mac 的 `pt` 在 Windows 对应 **DIP（设备无关像素）**。Win32 窗口尺寸、坐标和 D2D 绘制统一使用 DIP，绘制前乘 `dpiScale = GetDpiForWindow(hwnd) / 96.0f`，并处理 `WM_DPICHANGED` 重设窗口矩形与 DirectWrite 字号。物理像素下 1 DIP 分割线四舍五入对齐像素网格（`floor(x*dpi+0.5)/dpi`），防止 125%/150% 缩放时 1px 细线发虚。

### 6.1 色彩 Token（`Style.swift` → `AppColors`）

| Token | 浅色模式 | 深色模式 | 用途 |
| --- | --- | --- | --- |
| `background` | `#FFFFFF` | `#141413` | 画布背景、AI 栏面板底色 |
| `subtle` | `#F5F5F3` | `#1F1F1D` | 胶囊填充、图标按钮悬停/激活底、次按钮悬停底、分段控件轨道底（以源码 TabBar 背景为准） |
| `separator` | `#EAEAE6`（不透明） | `#FFFFFF` alpha `0.09` | 1 DIP 横分割线、悬停胶囊底色 |
| `controlBorder` | `#E0E0DA` | `#FFFFFF` alpha `0.16` | 次按钮、线框控件 1px 描边 |
| `outerBorder` | `#111110` alpha `0.11` | `#FFFFFF` alpha `0.11` | 浮窗外层 1px 圆角描边 |
| `text` | `#111110` | `#F3F3F1` | 主文字、主按钮填充（`accent`）、选中文字背景、光标色 |
| `secondaryText` | `#73726E` | `#989790` | 辅助文字、来源行、非激活图标色、输入占位符 |
| `onAccent` | `#FFFFFF` | `#141413` | 主按钮文字、选中文字前景色 |
| `success` | `#1E7A4C` | `#5AC98E` | 离线结果左侧 2.5px 竖线与状态 |
| `warning` | `#8A5D0C` | `#E8B84B` | 快捷键冲突文字 |
| `error` | `#C0392B` | `#F26D6D` | 错误文字 |

- 浅深色跟随 Windows 系统应用模式：读取 `HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize` 的 `AppsUseLightTheme`（`1` 浅、`0` 深），监听 `WM_SETTINGCHANGE`（`ImmersiveColorSet`）实时切换所有 Token 颜色（不闪白：重绘背景与所有图层同步原子提交）。若 app 内已有外观偏好开关则按源码逻辑，默认跟随系统。

### 6.2 字体映射（SF Pro → Windows 字体）

macOS `.systemFont` 在 Windows 统一映射为 DirectWrite 字体族回退链：**`Segoe UI`（拉丁字母、数字、音标符号）→ `Microsoft YaHei UI`（中文及全角符号）**。

- 字重映射：`.regular` → `DWRITE_FONT_WEIGHT_NORMAL (400)`；`.medium` → `DWRITE_FONT_WEIGHT_MEDIUM (500)`（Segoe UI Variable / 系统字体支持 500，不支持时回落 400/600 最近匹配）；`.semibold` → `DWRITE_FONT_WEIGHT_SEMI_BOLD (600)`。
- 段落行距：Mac `lineSpacing = 4`（段/行间附加间距 4 DIP），`textContainerInset = .zero`、`lineFragmentPadding = 0`（文本左右零内边距，位置由外层 16 DIP 边距决定）。
- 字符排版选项：禁用智能引号/破折号替换、禁用拼写纠正与自动完成（RichEdit 关闭 `EM_SETAUTOCORRECT` / 拼写检查标志，保持英文原文原样）。
- 选中样式：背景 `accent`（`#111110` / `#F3F3F1`），前景 `onAccent`。

### 6.3 主浮窗尺寸与布局（`TranslationViewController.swift` + `FloatingPanelLayout`）

- **面板总宽**：`420 DIP`（内容可用宽 `420 - 32 = 388 DIP`）。
- **外框**：圆角 `14 DIP`，`1 DIP` `outerBorder` 描边，填充 `background`。
- **最小/最大窗口高度**：最小 `220 DIP`，最大 `floor(visibleFrame.height * 0.78)`（工作区高 × 0.78 向下取整）。
- **固定开销公式**（源码第 951 行注释）：顶栏 `34` + 分割线 `1` + 输入上下距（`13 + 10` = `23`）+ 工具条 `24` + 输入与工具条间距 `8` + 分割线 `1` + 动作条 `42` + 分割线 `1` + 底栏前分割线 `1` + 底栏 `30` = **`165 DIP`**（另加 AI 分隔线 `1 DIP`，当 AI 可见时计入；结果区与弹性占位之间无额外间距）。

| 区域 | 高度 / 尺寸 | 内边距与间距 | 内容与样式（精确参数） |
| --- | --- | --- | --- |
| **1. 顶栏** | 高 `34`，底部 `1px` 分割线 | 左 `16`，右 `12`；控件间距 `4`（图标与标题间距在源码 stack spacing 下同为 4，按源码 `paddedRow` 一致处理） | 左：品牌图标 `18×18`、圆角 `4`（`BrandIcon.png`）+ `蛋蛋翻译`（`13pt` semibold，`text` 色）；弹性空白；右：5 个 `IconButton`（依次 `chevron.left`、`chevron.right`、`pin`/`pin.fill`、`viewfinder`、`gearshape`） |
| **2. 输入区** | 编辑滚动区默认高 `47`，随内容 `min(max(47, measured), 124, maxInput)`，超 `124` 内部纵向滚动、隐藏横向滚动 | 容器 `top: 13, left: 16, bottom: 10, right: 16`；编辑区与工具条间距 `8`；工具条内部间距 `6` | RichEdit：`15pt` regular，`text` 色，光标 `accent` 色，背景透明，左右内边距 `0`，行距 `4`，占位符 `输入原文`（`15pt` regular `secondaryText`，源码第 75 行可编辑态占位为 `15pt`）。工具条（高 `24`）：左 `dirPill` 方向胶囊（`英 → 中` / `中 → 英`）；弹性空白；右 `合行` 按钮（仅原文含换行时显示）+ `clearButton`（`xmark` IconButton `26×26`，源码第 829 行：仅 `!isRecognizing && !source.isEmpty` 时显示，在 24 高工具条内垂直居中） |
| **错误横幅**（按需出现） | 文本滚动高动态计算，上下各留 `8` | `top: 8, left: 16, bottom: 8, right: 16` | `11.5pt` regular，`error` 色；含可点击动作（如 `继续机翻`、`去配置`、`去开启`）按 `statusActionButton` 样式绘制；无错误时整体高度为 `0` 且不画分割线 |
| **3. 动作条** | 高 `42`，底部 `1px` 分割线 | 左 `16`，右 `16`；主按钮与 AI 按钮间距 `7` | 主按钮 `翻译 Ctrl+↩`（高 `28`，宽 `ceil(文本宽)+22`，圆角 `6`）；次按钮 `AI Ctrl+Shift+↩`（同尺寸规则）；弹性空白；右侧 `statusGroup`（呼吸圆点 + 间距 `5` + 状态文本 `11pt` regular `secondaryText` 色，尾部截断）+ `statusActionButton`（默认隐藏）；空闲时右侧完全留白 |
| **4. 结果区**（流式无卡片） | 初始主栏高 `72`（按内容实测 `desiredHeight` 调整），AI 初始 `0`（不可见时整体 `isHidden`）；单栏正文最高 `240`；双栏空间分配见下 | 各栏内部坐标见下方 `TranslationResultPane`（该类 `isFlipped = true`，所有 `y` 均从面板顶部向下量） | 主栏与 AI 栏左侧竖线规则一致（源码 248 行）：有 `output` 才绘制，`2.5 DIP` 宽，位置 `x = 0, y = 13`，高度 `max(0, 面板高 - 26)`；颜色为离线词典结果 `success`（绿），其余（机翻、AI）用 `AppColors.text`（主文字色，`#111110`/`#F3F3F1`） |
| **AI 分隔线** | `1px` `separator` | 仅在 AI 栏可见时显示 | 位于主结果栏与 AI 栏之间 |
| **5. 底栏** | 高 `30`，顶部 `1px` 分割线 | 左 `16`，右 `16`，内部间距 `8` | 左：全局热键按钮（`11pt` regular，`secondaryText`；冲突时 `warning` 色 `快捷键冲突`）；弹性空白；右：`退出`（`11pt` regular，`secondaryText`，点击退出整个进程并清内存历史） |

**双栏结果高度分配算法**（原样照搬 `allocateResultHeights`）：
- `available` = 窗口允许总高 − 非结果区固定高度（含可见的错误横幅与 AI 分隔线 `1`），下限 `0`。
- 仅主栏可见：主栏正文高 `min(primaryDesired, available)`。
- 双栏可见：`usable = max(0, available - 1)`；`p = max(64, primaryDesired)`，`a = max(64, aiDesired)`。若 `p + a <= usable` 各取所需；否则取 `half = floor(usable / 2)`：若 `p <= half` 主栏取 `p`、AI 取 `usable - p`；若 `a <= half` 主栏取 `usable - a`、AI 取 `a`；否则主栏取 `half`、AI 取 `usable - half`。

**`TranslationResultPane` 内部精确坐标与显隐规则**（已逐行核对 `TranslationResultPane.swift` 118–252 行）：
- `header = (output == nil) ? 0 : 26`；`source` 来源标签位置 `(x = 16, y = 13)`，尺寸按文本自适应；`source` 与 `copyButton` 在无结果时均 `isHidden = true`。
- 来源标签富文本：来源字符串（如 `离线 · ECDICT` / `机翻 · 阿里云` / `AI · Qwen-MT-Flash`）整体默认 `11pt` regular `secondaryText`；按空格切分的第一段前缀（`离线` / `机翻` / `AI`）改为 `11pt` semibold，颜色为离线 `success` 绿、其他 `text` 色。
- `stale`（`待更新`）标签：位置 `x = source右缘 + 8, y = 13`，尺寸 `54 × 16`，字号 `11pt`，颜色 **`warning`（黄/琥珀色，不是灰色）**；仅在有结果且过期（`result != nil && !current`）时显示，显隐切换播放 `120ms` crossfade。
- `copyButton`（`复制`）：框位置 `x = 宽度 - 91, y = 9`，尺寸 `80 × 22`，文字在框内**右对齐**（`alignment = .right`），字号 `11pt`；**当无结果或结果过期时直接隐藏（`isHidden = true`），不画置灰按钮**；仅当 `result != nil && current` 时可点击。点击成功才变 `已复制`，`1.5s` 后恢复；失败提示手动复制。tooltip：主栏 `复制主译文 Ctrl+Shift+C`、AI 栏 `复制 AI 译文 Ctrl+Alt+C`。
- 正文滚动区：`x = 16, y = 11 + header`，宽 = `max(1, 面板宽 - 32)`（默认 `388`），高 = `max(0, min(documentHeight, 面板分配高 - header - 22))`；面板期望高精确公式：`desiredHeight = header + 22 + min(documentHeight, 240)`。
- 正文富文本规则（保留字面换行，默认行距 `4`、零内边距）：
  - 默认全文 `13.5pt` regular，颜色 `isStale ? secondaryText : text`。
  - **仅离线词典结果**额外叠加两处样式：
    1. 取第一行，按两个空格加斜杠 `"  /"` 拆分：首段 `parts[0]`（词头）设为 `16pt` semibold；若存在 `parts.count > 1`，从 `parts[0]` 末尾到第一行行尾的部分（音标/词性等）设为 `12.5pt` `secondaryText`。
    2. 若全文包含子串 `"\n\n原形释义"`，从该匹配起点到文末的全部字符设为 `12pt` `secondaryText`。
- 新内容到达动效：窗口可见且 `result != nil` 时，对 `source` 与正文滚动层分别做 `Motion.animateReveal`（默认 `dx = 0, dy = 4 DIP` 上移淡入，`160ms easeOut`；若指定 `slideDX`（如历史翻页方向）则 `dx = slideDX, dy = 0`）。过期切换只 crossfade `stale` 与正文颜色变化，不重播 reveal。

#### 6.3.1 设置页服务（凭据）子页精确参数（`CredentialsViewController.swift`）

- 加载提示 `loadMessage`：`11pt`，读取中显示 `正在读取钥匙串…`（`secondaryText`），下方配 `retryButton`（读取失败时出现，`Style.button` 次按钮样式）。
- 两个服务区块由分割线 `Style.separator()` 分隔：标题分别为 `阿里云机翻`、`Qwen-MT-Flash`；每个服务区块支持独立保存与移除（移除前就地二次确认）。
- 三个输入框：占位文案严格为 `AccessKey ID`、`AccessKey Secret`、`API Key（北京）`；字号 `12pt`，文字 `text` 色，输入框背景 `background`，占位文字 `secondaryText`，最小高 `26`，`controlBorder` 1px 描边、圆角 `6`。Secret 与 API Key 用 `ES_PASSWORD` 掩码输入（Mac 安全字段对应物），不回填已保存值。
- 服务页栈结构（vertical，间距 `10`）：`loadMessage`、`retryButton`（按需）、`阿里云机翻区块`、分割线、`Qwen-MT-Flash 区块`、底部提示 `note`。
- 底部提示 `note`：源码原句为 **`仅存本机钥匙串，AI 需手动触发`**（`11pt` regular `secondaryText`）。遵循「UI 文案不私自改动」原则，**Windows 版原样保留该句文案**，不改写为「凭据管理器」。

### 6.4 通用控件样式（`Style.swift`）

| 控件 | 尺寸与几何 | 颜色 / 状态 | 交互与动效 |
| --- | --- | --- | --- |
| `IconButton`（顶栏与清空按钮） | `26 × 26`，圆角 `6`；内部字形 `14 × 14`（矢量路径绘制，模拟 SF Symbols `12pt medium` 视觉粗细，居中） | 正常：图标 `secondaryText`、背景透明；悬停或 `activeState`：图标 `text`、背景 `subtle`；禁用：整体 `alpha = 0.32`（不参与悬停变色） | 按下：字形绕中心缩放至 `0.86`，`85ms easeOut`；松开：字形弹簧回 `1.0`（`tactile`）；切换图标符号或 `activeState` 变化：字形 `crossfade 120ms` + pop（`0.84` → `1.0`） |
| `ActionButton`（主/次/录制按钮） | 高 `28`，宽 = `ceil(文本宽) + 22`，圆角 `6`；外扩 `0.5` 内缩绘制路径 | 主按钮：填充 `accent`（正常 alpha `1`、悬停 `0.90`、按下 `0.82`、禁用 `0.35`），文字 `onAccent`（`12pt` semibold）；次按钮：填充 `background`（悬停/按下/录制中改 `subtle`；整体 alpha 正常 `1`、按下 `0.88`、禁用 `0.65`），描边 `controlBorder` `1 DIP`（禁用 alpha × `0.6`，录制中改 `text` 色、线宽 `1.2`），文字 `text`（`12pt` medium）。键位后缀：从 `Ctrl` 起（Mac 从 `⌘` 或 `↩` 起）用 `10.5pt` regular + 当前字色 68% alpha | 按下：整体缩放至 `0.965`（`85ms easeOut`）；松开：弹簧回 `1.0`（`tactile`）；悬停进入/离开：`crossfade 100ms`。录制中：按钮整体透明度在 `1.0 ↔ 0.62` 间呼吸，半周期 `0.78s`，曲线 `easeInOut (0.37, 0, 0.63, 1)`，自动往返；窗口隐藏/离窗/减动效时停止并恢复不透明 |
| `PillButton`（方向胶囊） | 高 `22`，胶囊全圆角（半径 `height/2 = 11`）；宽 = `ceil(文本宽) + (locked ? 26 : 18)`；字号 `11.5pt` medium | 填充：悬停时 `separator` 色，否则 `subtle` 色；未锁定无描边；锁定时 `text` 色 `1px` 描边，并在 `x=8, midY-2.5` 画 `5×5` 实心圆点（`text` 色），文字起始 `x` 从 `9` 右移到 `17` | 翻转方向 `pulseFlip`：`crossfade 120ms` + pop（`0.93` → `1.0`，`tactile`）；按下缩至 `0.95`（`85ms`），松开 `tactile` 弹簧回弹；悬停 `crossfade 100ms` |
| `MicroPillButton`（设置页小胶囊） | 高 `22`，圆角 `6`（0.5 DIP 内缩路径），宽 = `ceil(文本宽) + 16` | 填充：悬停 `separator` 色，否则 `subtle` 色（无描边）；文字：`11pt` medium，颜色为悬停时 `text`、非悬停 `secondaryText`（若显式设了 `contentTintColor` 则始终用该色） | 按下缩至 `0.95`（85ms），松开 `tactile` 回弹；悬停 `crossfade 100ms` |
| `MonochromeTabBar`（设置三栏分段控件 `触发 / 常规 / 服务`） | 总高 `30`，圆角 `8`；内部 stack 左右内缩 `3`、上下内缩 `3`，按钮间距 `2`，等宽平分（按钮宽 = `(宽 - 6 - 4) / 3`）；按钮高 `24`，圆角 `6`；滑块（thumb）位于 `x = 3 + index×(按钮宽+2), y = 3`，尺寸 = `按钮宽 × 24`，圆角 `6`，阴影 `黑色 opacity 0.08, blur radius 2`（y 向下轻投影） | 轨道背景 `subtle`；滑块背景 `background`（白/深底，带轻阴影）；按钮字号 `12pt` medium；选中或悬停文字色 `text`，其余 `secondaryText` | 切换 tab 时滑块 `position.x` 与 `width` 同时对当前 presentation 值做 **`snappy` 弹簧**动画过渡到目标 frame（源码对 `position` 和 `bounds` 分别加 `snappy` 弹簧）；按钮文字色 `crossfade 100ms` |

### 6.5 设置页布局（`SettingsViewController.swift`）

- **窗口尺寸**：与主浮窗同宽 `420 DIP`，进入设置固定高 `460 DIP`（已核对 `AppDelegate.showSettings`：`panelController?.updateHeight(460, animated: animate)`，仍受屏幕工作区 `0.78` 上限钳制；若窗口原本可见则 `animate = true` 走 180ms 高度过渡，原本隐藏则直接定位）。
- **顶部导航**：高 `38`；左侧 `‹ 返回`（`12.5pt` medium）与 `蛋蛋翻译`（`13pt` semibold）；点击 `‹ 返回` 或按 `Esc` 返回翻译页，恢复原文与光标编辑位置，不触发翻译。
- **分段栏位置**：左右距边 `16`，上间距 `10`、下间距 `6`。
- **三栏顺序与名称**：`触发`（index 0）、`常规`（index 1）、`服务`（index 2）。
  - 内容区边距：左 `16`、右 `16`、上 `4`、下 `10`；内部行容器 `top: 4, bottom: -10`（以源码 stack 约束为准）。
  - 通用行（`actionRow` / `toggleRow`）：标题 `12.5pt` regular `text` 色；副标题（如有）`11pt` `secondaryText`；右侧放开关、快捷键录制按钮（`12pt` medium 高 `28`）或小胶囊。设置页主体行容器嵌在 `FlippedContainer`（`isFlipped = true`）中，顶部间距 `6` 对齐。
  - 开关（Switch）：Mac 使用系统原生 `NSSwitch`（未自定义颜色，其中 `launchSwitch` 为 `controlSize = .small`，`floatingOrbSwitch`、`pinOnDragSwitch`、`instantDictSwitch` 为默认尺寸）。Windows 自绘胶囊开关：默认尺寸 `38 × 22`（small 尺寸 `32 × 20`），圆角为高度一半，滑块为白色圆（直径 `高 - 4`、边距 `2`）；关闭轨道填充 `subtle` + `controlBorder` 描边，开启轨道填充 Windows 系统强调色（`UISettings.GetColorValue(UIColorType::Accent)`，对应 Mac 系统开关跟随系统强调色机制）；滑块位置用 `snappy` 弹簧过渡，不改变行高。
  - 密钥输入框：严格按「6.3.1 设置页服务（凭据）子页精确参数」执行（`12pt`、最小高 `26`、背景 `background`、指定占位文案），不套用其他字号。
  - 进入设置页与返回翻译页的精确流程（已核对 `AppDelegate.swift:377–396`）：
    - 进入：保存编辑器光标选区 → 暂停 180ms 停顿计时器 → 若凭据未加载且不在加载中则异步加载凭据 → 页面切换动效（若面板当前可见用 `.forward`，否则无动画直切）→ `showTab(指定栏, animated: false)`（点齿轮默认 `.triggers`「触发」栏，分段滑块直接落位不播滑动动画）→ 窗口高度更新到 `460 DIP`（可见时带动画）→ 聚焦设置页首个输入控件。
    - 返回（`‹ 返回` 或 `Esc`）：先 `settings.stopInteractions()`（停止录制与轮询）→ 若当前正显示设置且面板可见，用 `.backward` 方向播放 `180ms` 页面切换动效回到主翻译页 → 窗口高度恢复为离开前记录的 `translationHeight`（带动画）→ `translator.restoreFocus()` 恢复原文焦点与保存的光标选区。不自动发网络请求。
- **Windows 删减项（已拍板，仅以下 3 处控件隐藏，其他文案一字不改）**：
  1. 「触发」页隐藏「辅助功能」「屏幕录制」两行权限徽标（`accessibilityBadge`、`screenRecordingBadge`）。
  2. 「触发」页隐藏依附权限块的「重启生效」按钮（`relaunchButton`）及权限重启错误标签（`relaunchError`）。
  3. 「常规」页隐藏 `需系统批准 · 去开启`（`approveLogin`），「登录时启动」只保留右侧开关。
  隐藏后后续行直接上移补齐行间距，不留空位。服务页底部「仅存本机钥匙串，AI 需手动触发」等其余所有文案**原样保留，不改写**。

### 6.6 划词浮标（`SelectionFloatingIconController.swift`）

- **窗口尺寸**：`28 × 28 DIP`；圆角 `8`；图标内部圆角 `4`（复用蛋形图标）；置顶浮动、不抢焦点（显示与点击过程尽量不切换原应用前台状态）。
- **位置**：靠近鼠标光标弹出，避开屏幕工作区边缘（避免遮挡刚选中的文字）。
- **出现动效**：`orb` 弹簧从 `0.9`（源码初始缩放核对）缩放到 `1.0` + 淡入；点击后复核选区未变再触发划词翻译；3.5 秒未点自动消失（消失动画与源码一致，减动效直接隐藏）。

### 6.7 动效参数表（`Motion.swift` → C++ 引擎）

| 参数 | 数值（精确） | Windows 实现 |
| --- | --- | --- |
| `snappy` 弹簧 | stiffness `420`, damping `33`, mass `1.0` | 用于浮窗浮出、分段滑块。阻尼比 `ζ = c / (2√(km))`（`33 / (2×√420) ≈ 0.805`，欠阻尼）。用**解析解**逐帧计算：给定当前位移偏移 `x₀` 和当前速度 `v₀`，`x(t) = e^(-ζωt) [x₀ cos(ω_d t) + ((v₀ + ζω x₀)/ω_d) sin(ω_d t)]`，其中 `ω = √(k/m)`、`ω_d = ω√(1-ζ²)`，乘上目标位移即得绝对位置；速度 `v(t)` 同步解析求导得出。任何时刻被打断：以当前已算出的 `x(t_now)` 和 `v(t_now)` 作为新起点的 `x₀, v₀` 重新构造解析曲线，天然无缝继承速度，无迭代积分误差，60/120/144Hz 刷新率下曲线完全一致 |
| `orb` 弹簧 | stiffness `500`, damping `30`, mass `0.85` | 同上解析弹簧公式（划词浮标弹出） |
| `tactile` 弹簧 | stiffness `560`, damping `32`, mass `0.8` | 同上解析弹簧公式（按钮松开回弹、图标 pop、胶囊 pop） |
| `Duration.hover` | `0.10s`（100ms） | 颜色交叉过渡 |
| `Duration.press` | `0.085s`（85ms） | 按钮/图标/胶囊按下缩放，`easeOut` |
| `Duration.panelOut` | `0.11s`（110ms） | 浮窗退场位移/缩放 + 透明度，曲线 `easeIn` |
| `Duration.panelResize` | `0.18s`（180ms） | 窗口高度与外框尺寸变化，`easeOut`，优先保持顶边不动向下展开 |
| `Duration.pageSwitch` | `0.18s`（180ms） | 页面切换 |
| `Duration.contentFade` | `0.16s`（160ms） | 新结果 reveal（`dy = 4 DIP` 位移 + `0 → 1` 透明度） |
| `Duration.reducedFade` | `0.08s`（80ms） | 减动效模式下所有淡入淡出与窗口进出的唯一时长 |
| `Duration.pulseHalf` | `0.78s`（780ms） | 呼吸圆点、快捷键录制中按钮透明度呼吸半周期，`easeInOut` |
| `Curve.easeOut` | `(0.22, 1.0, 0.36, 1.0)` | 自实现三次贝塞尔求值器（牛顿迭代 4–6 次 + 二分兜底求参数 `t`，再求 `y(t)`），零外部依赖 |
| `Curve.easeIn` | `(0.4, 0.0, 1.0, 1.0)` | 用于退场，参数同上 |
| `Curve.easeInOut` | `(0.37, 0.0, 0.63, 1.0)` | 用于呼吸循环，参数同上 |

**窗口三种弹出位置（`PanelPlacement`）的进出起止变换**（坐标系换算：Mac `dy` 正值向上偏移，Windows 屏幕 `y` 向下增长，**必须翻转 `dy` 符号**：Mac `dy = +6` 表示起始于目标位置上方 6pt 向下落位，Windows 对应 `offsetY = -6 DIP`；入场与退场的 `scale/dy` 数值如下）：

矩阵精确定义（已核对 `Motion.swift:60-68`）：`transform` 的变换矩阵为 `M = T(anchor.x + dx, anchor.y + dy) × Scale(scale, scale) × T(-anchor.x, -anchor.y)`，数学上等价于**「先绕 `anchor` 缩放 `scale`，再把整个面板平移 `(dx, dy)`」**（锚点随整体偏移 `(dx, dy)` 一起移动）。在 AppKit 非 flipped layer 坐标系（y 向上，`anchor = (midX, bounds.height)` 为顶边中点）中 `dy: +6` 表示整体向上偏 6 DIP。映射到 Windows（y 向下）时：
- 锚点 `anchor_mac = (midX, bounds.height)`（顶边中点）→ Windows DIP 局部锚点 `(width/2, 0)`；`centeredTransform` 中心 → Windows `(width/2, height/2)`。
- 位移向量 `(dx_mac, dy_mac)` → Windows 偏移 `(dx, -dy)`（即 Mac 向上偏 `+dy` 对应 Windows `offsetY = -dy`）。
- 因此三种入场起始态在 Windows 上均为从目标位置**略偏上方**（`offsetY` 为负值）以小于 1 的缩放做 `snappy` 弹簧落回目标位置，最终精确落在 `(0, 0, scale=1)`。C++ 矩阵构造严格按同一公式实现。

| 场景 | 入场起始 transform（终态均为 scale 1, offset 0） | 退场目标 transform（透明度同时 → 0，时长 110ms `easeIn`） |
| --- | --- | --- |
| 托盘图标下方（`belowStatusItem`） | 锚点 = 顶边中点，`scale = 0.97`，向上偏移 `6 DIP`；弹簧 `snappy`；透明度 `0 → 1` 用 `150ms easeOut` | 锚点 = 顶边中点，`scale = 0.975`，向上偏移 `4 DIP` |
| 鼠标所在屏居中偏上（`centerTop`） | 锚点 = 顶边中点，`scale = 0.975`，向上偏移 `7 DIP`；弹簧 `snappy`；透明度 `0 → 1` 用 `150ms easeOut` | 锚点 = 顶边中点，`scale = 0.98`，向上偏移 `4 DIP` |
| 光标右下就近（`nearPoint`） | 锚点 = 面板中心，`scale = 0.955`，向上偏移 `4 DIP`；弹簧 `snappy`；透明度 `0 → 1` 用 `150ms easeOut` | 锚点 = 面板中心，`scale = 0.96`，向上偏移 `2 DIP` |

- **进场被打断**：若窗口正在退场（`wasClosing`）时再次唤起，以**当前屏幕上的实时 transform 与速度**为起点直接切入 `snappy` 弹簧到恒等变换（源码 `FloatingPanelController.swift:230` 正是这么做的）；若窗口已完全显示时再收到 `show`，只把透明度设为 1、transform 归位，**不重播入场动画**。
- **位置与钳制（`FloatingPanelLayout.frame`）**：
  - 宽 = `min(420, visible.width - 16)`，高 = `min(max(220, ceil(desiredHeight)), maxHeight)`。
  - 边距 `screenMargin = 8 DIP`（相对当前显示器 `rcWork` 四边各留 8）。
  - 托盘点击锚点：`x = 托盘按钮中心x - 宽/2`，顶边 `y = 托盘按钮底边 + 6 DIP`（注意 Mac `statusItem` 在屏幕顶部，按钮下方用 `buttonRect.minY - 6` 是坐标系翻转所致；Windows 任务栏通常在底部，托盘在任务栏内——**点击托盘时浮窗应弹在托盘图标上方**即 `topY = 托盘图标顶边 - 6 - 面板高`（底边贴图标上方留 6 DIP）；若用户把任务栏移到屏幕顶部，则弹在图标下方 6 DIP 处。这是 Windows 任务栏位置差异的必然处理，视觉锚定逻辑不变）。
  - 热键居中偏上锚点：顶边距工作区顶部 `max(48, floor(工作区高 * 0.18))`。
  - 就近光标锚点：`x = cursor.x + 12`（若 `x + 宽 > 工作区右 - 8`，改为 `x = cursor.x - 宽 - 12`）；`顶y = cursor.y + 12`（若底部超出工作区下缘 `- 8`，翻转到光标上方：`底y = cursor.y - 12`，且翻转后能放下才翻转，否则保持并钳制到工作区内）。
  - 钳制后所有坐标四舍五入到整数 DIP；优先固定顶边向下展开，触底才上移；已 Pin 时划词、浮标和截图只在原位更新内容不移动窗口。

**键盘与 Esc 优先级**（`FloatingPanel` + `TranslationTextView` 行为复刻）：
1. `Esc` 在快捷键录制中 → 仅取消录制。
2. IME 组字中（`ImmGetCompositionString` 组字非空或正处于 `WM_IME_COMPOSITION`）→ 不拦截，交给输入法取消当前组字。
3. 有进行中请求（主翻译/AI/OCR）→ 仅取消请求，保留输入框焦点，界面回到可重试状态。
4. 当前在设置页 → 返回翻译页并恢复原文与光标/选区，不关闭浮窗。
5. 其他情况 → 收起浮窗（走退场动效）。

`Esc` 与快捷键在浮窗任意子控件有焦点时都生效（Win32 在主窗口消息泵 `PreTranslateMessage` 或顶层子类化统一分发 `WM_KEYDOWN`，不依赖焦点必须在编辑器内；但 RichEdit 组字态和正在输入密钥的安全输入框需按 Mac 规则放行标准编辑键）。`Ctrl+A/X/C/V/Z` 等标准编辑快捷键交给 RichEdit 默认处理，不被自定义快捷键吞掉。

---

## 7. 省电与性能预算（交付时在 Win11 实机验收）

- **空闲预算目标**（浮窗隐藏或静置、无在途请求）：
  - 进程专用工作集（Private Working Set）≤ `25 MB`（不触发 OCR 时）。注：WinRT OCR 首次识别会加载系统 OCR 语言模型（系统组件内存归属共享/工作集上涨数十 MB），识别完成后释放 `OcrEngine` 引用并调用 `EmptyWorkingSet` 回收非活跃页，避免常驻膨胀。
  - CPU 占用 `0.0%`（无周期定时器、无后台轮询；仅在浮标显示或动画进行时挂接临时钩子/定时器）。
- **冷启动目标**：进程创建到托盘图标可见 `≤ 150 ms`（正式 Release `/O2 /GL /LTCG`）；全局热键按下到浮窗首帧提交 `≤ 30 ms`（不含动画持续时间）。
- **落盘红线**：配置只写 `%APPDATA%\Dandan\settings.json`（通过临时文件 + `ReplaceFileW`/`MoveFileExW` 原子替换），内容仅限快捷键、开关布尔值、排除进程名列表；密钥只走 Credential Manager；原文、译文、历史绝不落盘，崩溃也不写 minidump 包含用户文本（自用直接禁用 `SetUnhandledExceptionFilter` 生成 dump，仅清理临时截图目录后退出）。

---

## 8. 工程目录、资源与签名打包

```text
windows/
  CMakeLists.txt                 # CMake ≥ 3.25，MSVC C++20 (/std:c++20 /O2 /GL /MT /EHsc /utf-8)，WIN32 子系统
  README.md                      # Windows 本机构建、依赖与实测步骤（中文）
  resources/
    AppIcon.ico                  # 由 Packaging/AppIcon.png 生成 16/20/24/32/48/64/256 多尺寸 ICO
    BrandIcon.png                # 复用 Sources/Dandan/Resources/BrandIcon.png
    tray_light.ico / tray_dark.ico # 由 StatusIcon.tiff 提取剪影生成（透明底单/双色适配任务栏）
    ECDICT-LICENSE.txt           # 复用随包许可证
    ECDICT-SOURCE.json           # 复用来源元数据
    resource.rc                  # 应用图标、版本信息（FileDescription/产品名 = 蛋蛋翻译）
  src/
    core/                        # 纯 C++20（无 windows.h）：ACS3 签名与自检、候选词判定、TextNormalizer 合行、
                                 #   路由状态机、任务版本与请求归属、10 条历史与草稿、方向与锁定、快捷键模型
    platform/                    # Win32/Direct2D 桥接：浮窗窗口与 DWM 圆角、托盘、RegisterHotKey、RichEdit 子类化与 IME、
                                 #   Credential Manager、注册表 Run、winsqlite3 动态/静态绑定、WinHTTP 异步客户端、
                                 #   UIA 取词工作线程、鼠标浮标钩子与超时、全屏框选覆盖层与抓屏、WinRT OCR
    ui/                          # AppColors / Style 常量、Motion（解析弹簧 + CubicBezier + 生命周期省电）、
                                 #   D2D 控件（IconButton/ActionButton/PillButton/MicroPillButton/MonochromeTabBar/Switch）、
                                 #   结果富文本排版与选择复制、主视图与设置三栏视图
    app/                         # main.cpp（DPI Aware Per-Monitor V2 必须在 manifest 声明）、单实例互斥锁、模块协调
  tests/                         # core 纯逻辑离线测试（可直接在 macOS 用 clang++ 编译运行，不调网络）
  scripts/
    build-windows.ps1            # 调用 cmake --build --config Release，收集 exe + 词库 + 资源到 build/package/蛋蛋翻译/
    make-icons.sh                # 在 Mac 上预生成 .ico 并提交进仓库，Windows 构建无需额外图像工具
```

- **ECDICT.sqlite 复用**：不复制进 `windows/` 目录，不重复占 Git 空间；`build-windows.ps1` 打包时直接从 `../Sources/Dandan/Resources/ECDICT.sqlite` 拷贝到便携包根目录（`Dandan.exe` 运行时从自身所在目录读取 `ECDICT.sqlite`）。用 `scripts/build-dictionary.py` 同一固定版本，不更换词库。
- **Windows 侧测试与构建前提**：用户 Windows 11 机器需装 **Visual Studio 2022**（勾选「使用 C++ 的桌面开发」与最新 Windows 11 SDK）。C++/WinRT 头文件由 SDK 自带，CMake 无需联网拉包（完全离线构建）。
- **自用签名与运行**：默认可直接运行便携包（SmartScreen 首次「更多信息 → 仍要运行」）。如用户希望免 SmartScreen 弹窗，可用本机已信任的代码签名证书执行 `signtool sign /fd sha256 /sha1 <指纹> Dandan.exe`（脚本支持可选参数，缺省不强制签名、不报错退出）。

---

## 9. 里程碑与验收门槛

| 阶段 | 交付内容 | 验收标准（全部在 Windows 11 x64 实机验证，不用模拟器/Wine 代替） |
| --- | --- | --- |
| **M1：骨架与弹簧引擎** | CMake 工程、DPI Per-Monitor V2 manifest、无边框圆角浮窗、D2D/DirectComposition 初始化、`Motion` 弹簧与贝塞尔曲线、Token 双色表、托盘图标与三组 `RegisterHotKey` | 构建产出 `Dandan.exe`；`Alt+Shift+T` 呼出/收起；连续快速按热键打断动画无跳变、无闪烁；浅/深色切换不闪白 |
| **M2：主浮窗 1:1 界面与输入闭环** | 顶栏 34、输入区（RichEdit 嵌入）与工具条、动作条 42、双结果区与竖线/复制/过期、错误横幅、底栏 30、所有按钮/胶囊/图标悬停按压动效、呼吸圆点、键盘闭环与 Esc 五级优先级 | 在 100% / 125% / 150% DPI 下逐区域与 Mac 截图并排比对像素尺寸；中文微软拼音组字时候选窗位置正确、组字中 `Enter`/`Esc`/方向键不触发翻译、上屏后才启动 180ms 本地查词 |
| **M3：词库、网络与设置三栏** | ECDICT 只读查询与词形还原、WinHTTP 阿里云 `TranslateGeneral`（ACS3 签名）与 Qwen 显式调用、180ms 防抖、任务版本失效、历史 10 条与草稿、Credential Manager 凭据存删、注册表自启、设置「触发/常规/服务」三栏（隐藏权限两行）、热键录制与冲突回滚 | `core/` 离线测试全绿（Mac 跑 clang 版 + Windows 跑 MSVC 版）；真实账号小额额度验证四类请求（经用户当场授权才跑付费接口）；密钥只进凭据管理器，`%APPDATA%` 配置无明文密钥与原文 |
| **M4：划词、浮标与截图 OCR** | 纯 UIA 划词（工作线程隔离超时保护、密码框拒绝、提交前复核）、可选鼠标划词浮标（默认关、默认黑名单、3.5s 消失、关闭即卸钩子）、自绘全屏十字框选 + 临时 PNG 用完即删 + WinRT OCR + 智能合行、首次外部内容确认交互 | 实测记事本/Edge/Chrome/Word/VS Code 划词取词：全程系统剪贴板内容零变化（测试前后比对剪贴板序号 `GetClipboardSequenceNumber`）；密码框无法取词；中英截图 OCR 后合行正确、自动主翻译且不自动调 AI；取消截图恢复原浮窗与草稿且临时目录为空 |
| **M5：像素动效复核与性能验收** | 减动效模式（Windows 关闭动画效果）降级、多显示器与靠边翻转、Pin 拖动与置顶、全链路细节修齐 | Windows 设置关闭「动画效果」后只剩 80ms 淡入淡出；浮窗隐藏 30s 实测专用工作集 ≤ 25 MB、CPU 0%；冷启动到托盘 ≤ 150 ms、热键到首帧 ≤ 30 ms |

已核对的默认偏好值（`AppPreferences.swift`）：
- `pinOnDrag`（拖拽后置顶）默认 `true`。
- `instantDict`（英文短词即时查词）默认 `true`。
- `floatingOrbEnabled`（鼠标划词浮标）默认 `false`。
- 托盘图标 tooltip 文案（`AppDelegate.swift:398`）：`蛋蛋翻译 · <唤起热键> 唤起 · <划词热键> 划词 · <截图热键> 截图`（Windows 在 `Shell_NotifyIcon` 的 `szTip` 同步显示该串，Windows `szTip` 上限 128 字符足够容纳）。
