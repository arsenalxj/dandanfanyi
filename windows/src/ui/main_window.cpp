#include "main_window.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d2d1helper.h>
#include <windowsx.h>
#include <dwrite_2.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <richedit.h>
#include <richole.h>
#include <imm.h>
#include <cmath>
#include <algorithm>

namespace dandan {

namespace {
constexpr wchar_t kWindowClassName[] = L"DandanFloatingWindowClass";
constexpr wchar_t kRichEditClass[] = L"RICHEDIT50W";

constexpr UINT_PTR kSubclassSource = 1;
constexpr UINT_PTR kSubclassKeyBase = 100;

LRESULT CALLBACK EditSubclassStaticProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                        UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<MainWindow*>(dwRefData);
    if (self) return self->editSubclassProc(hWnd, msg, wParam, lParam, uIdSubclass == kSubclassSource);
    return DefSubclassProc(hWnd, msg, wParam, lParam);
}

COLORREF toColorRef(const Color& c) {
    auto ch = [](float v) -> int { return std::clamp(static_cast<int>(std::round(v * 255.0f)), 0, 255); };
    return RGB(ch(c.r), ch(c.g), ch(c.b));
}

} // namespace

MainWindow::MainWindow() {
    canvas_ = std::make_unique<Canvas>();
}

MainWindow::~MainWindow() {
    if (hwnd_) {
        KillTimer(hwnd_, kAnimTimer);
        KillTimer(hwnd_, kRepaintTimer);
        KillTimer(hwnd_, kChildSyncTimer);
        if (sourceEdit_) RemoveWindowSubclass(sourceEdit_, &EditSubclassStaticProc, kSubclassSource);
        for (int i = 0; i < 3; ++i) {
            if (keyEdits_[i]) RemoveWindowSubclass(keyEdits_[i], &EditSubclassStaticProc, kSubclassKeyBase + i);
        }
        destroyRendering();
        if (ctlColorBrush_) { DeleteObject(ctlColorBrush_); ctlColorBrush_ = nullptr; }
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

bool MainWindow::create(HINSTANCE inst) {
    inst_ = inst;
    // 确保 Msftedit.dll 加载并注册 RICHEDIT50W 窗口类
    static HMODULE msfteditDll = LoadLibraryW(L"Msftedit.dll");
    (void)msfteditDll;

    WNDCLASSEXW wc{sizeof(WNDCLASSEXW)};
    if (!GetClassInfoExW(inst, kWindowClassName, &wc)) {
        wc.style = CS_DBLCLKS | CS_DROPSHADOW;
        wc.lpfnWndProc = &MainWindow::wndProcStatic;
        wc.hInstance = inst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kWindowClassName;
        wc.hIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
        RegisterClassExW(&wc);
    }

    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kWindowClassName, L"蛋蛋翻译", WS_POPUP,
                            100, 100, 420, 320, nullptr, nullptr, inst, this);
    if (!hwnd_) return false;

    UINT dpi = GetDpiForWindow(hwnd_);
    dpiScale_ = static_cast<float>(dpi) / 96.0f;
    widthPx_ = static_cast<int>(std::round(420 * dpiScale_));
    heightPx_ = static_cast<int>(std::round(320 * dpiScale_));
    targetHeightPx_ = heightPx_;
    SetWindowPos(hwnd_, nullptr, 100, 100, widthPx_, heightPx_, SWP_NOZORDER | SWP_NOACTIVATE);

    int cornerPref = 1; // DWMWCP_DONOTROUND：圆角由我们精确画 14 DIP
    DwmSetWindowAttribute(hwnd_, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &cornerPref, sizeof(cornerPref));
    int darkAttr = 0;
    DwmSetWindowAttribute(hwnd_, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkAttr, sizeof(darkAttr));

    // 原文 RichEdit 子窗口：无外框，纯文本，多步撤销
    sourceEdit_ = CreateWindowExW(0, kRichEditClass, L"",
                                  WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | ES_NOHIDESEL,
                                  0, 0, 100, 47, hwnd_, nullptr, inst, nullptr);
    if (sourceEdit_) {
        SendMessageW(sourceEdit_, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
        SendMessageW(sourceEdit_, EM_SETOPTIONS, ECOOP_OR, ECO_NOHIDESEL);
        SendMessageW(sourceEdit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(0, 0));
        SendMessageW(sourceEdit_, EM_SETEVENTMASK, 0, ENM_CHANGE | ENM_SELCHANGE | ENM_UPDATE);
        SendMessageW(sourceEdit_, EM_SETLIMITTEXT, 0, 500000);
        SetWindowSubclass(sourceEdit_, &EditSubclassStaticProc, kSubclassSource, reinterpret_cast<DWORD_PTR>(this));
    }

    for (int i = 0; i < 3; ++i) {
        keyEdits_[i] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                       WS_CHILD | ES_LEFT | ES_AUTOHSCROLL | ES_PASSWORD,
                                       0, 0, 100, 26, hwnd_, nullptr, inst, nullptr);
        if (keyEdits_[i]) {
            DWORD style = static_cast<DWORD>(GetWindowLongPtrW(keyEdits_[i], GWL_STYLE));
            style &= ~(WS_BORDER | WS_EX_CLIENTEDGE);
            SetWindowLongPtrW(keyEdits_[i], GWL_STYLE, style);
            SetWindowLongPtrW(keyEdits_[i], GWL_EXSTYLE, 0);
            // 去掉外框：把非客户区尺寸置 0
            SetWindowPos(keyEdits_[i], nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            const wchar_t* cues[3] = {L"AccessKey ID", L"AccessKey Secret", L"API Key（北京）"};
            SendMessageW(keyEdits_[i], EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cues[i]));
            SetWindowSubclass(keyEdits_[i], &EditSubclassStaticProc, kSubclassKeyBase + i, reinterpret_cast<DWORD_PTR>(this));
        }
    }

    // 先读系统深浅色设置
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &key) == ERROR_SUCCESS) {
        DWORD val = 1, sz = sizeof(DWORD);
        if (RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&val), &sz) == ERROR_SUCCESS) {
            darkMode_ = (val == 0);
        }
        RegCloseKey(key);
    }
    darkModeInitialized_ = true;
    applyChildFontsAndColors();

    initRendering();
    updateWindowRegion();
    return true;
}

