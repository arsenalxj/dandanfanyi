#pragma once
// 应用主控制器：串接浮窗视图、设置三栏、词库、网络、历史、快捷键、划词、浮标、截图 OCR 与凭据
#include <windows.h>
#include <shellapi.h>
#include <memory>
#include <string>
#include "../core/core.hpp"
#include "../platform/services.hpp"
#include "../platform/capture.hpp"
#include "../ui/main_window.hpp"
#include "../ui/views.hpp"

namespace dandan {

inline constexpr UINT kMsgShowExisting = WM_APP + 0x403;

class AppController {
public:
    AppController();
    ~AppController();
    AppController(const AppController&) = delete;

    bool initialize(HINSTANCE inst, bool offline = false);
    void runMessageLoop();
    void quitApp();

private:
    enum class RecoveryKind { None, MachineOnly, OpenServices };

    static constexpr UINT kMsgTrayCallback = WM_APP + 0x300;
    static constexpr UINT kMsgRunMainTask = WM_APP + 0x401; // 跨线程投递 std::function 到主线程执行
    static constexpr UINT_PTR kTimerInstantLookup = 0x9001; // 180ms 单次防抖查词
    static constexpr UINT_PTR kTimerFocusCheck = 0x9005;     // 窗口可见期间的失焦自动收起检查（仅可见时启用）
    static constexpr UINT_PTR kTimerOcr = 0x9006;
    static constexpr UINT_PTR kTimerTrayRetry = 0x9007;
    static constexpr UINT kOcrTimeoutMs = 10000;

    HWND hwnd() const { return window_.hwnd(); }
    void wireCallbacks();

