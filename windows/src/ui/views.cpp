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
    if (!loaded || cachedRt != c.target() || !bmp) {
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
        c.target()->DrawBitmap(bmp.Get(), &rectDip, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr, nullptr);
    }
}

std::vector<TextRun> runsWithAlpha(std::vector<TextRun> runs, float alphaMul) {
    if (alphaMul >= 0.999f) return runs;
    for (auto& r : runs) r.color.a *= alphaMul;
    return runs;
}

void allocateResultHeights(float availableForResults, float primaryDesired, float aiDesired, bool aiVisible,
                           float& outPrimary, float& outAi) {
    float available = std::max(0.0f, availableForResults);
    if (!aiVisible) {
        outPrimary = std::min(primaryDesired, available);
        outAi = 0.0f;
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

void ResultPaneView::display(std::optional<Output> result, bool current, float slideDX, bool windowVisible, double nowSec) {
    uint64_t newPub = result ? result->publication : 0;
    bool isStale = result.has_value() && !current;
    bool oldStale = output_.has_value() && !current_;
    bool changed = (result.has_value() != output_.has_value()) || (result.has_value() && output_.has_value() && newPub != lastPublication_);
    bool staleChanged = (isStale != oldStale);

    if (changed || staleChanged) copiedUntilSec_ = -1;

    if (result.has_value() && windowVisible && changed) {
        revealStartSec_ = nowSec;
        revealDx_ = slideDX;
        revealDy_ = (slideDX == 0.0f) ? 4.0f : 0.0f;
    }
    if (changed && newPub != lastPublication_ && newPub != 0) {
        scrollOffset_ = 0.0f; // 新结果滚回顶部
    }
    output_ = std::move(result);
    current_ = current;
    lastPublication_ = newPub;
}

float ResultPaneView::desiredHeight(Canvas& c) {
    headerHeight_ = output_.has_value() ? 26.0f : 0.0f;
    docHeight_ = 24.0f;
    if (output_.has_value()) {
        std::wstring wtext = utf8ToWide(output_->text);
        std::vector<TextRun> runs = buildRuns(wtext, !current_, Theme::forDarkMode(false));
        docHeight_ = std::max(22.0f, c.measureRichHeight(wtext, runs, 13.5f, 388.0f, 4.0f));
    }
    return headerHeight_ + 22.0f + std::min(docHeight_, 240.0f);
}

void ResultPaneView::layout(const D2D1_RECT_F& b) {
    bounds = b;
    headerHeight_ = output_.has_value() ? 26.0f : 0.0f;
    float bw = std::max(1.0f, b.right - b.left);
    float bh = std::max(0.0f, b.bottom - b.top);
    float w = std::max(1.0f, bw - 32.0f);
    float h = std::max(0.0f, std::min(docHeight_, bh - headerHeight_ - 22.0f));
    scrollRect_ = D2D1_RECT_F{b.left + 16.0f, b.top + 11.0f + headerHeight_, b.left + 16.0f + w, b.top + 11.0f + headerHeight_ + h};
    float maxScroll = std::max(0.0f, docHeight_ - h);
    scrollOffset_ = std::clamp(scrollOffset_, 0.0f, maxScroll);
}

std::vector<TextRun> ResultPaneView::buildRuns(const std::wstring& text, bool isStale, const Theme& theme) const {
    Color defaultColor = isStale ? theme.secondaryText : theme.text;
    std::vector<TextRun> runs;
    runs.push_back(TextRun{0, text.size(), 13.5f, 400, defaultColor});

    if (output_ && output_->source == OutputSource::dictionary) {
        size_t lineEnd = text.find(L'\n');
        if (lineEnd == std::wstring::npos) lineEnd = text.size();
        size_t sep = text.find(L"  /", 0);
        if (sep != std::wstring::npos && sep < lineEnd) {
            runs.push_back(TextRun{0, sep, 16.0f, 600, defaultColor});
            runs.push_back(TextRun{sep, lineEnd - sep, 12.5f, 400, theme.secondaryText});
        }
        size_t lemma = text.find(L"\n\n原形释义");
        if (lemma != std::wstring::npos) {
            runs.push_back(TextRun{lemma, text.size() - lemma, 12.0f, 400, theme.secondaryText});
        }
    }
    return runs;
}

void ResultPaneView::draw(Canvas& c, const Theme& theme, double nowSec) {
    layout(bounds);

    float alphaMul = 1.0f, dx = 0.0f, dy = 0.0f;
    if (revealStartSec_ >= 0 && nowSec - revealStartSec_ < motion::kContentFade + 0.05) {
        double dur = motion::reduceMotion() ? motion::kReducedFade : motion::kContentFade;
        double t = std::clamp((nowSec - revealStartSec_) / dur, 0.0, 1.0);
        double e = motion::easeOut(t);
        alphaMul = motion::reduceMotion() ? 1.0f : static_cast<float>(t);
        dx = motion::reduceMotion() ? 0.0f : static_cast<float>((1.0 - e) * revealDx_);
        dy = motion::reduceMotion() ? 0.0f : static_cast<float>((1.0 - e) * revealDy_);
    }

    if (!output_.has_value()) {
        if (!placeholder.empty()) {
            c.drawText(placeholder, D2D1_RECT_F{bounds.left + 16, bounds.top + 11, bounds.right - 16, bounds.bottom},
                       12.5f, theme.secondaryText, 400, true, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, 4.0f, true);
        }
        return;
    }

    c.pushTransform(1.0f, 1.0f, dx, dy, 0.0f, 0.0f);

    Color lineColor = output_->source == OutputSource::dictionary ? theme.success : theme.text;
    lineColor.a *= alphaMul;
    float lineH = std::max(0.0f, (bounds.bottom - bounds.top) - 26.0f);
    if (lineH > 0) {
        c.fillRect(D2D1_RECT_F{bounds.left, bounds.top + 13.0f, bounds.left + 2.5f, bounds.top + 13.0f + lineH}, lineColor);
    }

    std::wstring title = utf8ToWide(sourceLabel(output_->source));
    size_t sp = title.find(L' ');
    size_t prefixLen = (sp == std::wstring::npos) ? title.size() : sp;
    Color prefixColor = (output_->source == OutputSource::dictionary ? theme.success : theme.text).withAlpha(alphaMul);
    Color secColor = theme.secondaryText.withAlpha(alphaMul);
    std::vector<TextRun> headRuns;
    headRuns.push_back(TextRun{0, title.size(), 11.0f, 400, secColor});
    headRuns.push_back(TextRun{0, prefixLen, 11.0f, 600, prefixColor});
    D2D1_RECT_F headBox{bounds.left + 16.0f, bounds.top + 13.0f, bounds.right - 100.0f, bounds.top + 34.0f};
    c.drawRichText(title, headRuns, headBox, 11.0f, secColor, 2.0f);

    if (!current_) {
        float fullSourceW = textW(c, title, 11.0f, 400);
        float sx = bounds.left + 16.0f + fullSourceW + 8.0f;
        c.drawText(L"待更新", D2D1_RECT_F{sx, bounds.top + 13.0f, sx + 60.0f, bounds.top + 30.0f},
                   11.0f, theme.warning.withAlpha(alphaMul), 400, false, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, 2.0f, true);
    }

    if (current_) {
        bool copied = nowSec < copiedUntilSec_;
        std::wstring ct = copied ? L"已复制" : L"复制";
        c.drawText(ct, D2D1_RECT_F{bounds.right - 91.0f, bounds.top + 9.0f, bounds.right - 11.0f, bounds.top + 31.0f},
                   11.0f, theme.text.withAlpha(alphaMul), 400, false, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 2.0f, false);
    }

    c.pushClip(scrollRect_);
    c.pushTransform(1.0f, 1.0f, 0.0f, -scrollOffset_, 0.0f, 0.0f);
    std::wstring wtext = utf8ToWide(output_->text);
    std::vector<TextRun> runs = runsWithAlpha(buildRuns(wtext, !current_, theme), alphaMul);
    D2D1_RECT_F textBox{scrollRect_.left, scrollRect_.top, scrollRect_.right, scrollRect_.top + docHeight_ + 20.0f};
    c.drawRichText(wtext, runs, textBox, 13.5f, theme.text.withAlpha(alphaMul), 4.0f);
    c.popTransform();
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
}

bool ResultPaneView::hitTest(float x, float y) const {
    return x >= bounds.left && x <= bounds.right && y >= bounds.top && y <= bounds.bottom;
}

void ResultPaneView::onMouseMove(float x, float y) { (void)x; (void)y; }

bool ResultPaneView::onMouseUp(float x, float y) {
    if (canCopy() && x >= bounds.right - 91.0f && x <= bounds.right - 11.0f && y >= bounds.top + 9.0f && y <= bounds.top + 31.0f) {
        if (onCopy) {
            bool ok = onCopy();
            copiedUntilSec_ = ok ? (motion::nowSeconds() + 1.5) : -1.0;
        }
        return true;
    }
    return false;
}

void ResultPaneView::markCopyResult(bool ok) {
    copiedUntilSec_ = ok ? (motion::nowSeconds() + 1.5) : -1.0;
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
    primaryBtn_.title = L"翻译  ↩";
    primaryBtn_.onClick = [this] { if (callbacks.onPrimaryTranslate) callbacks.onPrimaryTranslate(); };
    qwenBtn_.primary = false;
    qwenBtn_.title = L"AI  Ctrl+Shift+↩";
    qwenBtn_.onClick = [this] { if (callbacks.onQwenTranslate) callbacks.onQwenTranslate(); };

    statusActionBtn_.onClick = [this] { if (callbacks.onStatusAction) callbacks.onStatusAction(); };
}

float MainView::layout(Canvas& c, double nowSec) {
    const float W = 420.0f;
    const bool isRecognizing = model.isRecognizing;
    bool qwenVis = model.aiVisible && !isRecognizing;
    qwenVisible_ = qwenVis;

    // 同步结果栏数据（display 内部幂等：仅 publication 或 stale 变化才触发动画/复位滚动）
    primaryPane_.placeholder = isRecognizing ? L"" : model.primaryPlaceholder;
    qwenPane_.placeholder = model.aiPlaceholder;
    if (isRecognizing) {
        primaryPane_.display(std::nullopt, false, 0.0f, false, nowSec);
        qwenPane_.display(std::nullopt, false, 0.0f, false, nowSec);
    } else {
        primaryPane_.display(model.primary, model.primaryCurrent, model.historySlideDX, true, nowSec);
        qwenPane_.display(model.ai, model.aiCurrent, model.historySlideDX, true, nowSec);
    }

    histPrev_.rect = makeRect(262, 4, 26, 26);
    histNext_.rect = makeRect(292, 4, 26, 26);
    pinBtn_.rect = makeRect(322, 4, 26, 26);
    ocrBtn_.rect = makeRect(352, 4, 26, 26);
    settingsBtn_.rect = makeRect(382, 4, 26, 26);
    ocrBtn_.tooltip = L"截图 " + model.screenshotShortcutHint;
    pinBtn_.symbol = model.pinned ? "pin.fill" : "pin";
    pinBtn_.active = model.pinned;

    bool hasText = !isRecognizing && !trim(wideToUtf8(model.sourceText)).empty();
    bool pending = !isRecognizing && model.pendingConfirmation;
    dirPill_.title = model.directionTitle;
    dirPill_.locked = model.directionLocked;
    dirPill_.enabled = hasText;
    mergeBtn_.visible = !isRecognizing && model.sourceText.find(L'\n') != std::wstring::npos;
    clearBtn_.visible = !isRecognizing && !model.sourceText.empty();
    primaryBtn_.enabled = hasText && !pending;
    qwenBtn_.enabled = hasText && !pending;
    histPrev_.enabled = !isRecognizing && model.canGoBackHistory;
    histNext_.enabled = !isRecognizing && model.canGoForwardHistory;

    float measuredInput = model.sourceText.empty() ? 0.0f : c.measureTextHeight(model.sourceText, 15.0f, 400, 388.0f, true, 2.0f);
    float resultMinimum = qwenVis ? 129.0f : 64.0f;
    float errorHeight = 0.0f;
    if (!model.detailBanner.empty()) {
        float fullH = c.measureTextHeight(model.detailBanner, 11.5f, 400, 388.0f, true, 4.0f);
        float available = maxPanelHeight_ - 165.0f - 47.0f - resultMinimum - 16.0f;
        float viewport = std::min(std::min(fullH, 54.0f), std::max(20.0f, available));
        errorHeight = viewport + 16.0f;
    }
    float maxInput = std::max(47.0f, maxPanelHeight_ - 165.0f - errorHeight - resultMinimum);
    float inputHeight = std::min(std::max(47.0f, measuredInput), 124.0f);
    inputHeight = std::min(inputHeight, maxInput);

    topSepY_ = 34.0f;
    inputSepY_ = 90.0f + inputHeight;
    float toolTop = 48.0f + inputHeight + 8.0f;
    float dirW = dirPill_.preferredWidth(c);
    dirPill_.rect = makeRect(16, toolTop + 1, dirW, 22);
    clearBtn_.rect = makeRect(378, toolTop - 1, 26, 26);
    float mergeW = mergeBtn_.preferredWidth(c);
    float mergeRight = clearBtn_.visible ? (clearBtn_.rect.left - 6.0f) : 404.0f;
    mergeBtn_.rect = makeRect(mergeRight - mergeW, toolTop + 1, mergeW, 22);

    float actionTop = 91.0f + inputHeight;
    actionSepY_ = actionTop + 42.0f;
    float pw = primaryBtn_.preferredWidth(c);
    float qw = qwenBtn_.preferredWidth(c);
    primaryBtn_.rect = makeRect(16, actionTop + 7, pw, 28);
    qwenBtn_.rect = makeRect(16 + pw + 7, actionTop + 7, qw, 28);
    primaryBtn_.visible = true;
    qwenBtn_.visible = true;

    statusActionBtn_.title = model.statusActionTitle;
    statusActionBtn_.visible = model.statusActionVisible;
    float actionRightX = 404.0f;
    if (statusActionBtn_.visible) {
        float sw = statusActionBtn_.preferredWidth(c);
        statusActionBtn_.rect = makeRect(actionRightX - sw, actionTop + 10, sw, 22);
        actionRightX = statusActionBtn_.rect.left - 7.0f;
    }
    statusPulseShown_ = model.isWorking;
    float pulseSpaceW = statusPulseShown_ ? 11.0f : 0.0f;
    float maxStatusW = std::max(20.0f, actionRightX - qwenBtn_.rect.right - 16.0f - pulseSpaceW);
    float statusTextW = std::min(maxStatusW, textW(c, model.statusText, 11.0f, 400));
    float statusTextLeft = actionRightX - statusTextW;
    statusTextRect_ = makeRect(statusTextLeft, actionTop, statusTextW, 42.0f);
    statusPulseCenterX_ = statusTextLeft - 5.0f - 3.0f;

    errorRect_ = makeRect(0, actionSepY_ + 1.0f, W, errorHeight);

    float chromeHeight = 165.0f + inputHeight + errorHeight;
    float availableResults = std::max(0.0f, maxPanelHeight_ - chromeHeight);
    float primaryDesiredH = (model.primary == std::nullopt || isRecognizing) ? 56.0f : std::max(64.0f, primaryPane_.desiredHeight(c));
    float aiDesiredH = qwenVis ? std::max(64.0f, qwenPane_.desiredHeight(c)) : 0.0f;
    float allocPrimary = 0, allocAI = 0;
    allocateResultHeights(availableResults, primaryDesiredH, aiDesiredH, qwenVis, allocPrimary, allocAI);

    preferredHeight_ = chromeHeight + allocPrimary + (qwenVis ? (allocAI + 1.0f) : 0.0f);

    float resY = actionSepY_ + 1.0f + errorHeight;
    primaryBounds_ = makeRect(0, resY, W, allocPrimary);
    primaryPane_.layout(primaryBounds_);
    if (qwenVis) {
        qwenBounds_ = makeRect(0, primaryBounds_.bottom + 1.0f, W, allocAI);
        qwenPane_.layout(qwenBounds_);
    } else {
        qwenBounds_ = makeRect(0, 0, 0, 0);
        qwenPane_.layout(qwenBounds_);
    }

    footerSepY_ = preferredHeight_ - 31.0f;

    childLayout_.sourceVisible = true;
    childLayout_.sourceRect = makeRect(16, 48, 388, inputHeight);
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

    dirPill_.draw(c, theme, nowSec);
    if (mergeBtn_.visible) mergeBtn_.draw(c, theme, nowSec);
    if (clearBtn_.visible) clearBtn_.draw(c, theme, nowSec);
    drawHairline(c, inputSepY_, W, theme);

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

    if (model.isRecognizing) {
        // 识别期间隐藏旧结果（pane 已 display nullopt，画主栏占位框即可）
        c.drawText(L"", primaryBounds_, 11.0f, theme.text);
    } else {
        primaryPane_.draw(c, theme, nowSec);
        if (qwenVisible_) {
            drawHairline(c, primaryBounds_.bottom, W, theme);
            qwenPane_.draw(c, theme, nowSec);
        }
    }

    drawHairline(c, footerSepY_, W, theme);
    Color sc = model.shortcutConflict ? theme.warning : theme.secondaryText;
    c.drawText(model.shortcutHint, D2D1_RECT_F{16, footerSepY_ + 1, 250, footerSepY_ + 31}, 11.0f, sc, 400, false,
               DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, true);
    c.drawText(L"退出", D2D1_RECT_F{W - 16 - 80, footerSepY_ + 1, W - 16, footerSepY_ + 31}, 11.0f, theme.secondaryText, 400, false,
               DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, false);
}

void MainView::onMouse(int mouseType, float x, float y, int wheelDelta, double nowSec) {
    if (mouseType == 0 || mouseType == 1 || mouseType == 2) {
        IconButton* arr[6] = {&histPrev_, &histNext_, &pinBtn_, &ocrBtn_, &settingsBtn_, &clearBtn_};
        for (auto* b : arr) {
            if (!b->visible) { b->onMouseLeave(); continue; }
            if (mouseType == 0) b->onMouseMove(x, y);
            else if (mouseType == 1) { b->onMouseDown(x, y); }
            else if (mouseType == 2) b->onMouseUp(x, y);
        }
        auto routeGeneric = [&](auto& btn) {
            if (!btn.visible) return;
            if (mouseType == 0) btn.onMouseMove(x, y);
            else if (mouseType == 1) btn.onMouseDown(x, y);
            else if (mouseType == 2) btn.onMouseUp(x, y);
        };
        routeGeneric(dirPill_);
        routeGeneric(mergeBtn_);
        routeGeneric(primaryBtn_);
        routeGeneric(qwenBtn_);
        routeGeneric(statusActionBtn_);

        if (mouseType == 0) { primaryPane_.onMouseMove(x, y); if (qwenVisible_) qwenPane_.onMouseMove(x, y); }
        if (mouseType == 2) {
            if (!primaryPane_.onMouseUp(x, y) && qwenVisible_) qwenPane_.onMouseUp(x, y);
        }
        (void)nowSec;
    } else if (mouseType == 3) {
        if (qwenVisible_ && qwenPane_.hitTest(x, y)) qwenPane_.onWheel(wheelDelta);
        else if (primaryPane_.hitTest(x, y)) primaryPane_.onWheel(wheelDelta);
    }
}

// ============================================================================
// SettingsView
// ============================================================================

namespace {
std::wstring hotKeyActionTitle(HotKeyAction a) {
    switch (a) {
    case HotKeyAction::toggleInput: return L"唤起窗口";
    case HotKeyAction::translateSelection: return L"划词翻译";
    case HotKeyAction::translateScreenshot: return L"截图翻译";
    }
    return L"";
}
} // namespace

SettingsView::SettingsView() {
    tabs_.labels = {L"触发", L"常规", L"服务"};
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
    selectedTab_ = tab;
    tabs_.select(tab, animated, nowSec);
    scrollY_ = 0;
}

void SettingsView::layout(Canvas& c, float windowHeightDip, double nowSec) {
    windowHeight_ = windowHeightDip;
    backRect_ = makeRect(12, 6, 52, 26);
    tabs_.rect = makeRect(16, 48, 388, 30);
    tabs_.selectedIndex = selectedTab_;
    bodyTop_ = 84.0f;
    bodyBottom_ = windowHeight_ - 10.0f;

    for (int pass = 0; pass < 2; ++pass) {
        texts_.clear();
        separators_.clear();
        chips_.clear();
        float topInset = (selectedTab_ == 1) ? 6.0f : 4.0f;
        if (selectedTab_ == 0) layoutTriggers(c, nowSec);
        else if (selectedTab_ == 1) layoutGeneral(c, nowSec);
        else layoutServices(c, nowSec);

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
    restoreVisible_ = true;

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
    blacklistVisible_ = model.floatingOrbOn;
    if (blacklistVisible_) {
        float hy = nextItem(22);
        addText(L"排除应用", 16, 200, hy, 22, 11.0f, 400, 1, false);
        float aw = addAppBtn_.preferredWidth(c);
        addAppBtn_.rect = makeRect(404.0f - aw, hy, aw, 22);
        addAppBtn_.visible = true;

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
            chips_.push_back(ChipItem{makeRect(xCursor, rowY, cw, chipH), app.id, removable});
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

float SettingsView::measureServiceSection(Canvas& c, bool isMachine, float /*startScreenY*/, float startRawY, float topInset, double nowSec, ServiceLayout& out) {
    (void)nowSec;
    float yr = startRawY;
    const float formSpacing = 8.0f;
    auto take = [&](float h) -> float { float sy = toScreenY(yr, topInset); yr += h + formSpacing; return sy; };
    auto addText = [&](const std::wstring& t, float x, float w, float y, float h, float size, int weight, int kind, bool alignRight) {
        texts_.push_back(TextItem{t, makeRect(x, y, w, h), size, weight, kind, false});
        (void)alignRight;
    };

    bool ready = model.credsReady;
    bool saving = model.credsSaving;
    bool complete = isMachine
        ? (!model.savedCreds.alibabaAccessKeyID.empty() && !model.savedCreds.alibabaAccessKeySecret.empty())
        : !model.savedCreds.qwenAPIKey.empty();
    bool partial = isMachine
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
    bool confirming = isMachine ? model.confirmRemoveMachine : model.confirmRemoveAi;
    auto& saveBtn = isMachine ? saveBtnM_ : saveBtnA_;
    saveBtn.enabled = ready && !saving && !confirming;
    float sy = take(28);
    float sw = saveBtn.preferredWidth(c);
    saveBtn.rect = makeRect(16, sy, sw, 28);
    out.saveBtnRect = saveBtn.rect;
    float removeW = textW(c, L"移除", 11.5f, 400);
    out.removeBtnRect = makeRect(404.0f - removeW - 4.0f, sy, removeW + 4.0f, 28);

    // 移除二次确认块（块高 = 18 + 6 + 28 = 52，块后 formSpacing = 8）
    out.confirmVisible = confirming;
    if (confirming) {
        float wy = toScreenY(yr, topInset);
        addText(L"确认移除该服务配置？", 16, 388, wy, 18, 11.0f, 400, 2, false);
        float by = toScreenY(yr + 18.0f + 6.0f, topInset);
        auto& cBtn = isMachine ? confirmBtnM_ : confirmBtnA_;
        auto& xBtn = isMachine ? cancelBtnM_ : cancelBtnA_;
        cBtn.enabled = ready && !saving;
        xBtn.enabled = !saving;
        float cw = cBtn.preferredWidth(c);
        cBtn.rect = makeRect(16, by, cw, 28);
        float xw = xBtn.preferredWidth(c);
        xBtn.rect = makeRect(16 + cw + 8.0f, by, xw, 28);
        out.confirmBtnRect = cBtn.rect;
        out.cancelBtnRect = xBtn.rect;
        out.confirmBoxRect = makeRect(16, wy, 388, (by + 28.0f) - wy);
        yr += 52.0f + formSpacing;
    }

    // message
    const std::wstring& msg = isMachine ? model.machineMsg : model.aiMsg;
    out.msgVisible = !msg.empty();
    if (out.msgVisible) {
        bool isErr = isMachine ? model.machineMsgError : model.aiMsgError;
        float mh = std::max(15.0f, c.measureTextHeight(msg, 11.0f, 400, 388.0f, true, 2.0f));
        float my = take(mh);
        out.msgRect = makeRect(16, my, 388, mh);
        addText(msg, 16, 388, my, mh, 11.0f, 400, isErr ? 3 : 1, false);
    }

    // 去掉最后一次多算的内部 formSpacing（区块外部由外层 stack 再统一加 10）
    out.totalHeight = yr - formSpacing - startRawY;
    (void)complete; (void)partial;
    return out.totalHeight;
}

void SettingsView::layoutServices(Canvas& c, double nowSec) {
    const float topInset = 4.0f, stackSpacing = 10.0f;
    float yRaw = 0.0f;
    auto takeOuter = [&](float h) -> float { float sy = toScreenY(yRaw, topInset); yRaw += h + stackSpacing; return sy; };

    loadMsgVisible_ = !model.credsReady;
    if (loadMsgVisible_) {
        std::wstring msg = model.credsLoadMessage;
        float lh = std::max(16.0f, c.measureTextHeight(msg, 11.0f, 400, 388.0f, true, 2.0f));
        float ly = takeOuter(lh);
        loadMsgRect_ = makeRect(16, ly, 388, lh);
        texts_.push_back(TextItem{msg, loadMsgRect_, 11.0f, 400, model.credsLoadIsError ? 3 : 1, true});
    }

    retryVisible_ = !model.credsReady && !model.credsLoading;
    if (retryVisible_) {
        float ry = takeOuter(28);
        retryBtn_.enabled = !model.credsSaving && !model.credsLoading;
        float rw = retryBtn_.preferredWidth(c);
        retryBtn_.rect = makeRect(16, ry, rw, 28);
        retryBtnRect_ = retryBtn_.rect;
    }

    float mStart = yRaw;
    measureServiceSection(c, true, toScreenY(yRaw, topInset), mStart, topInset, nowSec, machineSec_);
    yRaw = mStart + machineSec_.totalHeight + stackSpacing;
    separators_.push_back(makeRect(16, toScreenY(yRaw - stackSpacing, topInset), 388, 1)); // 分割线占 stack 一个 item 位置

    // 分割线自身占 1 DIP + 外层间距 10：上面 yRaw 已加了一个 stackSpacing，需要再加分割线 1 + 间距 10 太厚，精确对齐：
    // 外层 stack items: [loadMessage?, retryButton?, machineSection, separator, aiSection, note]
    // machineSection 结束后加 stackSpacing(10) 到 separator 顶；separator 占 1 后再加 stackSpacing(10) 到 aiSection
    yRaw = mStart + machineSec_.totalHeight + stackSpacing; // separator 起点 yRaw
    separators_.back() = makeRect(16, toScreenY(yRaw, topInset), 388, 1);
    yRaw += 1.0f + stackSpacing;

    float aStart = yRaw;
    measureServiceSection(c, false, toScreenY(yRaw, topInset), aStart, topInset, nowSec, aiSec_);
    yRaw = aStart + aiSec_.totalHeight + stackSpacing;

    std::wstring note = L"仅存本机钥匙串，AI 需手动触发";
    float nh = std::max(15.0f, c.measureTextHeight(note, 11.0f, 400, 388.0f, true, 2.0f));
    float ny = toScreenY(yRaw, topInset);
    noteRect_ = makeRect(16, ny, 388, nh);
    texts_.push_back(TextItem{note, noteRect_, 11.0f, 400, 1, true});
    yRaw += nh;

    contentHeight_ = yRaw;

    // 确认块展开淡入计时
    if (model.confirmRemoveMachine && !prevConfirmM_) confirmShownAtM_ = nowSec;
    if (model.confirmRemoveAi && !prevConfirmA_) confirmShownAtA_ = nowSec;
    prevConfirmM_ = model.confirmRemoveMachine;
    prevConfirmA_ = model.confirmRemoveAi;
}

void SettingsView::drawServiceSection(Canvas& c, const Theme& theme, bool isMachine, const ServiceLayout& sl, double nowSec) const {
    // 注意：此方法画的是与 layout 坐标一致的外部矩形（keyOuterRect、removeBtn 文字、确认块描边），文本由统一 texts_ 绘制
    (void)nowSec;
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

    // 移除红色文字按钮
    bool hasCreds = isMachine
        ? (!model.savedCreds.alibabaAccessKeyID.empty() || !model.savedCreds.alibabaAccessKeySecret.empty())
        : !model.savedCreds.qwenAPIKey.empty();
    bool remEnabled = ready && !model.credsSaving && hasCreds && !(isMachine ? model.confirmRemoveMachine : model.confirmRemoveAi);
    Color remColor = theme.error.withAlpha(remEnabled ? 1.0f : 0.45f);
    c.drawText(L"移除", sl.removeBtnRect, 11.5f, remColor, 400, false,
               DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, false);
}

void SettingsView::draw(Canvas& c, const Theme& theme, double nowSec) {
    const float W = 420.0f;
    // 顶部导航栏（高 38）：左「‹ 返回」，右「图标 + 蛋蛋翻译」（严格按源码顺序）
    drawHairline(c, 38.0f, W, theme);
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
        if (blacklistVisible_) {
            addAppBtn_.draw(c, theme, nowSec);
            for (const auto& chip : chips_) {
                c.fillRoundRect(chip.rect, 10.0f, theme.subtle);
                std::wstring label;
                for (const auto& app : model.excludedApps) {
                    if (app.id == chip.id) { label = utf8ToWide(chip.removable ? app.name + " ×" : app.name); break; }
                }
                c.drawText(label, chip.rect, 11.0f, chip.removable ? theme.secondaryText : theme.secondaryText.withAlpha(0.6f),
                           400, false, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, 0.0f, true);
            }
        }
    } else if (selectedTab_ == 1) {
        launchSwitch_.draw(c, theme, nowSec);
        pinDragSwitch_.draw(c, theme, nowSec);
        instantSwitch_.draw(c, theme, nowSec);
    } else {
        retryBtn_.draw(c, theme, nowSec);
        drawServiceSection(c, theme, true, machineSec_, nowSec);
        saveBtnM_.draw(c, theme, nowSec);
        if (machineSec_.confirmVisible) {
            confirmBtnM_.draw(c, theme, nowSec);
            cancelBtnM_.draw(c, theme, nowSec);
        }
        drawServiceSection(c, theme, false, aiSec_, nowSec);
        saveBtnA_.draw(c, theme, nowSec);
        if (aiSec_.confirmVisible) {
            confirmBtnA_.draw(c, theme, nowSec);
            cancelBtnA_.draw(c, theme, nowSec);
        }
    }
    c.popClip();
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

void SettingsView::onMouse(int mouseType, float x, float y, int wheelDelta, double nowSec) {
    // TabBar
    if (tabs_.hitTest(x, y)) {
        if (mouseType == 0) tabs_.onMouseMove(x, y);
        else if (mouseType == 1) tabs_.onMouseDown(x, y);
        else if (mouseType == 2) tabs_.onMouseUp(x, y);
    } else {
        if (mouseType == 0) tabs_.onMouseLeave();
        else if (mouseType == 2) tabs_.onMouseUp(-100, -100);
    }

    // 返回按钮
    if (mouseType == 0) hoveredBack_ = hit(backRect_, x, y);
    else if (mouseType == 2 && hit(backRect_, x, y)) {
        if (callbacks.onBack) callbacks.onBack();
        return;
    }

    if (mouseType == 3) {
        if (insideBody(x, y)) {
            float topInset = (selectedTab_ == 1) ? 6.0f : 4.0f;
            float viewH = std::max(1.0f, bodyBottom_ - bodyTop_ - topInset);
            float maxScroll = std::max(0.0f, contentHeight_ - viewH);
            scrollY_ = std::clamp(scrollY_ - (static_cast<float>(wheelDelta) / 120.0f) * 36.0f, 0.0f, maxScroll);
        }
        return;
    }

    bool inBody = insideBody(x, y);
    if (selectedTab_ == 0) {
        if (mouseType == 0) hoveredRestore_ = inBody && hit(restoreRect_, x, y);
        for (int i = 0; i < 3; ++i) {
            auto& b = recorderBtns_[i];
            if (!inBody && mouseType != 2) b.onMouseLeave();
            else if (mouseType == 0) b.onMouseMove(x, y);
            else if (mouseType == 1 && inBody) b.onMouseDown(x, y);
            else if (mouseType == 2) b.onMouseUp(x, y);
        }
        if (inBody || mouseType == 2) {
            if (mouseType == 0) {
                orbSwitch_.onMouseMove(x, y);
                addAppBtn_.onMouseMove(x, y);
            } else if (mouseType == 1 && inBody) {
                orbSwitch_.onMouseDown(x, y);
                addAppBtn_.onMouseDown(x, y);
            } else if (mouseType == 2) {
                orbSwitch_.onMouseUp(x, y);
                addAppBtn_.onMouseUp(x, y);
            }
        }
        if (mouseType == 2 && inBody) {
            if (hit(restoreRect_, x, y) && callbacks.onRestoreDefaults) callbacks.onRestoreDefaults();
            else {
                for (const auto& chip : chips_) {
                    if (chip.removable && hit(chip.rect, x, y)) {
                        if (callbacks.onRemoveExcluded) callbacks.onRemoveExcluded(chip.id);
                        break;
                    }
                }
            }
        }
    } else if (selectedTab_ == 1) {
        auto routeSw = [&](ToggleSwitch& sw) {
            if (!inBody && mouseType != 2) sw.onMouseLeave();
            else if (mouseType == 0) sw.onMouseMove(x, y);
            else if (mouseType == 1 && inBody) sw.onMouseDown(x, y);
            else if (mouseType == 2) sw.onMouseUp(x, y);
        };
        routeSw(launchSwitch_);
        routeSw(pinDragSwitch_);
        routeSw(instantSwitch_);
    } else {
        auto routeBtn = [&](ActionButton& btn) {
            if (!inBody && mouseType != 2) btn.onMouseLeave();
            else if (mouseType == 0) btn.onMouseMove(x, y);
            else if (mouseType == 1 && inBody) btn.onMouseDown(x, y);
            else if (mouseType == 2) btn.onMouseUp(x, y);
        };
        if (retryVisible_) routeBtn(retryBtn_);
        routeBtn(saveBtnM_); routeBtn(confirmBtnM_); routeBtn(cancelBtnM_);
        routeBtn(saveBtnA_); routeBtn(confirmBtnA_); routeBtn(cancelBtnA_);

        // 「移除」文字按钮：在按钮行内且未处于确认态可点（调用外部 onCredRequestRemoval）
        if (mouseType == 2 && inBody) {
            if (machineSec_.removeBtnRect.right > machineSec_.removeBtnRect.left && hit(machineSec_.removeBtnRect, x, y)) {
                if (callbacks.onCredRequestRemoval) callbacks.onCredRequestRemoval(0);
            } else if (hit(aiSec_.removeBtnRect, x, y)) {
                if (callbacks.onCredRequestRemoval) callbacks.onCredRequestRemoval(1);
            }
        }
    }
    (void)nowSec;
}

} // namespace dandan
