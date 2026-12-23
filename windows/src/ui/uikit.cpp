#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif

#include "uikit.hpp"

#include <d2d1helper.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

using Microsoft::WRL::ComPtr;

namespace dandan {
namespace {

// 单 UI 线程访问的动效开关缓存（不使用原子量）
std::optional<bool>& overrideSlot() {
    static std::optional<bool> value;
    return value;
}

bool& systemReduceCache() {
    static bool value = false;
    return value;
}

bool& systemReduceCacheValid() {
    static bool valid = false;
    return valid;
}

double clamp01(double v) {
    if (v < 0.0) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

D2D1::Matrix3x2F fromRawMatrix(const D2D1_MATRIX_3X2_F& m) {
    return D2D1::Matrix3x2F(m._11, m._12, m._21, m._22, m._31, m._32);
}

D2D1_RECT_F insetRect(const D2D1_RECT_F& r, float dx) {
    return D2D1_RECT_F{ r.left + dx, r.top + dx, r.right - dx, r.bottom - dx };
}

ComPtr<ID2D1StrokeStyle> createRoundStrokeStyle(ID2D1RenderTarget* rt) {
    ComPtr<ID2D1StrokeStyle> style;
    if (!rt) return style;
    D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
    ComPtr<ID2D1Factory> factory;
    rt->GetFactory(&factory);
    if (factory) {
        factory->CreateStrokeStyle(props, nullptr, 0, &style);
    }
    return style;
}

// 以路径绘制一组折线（支持多子图形的开放描边或闭合填充）
void drawPolyPath(ID2D1RenderTarget* rt, ID2D1StrokeStyle* strokeStyle,
                  const std::vector<std::vector<D2D1_POINT_2F>>& figures,
                  bool closed, bool fill, float strokeWidth, ID2D1Brush* brush) {
    if (!rt || !brush || figures.empty()) return;
    ComPtr<ID2D1Factory> factory;
    rt->GetFactory(&factory);
    if (!factory) return;

    ComPtr<ID2D1PathGeometry> geometry;
    if (FAILED(factory->CreatePathGeometry(&geometry)) || !geometry) return;

    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geometry->Open(&sink)) || !sink) return;

    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    for (const auto& pts : figures) {
        if (pts.size() < 2) continue;
        sink->BeginFigure(pts[0], closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLines(pts.data() + 1, static_cast<UINT32>(pts.size() - 1));
        sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    }
    sink->End();
    sink->Close();
    sink.Reset();

    if (fill) {
        rt->FillGeometry(geometry.Get(), brush);
    } else {
        rt->StrokeGeometry(geometry.Get(), brush, strokeWidth, strokeStyle);
    }
}

// 文本格式缓存：factory 为 SHARED 单例，按键缓存不可变参数对应的 IDWriteTextFormat
ComPtr<IDWriteTextFormat> getTextFormat(IDWriteFactory* factory, float fontSize, int weight,
                                        DWRITE_TEXT_ALIGNMENT align,
                                        DWRITE_PARAGRAPH_ALIGNMENT valign, bool wrap) {
    if (!factory) return nullptr;
    char key[128];
    std::snprintf(key, sizeof(key), "%.2f|%d|%d|%d|%d", fontSize, weight,
                  static_cast<int>(align), static_cast<int>(valign), wrap ? 1 : 0);
    static thread_local std::map<std::string, ComPtr<IDWriteTextFormat>> cache;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;

    ComPtr<IDWriteTextFormat> format;
    HRESULT hr = factory->CreateTextFormat(
        L"Segoe UI", nullptr, static_cast<DWRITE_FONT_WEIGHT>(weight),
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fontSize, L"zh-CN", &format);
    if (FAILED(hr) || !format) return nullptr;
    format->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    format->SetTextAlignment(align);
    format->SetParagraphAlignment(valign);
    cache[key] = format;
    return format;
}

float lineHeightFor(float fontSize, float extra) {
    return fontSize * 1.3f + extra;
}

void applyLayoutLineSpacing(IDWriteTextLayout* layout, float lineHeight) {
    if (!layout) return;
    ComPtr<IDWriteTextLayout2> layout2;
    if (SUCCEEDED(layout->As(&layout2)) && layout2) {
        layout2->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_ABSOLUTE, lineHeight, lineHeight);
    }
}

D2D1_RECT_F tabThumbTarget(const D2D1_RECT_F& rect, size_t index, size_t count) {
    if (count == 0) return rect;
    const float inset = 3.0f;
    const float spacing = 2.0f;
    const float innerW = std::max(0.0f, (rect.right - rect.left) - inset * 2.0f);
    const float itemW = (innerW - spacing * static_cast<float>(count - 1)) / static_cast<float>(count);
    const float x = rect.left + inset + static_cast<float>(index) * (itemW + spacing);
    return D2D1_RECT_F{ x, rect.top + inset, x + itemW, rect.bottom - inset };
}

size_t tabIndexAtPoint(const D2D1_RECT_F& rect, size_t count, float x) {
    if (count == 0) return 0;
    const float innerW = std::max(1.0f, (rect.right - rect.left) - 6.0f);
    const float itemW = (innerW - 2.0f * static_cast<float>(count - 1)) / static_cast<float>(count);
    const float step = std::max(1.0f, itemW + 2.0f);
    float pos = (x - rect.left - 3.0f) / step;
    if (pos < 0.0f) pos = 0.0f;
    size_t idx = static_cast<size_t>(pos);
    if (idx >= count) idx = count - 1;
    return idx;
}

Color systemAccentColor() {
    // Windows 11 默认强调色 #0067C0
    return Color::hex(0x0067C0);
}

// 富文本自定义渲染器：实现 IDWriteTextRenderer（含 IDWritePixelSnapping 与 IUnknown）全部纯虚方法
class RichTextRenderer final : public IDWriteTextRenderer {
public:
    RichTextRenderer(ID2D1RenderTarget* rt, float originX, float originY, ID2D1Brush* fallbackBrush)
        : rt_(rt), originX_(originX), originY_(originY), fallbackBrush_(fallbackBrush) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWritePixelSnapping) ||
            riid == __uuidof(IDWriteTextRenderer)) {
            *ppvObject = static_cast<IDWriteTextRenderer*>(this);
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { return ref_ > 1 ? --ref_ : 1; }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void* /*clientDrawingContext*/,
                                                      BOOL* isDisabled) override {
        if (!isDisabled) return E_POINTER;
        *isDisabled = TRUE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void* /*clientDrawingContext*/,
                                                  DWRITE_MATRIX* transform) override {
        if (!transform) return E_POINTER;
        transform->m11 = 1.0f;
        transform->m12 = 0.0f;
        transform->m21 = 0.0f;
        transform->m22 = 1.0f;
        transform->dx = 0.0f;
        transform->dy = 0.0f;
        return S_OK;
    }

    FLOAT STDMETHODCALLTYPE GetPixelsPerDip(void* /*clientDrawingContext*/) override {
        return 96.0f;
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(
        void* /*clientDrawingContext*/, FLOAT baselineOriginX, FLOAT baselineOriginY,
        DWRITE_MEASURING_MODE measuringMode, const DWRITE_GLYPH_RUN* glyphRun,
        const DWRITE_GLYPH_RUN_DESCRIPTION* glyphRunDescription,
        IUnknown* clientDrawingEffect) override {
        if (!rt_ || !glyphRun) return S_OK;
        ID2D1Brush* brush = clientDrawingEffect
            ? static_cast<ID2D1Brush*>(clientDrawingEffect)
            : fallbackBrush_;
        if (!brush) return S_OK;
        rt_->DrawGlyphRun(
            D2D1::Point2F(originX_ + baselineOriginX, originY_ + baselineOriginY),
            reinterpret_cast<const D2D1_GLYPH_RUN*>(glyphRun),
            reinterpret_cast<const D2D1_GLYPH_RUN_DESCRIPTION*>(glyphRunDescription),
            brush, static_cast<D2D1_MEASURING_MODE>(measuringMode));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawUnderline(
        void* /*clientDrawingContext*/, FLOAT /*baselineOriginX*/, FLOAT /*baselineOriginY*/,
        const DWRITE_UNDERLINE* /*underline*/, IUnknown* /*clientDrawingEffect*/) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawStrikethrough(
        void* /*clientDrawingContext*/, FLOAT /*baselineOriginX*/, FLOAT /*baselineOriginY*/,
        const DWRITE_STRIKETHROUGH* /*strikethrough*/,
        IUnknown* /*clientDrawingEffect*/) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawInlineObject(
        void* /*clientDrawingContext*/, FLOAT /*originX*/, FLOAT /*originY*/,
        IDWriteInlineObject* /*inlineObject*/, BOOL /*isSideways*/, BOOL /*isRightToLeft*/,
        IUnknown* /*clientDrawingEffect*/) override {
        return S_OK;
    }

private:
    ID2D1RenderTarget* rt_;
    float originX_;
    float originY_;
    ID2D1Brush* fallbackBrush_;
    ULONG ref_ = 1;
};

} // namespace

