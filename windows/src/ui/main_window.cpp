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
#include <utility>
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
        if (tooltip_) DestroyWindow(tooltip_);
        if (sourceEdit_) RemoveWindowSubclass(sourceEdit_, &EditSubclassStaticProc, kSubclassSource);
        for (int i = 0; i < 3; ++i) {
            if (keyEdits_[i]) RemoveWindowSubclass(keyEdits_[i], &EditSubclassStaticProc, kSubclassKeyBase + i);
        }
        destroyRendering();
        DestroyWindow(hwnd_);
    }
    // WM_SETFONT 不转移所有权，所有使用字体的窗口销毁后才可释放。
    if (sourceFont_) DeleteObject(sourceFont_);
    if (keyFont_) DeleteObject(keyFont_);
    if (ctlColorBrush_) DeleteObject(ctlColorBrush_);
}

bool MainWindow::create(HINSTANCE inst) {
    // 确保 Msftedit.dll 加载并注册 RICHEDIT50W 窗口类
    static HMODULE msfteditDll = LoadLibraryW(L"Msftedit.dll");
    if (!msfteditDll) return false;

    WNDCLASSEXW wc{sizeof(WNDCLASSEXW)};
    if (!GetClassInfoExW(inst, kWindowClassName, &wc)) {
        wc.style = CS_DBLCLKS | CS_DROPSHADOW;
        wc.lpfnWndProc = &MainWindow::wndProcStatic;
        wc.hInstance = inst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kWindowClassName;
        wc.hIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED));
        if (!RegisterClassExW(&wc)) return false;
    }

    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, kWindowClassName, L"蛋蛋翻译", WS_POPUP,
                            100, 100, 420, 320, nullptr, nullptr, inst, this);
    if (!hwnd_) {
        // 创建期间 WM_NCCREATE 已写入 hwnd_，失败时窗口已被系统销毁，需清空防析构二次释放
        hwnd_ = nullptr;
        return false;
    }

    UINT dpi = GetDpiForWindow(hwnd_);
    dpiScale_ = static_cast<float>(dpi) / 96.0f;
    widthPx_ = static_cast<int>(std::round(420 * dpiScale_));
    heightPx_ = static_cast<int>(std::round(320 * dpiScale_));
    SetWindowPos(hwnd_, nullptr, 100, 100, widthPx_, heightPx_, SWP_NOZORDER | SWP_NOACTIVATE);

    int cornerPref = 1; // DWMWCP_DONOTROUND：圆角由我们精确画 14 DIP
    DwmSetWindowAttribute(hwnd_, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &cornerPref, sizeof(cornerPref));

    // 原文 RichEdit 子窗口：无外框，纯文本，多步撤销
    // DirectComposition 画布在 WS_POPUP 主窗口上会覆盖 WS_CHILD 子控件；改为属主为主窗口的 WS_POPUP 保证其合成在画布上方
    sourceEdit_ = CreateWindowExW(0, kRichEditClass, L"",
                                  WS_POPUP | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | ES_NOHIDESEL,
                                  0, 0, 100, 47, hwnd_, nullptr, inst, nullptr);
    if (!sourceEdit_ || !SetWindowSubclass(sourceEdit_, &EditSubclassStaticProc, kSubclassSource,
                                            reinterpret_cast<DWORD_PTR>(this))) return false;
    SendMessageW(sourceEdit_, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
    SendMessageW(sourceEdit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(0, 0));
    SendMessageW(sourceEdit_, EM_SETEVENTMASK, 0, ENM_CHANGE);
    SendMessageW(sourceEdit_, EM_SETLIMITTEXT, 500000, 0);

    const wchar_t* cues[3] = {L"AccessKey ID", L"AccessKey Secret", L"API Key（北京）"};
    for (int i = 0; i < 3; ++i) {
        keyEdits_[i] = CreateWindowExW(0, L"EDIT", L"", WS_POPUP | ES_LEFT | ES_AUTOHSCROLL | ES_PASSWORD,
                                       0, 0, 100, 26, hwnd_, nullptr, inst, nullptr);
        if (!keyEdits_[i] || !SetWindowSubclass(keyEdits_[i], &EditSubclassStaticProc, kSubclassKeyBase + i,
                                                reinterpret_cast<DWORD_PTR>(this))) return false;
        SendMessageW(keyEdits_[i], EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cues[i]));
    }

    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    tooltip_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr,
                               WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                               CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd_, nullptr, inst, nullptr);
    if (tooltip_) {
        TOOLINFOW tool{sizeof(tool)};
        tool.hwnd = hwnd_;
        tool.uFlags = TTF_TRACK | TTF_TRANSPARENT;
        SendMessageW(tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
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
    int darkAttr = darkMode_ ? 1 : 0;
    DwmSetWindowAttribute(hwnd_, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkAttr, sizeof(darkAttr));
    applyChildFontsAndColors(true);
    updateWindowRegion();
    return canvas_->dwrite() && initRendering();
}

bool MainWindow::initRendering() {
    // 硬件 D3D11 + BGRA 支持，失败回退 WARP
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   nullptr, 0, D3D11_SDK_VERSION, &d3dDevice_, nullptr, nullptr);
    if (FAILED(hr)) {
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                          nullptr, 0, D3D11_SDK_VERSION, &d3dDevice_, nullptr, nullptr);
    }
    if (!d3dDevice_ || FAILED(d3dDevice_.As(&dxgiDevice_))) return false;

    D2D1_FACTORY_OPTIONS options{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                 &options, reinterpret_cast<void**>(d2dFactory_.GetAddressOf()))) ||
        FAILED(d2dFactory_->CreateDevice(dxgiDevice_.Get(), &d2dDevice_)) ||
        FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dContext_))) return false;
    d2dContext_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    Microsoft::WRL::ComPtr<IDCompositionVisual2> visual;
    if (FAILED(DCompositionCreateDevice3(dxgiDevice_.Get(), IID_PPV_ARGS(&dcompDevice_))) ||
        FAILED(dcompDevice_->CreateTargetForHwnd(hwnd_, FALSE, &compTarget_)) ||
        FAILED(dcompDevice_->CreateVisual(&visual)) || FAILED(visual.As(&rootVisual_)) ||
        FAILED(visual.As(&rootVisual3_)) || FAILED(dcompDevice_->CreateMatrixTransform(&matrixTransform_)) ||
        FAILED(rootVisual_->SetTransform(matrixTransform_.Get())) || FAILED(compTarget_->SetRoot(rootVisual_.Get()))) {
        return false;
    }
    return ensureSwapChainSize() && commitVisual();
}