void MainWindow::initRendering() {
    if (d2dContext_) return;
    // 硬件 D3D11 + BGRA 支持，失败回退 WARP
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   nullptr, 0, D3D11_SDK_VERSION, &d3dDevice_, nullptr, nullptr);
    if (FAILED(hr)) {
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                          nullptr, 0, D3D11_SDK_VERSION, &d3dDevice_, nullptr, nullptr);
    }
    if (!d3dDevice_) return;
    d3dDevice_->QueryInterface(IID_PPV_ARGS(&dxgiDevice_));
    if (!dxgiDevice_) return;

    D2D1_FACTORY_OPTIONS options{};
    HRESULT hrFactory = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                          &options, reinterpret_cast<void**>(d2dFactory_.GetAddressOf()));
    if (FAILED(hrFactory) || !d2dFactory_) return;
    d2dFactory_->CreateDevice(dxgiDevice_.Get(), &d2dDevice_);
    if (d2dDevice_) {
        d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dContext_);
        if (d2dContext_) {
            d2dContext_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        }
    }

    DCompositionCreateDevice(dxgiDevice_.Get(), IID_PPV_ARGS(&dcompDevice_));
    if (dcompDevice_) {
        dcompDevice_->CreateTargetForHwnd(hwnd_, TRUE, &compTarget_);
        dcompDevice_->CreateVisual(&rootVisual_);
        if (rootVisual_) rootVisual_->QueryInterface(IID_PPV_ARGS(&rootVisual3_));
        dcompDevice_->CreateMatrixTransform(&matrixTransform_);
        if (matrixTransform_ && rootVisual_) {
            matrixTransform_->SetMatrix(D2D1::Matrix3x2F::Identity());
            rootVisual_->SetTransform(matrixTransform_.Get());
            if (rootVisual3_) rootVisual3_->SetOpacity(1.0f);
        }
        if (compTarget_ && rootVisual_) compTarget_->SetRoot(rootVisual_.Get());
        dcompDevice_->Commit();
    }
    ensureSwapChainSize(widthPx_, heightPx_);
}

void MainWindow::destroyRendering() {
    d2dContext_.Reset();
    targetBitmap_.Reset();
    if (rootVisual_ && dcompDevice_) {
        rootVisual_->SetContent(nullptr);
        dcompDevice_->Commit();
    }
    matrixTransform_.Reset();
    rootVisual_.Reset();
    rootVisual3_.Reset();
    compTarget_.Reset();
    swapChain_.Reset();
    dcompDevice_.Reset();
    d2dDevice_.Reset();
    dxgiDevice_.Reset();
    d3dDevice_.Reset();
    d2dFactory_.Reset();
}

void MainWindow::ensureSwapChainSize(int wPx, int hPx) {
    if (wPx <= 0 || hPx <= 0) return;
    if (!swapChain_) {
        if (!d3dDevice_ || !d2dContext_) return;
        Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
        if (FAILED(d3dDevice_->QueryInterface(IID_PPV_ARGS(&dxgi))) || !dxgi) return;
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        if (FAILED(dxgi->GetAdapter(&adapter)) || !adapter) return;
        Microsoft::WRL::ComPtr<IDXGIFactory2> factory2;
        if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory2))) || !factory2) return;

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = wPx;
        desc.Height = hPx;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.Stereo = FALSE;
        desc.SampleDesc.Count = 1;
        desc.SampleDesc.Quality = 0;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        desc.Flags = 0;
        factory2->CreateSwapChainForComposition(dxgiDevice_.Get(), &desc, nullptr, &swapChain_);
        if (swapChain_ && rootVisual_) {
            rootVisual_->SetContent(swapChain_.Get());
            dcompDevice_->Commit();
        }
    } else {
        int curW = 0, curH = 0;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        if (SUCCEEDED(swapChain_->GetDesc1(&desc))) {
            curW = static_cast<int>(desc.Width);
            curH = static_cast<int>(desc.Height);
        }
        if (curW != wPx || curH != hPx) {
            d2dContext_->SetTarget(nullptr);
            targetBitmap_.Reset();
            HRESULT hr = swapChain_->ResizeBuffers(2, wPx, hPx, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
            if (FAILED(hr)) return;
        }
    }
    widthPx_ = wPx;
    heightPx_ = hPx;
}

