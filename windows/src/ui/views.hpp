#pragma once
// 主浮窗界面与设置三栏视图（纯视图绘制与鼠标路由；业务状态由 AppController 组装 ViewModel 注入）
#include <windows.h>
#include <d2d1.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "../core/core.hpp"
#include "../platform/services.hpp"
#include "uikit.hpp"
#include "main_window.hpp"

namespace dandan {

class ResultPaneView {
public:
    D2D1_RECT_F bounds = {0, 0, 420, 72};
    std::wstring placeholder; // 空结果占位（主栏 "↩ 翻译"，AI 栏 ""）

    void display(const Output* result, bool current, float slideDX, double nowSec);
    float desiredHeight(Canvas& c);
    void layout(const D2D1_RECT_F& b);
    void draw(Canvas& c, const Theme& theme, double nowSec);

    bool hitTest(float x, float y) const;
    bool copyHit(float x, float y) const;
    bool hasSelection() const { return current_ && anchor_ != caret_; }
    void clearSelection();
    std::wstring selectedText() const;
    const std::wstring& outputText() const { return text_; }
    void onMouseDown(float x, float y);
    void onMouseMove(float x, float y);
    void onMouseLeave() { copyHovered_ = false; }
    bool onMouseUp(float x, float y);
    void onWheel(int delta);
    void markCopyResult(bool ok);

private:
    UINT32 positionAt(float x, float y) const;
    void updateSelection(float x, float y);
    std::optional<OutputSource> source_;
    std::wstring text_, title_;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> textLayout_, titleLayout_;
    std::vector<DWRITE_TEXT_RANGE> secondaryRanges_;
    DWRITE_TEXT_RANGE titlePrefix_{};
    float titleWidth_ = 0;
    bool current_ = false;
    uint64_t lastPublication_ = 0;
    UINT32 anchor_ = 0, caret_ = 0;
    bool selecting_ = false, copyPressed_ = false, copyHovered_ = false;
    std::vector<DWRITE_HIT_TEST_METRICS> highlights_;
    D2D1_RECT_F copyRect_{};
    double revealStartSec_ = -1;
    float revealDx_ = 0, revealDy_ = 4;
    double feedbackUntilSec_ = -1;
    bool copySucceeded_ = false;
    float scrollOffset_ = 0;
    float docHeight_ = 24;
    float headerHeight_ = 0;
    D2D1_RECT_F scrollRect_{0, 0, 388, 40};
};

struct MainViewModel {
    std::wstring sourcePlaceholder = L"输入原文";
    std::wstring sourceText; // 用于测量输入区高度
    bool isRecognizing = false;
    bool compactExternal = false;

    std::optional<Output> primary, ai;
    bool primaryCurrent = false, aiCurrent = false;
    bool aiVisible = false; // session.ai != nil || activeService == qwen

    std::wstring primaryPlaceholder = L"↩ 翻译";
    std::wstring aiPlaceholder = L"";

    std::wstring directionTitle = L"英 → 中";
    bool directionLocked = false;

    bool isWorking = false;
    bool pendingConfirmation = false;
    bool confirmAi = false;
    std::wstring statusText;
    int statusColorKind = 0; // 0 secondaryText, 1 error, 2 warning
    std::wstring statusActionTitle;
    bool statusActionVisible = false;
    std::wstring detailBanner;
    bool detailBannerIsWarning = false; // true 用 secondaryText（首次隐私提示），false 用 error

    std::wstring shortcutHint = L"Alt+Shift+T";          // 底栏唤起热键
    std::wstring screenshotShortcutHint = L"Alt+Shift+S"; // 顶栏截图按钮 tooltip 后缀
    bool shortcutConflict = false;
    bool pinned = false;
    bool canGoBackHistory = false, canGoForwardHistory = false;
    float historySlideDX = 0; // 翻历史 ±8，平时 0
};

struct MainViewCallbacks {
    std::function<void()> onHistoryPrev, onHistoryNext;
    std::function<void()> onTogglePin, onTriggerOcr, onOpenSettings, onOpenShortcutSettings, onQuit;
    std::function<void()> onFlipDirection, onMergeLines, onClearSource;
    std::function<void()> onPrimaryTranslate, onQwenTranslate, onStatusAction;
    std::function<bool(const std::wstring&)> onCopy;
};

class MainView {
public:
    MainView();
    MainViewModel model;
    MainViewCallbacks callbacks;