void MainWindow::destroyRendering() {
    canvas_->setTarget(nullptr, 96.0f);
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

bool MainWindow::ensureSwapChainSize() {
    const UINT w = static_cast<UINT>(widthPx_), h = static_cast<UINT>(heightPx_);
    if (targetBitmap_) {
        const auto size = targetBitmap_->GetPixelSize();
        if (size.width == w && size.height == h) return true;
    }
    if (!swapChain_) {
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        Microsoft::WRL::ComPtr<IDXGIFactory2> factory2;
        if (FAILED(dxgiDevice_->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&factory2)))) return false;

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = w;
        desc.Height = h;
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
        if (FAILED(factory2->CreateSwapChainForComposition(d3dDevice_.Get(), &desc, nullptr, &swapChain_)) ||
            FAILED(rootVisual_->SetContent(swapChain_.Get()))) return false;
    } else {
        d2dContext_->SetTarget(nullptr);
        targetBitmap_.Reset();
        if (FAILED(swapChain_->ResizeBuffers(2, w, h, DXGI_FORMAT_B8G8R8A8_UNORM, 0))) return false;
    }
    Microsoft::WRL::ComPtr<IDXGISurface> surface;
    const auto props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface))) ||
        FAILED(d2dContext_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &targetBitmap_))) return false;
    d2dContext_->SetTarget(targetBitmap_.Get());
    return true;
}

bool MainWindow::isVisible() const {
    return hwnd_ && IsWindowVisible(hwnd_) != FALSE;
}

void MainWindow::applyRectPx(int xPx, int yPx, int widthPx, int heightPx, bool animateHeight) {
    if (!hwnd_) return;
    targetXPx_ = xPx;
    targetYPx_ = yPx;
    if (animateHeight && isVisible() && !motion::reduceMotion() && heightPx != heightPx_ && widthPx == widthPx_) {
        if (!heightTween_.running || heightTween_.to != heightPx) {
            heightTween_.start(heightPx_, heightPx, motion::kPanelResize, motion::nowSeconds());
            SetTimer(hwnd_, kAnimTimer, 16, nullptr);
        }
        heightPx = heightPx_;
    } else {
        heightTween_.finish();
        if (!entranceRunning_ && !closingRunning_) KillTimer(hwnd_, kAnimTimer);
    }
    // 调用方传入的是目标屏的物理像素，跨屏时不能再按系统建议矩形二次缩放。
    applyingRect_ = true;
    SetWindowPos(hwnd_, nullptr, xPx, yPx, widthPx, heightPx, SWP_NOZORDER | SWP_NOACTIVATE);
    applyingRect_ = false;
    requestImmediateDraw();
}

void MainWindow::updateWindowRegion() {
    if (!hwnd_) return;
    int r = static_cast<int>(std::round(28 * dpiScale_));
    HRGN rgn = CreateRoundRectRgn(0, 0, widthPx_ + 1, heightPx_ + 1, r, r);
    if (rgn && !SetWindowRgn(hwnd_, rgn, FALSE)) DeleteObject(rgn); // 仅成功时由系统接管
}

void MainWindow::setDarkMode(bool dark) {
    if (darkMode_ == dark) return;
    darkMode_ = dark;
    if (hwnd_) {
        int attr = dark ? 1 : 0;
        DwmSetWindowAttribute(hwnd_, 20, &attr, sizeof(attr));
        applyChildFontsAndColors(false);
        requestImmediateDraw();
    }
}