bool MainWindow::isVisible() const {
    return hwnd_ && IsWindowVisible(hwnd_) != FALSE;
}

void MainWindow::applyRectPx(int xPx, int yPx, int widthPx, int heightPx, bool animateHeight) {
    if (!hwnd_) return;
    int maxW = widthPx > 0 ? widthPx : static_cast<int>(std::round(420 * dpiScale_));
    targetXPx_ = xPx;
    targetYPx_ = yPx;

    targetHeightPx_ = heightPx;
    if (animateHeight && !motion::reduceMotion()) {
        double curH = static_cast<double>(heightPx_);
        heightTween_.start(curH, static_cast<double>(heightPx), motion::kPanelResize, motion::nowSeconds(),
                           motion::TweenTrack::EaseOut);
        SetTimer(hwnd_, kAnimTimer, 16, nullptr);
        // 高度由定时器逐帧插值变化，这里只立即更新位置与固定宽度
        SetWindowPos(hwnd_, nullptr, xPx, yPx, maxW, heightPx_, SWP_NOZORDER | SWP_NOACTIVATE);
    } else {
        heightTween_.finish();
        KillTimer(hwnd_, kAnimTimer);
        ensureSwapChainSize(maxW, heightPx);
        SetWindowPos(hwnd_, nullptr, xPx, yPx, maxW, heightPx, SWP_NOZORDER | SWP_NOACTIVATE);
        targetHeightPx_ = heightPx;
        updateWindowRegion();
        requestImmediateDraw();
    }
}

void MainWindow::updateWindowRegion() {
    if (!hwnd_) return;
    int r = static_cast<int>(std::round(28 * dpiScale_));
    HRGN rgn = CreateRoundRectRgn(0, 0, widthPx_ + 1, heightPx_ + 1, r, r);
    SetWindowRgn(hwnd_, rgn, FALSE); // 系统接管 rgn
}

void MainWindow::setDarkMode(bool dark) {
    darkMode_ = dark;
    if (hwnd_) {
        int attr = dark ? 1 : 0;
        DwmSetWindowAttribute(hwnd_, 20, &attr, sizeof(attr));
        applyChildFontsAndColors();
        requestImmediateDraw();
    }
}