// ==================== Theme ====================

Theme Theme::light() {
    Theme t;
    t.dark = false;
    t.background = Color::hex(0xFFFFFF);
    t.subtle = Color::hex(0xF5F5F3);
    t.separator = Color::hex(0xEAEAE6);
    t.controlBorder = Color::hex(0xE0E0DA);
    t.outerBorder = Color::hex(0x111110, 0.11f);
    t.text = Color::hex(0x111110);
    t.secondaryText = Color::hex(0x73726E);
    t.accent = Color::hex(0x111110);
    t.onAccent = Color::hex(0xFFFFFF);
    t.success = Color::hex(0x1E7A4C);
    t.warning = Color::hex(0x8A5D0C);
    t.error = Color::hex(0xC0392B);
    return t;
}

Theme Theme::darkTheme() {
    Theme t;
    t.dark = true;
    t.background = Color::hex(0x141413);
    t.subtle = Color::hex(0x1F1F1D);
    t.separator = Color::hex(0xFFFFFF, 0.09f);
    t.controlBorder = Color::hex(0xFFFFFF, 0.16f);
    t.outerBorder = Color::hex(0xFFFFFF, 0.11f);
    t.text = Color::hex(0xF3F3F1);
    t.secondaryText = Color::hex(0x989790);
    t.accent = Color::hex(0xF3F3F1);
    t.onAccent = Color::hex(0x141413);
    t.success = Color::hex(0x5AC98E);
    t.warning = Color::hex(0xE8B84B);
    t.error = Color::hex(0xF26D6D);
    return t;
}

Theme Theme::forDarkMode(bool dark) {
    return dark ? darkTheme() : light();
}

// ==================== motion ====================

namespace motion {

bool reduceMotion() {
    if (overrideSlot().has_value()) return *overrideSlot();
    if (!systemReduceCacheValid()) {
        BOOL anim = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, sizeof(BOOL), &anim, 0)) {
            systemReduceCache() = (anim == FALSE);
        } else {
            systemReduceCache() = false;
        }
        systemReduceCacheValid() = true;
    }
    return systemReduceCache();
}

void setReduceMotionOverride(std::optional<bool> value) {
    overrideSlot() = value;
}

void refreshSystemSettings() {
    systemReduceCacheValid() = false;
}

