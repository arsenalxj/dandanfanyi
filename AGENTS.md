# 蛋蛋翻译

原生 macOS 自用菜单栏翻译工具；主入口对英文短词、短语优先查询 ECDICT 离线词库，未收录时继续阿里云机器翻译通用版（TranslateGeneral）；中文和明显句子直接机翻。词库读取失败时提示用户，只有显式点击才继续机翻。Qwen-MT-Flash 仅由用户点击触发。

## 开发与验证
- Swift 6 / SwiftPM，macOS 14+，零第三方运行时代码依赖；使用系统 SQLite 和 ECDICT 词典数据。
- `swift test`：离线回归，不调用真实接口。
- `swift run translation-probe`：交互式双接口验证；缺失密钥时隐藏输入。消耗真实账户额度，严禁输出或提交密钥。
- `bash scripts/package-app.sh`：构建 arm64 Release 并生成 `dist/蛋蛋翻译.app`，复用本机 `Frog Local Code Signing` 自签名证书；缺少证书时报错，不退回 ad-hoc。打包不自动安装；安装到 Applications 需当次授权。
- 执行规格：`menubar-translator-plan.md`。真实双接口验证通过前，不开发 AppKit 界面。

## 目录
- `Sources/TranslationCore`：探针与 app 共用的网络实现。
- `Sources/TranslationProbe`：开发前接口探针，不装进 app。
- `Tests/TranslationCoreTests`：隔离网络的离线行为测试。
- `Sources/Dandan`：原生 AppKit 界面、钥匙串与全局快捷键；Swift 文件按功能命名，运行时逻辑不放入打包脚本。
- `Sources/Dandan/Resources`：随 app 分发的 ECDICT 只读数据库 `ECDICT.sqlite`、来源元数据及许可证；由 `scripts/build-dictionary.py` 固定版本生成，替换词库时同步移除旧资源。`BrandIcon.png` 为标题栏使用的应用图标缩略图，由 `Packaging/AppIcon.png` 缩放生成。
- `Tests/DandanTests`：不使用真实凭据、不改用户钥匙串的方向、双结果和请求边界回归。
- `Packaging`：app 包配置；`scripts`：可重复打包脚本；无效配置与过期脚本随对应功能一起清理。
- `designs/dandan-translator-redesign/Dandan Interactive.html`：已确认的 B「玻璃工作台」界面参考；正式界面不包含样例切换或演示提示。原型不装进 app；`skills/baoyu-design` 为用户指定设计技能。
- `.build`、`dist` 放构建产物，不将凭据、原文、译文或临时日志加入仓库。`dist/install-backup/<时间戳>/` 保存改名或安装前的旧包，按原名保留，确认不再需要回滚后清理。

所有说明使用中文。不自动重试、不自动调用 AI、不自动更换模型。保留用户已有文件，不执行 Git 提交或推送。