void MainWindow::applyChildFontsAndColors() {
    Theme t = currentTheme();
    if (ctlColorBrush_) { DeleteObject(ctlColorBrush_); ctlColorBrush_ = nullptr; }
    ctlColorBrush_ = CreateSolidBrush(toColorRef(t.background));

    if (sourceEdit_) {
        int heightPx = -static_cast<int>(std::round(15.0f * dpiScale_));
        HFONT font = CreateFontW(heightPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        HFONT oldFont = reinterpret_cast<HFONT>(SendMessageW(sourceEdit_, WM_GETFONT, 0, 0));
        SendMessageW(sourceEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        // 所有文本字符格式：225 twips（15 DIP = 11.25pt）+ 颜色
        CHARFORMAT2W cf{};
        cf.cbSize = sizeof(CHARFORMAT2W);
        cf.dwMask = CFM_SIZE | CFM_COLOR | CFM_FACE | CFM_WEIGHT;
        cf.crTextColor = toColorRef(t.text);
        cf.yHeight = 225; // twips：15 DIP × 15 = 225（11.25pt），与 DWrite 15 DIP 字号一致
        cf.wWeight = FW_NORMAL;
        wcscpy_s(cf.szFaceName, 32, L"Segoe UI");
        CHARRANGE savedSel{};
        SendMessageW(sourceEdit_, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&savedSel));
        SendMessageW(sourceEdit_, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&cf));
        SendMessageW(sourceEdit_, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&savedSel));
        SendMessageW(sourceEdit_, EM_SETBKGNDCOLOR, 0, static_cast<LPARAM>(toColorRef(t.background)));
        if (oldFont) { /* 旧字体由 WM_SETFONT 后子窗口释放或由系统管理，不立即删除防重绘竞态 */ }
    }

    for (int i = 0; i < 3; ++i) {
        if (keyEdits_[i]) {
            int heightPx = -static_cast<int>(std::round(12.0f * dpiScale_));
            HFONT font = CreateFontW(heightPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            SendMessageW(keyEdits_[i], WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            InvalidateRect(keyEdits_[i], nullptr, TRUE);
        }
    }
}

std::wstring MainWindow::sourceTextWide() const {
    if (!sourceEdit_) return L"";
    int len = GetWindowTextLengthW(sourceEdit_);
    if (len <= 0) return L"";
    std::wstring buf(static_cast<size_t>(len) + 2, L'\0');
    int copied = GetWindowTextW(sourceEdit_, buf.data(), len + 1);
    buf.resize(copied > 0 ? copied : 0);
    return buf;
}

std::string MainWindow::sourceTextUtf8() const {
    return wideToUtf8(sourceTextWide());
}

void MainWindow::setSourceText(const std::wstring& text, size_t selStart, size_t selLen) {
    if (!sourceEdit_) return;
    SendMessageW(sourceEdit_, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
    setSourceSelection(selStart, selLen);
}

void MainWindow::setSourcePlaceholder(const std::wstring& placeholder) {
    sourcePlaceholder_ = placeholder;
}

void MainWindow::focusSource(bool selectAll) {
    if (!sourceEdit_ || !hwnd_) return;
    if (childrenShown_) {
        SetForegroundWindow(hwnd_);
        SetFocus(sourceEdit_);
        if (selectAll) {
            CHARRANGE range{0, -1};
            SendMessageW(sourceEdit_, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
        }
    }
}

void MainWindow::getSourceSelection(size_t& start, size_t& len) const {
    start = 0; len = 0;
    if (!sourceEdit_) return;
    CHARRANGE range{};
    SendMessageW(sourceEdit_, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&range));
    start = static_cast<size_t>(std::max(0L, range.cpMin));
    len = static_cast<size_t>(std::max(0L, range.cpMax - range.cpMin));
}

void MainWindow::setSourceSelection(size_t start, size_t len) {
    if (!sourceEdit_) return;
    CHARRANGE range{static_cast<LONG>(start), static_cast<LONG>(start + len)};
    SendMessageW(sourceEdit_, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
}

void MainWindow::syncChildLayout(const ChildLayout& layout) {
    childLayout_ = layout;
    if (!hwnd_) return;
    if (!childrenShown_) {
        applyChildVisibility(false);
        return;
    }
    auto place = [&](HWND child, const D2D1_RECT_F& r, bool visible) {
        if (!child) return;
        int x = static_cast<int>(std::round(r.left * dpiScale_));
        int y = static_cast<int>(std::round(r.top * dpiScale_));
        int w = static_cast<int>(std::round((r.right - r.left) * dpiScale_));
        int h = static_cast<int>(std::round((r.bottom - r.top) * dpiScale_));
        UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        SetWindowPos(child, nullptr, x, y, std::max(1, w), std::max(1, h), flags);
    };
    place(sourceEdit_, layout.sourceRect, layout.sourceVisible);
    for (int i = 0; i < 3; ++i) {
        place(keyEdits_[i], layout.keyRects[i], layout.keyFieldsVisible[i]);
    }
}

void MainWindow::applyChildVisibility(bool visible) {
    childrenShown_ = visible;
    auto apply = [&](HWND child, bool shouldShow) {
        if (!child) return;
        if (shouldShow) {
            ShowWindow(child, SW_SHOWNA);
        } else {
            ShowWindow(child, SW_HIDE);
        }
    };
    apply(sourceEdit_, visible && childLayout_.sourceVisible);
    for (int i = 0; i < 3; ++i) {
        apply(keyEdits_[i], visible && childLayout_.keyFieldsVisible[i]);
    }
    if (visible) syncChildLayout(childLayout_);
}

std::wstring MainWindow::keyFieldText(int index) const {
    if (index < 0 || index >= 3 || !keyEdits_[index]) return L"";
    int len = GetWindowTextLengthW(keyEdits_[index]);
    if (len <= 0) return L"";
    std::wstring s(static_cast<size_t>(len) + 2, L'\0');
    int n = GetWindowTextW(keyEdits_[index], s.data(), len + 1);
    s.resize(n > 0 ? n : 0);
    return s;
}

void MainWindow::setKeyFieldText(int index, const std::wstring& text) {
    if (index < 0 || index >= 3 || !keyEdits_[index]) return;
    SetWindowTextW(keyEdits_[index], text.c_str());
}

void MainWindow::clearKeyFields() {
    for (int i = 0; i < 3; ++i) setKeyFieldText(i, L"");
}

void MainWindow::enableKeyFields(bool enabled) {
    for (int i = 0; i < 3; ++i) {
        if (keyEdits_[i]) EnableWindow(keyEdits_[i], enabled ? TRUE : FALSE);
    }
}

void MainWindow::focusKeyField(int index) {
    if (index < 0 || index >= 3 || !keyEdits_[index] || !hwnd_) return;
    SetForegroundWindow(hwnd_);
    SetFocus(keyEdits_[index]);
}

void MainWindow::present(PlacementKind kind, int targetXPx, int targetYPx, int targetHeightPx, bool activateAndFocusEdit) {
    if (!hwnd_) return;
    bool wasClosing = closingRunning_;
    bool wasVisible = isVisible();

    entranceKind_ = kind;
    closeGen_ += 1;
    closingRunning_ = false;
    KillTimer(hwnd_, kAnimTimer);
    targetHeightPx_ = targetHeightPx;

    // 计算位置：宽度固定 420 DIP 换算的物理像素
    int wPx = static_cast<int>(std::round(420 * dpiScale_));
    widthPx_ = wPx;
    heightPx_ = targetHeightPx;
    targetXPx_ = targetXPx;
    targetYPx_ = targetYPx;

    applyRectPx(targetXPx, targetYPx, wPx, targetHeightPx, false);
    updateWindowRegion();

    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    ignoreMouse_ = false;

    if (!wasVisible || wasClosing || closingRunning_) {
        // 进场弹簧动画：snappy 弹簧（stiffness 420, damping 33, mass 1）
        double scaleFrom = 0.97, dyDipFrom = -6.0;
        if (kind == PlacementKind::trayBelow) { scaleFrom = 0.97; dyDipFrom = -6.0; }
        else if (kind == PlacementKind::centerTop) { scaleFrom = 0.975; dyDipFrom = -7.0; }
        else { scaleFrom = 0.955; dyDipFrom = -4.0; }

        double now = motion::nowSeconds();
        entranceScaleTrack_.start(scaleFrom, 0, 1.0, now, motion::SpringSpec::snappy());
        if (motion::reduceMotion()) {
            entranceAlpha_.start(0, 1, motion::kReducedFade, now, motion::TweenTrack::EaseOut);
        } else {
            entranceAlpha_.start(0, 1, 0.15, now, motion::TweenTrack::EaseOut);
        }
        entranceRunning_ = true;

        // 动画期间隐藏真实子窗口，在 swapchain 中画输入文本替身，避免子窗口脱离缩放变换
        standInText_ = sourceTextWide();
        standInActive_ = true;
        applyChildVisibility(false);
        requestRepaint(motion::SpringSpec::snappy().settlingDuration() + 0.05);
        SetTimer(hwnd_, kAnimTimer, 8, nullptr);
    } else {
        entranceRunning_ = false;
        syncVisualToFinal();
        requestImmediateDraw();
    }

    if (activateAndFocusEdit) {
        // 激活窗口供输入；若还在进场动画，结束后聚焦（由定时器回调处理）
        SetForegroundWindow(hwnd_);
        if (!entranceRunning_) focusSource(true);
        else SetTimer(hwnd_, kChildSyncTimer, 260, nullptr);
    } else {
        if (entranceRunning_) SetTimer(hwnd_, kChildSyncTimer, 260, nullptr);
    }
    (void)wasClosing;
}

void MainWindow::cancelCloseAnimation() {
    closingRunning_ = false;
    KillTimer(hwnd_, kAnimTimer);
    syncVisualToFinal();
    applyChildVisibility(true);
    requestImmediateDraw();
}

void MainWindow::syncVisualToFinal() {
    entranceRunning_ = false;
    closingRunning_ = false;
    standInActive_ = false;
    if (matrixTransform_) {
        matrixTransform_->SetMatrix(D2D1::Matrix3x2F::Identity());
    }
    if (rootVisual3_) rootVisual3_->SetOpacity(1.0f);
    if (dcompDevice_) dcompDevice_->Commit();
    applyChildVisibility(true);
    syncChildLayout(childLayout_);
}

void MainWindow::closeAnimated(bool immediate) {
    if (!hwnd_ || !isVisible()) return;
    KillTimer(hwnd_, kChildSyncTimer);
    ignoreMouse_ = true;
    uint64_t gen = ++closeGen_;
    (void)gen;

    if (immediate || motion::reduceMotion()) {
        if (immediate) {
            closingRunning_ = false;
            ShowWindow(hwnd_, SW_HIDE);
            syncVisualToFinal();
            ignoreMouse_ = false;
            if (onCloseAnimationDone) onCloseAnimationDone();
            return;
        }
    }

    double now = motion::nowSeconds();
    entranceScaleTrack_.finish();
    entranceAlpha_.finish();
    closeStartSec_ = now;
    closingRunning_ = true;
    entranceRunning_ = false;
    // 退场时若子窗口仍显示（无缩放只有轻微 0.975 缩放，保持子窗口直接隐藏画替身以保证完全同步）
    standInText_ = sourceTextWide();
    standInActive_ = true;
    applyChildVisibility(false);
    double dur = motion::reduceMotion() ? motion::kReducedFade : motion::kPanelOut;
    requestRepaint(dur + 0.03);
    SetTimer(hwnd_, kAnimTimer, 8, nullptr);
}

bool MainWindow::isMouseInTopbarDragArea(float xDip, float yDip) const {
    if (yDip < 0 || yDip > 34) return false;
    // 右侧 5 个图标按钮区域（每个 26 + 间距 4 = 30，共约 150 DIP）不可拖；左上角图标+标题文字区域可拖
    float rightButtonsLeft = 420.0f - 12.0f - 5.0f * 30.0f - 6.0f;
    return xDip < rightButtonsLeft;
}

void MainWindow::requestRepaint(double durationSec) {
    if (!hwnd_) return;
    if (durationSec > 0) {
        double until = motion::nowSeconds() + durationSec;
        if (until > repaintUntil_) repaintUntil_ = until;
        if (isVisible()) SetTimer(hwnd_, kRepaintTimer, 16, nullptr);
    }
    requestImmediateDraw();
}

void MainWindow::requestImmediateDraw() {
    if (!hwnd_ || !isVisible()) return;
    if (!d2dContext_ || !swapChain_) return;
    renderFrame();
}

void MainWindow::renderFrame() {
    if (inRenderFrame_) return; // 防重入保护：绘制过程中绝不重入 renderFrame
    if (!d2dContext_ || !swapChain_ || widthPx_ <= 0 || heightPx_ <= 0) return;
    struct RenderGuard {
        bool& flag;
        explicit RenderGuard(bool& f) : flag(f) { flag = true; }
        ~RenderGuard() { flag = false; }
    } guard(inRenderFrame_);
    Microsoft::WRL::ComPtr<IDXGISurface> surface;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface))) || !surface) return;

    targetBitmap_.Reset();
    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    if (FAILED(d2dContext_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &targetBitmap_)) || !targetBitmap_) return;

    d2dContext_->SetTarget(targetBitmap_.Get());
    d2dContext_->BeginDraw();
    Theme theme = currentTheme();
    canvas_->setTarget(d2dContext_.Get(), static_cast<float>(GetDpiForWindow(hwnd_)));

    // 1. 圆角背景画布（四角透明）
    float wDip = widthPx_ / dpiScale_;
    float hDip = heightPx_ / dpiScale_;
    canvas_->clear(Color{0, 0, 0, 0});
    D2D1_RECT_F bg{0.0f, 0.0f, wDip, hDip};
    canvas_->fillRoundRect(bg, 14.0f, theme.background);

    // 2. 调用方绘制主界面或设置页
    if (onDrawOverlay) {
        // 若替身模式激活，在视图绘制输入区之后覆盖输入区文本快照（由回调里检查自己的 standIn 或由下面统一画）
        onDrawOverlay(*canvas_, theme, motion::nowSeconds());
    }

    // 3. 替身文本（进退场 transform 动画期间画输入文本快照）
    if (standInActive_ && childLayout_.sourceVisible) {
        const D2D1_RECT_F& r = childLayout_.sourceRect;
        if (!standInText_.empty()) {
            canvas_->pushClip(r);
            canvas_->drawText(standInText_, r, 15.0f, theme.text, 400, true,
                              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, 2.0f, false);
            canvas_->popClip();
        }
    }

    // 4. 外层 1px outerBorder 圆角描边（内缩 0.5 与 Mac 一致）
    D2D1_RECT_F border{0.5f, 0.5f, wDip - 0.5f, hDip - 0.5f};
    canvas_->strokeRoundRect(border, 14.0f, theme.outerBorder, 1.0f);

    HRESULT hr = d2dContext_->EndDraw();
    if (SUCCEEDED(hr)) {
        swapChain_->Present(1, 0);
    }
    // 保持 targetBitmap_ 在下一帧重设（BeginDraw 前已 Reset 上一帧对象；此处释放引用便于下次 ResizeBuffers 不阻塞）
    d2dContext_->SetTarget(nullptr);
    targetBitmap_.Reset();
}

