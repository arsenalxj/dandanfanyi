# 蛋蛋翻译 Windows 版（Win11 x64）

原生 C++20 + Win32 + Direct2D/DirectComposition 实现，零第三方运行时依赖（词库使用系统 `winsqlite3.dll`，网络使用系统 WinHTTP，OCR 使用系统 WinRT `Windows.Media.Ocr`）。视觉与动效参数对齐仓库当前 macOS V2「无界行笺」实现。

方案与像素/动效对照规格见上级目录 `plans/PLAN_WINDOWS.md`。

## 本地构建（Visual Studio 2022 + Windows 11 SDK）

```powershell
cmake -S windows -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

产物：`build/Release/Dandan.exe`（静态链接 MSVC 运行时 `/MT`）。

离线回归包含核心和 Windows 原生组件测试。要在空闲的 Windows 11 交互桌面实测，请先正常退出蛋蛋翻译，确保已安装 Edge，并将下列便携资源放在被测程序旁：

```powershell
cmake --build build --config Release --target desktop_tests
build/Release/desktop_tests.exe (Resolve-Path dist/Dandan/Dandan.exe).Path
```

只对支持 `--offline` 的本次构建运行桌面测试。测试临时使用鼠标和键盘，使用独立 Edge 配置与临时偏好，不读取凭据、不请求在线翻译；未启用中文输入法或只有一块屏幕时，对应场景会明确报告跳过。`Dandan.exe --offline` 也可用于仅查本地词典和识别截图。

## 便携打包目录结构

把以下文件放在同一目录即可直接运行（无需安装）：

- `Dandan.exe`
- `ECDICT.sqlite`（来自 `Sources/Dandan/Resources/ECDICT.sqlite`）
- `BrandIcon.png`
- `ECDICT-LICENSE.txt`、`ECDICT-SOURCE.json`

## GitHub Actions 打包发布

工作流：`.github/workflows/build-windows.yml`

- 推送 `feat/windows` 分支：运行 MSVC 构建、离线单元测试与打包，上传 `Dandan-Windows-x64` Actions 构件（不自动发 Release）。
- 推送 `win-v*` 标签：自动创建或更新同名 GitHub Release 并上传 `Dandan-Windows-x64.zip`。
- 手动触发（`workflow_dispatch`）：输入 `release_tag`（如 `windows-v1.0.0`）即构建并发布到该 Release；留空 `release_tag` 则只构建测试与上传构件。

## 平台差异（已定稿）

- 快捷键映射：窗口内 `Ctrl+Enter` 主翻译（普通 `Enter` 也主翻译，`Shift+Enter` 换行）、`Ctrl+Shift+Enter` AI 翻译、`Ctrl+Shift+C` / `Ctrl+Alt+C` 复制、`Ctrl+L` 翻转方向、`Ctrl+P` 置顶、`Ctrl+[` / `Ctrl+]` 历史。默认全局热键 `Alt+Shift+T/D/S`。
- 划词严格只读 UIA 选区，不模拟复制、不读写剪贴板；无选区提示 `未检测到选区`。
- 设置页隐藏 macOS 专属的辅助功能/屏幕录制权限行及权限重启按钮，不显示登录自启批准提示（Windows 用注册表 Run 键即时生效）。
- 截图 OCR 像素在内存中直接封装为 WinRT `SoftwareBitmap` 识别，不落临时 PNG 文件；仅将识别出的文字送主翻译，不上传图片。
