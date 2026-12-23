#pragma once
// 主浮窗 Win32 + DirectComposition 宿主：承载 D2D 自绘与内嵌 RichEdit / 密钥 Edit 子窗口
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <functional>
#include <memory>
#include <string>
#include "../core/core.hpp"
#include "uikit.hpp"

namespace dandan {

enum class PlacementKind { trayBelow, centerTop, nearPoint };

struct ChildLayout {
    // 以下矩形均为 DIP，相对主窗口客户区左上角
    bool sourceVisible = false;
    D2D1_RECT_F sourceRect = {0, 0, 0, 0};
    bool keyFieldsVisible[3] = {false, false, false};
    D2D1_RECT_F keyRects[3] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
};

class MainWindow {
public:
    MainWindow();
    ~MainWindow();
    LRESULT editSubclassProc(HWND hEdit, UINT msg, WPARAM wParam, LPARAM lParam, bool isSource);
    MainWindow(const MainWindow&) = delete;

    bool create(HINSTANCE inst);
    bool preTranslate(const MSG& msg); // 先于 TranslateMessage，消费快捷键时不再产生 WM_CHAR
    HWND hwnd() const { return hwnd_; }
    float dpiScale() const { return dpiScale_; }
    int widthPx() const { return widthPx_; }
    int heightPx() const { return heightPx_; }
    bool isVisible() const;

    // 外框尺寸与位置（均为屏幕物理像素）
    void applyRectPx(int xPx, int yPx, int widthPx, int heightPx, bool animateHeight);

    // 弹出与收起动效（复刻 Mac 弹簧/曲线参数；placement 决定起止锚点与偏移）
    void present(PlacementKind kind, int targetXPx, int targetYPx, int targetWidthPx, int targetHeightPx, bool activateAndFocusEdit);
    void closeAnimated(bool immediate = false);
    void syncVisualToFinal(); // 立即把变换归位（用于窗口已显示时更新内容不重播动画）

    void setDarkMode(bool dark);
    void setSettingsMode(bool settingsMode) { settingsMode_ = settingsMode; }
    bool isDarkMode() const { return darkMode_; }
    Theme currentTheme() const { return Theme::forDarkMode(darkMode_); }

    // 原文 RichEdit 子窗口操作
    std::wstring sourceTextWide() const;
    std::string sourceTextUtf8() const;
    void setSourceText(const std::wstring& text, size_t selStart, size_t selLen);
    void focusSource(bool selectAll);
    void getSourceSelection(size_t& start, size_t& len) const;
    void setSourceSelection(size_t start, size_t len);
    bool isSourceComposing() const { return composingEdit_ && composingEdit_ == sourceEdit_; }
    bool isClosingAnimation() const { return closingRunning_; }
    void cancelCloseAnimation(); // 从退场当前位置恢复，不重播完整进场
    void syncChildLayout(const ChildLayout& layout); // 根据视图布局摆放子窗口

    // 密钥 Edit 子窗口（0: AccessKey ID, 1: AccessKey Secret, 2: Qwen API Key）
    std::wstring keyFieldText(int index) const;
    void setKeyFieldText(int index, const std::wstring& text);
    void clearKeyFields();
    void enableKeyFields(bool enabled);
    void focusKeyField(int index);

    // 回调（由 AppController 注入）
    std::function<void(Canvas&, const Theme&, double nowSec)> onDrawOverlay; // 画完外框背景后调用
    std::function<void()> onSourceChanged;       // EN_CHANGE
    std::function<void()> onSourceFocus;         // 原文框实际获得焦点
    std::function<void(int)> onSaveService;       // 密钥框 Enter：0 机翻、1 AI
    std::function<void()> onCompositionChanged;  // IME 组字开始/结束
    std::function<bool(uint32_t vk, bool ctrl, bool alt, bool shift)> onKeyDown; // 返回 true 表示拦截消费
    std::function<std::wstring(float, float)> tooltipAt;
    std::function<bool(float, float)> handAt;
    std::function<void(int mouseType, float xDip, float yDip, int delta)> onMouse; // mouseType: 0 move,1 down,2 up,3 wheel,4 leave,5 dblclk
    std::function<void(UINT_PTR timerId)> onTimer;
    std::function<void()> onCloseAnimationDone;
    std::function<void(bool isNowDark)> onSystemThemeChanged;
    std::function<void()> onDragFinished; // 顶栏拖动结束（pinOnDrag 用）
    std::function<void(WPARAM hotKeyId)> onHotKey; // WM_HOTKEY 全局热键消息
    std::function<void()> onRequestClose;        // 子输入框收到 WM_CLOSE（如 Alt+F4）时请求收起面板
    std::function<bool(UINT msg, WPARAM wParam, LPARAM lParam)> onUnhandledMessage; // 托盘回调与内部采集消息

