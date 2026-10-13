# 蛋蛋翻译

原生 macOS 自用菜单栏翻译工具；默认阿里云机器翻译通用版（TranslateGeneral），Qwen-MT-Flash 仅由用户点击触发。

## 开发与验证
- Swift 6 / SwiftPM，macOS 14+，零第三方依赖。
- `swift test`：离线回归，不调用真实接口。
- `swift run translation-probe`：交互式双接口验证；缺失密钥时隐藏输入。消耗真实账户额度，严禁输出或提交密钥。
- `bash scripts/package-app.sh`：构建 arm64 Release 并生成本机 ad-hoc 签名的 `dist/Dandan.app`；不发布、不覆盖 Applications。
- 执行规格：`menubar-translator-plan.md`。真实双接口验证通过前，不开发 AppKit 界面。

## 目录
- `Sources/TranslationCore`：探针与 app 共用的网络实现。
- `Sources/TranslationProbe`：开发前接口探针，不装进 app。
- `Tests/TranslationCoreTests`：隔离网络的离线行为测试。
- `Sources/Dandan`：原生 AppKit 界面、钥匙串与全局快捷键；Swift 文件按功能命名，运行时逻辑不放入打包脚本。
- `Tests/DandanTests`：不使用真实凭据、不改用户钥匙串的方向、双结果和请求边界回归。
- `Packaging`：app 包配置；`scripts`：可重复打包脚本；无效配置与过期脚本随对应功能一起清理。
- `designs/dandan-translator`：已确认的极简交互原型，作为界面参考，不装进 app；`skills/baoyu-design` 为用户指定设计技能。
- `.build`、`dist` 仅放可重新生成的构建产物；不将凭据、原文、译文或临时日志加入仓库。

所有说明使用中文。不自动重试、不自动调用 AI、不自动更换模型。保留用户已有文件，不执行 Git 提交或推送。
