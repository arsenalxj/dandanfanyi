# 蛋蛋翻译

原生 macOS 自用菜单栏翻译工具。执行计划见 [menubar-translator-plan.md](menubar-translator-plan.md)。

已实现可自用的原生 AppKit 菜单栏 app，采用已确认的极简方向 C；共享网络客户端与探针保留供独立验证。默认阿里云机器翻译通用版（`TranslateGeneral`），AI 仅显式调用 Qwen-MT-Flash，不自动重试或切换服务/模型。真实双接口与样例语义已经用户在本机验证通过。

## 打包与使用

```sh
bash scripts/package-app.sh
open dist/Dandan.app
```

- 本机 arm64、macOS 14+；生成物仅更新 `dist/Dandan.app`，使用 ad-hoc 签名，不发布、不覆盖 Applications。可自行把 app 拖入 Applications。
- 启动只有菜单栏“蛋蛋翻译”图标，不显示 Dock 图标或窗口，也不读钥匙串或调用接口。点击图标在其下方打开弹窗；固定快捷键 **⌃⌥⌘T** 打开/聚焦，连续按不会关闭。打开翻译页时自动聚焦并全选已有原文，可直接输入覆盖；从设置返回同样全选。Esc 或外部点击收起；内容在同一进程保留，退出后原文与译文不保留。
- 首次打开且无凭据时显示设置页：填写机器翻译 RAM AccessKey ID / Secret 和百炼北京 API Key。三项均隐藏输入，整条凭据原子保存到本机钥匙串，不写配置文件、不同步到 iCloud。可只配置一种服务；清空字段并保存可移除旧值。读取/保存失败会明确提示，保存失败不丢输入。
- 没有中英选项：原文含汉字（含繁体和 Unicode 扩展汉字）译为英文，否则译为中文；混合文本也按此规则。界面只展示判定方向，输入不会自动请求。不是独立的语言识别网络服务。
- **机器翻译**按钮或输入区 **⌘↩** 只调用机器翻译；普通 Enter 换行，输入法组合期间不触发翻译。**AI 翻译**只由按钮调用，发送原文，不需要先机翻。
- 机翻结果区恒定显示，AI 结果区仅在本次原文下有译文或错误时出现；两者上下独立、高度各自贴合内容，译文区最大 240pt，超过后独立滚动；新结果从顶部显示，保留译文本身的段落与空行。弹窗宽度 420pt、高度下限 480pt，随结果按需增高，清空结果后缩回下限；切到设置页固定使用 480pt，返回翻译页恢复结果所需高度。新请求只更新自己的区域。失败保留已有成功结果并显示错误；修改原文清空两个区域。请求中禁用编辑、设置和两个翻译按钮，避免重复计费；隐藏弹窗不会取消已经点击发起的请求，退出会取消。
- 快捷键独占注册。冲突时显示错误码，仍可用菜单栏图标，不静默换键；app 不主动申请辅助功能或输入监控权限。
- 重打包后系统可能再次询问钥匙串授权，按系统提示处理；不要使用主账号 AccessKey 或在聊天发送凭据。

原型参考位于 `designs/dandan-translator/`；用户指定的设计 skill 位于 `skills/baoyu-design`，二者均不进入 app 包。


## 开发前真实验证

前提：Xcode / Swift 6、macOS 14+；在阿里云开通机器翻译通用版，准备仅授权 `alimt:TranslateGeneral` 的 RAM 用户 AccessKey ID / Secret；百炼另准备中国内地（北京）API Key，账户允许调用 `qwen-mt-flash`。机器翻译使用杭州端点，百炼使用北京端点；两种凭据不能混用，不使用主账号 AccessKey。

RAM 最小权限策略可设置为：

```json
{
  "Version": "1",
  "Statement": [{"Effect": "Allow", "Action": "alimt:TranslateGeneral", "Resource": "*"}]
}
```