void MainWindow::tickAnimations(double nowSec) {
    bool needCommit = false;
    // 1. 高度过渡
    if (heightTween_.active(nowSec)) {
        double h = heightTween_.valueAt(nowSec);
        int newH = std::max(1, static_cast<int>(std::round(h)));
        if (newH != heightPx_) {
            int y = targetYPx_;
            HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{sizeof(MONITORINFO)};
            if (GetMonitorInfoW(mon, &mi) && (y + newH > mi.rcWork.bottom)) {
                y = std::max(static_cast<int>(mi.rcWork.top), static_cast<int>(mi.rcWork.bottom) - newH);
            }
            ensureSwapChainSize(widthPx_, newH);
            heightPx_ = newH;
            SetWindowPos(hwnd_, nullptr, targetXPx_, y, widthPx_, heightPx_, SWP_NOZORDER | SWP_NOACTIVATE);
            updateWindowRegion();
            syncChildLayout(childLayout_);
            requestImmediateDraw();
        }
    } else if (heightTween_.to != 0 && static_cast<int>(std::round(heightTween_.to)) != heightPx_ && targetHeightPx_ != heightPx_) {
        heightTween_.finish();
    }

    // 2. 进场弹簧
    if (entranceRunning_) {
        double s = entranceScaleTrack_.valueAt(nowSec);
        double alpha = entranceAlpha_.valueAt(nowSec);
        double anchorX = widthPx_ * 0.5;
        double anchorY = (entranceKind_ == PlacementKind::nearPoint) ? (heightPx_ * 0.5) : 0.0;
        double dyDipFrom = (entranceKind_ == PlacementKind::trayBelow) ? -6.0
                         : (entranceKind_ == PlacementKind::centerTop) ? -7.0 : -4.0;
        double s0 = (entranceKind_ == PlacementKind::nearPoint) ? 0.955
                  : (entranceKind_ == PlacementKind::centerTop) ? 0.975 : 0.97;
        // 位移随缩放进度同比例收束到 0（物理上等效同一弹簧分量，直接在矩阵里叠加 (1-s)/(1-s0)*dy0）
        double frac = (1.0 - s) / (1.0 - s0);
        double dyPx = dyDipFrom * dpiScale_ * frac;

        D2D1_MATRIX_3X2_F m{};
        m._11 = static_cast<float>(s); m._12 = 0; m._21 = 0; m._22 = static_cast<float>(s);
        m._31 = static_cast<float>(anchorX * (1.0 - s));
        m._32 = static_cast<float>(anchorY * (1.0 - s) + dyPx);
        if (matrixTransform_) matrixTransform_->SetMatrix(m);
        if (rootVisual3_) rootVisual3_->SetOpacity(static_cast<float>(std::clamp(alpha, 0.0, 1.0)));
        needCommit = true;

        if (!entranceScaleTrack_.active(nowSec) && !entranceAlpha_.active(nowSec)) {
            entranceRunning_ = false;
            syncVisualToFinal();
            requestImmediateDraw();
            // 若窗口需要激活输入，恢复焦点
            if (GetForegroundWindow() == hwnd_) focusSource(true);
        }
    } else if (closingRunning_) {
        double dur = motion::reduceMotion() ? motion::kReducedFade : motion::kPanelOut;
        double t = std::clamp((nowSec - closeStartSec_) / dur, 0.0, 1.0);
        double e = motion::reduceMotion() ? t : motion::easeIn(t);
        double scaleTo = 0.975, dyDipTo = -4.0;
        double anchorX = widthPx_ * 0.5;
        double anchorY = 0.0;
        if (entranceKind_ == PlacementKind::trayBelow) { scaleTo = 0.975; dyDipTo = -4.0; anchorY = 0.0; }
        else if (entranceKind_ == PlacementKind::centerTop) { scaleTo = 0.98; dyDipTo = -4.0; anchorY = 0.0; }
        else { scaleTo = 0.96; dyDipTo = -2.0; anchorY = heightPx_ * 0.5; }

        double s = 1.0 + (scaleTo - 1.0) * e;
        double dyPx = dyDipTo * dpiScale_ * e;
        D2D1_MATRIX_3X2_F m{};
        m._11 = static_cast<float>(s); m._12 = 0; m._21 = 0; m._22 = static_cast<float>(s);
        m._31 = static_cast<float>(anchorX * (1.0 - s));
        m._32 = static_cast<float>(anchorY * (1.0 - s) + dyPx);
        if (matrixTransform_) matrixTransform_->SetMatrix(m);
        if (rootVisual3_) rootVisual3_->SetOpacity(static_cast<float>(1.0 - e));
        needCommit = true;

        if (t >= 1.0) {
            closingRunning_ = false;
            standInActive_ = false;
            ShowWindow(hwnd_, SW_HIDE);
            syncVisualToFinal();
            ignoreMouse_ = false;
            if (onCloseAnimationDone) onCloseAnimationDone();
        }
    }

    if (needCommit && dcompDevice_) dcompDevice_->Commit();

    // 动画定时器收尾：所有窗口级动画结束后停 kAnimTimer（控件重绘由 kRepaintTimer 驱动）
    if (!entranceRunning_ && !closingRunning_ && !heightTween_.active(nowSec)) {
        KillTimer(hwnd_, kAnimTimer);
        heightTween_.finish();
    }
}