    // 浮窗显示/隐藏与定位
    void toggleTrayPanel();
    void toggleHotkeyPanel();
    void presentPanel(PlacementKind kind, bool activateAndFocus, const RECT* restore = nullptr);
    void closePanel();
    void finishSelection(uint64_t generation, CaptureOutcome outcome);
    void requestSelection(bool fromOrb);
    void invalidateSelection();
    void abandonCapture();
    void togglePin(bool fromShortcut);
    void applyPinStyle();
    void setPassiveSource(HWND source);
    void releasePassiveEscape();
    static void CALLBACK foregroundChanged(HWINEVENTHOOK hook, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    void updatePanelHeightAnimated(float preferredDip, bool animate);
    float currentMaxPanelHeightDip() const;
    void startFocusTimerIfNeeded();
    void stopFocusTimerIfNeeded();

    // 设置页
    void showSettings(size_t tab);
    void leaveSettings();
    void backToTranslate();
    void selectSettingsTab(size_t tab);
    void syncSettingsModelFromState();
    void syncChildLayoutNow();

    // 状态与翻译状态机（复刻 Mac TranslationViewController）
    bool awaitingConfirmation() const { return session_.needsExternalConfirmation && !settings_.privacyNoticeShown(); }
    bool isPrimaryStale() const { return session_.primary.has_value() && session_.primary->version != session_.version; }
    bool canCopyPrimary() const { return session_.primary.has_value() && session_.primary->version == session_.version; }
    bool canCopyAi() const { return session_.ai.has_value() && session_.ai->version == session_.version; }

    void refreshUI(bool animateHeight = true);
    void onSourceChanged();
    void onCompositionStateChanged();
    void scheduleInstantLookup();
    void runInstantLookup();
    void translatePrimary() { translateService(1, true); }
    void translateQwen() { translateService(2, false); }
    void translateMachineOnly();
    void translateService(int service, bool lookupFirst);
    void cancelPendingWork();
    void cancelTranslation();

    void acceptExternalText(const std::string& textUtf8);
    void flipDirection();
    void mergeSourceLines();
    void clearSource();
    void moveHistory(bool forward);
    void handleStatusAction();
    bool writeClipboardText(const std::wstring& text);

    // 划词、浮标与截图 OCR
    void triggerScreenshotOcr();
    void applyOcrOutcome(ScreenshotOcrController::Status status, const std::string& textUtf8 = {});

    // 快捷键与录制
    bool handleKeyDown(uint32_t vk, bool ctrl, bool alt, bool shift);
    bool handleRecordingKey(uint32_t vk, bool ctrl, bool alt, bool shift);
    void beginRecording(HotKeyAction action);
    void stopRecording(bool keepConflictMessage);
    void applyRecordedShortcut(const HotKeyShortcut& sc, HotKeyAction target);
    void handleGlobalHotKey(WPARAM hotKeyId);
    void refreshHotkeyStatusLabels();
    void finishHotkeyChange(bool registered, const wchar_t* conflict);
    void reportSave(bool ok);

    // 凭据服务页
    void loadCredentialsNow();
    void saveServiceCredentials(int service);
    void persistCredentials(const Credentials& next, bool isMachine, bool removing);
    void credRequestRemoval(int service);
    void credConfirmRemoval(int service);
    void credCancelRemoval(int service);

    // 排除应用与偏好
    void showAddExcludedMenu();

    void addTrayIcon();
    void removeTrayIcon();
    void updateTrayTooltip();
    void onTrayCallback(LPARAM lParam);
    static void postToMain(HWND h, std::function<void()> fn);

    HINSTANCE inst_ = nullptr;
    bool offline_ = false;
    std::wstring exeDir_, dbPath_, brandPath_;

    MainWindow window_;
    std::unique_ptr<Canvas> measureCanvas_;
    MainView mainView_;
    SettingsView settingsView_;
    bool showingSettings_ = false;
    float translationHeightDip_ = 268.0f;
    float settingsHeightDip_ = 460.0f;

    MainThreadPoster poster_;
    SettingsStore settings_;
    CredentialStore credStore_;
    Credentials credentials_;
    bool credentialsReady_ = false;
    std::wstring credLoadError_;
    LoginItem loginItem_;
    LocalDictionary dictionary_;
    std::unique_ptr<WinHttpClient> http_;
    std::unique_ptr<HotKeyController> hotkeys_;
    std::unique_ptr<SelectionOrbController> orb_;
    std::unique_ptr<ScreenshotOcrController> screenshot_;

    bool hotkeyConflict_[3] = {false, false, false};
    bool isPinned_ = false;
    bool suppressAutoClose_ = false;
    HWND passiveSource_ = nullptr; // 非激活展示期间保留前台的来源窗口
    bool passiveEscapeRegistered_ = false;
    HWINEVENTHOOK foregroundHook_ = nullptr;
    static inline thread_local AppController* passiveOwner_ = nullptr;
    bool prevLeftDown_ = false;

    // 会话与请求状态
    Session session_;
    SessionHistory history_;
    bool isComposing_ = false;
    int activeService_ = 0; // 0 无，1 阿里云，2 Qwen
    uint64_t activeRequestToken_ = 0;
    std::shared_ptr<WinHttpRequest> activeRequest_;
    uint64_t selectionGeneration_ = 0;
    bool readingSelection_ = false;
    bool compactExternal_ = false;
    bool confirmAi_ = false;

    RecoveryKind recovery_ = RecoveryKind::None;
    uint64_t recoveryVersion_ = 0;
    std::wstring statusMessage_;
    std::wstring detailedError_;

    // 选区快照（用于判断全选替换外部文本以解除首次确认）
    size_t lastObservedSelLen_ = 0;
    size_t lastObservedSourceUtf16Len_ = 0;

    // 框选和识别只临时遮住原会话，成功后才替换草稿。
    bool captureInProgress_ = false;
    ULONGLONG ocrDeadline_ = 0;
    bool hadWindowBeforeCapture_ = false;
    bool settingsBeforeCapture_ = false;
    size_t tabBeforeCapture_ = 0;
    RECT rectBeforeCapture_{};

    // 设置页快捷键冲突临时文本
    std::wstring recordConflictMessage_;
    std::optional<HotKeyAction> recordingAction_;

    // 凭据页交互状态
    bool credsSaving_ = false;
    bool confirmRemoveMachine_ = false, confirmRemoveAi_ = false;
    std::wstring machineMsg_, aiMsg_;
    bool machineMsgErr_ = false, aiMsgErr_ = false;

    // 排除应用下拉菜单候选缓存
    std::vector<ExcludedApp> menuCandidates_;
    NOTIFYICONDATAW trayData_{};
    bool trayAdded_ = false;
    UINT taskbarCreated_ = 0;
    bool darkMode_ = false;
};

} // namespace dandan