void MainWindow::applyChildFontsAndColors(bool rebuildFonts) {
    const Theme t = currentTheme();
    const COLORREF bg = toColorRef(t.background);
    if (!ctlColorBrush_ || !rebuildFonts) {
        if (HBRUSH brush = CreateSolidBrush(bg)) {
            if (HBRUSH old = std::exchange(ctlColorBrush_, brush)) DeleteObject(old);
        }
    }
    if (rebuildFonts) {
        auto font = [this](float sizeDip) {
            return CreateFontW(-static_cast<int>(std::round(sizeDip * dpiScale_)), 0, 0, 0, FW_NORMAL,
                               FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        };
        if (HFONT next = font(15)) {
            SendMessageW(sourceEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(next), FALSE);
            if (HFONT old = std::exchange(sourceFont_, next)) DeleteObject(old);
        }
        if (HFONT next = font(12)) {
            for (HWND edit : keyEdits_) SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(next), FALSE);
            if (HFONT old = std::exchange(keyFont_, next)) DeleteObject(old);
        }
    }
    CHARFORMAT2W cf{};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_COLOR;
    cf.crTextColor = toColorRef(t.text);
    if (rebuildFonts) {
        cf.dwMask |= CFM_SIZE | CFM_FACE | CFM_WEIGHT;
        cf.yHeight = 225; // 15 DIP × 15 twips
        cf.wWeight = FW_NORMAL;
        wcscpy_s(cf.szFaceName, L"Segoe UI");
    }
    SendMessageW(sourceEdit_, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&cf));
    SendMessageW(sourceEdit_, EM_SETBKGNDCOLOR, 0, bg);
    InvalidateRect(sourceEdit_, nullptr, TRUE);
    for (HWND edit : keyEdits_) InvalidateRect(edit, nullptr, TRUE);
}

std::wstring MainWindow::sourceTextWide() const {
    if (!sourceEdit_) return L"";
    // RICHEDIT50W (Msftedit.dll) 上 GetWindowTextLengthW 可能返回 0，须用 WM_GETTEXTLENGTH 消息
    int len = static_cast<int>(SendMessageW(sourceEdit_, WM_GETTEXTLENGTH, 0, 0));
    if (len <= 0) return L"";
    std::wstring buf(static_cast<size_t>(len) + 2, L'\0');
    int copied = static_cast<int>(SendMessageW(sourceEdit_, WM_GETTEXT, static_cast<WPARAM>(len + 1), reinterpret_cast<LPARAM>(buf.data())));
    buf.resize(copied > 0 ? copied : 0);
    return buf;
}

std::string MainWindow::sourceTextUtf8() const {
    return wideToUtf8(sourceTextWide());
}

