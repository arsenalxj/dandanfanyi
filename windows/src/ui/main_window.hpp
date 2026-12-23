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
#include <vector>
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
    HWND hwnd() const { return hwnd_; }
    float dpiScale() const { return dpiScale_; }
    int widthPx() const { return widthPx_; }
    int heightPx() const { return heightPx_; }
    bool isVisible() const;

    // 外框尺寸与位置（均为屏幕物理像素）
    void applyRectPx(int xPx, int yPx, int widthPx, int heightPx, bool animateHeight);
    void setOpacityTarget(float /*unused*/) {}

    // 弹出与收起动效（复刻 Mac 弹簧/曲线参数；placement 决定起止锚点与偏移）
    void present(PlacementKind kind, int targetXPx, int targetYPx, int targetHeightPx, bool activateAndFocusEdit);
    void closeAnimated(bool immediate = false);
    void syncVisualToFinal(); // 立即把变换归位（用于窗口已显示时更新内容不重播动画）

    void setDarkMode(bool dark);
    bool isDarkMode() const { return darkMode_; }
    Theme currentTheme() const { return Theme::forDarkMode(darkMode_); }

    // 原文 RichEdit 子窗口操作
    std::wstring sourceTextWide() const;
    std::string sourceTextUtf8() const;
    void setSourceText(const std::wstring& text, size_t selStart, size_t selLen);
    void setSourcePlaceholder(const std::wstring& placeholder);
    void focusSource(bool selectAll);
    void getSourceSelection(size_t& start, size_t& len) const;
    void setSourceSelection(size_t start, size_t len);
    bool isSourceComposing() const { return isComposing_; }
    bool isClosingAnimation() const { return closingRunning_; }
    void cancelCloseAnimation(); // 退场中途再唤起时立即恢复到当前显示态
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
    std::function<void()> onCompositionChanged;  // IME 组字开始/结束
    std::function<bool(uint32_t vk, bool ctrl, bool alt, bool shift)> onKeyDown; // 返回 true 表示拦截消费
    std::function<bool(char32_t ch)> onCharInput; // 若需要处理普通字符（快捷键录制）用；一般不需要
    std::function<void(int mouseType, float xDip, float yDip, int delta)> onMouse; // mouseType: 0 move,1 down,2 up,3 wheel,4 leave,5 dblclk
    std::function<void(UINT_PTR timerId)> onTimer;
    std::function<void()> onFocusLost;
    std::function<void()> onCloseAnimationDone;
    std::function<void(bool isNowDark)> onSystemThemeChanged;
    std::function<void()> onDragFinished; // 顶栏拖动结束（pinOnDrag 用）
    std::function<void(WPARAM hotKeyId)> onHotKey; // WM_HOTKEY 全局热键消息
    std::function<bool(UINT msg, WPARAM wParam, LPARAM lParam)> onUnhandledMessage; // 托盘回调与内部采集消息

    // 请求重绘：durationSec 秒内以约 60fps 连续重绘（用于弹簧/呼吸动画），durationSec=0 仅重绘一帧
    void requestRepaint(double durationSec = 0.0);
    void requestImmediateDraw();
    bool isMouseInTopbarDragArea(float xDip, float yDip) const;

    static constexpr UINT_PTR kAnimTimer = 0x7101;      // 窗口高度/变换动画驱动
    static constexpr UINT_PTR kRepaintTimer = 0x7102;   // 控件悬停/按压/reveal 驱动
    static constexpr UINT_PTR kChildSyncTimer = 0x7103; // 延迟恢复 RichEdit 子窗口可见性

private:
    static LRESULT CALLBACK wndProcStatic(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT wndProc(UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT editSubclassProc(HWND hEdit, UINT msg, WPARAM wParam, LPARAM lParam, bool isSource);

    void initRendering();
    void destroyRendering();
    void ensureSwapChainSize(int wPx, int hPx);
    void renderFrame();
    void tickAnimations(double nowSec);
    void updateWindowRegion();
    void applyChildVisibility(bool visible);
    void applyChildFontsAndColors();
    void updateDrag(bool mouseMove, int xScreenPx, int yScreenPx);

    HWND hwnd_ = nullptr;
    HINSTANCE inst_ = nullptr;
    float dpiScale_ = 1.0f;
    int widthPx_ = 420, heightPx_ = 320;
    bool darkMode_ = false;
    bool draggingWindow_ = false;
    POINT dragStartCursor_{};
    int dragStartWinX_ = 0, dragStartWinY_ = 0;
    bool ignoreMouse_ = false;

    // 子窗口
    HWND sourceEdit_ = nullptr;
    HWND keyEdits_[3] = {nullptr, nullptr, nullptr};
    ChildLayout childLayout_{};
    bool childrenShown_ = false;
    std::wstring standInText_;
    bool isComposing_ = false;
    std::wstring sourcePlaceholder_ = L"输入原文";

    // D3D11 + DXGI + D2D1.1 + DirectComposition
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice_;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcompDevice_;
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
    int targetHeightPx_ = 320;
    int targetXPx_ = 0, targetYPx_ = 0;
    bool resizingWindow_ = false;
    // 进出场动画状态
    bool entranceRunning_ = false;
    motion::SpringTrack entranceScaleTrack_{1, 1};
    motion::TweenTrack entranceAlpha_{0, 1};
    PlacementKind entranceKind_ = PlacementKind::centerTop;
    bool closingRunning_ = false;
    double closeStartSec_ = 0;
    uint64_t closeGen_ = 0;
    bool standInActive_ = false;

    double repaintUntil_ = 0.0;
    bool darkModeInitialized_ = false;
    bool inRenderFrame_ = false;
    HBRUSH ctlColorBrush_ = nullptr;
};

} // namespace dandan