接口和长度依据：[机器翻译调用说明](https://help.aliyun.com/zh/machine-translation/support/faq-about-api-calls)、[TranslateGeneral 元数据](https://api.aliyun.com/meta/v1/products/alimt/versions/2018-10-12/apis/TranslateGeneral/api.json)。默认使用 `SourceLanguage=auto`，目标 `zh/en`，单次最多 5000 个 UTF-16 单元（例如一个常见 emoji 计 2），不自动截断或拆分。

在自己的 Terminal 中运行：

```sh
cd /Users/arsenalxj/Documents/ai/dandan
swift run translation-probe
```

缺少配置时程序依次询问机器翻译 RAM AccessKey ID、AccessKey Secret、百炼 API Key，三项均隐藏输入、不保存；不要把凭据发送到聊天、写进命令行或仓库。如果已经在本机安全配置 `ALIBABA_CLOUD_ACCESS_KEY_ID`、`ALIBABA_CLOUD_ACCESS_KEY_SECRET`、`DASHSCOPE_API_KEY`，程序优先读取它们。非交互环境缺凭据直接退出，不等待输入。

程序先执行离线签名自检，然后串行发起四次真实请求：

| 服务 | 原文 | 目标语言 |
| --- | --- | --- |
| 阿里云机器翻译 | `Hello, world!` | 中文 |
| 阿里云机器翻译 | `你好，世界！` | 英文 |
| Qwen-MT-Flash | `Hello, world!` | 中文 |
| Qwen-MT-Flash | `你好，世界！` | 英文 |

请求会消耗真实账户额度；任一次失败立即停止，不自动重试。输出服务、方向、HTTP 状态、耗时、Qwen 请求/响应模型以及短样例译文，不输出凭据或原始响应体。

四次均成功后，还需人工确认中文表达“你好，世界”、英文表达“Hello, world”，目标语言及语义正确。退出码 0 仅代表响应合同满足，不代表翻译质量已人工确认。只有这项门槛通过后，才继续开发菜单栏 app。可将不含密钥的验证输出提供给开发助手继续执行。

退出码：`0` 自检或四请求成功；`1` 签名自检或真实请求失败；`2` 凭据缺失、输入结束或参数无效。

## 离线检查

```sh
swift test
swift run translation-probe --self-check
```

`--self-check` 复用真正客户端的阿里云 V3 `ACS3-HMAC-SHA256` 签名逻辑，核对官方固定向量，不读取密钥、不发请求。离线测试通过 URLProtocol 隔离网络，覆盖精确表单字节与签名、完整多行译文、HTTP 与业务错误、5000 UTF-16 边界、Qwen 截断、本地输入校验及错误脱敏；应用回归额外覆盖自动方向、原文路由、双结果并存、失败隔离、部分凭据、输入法组合与请求互斥，以及原文全选覆盖、双译文高度适配、顶部对齐、超限滚动复位和清空后缩回，不调用付费接口、不改真实钥匙串。

## 已执行验收

- `swift test`：19 项 XCTest 全部通过（9 项客户端、7 项原生界面路由、3 项结果区交互与布局）。本轮同源 AppKit 弹窗冒烟（隔离 URLSession，不读写钥匙串）确认打开全选、重新打开后输入覆盖、三行译文无额外顶部空白、双长译文区各封顶 240pt、弹窗随内容增高及清空后恢复 480pt；已检查单词、中等文本、双长文本的渲染截图。
- 本轮 `bash scripts/package-app.sh` 生成 `dist/Dandan.app`（arm64 Release），`codesign --verify --strict` 通过；未覆盖 Applications、未发布。
- 同一套 AppKit 源码的原生窗口冒烟（隔离 URLSession、独立随机 service 钥匙串）：首次设置、原子保存/读取/部分清除、输入零请求、机翻单请求、AI 显式请求、双结果、Esc、开关 20 次保持内容、浅/深色绘制通过；测试钥匙串项已删除，未覆盖真实凭据。
- 原生窗口坐标确认弹窗在图标下方。Carbon 事件验证重复打开不关闭；独立进程占用组合时返回 `-9878`，完整 app 提示冲突且图标入口仍可用，占用结束后可重新注册。
- 正式 Release 启动并空闲 30 秒：物理内存 12.0 MiB、峰值 12.3 MiB，CPU 采样 0.0%；隔离网络原生冒烟完成双翻译、开关 20 次并隐藏空闲 30 秒（不含截图）物理内存 43.7 MiB、峰值 102.7 MiB。物理内存来自 `vmmap`，不是 RSS/虚拟地址空间；后者不是正式 app 的真实接口负载。
- 启动 `App Launch` 已尝试，但记录目标被 SIGKILL、命令退出 54，未取得可靠菜单栏可交互时点；不报告启动中位数或承诺 ≤1 秒。

验证限制：当前未授权 UI 自动化，没有执行跨应用的真实物理键盘快捷键、中文输入法真实候选选择、多屏/自动隐藏菜单栏或正式 app 内的付费接口调用；这些由本机使用时确认。真实接口已有用户提供的四次成功输出，本轮没有重复消费额度。
