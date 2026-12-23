#include "views.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <wincodec.h>
#include <cmath>
#include <algorithm>

namespace dandan {

namespace {

float textW(Canvas& c, const std::wstring& s, float size, int weight = 400) {
    if (s.empty()) return 0.0f;
    return c.measureTextWidth(s, size, weight);
}

D2D1_RECT_F makeRect(float x, float y, float w, float h) {
    return D2D1_RECT_F{x, y, x + w, y + h};
}

void drawHairline(Canvas& c, float y, float widthDip, const Theme& theme) {
    c.fillRect(D2D1_RECT_F{0.0f, y, widthDip, y + 1.0f}, theme.separator);
}

void drawBrandBitmap(Canvas& c, const std::wstring& path, ID2D1RenderTarget*& cachedRt,
                     bool& loaded, Microsoft::WRL::ComPtr<ID2D1Bitmap>& bmp,
                     const D2D1_RECT_F& rectDip) {
    if (!loaded || cachedRt != c.target()) {
        loaded = true;
        cachedRt = c.target();
        bmp.Reset();
        if (!path.empty() && c.target()) {
            Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
                Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
                if (SUCCEEDED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder)) && decoder) {
                    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
                    if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
                        Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
                        if (SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv) {
                            if (SUCCEEDED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                                           WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) {
                                c.target()->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &bmp);
                            }
                        }
                    }
                }
            }
        }
    }
    if (bmp && c.target()) {
        c.target()->DrawBitmap(bmp.Get(), &rectDip, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
    }
}

bool contains(const D2D1_RECT_F& rect, float x, float y) {
    return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
}

void allocateResultHeights(float availableForResults, float primaryDesired, float aiDesired, bool aiVisible,
                           float& outPrimary, float& outAi) {
    float available = std::max(0.0f, availableForResults);
    if (!aiVisible) {
        outPrimary = std::min(primaryDesired, available);
        outAi = 0.0f;
        return;
    }
    if (primaryDesired == 0) {
        outPrimary = 0;
        outAi = std::min(aiDesired, available);
        return;
    }
    float usable = std::max(0.0f, available - 1.0f);
    float p = std::max(64.0f, primaryDesired);
    float a = std::max(64.0f, aiDesired);
    if (p + a <= usable) { outPrimary = p; outAi = a; return; }
    float half = std::floor(usable / 2.0f);
    if (p <= half) { outPrimary = p; outAi = usable - p; return; }
    if (a <= half) { outPrimary = usable - a; outAi = a; return; }
    outPrimary = half;
    outAi = usable - half;
}

} // namespace

// ============================================================================
// ResultPaneView
// ============================================================================

void ResultPaneView::display(const Output* result, bool current, float slideDX, double nowSec) {
    const bool changed = result ? !source_ || result->publication != lastPublication_ : source_.has_value();
    current = result && current;
    if (!changed && current_ == current) return;
    current_ = current;
    clearSelection();
    copyPressed_ = copyHovered_ = false;
    feedbackUntilSec_ = -1;
    if (!changed) return;

    scrollOffset_ = 0;
    docHeight_ = 24;
    textLayout_.Reset();
    titleLayout_.Reset();
    secondaryRanges_.clear();
    if (!result) {
        source_.reset();
        text_.clear();
        title_.clear();
        return;
    }
    source_ = result->source;
    lastPublication_ = result->publication;
    text_ = utf8ToWide(result->text);
    title_ = utf8ToWide(sourceLabel(*source_));
    revealStartSec_ = motion::reduceMotion() ? -1 : nowSec;
    revealDx_ = slideDX;
    revealDy_ = slideDX == 0 ? 4.0f : 0.0f;
}

float ResultPaneView::desiredHeight(Canvas& c) {
    if (!source_) return 46.0f;
    if (!titleLayout_) {
        titleLayout_ = c.createTextLayout(title_, 11.0f, 304.0f);
        if (titleLayout_) {
            titlePrefix_ = {0, static_cast<UINT32>(std::min(title_.size(), title_.find(L' ')))};
            titleLayout_->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, titlePrefix_);
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(titleLayout_->GetMetrics(&metrics))) titleWidth_ = metrics.width;
        }
    }
    if (!textLayout_) {
        textLayout_ = c.createTextLayout(text_, 13.5f, 388.0f);
        if (textLayout_ && source_ == OutputSource::dictionary) {
            const size_t lineEnd = std::min(text_.size(), text_.find(L'\n'));
            const size_t sep = text_.find(L"  /");
            if (sep < lineEnd) {
                DWRITE_TEXT_RANGE word{0, static_cast<UINT32>(sep)};
                textLayout_->SetFontSize(16.0f, word);
                textLayout_->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, word);
                secondaryRanges_.push_back({word.length, static_cast<UINT32>(lineEnd - sep)});
                textLayout_->SetFontSize(12.5f, secondaryRanges_.back());
            }
            const size_t lemma = text_.find(L"\n\n原形释义");
            if (lemma != std::wstring::npos) {
                secondaryRanges_.push_back({static_cast<UINT32>(lemma), static_cast<UINT32>(text_.size() - lemma)});
                textLayout_->SetFontSize(12.0f, secondaryRanges_.back());
            }
        }
        DWRITE_TEXT_METRICS metrics{};
        if (textLayout_ && SUCCEEDED(textLayout_->GetMetrics(&metrics))) docHeight_ = std::max(22.0f, metrics.height);
    }
    return 48.0f + std::min(docHeight_, 240.0f);
}

void ResultPaneView::layout(const D2D1_RECT_F& b) {
    bounds = b;
    copyRect_ = {b.right - 80.0f, b.top + 8.0f, b.right - 10.0f, b.top + 32.0f};
    headerHeight_ = source_ ? 26.0f : 0.0f;
    float bw = std::max(1.0f, b.right - b.left);
    float bh = std::max(0.0f, b.bottom - b.top);
    float w = std::max(1.0f, bw - 32.0f);
    float h = std::max(0.0f, std::min(docHeight_, bh - headerHeight_ - 22.0f));
    scrollRect_ = D2D1_RECT_F{b.left + 16.0f, b.top + 11.0f + headerHeight_, b.left + 16.0f + w, b.top + 11.0f + headerHeight_ + h};
    float maxScroll = std::max(0.0f, docHeight_ - h);
    scrollOffset_ = std::clamp(scrollOffset_, 0.0f, maxScroll);
}

