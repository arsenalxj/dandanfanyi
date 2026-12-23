#pragma once
// Windows 采集层：全局热键（RegisterHotKey）、纯 UIA 划词、鼠标划词浮标、全屏框选与 WinRT 本地 OCR
#include <windows.h>
#include <array>
#include <optional>
#include <functional>
#include <memory>
#include "../core/core.hpp"
#include "services.hpp"

namespace dandan {

// 主窗口与采集模块之间约定的内部自定义消息与定时器 ID
constexpr UINT kDandanMsgOrbPrecheck = WM_APP + 0x231;
constexpr UINT kDandanMsgOrbClicked = WM_APP + 0x232;
constexpr UINT kDandanMsgOutsideClick = WM_APP + 0x233;
constexpr UINT_PTR kDandanTimerOrbLifecycle = 0x9111;
constexpr UINT_PTR kDandanTimerOrbEntrance = 0x9112;

// 三组独占全局热键：失败保留旧键，恢复默认先全部试注册再原子切换
class HotKeyController {
public:
    explicit HotKeyController(HWND messageHwnd);
    ~HotKeyController();

    bool initialize(const HotKeyShortcut& toggle, const HotKeyShortcut& selection, const HotKeyShortcut& screenshot);
    bool apply(HotKeyAction action, const HotKeyShortcut& desired); // 返回 false 表示冲突或系统占用，旧键不变
    bool restoreDefaults();
    bool replaceAll(const std::array<HotKeyShortcut, 3>& desired,
                    const std::array<bool, 3>& active = {true, true, true});

    HotKeyShortcut current(HotKeyAction action) const { return current_[static_cast<int>(action)]; }
    bool isRegistered(HotKeyAction action) const { return ids_[static_cast<int>(action)] != 0; }
    std::optional<HotKeyAction> actionForId(WPARAM id) const;

private:
    using Bindings = std::array<HotKeyShortcut, 3>;
    bool registerId(int id, const HotKeyShortcut& sc);
    void unregisterId(int id);
    static unsigned int toWinModifiers(uint32_t mods);

    HWND hwnd_ = nullptr;
    Bindings current_{};
    std::array<int, 3> ids_{}; // 逻辑动作 → 已占用的物理 ID，0 表示未注册
    static constexpr int kIds[] = {0x4451, 0x4452, 0x4453, 0x4461, 0x4462, 0x4463};
};

struct CaptureOutcome {
    enum class Status { ok, none, passwordProtected, timeout, changed };
    Status status = Status::none;
    std::string text; // UTF-8
    std::wstring sourceProcessExe; // 小写文件名（如 code.exe）
};

// 纯 UIA 选区读取：后台线程执行 UIA，超时后晚到结果自动丢弃；回调通过 poster 在主线程执行且仅一次
void captureSelectionAsync(MainThreadPoster poster,
                           std::function<void(CaptureOutcome)> callback,
                           int timeoutMs = 3500);

// 鼠标划词浮标（默认关闭；只在开启且非排除应用时监听拖拽；绝不安装键盘钩子）
class SelectionOrbController {
public:
    explicit SelectionOrbController(HWND mainHwnd, MainThreadPoster poster);
    ~SelectionOrbController();

    void setEnabled(bool enabled, const SettingsStore& settings);
    void stop();
    void hideOrb();
    bool isOrbVisible() const;
    void refreshExclusions(const SettingsStore& settings);

    void confirmOrbSelection(std::function<void(CaptureOutcome)> callback);

    // 透传 lParam 中的代次；有效点击返回 false，由主窗口发起复核。
    bool handleAppMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    bool handleTimer(UINT_PTR timerId); // kDandanTimerOrb* 时返回 true

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// 全屏截图框选 + WinRT OCR：像素在内存流转 SoftwareBitmap，不落临时 PNG 文件
class ScreenshotOcrController {
public:
    enum class Status { success, cancelled, captureFailed, tooSmall, tooLarge, noLanguage, failed, empty, timeout };
    using CompleteCallback = std::function<void(Status, const std::string& textUtf8)>;

    explicit ScreenshotOcrController(MainThreadPoster poster);
    ~ScreenshotOcrController();

    void start(std::function<void()> onRecognizing, CompleteCallback onComplete);
    void cancel(); // 主动中止并丢弃回调；框选时按 Esc 则回调 cancelled

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace dandan