    // 请求重绘：durationSec 秒内以约 60fps 连续重绘（用于弹簧/呼吸动画），durationSec=0 请求合并绘制一帧
    void requestRepaint(double durationSec = 0.0);
    void setContinuousRepaint(bool enabled);
    void requestImmediateDraw();

    static constexpr UINT_PTR kAnimTimer = 0x7101;      // 窗口高度/变换动画驱动
    static constexpr UINT_PTR kRepaintTimer = 0x7102;   // 控件悬停/按压/reveal 驱动
    static constexpr UINT kMsgCoalescedDraw = WM_APP + 0x402; // 合并后的单帧重绘请求

private:
    static LRESULT CALLBACK wndProcStatic(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT wndProc(UINT msg, WPARAM wParam, LPARAM lParam);
    bool initRendering();
    void destroyRendering();
    bool ensureSwapChainSize();
    void renderFrame();
    void updateRepaintTimer();
    void tickAnimations(double nowSec);
    bool commitVisual();
    void finishClose();
    void updateWindowRegion();
    void applyChildVisibility(bool visible);
    void applyChildFontsAndColors(bool rebuildFonts);
    bool isMouseInTopbarDragArea(float xDip, float yDip) const;
    void updateDrag(int xScreenPx, int yScreenPx);
    void cancelPointer();
    void updateTooltip(std::wstring text);

    HWND hwnd_ = nullptr;
    float dpiScale_ = 1.0f;
    int widthPx_ = 420, heightPx_ = 320;
    bool darkMode_ = false;
    bool settingsMode_ = false;
    bool pointerDown_ = false;
    bool draggingWindow_ = false;
    POINT dragStartCursor_{};
    int dragStartWinX_ = 0, dragStartWinY_ = 0;
    HWND tooltip_ = nullptr;
    std::wstring tooltipText_;

    // 子窗口
    HWND sourceEdit_ = nullptr;
    HWND keyEdits_[3] = {nullptr, nullptr, nullptr};
    ChildLayout childLayout_{};
    bool childrenShown_ = false;
    std::wstring standInText_;
    HWND composingEdit_ = nullptr;
    HFONT sourceFont_ = nullptr;
    HFONT keyFont_ = nullptr;
    HBRUSH ctlColorBrush_ = nullptr;

    // D3D11 + DXGI + D2D1.1 + DirectComposition
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice_;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<IDCompositionDesktopDevice> dcompDevice_;
    Microsoft::WRL::ComPtr<IDCompositionTarget> compTarget_;
    Microsoft::WRL::ComPtr<IDCompositionVisual> rootVisual_;
    Microsoft::WRL::ComPtr<IDCompositionVisual3> rootVisual3_;
    Microsoft::WRL::ComPtr<IDCompositionMatrixTransform> matrixTransform_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> d2dContext_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> targetBitmap_;
    std::unique_ptr<Canvas> canvas_;

    // 窗口外框高度过渡（物理像素）
    motion::TweenTrack heightTween_{0, 0};
    int targetXPx_ = 0, targetYPx_ = 0;
    bool applyingRect_ = false;

    // 打断动画时从屏幕上实际提交的状态继续，不从固定端点重新起步。
    struct VisualState {
        double scale = 1, offsetYDip = 0, alpha = 1;
    } visual_, transitionFrom_, closeTo_;
    PlacementKind entranceKind_ = PlacementKind::centerTop;
    bool entranceRunning_ = false;
    bool closingRunning_ = false;
    bool focusOnEntrance_ = false;
    bool selectOnEntrance_ = false;
    motion::SpringTrack entranceProgress_;
    motion::TweenTrack opacity_;

    double repaintUntil_ = 0.0;
    bool continuousRepaint_ = false;
    bool repaintTimerRunning_ = false;
    bool inRenderFrame_ = false;
    bool drawMessagePosted_ = false;

    // 子输入框屏幕位置缓存：坐标与显隐未变化时跳过 SetWindowPos，避免悬停产生大量顶层窗口重排
    bool childRectValid_[4] = {false, false, false, false};
    bool lastChildVisible_[4] = {false, false, false, false};
    RECT lastChildScreenRects_[4]{};
};

} // namespace dandan