float nowSeconds() {
    static LARGE_INTEGER frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    static LARGE_INTEGER base = [] {
        LARGE_INTEGER b{};
        QueryPerformanceCounter(&b);
        return b;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    if (frequency.QuadPart <= 0) return 0.0f;
    return static_cast<float>(static_cast<double>(now.QuadPart - base.QuadPart) /
                              static_cast<double>(frequency.QuadPart));
}

double bezierY(double x1, double y1, double x2, double y2, double x) {
    const double targetX = clamp01(x);
    if (targetX <= 0.0) return 0.0;
    if (targetX >= 1.0) return 1.0;

    auto bx = [&](double s) {
        const double u = 1.0 - s;
        return 3.0 * u * u * s * x1 + 3.0 * u * s * s * x2 + s * s * s;
    };
    auto by = [&](double s) {
        const double u = 1.0 - s;
        return 3.0 * u * u * s * y1 + 3.0 * u * s * s * y2 + s * s * s;
    };
    auto dx = [&](double s) {
        const double u = 1.0 - s;
        return 3.0 * u * u * x1 + 6.0 * u * s * (x2 - x1) + 3.0 * s * s * (1.0 - x2);
    };

    double s = targetX;
    double lo = 0.0, hi = 1.0;
    for (int i = 0; i < 8; ++i) {
        const double value = bx(s) - targetX;
        if (std::abs(value) < 1e-7) break;
        if (value > 0.0) hi = s; else lo = s;
        const double deriv = dx(s);
        double next = (std::abs(deriv) > 1e-7) ? (s - value / deriv) : -1.0;
        if (next <= lo || next >= hi) next = 0.5 * (lo + hi);
        s = next;
    }
    return by(s);
}

double easeOut(double x) { return bezierY(0.22, 1.0, 0.36, 1.0, x); }
double easeIn(double x) { return bezierY(0.4, 0.0, 1.0, 1.0, x); }
double easeInOut(double x) { return bezierY(0.37, 0.0, 0.63, 1.0, x); }

double SpringSpec::settlingDuration() const {
    if (mass <= 0.0 || stiffness <= 0.0 || damping <= 0.0) return 0.2;
    const double omega = std::sqrt(stiffness / mass);
    const double zeta = damping / (2.0 * std::sqrt(stiffness * mass));
    const double decay = zeta * omega;
    if (decay <= 1e-6) return 0.5;
    double duration = 4.6 / decay;
    if (duration < 0.16) duration = 0.16;
    if (duration > 0.5) duration = 0.5;
    return duration;
}

void SpringTrack::start(double currentValue, double currentVelocity, double target,
                        double nowSec, SpringSpec s) {
    spec = s;
    startTime = nowSec;
    to = target;
    if (motion::reduceMotion()) {
        from = target;
        v0 = 0.0;
        running = false;
        return;
    }
    from = currentValue;
    v0 = currentVelocity;
    running = !(std::abs(currentValue - target) < 1e-9 && std::abs(currentVelocity) < 1e-6);
}

double SpringTrack::valueAt(double nowSec) const {
    if (!running) return to;
    const double t = nowSec - startTime;
    if (t <= 0.0) return from;
    const double settle = spec.settlingDuration();
    if (t >= settle) return to;
    if (spec.mass <= 0.0 || spec.stiffness <= 0.0) return to;

    const double omega = std::sqrt(spec.stiffness / spec.mass);
    const double zeta = spec.damping / (2.0 * std::sqrt(spec.stiffness * spec.mass));
    const double x0 = from - to;

    if (zeta < 1.0 - 1e-6) {
        const double wd = omega * std::sqrt(std::max(0.0, 1.0 - zeta * zeta));
        if (wd <= 1e-9) return to;
        const double env = std::exp(-zeta * omega * t);
        return env * (x0 * std::cos(wd * t) + (v0 + zeta * omega * x0) / wd * std::sin(wd * t)) + to;
    }
    if (zeta <= 1.0 + 1e-6) {
        // 临界阻尼
        return std::exp(-omega * t) * (x0 + (v0 + omega * x0) * t) + to;
    }
    // 过阻尼（双实根精确解）
    const double root = std::sqrt(zeta * zeta - 1.0);
    const double r1 = -omega * (zeta - root);
    const double r2 = -omega * (zeta + root);
    const double c1 = (v0 - r2 * x0) / (r1 - r2);
    const double c2 = x0 - c1;
    return c1 * std::exp(r1 * t) + c2 * std::exp(r2 * t) + to;
}

double SpringTrack::velocityAt(double nowSec) const {
    if (!active(nowSec)) return 0.0;
    const double dt = 0.0005;
    return (valueAt(nowSec + dt) - valueAt(nowSec)) / dt;
}

bool SpringTrack::active(double nowSec) const {
    return running && (nowSec - startTime) < spec.settlingDuration();
}

void SpringTrack::finish() {
    from = to;
    v0 = 0.0;
    running = false;
}

void TweenTrack::start(double fromVal, double toVal, double durSec, double nowSec, Curve c) {
    curve = c;
    startTime = nowSec;
    duration = durSec > 1e-6 ? durSec : 1e-6;
    to = toVal;
    if (motion::reduceMotion()) {
        from = toVal;
        duration = 0.0;
        running = false;
        return;
    }
    from = fromVal;
    running = !(std::abs(fromVal - toVal) < 1e-9);
}

double TweenTrack::valueAt(double nowSec) const {
    if (!running) return to;
    const double u = duration > 0.0 ? (nowSec - startTime) / duration : 1.0;
    if (u <= 0.0) return from;
    if (u >= 1.0) return to;
    double eased = u;
    switch (curve) {
        case EaseOut: eased = easeOut(u); break;
        case EaseIn: eased = easeIn(u); break;
        case EaseInOut: eased = easeInOut(u); break;
        case Linear: eased = u; break;
    }
    return from + (to - from) * eased;
}

bool TweenTrack::active(double nowSec) const {
    return running && (nowSec - startTime) < duration;
}

void TweenTrack::finish() {
    from = to;
    running = false;
}

double pulseOpacity(double nowSec, double minAlpha, double maxAlpha) {
    const double cycle = 2.0 * kPulseHalf;
    double t = std::fmod(nowSec, cycle);
    if (t < 0.0) t += cycle;
    const double phase = t / kPulseHalf;
    const double u = phase < 1.0 ? phase : (2.0 - phase);
    const double e = easeInOut(u);
    return minAlpha + (maxAlpha - minAlpha) * e;
}

} // namespace motion

// ==================== Canvas ====================

Canvas::Canvas() {
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(factory_.GetAddressOf()));
}

Canvas::~Canvas() = default;

void Canvas::setTarget(ID2D1RenderTarget* rt, float dpi) {
    rt_ = rt;
    dpi_ = dpi > 0.0f ? dpi : 96.0f;
    transformStack_.clear();
    solidBrush_.Reset();
    iconBrush_.Reset();
    if (rt_) {
        // 固定 D2D 内部 DPI 为 96，外部通过矩阵统一乘 dpiScale 映射 DIP -> 物理像素
        rt_->SetDpi(96.0f, 96.0f);
    }
    applyTransform();
}

void Canvas::applyTransform() {
    if (!rt_) return;
    D2D1::Matrix3x2F dip = D2D1::Matrix3x2F::Identity();
    if (!transformStack_.empty()) {
        dip = fromRawMatrix(transformStack_.back());
    }
    const float scale = dpi_ / 96.0f;
    const D2D1::Matrix3x2F baseScale = D2D1::Matrix3x2F::Scale(scale, scale);
    // 行向量约定 v*(dip*baseScale) = (v*dip)*baseScale：先应用 DIP 局部矩阵，再缩放为物理像素
    const D2D1::Matrix3x2F finalM = dip * baseScale;
    rt_->SetTransform(static_cast<const D2D1_MATRIX_3X2_F&>(finalM));
}