    void setBrandImagePath(const std::wstring& path) { brandPath_ = path; brandLoaded_ = false; }
    float preferredHeight() const { return preferredHeight_; }
    ChildLayout childLayout() const { return childLayout_; }

    void setPanelMaxHeight(float maxPanelHeightDip) { maxPanelHeight_ = maxPanelHeightDip; }
    void markPrimaryCopied(bool ok) { primaryPane_.markCopyResult(ok); }
    void markAiCopied(bool ok) { qwenPane_.markCopyResult(ok); }
    bool copySelection();
    void clearSelection();
    std::wstring tooltipAt(float x, float y) const;
    bool handAt(float x, float y) const;
    float layout(Canvas& c, double nowSec); // 计算所有控件矩形与 preferredHeight（内部幂等）
    void draw(Canvas& c, const Theme& theme, double nowSec); // 只绘制（基于最近一次 layout）
    void onMouse(int mouseType, float x, float y, int wheelDelta, double nowSec);

private:
    enum class FooterLink { none, shortcut, quit };
    FooterLink footerAt(float x, float y) const;
    std::wstring_view actionHint(float x, float y) const;
    void copyResult(ResultPaneView& pane, const std::wstring& text);
    FooterLink pressedFooter_ = FooterLink::none, hoveredFooter_ = FooterLink::none;
    D2D1_RECT_F shortcutRect_{}, quitRect_{};
    bool compact_ = false, confirming_ = false;
    std::wstring measuredSource_;
    float measuredInput_ = 0;
    float maxPanelHeight_ = 720.0f;
    float preferredHeight_ = 268.0f;
    ChildLayout childLayout_;
    std::wstring brandPath_;
    bool brandLoaded_ = false;
    ID2D1RenderTarget* brandRtPtr_ = nullptr;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> brandBitmap_;

    IconButton histPrev_, histNext_, pinBtn_, ocrBtn_, settingsBtn_, clearBtn_;
    PillButton dirPill_;
    MicroPillButton mergeBtn_, statusActionBtn_;
    ActionButton primaryBtn_, qwenBtn_;
    PulseDot pulse_;
    ResultPaneView primaryPane_, qwenPane_;
    bool qwenVisible_ = false;
    D2D1_RECT_F primaryBounds_{}, qwenBounds_{};
    float footerSepY_ = 0, topSepY_ = 34, inputSepY_ = 0, actionSepY_ = 0;
    D2D1_RECT_F errorRect_{};
    D2D1_RECT_F statusTextRect_{};
    float statusPulseCenterX_ = 0;
    bool statusPulseShown_ = false;
};

// ---------------- 设置页 ----------------

struct SettingsViewModel {
    HotKeyShortcut hotkeys[3];
    std::optional<HotKeyAction> recordingAction;
    std::wstring conflictLabelText;
    std::wstring saveError;

    bool floatingOrbOn = false;
    std::vector<ExcludedApp> excludedApps;

    bool launchAtLogin = false;
    std::wstring loginError;
    bool pinOnDrag = true;
    bool instantDict = true;

    bool offline = false;
    bool credsReady = false;
    bool credsLoading = true;
    bool credsSaving = false;
    std::wstring credsLoadMessage = L"正在读取 Windows 凭据管理器…";
    bool credsLoadIsError = false;
    Credentials savedCreds;