LRESULT CALLBACK MainWindow::wndProcStatic(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) return self->wndProc(msg, wParam, lParam);
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

LRESULT MainWindow::editSubclassProc(HWND hEdit, UINT msg, WPARAM wParam, LPARAM lParam, bool isSource) {
    if (isSource) {
        if (msg == WM_IME_STARTCOMPOSITION) {
            isComposing_ = true;
            if (onCompositionChanged) onCompositionChanged();
            return DefSubclassProc(hEdit, msg, wParam, lParam);
        }
        if (msg == WM_IME_ENDCOMPOSITION) {
            LRESULT r = DefSubclassProc(hEdit, msg, wParam, lParam);
            isComposing_ = false;
            if (onCompositionChanged) onCompositionChanged();
            return r;
        }
        if (msg == WM_KEYDOWN) {
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (!isComposing_) {
                if (onKeyDown && onKeyDown(static_cast<uint32_t>(wParam), ctrl, alt, shift)) {
                    return 0;
                }
            }
            return DefSubclassProc(hEdit, msg, wParam, lParam);
        }
    } else {
        // 密钥输入框：Esc 交给主路由
        if (msg == WM_KEYDOWN && wParam == VK_ESCAPE) {
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (onKeyDown && onKeyDown(VK_ESCAPE, ctrl, alt, shift)) return 0;
        }
    }
    return DefSubclassProc(hEdit, msg, wParam, lParam);
}