void Canvas::pushTransform(float scaleX, float scaleY, float dxDip, float dyDip,
                           float anchorXDip, float anchorYDip) {
    const D2D1::Matrix3x2F local =
        D2D1::Matrix3x2F::Translation(-anchorXDip, -anchorYDip) *
        D2D1::Matrix3x2F::Scale(scaleX, scaleY) *
        D2D1::Matrix3x2F::Translation(anchorXDip + dxDip, anchorYDip + dyDip);
    D2D1::Matrix3x2F combined = local;
    if (!transformStack_.empty()) {
        const D2D1::Matrix3x2F prev = fromRawMatrix(transformStack_.back());
        combined = local * prev;
    }
    transformStack_.push_back(static_cast<D2D1_MATRIX_3X2_F>(combined));
    applyTransform();
}

void Canvas::popTransform() {
    if (!transformStack_.empty()) {
        transformStack_.pop_back();
    }
    applyTransform();
}

void Canvas::applyBrushColor(Color c) {
    if (!rt_) return;
    if (!solidBrush_) {
        rt_->CreateSolidColorBrush(c.d2d(), &solidBrush_);
    } else {
        solidBrush_->SetColor(c.d2d());
    }
}

void Canvas::clear(Color c) {
    if (!rt_) return;
    rt_->Clear(c.d2d());
}

void Canvas::fillRect(const D2D1_RECT_F& r, Color c) {
    if (!rt_) return;
    applyBrushColor(c);
    if (solidBrush_) rt_->FillRectangle(r, solidBrush_.Get());
}

void Canvas::fillRoundRect(const D2D1_RECT_F& r, float radius, Color c) {
    if (!rt_) return;
    applyBrushColor(c);
    if (!solidBrush_) return;
    const D2D1_ROUNDED_RECT rr{ r, radius, radius };
    rt_->FillRoundedRectangle(rr, solidBrush_.Get());
}

void Canvas::strokeRoundRect(const D2D1_RECT_F& r, float radius, Color c, float strokeWidth) {
    if (!rt_) return;
    applyBrushColor(c);
    if (!solidBrush_) return;
    const D2D1_ROUNDED_RECT rr{ r, radius, radius };
    rt_->StrokeRoundedRectangle(rr, solidBrush_.Get(), strokeWidth);
}

void Canvas::fillEllipse(float cx, float cy, float rx, float ry, Color c) {
    if (!rt_) return;
    applyBrushColor(c);
    if (!solidBrush_) return;
    const D2D1_ELLIPSE ellipse{ D2D1::Point2F(cx, cy), rx, ry };
    rt_->FillEllipse(ellipse, solidBrush_.Get());
}

void Canvas::drawLine(float x0, float y0, float x1, float y1, Color c, float width) {
    if (!rt_) return;
    applyBrushColor(c);
    if (!solidBrush_) return;
    ComPtr<ID2D1StrokeStyle> style = createRoundStrokeStyle(rt_);
    rt_->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1),
                  solidBrush_.Get(), width, style.Get());
}

void Canvas::drawIcon(const std::string& symbolName, float cx, float cy, float sizeDip, Color c) {
    if (!rt_ || sizeDip <= 0.0f) return;
    applyBrushColor(c);
    if (!solidBrush_) return;
    ID2D1Brush* brush = solidBrush_.Get();
    ComPtr<ID2D1StrokeStyle> style = createRoundStrokeStyle(rt_);
    const float s = sizeDip / 14.0f;
    const float strokeW = 1.4f * s;
    auto pt = [&](float dx, float dy) { return D2D1::Point2F(cx + dx * s, cy + dy * s); };

    if (symbolName == "chevron.left") {
        drawPolyPath(rt_, style.Get(), { { pt(2.0f, -4.0f), pt(-2.4f, 0.0f), pt(2.0f, 4.0f) } },
                     false, false, strokeW, brush);
    } else if (symbolName == "chevron.right") {
        drawPolyPath(rt_, style.Get(), { { pt(-2.0f, -4.0f), pt(2.4f, 0.0f), pt(-2.0f, 4.0f) } },
                     false, false, strokeW, brush);
    } else if (symbolName == "xmark") {
        rt_->DrawLine(pt(-3.4f, -3.4f), pt(3.4f, 3.4f), brush, strokeW, style.Get());
        rt_->DrawLine(pt(3.4f, -3.4f), pt(-3.4f, 3.4f), brush, strokeW, style.Get());
    } else if (symbolName == "viewfinder") {
        const float e = 4.8f;
        const float l = 2.3f;
        std::vector<std::vector<D2D1_POINT_2F>> corners = {
            { pt(-e, -e + l), pt(-e, -e), pt(-e + l, -e) },
            { pt(e - l, -e), pt(e, -e), pt(e, -e + l) },
            { pt(e, e - l), pt(e, e), pt(e - l, e) },
            { pt(-e + l, e), pt(-e, e), pt(-e, e - l) }
        };
        drawPolyPath(rt_, style.Get(), corners, false, false, strokeW, brush);
    } else if (symbolName == "pin" || symbolName == "pin.fill") {
        // 经典图钉轮廓：顶帽横肩、斜收腰、底部尖刺
        std::vector<std::vector<D2D1_POINT_2F>> outline = { {
            pt(-4.2f, -5.2f), pt(4.2f, -5.2f), pt(2.9f, -5.2f), pt(2.4f, -1.9f),
            pt(4.1f, 0.3f), pt(1.0f, 0.3f), pt(0.0f, 5.6f), pt(-1.0f, 0.3f),
            pt(-4.1f, 0.3f), pt(-2.4f, -1.9f), pt(-2.9f, -5.2f)
        } };
        const bool fill = (symbolName == "pin.fill");
        drawPolyPath(rt_, style.Get(), outline, true, fill, strokeW * 0.88f, brush);
    } else if (symbolName == "gearshape") {
        // 8 根放射齿 + 外圈圆环 + 中心圆点
        const float r1 = sizeDip * 0.27f;
        const float r2 = sizeDip * 0.42f;
        for (int i = 0; i < 8; ++i) {
            const double angle = i * kPi / 4.0;
            const float cosA = static_cast<float>(std::cos(angle));
            const float sinA = static_cast<float>(std::sin(angle));
            rt_->DrawLine(D2D1::Point2F(cx + r1 * cosA, cy + r1 * sinA),
                          D2D1::Point2F(cx + r2 * cosA, cy + r2 * sinA),
                          brush, strokeW * 1.05f, style.Get());
        }
        const float ringR = sizeDip * 0.22f;
        const D2D1_ELLIPSE ring{ D2D1::Point2F(cx, cy), ringR, ringR };
        rt_->DrawEllipse(ring, brush, strokeW * 0.95f, style.Get());
        const float dotR = sizeDip * 0.08f;
        const D2D1_ELLIPSE dot{ D2D1::Point2F(cx, cy), dotR, dotR };
        rt_->FillEllipse(dot, brush);
    }
}

