#pragma once
// D2D / DirectWrite 绘制基元、弹簧动效引擎与基础自绘控件契约（仅依赖 Windows SDK D2D/DWrite，零第三方）
#include <windows.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <dwrite_2.h>
#include <wrl/client.h>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include "../core/core.hpp"

namespace dandan {

struct Color {
    float r = 1, g = 1, b = 1, a = 1;
    static Color hex(uint32_t rgb, float alpha = 1.0f) {
        return Color{ ((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, alpha };
    }
    Color withAlpha(float alpha) const { return Color{ r, g, b, alpha }; }
    D2D1_COLOR_F d2d() const { return D2D1_COLOR_F{ r, g, b, a }; }
};

struct Theme {
    bool dark = false;
    Color background, subtle, separator, controlBorder, outerBorder, text, secondaryText, accent, onAccent, success, warning, error;
    static Theme light();
    static Theme darkTheme();
    static Theme forDarkMode(bool dark);
};

namespace motion {
constexpr double kHover = 0.10;
constexpr double kPress = 0.085;
constexpr double kPanelOut = 0.11;
constexpr double kPanelResize = 0.18;
constexpr double kPageSwitch = 0.18;
constexpr double kContentFade = 0.16;
constexpr double kReducedFade = 0.08;
constexpr double kPulseHalf = 0.78;

bool reduceMotion();
void setReduceMotionOverride(std::optional<bool> value);
void refreshSystemSettings(); // 读取 SPI_GETCLIENTAREAANIMATION（Windows「动画效果」）

float nowSeconds();
double bezierY(double x1, double y1, double x2, double y2, double x); // 给定横坐标 x∈[0,1] 求贝塞尔曲线 y
double easeOut(double x);   // (0.22, 1.0, 0.36, 1.0)
double easeIn(double x);    // (0.4, 0.0, 1.0, 1.0)
double easeInOut(double x); // (0.37, 0.0, 0.63, 1.0)

struct SpringSpec {
    double stiffness, damping, mass;
    static SpringSpec snappy() { return {420, 33, 1.0}; }
    static SpringSpec orb() { return {500, 30, 0.85}; }
    static SpringSpec tactile() { return {560, 32, 0.8}; }
    double settlingDuration() const;
};

// 解析弹簧轨道：支持任意时刻以当前位置与当前速度重启，数学上严格继承速度（60/120/144Hz 一致）
struct SpringTrack {
    double from = 0, to = 0, v0 = 0, startTime = 0;
    SpringSpec spec = SpringSpec::snappy();
    bool running = false;

    // 启动新弹簧；若 reduceMotion 为真则直接置终态
    // 初始未运行时 valueAt 返回 to；start 后立即从 currentValue 过渡
    void start(double currentValue, double currentVelocity, double target, double nowSec, SpringSpec s = SpringSpec::snappy());
    double valueAt(double nowSec) const;      // 未运行或超过 settlingDuration 后恒等于 to
    double velocityAt(double nowSec) const;   // 当前瞬时速度
    bool active(double nowSec) const;         // nowSec 时刻是否仍在动画中
    void finish();
};

// 三次贝塞尔补间轨道
struct TweenTrack {
    double from = 0, to = 1, duration = 0.18, startTime = 0;
    enum Curve { EaseOut, EaseIn, EaseInOut, Linear } curve = EaseOut;
    bool running = false;

    void start(double fromVal, double toVal, double durSec, double nowSec, Curve c = EaseOut);
    double valueAt(double nowSec) const;
    bool active(double nowSec) const;
    void finish();
};

// 呼吸透明度状态（PulseDot 与录制中按钮共用 0.78s easeInOut 往返）
double pulseOpacity(double nowSec, double minAlpha, double maxAlpha);
}

// D2D/DWrite 画布封装：所有入参坐标与字号均为 DIP；setTarget 时传入物理 DPI（96/120/144...），内部矩阵统一乘 dpiScale
class Canvas {
public:
    Canvas();  // 创建 IDWriteFactory (Shared)
    ~Canvas();
    Canvas(const Canvas&) = delete;

    void setTarget(ID2D1RenderTarget* rt, float dpi); // dpi 为 96.0f 基准物理 DPI
    ID2D1RenderTarget* target() const { return rt_; }
    float dpi() const { return dpi_; }
    IDWriteFactory* dwrite() const { return factory_.Get(); }

    // 局部 transform + alpha 栈（绘制时自动应用；调用方在 push 后绘制、pop 恢复）
    void pushTransform(float scaleX, float scaleY, float dxDip, float dyDip, float anchorXDip, float anchorYDip);
    void popTransform();

    void clear(Color c);
    void fillRect(const D2D1_RECT_F& r, Color c);
    void fillRoundRect(const D2D1_RECT_F& r, float radius, Color c);
    void strokeRoundRect(const D2D1_RECT_F& r, float radius, Color c, float strokeWidth = 1.0f);
    void fillEllipse(float cx, float cy, float rx, float ry, Color c);
    void drawLine(float x0, float y0, float x1, float y1, Color c, float width = 1.0f);
    void drawIcon(const std::string& symbolName, float centerXDip, float centerYDip, float sizeDip, Color c);

    // 文本测量（返回 DIP 宽度/高度，lineSpacingExtra 与 Mac lineSpacing=4 对应）
    float measureTextWidth(const std::wstring& text, float fontSize, int weight = 400);
    float measureTextHeight(const std::wstring& text, float fontSize, int weight = 400, float maxWidthDip = 388.0f, bool wrap = true, float lineSpacingExtra = 4.0f);
    // 结果栏复用同一排版进行测量、绘制及选区命中；不在排版中持有设备相关资源。
    Microsoft::WRL::ComPtr<IDWriteTextLayout> createTextLayout(const std::wstring& text, float fontSize, float widthDip);
    void drawRichLayout(IDWriteTextLayout* layout, D2D1_POINT_2F origin, Color color,
                        std::span<const DWRITE_TEXT_RANGE> ranges, Color rangeColor);

    void drawText(const std::wstring& text, const D2D1_RECT_F& boxDip, float fontSize, Color c,
                  int weight = 400, bool wrap = true,
                  DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                  float lineSpacingExtra = 4.0f, bool trimTail = false);

    void pushClip(const D2D1_RECT_F& rectDip);
    void popClip();

private:
    void applyTransform();
    void applyBrushColor(Color c);
    Microsoft::WRL::ComPtr<IDWriteFactory> factory_; // 若编译器找不到 ComPtr 需自行 include <wrl/client.h>
    ID2D1RenderTarget* rt_ = nullptr;
    float dpi_ = 96.0f;
    struct StackItem { D2D1_MATRIX_3X2_F m; };
    std::vector<D2D1_MATRIX_3X2_F> transformStack_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> rangeBrush_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;
};

// ---------- 基础控件（纯状态+几何+绘制+鼠标处理，回调 std::function） ----------
class IconButton {
public:
    D2D1_RECT_F rect = {0, 0, 26, 26}; // DIP
    std::string symbol = "gearshape";
    bool active = false;
    bool enabled = true;
    bool visible = true;
    std::wstring tooltip;
    std::function<void()> onClick;

    void draw(Canvas& c, const Theme& theme, double nowSec);
    bool hitTest(float x, float y) const;
    void onMouseMove(float x, float y); // 内部维护 hovered
    void onMouseLeave();
    bool onMouseDown(float x, float y); // 返回 true 表示按下该按钮
    bool onMouseUp(float x, float y);   // 松开若在按钮内触发 onClick，返回 true 表示消费事件

private:
    bool hovered_ = false, pressed_ = false, wasActive_ = false;
    motion::SpringTrack scaleTrack_{1, 1}; // 见实现：用 (value) 表示 scale，初始 1
    motion::TweenTrack fadeTrack_;
};

class ActionButton {
public:
    D2D1_RECT_F rect = {0, 0, 100, 28};
    std::wstring title;
    bool primary = false;
    bool enabled = true;
    bool visible = true;
    bool recording = false; // 快捷键录制呼吸态
    std::function<void()> onClick;

    float preferredWidth(Canvas& c); // ceil(文本宽)+22
    void draw(Canvas& c, const Theme& theme, double nowSec);
    bool hitTest(float x, float y) const;
    void onMouseMove(float x, float y);
    void onMouseLeave();
    bool onMouseDown(float x, float y);
    bool onMouseUp(float x, float y);

private:
    bool hovered_ = false, pressed_ = false;
    motion::SpringTrack scaleTrack_{1, 1};
    void prepareTitle(Canvas& c);
    std::wstring measuredTitle_;
    bool measuredPrimary_ = false;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> titleLayout_;
    DWRITE_TEXT_METRICS titleMetrics_{};
    DWRITE_TEXT_RANGE shortcutRange_{};
};

class PillButton { // 方向胶囊
public:
    D2D1_RECT_F rect = {0, 0, 70, 22};
    std::wstring title = L"英 → 中";
    bool locked = false;
    bool enabled = true;
    bool visible = true;
    std::function<void()> onClick;

    void pulseFlip(double nowSec);
    float preferredWidth(Canvas& c) const; // ceil(文本宽)+(locked?26:18)
    void draw(Canvas& c, const Theme& theme, double nowSec);
    bool hitTest(float x, float y) const;
    void onMouseMove(float x, float y);
    void onMouseLeave();
    bool onMouseDown(float x, float y);
    bool onMouseUp(float x, float y);

private:
    bool hovered_ = false, pressed_ = false;
    motion::SpringTrack scaleTrack_{1, 1};
};

class MicroPillButton {
public:
    D2D1_RECT_F rect = {0, 0, 60, 22};
    std::wstring title;
    bool enabled = true;
    bool visible = true;
    std::optional<Color> tintColor; // 非空时文字始终用该色
    std::function<void()> onClick;

    float preferredWidth(Canvas& c) const; // ceil(文本宽)+16
    void draw(Canvas& c, const Theme& theme, double nowSec);
    bool hitTest(float x, float y) const;
    void onMouseMove(float x, float y);
    void onMouseLeave();
    bool onMouseDown(float x, float y);
    bool onMouseUp(float x, float y);

private:
    bool hovered_ = false, pressed_ = false;
    motion::SpringTrack scaleTrack_{1, 1};
};

class MonochromeTabBar {
public:
    D2D1_RECT_F rect = {0, 0, 388, 30};
    std::vector<std::wstring> labels = {L"触发", L"常规", L"服务"};
    size_t selectedIndex = 0;
    std::function<void(size_t)> onSelect;

    void draw(Canvas& c, const Theme& theme, double nowSec);
    void select(size_t index, bool animated, double nowSec);
    bool hitTest(float x, float y) const;
    void onMouseMove(float x, float y);
    void onMouseLeave();
    bool onMouseDown(float x, float y);
    bool onMouseUp(float x, float y);

private:
    int hoveredIndex_ = -1, pressedIndex_ = -1;
    motion::SpringTrack posTrack_{3, 3}, widthTrack_{100, 100};
    bool thumbInitialized_ = false;
};

class ToggleSwitch { // 对齐 NSSwitch .small 视觉
public:
    D2D1_RECT_F rect = {0, 0, 28, 18};
    bool on = false;
    bool enabled = true;
    bool visible = true;
    bool compact = true; // compact=28x18（原名 small 与 Windows rpcndr.h 宏冲突），非 compact=38x22
    std::function<void(bool)> onToggle;

    float preferredWidth() const { return compact ? 28.0f : 38.0f; }
    float preferredHeight() const { return compact ? 18.0f : 22.0f; }
    void setOn(bool value, bool animated, double nowSec);
    void draw(Canvas& c, const Theme& theme, double nowSec);
    bool hitTest(float x, float y) const;
    void onMouseMove(float x, float y);
    void onMouseLeave();
    bool onMouseDown(float x, float y);
    bool onMouseUp(float x, float y);

private:
    bool hovered_ = false, pressed_ = false;
    motion::SpringTrack knobTrack_{0, 0};
    bool initialized_ = false;
};

class PulseDot { // 6x6 静谧等待圆点
public:
    float diameter = 6.0f;
    bool active = false;
    void draw(Canvas& c, Color color, const D2D1_POINT_2F& centerDip, double nowSec);
};

} // namespace dandan