LRESULT MainWindow::wndProc(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd_, &ps);
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (draggingWindow_) {
            POINT pt{};
            GetCursorPos(&pt);
            updateDrag(true, pt.x, pt.y);
            return 0;
        }
        if (ignoreMouse_) return 0;
        TRACKMOUSEEVENT tme{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&tme);
        float x = GET_X_LPARAM(lParam) / dpiScale_;
        float y = GET_Y_LPARAM(lParam) / dpiScale_;
        if (onMouse) onMouse(0, x, y, 0);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        if (ignoreMouse_) return 0;
        if (closingRunning_) { cancelCloseAnimation(); return 0; }
        float x = GET_X_LPARAM(lParam) / dpiScale_;
        float y = GET_Y_LPARAM(lParam) / dpiScale_;
        if (isMouseInTopbarDragArea(x, y)) {
            draggingWindow_ = true;
            SetCapture(hwnd_);
            GetCursorPos(&dragStartCursor_);
            RECT wr{};
            GetWindowRect(hwnd_, &wr);
            dragStartWinX_ = wr.left;
            dragStartWinY_ = wr.top;
            return 0;
        }
        SetForegroundWindow(hwnd_);
        if (onMouse) onMouse(1, x, y, 0);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (draggingWindow_) {
            draggingWindow_ = false;
            ReleaseCapture();
            if (onDragFinished) onDragFinished();
            return 0;
        }
        if (ignoreMouse_) return 0;
        float x = GET_X_LPARAM(lParam) / dpiScale_;
        float y = GET_Y_LPARAM(lParam) / dpiScale_;
        if (onMouse) onMouse(2, x, y, 0);
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        if (ignoreMouse_) return 0;
        float x = GET_X_LPARAM(lParam) / dpiScale_;
        float y = GET_Y_LPARAM(lParam) / dpiScale_;
        if (onMouse) onMouse(5, x, y, 0);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        if (ignoreMouse_) return 0;
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd_, &pt);
        if (onMouse) onMouse(3, pt.x / dpiScale_, pt.y / dpiScale_, GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    }
    case WM_MOUSELEAVE:
        if (onMouse) onMouse(4, -100.0f, -100.0f, 0);
        return 0;
    case WM_KEYDOWN: {
        if (ignoreMouse_) return 0;
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (onKeyDown && onKeyDown(static_cast<uint32_t>(wParam), ctrl, alt, shift)) return 0;
        break;
    }
    case WM_HOTKEY:
        if (onHotKey) onHotKey(wParam);
        return 0;
    case WM_NOTIFY: {
        auto* hdr = reinterpret_cast<NMHDR*>(lParam);
        if (hdr && hdr->hwndFrom == sourceEdit_ && sourceEdit_) {
            if (hdr->code == EN_CHANGE) {
                if (onSourceChanged) onSourceChanged();
            } else if (hdr->code == EN_SELCHANGE) {
                // 光标移动记录选区由 AppController 主动读取即可
            }
        }
        break;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        Theme t = currentTheme();
        SetTextColor(hdc, toColorRef(t.text));
        SetBkColor(hdc, toColorRef(t.background));
        return reinterpret_cast<LRESULT>(ctlColorBrush_ ? ctlColorBrush_ : GetStockObject(WHITE_BRUSH));
    }
    case WM_TIMER:
        if (wParam == kAnimTimer) {
            tickAnimations(motion::nowSeconds());
            return 0;
        }
        if (wParam == kRepaintTimer) {
            double now = motion::nowSeconds();
            if (now < repaintUntil_) {
                requestImmediateDraw();
            } else {
                KillTimer(hwnd_, kRepaintTimer);
                repaintUntil_ = 0;
                requestImmediateDraw();
            }
            return 0;
        }
        if (wParam == kChildSyncTimer) {
            KillTimer(hwnd_, kChildSyncTimer);
            if (!closingRunning_) {
                if (entranceRunning_) syncVisualToFinal();
                applyChildVisibility(true);
                syncChildLayout(childLayout_);
                if (GetForegroundWindow() == hwnd_) focusSource(false);
            }
            return 0;
        }
        if (onTimer) onTimer(wParam);
        return 0;
    case WM_DPICHANGED: {
        dpiScale_ = static_cast<float>(HIWORD(wParam)) / 96.0f;
        RECT* suggested = reinterpret_cast<RECT*>(lParam);
        int newW = suggested->right - suggested->left;
        int newH = suggested->bottom - suggested->top;
        ensureSwapChainSize(newW, newH);
        heightPx_ = newH;
        targetHeightPx_ = newH;
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, newW, newH, SWP_NOZORDER | SWP_NOACTIVATE);
        updateWindowRegion();
        applyChildFontsAndColors();
        syncChildLayout(childLayout_);
        requestImmediateDraw();
        return 0;
    }
    case WM_SETTINGCHANGE: {
        if (lParam && wcscmp(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0) {
            HKEY key = nullptr;
            bool newDark = darkMode_;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                              0, KEY_READ, &key) == ERROR_SUCCESS) {
                DWORD val = 1, sz = sizeof(DWORD);
                if (RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&val), &sz) == ERROR_SUCCESS) {
                    newDark = (val == 0);
                }
                RegCloseKey(key);
            }
            if (newDark != darkMode_) {
                setDarkMode(newDark);
                if (onSystemThemeChanged) onSystemThemeChanged(newDark);
            }
        }
        motion::refreshSystemSettings();
        break;
    }
    default:
        if (onUnhandledMessage && onUnhandledMessage(msg, wParam, lParam)) return 0;
        break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

void MainWindow::updateDrag(bool, int xScreenPx, int yScreenPx) {
    int dx = xScreenPx - dragStartCursor_.x;
    int dy = yScreenPx - dragStartCursor_.y;
    int newX = dragStartWinX_ + dx;
    int newY = dragStartWinY_ + dy;
    SetWindowPos(hwnd_, nullptr, newX, newY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

} // namespace dandan