void Canvas::pushClip(const D2D1_RECT_F& rectDip) {
    if (!rt_) return;
    rt_->PushAxisAlignedClip(rectDip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
}

void Canvas::popClip() {
    if (!rt_) return;
    rt_->PopAxisAlignedClip();
}

float Canvas::measureTextWidth(const std::wstring& text, float fontSize, int weight) {
    if (!factory_ || text.empty()) return 0.0f;
    ComPtr<IDWriteTextFormat> format = getTextFormat(
        factory_.Get(), fontSize, weight, DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    if (!format) return 0.0f;

    ComPtr<IDWriteTextLayout> layout;
    HRESULT hr = factory_->CreateTextLayout(
        text.c_str(), static_cast<UINT32>(text.size()), format.Get(),
        100000.0f, 10000.0f, &layout);
    if (FAILED(hr) || !layout) return 0.0f;

    DWRITE_LINE_METRICS lineMetrics[4]{};
    UINT32 actualCount = 0;
    if (SUCCEEDED(layout->GetLineMetrics(lineMetrics, 4, &actualCount)) && actualCount > 0) {
        return lineMetrics[0].widthIncludingTrailingWhitespace;
    }
    DWRITE_TEXT_METRICS metrics{};
    if (SUCCEEDED(layout->GetMetrics(&metrics))) {
        return metrics.width;
    }
    return 0.0f;
}

float Canvas::measureTextHeight(const std::wstring& text, float fontSize, int weight,
                                float maxWidthDip, bool wrap, float lineSpacingExtra) {
    if (!factory_ || text.empty()) return lineHeightFor(fontSize, lineSpacingExtra);
    ComPtr<IDWriteTextFormat> format = getTextFormat(
        factory_.Get(), fontSize, weight, DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT_NEAR, wrap);
    if (!format) return 0.0f;

    ComPtr<IDWriteTextLayout> layout;
    const float w = maxWidthDip > 1.0f ? maxWidthDip : 1.0f;
    HRESULT hr = factory_->CreateTextLayout(
        text.c_str(), static_cast<UINT32>(text.size()), format.Get(),
        w, 100000.0f, &layout);
    if (FAILED(hr) || !layout) return 0.0f;

    applyLayoutLineSpacing(layout.Get(), lineHeightFor(fontSize, lineSpacingExtra));
    DWRITE_TEXT_METRICS metrics{};
    if (SUCCEEDED(layout->GetMetrics(&metrics))) {
        return std::max(metrics.height, fontSize);
    }
    return fontSize;
}

namespace {

ComPtr<IDWriteTextLayout> buildRichLayout(IDWriteFactory* factory, const std::wstring& text,
                                          const std::vector<TextRun>& runs,
                                          float widthDip, float heightDip,
                                          float defaultSize, float lineSpacingExtra,
                                          std::vector<ComPtr<ID2D1SolidColorBrush>>* brushesOut,
                                          ID2D1RenderTarget* rtForBrushes,
                                          Color defaultColor) {
    ComPtr<IDWriteTextLayout> layout;
    if (!factory || text.empty()) return layout;
    ComPtr<IDWriteTextFormat> format = getTextFormat(
        factory, defaultSize, 400, DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    if (!format) return layout;

    if (FAILED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                         format.Get(), std::max(1.0f, widthDip),
                                         std::max(1.0f, heightDip), &layout)) || !layout) {
        return ComPtr<IDWriteTextLayout>();
    }

    float maxFontSize = defaultSize;
    if (brushesOut && rtForBrushes) {
        brushesOut->clear();
        brushesOut->resize(runs.size());
    }
    const size_t textLen = text.size();
    for (size_t i = 0; i < runs.size(); ++i) {
        const TextRun& r = runs[i];
        if (r.start >= textLen || r.length == 0) continue;
        const size_t len = std::min(r.length, textLen - r.start);
        const DWRITE_TEXT_RANGE range{ static_cast<UINT32>(r.start), static_cast<UINT32>(len) };
        const float fs = r.fontSize > 0.0f ? r.fontSize : defaultSize;
        layout->SetFontSize(fs, range);
        layout->SetFontWeight(static_cast<DWRITE_FONT_WEIGHT>(r.weight), range);
        maxFontSize = std::max(maxFontSize, fs);

        if (brushesOut && rtForBrushes) {
            ComPtr<ID2D1SolidColorBrush> brush;
            rtForBrushes->CreateSolidColorBrush(r.color.d2d(), &brush);
            if (brush) {
                (*brushesOut)[i] = brush;
                layout->SetDrawingEffect(static_cast<IUnknown*>(brush.Get()), range);
            }
        }
    }
    // 若 ranges 有空隙，保证默认颜色可被绘制（默认 brush 在 DrawRichText 里兜底）
    (void)defaultColor;
    applyLayoutLineSpacing(layout.Get(), lineHeightFor(maxFontSize, lineSpacingExtra));
    return layout;
}

} // namespace

float Canvas::measureRichHeight(const std::wstring& text, const std::vector<TextRun>& runs,
                                float defaultSize, float maxWidthDip, float lineSpacingExtra) {
    if (text.empty()) return lineHeightFor(defaultSize, lineSpacingExtra);
    ComPtr<IDWriteTextLayout> layout = buildRichLayout(
        factory_.Get(), text, runs, maxWidthDip, 100000.0f, defaultSize, lineSpacingExtra,
        nullptr, nullptr, Color{});
    if (!layout) return lineHeightFor(defaultSize, lineSpacingExtra);
    DWRITE_TEXT_METRICS metrics{};
    if (SUCCEEDED(layout->GetMetrics(&metrics))) {
        return metrics.height;
    }
    return lineHeightFor(defaultSize, lineSpacingExtra);
}

void Canvas::drawText(const std::wstring& text, const D2D1_RECT_F& boxDip, float fontSize,
                      Color c, int weight, bool wrap, DWRITE_TEXT_ALIGNMENT align,
                      DWRITE_PARAGRAPH_ALIGNMENT valign, float lineSpacingExtra, bool trimTail) {
    if (!rt_ || !factory_ || text.empty()) return;
    const float w = boxDip.right - boxDip.left;
    const float h = boxDip.bottom - boxDip.top;
    if (w <= 0.5f || h <= 0.5f) return;

    ComPtr<IDWriteTextFormat> format = getTextFormat(factory_.Get(), fontSize, weight, align, valign, wrap);
    if (!format) return;

    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(factory_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                          format.Get(), w, h, &layout)) || !layout) {
        return;
    }

    applyLayoutLineSpacing(layout.Get(), lineHeightFor(fontSize, lineSpacingExtra));
    if (trimTail) {
        const DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        layout->SetTrimming(&trimming, nullptr);
    }
    applyBrushColor(c);
    if (!solidBrush_) return;
    rt_->DrawTextLayout(D2D1::Point2F(boxDip.left, boxDip.top), layout.Get(),
                        solidBrush_.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
}