void MainWindow::setSourceText(const std::wstring& text, size_t selStart, size_t selLen) {
    if (!sourceEdit_) return;
    if (entranceRunning_ || closingRunning_) standInText_ = text;
    SendMessageW(sourceEdit_, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
    setSourceSelection(selStart, selLen);
}

void MainWindow::focusSource(bool selectAll) {
    if (!isVisible() || closingRunning_ || settingsMode_) return;
    if (entranceRunning_) {
        focusOnEntrance_ = true;
        selectOnEntrance_ = selectAll;
        return;
    }
    if (!IsWindowVisible(sourceEdit_)) return;
    if (GetFocus() != sourceEdit_) {
        SetForegroundWindow(sourceEdit_);
        SetFocus(sourceEdit_);
    }
    if (selectAll && !isSourceComposing()) {
        CHARRANGE range{0, -1};
        SendMessageW(sourceEdit_, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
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
    if (!childrenShown_ || closingRunning_ || !isVisible()) return;
    HWND children[4] = {sourceEdit_, keyEdits_[0], keyEdits_[1], keyEdits_[2]};
    D2D1_RECT_F rects[4] = {layout.sourceRect, layout.keyRects[0], layout.keyRects[1], layout.keyRects[2]};
    bool vis[4] = {layout.sourceVisible, layout.keyFieldsVisible[0], layout.keyFieldsVisible[1], layout.keyFieldsVisible[2]};
    for (int i = 0; i < 4; ++i) {
        HWND child = children[i];
        if (!child) continue;
        bool wantVisible = vis[i];
        if (!wantVisible && !lastChildVisible_[i]) continue;
        int x = static_cast<int>(std::round(rects[i].left * dpiScale_));
        int y = static_cast<int>(std::round(rects[i].top * dpiScale_));
        int w = std::max(1, static_cast<int>(std::round((rects[i].right - rects[i].left) * dpiScale_)));
        int h = std::max(1, static_cast<int>(std::round((rects[i].bottom - rects[i].top) * dpiScale_)));
        POINT pt{x, y};
        ClientToScreen(hwnd_, &pt); // WS_POPUP 子窗口按屏幕坐标定位
        RECT targetRect{pt.x, pt.y, pt.x + w, pt.y + h};
        bool unchanged = childRectValid_[i] && lastChildVisible_[i] == wantVisible &&
                         lastChildScreenRects_[i].left == targetRect.left &&
                         lastChildScreenRects_[i].top == targetRect.top &&
                         lastChildScreenRects_[i].right == targetRect.right &&
                         lastChildScreenRects_[i].bottom == targetRect.bottom;
        if (unchanged) continue;
        // OCR 进度切回原文时，属主可能已升到隐藏的输入框上面。仅在重新显示时恢复层级。
        UINT flags = SWP_NOACTIVATE | SWP_NOOWNERZORDER | (wantVisible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        if (!wantVisible || lastChildVisible_[i]) flags |= SWP_NOZORDER;
        if (!wantVisible && GetFocus() == child) SetFocus(hwnd_);
        if (!SetWindowPos(child, HWND_TOP, targetRect.left, targetRect.top, w, h, flags)) continue;
        lastChildScreenRects_[i] = targetRect;
        lastChildVisible_[i] = wantVisible;
        childRectValid_[i] = true;
    }
}

void MainWindow::applyChildVisibility(bool visible) {
    bool effective = visible && hwnd_ && IsWindowVisible(hwnd_) && !closingRunning_;
    childrenShown_ = effective;
    if (!effective) {
        HWND children[4] = {sourceEdit_, keyEdits_[0], keyEdits_[1], keyEdits_[2]};
        for (int i = 0; i < 4; ++i) {
            childRectValid_[i] = false;
            if (children[i] && IsWindowVisible(children[i])) ShowWindow(children[i], SW_HIDE);
            lastChildVisible_[i] = false;
        }
        return;
    }
    syncChildLayout(childLayout_);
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
    if (index < 0 || index >= 3 || !IsWindowVisible(keyEdits_[index]) || !IsWindowEnabled(keyEdits_[index])) return;
    SetFocus(keyEdits_[index]);
}

void MainWindow::present(PlacementKind kind, int targetXPx, int targetYPx, int targetWidthPx, int targetHeightPx,
                         bool activateAndFocusEdit) {
    if (!hwnd_) return;
    const bool visible = isVisible();
    const bool enter = !visible || closingRunning_;
    closingRunning_ = false;
    entranceKind_ = kind;
    applyRectPx(targetXPx, targetYPx, targetWidthPx, targetHeightPx, false);
    if (enter && !motion::reduceMotion()) {
        if (!visible) {
            if (kind == PlacementKind::trayBelow) visual_ = {0.97, -6, 0};
            else if (kind == PlacementKind::centerTop) visual_ = {0.975, -7, 0};
            else visual_ = {0.955, -4, 0};
        }
        transitionFrom_ = visual_;
        entranceRunning_ = true;
        standInText_ = sourceTextWide();
        applyChildVisibility(false);
        // 先提交首帧变换，再显示 HWND，避免闪出上次关闭前的完整画面。
        commitVisual();
        const double now = motion::nowSeconds();
        entranceProgress_.start(0, 0, 1, now);
        opacity_.start(visual_.alpha, 1, 0.15, now);
        SetTimer(hwnd_, kAnimTimer, 16, nullptr);
    }
    if (!visible) ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    if (!entranceRunning_) syncVisualToFinal();
    updateRepaintTimer();
    requestImmediateDraw();
    if (activateAndFocusEdit) {
        if (entranceRunning_) SetForegroundWindow(hwnd_);
        focusSource(true);
    } else {
        focusOnEntrance_ = false;
    }
}

void MainWindow::cancelCloseAnimation() {
    if (!closingRunning_) return;
    RECT wr{};
    GetWindowRect(hwnd_, &wr);
    present(entranceKind_, wr.left, wr.top, widthPx_, heightPx_, false);
}

bool MainWindow::commitVisual() {
    if (!dcompDevice_) return false;
    const double delta = 1.0 - visual_.scale;
    const double pivotY = entranceKind_ == PlacementKind::nearPoint ? heightPx_ * 0.5 : 0.0;
    const auto scale = static_cast<float>(visual_.scale);
    D2D1::Matrix3x2F m(scale, 0, 0, scale, static_cast<float>(widthPx_ * 0.5 * delta),
                       static_cast<float>(pivotY * delta + visual_.offsetYDip * dpiScale_));
    if (SUCCEEDED(matrixTransform_->SetMatrix(m)) &&
        SUCCEEDED(rootVisual3_->SetOpacity(static_cast<float>(visual_.alpha))) &&
        SUCCEEDED(dcompDevice_->Commit())) return true;
    destroyRendering();
    if (!inRenderFrame_) requestImmediateDraw();
    return false;
}

void MainWindow::syncVisualToFinal() {
    entranceRunning_ = closingRunning_ = false;
    if (!heightTween_.running) KillTimer(hwnd_, kAnimTimer);
    standInText_.clear();
    visual_ = {};
    commitVisual();
    applyChildVisibility(true);
    requestImmediateDraw();
    const bool focus = std::exchange(focusOnEntrance_, false);
    if (focus && GetForegroundWindow() == hwnd_) focusSource(selectOnEntrance_);
}

void MainWindow::closeAnimated(bool immediate) {
    if (!isVisible() || (closingRunning_ && !immediate)) return;
    const bool hadStandIn = entranceRunning_ || closingRunning_;
    focusOnEntrance_ = entranceRunning_ = false;
    closingRunning_ = true;
    heightTween_.finish();
    cancelPointer();
    if (immediate || motion::reduceMotion()) {
        finishClose();
        return;
    }
    if (!hadStandIn) standInText_ = sourceTextWide();
    transitionFrom_ = visual_;
    if (entranceKind_ == PlacementKind::trayBelow) closeTo_ = {0.975, -4, 0};
    else if (entranceKind_ == PlacementKind::centerTop) closeTo_ = {0.98, -4, 0};
    else closeTo_ = {0.96, -2, 0};
    opacity_.start(0, 1, motion::kPanelOut, motion::nowSeconds(), motion::TweenTrack::EaseIn);
    applyChildVisibility(false);
    requestImmediateDraw();
    SetTimer(hwnd_, kAnimTimer, 16, nullptr);
}

void MainWindow::finishClose() {
    applyChildVisibility(false);
    ShowWindow(hwnd_, SW_HIDE);
    closingRunning_ = false;
    standInText_.clear();
    if (onCloseAnimationDone) onCloseAnimationDone();
}

bool MainWindow::isMouseInTopbarDragArea(float xDip, float yDip) const {
    if (yDip < 0 || yDip > 34 || (handAt && handAt(xDip, yDip))) return false;
    // 设置页返回按钮 backRect_(12,6,52,26) 位于顶栏区域，须让点击穿透给按钮而非拖拽窗口
    if (settingsMode_ && xDip >= 12.0f && xDip <= 64.0f && yDip >= 6.0f && yDip <= 32.0f) return false;
    // 右侧 5 个图标按钮区域（每个 26 + 间距 4 = 30，共约 150 DIP）不可拖；左上角图标+标题文字区域可拖
    float rightButtonsLeft = 420.0f - 12.0f - 5.0f * 30.0f - 6.0f;
    return xDip < rightButtonsLeft;
}

void MainWindow::requestRepaint(double durationSec) {
    if (!isVisible()) return;
    if (durationSec > 0) {
        repaintUntil_ = std::max(repaintUntil_, motion::nowSeconds() + durationSec);
        updateRepaintTimer();
    }
    requestImmediateDraw();
}

void MainWindow::setContinuousRepaint(bool enabled) {
    if (continuousRepaint_ == enabled) return;
    continuousRepaint_ = enabled;
    updateRepaintTimer();
    requestImmediateDraw();
}

void MainWindow::updateRepaintTimer() {
    const bool needed = isVisible() && (continuousRepaint_ || repaintUntil_ > 0);
    if (needed == repaintTimerRunning_) return;
    if (needed) repaintTimerRunning_ = SetTimer(hwnd_, kRepaintTimer, 16, nullptr) != 0;
    else {
        KillTimer(hwnd_, kRepaintTimer);
        repaintTimerRunning_ = false;
    }
}

void MainWindow::requestImmediateDraw() {
    if (!hwnd_ || !isVisible() || drawMessagePosted_) return;
    drawMessagePosted_ = true;
    if (!PostMessageW(hwnd_, kMsgCoalescedDraw, 0, 0)) drawMessagePosted_ = false;
}

void MainWindow::renderFrame() {
    if (inRenderFrame_) return; // 防重入保护：绘制过程中绝不重入 renderFrame
    if (!isVisible() || widthPx_ <= 0 || heightPx_ <= 0) return;
    struct RenderGuard {
        bool& flag;
        explicit RenderGuard(bool& f) : flag(f) { flag = true; }
        ~RenderGuard() { flag = false; }
    } guard(inRenderFrame_);
    if (d2dContext_ && !ensureSwapChainSize()) destroyRendering();
    const bool recovering = !d2dContext_;
    if (recovering && !initRendering()) {
        destroyRendering();
        return;
    }
    d2dContext_->BeginDraw();
    Theme theme = currentTheme();
    const float dpi = dpiScale_ * 96.0f;
    if (canvas_->target() != d2dContext_.Get() || canvas_->dpi() != dpi) canvas_->setTarget(d2dContext_.Get(), dpi);

    // 1. 圆角背景画布（四角透明）
    float wDip = widthPx_ / dpiScale_;
    float hDip = heightPx_ / dpiScale_;
    canvas_->clear(Color{0, 0, 0, 0});
    D2D1_RECT_F bg{0.0f, 0.0f, wDip, hDip};
    canvas_->fillRoundRect(bg, 14.0f, theme.background);

    // 2. 调用方绘制主界面或设置页
    if (onDrawOverlay) onDrawOverlay(*canvas_, theme, motion::nowSeconds());

    // 3. 替身文本（进退场 transform 动画期间画输入文本快照）
    if (!standInText_.empty() && childLayout_.sourceVisible) {
        const D2D1_RECT_F& r = childLayout_.sourceRect;
        canvas_->pushClip(r);
        canvas_->drawText(standInText_, r, 15.0f, theme.text, 400, true,
                          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, 2.0f, false);
        canvas_->popClip();
    }

    // 4. 外层 1px outerBorder 圆角描边（内缩 0.5 与 Mac 一致）
    D2D1_RECT_F border{0.5f, 0.5f, wDip - 0.5f, hDip - 0.5f};
    canvas_->strokeRoundRect(border, 14.0f, theme.outerBorder, 1.0f);

    HRESULT hr = d2dContext_->EndDraw();
    if (SUCCEEDED(hr)) hr = swapChain_->Present(0, 0);
    if (FAILED(hr)) {
        destroyRendering();
        // 仅设备丢失才主动补帧；其他错误等下次正常绘制，避免坏设备造成消息死循环。
        if (!recovering && (hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)) {
            requestImmediateDraw();
        }
    }
}

void MainWindow::tickAnimations(double nowSec) {
    if (!isVisible()) return;
    if (heightTween_.running) {
        // 即便跨过截止时间，仍提交最后一帧的精确目标高度。
        const int h = static_cast<int>(std::round(heightTween_.valueAt(nowSec)));
        if (!heightTween_.active(nowSec)) heightTween_.finish();
        if (h != heightPx_) {
            int y = targetYPx_;
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi)) {
                y = std::clamp(y, static_cast<int>(mi.rcWork.top),
                               static_cast<int>(std::max(mi.rcWork.top, mi.rcWork.bottom - h)));
            }
            SetWindowPos(hwnd_, nullptr, targetXPx_, y, widthPx_, h, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    if (entranceRunning_) {
        if (!entranceProgress_.active(nowSec) && !opacity_.active(nowSec)) {
            syncVisualToFinal();
            return;
        }
        const double progress = entranceProgress_.valueAt(nowSec);
        visual_.scale = std::lerp(transitionFrom_.scale, 1.0, progress);
        visual_.offsetYDip = std::lerp(transitionFrom_.offsetYDip, 0.0, progress);
        visual_.alpha = opacity_.valueAt(nowSec);
        commitVisual();
    } else if (closingRunning_) {
        if (!opacity_.active(nowSec)) {
            finishClose();
            return;
        }
        const double progress = opacity_.valueAt(nowSec);
        visual_.scale = std::lerp(transitionFrom_.scale, closeTo_.scale, progress);
        visual_.offsetYDip = std::lerp(transitionFrom_.offsetYDip, closeTo_.offsetYDip, progress);
        visual_.alpha = std::lerp(transitionFrom_.alpha, closeTo_.alpha, progress);
        commitVisual();
    } else if (!heightTween_.running) {
        KillTimer(hwnd_, kAnimTimer);
    }
}

LRESULT CALLBACK MainWindow::wndProcStatic(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        if (self) self->hwnd_ = hWnd; // CreateWindowExW 返回前 wndProc 就会用到 hwnd_（含 DefWindowProcW）
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) return self->wndProc(msg, wParam, lParam);
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

bool MainWindow::preTranslate(const MSG& msg) {
    if ((msg.message != WM_KEYDOWN && msg.message != WM_SYSKEYDOWN) || !msg.hwnd) return false;
    int field = -1;
    if (msg.hwnd != hwnd_ && msg.hwnd != sourceEdit_) {
        for (int i = 0; i < 3; ++i) {
            if (msg.hwnd == keyEdits_[i]) field = i;
        }
        if (field < 0) return false;
    }
    // 不截取输入法的选词、确认、取消及 Unicode 输入。
    if (composingEdit_ || msg.wParam == VK_PROCESSKEY) return false;
    if (!isVisible() || closingRunning_) return false;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0 || (msg.lParam & (1L << 29)) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const auto vk = static_cast<uint32_t>(msg.wParam);
    if (field >= 0) {
        if (vk == VK_RETURN && !ctrl && !alt && !shift) {
            if (!(msg.lParam & (1L << 30)) && onSaveService) onSaveService(field == 2 ? 1 : 0);
            return true;
        }
        // 密钥框内除导航、保存和 Esc 外一律留给原生编辑器，尤其是 Ctrl+C/V/A。
        if (vk != VK_ESCAPE && vk != VK_TAB) return false;
    }
    if (vk == VK_TAB && settingsMode_ && !ctrl && !alt) {
        for (int step = 1; step <= 3; ++step) {
            const int start = field < 0 ? (shift ? 0 : 2) : field;
            const int next = (start + (shift ? -step : step) + 3) % 3;
            if (IsWindowVisible(keyEdits_[next]) && IsWindowEnabled(keyEdits_[next])) {
                focusKeyField(next);
                return true;
            }
        }
    }
    if (field >= 0 && vk == VK_TAB) return false;

    // 刚唤起即打字：提前结束替身动画，把已发给宿主的首个按键交给真正的编辑器。
    const bool earlyKey = msg.hwnd == hwnd_ && entranceRunning_ && focusOnEntrance_;
    if (earlyKey) syncVisualToFinal();
    if (vk != VK_PACKET && onKeyDown && onKeyDown(vk, ctrl, alt, shift)) return true;
    if (earlyKey && GetFocus() == sourceEdit_) {
        MSG editMsg = msg;
        editMsg.hwnd = sourceEdit_;
        TranslateMessage(&editMsg);
        DispatchMessageW(&editMsg);
        return true;
    }
    return false;
}

LRESULT MainWindow::editSubclassProc(HWND hEdit, UINT msg, WPARAM wParam, LPARAM lParam, bool isSource) {
    if (msg == WM_CLOSE) {
        // 子输入框为属主 WS_POPUP，拦截 Alt+F4 等关闭请求，禁止销毁输入框本身
        if (onRequestClose) onRequestClose();
        else closeAnimated(false);
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        LRESULT r = DefSubclassProc(hEdit, msg, wParam, lParam);
        if (hEdit == sourceEdit_) sourceEdit_ = nullptr;
        for (int i = 0; i < 3; ++i) {
            if (keyEdits_[i] == hEdit) keyEdits_[i] = nullptr;
        }
        return r;
    }
    if (msg == WM_IME_STARTCOMPOSITION) {
        composingEdit_ = hEdit;
        if (isSource && onCompositionChanged) onCompositionChanged();
    } else if (msg == WM_IME_ENDCOMPOSITION || msg == WM_KILLFOCUS) {
        LRESULT result = DefSubclassProc(hEdit, msg, wParam, lParam);
        if (composingEdit_ == hEdit) {
            composingEdit_ = nullptr;
            if (isSource && onCompositionChanged) onCompositionChanged();
        }
        return result;
    } else if (isSource && msg == WM_SETFOCUS) {
        LRESULT result = DefSubclassProc(hEdit, msg, wParam, lParam);
        if (GetFocus() == hEdit && onSourceFocus) onSourceFocus();
        return result;
    } else if (isSource && msg == WM_LBUTTONDOWN && GetFocus() == hEdit) {
        if (onSourceFocus) onSourceFocus(); // 已有焦点时点击不再产生 WM_SETFOCUS
    } else if (!isSource && msg == WM_MOUSEWHEEL) {
        // WS_POPUP 的滚轮不冒泡，转交设置页。
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd_, &pt);
        if (onMouse) onMouse(3, pt.x / dpiScale_, pt.y / dpiScale_, GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    }
    return DefSubclassProc(hEdit, msg, wParam, lParam);
}

void MainWindow::updateTooltip(std::wstring text) {
    if (!tooltip_ || tooltipText_ == text) return;
    TOOLINFOW tool{sizeof(tool)};
    tool.hwnd = hwnd_;
    tool.uFlags = TTF_TRACK | TTF_TRANSPARENT;
    if (!tooltipText_.empty()) SendMessageW(tooltip_, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&tool));
    tooltipText_ = std::move(text);
    if (tooltipText_.empty()) return;
    tool.lpszText = tooltipText_.data();
    SendMessageW(tooltip_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
    POINT pt{};
    GetCursorPos(&pt);
    SendMessageW(tooltip_, TTM_TRACKPOSITION, 0, MAKELPARAM(pt.x, pt.y + static_cast<int>(18 * dpiScale_)));
    SendMessageW(tooltip_, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&tool));
}

void MainWindow::cancelPointer() {
    updateTooltip({});
    const bool sendUp = pointerDown_ && !draggingWindow_;
    pointerDown_ = draggingWindow_ = false;
    if (GetCapture() == hwnd_) ReleaseCapture();
    if (sendUp && onMouse) onMouse(2, -1000, -1000, 0);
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
    case WM_SHOWWINDOW:
        if (!wParam) {
            cancelPointer();
            applyChildVisibility(false);
            KillTimer(hwnd_, kAnimTimer);
            KillTimer(hwnd_, kRepaintTimer);
            repaintTimerRunning_ = false;
            repaintUntil_ = 0;
            heightTween_.finish();
            entranceRunning_ = focusOnEntrance_ = false;
        }
        break;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && !closingRunning_ && handAt) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd_, &pt);
            if (handAt(pt.x / dpiScale_, pt.y / dpiScale_)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    case WM_MOUSEMOVE: {
        if (closingRunning_) return 0;
        if (draggingWindow_) {
            POINT pt{};
            GetCursorPos(&pt);
            updateDrag(pt.x, pt.y);
            return 0;
        }
        const float x = GET_X_LPARAM(lParam) / dpiScale_;
        const float y = GET_Y_LPARAM(lParam) / dpiScale_;
        if (!pointerDown_) {
            if (!tooltipText_.empty() && (!tooltipAt || tooltipAt(x, y) != tooltipText_)) updateTooltip({});
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, HOVER_DEFAULT};
            if (tooltipAt && tooltipText_.empty()) tme.dwFlags |= TME_HOVER;
            TrackMouseEvent(&tme);
        }
        if (onMouse) onMouse(0, x, y, 0);
        return 0;
    }
    case WM_MOUSEHOVER:
        if (!pointerDown_ && !closingRunning_ && tooltipAt && isVisible()) {
            updateTooltip(tooltipAt(GET_X_LPARAM(lParam) / dpiScale_, GET_Y_LPARAM(lParam) / dpiScale_));
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        cancelCloseAnimation();
        updateTooltip({});
        const float x = GET_X_LPARAM(lParam) / dpiScale_;
        const float y = GET_Y_LPARAM(lParam) / dpiScale_;
        if (entranceRunning_) {
            // 进场中已开始操作结果或按钮时，动画结束不能再抢回原文焦点。
            const auto& r = childLayout_.sourceRect;
            focusOnEntrance_ = childLayout_.sourceVisible && x >= r.left && x < r.right && y >= r.top && y < r.bottom;
            selectOnEntrance_ = false;
        }
        pointerDown_ = true;
        SetCapture(hwnd_);
        if (isMouseInTopbarDragArea(x, y)) {
            draggingWindow_ = true;
            GetCursorPos(&dragStartCursor_);
            RECT wr{};
            GetWindowRect(hwnd_, &wr);
            dragStartWinX_ = wr.left;
            dragStartWinY_ = wr.top;
        } else if (onMouse) {
            onMouse(msg == WM_LBUTTONDOWN ? 1 : 5, x, y, 0);
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        if (!pointerDown_) return 0;
        pointerDown_ = false;
        const bool dragging = std::exchange(draggingWindow_, false);
        if (GetCapture() == hwnd_) ReleaseCapture();
        if (dragging) {
            if (onDragFinished) onDragFinished();
        } else if (onMouse) {
            onMouse(2, GET_X_LPARAM(lParam) / dpiScale_, GET_Y_LPARAM(lParam) / dpiScale_, 0);
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        cancelPointer();
        break;
    case WM_MOUSEWHEEL: {
        if (closingRunning_) return 0;
        updateTooltip({});
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd_, &pt);
        if (onMouse) onMouse(3, pt.x / dpiScale_, pt.y / dpiScale_, GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    }
    case WM_MOUSELEAVE:
        updateTooltip({});
        if (!pointerDown_ && onMouse) onMouse(4, -100.0f, -100.0f, 0);
        return 0;
    case WM_CLOSE:
        if (onRequestClose) onRequestClose();
        else closeAnimated(false);
        return 0;
    case kMsgCoalescedDraw:
        drawMessagePosted_ = false;
        renderFrame();
        return 0;
    case WM_HOTKEY:
        if (onHotKey) onHotKey(wParam);
        return 0;
    case WM_WINDOWPOSCHANGED: {
        const auto& pos = *reinterpret_cast<const WINDOWPOS*>(lParam);
        if (!(pos.flags & SWP_NOSIZE) && (widthPx_ != pos.cx || heightPx_ != pos.cy)) {
            widthPx_ = pos.cx;
            heightPx_ = pos.cy;
            updateWindowRegion();
            requestImmediateDraw();
        }
        if (!(pos.flags & SWP_NOMOVE) || !(pos.flags & SWP_NOSIZE)) syncChildLayout(childLayout_);
        break;
    }
    case WM_COMMAND:
        // 当前 Msftedit.dll (RICHEDIT50W) 将 EN_CHANGE 通过 WM_COMMAND 而非 WM_NOTIFY 发送
        if (sourceEdit_ && reinterpret_cast<HWND>(lParam) == sourceEdit_ && HIWORD(wParam) == EN_CHANGE) {
            if (onSourceChanged) onSourceChanged();
            return 0;
        }
        break;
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
            if (repaintUntil_ > 0 && motion::nowSeconds() >= repaintUntil_) {
                repaintUntil_ = 0;
                updateRepaintTimer();
            }
            requestImmediateDraw();
            return 0;
        }
        if (onTimer) onTimer(wParam);
        return 0;
    case WM_DPICHANGED: {
        dpiScale_ = static_cast<float>(HIWORD(wParam)) / 96.0f;
        updateTooltip({});
        if (!applyingRect_) {
            const auto& suggested = *reinterpret_cast<const RECT*>(lParam);
            const int width = static_cast<int>(std::round(420 * dpiScale_));
            applyRectPx(suggested.left, suggested.top, width, suggested.bottom - suggested.top, false);
            if (draggingWindow_) {
                GetCursorPos(&dragStartCursor_);
                dragStartWinX_ = suggested.left;
                dragStartWinY_ = suggested.top;
            }
        }
        if (sourceEdit_) applyChildFontsAndColors(true);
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

void MainWindow::updateDrag(int xScreenPx, int yScreenPx) {
    targetXPx_ = dragStartWinX_ + xScreenPx - dragStartCursor_.x;
    targetYPx_ = dragStartWinY_ + yScreenPx - dragStartCursor_.y;
    SetWindowPos(hwnd_, nullptr, targetXPx_, targetYPx_, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

} // namespace dandan
