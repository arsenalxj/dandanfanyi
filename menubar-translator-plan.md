# 轻量 macOS 菜单栏翻译工具

## Context
用户要求原生 macOS 自用翻译 app：体积小、低内存、启动快；菜单栏图标点击后在图标下方打开窗口。统一“翻译”入口对英文短词、短语优先查 ECDICT 离线词库，未收录时继续阿里云机器翻译；中文和明显句子直接机翻。AI 固定 Qwen-MT-Flash，仅由按钮显式调用；全局快捷键可在设置修改，无需选择查词/翻译模式。两个翻译接口已有用户真实验证。

## 已确认事实
- 用户已在本机完成阿里云机器翻译与 Qwen-MT-Flash 的双向真实验证：四次均 HTTP 200，耗时依次为 0.453、0.310、1.910、0.215 秒；样例“你好，世界！”/“Hello, world!”方向及语义符合预期。凭据未向助手提供。
- 已读取全局开发、界面规范及 ponytail 技能：使用最小原生实现，不引入不必要的依赖；不能把构建成功当成接口或界面验证成功。
- 用户已选择中英互译，无目标语言选择。联网翻译按原文是否含汉字自动判定方向（含中文 → 英文，否则 → 中文）。主按钮/⌘↩ 统一执行查词或机翻；主结果与 AI 结果并存，AI 调用/失败不清除已有主结果。
- 工具链已确认：Xcode 26.3（17C529）、Swift 6.2.4，编译目标 arm64-apple-macosx26.0；Xcode 路径 `/Applications/Xcode.app/Contents/Developer`。
- Apple 官方 NSPopover 文档确认：系统维护相对 anchor 的位置，`.transient` 在外部交互时关闭；采用 status item button 为 anchor。来源：https://developer.apple.com/documentation/appkit/nspopover 。
- 已读阿里云官方 API 参考 https://help.aliyun.com/zh/model-studio/qwen-mt-api ：支持 `qwen-mt-flash`，且写明旧中国内地域名仍可正常使用。
- 用户已明确选择 AI 模型为 `qwen-mt-flash`；探针和正式 app 均固定此模型，不做模型自动回退。
- 已按用户确认的 B「玻璃工作台」实现独立 AppKit 菜单栏工具，保持自动中英方向及两服务结果并存。界面依据 `designs/dandan-translator-redesign/Dandan Interactive.html` 的 B 方向，不包含原型样例切换；验收结果与未验证场景见 [README 的已执行验收](README.md#已执行验收)，真实键盘、多屏和正式 app 的付费调用不以离线测试替代。
- 阿里云机器翻译采用 [TranslateGeneral 当前 API 元数据](https://api.aliyun.com/meta/v1/products/alimt/versions/2018-10-12/apis/TranslateGeneral/api.json)、[调用 FAQ](https://help.aliyun.com/zh/machine-translation/support/faq-about-api-calls)及 [V3 签名规范](https://help.aliyun.com/en/sdk/product-overview/v3-request-structure-and-signature)：API 版本 `2018-10-12`，杭州 endpoint，UTF-16 长度上限 5000，QPS 50；不使用 2019 ROA 接口。
- SDK 文件 `/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk/System/Library/Frameworks/Carbon.framework/Versions/A/Frameworks/HIToolbox.framework/Versions/A/Headers/CarbonEvents.h` 的 15390–15522 行已读取：热键默认非独占，`kEventHotKeyExclusive` 可报告冲突，API 非线程安全。
- [Apple 弹窗定位文档](https://developer.apple.com/documentation/appkit/nspopover/show(relativeTo:of:preferredEdge:)) 明确不可见 anchor 不显示；[LSUIElement](https://developer.apple.com/documentation/bundleresources/information-property-list/lsuielement) 确认隐藏 Dock；[钥匙串示例](https://developer.apple.com/documentation/security/adding-a-password-to-the-keychain)确认通用密码存储及检查 OSStatus 的模式。
- 查词使用随包分发的 ECDICT 基础词库，只读 SQLite，保留收录的全部中文释义，并按明确词形记录补充一次原形释义；不保证词库质量或义项完备性。数据来源、固定版本、生成方式及授权限制见 [README](README.md#ecdict-离线词库)。
- 机器翻译仅使用最小权限 RAM 用户的长期 AccessKey，不使用主账号 AccessKey；首版不添加 STS 凭据管理。依照 [官方授权信息](https://help.aliyun.com/zh/machine-translation/developer-reference/api-alimt-2018-10-12-translategeneral)，策略为 `{"Version":"1","Statement":[{"Effect":"Allow","Action":["alimt:TranslateGeneral"],"Resource":["*"]}]}`；这对 AccessKey ID/Secret 与百炼 API Key 是两套独立凭据，不得混用。

## Approach

共享客户端、探针、原生应用和离线测试已建立，正式 app 复用同一客户端；步骤 2–5 已实现，自用产物位于 `dist/蛋蛋翻译.app`，经授权安装到 `/Applications/蛋蛋翻译.app`。工作目录为 `/Users/arsenalxj/Documents/ai/dandan`。使用 Swift 6、AppKit、Foundation/URLSession、CryptoKit、Security、Carbon；SwiftPM 管理本地工程，零第三方运行时代码依赖。应用名称“蛋蛋翻译”，内部可执行文件仍为 `Dandan`，bundle ID `local.dandan.translator`；部署目标 macOS 14，只打本机 arm64 包。

### 1. 切换并验证最小探针，禁止提前开发应用界面

- 沿用现有 `AGENTS.md`，约定目录用途：`Sources/TranslationCore` 存共享网络实现，`Sources/TranslationProbe` 存可重复使用的开发前接口探针；后续 `Sources/Dandan` 存 AppKit 应用，`Tests` 存离线行为测试，`scripts` 存打包脚本，`Packaging` 存包配置；生成物仅进 `.build` 和 `dist`，不收录密钥。探针保留在源码供再次验证，不装进 app。
- 沿用 `Package.swift`（`swift-tools-version: 6.0`）：这一阶段仅包含 `TranslationCore`、`TranslationProbe`、`translation-probe` executable product 与 `TranslationCoreTests` 测试 target。网络实现集中在既有客户端，后续 app 原样复用，不做通用 provider 插件层。
- 沿用 `Sources/TranslationCore/TranslationClient.swift`，定义 `public enum TargetLanguage: String, CaseIterable, Sendable { case chinese = "zh", english = "en" }`；定义 `public struct TranslationResult: Sendable`，只存 `text: String`、`httpStatus: Int`、`responseModel: String?`（阿里云机器翻译为 nil，Qwen 可选）。
- 同文件定义 `public actor TranslationClient`，初始化签名 `public init(session: URLSession? = nil)`；测试可传 session，正式调用懒创建一份 ephemeral session，禁用 URLCache，request timeout 15 秒、resource timeout 30 秒、`waitsForConnectivity = false`。异步方法准确为：
  - `public func translateWithAlibaba(_ text: String, to target: TargetLanguage, accessKeyID: String, accessKeySecret: String) async throws -> TranslationResult`
  - `public func translateWithQwen(_ text: String, to target: TargetLanguage, apiKey: String) async throws -> TranslationResult`
- 阿里云使用 `POST https://mt.cn-hangzhou.aliyuncs.com/`，路径固定 `/`，query 为空，`Content-Type: application/x-www-form-urlencoded`；body 仅含五个 formData 字段 `FormatType=text`、`SourceLanguage=auto`、`TargetLanguage=zh/en`、`SourceText=原文`、`Scene=general`，不传可选 `Context`。字段名和值按 UTF-8 RFC3986 编码一次：只保留 ASCII `A-Z a-z 0-9 - . _ ~`，其他字节 percent-encode，确保 `+ & % =` 和换行保持原样；不要使用宽泛 query 字符集。
- V3 签名使用 `ACS3-HMAC-SHA256`。请求 headers 为 `host:mt.cn-hangzhou.aliyuncs.com`、上述 `content-type`、`x-acs-action:TranslateGeneral`、`x-acs-version:2018-10-12`、`x-acs-date:UTC ISO8601 时间（无小数秒）`、`x-acs-signature-nonce:每次新 UUID`、`x-acs-content-sha256:精确编码 body 的 SHA256 小写十六进制`。这些 header 名转小写后按名字排序，值去除首尾空白，各行拼为 `name:value\n`；`SignedHeaders` 是同序名字以 `;` 连接。`CanonicalRequest = "POST\n/\n" + canonicalQuery + "\n" + canonicalHeaders + "\n" + signedHeaders + "\n" + payloadHash`，其中真实请求 canonicalQuery 为空，canonicalHeaders 已以换行结尾，随后再加一个空行。`StringToSign = "ACS3-HMAC-SHA256\n" + SHA256(CanonicalRequest UTF-8).小写hex`；以原始 AccessKeySecret 的 UTF-8 字节作为 HMAC-SHA256 key（不加 `&`），计算 StringToSign 的签名并转小写 hex。`Authorization = "ACS3-HMAC-SHA256 Credential={ID},SignedHeaders={list},Signature={sig}"`。
- 新增 `public nonisolated static func alibabaSignatureSelfCheck() -> Bool`；复用真实请求的私有或 internal 签名工具核对下述官方 V3 向量，仅返回布尔值，不输出签名或凭据。
- 阿里成功响应按顶层 `Code: Int`、`Message`、`RequestId`、`Data.Translated: String` 解析，不使用 `TranslateGeneralResponse` 包装。成功必须同时满足 HTTP 2xx、`Code == 200` 和非空有效译文，保留译文原样；其他业务码即使 HTTP 200 也失败。缺失字段、空结果、畸形 JSON、非 2xx 均为失败；不依赖 `WordCount` 或 `DetectedLanguage`。
- Qwen 固定 `POST https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions`，中国内地 Key，`Authorization: Bearer <key>`，`Content-Type: application/json`。官方明确旧域名仍可用，选择它可避免仅为最小验证增加 Workspace ID 配置。请求 JSON 固定以下结构（译为英文时仅把 `Chinese` 改为 `English`，content 为当前原文）：

```json
{
  "model": "qwen-mt-flash",
  "messages": [{"role": "user", "content": "Hello, world!"}],
  "translation_options": {"source_lang": "auto", "target_lang": "Chinese"},
  "stream": false
}
```

- Qwen 仅一个 user message，不传 system prompt、历史对话、术语或其他模型参数；成功取 `choices[0].message.content`，读取 `model` 供探针显示。空 choices/空译文/错误 JSON 不视为成功；`finish_reason` 非 `stop` 按未完整返回报错，不能将截断内容当完整译文。
- 两方法仅用去除首尾空白后的结果**判断是否为空**，实际发送保留原文和换行。空输入、本服务凭据缺失直接报本地错误，不发请求。阿里云按 Java `String.length` 的 UTF-16 口径检查 `text.utf16.count <= 5000`，超出提示“阿里云机器翻译单次最多 5000 个 UTF-16 单元，请缩短原文”；不截断、不拆分请求。Qwen 不自行估算 token 或引入 tokenizer，长度限制由服务返回，提示缩短文本。
- 错误通过 `LocalizedError` 提供服务名、HTTP 状态、业务码及可操作中文说明。区分网络/超时、阿里 AccessKey 认证或签名错误、RAM 权限不足（含 `10009`）、未开通（`10010`）、未开通或欠费（`10013`）、文本过长（`10008`）、HTTP 429/Throttling 频率限制，以及 Qwen 认证/权限/模型不可用；不把认证或欠费误报为模型下线。未知错误保留脱敏后的服务端 code/message，message 最多 300 字，并移除三项凭据、Authorization、签名及其 URL 编码形式；不输出完整请求/响应体。超时提示“请求超时，请手动重试”。所有失败原路返回，不自动重试、不调用另一服务、不换模型。
- 更新 `Sources/TranslationProbe/ProbeMain.swift`：优先读取 `ALIBABA_CLOUD_ACCESS_KEY_ID`、`ALIBABA_CLOUD_ACCESS_KEY_SECRET`、`DASHSCOPE_API_KEY`；缺失时在交互终端用 Darwin `getpass` 隐藏输入，三项全部隐藏。不接受命令行明文凭据、不生成 `.env`、不写钥匙串。非交互且缺凭据时列出缺失变量名并以 2 退出。
- 探针先调用 `TranslationClient.alibabaSignatureSelfCheck()`；`swift run translation-probe --self-check` 只执行离线自检，不读取凭据、不发请求。正常模式自检通过后串行发四次真实请求：阿里中译/英译两次（`Hello, world!` → 中文，`你好，世界！` → 英文），随后 Qwen 同样两次；不额外 sleep。输出服务、方向、HTTP 状态、请求模型/响应 model、耗时和短样例译文。各次成功后继续，任一失败立即以 1 退出；四次成功退出 0。译文人工检查语义和目标语言，不固定精确措辞。真实调用会消耗账户额度。
- **阶段门槛：只有四次真实请求成功且语义检查通过，才进入步骤 2–5。** 工具不能安全取得凭据时，交给用户在本机 Terminal 执行探针，不要求在聊天发送密钥。Flash 不可用则记录 HTTP、服务错误码及脱敏说明后停止；认证、欠费、网络故障必须报告为对应原因，不能称为“模型下线”。离线自检通过不能替代真实接口通过。

### 2. 用一个原生菜单栏弹窗完成入口和文本交互

依赖步骤 1 通过。在 `Package.swift` 增加 `Dandan` executable product/target，依赖 `TranslationCore`。

- 新增 `Sources/Dandan/AppMain.swift`（`@main` 入口）与 `AppDelegate.swift`。生命周期由 `NSApplication`/`NSApplicationDelegate` 管理；这一步启动只创建并强引用一个 `NSStatusItem`，步骤 4 再接入热键。启动不打开窗口、不读钥匙串、不初始化网络 session、不请求接口。创建系统 App/Quit 与 Edit 菜单，确保纯代码 AppKit 中的 ⌘X/C/V/A/Z 和 ⌘Q 正常工作。
- 状态栏按钮使用原图蛋形的单色模板图像，镂空保留弯眼和笑嘴，可访问性名称“蛋蛋翻译”；资源不可用时显示文字“译”。图标和词库通过 `AppResources` 从签名 App 的 `Contents/Resources/Dandan_Dandan.bundle` 加载，SwiftPM 运行时使用其资源包。左击切换弹窗；热键只打开/聚焦，工具提示显示当前快捷键及注册状态。
- 首次打开才创建一个 `NSPopover` 和 `TranslationViewController`，之后复用。`behavior = .transient`，`animates = false`，内容宽度 420pt、高度下限 480pt，随译文区内容按需增高；设置页固定使用 480pt 基准高度，返回翻译页恢复结果所需高度。以 `statusItem.button.bounds` 和 button 为 anchor 调用 `show(relativeTo:of:preferredEdge: .minY)`，不自行按主屏幕坐标摆放。激活 app，让输入框成为 first responder 并全选已有原文；从设置返回翻译页同样全选。空闲时 Esc 或点击外部关闭弹窗；请求期间 Esc 取消，设置页 Esc 返回翻译。不支持拖出为独立窗口。
- `TranslationViewController.swift` 使用 `NSStackView`/Auto Layout、系统字体和颜色；`GlassStyle.swift` 提供原生 `NSVisualEffectView` 背景和适配浅／深色的圆角卡片。自上而下为蛋形品牌图标、标题及右上角设置，纯文本输入卡片，翻译和 AI 按钮，状态与取消入口，主结果和按需出现的 AI 结果卡片，快捷键提示及退出。结果按来源标明 ECDICT 或阿里云，分别提供完整结果复制；词库故障时显示显式“使用机器翻译”入口。主要 identifier 保持 `sourceText`、`primaryTranslate`、`qwenTranslate`、`primaryResult`、`qwenResult`、`machineOnly`、`settings`、`quit`，新增 `cancelTranslation`、`copyPrimaryResult`、`copyQwenResult`。输入光标由系统文本编辑器绘制。
- 原生配色从 `zhongguo-traditional-colors/assets/data/images.js` 取值：浅色以月白、象牙白和青黛为主，深色以墨黑、暗蓝和清水蓝为主；完整角色映射见 README“传统色配色”。背景与卡片采用实色，保持文字对比度；输入焦点和滚动行为继续使用 AppKit。设置页移除居中的“设置”标题，保留品牌、返回和分类。
- 两个译文区各自按内容确定高度，最大 240pt，超限才滚动；使用顶部原点的文档容器，新结果始终从顶部显示，保留服务返回的段落与空行。修改原文清空结果后恢复占位行高度，弹窗缩回 480pt 下限。
- 翻译方向由 app 层自动判定：原文（去除首尾空白后）含任一 CJK 字符（`\u{4E00}`–`\u{9FFF}` 及扩展区）→ 目标英文，否则 → 目标中文；界面上以状态标签展示当前判定方向。不写 `UserDefaults`，没有可记忆的语言设置。输入和译文只在进程内保留，不存磁盘；不自动读取剪贴板。普通 Enter 插入换行，主按钮绑定 ⌘↩，输入法组合期间不截获候选确认；AI 无全局或输入快捷键。
- 正常关闭弹窗保留当前原文、方向、结果。由系统负责 anchor 随菜单栏和屏幕移动。用户选择始终贴菜单栏图标：Apple 明确 positioning view 不可见时 show 不生效，此时先显露菜单栏图标再使用快捷键，保持单一弹窗。

### 3. 保存凭据，并确保阿里云机器翻译与 AI 没有隐式联动

依赖步骤 2；网络实现只调用步骤 1 的两个方法。

- 新增 `Sources/Dandan/CredentialStore.swift`，定义 `APICredentials: Codable, Sendable`（`alibabaAccessKeyID`、`alibabaAccessKeySecret`、`qwenAPIKey`，均 String）及 `actor CredentialStore`，方法为 `func load() throws -> APICredentials?`、`func save(_ credentials: APICredentials) throws`。使用 Security 的 generic password；service 固定 `local.dandan.translator`，account 固定 `api-credentials`，单条 JSON 数据原子更新三字段，禁用同步到 iCloud。
- `load` 的 `errSecItemNotFound` 返回 nil；其余 OSStatus 显示钥匙串错误，不伪装为没配置。save 先 `SecItemUpdate`，仅遇 `errSecItemNotFound` 才 `SecItemAdd`，所有其他状态均抛错。使用系统默认本机钥匙串访问控制，不配置“允许所有应用”、不硬编码密钥；重打包后出现钥匙串授权弹窗按系统提示处理。
- `SettingsViewController.swift` 提供“快捷键 / 翻译服务”一级分类及唯一返回翻译入口。`CredentialsViewController.swift` 作为服务页嵌入，两张卡片上下排列、同时显示，不再分段切换服务；超出420×480弹窗时滚动。每项独立保存、卡内确认移除。机器翻译要求 ID 和 Secret 均非空，AI 要求 Key 非空；保存只更改当前服务，成功只清空当前输入，另一服务配置及草稿不变。已有密钥不回填字段；失败保留输入，草稿仅在进程内保留。首次异步加载钥匙串，加载失败禁止写入并提供重新读取，仍可返回查词。保存期间锁定服务字段和写操作按钮以避免整份凭据并发覆盖，隐藏页面不取消写入。
- `translatePrimary(_:)` 是主按钮及 ⌘↩ 唯一入口。英文候选不超过 48 字符、4 个空格分隔词，只含英文字母、数字、空格、撇号、连字符及 `+/#`，且含英文字母；查询 ECDICT 命中则展示完整释义，未收录或释义为空才继续机翻。中文、内部换行或句子标点直接机翻。词库读取故障只提示并提供显式 `translateMachineOnly(_:)`，不当成未收录；没有自动重试。Qwen 的 `translateWithQwen(_:)` 始终发送原文，不使用词典或机翻结果，不要求主入口先成功。
- `LocalDictionary` 在后台线程通过系统 SQLite 执行参数化只读查询，数据库缺失/损坏/架构不兼容返回不可用。匹配大小写和撇号归一化后的精确词头，转换释义中的字面换行；`exchange` 的 `0:` 原形最多额外查一次，不猜测词根、不递归。生成器固定上游提交、校验哈希，并同步输出来源和许可证；运行时不下载或更新词库。
- 一份 `Task<Void, Never>?` 管理查词及后续机翻，创建 Task 前锁定，查询期间禁用编辑、设置和请求按钮。仅在联网前校验相应凭据；查词不依赖凭据。请求期间提供取消按钮及 Esc 取消；取消后不发布结果、不继续机翻、不自动重试，不能保证已发出的请求尚未在服务端计费。外部点击仅隐藏弹窗，退出时取消请求。主结果与 AI 结果相互独立，失败保留原有内容及来源；修改原文清除两区内容、错误及恢复入口。
- 无输入、缺凭据、机翻请求失败、打开窗口、修改文本、保存设置、热键打开都不得自动进入 Qwen 方法。调用路由在 controller 内完成；词库使用独立只读查询实现，不建立查询历史。

### 4. 可修改的全局快捷键，不引入键盘监听权限

该步与步骤 3 独立，都依赖步骤 2。

- `HotKeyShortcut.swift` 表示物理键码及 Carbon 修饰键；默认 **⌃⌥⌘T**，设置可录制字母、数字、空格、方向键、F1–F20，至少包含 ⌃/⌥/⌘ 之一，可附加 ⇧。`GlobalHotKey.swift` 通过 `InstallEventHandler` 接收 Carbon 全局事件，使用递增 ID 过滤旧注册事件。新组合注册成功后才注销旧组合，保存 `globalHotKeyShortcut` 到本机 UserDefaults；失败保留旧配置与注册。损坏或非法偏好使用默认组合，不覆盖原数据。
- 注册选项使用 `kEventHotKeyExclusive`：SDK 明确默认是非独占，多应用可能一起触发，不能用默认 0 假装解决冲突。所有注册、注销和 AppKit 调用在主线程；C 回调转到主 actor，不能依赖未声明的 actor 隔离。
- 录制只使用当前设置窗口的本地 NSEvent monitor，不使用 event tap、全局键盘监听或轮询，不申请辅助功能/输入监控权限。Esc 取消录制，恢复默认也遵循相同注册事务。测试只在收到已注册的 Carbon 事件时成功；8 秒未收到时提示未按下或可能被拦截，不断言冲突。离开页面或关闭弹窗取消录制与测试。
- 系统明确报告 `eventHotKeyExistsErr` 时提示“已被占用”；其他失败展示错误码。主窗口底部快捷键提示可点击进入修改，菜单栏入口始终可用。每次打开只刷新已有注册状态，不注销重注册探测。无法保证识别系统保留键和第三方键盘拦截，不显示“无冲突”保证；退出注销 hotkey 与 event handler。

### 5. 生成可直接自用的原生 app 包

依赖步骤 2–4 完成并通过行为验证。

- `Packaging/Info.plist` 固定 `CFBundleExecutable=Dandan`、`CFBundleIdentifier=local.dandan.translator`、`CFBundleName=蛋蛋翻译`、`CFBundleDisplayName=蛋蛋翻译`、`CFBundlePackageType=APPL`、`CFBundleShortVersionString=1.0`、`CFBundleVersion=1`、`LSMinimumSystemVersion=14.0`、`LSUIElement=true`、`NSHighResolutionCapable=true`。不加 ATS 明文网络豁免。
- `scripts/package-app.sh` 在项目根目录执行 `swift build -c release --arch arm64 --product Dandan`，通过 `swift build --show-bin-path` 定位可执行文件，生成 `dist/蛋蛋翻译.app`，包含 plist、图标和 SwiftPM 资源包。使用本机 `Frog Local Code Signing` 自签名证书签名并执行严格签名校验；证书不可用时报错，不使用 ad-hoc 回退。脚本不自动覆盖 Applications；安装需用户当次授权，旧包按原名归档到 `dist/install-backup/<时间戳>/`。
- app 包不带探针、测试、调试符号、SwiftPM 缓存或自带运行时。运行 `dist/蛋蛋翻译.app` 或已安装的 `/Applications/蛋蛋翻译.app`；本机自签名不等于 Apple 公证，不做对外发布、自动更新或登录自启动。运行时不驻留后台定时器、不预热网络；关闭弹窗后除系统事件外无主动工作。

## Verification

真实双接口验证已由用户在本机通过（见“已确认事实”）；本轮未重复调用付费接口。离线路由回归、真实 AppKit 窗口（隔离网络/钥匙串）、打包签名、独立进程快捷键冲突与物理内存观测已完成；具体证据、启动测量失败原因及自动化权限限制见 [README 的已执行验收](README.md#已执行验收)。以下保留全部验收规格，未执行项不作为已通过项目。

### A. 开发前硬门槛（对应步骤 1）

1. 用户开通阿里云机器翻译通用版，准备仅授权 `alimt:TranslateGeneral`、`Resource: "*"` 的 RAM 用户长期 AccessKey ID/Secret；另准备中国内地百炼 API Key，确认两个账户状态允许调用。仅在自己的交互终端隐藏输入三项凭据，不向聊天或仓库粘贴。可用上述环境变量，也可直接使用探针隐藏输入；不使用主账号 AccessKey，不增加 STS 管理。
2. 先执行 `swift run translation-probe --self-check`，通过后执行 `swift run translation-probe`。`alibabaSignatureSelfCheck()` 核对 [官方 V3 签名向量](https://help.aliyun.com/en/sdk/product-overview/v3-request-structure-and-signature)：`POST /`，canonicalQuery 为 `ImageId=win2019_1809_x64_dtc_zh-cn_40G_alibase_20230811.vhd&RegionId=cn-shanghai`，body 为空；headers 为 `host:ecs.cn-shanghai.aliyuncs.com`、`x-acs-action:RunInstances`、`x-acs-version:2014-05-26`、`x-acs-date:2023-10-26T10:22:32Z`、`x-acs-signature-nonce:3156853299f313e23d1673dc12e1703d`、`x-acs-content-sha256:空 body 的 SHA256`，不含 content-type；ID 为 `YourAccessKeyId`，secret 为 `YourAccessKeySecret`。期望 canonical SHA256 为 `7ea06492da5221eba5297e897ce16e55f964061054b7695beedaac1145b1e259`，期望签名为 `06563a9e1b43f5dfe96b81484da74bceab24a1d853912eee15083a6f0f3283c0`。这些仅是公开示例，不是可用凭据；探针只输出自检结果，不打印签名。
3. 观察阿里云机器翻译和精确 `qwen-mt-flash` 各两种方向均 HTTP 2xx、无服务错误、译文语义正确，保存不含密钥的输出。中文结果应表达“你好，世界”，英文结果应表达 “Hello, world”；标点、大小写和同义表达可不同。必须报告实际请求 model，不用其他模型的成功代替 Flash 验证。
4. 任一真实调用失败就停止应用开发，报告已通过的项目、精确失败类别和下一步账户/网络操作，不另测其他模型充当通过。没有环境变量中可用凭据、用户尚未本地输入时，只能交付可执行探针及“未验证”状态，不能把整个 app 宣布完成。

### B. 离线回归（网络客户端和调用边界）

在步骤 1 编写客户端时同步加入 `Tests/TranslationCoreTests/TranslationClientTests.swift`；在步骤 3 完成时增加 `Tests/DandanTests/TranslationRoutingTests.swift`，相应 test targets 分别依赖 TranslationCore、Dandan。执行 `swift test`。采用 XCTest 和每个测试自有 URLSession/URLProtocol stub，不触网、不共享可变 stub 状态；测试关注以下消费行为，不测试控件文案或源码文本：

- `alibabaSignatureSelfCheck()` 官方 V3 向量正确；原文 `C++ & 你好\n50% = 好` 经实际请求 formData 编码再解码完全保持原样，覆盖 `+ & % =` 和换行，验证五字段、无 query、headers 和签名使用精确编码 body 的 SHA256。
- 阿里顶层 `Code=200`、`Data.Translated` 成功提取并保留换行；HTTP 200 下业务失败仍抛错（覆盖 `10009/10010/10013`），OpenAPI 字符串错误码得到脱敏说明；HTTP 500、坏 JSON、缺失 Data、空译文和旧包装不能当成功。验证 5000 UTF-16 单元可发送、5001 本地拒绝且零请求，含 emoji 以 UTF-16 而非字符或 Unicode scalar 计数；缺凭据、空输入均零请求。
- Qwen 非 2xx 错误、空 choices 和 `finish_reason=length` 不被当成功；有效响应提取实际译文。
- 主 actor 创建 controller，注入隔离 URLSession、测试凭据及词典查询。验证词典命中零联网、未收录仅一次机翻、词库故障需显式恢复、句子直接机翻、AI 独立发送原文、缺凭据及重复提交边界。独立临时 SQLite 覆盖多义内容、原形缺失/循环、大小写与撇号、空释义、只读访问、SQL 特殊输入及坏库分类；不依赖用户系统词典或真实钥匙串。
- 同一原文先阿里云机器翻译成功再 AI 失败，机翻译文区内容和来源保持不变，AI 错误单独可见；再 AI 成功后，两个译文区同时显示各自结果。请求中再次触发按钮不能增加请求数。以上是消费可见的计费与状态边界，不用“仅未抛异常”代替断言。

### C. 真实 app 冒烟（对应步骤 2–5）

执行 `bash scripts/package-app.sh`、`codesign --verify --strict dist/蛋蛋翻译.app`、`open dist/蛋蛋翻译.app`。安装后还须核验 `/Applications/蛋蛋翻译.app` 的签名、内容与实际运行路径。在本机实际 GUI 上验证，不以测试替代：

| 操作 | 必须观察到的结果 |
| --- | --- |
| 新进程启动、尚未点击 | 只有菜单栏图标，无 Dock 图标、无弹窗、无接口请求 |
| 点击图标 | 弹窗紧贴图标下方，输入框立即可输入，界面支持系统深浅色 |
| 另一应用前台时按 ⌃⌥⌘T | 打开同一个弹窗并聚焦输入；连续按不闪烁关闭；无辅助功能/输入监控授权请求 |
| Esc/点击外部，再次打开 | 弹窗收起后仍可重开；当前内容保留；中文输入法和 ⌘V 正常 |
| 输入 `The meeting starts at nine.`，等待片刻 | 不自动请求、不显示自动译文；状态标签显示判定方向“英文 → 中文” |
| 输入中文原文 | 判定方向显示“中文 → 英文” |
| 对上述完整句子点击翻译或 ⌘↩ | 仅机翻请求，结果标明阿里云来源；无需切换模式 |
| 已有机器翻译结果时点击 AI 翻译 | 这时才发精确 `qwen-mt-flash` 请求；机翻译文区原样保留，AI 译文区显示结果，来源 Qwen-MT-Flash，两结果同时可见 |
| 清空 Qwen 凭据后使用阿里云机器翻译/再点 AI | 阿里云机器翻译可用；AI 明确提示缺凭据，既不请求 Qwen，也不改调阿里云机器翻译 |
| 暂时使用无效阿里云 AccessKey Secret、点机器翻译 | 出现签名/认证错误，不发生 Qwen 请求；验后恢复原凭据 |
| 从无结果时 AI 直接翻译 | 无需先调用阿里云机器翻译；发送原文，返回自动判定方向的结果 |
| 输入 `bank`、`temporary`、`take off` 并点击翻译 | 离线展示库内多义释义，不调用网络；来源为 ECDICT |
| 输入 `gave` 并点击翻译 | 保留该词释义并追加 `give` 原形释义，不递归扩展 |
| 英文候选未收录 / 词库读取故障 | 前者继续机翻；后者提示错误，仅显式点击恢复按钮才机翻 |
| 关闭弹窗/退出重开进程 | 同进程保留内容，重启不保留原文/译文；凭据仍可从钥匙串读取 |

使用 Instruments 的 Network 模板观察两域名的请求发生时机，不能仅凭结果标签推断“没有请求 AI”。用现有 UI 自动化权限或人工实际操作，截图时不包含凭据；如果执行环境无法操控 AppKit，就让用户按上述表在本机操作并记录结果，不能伪称看过 UI。多屏时按可见图标的实际 anchor 验证位置；菜单栏自动隐藏时先显露图标再验证，不把显示在主屏中央当通过。修改/清空真实凭据的场景须由用户确认已安全保留原值并能够重新录入；否则只跑隔离测试，不覆盖钥匙串现有值，并将该 GUI 场景标为未执行。

快捷键冲突用一次性独立小进程先独占同一组合，再启动 app：应出现注册失败提示，图标仍可打开；结束占用进程并重启 app 后恢复。不要修改用户已有全局快捷键。

### D. 小巧、内存和启动速度的实测

- 只测 Release 包，关闭 debugger，排除首次钥匙串授权时间。执行 `du -sk dist/蛋蛋翻译.app` 记录实际 KiB；检查包内仅可执行文件、配置与正式资源，不包含开发依赖。
- 打开 app，隐藏弹窗空闲 30 秒，用 Activity Monitor 记录 Memory 与 CPU；完成两种翻译后再隐藏空闲 30 秒记录同样数据。记录物理内存口径，不能拿虚拟地址空间或编译器进程算 app 内存。连续打开/关闭 20 次后复测，确认没有每次创建一份 controller/session 导致的持续增长。
- 本机已确认存在 Instruments `App Launch`、`Activity Monitor`、`Allocations`、`Network` 模板。启动测量使用 `xcrun xctrace record --template 'App Launch' --time-limit 5s --output /tmp/Dandan-Launch-1.trace --launch -- "$PWD/dist/蛋蛋翻译.app/Contents/MacOS/Dandan"`；若该输出路径已存在，使用尚不存在的数字后缀，不覆盖旧记录。每次先退出被测 app，做 5 次独立进程启动并从 trace 读取到菜单栏可交互阶段的时间，报告中位数，说明这不是重启系统后的冷缓存测试。若模板不能标出菜单栏可交互点，使用 Instruments 时间线与屏幕录制关联，不用 `open` 命令返回时间冒充启动时间。
- 初始工程目标：包体 ≤10 MiB、菜单栏可交互启动中位数 ≤1 秒、翻译后隐藏空闲内存约 ≤60 MiB、稳态 CPU 接近 0%。这些是待实测的目标，不是已验证承诺；偏离时用 Allocations/Time Profiler 判断是否由应用重复分配、常驻工作或启动期 I/O 导致，修正应用问题后再报告数值。若剩余差异来自系统框架基线，明确报出实际值与口径，不隐藏差异或追加重型优化框架。

## Assumptions & contingencies

- 用户确认的产品选择：中英互译、方向按原文自动判定（不提供语言选择控件）、手动阿里云机器翻译、Qwen 中国内地、两服务结果并存显示；AI 模型固定为 `qwen-mt-flash`。任一接口验证失败都停在最小验证阶段，排除具体原因后才重新执行同一探针，不换模型绕过门槛。
- 两个接口的真实可用性已经用户本机验证；助手不读取或要求用户发送真实凭据。正式 app 由用户自行在设置页录入，保存到本机钥匙串；自动化验收使用隔离 session 和测试凭据，不覆盖用户已有钥匙串项。
- 目标为本机 Apple Silicon、自用、本机证书签名；默认快捷键 ⌃⌥⌘T，用户已确认可在设置修改。Intel 包、其他翻译目标及对外发布不在当前范围。
- 用户已确认始终锚定菜单栏图标：图标实际不可见且系统无法定位时，先显露菜单栏再用快捷键；不主动改系统菜单栏设置，不增加替代浮窗。