void Canvas::drawRichText(const std::wstring& text, const std::vector<TextRun>& runs,
                          const D2D1_RECT_F& boxDip, float defaultSize, Color defaultColor,
                          float lineSpacingExtra) {
    if (!rt_ || !factory_ || text.empty()) return;
    const float w = boxDip.right - boxDip.left;
    const float h = boxDip.bottom - boxDip.top;
    if (w <= 0.5f || h <= 0.5f) return;

    std::vector<ComPtr<ID2D1SolidColorBrush>> runBrushes;
    ComPtr<IDWriteTextLayout> layout = buildRichLayout(
        factory_.Get(), text, runs, w, h, defaultSize, lineSpacingExtra,
        &runBrushes, rt_, defaultColor);
    if (!layout) return;

    ComPtr<ID2D1SolidColorBrush> fallbackBrush;
    if (FAILED(rt_->CreateSolidColorBrush(defaultColor.d2d(), &fallbackBrush)) || !fallbackBrush) {
        return;
    }

    RichTextRenderer renderer(rt_.Get(), boxDip.left, boxDip.top, fallbackBrush.Get());
    layout->Draw(nullptr, &renderer, 0.0f, 0.0f);
    // runBrushes 与 fallbackBrush 在 Draw 完成后析构，生命周期覆盖整个绘制过程
}