    bool confirmRemoveMachine = false;
    bool confirmRemoveAi = false;
    std::wstring machineMsg, aiMsg;
    bool machineMsgError = false, aiMsgError = false;
};

struct SettingsViewCallbacks {
    std::function<void()> onBack;
    std::function<void(size_t)> onSelectTab;
    std::function<void(HotKeyAction)> onRecorderClick;
    std::function<void()> onRestoreDefaults;
    std::function<void()> onAddAppClick;
    std::function<void(std::string id)> onRemoveExcluded;
    std::function<void(bool)> onToggleFloatingOrb, onToggleLaunch, onTogglePinOnDrag, onToggleInstantDict;
    std::function<void()> onCredRetryLoad;
    std::function<void(int service)> onCredSave; // 0 machine, 1 ai
    std::function<void(int service)> onCredRequestRemoval, onCredConfirmRemoval, onCredCancelRemoval;
};

class SettingsView {
public:
    SettingsView();
    SettingsViewModel model;
    SettingsViewCallbacks callbacks;

    size_t selectedTab() const { return selectedTab_; }
    bool isRecording() const { return model.recordingAction.has_value(); }
    void setTab(size_t tab, bool animated, double nowSec);
    void setBrandImagePath(const std::wstring& path) { brandPath_ = path; brandLoaded_ = false; }

    void layout(Canvas& c, float windowHeightDip, double nowSec);
    ChildLayout childLayout(bool settingsPageVisible) const;
    void draw(Canvas& c, const Theme& theme, double nowSec);
    void onMouse(int mouseType, float x, float y, int wheelDelta, double nowSec);

private:
    enum class Link { none, back, restore, removeMachine, removeAi, removeApp };
    Link linkAt(float x, float y, const std::string*& appId) const;
    Link pressedLink_ = Link::none;
    std::string pressedApp_;
    struct ChipItem { D2D1_RECT_F rect; std::string id; std::wstring label; bool removable; };
    struct TextItem { std::wstring text; D2D1_RECT_F rect; float size; int weight; int colorKind; bool wrap; };
    struct ServiceLayout {
        D2D1_RECT_F headingRect{}, statusRect{};
        D2D1_RECT_F keyOuterRect[2]{};
        int keyCount = 0;
        D2D1_RECT_F keyInnerRect[2]{};
        D2D1_RECT_F removeBtnRect{};
        bool removeEnabled = false;
    };

    float toScreenY(float yRaw, float topInset) const { return bodyTop_ + topInset + yRaw - scrollY_; }
    void layoutTriggers(Canvas& c, double nowSec);
    void layoutGeneral(Canvas& c, double nowSec);
    void layoutServices(Canvas& c);
    float measureServiceSection(Canvas& c, bool isMachine, float startRawY, float topInset, ServiceLayout& out);
    void drawServiceSection(Canvas& c, const Theme& theme, bool isMachine, const ServiceLayout& sl) const;

    bool insideBody(float x, float y) const { return x >= 16 && x <= 404 && y >= bodyTop_ && y <= bodyBottom_; }

    size_t selectedTab_ = 0;
    float windowHeight_ = 460.0f;
    float bodyTop_ = 84, bodyBottom_ = 450;
    D2D1_RECT_F saveErrorRect_{};
    float contentHeight_ = 300, scrollY_ = 0;
    std::wstring brandPath_;
    bool brandLoaded_ = false;
    ID2D1RenderTarget* brandRtPtr_ = nullptr;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> brandBitmap_;

    MonochromeTabBar tabs_;
    D2D1_RECT_F backRect_{12, 7, 70, 31};
    bool hoveredBack_ = false;

    D2D1_RECT_F restoreRect_{}, conflictLabelRect_{};
    bool conflictVisible_ = false, hoveredRestore_ = false;
    ActionButton recorderBtns_[3];
    ToggleSwitch orbSwitch_;
    MicroPillButton addAppBtn_;
    std::vector<ChipItem> chips_;

    ToggleSwitch launchSwitch_, pinDragSwitch_, instantSwitch_;
    D2D1_RECT_F loginErrorRect_{};
    bool loginErrorVisible_ = false;

    D2D1_RECT_F loadMsgRect_{};
    ActionButton retryBtn_;
    ServiceLayout machineSec_, aiSec_;
    ActionButton saveBtnM_, confirmBtnM_, cancelBtnM_;
    ActionButton saveBtnA_, confirmBtnA_, cancelBtnA_;
    D2D1_RECT_F noteRect_{};
    std::vector<D2D1_RECT_F> separators_;
    std::vector<TextItem> texts_;
};

} // namespace dandan