void ResultPaneView::draw(Canvas& c, const Theme& theme, double nowSec) {
    if (bounds.bottom <= bounds.top) return;
    if (!source_) {
        if (!placeholder.empty()) {
            c.drawText(placeholder, D2D1_RECT_F{bounds.left + 16, bounds.top + 11, bounds.right - 16, bounds.bottom},
                       12.5f, theme.secondaryText, 400, true, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, 4.0f, true);
        }
        return;
    }

    float alphaMul = 1.0f, dx = 0.0f, dy = 0.0f;
    if (revealStartSec_ >= 0 && nowSec - revealStartSec_ < motion::kContentFade) {
        const double t = std::clamp((nowSec - revealStartSec_) / motion::kContentFade, 0.0, 1.0);
        const float offset = static_cast<float>(1.0 - motion::easeOut(t));
        alphaMul = static_cast<float>(t);
        dx = offset * revealDx_;
        dy = offset * revealDy_;
    }
    c.pushClip(bounds);
    c.pushTransform(1.0f, 1.0f, dx, dy, 0.0f, 0.0f);

    Color lineColor = source_ == OutputSource::dictionary ? theme.success : theme.text;
    lineColor.a *= alphaMul;
    float lineH = std::max(0.0f, (bounds.bottom - bounds.top) - 26.0f);
    if (lineH > 0) {
        c.fillRect(D2D1_RECT_F{bounds.left, bounds.top + 13.0f, bounds.left + 2.5f, bounds.top + 13.0f + lineH}, lineColor);
    }

    const Color secondary = theme.secondaryText.withAlpha(alphaMul);
    c.drawRichLayout(titleLayout_.Get(), {bounds.left + 16, bounds.top + 13}, secondary, {&titlePrefix_, 1}, lineColor);
    if (!current_) {
        const float sx = bounds.left + 24.0f + titleWidth_;
        c.drawText(L"待更新", makeRect(sx, bounds.top + 13, 60, 17), 11.0f, theme.warning.withAlpha(alphaMul), 400, false);
    } else {
        const bool feedback = nowSec < feedbackUntilSec_;
        const auto label = !feedback ? L"复制" : (copySucceeded_ ? L"已复制" : L"复制失败");
        const Color tint = !feedback ? theme.text : (copySucceeded_ ? theme.success : theme.error);
        if (copyHovered_) c.fillRoundRect(copyRect_, 5.0f, copyPressed_ ? theme.separator : theme.subtle);
        auto labelRect = copyRect_;
        labelRect.right -= 6;
        c.drawText(label, labelRect, 11.0f, tint.withAlpha(alphaMul), 400, false,
                   DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    c.pushClip(scrollRect_);
    const D2D1_POINT_2F origin{scrollRect_.left, scrollRect_.top - scrollOffset_};
    for (const auto& box : highlights_) {
        const float y = origin.y + box.top;
        if (y + box.height <= scrollRect_.top || y >= scrollRect_.bottom) continue;
        c.fillRect(makeRect(origin.x + box.left, y, std::max(2.0f, box.width), box.height),
                   theme.accent.withAlpha(theme.dark ? 0.28f : 0.18f));
    }
    c.drawRichLayout(textLayout_.Get(), origin, current_ ? theme.text.withAlpha(alphaMul) : secondary,
                     secondaryRanges_, secondary);
    c.popClip();

    float viewH = scrollRect_.bottom - scrollRect_.top;
    if (docHeight_ > viewH && viewH > 20.0f) {
        float thumbH = std::max(24.0f, viewH * viewH / docHeight_);
        float maxS = docHeight_ - viewH;
        float ty = scrollRect_.top + (maxS > 0 ? (scrollOffset_ / maxS) * (viewH - thumbH) : 0.0f);
        c.fillRoundRect(D2D1_RECT_F{scrollRect_.right - 5.0f, ty, scrollRect_.right - 1.5f, ty + thumbH}, 2.0f,
                        Color{theme.text.r, theme.text.g, theme.text.b, 0.22f});
    }
    c.popTransform();
    c.popClip();
}

bool ResultPaneView::hitTest(float x, float y) const {
    return contains(bounds, x, y);
}

bool ResultPaneView::copyHit(float x, float y) const {
    return current_ && hitTest(x, y) && contains(copyRect_, x, y);
}

void ResultPaneView::clearSelection() {
    selecting_ = false;
    anchor_ = caret_ = 0;
    highlights_.clear();
}

std::wstring ResultPaneView::selectedText() const {
    const auto [start, end] = std::minmax(anchor_, caret_);
    return text_.substr(start, end - start);
}

UINT32 ResultPaneView::positionAt(float x, float y) const {
    BOOL trailing = FALSE, inside = FALSE;
    DWRITE_HIT_TEST_METRICS cluster{};
    if (FAILED(textLayout_->HitTestPoint(x - scrollRect_.left, y - scrollRect_.top + scrollOffset_,
                                         &trailing, &inside, &cluster))) return caret_;
    // DirectWrite 返回 UTF-16 字形簇边界；不能把代理对、组合字符或 CRLF 拆开。
    return cluster.textPosition + (trailing ? cluster.length : 0);
}

void ResultPaneView::updateSelection(float x, float y) {
    const auto pos = positionAt(x, y);
    if (pos == caret_) return;
    caret_ = pos;
    if (caret_ == anchor_) {
        highlights_.clear();
        return;
    }
    const auto [start, end] = std::minmax(anchor_, caret_);
    UINT32 count = 0;
    auto measure = [&] {
        return textLayout_->HitTestTextRange(start, end - start, 0, 0, highlights_.data(),
                                              static_cast<UINT32>(highlights_.size()), &count);
    };
    HRESULT hr = measure();
    if (hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)) {
        highlights_.resize(count);
        hr = measure();
    }
    highlights_.resize(SUCCEEDED(hr) ? count : 0);
}

void ResultPaneView::onMouseDown(float x, float y) {
    clearSelection();
    copyPressed_ = copyHovered_ = copyHit(x, y);
    if (!current_ || !textLayout_ || !contains(scrollRect_, x, y)) return;
    revealStartSec_ = -1;
    selecting_ = true;
    anchor_ = caret_ = positionAt(x, y);
}

void ResultPaneView::onMouseMove(float x, float y) {
    copyHovered_ = !selecting_ && copyHit(x, y);
    if (!selecting_) return;
    const float outside = y - std::clamp(y, scrollRect_.top, scrollRect_.bottom);
    if (outside != 0) {
        const float maxScroll = std::max(0.0f, docHeight_ - (scrollRect_.bottom - scrollRect_.top));
        scrollOffset_ = std::clamp(scrollOffset_ + std::clamp(outside, -24.0f, 24.0f), 0.0f, maxScroll);
    }
    updateSelection(x, y);
}

bool ResultPaneView::onMouseUp(float x, float y) {
    if (selecting_) updateSelection(x, y);
    selecting_ = false;
    const bool copy = copyPressed_ && copyHit(x, y);
    copyPressed_ = false;
    return copy;
}

void ResultPaneView::markCopyResult(bool ok) {
    copySucceeded_ = ok;
    feedbackUntilSec_ = motion::nowSeconds() + 1.5;
}

void ResultPaneView::onWheel(int delta) {
    float viewH = std::max(1.0f, scrollRect_.bottom - scrollRect_.top);
    float maxScroll = std::max(0.0f, docHeight_ - viewH);
    if (maxScroll <= 0) return;
    scrollOffset_ = std::clamp(scrollOffset_ - (static_cast<float>(delta) / 120.0f) * 36.0f, 0.0f, maxScroll);
}

// ============================================================================
// MainView
// ============================================================================

MainView::MainView() {
    histPrev_.symbol = "chevron.left";
    histNext_.symbol = "chevron.right";
    pinBtn_.symbol = "pin";
    ocrBtn_.symbol = "viewfinder";
    settingsBtn_.symbol = "gearshape";
    clearBtn_.symbol = "xmark";

    histPrev_.onClick = [this] { if (callbacks.onHistoryPrev) callbacks.onHistoryPrev(); };
    histNext_.onClick = [this] { if (callbacks.onHistoryNext) callbacks.onHistoryNext(); };
    pinBtn_.onClick = [this] { if (callbacks.onTogglePin) callbacks.onTogglePin(); };
    ocrBtn_.onClick = [this] { if (callbacks.onTriggerOcr) callbacks.onTriggerOcr(); };
    settingsBtn_.onClick = [this] { if (callbacks.onOpenSettings) callbacks.onOpenSettings(); };
    clearBtn_.onClick = [this] { if (callbacks.onClearSource) callbacks.onClearSource(); };

    dirPill_.onClick = [this] { if (callbacks.onFlipDirection) callbacks.onFlipDirection(); };
    mergeBtn_.title = L"合行";
    mergeBtn_.onClick = [this] { if (callbacks.onMergeLines) callbacks.onMergeLines(); };

    primaryBtn_.primary = true;
    primaryBtn_.onClick = [this] {
        const auto& action = confirming_ ? callbacks.onStatusAction : callbacks.onPrimaryTranslate;
        if (action) action();
    };
    qwenBtn_.onClick = [this] { if (callbacks.onQwenTranslate) callbacks.onQwenTranslate(); };

    statusActionBtn_.onClick = [this] { if (callbacks.onStatusAction) callbacks.onStatusAction(); };
}

float MainView::layout(Canvas& c, double nowSec) {
    const float W = 420.0f;
    const bool isRecognizing = model.isRecognizing;
    const bool pending = !isRecognizing && model.pendingConfirmation;
    confirming_ = pending && !model.isWorking;
    qwenVisible_ = model.aiVisible && !isRecognizing;
    const bool compact = model.compactExternal && !isRecognizing;
    const bool omitEmpty = compact || pending;
    const bool showPrimary = model.primary.has_value() || !omitEmpty;
    primaryPane_.placeholder = isRecognizing || omitEmpty ? L"" : model.primaryPlaceholder;
    qwenPane_.placeholder = model.aiPlaceholder;
    primaryPane_.display(!isRecognizing && model.primary ? &*model.primary : nullptr,
                         model.primaryCurrent, model.historySlideDX, nowSec);
    qwenPane_.display(qwenVisible_ && model.ai ? &*model.ai : nullptr,
                      model.aiCurrent, model.historySlideDX, nowSec);

    histPrev_.rect = makeRect(262, 4, 26, 26);
    histNext_.rect = makeRect(292, 4, 26, 26);
    pinBtn_.rect = makeRect(322, 4, 26, 26);
    ocrBtn_.rect = makeRect(352, 4, 26, 26);
    settingsBtn_.rect = makeRect(382, 4, 26, 26);
    ocrBtn_.tooltip.assign(L"截图 ").append(model.screenshotShortcutHint);
    pinBtn_.symbol = model.pinned ? "pin.fill" : "pin";
    pinBtn_.active = model.pinned;

    const bool hasText = !isRecognizing && model.sourceText.find_first_not_of(L" \t\r\n\f\v\u00a0\u3000") != std::wstring::npos;
    dirPill_.title = model.directionTitle;
    dirPill_.locked = model.directionLocked;
    dirPill_.enabled = hasText;
    mergeBtn_.visible = !isRecognizing && model.sourceText.find(L'\n') != std::wstring::npos;
    clearBtn_.visible = !isRecognizing && !model.sourceText.empty();
    primaryBtn_.title = confirming_ ? (model.confirmAi ? L"确认 AI 翻译" : L"确认并翻译")
                                    : (compact ? L"翻译" : L"翻译  ↩");
    primaryBtn_.enabled = hasText && (!pending || confirming_);
    qwenBtn_.title = compact ? L"AI 翻译" : L"AI  Ctrl+Shift+↩";
    qwenBtn_.visible = !pending;
    qwenBtn_.enabled = hasText;
    histPrev_.enabled = !isRecognizing && model.canGoBackHistory;
    histNext_.enabled = !isRecognizing && model.canGoForwardHistory;
    settingsBtn_.enabled = !isRecognizing;
    ocrBtn_.enabled = !isRecognizing;

    const float sourceWidth = compact ? 352.0f : 388.0f;
    if (compact_ != compact || measuredSource_ != model.sourceText) {
        compact_ = compact;
        measuredSource_ = model.sourceText;
        measuredInput_ = measuredSource_.empty() ? 0 : c.measureTextHeight(measuredSource_, 15.0f, 400, sourceWidth, true, 2.0f);
    }
    const float minInput = compact ? 26.0f : 47.0f;
    const float actionHeight = compact ? 38.0f : 42.0f;
    const float actionInset = compact ? 50.0f : 91.0f;
    const float fixedHeight = actionInset + actionHeight + 1.0f + 31.0f;
    const float resultMinimum = (showPrimary ? 64.0f : 0) + (qwenVisible_ ? 64.0f : 0) + (showPrimary && qwenVisible_ ? 1 : 0);
    float errorHeight = 0.0f;
    if (!model.detailBanner.empty()) {
        const float fullH = c.measureTextHeight(model.detailBanner, 11.5f, 400, 388.0f, true, 4.0f);
        const float available = maxPanelHeight_ - fixedHeight - minInput - resultMinimum - 16.0f;
        errorHeight = 16.0f + std::min({fullH, 54.0f, std::max(20.0f, available)});
    }
    const float maxInput = std::max(minInput, maxPanelHeight_ - fixedHeight - errorHeight - resultMinimum);
    const float inputHeight = std::clamp(measuredInput_, minInput, std::min(compact ? 46.0f : 124.0f, maxInput));
    const float actionTop = actionInset + inputHeight;
    actionSepY_ = actionTop + actionHeight;
    inputSepY_ = actionTop - 1;
    const float actionCenter = actionTop + actionHeight / 2;
    primaryBtn_.rect = makeRect(16, actionCenter - 14, primaryBtn_.preferredWidth(c), 28);
    float controlsRight = primaryBtn_.rect.right;
    if (qwenBtn_.visible) {
        qwenBtn_.rect = makeRect(controlsRight + 7, actionCenter - 14, qwenBtn_.preferredWidth(c), 28);
        controlsRight = qwenBtn_.rect.right;
    }
    const float toolCenter = compact ? actionCenter : 68.0f + inputHeight;
    dirPill_.rect = makeRect(compact ? controlsRight + 7 : 16, toolCenter - 11, dirPill_.preferredWidth(c), 22);
    if (compact) controlsRight = dirPill_.rect.right;
    clearBtn_.rect = makeRect(378, compact ? 42 : toolCenter - 13, 26, 26);
    if (mergeBtn_.visible) {
        const float mergeW = mergeBtn_.preferredWidth(c);
        mergeBtn_.rect = makeRect(compact ? controlsRight + 7 : clearBtn_.rect.left - 6 - mergeW, toolCenter - 11, mergeW, 22);
        if (compact) controlsRight = mergeBtn_.rect.right;
    }
    statusActionBtn_.title = model.statusActionTitle;
    statusActionBtn_.visible = model.statusActionVisible && !confirming_;
    float actionRightX = 404.0f;
    if (statusActionBtn_.visible) {
        float sw = statusActionBtn_.preferredWidth(c);
        statusActionBtn_.rect = makeRect(actionRightX - sw, actionCenter - 11, sw, 22);
        actionRightX = statusActionBtn_.rect.left - 7.0f;
    }
    statusPulseShown_ = model.isWorking;
    float pulseSpaceW = statusPulseShown_ ? 11.0f : 0.0f;
    float maxStatusW = std::max(0.0f, actionRightX - controlsRight - 12.0f - pulseSpaceW);
    float statusTextW = std::min(maxStatusW, textW(c, model.statusText, 11.0f, 400));
    float statusTextLeft = actionRightX - statusTextW;
    statusTextRect_ = makeRect(statusTextLeft, actionTop, statusTextW, actionHeight);
    statusPulseCenterX_ = statusTextLeft - 5.0f - 3.0f;

    errorRect_ = makeRect(0, actionSepY_ + 1.0f, W, errorHeight);

    const float chromeHeight = fixedHeight + inputHeight + errorHeight;
    const float primaryDesiredH = !showPrimary ? 0 : (!model.primary || isRecognizing ? 56.0f : primaryPane_.desiredHeight(c));
    const float aiDesiredH = qwenVisible_ ? std::max(64.0f, qwenPane_.desiredHeight(c)) : 0;
    float allocPrimary = 0, allocAI = 0;
    allocateResultHeights(maxPanelHeight_ - chromeHeight, primaryDesiredH, aiDesiredH, qwenVisible_, allocPrimary, allocAI);
    const float gap = showPrimary && qwenVisible_ ? 1.0f : 0.0f;
    primaryBounds_ = makeRect(0, errorRect_.bottom, W, allocPrimary);
    primaryPane_.layout(primaryBounds_);
    qwenBounds_ = makeRect(0, primaryBounds_.bottom + gap, W, allocAI);
    qwenPane_.layout(qwenBounds_);
    footerSepY_ = qwenBounds_.bottom;
    preferredHeight_ = footerSepY_ + 31.0f;
    const float shortcutWidth = std::min(310.0f, textW(c, model.shortcutHint, 11.0f) + 12.0f);
    shortcutRect_ = makeRect(10, footerSepY_ + 3, shortcutWidth, 26);
    quitRect_ = makeRect(370, footerSepY_ + 3, 40, 26);
    childLayout_.sourceVisible = !isRecognizing;
    childLayout_.sourceRect = makeRect(16, compact ? 42.0f : 48.0f, sourceWidth, inputHeight);
    for (int i = 0; i < 3; ++i) childLayout_.keyFieldsVisible[i] = false;
    return preferredHeight_;
}

void MainView::draw(Canvas& c, const Theme& theme, double nowSec) {
    const float W = 420.0f;
    drawHairline(c, topSepY_, W, theme);
    drawBrandBitmap(c, brandPath_, brandRtPtr_, brandLoaded_, brandBitmap_, makeRect(16, 8, 18, 18));
    c.drawText(L"蛋蛋翻译", D2D1_RECT_F{38, 4, 180, 30}, 13.0f, theme.text, 600, false,
               DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, true);
    histPrev_.draw(c, theme, nowSec);
    histNext_.draw(c, theme, nowSec);
    pinBtn_.draw(c, theme, nowSec);
    ocrBtn_.draw(c, theme, nowSec);
    settingsBtn_.draw(c, theme, nowSec);

    if (model.isRecognizing) {
        c.drawText(model.sourcePlaceholder, childLayout_.sourceRect, 15.0f, theme.secondaryText);
    }
    dirPill_.draw(c, theme, nowSec);
    if (mergeBtn_.visible) mergeBtn_.draw(c, theme, nowSec);
    if (clearBtn_.visible) clearBtn_.draw(c, theme, nowSec);
    if (!compact_) drawHairline(c, inputSepY_, W, theme);

    primaryBtn_.draw(c, theme, nowSec);
    qwenBtn_.draw(c, theme, nowSec);
    Color stColor = theme.secondaryText;
    if (model.statusColorKind == 1) stColor = theme.error;
    else if (model.statusColorKind == 2) stColor = theme.warning;
    c.drawText(model.statusText, statusTextRect_, 11.0f, stColor, 400, false,
               DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 2.0f, true);
    pulse_.active = statusPulseShown_;
    if (statusPulseShown_) {
        float cy = (statusTextRect_.top + statusTextRect_.bottom) * 0.5f;
        pulse_.draw(c, theme.secondaryText, D2D1_POINT_2F{statusPulseCenterX_, cy}, nowSec);
    }
    if (statusActionBtn_.visible) statusActionBtn_.draw(c, theme, nowSec);
    drawHairline(c, actionSepY_, W, theme);

    if (!model.detailBanner.empty()) {
        float eh = errorRect_.bottom - errorRect_.top;
        if (eh > 17.0f) {
            c.pushClip(D2D1_RECT_F{0, errorRect_.top + 4, W, errorRect_.bottom - 4});
            c.drawText(model.detailBanner, D2D1_RECT_F{16, errorRect_.top + 8, W - 16, errorRect_.top + eh},
                       11.5f, model.detailBannerIsWarning ? theme.secondaryText : theme.error, 400, true,
                       DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, 4.0f, false);
            c.popClip();
        }
    }

    if (!model.isRecognizing) {
        primaryPane_.draw(c, theme, nowSec);
        if (qwenVisible_) {
            if (primaryBounds_.bottom > primaryBounds_.top) drawHairline(c, primaryBounds_.bottom, W, theme);
            qwenPane_.draw(c, theme, nowSec);
        }
    }

    drawHairline(c, footerSepY_, W, theme);
    const bool hoverShortcut = hoveredFooter_ == FooterLink::shortcut;
    const bool hoverQuit = hoveredFooter_ == FooterLink::quit;
    if (hoverShortcut) c.fillRoundRect(shortcutRect_, 5, theme.subtle);
    if (hoverQuit) c.fillRoundRect(quitRect_, 5, theme.subtle);
    const Color sc = model.shortcutConflict ? theme.warning : (hoverShortcut ? theme.text : theme.secondaryText);
    c.drawText(model.shortcutHint, shortcutRect_, 11.0f, sc, 400, false,
               DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, true);
    c.drawText(L"退出", quitRect_, 11.0f, hoverQuit ? theme.text : theme.secondaryText, 400, false,
               DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

MainView::FooterLink MainView::footerAt(float x, float y) const {
    if (!model.isRecognizing && contains(shortcutRect_, x, y)) return FooterLink::shortcut;
    if (contains(quitRect_, x, y)) return FooterLink::quit;
    return FooterLink::none;
}

std::wstring_view MainView::actionHint(float x, float y) const {
    if (histPrev_.hitTest(x, y)) return L"上一条历史记录 (Ctrl+[)";
    if (histNext_.hitTest(x, y)) return L"下一条历史记录 (Ctrl+])";
    if (pinBtn_.hitTest(x, y)) return model.pinned ? L"取消置顶 (Ctrl+P)" : L"置顶 (Ctrl+P)";
    if (ocrBtn_.hitTest(x, y)) return ocrBtn_.tooltip;
    if (settingsBtn_.hitTest(x, y)) return L"设置";
    if (clearBtn_.hitTest(x, y)) return L"清空原文";
    if (dirPill_.hitTest(x, y)) return L"切换翻译方向 (Ctrl+L)";
    if (mergeBtn_.hitTest(x, y)) return L"合并原文中的换行";
    if (primaryBtn_.hitTest(x, y)) {
        if (confirming_) return primaryBtn_.title;
        return L"翻译 (Enter)";
    }
    if (qwenBtn_.hitTest(x, y)) return L"AI 翻译 (Ctrl+Shift+Enter)";
    if (statusActionBtn_.hitTest(x, y)) return statusActionBtn_.title;
    if (primaryPane_.copyHit(x, y)) return L"复制完整译文 (Ctrl+Shift+C)";
    if (qwenPane_.copyHit(x, y)) return L"复制完整 AI 译文 (Ctrl+Alt+C)";
    switch (footerAt(x, y)) {
    case FooterLink::shortcut: return model.shortcutConflict ? L"快捷键冲突，点击修改" : L"设置快捷键";
    case FooterLink::quit: return L"退出蛋蛋翻译";
    default: return {};
    }
}

std::wstring MainView::tooltipAt(float x, float y) const {
    return std::wstring(actionHint(x, y));
}

bool MainView::handAt(float x, float y) const {
    return !actionHint(x, y).empty();
}

void MainView::clearSelection() {
    primaryPane_.clearSelection();
    qwenPane_.clearSelection();
}

void MainView::copyResult(ResultPaneView& pane, const std::wstring& text) {
    const bool ok = callbacks.onCopy && callbacks.onCopy(text);
    if (&pane == &primaryPane_) markPrimaryCopied(ok);
    else markAiCopied(ok);
}

bool MainView::copySelection() {
    for (auto* pane : {&primaryPane_, &qwenPane_}) {
        if (!pane->hasSelection()) continue;
        copyResult(*pane, pane->selectedText());
        return true;
    }
    return false;
}

void MainView::onMouse(int mouseType, float x, float y, int wheelDelta, double /*nowSec*/) {
    if (mouseType == 3) {
        for (auto* pane : {&primaryPane_, &qwenPane_}) {
            if (pane->hitTest(x, y)) {
                pane->onWheel(wheelDelta);
                pane->onMouseMove(x, y);
            }
        }
        return;
    }
    auto route = [&](auto& btn) {
        if (mouseType == 0) btn.onMouseMove(x, y);
        else if (mouseType == 1) btn.onMouseDown(x, y);
        else if (mouseType == 2) btn.onMouseUp(x, y);
        else if (mouseType == 4) btn.onMouseLeave();
    };
    for (auto* btn : {&histPrev_, &histNext_, &pinBtn_, &ocrBtn_, &settingsBtn_, &clearBtn_}) route(*btn);
    route(dirPill_);
    route(mergeBtn_);
    route(primaryBtn_);
    route(qwenBtn_);
    route(statusActionBtn_);
    for (auto* pane : {&primaryPane_, &qwenPane_}) {
        if (mouseType == 0) pane->onMouseMove(x, y);
        else if (mouseType == 1) pane->onMouseDown(x, y);
        else if (mouseType == 2 && pane->onMouseUp(x, y)) copyResult(*pane, pane->outputText());
        else if (mouseType == 4) pane->onMouseLeave();
    }
    hoveredFooter_ = mouseType == 4 ? FooterLink::none : footerAt(x, y);
    if (mouseType == 1) pressedFooter_ = hoveredFooter_;
    if (mouseType == 2) {
        const auto pressed = pressedFooter_;
        pressedFooter_ = FooterLink::none;
        if (pressed != hoveredFooter_) return;
        if (pressed == FooterLink::shortcut && callbacks.onOpenShortcutSettings) callbacks.onOpenShortcutSettings();
        else if (pressed == FooterLink::quit && callbacks.onQuit) callbacks.onQuit();
    }
}

// ============================================================================
// SettingsView
// ============================================================================

SettingsView::SettingsView() {
    tabs_.rect = makeRect(16, 48, 388, 30);
    tabs_.onSelect = [this](size_t idx) {
        if (idx != selectedTab_) {
            selectedTab_ = idx;
            scrollY_ = 0;
            if (callbacks.onSelectTab) callbacks.onSelectTab(idx);
        }
    };
    retryBtn_.title = L"重新读取";
    retryBtn_.primary = false;
    retryBtn_.onClick = [this] { if (callbacks.onCredRetryLoad) callbacks.onCredRetryLoad(); };

    addAppBtn_.title = L"添加应用";
    addAppBtn_.onClick = [this] { if (callbacks.onAddAppClick) callbacks.onAddAppClick(); };

    saveBtnM_.title = L"保存"; saveBtnM_.primary = true;
    saveBtnM_.onClick = [this] { if (callbacks.onCredSave) callbacks.onCredSave(0); };
    confirmBtnM_.title = L"确认移除"; confirmBtnM_.primary = true;
    confirmBtnM_.onClick = [this] { if (callbacks.onCredConfirmRemoval) callbacks.onCredConfirmRemoval(0); };
    cancelBtnM_.title = L"取消"; cancelBtnM_.primary = false;
    cancelBtnM_.onClick = [this] { if (callbacks.onCredCancelRemoval) callbacks.onCredCancelRemoval(0); };

    saveBtnA_.title = L"保存"; saveBtnA_.primary = true;
    saveBtnA_.onClick = [this] { if (callbacks.onCredSave) callbacks.onCredSave(1); };
    confirmBtnA_.title = L"确认移除"; confirmBtnA_.primary = true;
    confirmBtnA_.onClick = [this] { if (callbacks.onCredConfirmRemoval) callbacks.onCredConfirmRemoval(1); };
    cancelBtnA_.title = L"取消"; cancelBtnA_.primary = false;
    cancelBtnA_.onClick = [this] { if (callbacks.onCredCancelRemoval) callbacks.onCredCancelRemoval(1); };

    orbSwitch_.onToggle = [this](bool v) { if (callbacks.onToggleFloatingOrb) callbacks.onToggleFloatingOrb(v); };
    launchSwitch_.onToggle = [this](bool v) { if (callbacks.onToggleLaunch) callbacks.onToggleLaunch(v); };
    pinDragSwitch_.onToggle = [this](bool v) { if (callbacks.onTogglePinOnDrag) callbacks.onTogglePinOnDrag(v); };
    instantSwitch_.onToggle = [this](bool v) { if (callbacks.onToggleInstantDict) callbacks.onToggleInstantDict(v); };

    for (int i = 0; i < 3; ++i) {
        HotKeyAction a = static_cast<HotKeyAction>(i);
        recorderBtns_[i].primary = false;
        recorderBtns_[i].onClick = [this, a] { if (callbacks.onRecorderClick) callbacks.onRecorderClick(a); };
    }
}

void SettingsView::setTab(size_t tab, bool animated, double nowSec) {
    pressedLink_ = Link::none;
    pressedApp_.clear();
    tabs_.select(tab, animated, nowSec);
    selectedTab_ = tabs_.selectedIndex;
    scrollY_ = 0;
}

void SettingsView::layout(Canvas& c, float windowHeightDip, double nowSec) {
    windowHeight_ = windowHeightDip;
    backRect_ = makeRect(12, 6, 52, 26);
    bodyBottom_ = windowHeight_ - 10.0f;
    if (!model.saveError.empty()) {
        const float height = std::min(54.0f, c.measureTextHeight(model.saveError, 11.5f, 400, 388.0f));
        saveErrorRect_ = makeRect(16, bodyBottom_ - height, 388, height);
        bodyBottom_ = saveErrorRect_.top - 8.0f;
    }

    for (int pass = 0; pass < 2; ++pass) {
        texts_.clear();
        separators_.clear();
        chips_.clear();
        float topInset = (selectedTab_ == 1) ? 6.0f : 4.0f;
        if (selectedTab_ == 0) layoutTriggers(c, nowSec);
        else if (selectedTab_ == 1) layoutGeneral(c, nowSec);
        else layoutServices(c);

        float viewH = std::max(1.0f, bodyBottom_ - bodyTop_ - topInset);
        float maxScroll = std::max(0.0f, contentHeight_ - viewH);
        float clamped = std::clamp(scrollY_, 0.0f, maxScroll);
        if (std::fabs(clamped - scrollY_) < 0.01f) break;
        scrollY_ = clamped;
    }
}

void SettingsView::layoutTriggers(Canvas& c, double nowSec) {
    const float topInset = 4.0f, spacing = 9.0f;
    float yRaw = 0.0f;
    auto nextItem = [&](float h) -> float { float sy = toScreenY(yRaw, topInset); yRaw += h + spacing; return sy; };
    auto addText = [&](const std::wstring& t, float x, float w, float y, float h, float size, int weight, int kind, bool wrap) {
        texts_.push_back(TextItem{t, makeRect(x, y, w, h), size, weight, kind, wrap});
    };

    // 1. 输入翻译 + 恢复默认
    float y = nextItem(22);
    addText(L"输入翻译", 16, 200, y, 22, 11.5f, 600, 1, false);
    float rw = textW(c, L"恢复默认", 11.0f, 400);
    restoreRect_ = makeRect(404.0f - rw - 4.0f, y, rw + 4.0f, 22);

    // conflictLabel（仅非空时占高度与间距）
    conflictVisible_ = !model.conflictLabelText.empty();
    if (conflictVisible_) {
        float ch = std::max(16.0f, c.measureTextHeight(model.conflictLabelText, 11.0f, 400, 388.0f, true, 2.0f));
        float cy = nextItem(ch);
        conflictLabelRect_ = makeRect(16, cy, 388, ch);
        addText(model.conflictLabelText, 16, 388, cy, ch, 11.0f, 400, 2, true);
    }

    for (int i = 0; i < 3; ++i) {
        HotKeyAction a = static_cast<HotKeyAction>(i);
        bool isRec = model.recordingAction.has_value() && model.recordingAction.value() == a;
        recorderBtns_[i].title = isRec ? L"请按键" : model.hotkeys[i].displayName();
        recorderBtns_[i].recording = isRec;
    }

    // actionRow 内需要覆盖 title 为录制态，因此单独排三行：
    auto recordRow = [&](const wchar_t* title, int idx) {
        float ry = nextItem(28);
        auto& btn = recorderBtns_[idx];
        float w = std::max(78.0f, btn.preferredWidth(c));
        btn.rect = makeRect(404.0f - w, ry, w, 28);
        addText(title, 16, 388.0f - w - 10.0f, ry, 28, 12.5f, 400, 0, false);
    };
    recordRow(L"唤起窗口", 0);
    separators_.push_back(makeRect(16, nextItem(1), 388, 1));

    // 2. 划词翻译（Windows 隐藏辅助功能徽标）
    y = nextItem(20);
    addText(L"划词翻译", 16, 260, y, 20, 11.5f, 600, 1, false);
    recordRow(L"快捷键划词", 1);

    // orbRow：副标题「选中后光标旁显示图标」
    y = nextItem(33);
    addText(L"鼠标划词浮标", 16, 260, y, 18, 12.5f, 400, 0, false);
    addText(L"选中后光标旁显示图标", 16, 260, y + 19, 14, 11.0f, 400, 1, false);
    orbSwitch_.setOn(model.floatingOrbOn, false, nowSec);
    orbSwitch_.compact = true;
    orbSwitch_.rect = makeRect(404.0f - 28.0f, y + (33.0f - 18.0f) * 0.5f, 28, 18);

    // 排除应用区块（仅浮标开启时显示）
    addAppBtn_.visible = model.floatingOrbOn;
    if (addAppBtn_.visible) {
        float hy = nextItem(22);
        addText(L"排除应用", 16, 200, hy, 22, 11.0f, 400, 1, false);
        float aw = addAppBtn_.preferredWidth(c);
        addAppBtn_.rect = makeRect(404.0f - aw, hy, aw, 22);

        // chips 换行（maxRowWidth = 370，与源码一致）；yRaw 最终停在内容底边（不含尾部间距），由下方分割线统一推进
        float chipsStartRaw = yRaw;
        float localY = 0.0f;
        float xCursor = 16.0f;
        float accRowW = 0.0f;
        float chipH = 22.0f;
        for (const auto& app : model.excludedApps) {
            bool removable = app.id != "dandan.exe";
            std::wstring label = utf8ToWide(removable ? (app.name + " ×") : app.name);
            float cw = textW(c, label, 11.0f, 400) + 16.0f;
            float fitPlus = cw + 6.0f; // 源码 chipWidth = fittingSize.width + 6
            if (accRowW > 0 && accRowW + fitPlus > 370.0f) {
                localY += chipH + 6.0f;
                xCursor = 16.0f;
                accRowW = 0.0f;
            }
            float rowY = toScreenY(chipsStartRaw + localY, topInset);
            chips_.push_back(ChipItem{makeRect(xCursor, rowY, cw, chipH), app.id, std::move(label), removable});
            xCursor += cw + 6.0f;
            accRowW += fitPlus;
        }
        yRaw = chipsStartRaw + localY + (chips_.empty() ? 0.0f : chipH);
    }

    separators_.push_back(makeRect(16, nextItem(1), 388, 1));

    // 3. 截图 OCR（Windows 隐藏 relaunch 与屏幕录制徽标）
    y = nextItem(20);
    addText(L"截图 OCR", 16, 260, y, 20, 11.5f, 600, 1, false);
    recordRow(L"截图快捷键", 2);

    contentHeight_ = yRaw - spacing; // 去掉末尾多算的一次 item 间距
}

void SettingsView::layoutGeneral(Canvas& c, double nowSec) {
    const float topInset = 6.0f, spacing = 12.0f;
    float yRaw = 0.0f;
    auto addText = [&](const std::wstring& t, float x, float w, float y, float h, float size, int weight, int kind) {
        texts_.push_back(TextItem{t, makeRect(x, y, w, h), size, weight, kind, false});
    };
    launchSwitch_.setOn(model.launchAtLogin, false, nowSec);
    pinDragSwitch_.setOn(model.pinOnDrag, false, nowSec);
    instantSwitch_.setOn(model.instantDict, false, nowSec);

    // 1. 登录时启动
    float y = toScreenY(yRaw, topInset);
    loginErrorVisible_ = !model.loginError.empty();
    float row1H = 20.0f;
    addText(L"登录时启动", 16, 220, y, row1H, 12.5f, 400, 0);
    launchSwitch_.rect = makeRect(404.0f - 28.0f, y + 1, 28, 18);
    if (loginErrorVisible_) {
        float lw = std::min(200.0f, textW(c, model.loginError, 11.0f));
        loginErrorRect_ = makeRect(launchSwitch_.rect.left - 6.0f - lw, y, lw, row1H);
        addText(model.loginError, loginErrorRect_.left, lw, y, row1H, 11.0f, 400, 3);
    }
    yRaw += row1H + spacing;

    // 2. 拖拽后置顶
    y = toScreenY(yRaw, topInset);
    addText(L"拖拽后置顶", 16, 260, y, 20, 12.5f, 400, 0);
    pinDragSwitch_.rect = makeRect(404.0f - 28.0f, y + 1, 28, 18);
    yRaw += row1H + spacing;

    // 3. 英文短词即时查词（副：仅查本地词库）
    y = toScreenY(yRaw, topInset);
    addText(L"英文短词即时查词", 16, 260, y, 18, 12.5f, 400, 0);
    addText(L"仅查本地词库", 16, 260, y + 19, 14, 11.0f, 400, 1);
    instantSwitch_.rect = makeRect(404.0f - 28.0f, y + (33.0f - 18.0f) * 0.5f, 28, 18);
    yRaw += 33.0f;

    contentHeight_ = yRaw;
}

float SettingsView::measureServiceSection(Canvas& c, bool isMachine, float startRawY, float topInset, ServiceLayout& out) {
    float yr = startRawY;
    const float formSpacing = 8.0f;
    auto take = [&](float h) -> float { float sy = toScreenY(yr, topInset); yr += h + formSpacing; return sy; };
    const bool ready = model.credsReady && !model.credsLoading;
    const bool saving = model.credsSaving;
    const bool hasCreds = isMachine
        ? (!model.savedCreds.alibabaAccessKeyID.empty() || !model.savedCreds.alibabaAccessKeySecret.empty())
        : !model.savedCreds.qwenAPIKey.empty();

    // 标题与状态行（状态文字右对齐在 draw 中画，这里只记录 rect 供 draw 使用）
    float hy = take(20);
    out.headingRect = makeRect(16, hy, 240, 20);
    out.statusRect = makeRect(404 - 160, hy, 160, 20);

    // 输入框外框与内缩子窗口位置
    out.keyCount = isMachine ? 2 : 1;
    for (int i = 0; i < out.keyCount; ++i) {
        float ky = take(26);
        out.keyOuterRect[i] = makeRect(16, ky, 388, 26);
        out.keyInnerRect[i] = makeRect(19, ky + 3, 382, 20);
    }

    // 保存 / 移除 行
    const bool confirming = ready && hasCreds && (isMachine ? model.confirmRemoveMachine : model.confirmRemoveAi);
    out.removeEnabled = ready && !saving && hasCreds && !confirming;
    auto& saveBtn = isMachine ? saveBtnM_ : saveBtnA_;
    saveBtn.enabled = ready && !saving && !confirming;
    float sy = take(28);
    float sw = saveBtn.preferredWidth(c);
    saveBtn.rect = makeRect(16, sy, sw, 28);
    float removeW = textW(c, L"移除", 11.5f, 400);
    out.removeBtnRect = makeRect(404.0f - removeW - 4.0f, sy, removeW + 4.0f, 28);

    // 移除二次确认块（块高 = 18 + 6 + 28 = 52，块后 formSpacing = 8）
    auto& cBtn = isMachine ? confirmBtnM_ : confirmBtnA_;
    auto& xBtn = isMachine ? cancelBtnM_ : cancelBtnA_;
    cBtn.visible = xBtn.visible = confirming;
    cBtn.enabled = xBtn.enabled = confirming && !saving;
    if (confirming) {
        float wy = toScreenY(yr, topInset);
        texts_.push_back({L"确认移除该服务配置？", makeRect(16, wy, 388, 18), 11.0f, 400, 2, false});
        float by = toScreenY(yr + 18.0f + 6.0f, topInset);
        float cw = cBtn.preferredWidth(c);
        cBtn.rect = makeRect(16, by, cw, 28);
        float xw = xBtn.preferredWidth(c);
        xBtn.rect = makeRect(16 + cw + 8.0f, by, xw, 28);
        yr += 52.0f + formSpacing;
    }

    // message
    const std::wstring& msg = isMachine ? model.machineMsg : model.aiMsg;
    if (!msg.empty()) {
        bool isErr = isMachine ? model.machineMsgError : model.aiMsgError;
        float mh = std::max(15.0f, c.measureTextHeight(msg, 11.0f, 400, 388.0f, true, 2.0f));
        float my = take(mh);
        texts_.push_back({msg, makeRect(16, my, 388, mh), 11.0f, 400, isErr ? 3 : 1, true});
    }

    // 去掉最后一次多算的内部 formSpacing（区块外部由外层 stack 再统一加 10）
    return yr - formSpacing - startRawY;
}

void SettingsView::layoutServices(Canvas& c) {
    const float topInset = 4.0f, stackSpacing = 10.0f;
    float yRaw = 0.0f;
    auto takeOuter = [&](float h) -> float { float sy = toScreenY(yRaw, topInset); yRaw += h + stackSpacing; return sy; };

    if (!model.credsReady) {
        const auto& msg = model.credsLoadMessage;
        float lh = std::max(16.0f, c.measureTextHeight(msg, 11.0f, 400, 388.0f, true, 2.0f));
        float ly = takeOuter(lh);
        loadMsgRect_ = makeRect(16, ly, 388, lh);
        texts_.push_back(TextItem{msg, loadMsgRect_, 11.0f, 400, model.credsLoadIsError ? 3 : 1, true});
    }

    retryBtn_.visible = !model.offline && !model.credsReady && !model.credsLoading;
    if (retryBtn_.visible) {
        float ry = takeOuter(28);
        retryBtn_.enabled = !model.credsSaving && !model.credsLoading;
        float rw = retryBtn_.preferredWidth(c);
        retryBtn_.rect = makeRect(16, ry, rw, 28);
    }

    yRaw += measureServiceSection(c, true, yRaw, topInset, machineSec_) + stackSpacing;
    separators_.push_back(makeRect(16, toScreenY(yRaw, topInset), 388, 1));
    yRaw += 1.0f + stackSpacing;
    yRaw += measureServiceSection(c, false, yRaw, topInset, aiSec_) + stackSpacing;

    const std::wstring note = L"密钥仅保存在本机的 Windows 凭据管理器中，AI 需手动触发。";
    float nh = std::max(15.0f, c.measureTextHeight(note, 11.0f, 400, 388.0f, true, 2.0f));
    float ny = toScreenY(yRaw, topInset);
    noteRect_ = makeRect(16, ny, 388, nh);
    texts_.push_back(TextItem{note, noteRect_, 11.0f, 400, 1, true});
    yRaw += nh;

    contentHeight_ = yRaw;
}

void SettingsView::drawServiceSection(Canvas& c, const Theme& theme, bool isMachine, const ServiceLayout& sl) const {
    for (int i = 0; i < sl.keyCount; ++i) {
        c.fillRoundRect(sl.keyOuterRect[i], 6.0f, theme.background);
        D2D1_RECT_F b = sl.keyOuterRect[i];
        b.left += 0.5f; b.top += 0.5f; b.right -= 0.5f; b.bottom -= 0.5f;
        c.strokeRoundRect(b, 6.0f, theme.controlBorder, 1.0f);
    }
    // 标题与右侧状态文字（draw 中直接计算绘制，颜色规则与源码一致）
    const std::wstring heading = isMachine ? L"阿里云机翻" : L"Qwen-MT-Flash";
    c.drawText(heading, sl.headingRect, 12.0f, theme.text, 600, false,
               DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, false);

    bool ready = model.credsReady;
    bool complete = isMachine
        ? (!model.savedCreds.alibabaAccessKeyID.empty() && !model.savedCreds.alibabaAccessKeySecret.empty())
        : !model.savedCreds.qwenAPIKey.empty();
    bool partial = isMachine
        ? (!model.savedCreds.alibabaAccessKeyID.empty() || !model.savedCreds.alibabaAccessKeySecret.empty())
        : !model.savedCreds.qwenAPIKey.empty();
    std::wstring st = !ready ? L"未读取" : (complete ? L"已配置" : (partial ? L"不完整" : L"未配置"));
    Color stc = (complete && ready) ? theme.success : theme.warning;
    c.drawText(st, sl.statusRect, 11.0f, stc, 400, false,
               DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, false);

    const Color remColor = theme.error.withAlpha(sl.removeEnabled ? 1.0f : 0.45f);
    c.drawText(L"移除", sl.removeBtnRect, 11.5f, remColor, 400, false,
               DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, false);
}

void SettingsView::draw(Canvas& c, const Theme& theme, double nowSec) {
    const float W = 420.0f;
    // 顶部导航栏（高 38）：左「‹ 返回」，右「图标 + 蛋蛋翻译」（严格按源码顺序）
    drawHairline(c, 38.0f, W, theme);
    if (hoveredBack_) c.fillRoundRect(backRect_, 5, theme.subtle);
    c.drawText(L"‹ 返回", D2D1_RECT_F{12, 4, 80, 34}, 12.5f, theme.text, 500, false,
               DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, false);
    float brandTitleW = textW(c, L"蛋蛋翻译", 13.0f, 600);
    drawBrandBitmap(c, brandPath_, brandRtPtr_, brandLoaded_, brandBitmap_,
                    makeRect(404.0f - brandTitleW - 6.0f - 18.0f, 10.0f, 18, 18));
    c.drawText(L"蛋蛋翻译", makeRect(404.0f - brandTitleW, 4, brandTitleW, 30), 13.0f, theme.text, 600, false,
               DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, false);

    tabs_.draw(c, theme, nowSec);

    // body 可视裁剪区域（宽度含左侧 16 到 404）
    D2D1_RECT_F clip{0.0f, bodyTop_, W, bodyBottom_};
    c.pushClip(clip);

    for (const auto& sep : separators_) c.fillRect(sep, theme.separator);
    for (const auto& item : texts_) {
        Color col = theme.text;
        switch (item.colorKind) {
        case 1: col = theme.secondaryText; break;
        case 2: col = theme.warning; break;
        case 3: col = theme.error; break;
        case 4: col = theme.success; break;
        default: break;
        }
        c.drawText(item.text, item.rect, item.size, col, item.weight, item.wrap,
                   DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 2.0f, !item.wrap);
    }

    if (selectedTab_ == 0) {
        // restore 文字按钮
        Color rc = hoveredRestore_ ? theme.text : theme.secondaryText;
        c.drawText(L"恢复默认", restoreRect_, 11.0f, rc, 400, false,
                   DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, false);
        for (int i = 0; i < 3; ++i) recorderBtns_[i].draw(c, theme, nowSec);
        orbSwitch_.draw(c, theme, nowSec);
        if (addAppBtn_.visible) {
            addAppBtn_.draw(c, theme, nowSec);
            for (const auto& chip : chips_) {
                c.fillRoundRect(chip.rect, 10.0f, theme.subtle);
                c.drawText(chip.label, chip.rect, 11.0f, chip.removable ? theme.secondaryText : theme.secondaryText.withAlpha(0.6f),
                           400, false, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, true);
            }
        }
    } else if (selectedTab_ == 1) {
        launchSwitch_.draw(c, theme, nowSec);
        pinDragSwitch_.draw(c, theme, nowSec);
        instantSwitch_.draw(c, theme, nowSec);
    } else {
        retryBtn_.draw(c, theme, nowSec);
        drawServiceSection(c, theme, true, machineSec_);
        saveBtnM_.draw(c, theme, nowSec);
        confirmBtnM_.draw(c, theme, nowSec);
        cancelBtnM_.draw(c, theme, nowSec);
        drawServiceSection(c, theme, false, aiSec_);
        saveBtnA_.draw(c, theme, nowSec);
        confirmBtnA_.draw(c, theme, nowSec);
        cancelBtnA_.draw(c, theme, nowSec);
    }
    c.popClip();
    if (!model.saveError.empty()) {
        drawHairline(c, bodyBottom_ + 1, W, theme);
        c.drawText(model.saveError, saveErrorRect_, 11.5f, theme.error, 400, true,
                   DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, 0, true);
    }
}

ChildLayout SettingsView::childLayout(bool settingsPageVisible) const {
    ChildLayout cl;
    cl.sourceVisible = false; // 设置页隐藏主界面 RichEdit
    for (int i = 0; i < 3; ++i) {
        cl.keyFieldsVisible[i] = false;
        cl.keyRects[i] = {0, 0, 0, 0};
    }
    if (!settingsPageVisible || selectedTab_ != 2) return cl;

    // 将内缩子窗口矩形与 body 可视区求交，防止原生 Edit 越界绘制到卡片外
    D2D1_RECT_F clip{16.0f, bodyTop_, 404.0f, bodyBottom_};
    auto intersectAssign = [&](int idx, const D2D1_RECT_F& inner) {
        float l = std::max(inner.left, clip.left), r = std::min(inner.right, clip.right);
        float t = std::max(inner.top, clip.top), b = std::min(inner.bottom, clip.bottom);
        if (r - l >= 20.0f && b - t >= 10.0f) {
            cl.keyFieldsVisible[idx] = true;
            cl.keyRects[idx] = makeRect(l, t, r - l, b - t);
        }
    };
    if (machineSec_.keyCount >= 2) {
        intersectAssign(0, machineSec_.keyInnerRect[0]);
        intersectAssign(1, machineSec_.keyInnerRect[1]);
    }
    if (aiSec_.keyCount >= 1) {
        intersectAssign(2, aiSec_.keyInnerRect[0]);
    }
    return cl;
}

SettingsView::Link SettingsView::linkAt(float x, float y, const std::string*& appId) const {
    if (contains(backRect_, x, y)) return Link::back;
    if (!insideBody(x, y)) return Link::none;
    if (selectedTab_ == 0) {
        if (contains(restoreRect_, x, y)) return Link::restore;
        for (const auto& chip : chips_) {
            if (chip.removable && contains(chip.rect, x, y)) {
                appId = &chip.id;
                return Link::removeApp;
            }
        }
    } else if (selectedTab_ == 2) {
        if (machineSec_.removeEnabled && contains(machineSec_.removeBtnRect, x, y)) return Link::removeMachine;
        if (aiSec_.removeEnabled && contains(aiSec_.removeBtnRect, x, y)) return Link::removeAi;
    }
    return Link::none;
}

void SettingsView::onMouse(int mouseType, float x, float y, int wheelDelta, double /*nowSec*/) {
    const bool inBody = insideBody(x, y);
    if (mouseType == 3) {
        if (inBody) {
            const float topInset = selectedTab_ == 1 ? 6.0f : 4.0f;
            const float viewH = std::max(1.0f, bodyBottom_ - bodyTop_ - topInset);
            const float maxScroll = std::max(0.0f, contentHeight_ - viewH);
            scrollY_ = std::clamp(scrollY_ - static_cast<float>(wheelDelta) * (36.0f / 120.0f), 0.0f, maxScroll);
        }
        return;
    }
    const std::string* appId = nullptr;
    const auto link = mouseType == 4 ? Link::none : linkAt(x, y, appId);
    hoveredBack_ = link == Link::back;
    hoveredRestore_ = link == Link::restore;
    if (mouseType == 1) {
        pressedLink_ = link;
        if (appId) pressedApp_ = *appId;
        else pressedApp_.clear();
        tabs_.onMouseDown(x, y);
    } else if (mouseType == 2) {
        const auto pressed = pressedLink_;
        pressedLink_ = Link::none;
        if (tabs_.onMouseUp(x, y)) return;
        if (pressed != Link::none && pressed == link) {
            switch (link) {
            case Link::back: if (callbacks.onBack) callbacks.onBack(); break;
            case Link::restore: if (callbacks.onRestoreDefaults) callbacks.onRestoreDefaults(); break;
            case Link::removeApp:
                if (pressedApp_ == *appId && callbacks.onRemoveExcluded) callbacks.onRemoveExcluded(*appId);
                break;
            case Link::removeMachine:
            case Link::removeAi:
                if (callbacks.onCredRequestRemoval) callbacks.onCredRequestRemoval(link == Link::removeMachine ? 0 : 1);
                break;
            default: break;
            }
            return;
        }
    } else if (mouseType == 0) tabs_.onMouseMove(x, y);
    else if (mouseType == 4) tabs_.onMouseLeave();

    // 松开时也要通知划出正文或刚隐藏的按钮，结束按压态，但不能命中裁剪区以外的控件。
    auto route = [&](auto& button) {
        if (mouseType == 2) button.onMouseUp(inBody ? x : -1.0f, y);
        else if (!inBody || mouseType == 4) button.onMouseLeave();
        else if (mouseType == 0) button.onMouseMove(x, y);
        else if (mouseType == 1) button.onMouseDown(x, y);
    };
    if (selectedTab_ == 0) {
        for (auto& btn : recorderBtns_) route(btn);
        route(orbSwitch_);
        route(addAppBtn_);
    } else if (selectedTab_ == 1) {
        route(launchSwitch_);
        route(pinDragSwitch_);
        route(instantSwitch_);
    } else {
        for (auto* btn : {&retryBtn_, &saveBtnM_, &confirmBtnM_, &cancelBtnM_, &saveBtnA_, &confirmBtnA_, &cancelBtnA_}) route(*btn);
    }
}

} // namespace dandan