// ==================== 基础控件 ====================
namespace {

constexpr motion::SpringSpec kPressSpring{ 1400.0, 75.0, 1.0 };

float rectCenterX(const D2D1_RECT_F& r) { return (r.left + r.right) * 0.5f; }
float rectCenterY(const D2D1_RECT_F& r) { return (r.top + r.bottom) * 0.5f; }

void startPress(motion::SpringTrack& track, float targetScale) {
    const double now = motion::nowSeconds();
    track.start(track.valueAt(now), track.velocityAt(now), targetScale, now, kPressSpring);
}

void startRelease(motion::SpringTrack& track) {
    const double now = motion::nowSeconds();
    track.start(track.valueAt(now), track.velocityAt(now), 1.0, now, motion::SpringSpec::tactile());
}

// 带键位后缀（Ctrl / ↩）分层的按钮文字绘制
void drawActionTitle(Canvas& c, const std::wstring& title, const D2D1_RECT_F& rect,
                     bool primary, Color textColor) {
    const int mainWeight = primary ? 600 : 500;
    size_t pos = title.find(L"Ctrl");
    if (pos == std::wstring::npos) pos = title.find(L"↩");

    if (pos != std::wstring::npos && pos > 0) {
        const std::wstring mainPart = title.substr(0, pos);
        const std::wstring subPart = title.substr(pos);
        const float w1 = c.measureTextWidth(mainPart, 12.0f, mainWeight);
        const float w2 = c.measureTextWidth(subPart, 10.5f, 400);
        const float totalW = w1 + w2;
        const float x0 = rect.left + ((rect.right - rect.left) - totalW) * 0.5f;

        const D2D1_RECT_F box1{ x0, rect.top, rect.right + 40.0f, rect.bottom };
        c.drawText(mainPart, box1, 12.0f, textColor, mainWeight, false,
                   DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        Color subColor = textColor;
        subColor.a *= 0.68f;
        const D2D1_RECT_F box2{ x0 + w1, rect.top + 0.6f, rect.right + 40.0f, rect.bottom + 0.6f };
        c.drawText(subPart, box2, 10.5f, subColor, 400, false,
                   DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
        c.drawText(title, rect, 12.0f, textColor, mainWeight, false,
                   DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
}

} // namespace

// ---------- IconButton ----------

void IconButton::draw(Canvas& c, const Theme& theme, double nowSec) {
    if (!visible) return;

    if (active != wasActive_) {
        scaleTrack_.start(0.84, 0.0, 1.0, nowSec, motion::SpringSpec::tactile());
        wasActive_ = active;
    }

    if ((active || hovered_) && enabled) {
        c.fillRoundRect(rect, 6.0f, theme.subtle);
    }

    Color glyphColor = ((active || hovered_) && enabled) ? theme.text : theme.secondaryText;
    if (!enabled) glyphColor.a *= 0.32f;

    const float scale = static_cast<float>(scaleTrack_.valueAt(nowSec));
    const float cx = rectCenterX(rect);
    const float cy = rectCenterY(rect);
    c.pushTransform(scale, scale, 0.0f, 0.0f, cx, cy);
    c.drawIcon(symbol, cx, cy, 14.0f, glyphColor);
    c.popTransform();
}

bool IconButton::hitTest(float x, float y) const {
    return visible && x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

void IconButton::onMouseMove(float x, float y) {
    hovered_ = hitTest(x, y) && enabled;
}

void IconButton::onMouseLeave() {
    hovered_ = false;
}

bool IconButton::onMouseDown(float x, float y) {
    if (!enabled || !hitTest(x, y)) return false;
    pressed_ = true;
    startPress(scaleTrack_, 0.86f);
    return true;
}

bool IconButton::onMouseUp(float x, float y) {
    if (!pressed_) return false;
    pressed_ = false;
    startRelease(scaleTrack_);
    if (enabled && hitTest(x, y) && onClick) {
        onClick();
    }
    return true;
}

// ---------- ActionButton ----------

float ActionButton::preferredWidth(Canvas& c) const {
    size_t pos = title.find(L"Ctrl");
    if (pos == std::wstring::npos) pos = title.find(L"↩");
    float textW = 0.0f;
    const int mainWeight = primary ? 600 : 500;
    if (pos != std::wstring::npos && pos > 0) {
        textW = c.measureTextWidth(title.substr(0, pos), 12.0f, mainWeight)
              + c.measureTextWidth(title.substr(pos), 10.5f, 400);
    } else {
        textW = c.measureTextWidth(title, 12.0f, mainWeight);
    }
    return std::ceil(textW) + 22.0f;
}

void ActionButton::draw(Canvas& c, const Theme& theme, double nowSec) {
    if (!visible) return;

    const float scale = static_cast<float>(scaleTrack_.valueAt(nowSec));
    const float cx = rectCenterX(rect);
    const float cy = rectCenterY(rect);
    c.pushTransform(scale, scale, 0.0f, 0.0f, cx, cy);

    const float pulse = (recording && !motion::reduceMotion())
        ? static_cast<float>(motion::pulseOpacity(nowSec, 0.62, 1.0))
        : 1.0f;

    const D2D1_RECT_F r = insetRect(rect, 0.5f);
    Color textColor;
    if (primary) {
        Color fill = theme.accent;
        float a = !enabled ? 0.35f : (pressed_ ? 0.82f : (hovered_ ? 0.90f : 1.0f));
        fill.a *= a * pulse;
        c.fillRoundRect(r, 6.0f, fill);
        textColor = theme.onAccent;
        textColor.a *= pulse;
    } else {
        Color bg = (pressed_ || hovered_ || recording) ? theme.subtle : theme.background;
        bg.a *= (!enabled ? 0.65f : (pressed_ ? 0.88f : 1.0f)) * pulse;
        c.fillRoundRect(r, 6.0f, bg);

        Color border = recording ? theme.text : theme.controlBorder;
        if (!enabled) border.a *= 0.6f;
        border.a *= pulse;
        c.strokeRoundRect(r, 6.0f, border, recording ? 1.2f : 1.0f);

        textColor = enabled ? theme.text : theme.secondaryText;
        textColor.a *= pulse;
    }

    drawActionTitle(c, title, rect, primary, textColor);
    c.popTransform();
}

bool ActionButton::hitTest(float x, float y) const {
    return visible && x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

void ActionButton::onMouseMove(float x, float y) {
    hovered_ = hitTest(x, y) && enabled;
}

void ActionButton::onMouseLeave() {
    hovered_ = false;
}

bool ActionButton::onMouseDown(float x, float y) {
    if (!enabled || !hitTest(x, y)) return false;
    pressed_ = true;
    startPress(scaleTrack_, 0.965f);
    return true;
}

bool ActionButton::onMouseUp(float x, float y) {
    if (!pressed_) return false;
    pressed_ = false;
    startRelease(scaleTrack_);
    if (enabled && hitTest(x, y) && onClick) {
        onClick();
    }
    return true;
}

// ---------- PillButton ----------

void PillButton::pulseFlip(double nowSec) {
    scaleTrack_.start(0.93, 0.0, 1.0, nowSec, motion::SpringSpec::tactile());
}

float PillButton::preferredWidth(Canvas& c) const {
    return std::ceil(c.measureTextWidth(title, 11.5f, 500)) + (locked ? 26.0f : 18.0f);
}

void PillButton::draw(Canvas& c, const Theme& theme, double nowSec) {
    if (!visible) return;

    const float scale = static_cast<float>(scaleTrack_.valueAt(nowSec));
    const float cx = rectCenterX(rect);
    const float cy = rectCenterY(rect);
    c.pushTransform(scale, scale, 0.0f, 0.0f, cx, cy);

    const float height = rect.bottom - rect.top;
    const float radius = height * 0.5f;
    const D2D1_RECT_F r = insetRect(rect, 0.5f);
    c.fillRoundRect(r, radius, (hovered_ && enabled) ? theme.separator : theme.subtle);

    float textX = rect.left + 9.0f;
    if (locked) {
        c.strokeRoundRect(r, radius, theme.text, 1.0f);
        c.fillEllipse(rect.left + 8.0f + 2.5f, cy, 2.5f, 2.5f, theme.text);
        textX = rect.left + 17.0f;
    }

    const D2D1_RECT_F textBox{ textX, rect.top, rect.right + 40.0f, rect.bottom };
    Color textColor = theme.text;
    if (!enabled) textColor = theme.secondaryText;
    c.drawText(title, textBox, 11.5f, textColor, 500, false,
               DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    c.popTransform();
}

bool PillButton::hitTest(float x, float y) const {
    return visible && x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

void PillButton::onMouseMove(float x, float y) {
    hovered_ = hitTest(x, y) && enabled;
}

void PillButton::onMouseLeave() {
    hovered_ = false;
}

bool PillButton::onMouseDown(float x, float y) {
    if (!enabled || !hitTest(x, y)) return false;
    pressed_ = true;
    startPress(scaleTrack_, 0.95f);
    return true;
}

bool PillButton::onMouseUp(float x, float y) {
    if (!pressed_) return false;
    pressed_ = false;
    startRelease(scaleTrack_);
    if (enabled && hitTest(x, y) && onClick) {
        onClick();
    }
    return true;
}

// ---------- MicroPillButton ----------

float MicroPillButton::preferredWidth(Canvas& c) const {
    return std::ceil(c.measureTextWidth(title, 11.0f, 500)) + 16.0f;
}

void MicroPillButton::draw(Canvas& c, const Theme& theme, double nowSec) {
    if (!visible) return;

    const float scale = static_cast<float>(scaleTrack_.valueAt(nowSec));
    const float cx = rectCenterX(rect);
    const float cy = rectCenterY(rect);
    c.pushTransform(scale, scale, 0.0f, 0.0f, cx, cy);

    const D2D1_RECT_F r = insetRect(rect, 0.5f);
    c.fillRoundRect(r, 6.0f, (hovered_ && enabled) ? theme.separator : theme.subtle);

    Color textColor = tintColor.has_value()
        ? *tintColor
        : ((hovered_ && enabled) ? theme.text : theme.secondaryText);
    if (!enabled) textColor.a *= 0.6f;
    c.drawText(title, rect, 11.0f, textColor, 500, false,
               DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    c.popTransform();
}

bool MicroPillButton::hitTest(float x, float y) const {
    return visible && x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

void MicroPillButton::onMouseMove(float x, float y) {
    hovered_ = hitTest(x, y) && enabled;
}

void MicroPillButton::onMouseLeave() {
    hovered_ = false;
}

bool MicroPillButton::onMouseDown(float x, float y) {
    if (!enabled || !hitTest(x, y)) return false;
    pressed_ = true;
    startPress(scaleTrack_, 0.95f);
    return true;
}

bool MicroPillButton::onMouseUp(float x, float y) {
    if (!pressed_) return false;
    pressed_ = false;
    startRelease(scaleTrack_);
    if (enabled && hitTest(x, y) && onClick) {
        onClick();
    }
    return true;
}

// ---------- MonochromeTabBar ----------

void MonochromeTabBar::select(size_t index, bool animated, double nowSec) {
    if (labels.empty()) return;
    if (index >= labels.size()) index = labels.size() - 1;
    selectedIndex = index;

    const D2D1_RECT_F target = tabThumbTarget(rect, selectedIndex, labels.size());
    const float tx = target.left;
    const float tw = target.right - target.left;
    if (!animated || motion::reduceMotion() || !thumbInitialized_) {
        posTrack_.start(tx, 0.0, tx, nowSec);
        widthTrack_.start(tw, 0.0, tw, nowSec);
        thumbInitialized_ = true;
    } else {
        posTrack_.start(posTrack_.valueAt(nowSec), posTrack_.velocityAt(nowSec),
                        tx, nowSec, motion::SpringSpec::snappy());
        widthTrack_.start(widthTrack_.valueAt(nowSec), widthTrack_.velocityAt(nowSec),
                          tw, nowSec, motion::SpringSpec::snappy());
    }
}

void MonochromeTabBar::draw(Canvas& c, const Theme& theme, double nowSec) {
    c.fillRoundRect(rect, 8.0f, theme.subtle);
    if (labels.empty()) return;

    if (!thumbInitialized_) {
        select(selectedIndex, false, nowSec);
    }

    const float tx = static_cast<float>(posTrack_.valueAt(nowSec));
    const float tw = static_cast<float>(widthTrack_.valueAt(nowSec));
    const float top = rect.top + 3.0f;
    const float bottom = rect.bottom - 3.0f;

    // 轻微下投影与背景滑块
    const D2D1_RECT_F shadowR{ tx, top + 1.0f, tx + tw, bottom + 1.0f };
    c.fillRoundRect(shadowR, 6.0f, Color{ 0.0f, 0.0f, 0.0f, 0.08f });
    const D2D1_RECT_F thumbR{ tx, top, tx + tw, bottom };
    c.fillRoundRect(thumbR, 6.0f, theme.background);

    const float innerW = (rect.right - rect.left) - 6.0f;
    const size_t count = labels.size();
    const float itemW = (innerW - 2.0f * static_cast<float>(count - 1)) / static_cast<float>(count);
    for (size_t i = 0; i < count; ++i) {
        const float x = rect.left + 3.0f + static_cast<float>(i) * (itemW + 2.0f);
        const D2D1_RECT_F itemRect{ x, top, x + itemW, bottom };
        const bool highlight = (i == selectedIndex || static_cast<int>(i) == hoveredIndex_);
        c.drawText(labels[i], itemRect, 12.0f, highlight ? theme.text : theme.secondaryText,
                   500, false, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
}

bool MonochromeTabBar::hitTest(float x, float y) const {
    return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

void MonochromeTabBar::onMouseMove(float x, float y) {
    if (hitTest(x, y) && !labels.empty()) {
        hoveredIndex_ = static_cast<int>(tabIndexAtPoint(rect, labels.size(), x));
    } else {
        hoveredIndex_ = -1;
    }
}

void MonochromeTabBar::onMouseLeave() {
    hoveredIndex_ = -1;
}

bool MonochromeTabBar::onMouseDown(float x, float y) {
    if (!hitTest(x, y)) return false;
    onMouseMove(x, y);
    return true;
}

bool MonochromeTabBar::onMouseUp(float x, float y) {
    if (!hitTest(x, y) || labels.empty()) return false;
    const size_t idx = tabIndexAtPoint(rect, labels.size(), x);
    select(idx, true, motion::nowSeconds());
    if (onSelect) onSelect(idx);
    return true;
}

// ---------- ToggleSwitch ----------

void ToggleSwitch::setOn(bool value, bool animated, double nowSec) {
    on = value;
    const float h = rect.bottom - rect.top;
    const float kr = h * 0.5f - 2.0f;
    const float leftX = rect.left + 2.0f + kr;
    const float rightX = rect.right - 2.0f - kr;
    const float targetX = on ? rightX : leftX;

    if (!initialized_ || !animated || motion::reduceMotion()) {
        knobTrack_.start(targetX, 0.0, targetX, nowSec);
        initialized_ = true;
        return;
    }
    knobTrack_.start(knobTrack_.valueAt(nowSec), knobTrack_.velocityAt(nowSec),
                     targetX, nowSec, motion::SpringSpec::snappy());
}

void ToggleSwitch::draw(Canvas& c, const Theme& theme, double nowSec) {
    if (!visible) return;
    if (!initialized_) {
        setOn(on, false, nowSec);
    }

    const float radius = (rect.bottom - rect.top) * 0.5f;
    const D2D1_RECT_F r = insetRect(rect, 0.5f);
    Color trackColor = on ? systemAccentColor() : theme.subtle;
    Color knobColor = Color::hex(0xFFFFFF);
    if (!enabled) {
        trackColor.a *= 0.5f;
        knobColor.a *= 0.5f;
    }
    c.fillRoundRect(r, radius, trackColor);
    if (!on) {
        Color border = theme.controlBorder;
        if (!enabled) border.a *= 0.5f;
        c.strokeRoundRect(r, radius, border, 1.0f);
    }

    const float kx = static_cast<float>(knobTrack_.valueAt(nowSec));
    const float ky = rectCenterY(rect);
    const float kr = (rect.bottom - rect.top) * 0.5f - 2.0f;
    c.fillEllipse(kx, ky, kr, kr, knobColor);
}

bool ToggleSwitch::hitTest(float x, float y) const {
    return visible && x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

void ToggleSwitch::onMouseMove(float x, float y) {
    hovered_ = hitTest(x, y) && enabled;
}

void ToggleSwitch::onMouseLeave() {
    hovered_ = false;
}

bool ToggleSwitch::onMouseDown(float x, float y) {
    return enabled && hitTest(x, y);
}

bool ToggleSwitch::onMouseUp(float x, float y) {
    if (!enabled || !hitTest(x, y)) return false;
    setOn(!on, true, motion::nowSeconds());
    if (onToggle) onToggle(on);
    return true;
}

// ---------- PulseDot ----------

void PulseDot::draw(Canvas& c, Color color, const D2D1_POINT_2F& centerDip, double nowSec) {
    if (!active || diameter <= 0.0f) return;
    double alpha = 0.75;
    if (!motion::reduceMotion()) {
        alpha = motion::pulseOpacity(nowSec, 0.35, 0.95);
    }
    color.a *= static_cast<float>(alpha);
    const float r = diameter * 0.5f;
    c.fillEllipse(centerDip.x, centerDip.y, r, r, color);
}

} // namespace dandan
