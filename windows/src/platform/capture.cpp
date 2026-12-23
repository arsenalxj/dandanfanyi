#include "capture.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windowsx.h>
#include <ole2.h>
#include <oleauto.h>
#include <oleacc.h>
#include <uiautomation.h>
#include <shellapi.h>
#include <thread>
#include <atomic>
#include <mutex>
#include <chrono>
#include <memory>
#include <vector>
#include <algorithm>
#include <cmath>

#include "../../resource.h"

// WinRT OCR
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#include <memorybuffer.h>

namespace dandan {

namespace {

constexpr wchar_t kOrbClassName[] = L"DandanSelectionOrbWindow";
constexpr wchar_t kOverlayClassName[] = L"DandanScreenshotOverlayWindow";

std::wstring lowerFileName(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    std::wstring name = (pos == std::wstring::npos) ? path : path.substr(pos + 1);
    return utf8ToWide(lowerAscii(wideToUtf8(name)));
}

std::wstring processPathOfWindow(HWND hwnd) {
    if (!hwnd) return L"";
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return L"";
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return L"";
    wchar_t buf[MAX_PATH * 2]{};
    DWORD len = static_cast<DWORD>(std::size(buf));
    std::wstring result;
    if (QueryFullProcessImageNameW(hProc, 0, buf, &len)) {
        result.assign(buf, len);
    }
    CloseHandle(hProc);
    return result;
}

std::wstring processNameOfWindow(HWND hwnd) {
    std::wstring full = processPathOfWindow(hwnd);
    return full.empty() ? L"" : lowerFileName(full);
}

struct BstrGuard {
    BSTR v = nullptr;
    ~BstrGuard() { if (v) SysFreeString(v); }
};

struct ComGuard {
    bool ok = false;
    bool uninit = false;
    ~ComGuard() { if (ok && uninit) CoUninitialize(); }
};

// 向上遍历最多 5 层父控件查找 TextPattern.GetSelection；绝不回退 DocumentRange 读全文
bool readSelectionFromElement(IUIAutomation* uia, Microsoft::WRL::ComPtr<IUIAutomationElement> node,
                              std::wstring& outText, bool& outPassword) {
    outPassword = false;
    if (!uia || !node) return false;
    Microsoft::WRL::ComPtr<IUIAutomationTreeWalker> walker;
    uia->get_ControlViewWalker(&walker);

    for (int depth = 0; depth < 5 && node; ++depth) {
        BOOL isPwd = FALSE;
        if (SUCCEEDED(node->get_CurrentIsPassword(&isPwd)) && isPwd) {
            outPassword = true;
            return false;
        }
        Microsoft::WRL::ComPtr<IUIAutomationTextPattern> tp;
        if (SUCCEEDED(node->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&tp))) && tp) {
            Microsoft::WRL::ComPtr<IUIAutomationTextRangeArray> ranges;
            if (SUCCEEDED(tp->GetSelection(&ranges)) && ranges) {
                int count = 0;
                ranges->get_Length(&count);
                std::wstring combined;
                for (int i = 0; i < count; ++i) {
                    Microsoft::WRL::ComPtr<IUIAutomationTextRange> r;
                    if (FAILED(ranges->GetElement(i, &r)) || !r) continue;
                    BstrGuard b;
                    if (FAILED(r->GetText(-1, &b.v)) || !b.v) continue;
                    std::wstring piece(b.v);
                    if (!trim(wideToUtf8(piece)).empty()) {
                        if (!combined.empty()) {
                            wchar_t lastCh = combined.back();
                            wchar_t firstCh = piece.empty() ? 0 : piece.front();
                            auto asciiAlnum = [](wchar_t c) {
                                return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
                            };
                            if (asciiAlnum(lastCh) && asciiAlnum(firstCh)) combined.push_back(L' ');
                        }
                        combined += piece;
                    }
                }
                std::string cleaned = trim(wideToUtf8(combined));
                if (!cleaned.empty()) {
                    outText = utf8ToWide(cleaned);
                    return true;
                }
            }
        }
        if (!walker) break;
        Microsoft::WRL::ComPtr<IUIAutomationElement> parent;
        if (FAILED(walker->GetParentElement(node.Get(), &parent)) || !parent) break;
        CONTROLTYPEID ct = UIA_PaneControlTypeId;
        node->get_CurrentControlType(&ct);
        if (ct == UIA_WindowControlTypeId || ct == UIA_DesktopControlTypeId) break;
        node = parent;
    }
    return false;
}

CaptureOutcome performUiaCapture() {
    CaptureOutcome outcome;
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid == GetCurrentProcessId()) {
        outcome.status = CaptureOutcome::Status::none;
        return outcome;
    }
    outcome.sourceProcessExe = processNameOfWindow(fg);

    POINT pt{};
    GetCursorPos(&pt);

    Microsoft::WRL::ComPtr<IUIAutomation> uia;
    HRESULT hr = CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
    if (FAILED(hr) || !uia) {
        outcome.status = CaptureOutcome::Status::none;
        return outcome;
    }

    std::wstring text;
    bool password = false;
    Microsoft::WRL::ComPtr<IUIAutomationElement> focused;
    if (SUCCEEDED(uia->GetFocusedElement(&focused)) && focused) {
        if (readSelectionFromElement(uia.Get(), focused, text, password)) {
            outcome.status = CaptureOutcome::Status::ok;
            outcome.text = wideToUtf8(text);
            return outcome;
        }
        if (password) {
            outcome.status = CaptureOutcome::Status::passwordProtected;
            return outcome;
        }
    }

    Microsoft::WRL::ComPtr<IUIAutomationElement> atPoint;
    if (SUCCEEDED(uia->ElementFromPoint(pt, &atPoint)) && atPoint) {
        if (readSelectionFromElement(uia.Get(), atPoint, text, password)) {
            outcome.status = CaptureOutcome::Status::ok;
            outcome.text = wideToUtf8(text);
            return outcome;
        }
        if (password) {
            outcome.status = CaptureOutcome::Status::passwordProtected;
            return outcome;
        }
    }
    outcome.status = CaptureOutcome::Status::none;
    return outcome;
}

bool isExcludedProcessName(const std::wstring& exeLower, const std::vector<ExcludedApp>& excluded) {
    if (exeLower.empty() || exeLower == L"dandan.exe") return true;
    std::string target = lowerAscii(wideToUtf8(exeLower));
    for (const auto& e : excluded) {
        if (lowerAscii(e.id) == target) return true;
    }
    return false;
}

bool systemPrefersDark() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD value = 1, size = sizeof(DWORD);
    LONG rc = RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr,
                              reinterpret_cast<LPBYTE>(&value), &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) return false;
    return value == 0;
}

} // namespace

// ============================================================================
// HotKeyController（用独立临时 ID 试注册，保证正式绑定绝对不被失败操作破坏）
// ============================================================================

HotKeyController::HotKeyController(HWND messageHwnd) : hwnd_(messageHwnd) {
    for (int i = 0; i < 3; ++i) current_[i] = HotKeyShortcut::defaultFor(static_cast<HotKeyAction>(i));
}

HotKeyController::~HotKeyController() {
    for (int i = 0; i < 3; ++i) unregisterId(kIds[i]);
}

unsigned int HotKeyController::toWinModifiers(uint32_t mods) {
    unsigned int m = MOD_NOREPEAT;
    if (mods & kModAlt) m |= MOD_ALT;
    if (mods & kModCtrl) m |= MOD_CONTROL;
    if (mods & kModShift) m |= MOD_SHIFT;
    if (mods & kModWin) m |= MOD_WIN;
    return m;
}

bool HotKeyController::registerId(int id, const HotKeyShortcut& sc) {
    if (!hwnd_ || !sc.isValid()) return false;
    return RegisterHotKey(hwnd_, id, toWinModifiers(sc.modifiers), static_cast<UINT>(sc.vk)) != FALSE;
}

void HotKeyController::unregisterId(int id) {
    if (hwnd_) UnregisterHotKey(hwnd_, id);
}

bool HotKeyController::initialize(const HotKeyShortcut& toggle, const HotKeyShortcut& selection, const HotKeyShortcut& screenshot) {
    HotKeyShortcut desired[3] = {toggle, selection, screenshot};
    for (int i = 0; i < 3; ++i) {
        // 先 probe 再注册正式 ID，互不影响
        bool probeOk = registerId(kProbeIds[i], desired[i]);
        if (probeOk) unregisterId(kProbeIds[i]);
        bool formalOk = probeOk && registerId(kIds[i], desired[i]);
        registered_[i] = formalOk;
        current_[i] = desired[i]; // 保存偏好想要的组合；注册失败即冲突态
    }
    return registered_[0] && registered_[1] && registered_[2];
}

bool HotKeyController::apply(HotKeyAction action, const HotKeyShortcut& desired) {
    int idx = static_cast<int>(action);
    if (idx < 0 || idx >= 3 || !desired.isValid()) return false;
    for (int i = 0; i < 3; ++i) {
        if (i != idx && current_[i] == desired && registered_[i]) return false; // 应用内重复
    }
    // 先用临时 ID 试注册 desired（不会覆盖同 ID 下的旧正式热键）
    if (!registerId(kProbeIds[idx], desired)) return false; // 系统或其他进程占用 → 原绑定原封不动
    unregisterId(kProbeIds[idx]);

    // 正式提交到正式 ID（同 ID 直接替换旧热键）
    if (!registerId(kIds[idx], desired)) {
        // 极小概率刚试完被抢占：回滚注册原组合
        registerId(kIds[idx], current_[idx]);
        return false;
    }
    current_[idx] = desired;
    registered_[idx] = true;
    return true;
}

bool HotKeyController::restoreDefaults() {
    HotKeyShortcut def[3] = {
        HotKeyShortcut::defaultFor(HotKeyAction::toggleInput),
        HotKeyShortcut::defaultFor(HotKeyAction::translateSelection),
        HotKeyShortcut::defaultFor(HotKeyAction::translateScreenshot)
    };
    // 三组全部通过临时 ID 试注册成功才提交（同一时刻三组同时占用验证互不冲突且系统可用）
    int probedCount = 0;
    for (int i = 0; i < 3; ++i) {
        if (!registerId(kProbeIds[i], def[i])) {
            for (int j = 0; j < probedCount; ++j) unregisterId(kProbeIds[j]);
            return false; // 原三组完全未动
        }
        ++probedCount;
    }
    for (int i = 0; i < 3; ++i) unregisterId(kProbeIds[i]);

    // 三组已验证可用，正式切换
    for (int i = 0; i < 3; ++i) {
        if (registerId(kIds[i], def[i])) {
            current_[i] = def[i];
            registered_[i] = true;
        } else {
            registerId(kIds[i], current_[i]);
        }
    }
    return registered_[0] && registered_[1] && registered_[2];
}

// ============================================================================
// 纯 UIA 异步划词
// ============================================================================

void captureSelectionAsync(MainThreadPoster poster,
                           std::function<void(CaptureOutcome)> callback,
                           int timeoutMs) {
    struct Shared {
        std::mutex mutex;
        bool done = false;
        MainThreadPoster poster;
        std::function<void(CaptureOutcome)> callback;

        void finish(CaptureOutcome outcome) {
            std::lock_guard<std::mutex> lock(mutex);
            if (done) return;
            done = true;
            auto cb = callback;
            auto p = poster;
            p([cb, outcome]() mutable { cb(outcome); });
        }
    };
    auto shared = std::make_shared<Shared>();
    shared->poster = std::move(poster);
    shared->callback = std::move(callback);

    std::thread([shared]() {
        ComGuard com;
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
        com.ok = SUCCEEDED(hr);
        com.uninit = (hr == S_OK || hr == S_FALSE); // RPC_E_CHANGED_MODE 失败时不由我们 uninit
        CaptureOutcome outcome;
        if (com.ok || hr == RPC_E_CHANGED_MODE) {
            outcome = performUiaCapture();
        }
        shared->finish(outcome);
    }).detach();

    std::thread([shared, timeoutMs]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));
        CaptureOutcome timeoutOutcome;
        timeoutOutcome.status = CaptureOutcome::Status::timeout;
        shared->finish(timeoutOutcome);
    }).detach();
}

// ============================================================================
// 鼠标划词浮标
// ============================================================================

struct SelectionOrbController::Impl {
    HWND mainHwnd = nullptr;
    MainThreadPoster poster;
    bool enabled = false;
    std::vector<ExcludedApp> excluded;
    HHOOK mouseHook = nullptr;
    HWINEVENTHOOK fgHook = nullptr;
    HWND orbWnd = nullptr;

    bool leftDown = false;
    POINT downPt{};
    POINT lastUpPt{};
    DWORD lastUpTick = 0;
    std::wstring preflightText;
    uint64_t precheckGeneration = 0;
    bool visible = false;
    double entranceScale = 1.0;
    DWORD entranceStartTick = 0;

    static inline Impl* activeInstance = nullptr;

    void installHooks() {
        if (mouseHook) return;
        activeInstance = this;
        mouseHook = SetWindowsHookExW(WH_MOUSE_LL, &Impl::lowLevelMouseProc, nullptr, 0);
        fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                                 &Impl::foregroundChangedProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    }

    void uninstallHooks() {
        if (mouseHook) { UnhookWindowsHookEx(mouseHook); mouseHook = nullptr; }
        if (fgHook) { UnhookWinEvent(fgHook); fgHook = nullptr; }
        if (activeInstance == this) activeInstance = nullptr;
    }

    static void CALLBACK foregroundChangedProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD) {
        Impl* self = activeInstance;
        if (!self || !self->visible) return;
        // 切到非本进程前台窗口不立即关（点击浮标窗口本身 EX_NOACTIVATE 不会切前台）；切到自身其他窗口时忽略
        if (hwnd == self->orbWnd || hwnd == self->mainHwnd) return;
        self->hideOrbInternal();
    }

    void hideOrbInternal() {
        if (visible) {
            visible = false;
            if (orbWnd) {
                KillTimer(orbWnd, kDandanTimerOrbLifecycle);
                KillTimer(orbWnd, kDandanTimerOrbEntrance);
                ShowWindow(orbWnd, SW_HIDE);
            }
        }
    }

    void showOrbAt(POINT cursorPt, const std::wstring& text) {
        preflightText = text;
        if (!orbWnd) createOrbWindow();
        if (!orbWnd) return;

        float dpiScale = static_cast<float>(GetDpiForWindow(mainHwnd)) / 96.0f;
        int sizePx = static_cast<int>(std::round(28.0f * dpiScale));
        HMONITOR mon = MonitorFromPoint(cursorPt, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(MONITORINFO)};
        GetMonitorInfoW(mon, &mi);
        int marginPx = static_cast<int>(std::round(12.0f * dpiScale));

        int x = cursorPt.x + marginPx;
        int y = cursorPt.y + marginPx;
        if (x + sizePx > mi.rcWork.right - marginPx) x = cursorPt.x - sizePx - marginPx;
        if (y + sizePx > mi.rcWork.bottom - marginPx) y = cursorPt.y - sizePx - marginPx;
        x = std::max(x, static_cast<int>(mi.rcWork.left + marginPx / 2));
        y = std::max(y, static_cast<int>(mi.rcWork.top + marginPx / 2));

        SetWindowPos(orbWnd, HWND_TOPMOST, x, y, sizePx, sizePx, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        visible = true;
        entranceStartTick = GetTickCount();
        entranceScale = motionReduce() ? 1.0 : 0.72;
        SetTimer(orbWnd, kDandanTimerOrbLifecycle, 120, nullptr);
        if (!motionReduce()) SetTimer(orbWnd, kDandanTimerOrbEntrance, 16, nullptr);
        InvalidateRect(orbWnd, nullptr, TRUE);
    }

    static bool motionReduce() {
        BOOL enabled = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, sizeof(BOOL), &enabled, 0)) {
            return enabled == FALSE;
        }
        return false;
    }

    void createOrbWindow();
    void drawOrb(HDC hdc);
    void startPrecheck() {
        if (!enabled) return;
        HWND fg = GetForegroundWindow();
        std::wstring exe = processNameOfWindow(fg);
        if (isExcludedProcessName(exe, excluded)) return;
        uint64_t gen = ++precheckGeneration;
        Impl* raw = this;
        captureSelectionAsync(poster, [raw, gen](CaptureOutcome outcome) {
            if (!activeInstance || activeInstance != raw || raw->precheckGeneration != gen || !raw->enabled) return;
            if (outcome.status == CaptureOutcome::Status::ok && !outcome.text.empty()) {
                POINT pt{};
                GetCursorPos(&pt);
                raw->showOrbAt(pt, utf8ToWide(outcome.text));
            } else {
                raw->hideOrbInternal();
            }
        }, 2500);
    }

    static LRESULT CALLBACK lowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
        Impl* self = activeInstance;
        if (nCode == HC_ACTION && self) {
            auto* ms = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);
            if (wParam == WM_LBUTTONDOWN) {
                self->leftDown = true;
                self->downPt = ms->pt;
                if (self->visible && self->orbWnd) {
                    RECT r{};
                    GetWindowRect(self->orbWnd, &r);
                    if (!PtInRect(&r, ms->pt)) self->hideOrbInternal();
                }
            } else if (wParam == WM_LBUTTONUP) {
                bool wasDown = self->leftDown;
                self->leftDown = false;
                float dpiScale = static_cast<float>(GetDpiForWindow(self->mainHwnd)) / 96.0f;
                double dx = ms->pt.x - self->downPt.x;
                double dy = ms->pt.y - self->downPt.y;
                double dist = std::sqrt(dx * dx + dy * dy);
                DWORD now = GetTickCount();
                bool dragSelect = wasDown && dist >= 8.0 * dpiScale;
                bool doubleClick = false;
                if (wasDown && dist < 6.0 * dpiScale) {
                    if (now - self->lastUpTick <= GetDoubleClickTime()) {
                        double ddx = ms->pt.x - self->lastUpPt.x;
                        double ddy = ms->pt.y - self->lastUpPt.y;
                        if (std::sqrt(ddx * ddx + ddy * ddy) <= 8.0 * dpiScale) {
                            doubleClick = true;
                            self->lastUpTick = 0;
                        }
                    }
                    if (!doubleClick) {
                        self->lastUpPt = ms->pt;
                        self->lastUpTick = now;
                    }
                } else {
                    self->lastUpTick = 0;
                }
                if (dragSelect || doubleClick) {
                    // 投递到主线程异步 UIA 预检，不在钩子回调内直接做 COM 调用
                    PostMessageW(self->mainHwnd, kDandanMsgOrbPrecheck, 0, 0);
                }
            } else if (wParam == WM_MOUSEWHEEL) {
                if (self->visible) self->hideOrbInternal();
            }
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    LRESULT orbWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            drawOrb(hdc);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONUP: {
            hideOrbInternal();
            PostMessageW(mainHwnd, kDandanMsgOrbClicked, 0, 0);
            return 0;
        }
        case WM_TIMER:
            if (wParam == kDandanTimerOrbLifecycle) {
                // 3.5 秒超时关闭；或鼠标移离浮标过远提前关闭
                if (orbWnd) {
                    RECT r{};
                    GetWindowRect(orbWnd, &r);
                    POINT pt{};
                    GetCursorPos(&pt);
                    POINT center{ (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
                    double dist = std::hypot(pt.x - center.x, pt.y - center.y);
                    if (dist > 220.0 || ++lifeTicks >= 29) { // 120ms × 29 ≈ 3.48s；另加显示时长判断
                        hideOrbInternal();
                        break;
                    }
                }
            } else if (wParam == kDandanTimerOrbEntrance) {
                double elapsed = static_cast<double>(GetTickCount() - entranceStartTick) / 1000.0;
                double target = 1.0;
                // orb 弹簧：stiffness 500, damping 30, mass 0.85
                double omega = std::sqrt(500.0 / 0.85);
                double zeta = 30.0 / (2.0 * std::sqrt(500.0 * 0.85));
                double wd = omega * std::sqrt(1.0 - zeta * zeta);
                double x0 = 0.72 - 1.0;
                double envelope = std::exp(-zeta * omega * elapsed);
                double pos = target + envelope * (x0 * std::cos(wd * elapsed) + ((0.0 + zeta * omega * x0) / wd) * std::sin(wd * elapsed));
                entranceScale = pos;
                if (elapsed >= 0.35) {
                    entranceScale = 1.0;
                    if (orbWnd) KillTimer(orbWnd, kDandanTimerOrbEntrance);
                }
                if (orbWnd) InvalidateRect(orbWnd, nullptr, FALSE);
            }
            return 0;
        case WM_DESTROY:
            if (orbWnd == hWnd) {
                orbWnd = nullptr;
                visible = false;
            }
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    int lifeTicks = 0;

    void drawOrb(HDC hdc) {
        RECT client{};
        GetClientRect(orbWnd, &client);
        HDC mem = CreateCompatibleDC(hdc);
        int w = client.right, h = client.bottom;
        HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);

        HBRUSH bgBrush = CreateSolidColorBrush(systemPrefersDark() ? RGB(31, 31, 29) : RGB(255, 255, 255));
        FillRect(mem, &client, bgBrush);
        DeleteObject(bgBrush);

        double s = std::max(0.3, entranceScale);
        int pad = static_cast<int>(std::round((1.0 - std::min(1.0, s)) * (w / 2.0)));
        RECT card{pad, pad, w - pad, h - pad};
        HBRUSH cardBrush = CreateSolidColorBrush(systemPrefersDark() ? RGB(31, 31, 29) : RGB(255, 255, 255));
        HPEN borderPen = CreatePen(PS_SOLID, 1, systemPrefersDark() ? RGB(60, 60, 58) : RGB(224, 224, 218));
        HGDIOBJ oldBrush = SelectObject(mem, cardBrush);
        HGDIOBJ oldPen = SelectObject(mem, borderPen);
        RoundRect(mem, card.left, card.top, card.right, card.bottom, card.right - card.left >= 8 ? 14 : 8, card.right - card.left >= 8 ? 14 : 8);
        SelectObject(mem, oldBrush);
        SelectObject(mem, oldPen);
        DeleteObject(cardBrush);
        DeleteObject(borderPen);

        int iconSize = std::max(8, static_cast<int>((w * 0.64) * s));
        HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
                                                  MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                                  iconSize, iconSize, LR_DEFAULTCOLOR));
        if (icon) {
            DrawIconEx(mem, (w - iconSize) / 2, (h - iconSize) / 2, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
            DestroyIcon(icon);
        }

        BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
    }

    static LRESULT CALLBACK orbWndProcStatic(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        Impl* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<Impl*>(cs->lpCreateParams);
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self) return self->orbWndProc(hWnd, msg, wParam, lParam);
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    void createOrbWindow();
};

void SelectionOrbController::Impl::createOrbWindow() {
    if (orbWnd) return;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(WNDCLASSEXW)};
    if (!GetClassInfoExW(inst, kOrbClassName, &wc)) {
        wc.lpfnWndProc = &Impl::orbWndProcStatic;
        wc.hInstance = inst;
        wc.lpszClassName = kOrbClassName;
        wc.hCursor = LoadCursor(nullptr, IDC_HAND);
        RegisterClassExW(&wc);
    }
    orbWnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             kOrbClassName, L"", WS_POPUP,
                             0, 0, 32, 32, nullptr, nullptr, inst, this);
}

SelectionOrbController::SelectionOrbController(HWND mainHwnd, MainThreadPoster poster)
    : impl_(std::make_unique<Impl>()) {
    impl_->mainHwnd = mainHwnd;
    impl_->poster = std::move(poster);
}

SelectionOrbController::~SelectionOrbController() {
    stop();
    if (impl_ && impl_->orbWnd) DestroyWindow(impl_->orbWnd);
}

void SelectionOrbController::setEnabled(bool enabled, const SettingsStore& settings) {
    impl_->excluded = settings.excludedApps();
    impl_->enabled = enabled;
    if (enabled) {
        impl_->installHooks();
    } else {
        impl_->stop();
        // stop 会把 enabled 置 false，已满足
        impl_->enabled = false;
    }
}

void SelectionOrbController::stop() {
    impl_->enabled = false;
    ++impl_->precheckGeneration;
    impl_->uninstallHooks();
    impl_->hideOrbInternal();
}

void SelectionOrbController::hideOrb() {
    impl_->hideOrbInternal();
}

bool SelectionOrbController::isOrbVisible() const {
    return impl_->visible;
}

void SelectionOrbController::refreshExclusions(const SettingsStore& settings) {
    impl_->excluded = settings.excludedApps();
}

void SelectionOrbController::confirmOrbSelection(std::function<void(CaptureOutcome)> callback) {
    std::wstring expected = impl_->preflightText;
    impl_->hideOrbInternal();
    captureSelectionAsync(impl_->poster, [expected, cb = std::move(callback)](CaptureOutcome outcome) mutable {
        if (outcome.status == CaptureOutcome::Status::ok) {
            // 复核选区文字与预检时完全一致才提交
            if (utf8ToWide(outcome.text) != expected) {
                outcome.status = CaptureOutcome::Status::none;
                outcome.text.clear();
            }
        }
        cb(outcome);
    }, 3000);
}

bool SelectionOrbController::handleAppMessage(UINT msg, WPARAM, LPARAM) {
    if (msg == kDandanMsgOrbPrecheck) {
        impl_->lifeTicks = 0;
        impl_->startPrecheck();
        return true;
    }
    if (msg == kDandanMsgOrbClicked) {
        // 由 AppController 走自己的确认回调流程（避免重复回调）：转发自定义通知由 AppController 主动调 confirmOrbSelection
        return false;
    }
    return false;
}

bool SelectionOrbController::handleTimer(UINT_PTR) {
    return false;
}

// ============================================================================
// 全屏截图框选 + WinRT OCR（内存 SoftwareBitmap，不落盘）
// ============================================================================

struct ScreenshotOcrController::Impl : std::enable_shared_from_this<Impl> {
    MainThreadPoster poster;
    CompleteCallback callback;
    HWND overlay = nullptr;
    bool done = false;
    bool dragging = false;
    POINT startPt{};   // 屏幕物理像素坐标
    POINT currentPt{}; // 屏幕物理像素坐标
    int virtX = 0, virtY = 0, virtW = 0, virtH = 0;

    explicit Impl(MainThreadPoster p) : poster(std::move(p)) {}

    RECT selectionRectScreen() const {
        RECT r{ std::min(startPt.x, currentPt.x), std::min(startPt.y, currentPt.y),
                std::max(startPt.x, currentPt.x), std::max(startPt.y, currentPt.y) };
        return r;
    }

    void updateRegionAndRedraw() {
        if (!overlay) return;
        RECT sel = selectionRectScreen();
        RECT cr{ sel.left - virtX, sel.top - virtY, sel.right - virtX, sel.bottom - virtY };
        bool hasArea = (cr.right - cr.left) >= 2 && (cr.bottom - cr.top) >= 2;
        HRGN rgnAll = CreateRectRgn(0, 0, virtW, virtH);
        if (hasArea) {
            HRGN rgnHole = CreateRectRgn(cr.left, cr.top, cr.right, cr.bottom);
            CombineRgn(rgnAll, rgnAll, rgnHole, RGN_DIFF);
            DeleteObject(rgnHole);
        }
        SetWindowRgn(overlay, rgnAll, TRUE); // 系统接管 rgnAll
        RedrawWindow(overlay, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
    }

    void paintOverlay(HDC hdc) {
        RECT client{0, 0, virtW, virtH};
        HBRUSH black = CreateSolidColorBrush(RGB(10, 10, 10));
        FillRect(hdc, &client, black);
        DeleteObject(black);

        RECT sel = selectionRectScreen();
        RECT cr{ sel.left - virtX, sel.top - virtY, sel.right - virtX, sel.bottom - virtY };
        if (cr.right - cr.left >= 2 && cr.bottom - cr.top >= 2) {
            HBRUSH white = CreateSolidColorBrush(RGB(255, 255, 255));
            // 边框画在洞外四边外环，保证可见
            RECT top{cr.left - 2, cr.top - 2, cr.right + 2, cr.top};
            RECT bottom{cr.left - 2, cr.bottom, cr.right + 2, cr.bottom + 2};
            RECT left{cr.left - 2, cr.top, cr.left, cr.bottom};
            RECT right{cr.right, cr.top, cr.right + 2, cr.bottom};
            FillRect(hdc, &top, white);
            FillRect(hdc, &bottom, white);
            FillRect(hdc, &left, white);
            FillRect(hdc, &right, white);
            DeleteObject(white);

            wchar_t sizeText[64];
            swprintf_s(sizeText, L"%ld × %ld", sel.right - sel.left, sel.bottom - sel.top);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(255, 255, 255));
            int tx = cr.left;
            int ty = (cr.bottom + 24 < virtH) ? (cr.bottom + 6) : (cr.top - 24);
            TextOutW(hdc, tx, ty, sizeText, static_cast<int>(wcslen(sizeText)));
        } else {
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(240, 240, 240));
            const wchar_t* hint = L"拖动框选文字区域 · Esc 取消";
            TextOutW(hdc, virtW / 2 - 110, 48, hint, static_cast<int>(wcslen(hint)));
        }
    }

    static std::vector<uint8_t> grabPixelsBGRA(RECT rc, int& outW, int& outH) {
        outW = rc.right - rc.left;
        outH = rc.bottom - rc.top;
        if (outW <= 0 || outH <= 0) return {};
        HDC hdcScreen = GetDC(nullptr);
        HDC hdcMem = CreateCompatibleDC(hdcScreen);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = outW;
        bmi.bmiHeader.biHeight = -outH; // 负高度：自上而下存储，与屏幕 y 方向一致
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP hBmp = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!hBmp) {
            DeleteDC(hdcMem);
            ReleaseDC(nullptr, hdcScreen);
            return {};
        }
        HGDIOBJ oldObj = SelectObject(hdcMem, hBmp);
        BitBlt(hdcMem, 0, 0, outW, outH, hdcScreen, rc.left, rc.top, SRCCOPY | CAPTUREBLT);
        std::vector<uint8_t> pixels(static_cast<size_t>(outW) * outH * 4);
        if (bits) {
            memcpy(pixels.data(), bits, pixels.size());
            // CreateDIBSection + BitBlt 得到的 alpha 通道为 0，喂 SoftwareBitmap 前必须强制不透明
            for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
        }
        SelectObject(hdcMem, oldObj);
        DeleteObject(hBmp);
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return pixels;
    }

    void finishOverlay(bool cancelled, const std::string& errorCode = {}) {
        auto keepAlive = shared_from_this();
        if (done) return;
        done = true;
        HWND h = overlay;
        overlay = nullptr;
        if (h) DestroyWindow(h);
        if (cancelled) {
            CompleteCallback cb = std::move(callback);
            callback = nullptr;
            if (cb) cb("", true, "");
            return;
        }

        RECT rc = selectionRectScreen();
        if (rc.right - rc.left < 4 || rc.bottom - rc.top < 4) {
            CompleteCallback cb = std::move(callback);
            callback = nullptr;
            if (cb) cb("", false, "ocr_failed");
            return;
        }

        int w = 0, h = 0;
        std::vector<uint8_t> pixels = grabPixelsBGRA(rc, w, h);

        std::weak_ptr<Impl> weakSelf = weak_from_this();
        std::thread([weakSelf, pixels = std::move(pixels), w, h]() mutable {
            struct AptGuard {
                bool active = false;
                ~AptGuard() { if (active) winrt::uninit_apartment(); }
            } apt;
            std::string textOut;
            std::string errCode = "ocr_failed";
            try {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                apt.active = true;
                using namespace winrt::Windows::Graphics::Imaging;
                using namespace winrt::Windows::Media::Ocr;
                using namespace winrt::Windows::Globalization;

                if (w > 0 && h > 0 && pixels.size() >= static_cast<size_t>(w) * h * 4) {
                    SoftwareBitmap bmp(BitmapPixelFormat::Bgra8, w, h, BitmapAlphaMode::Premultiplied);
                    {
                        BitmapBuffer buf = bmp.LockBuffer(BitmapBufferAccessMode::Write);
                        auto reference = buf.CreateReference();
                        winrt::com_ptr<IMemoryBufferByteAccess> access;
                        HRESULT hr = winrt::get_abi(reference)->QueryInterface(
                            __uuidof(IMemoryBufferByteAccess),
                            reinterpret_cast<void**>(winrt::put_abi(access)));
                        if (SUCCEEDED(hr) && access) {
                            uint8_t* data = nullptr;
                            uint32_t capacity = 0;
                            winrt::check_hresult(access->GetBuffer(&data, &capacity));
                            auto plane = buf.GetPlaneDescription(0);
                            uint32_t rowBytes = static_cast<uint32_t>(w) * 4;
                            for (int row = 0; row < h; ++row) {
                                size_t dstOffset = static_cast<size_t>(plane.StartIndex) + static_cast<size_t>(row) * plane.Stride;
                                if (dstOffset + rowBytes <= capacity) {
                                    memcpy(data + dstOffset, pixels.data() + static_cast<size_t>(row) * rowBytes, rowBytes);
                                }
                            }
                        }
                    }

                    OcrEngine engine = nullptr;
                    Language zh(L"zh-Hans");
                    engine = OcrEngine::TryCreateFromLanguage(zh);
                    if (!engine) {
                        Language en(L"en-US");
                        engine = OcrEngine::TryCreateFromLanguage(en);
                    }
                    if (!engine) {
                        engine = OcrEngine::TryCreateFromUserProfileLanguages();
                    }
                    if (engine) {
                        auto result = engine.RecognizeAsync(bmp).get();
                        std::vector<OcrBox> boxes;
                        for (auto const& line : result.Lines()) {
                            for (auto const& word : line.Words()) {
                                std::wstring wtext(word.Text().c_str(), word.Text().size());
                                if (trim(wideToUtf8(wtext)).empty()) continue;
                                auto r = word.BoundingRect();
                                boxes.push_back(OcrBox{ wideToUtf8(wtext), r.X, r.Y, r.Width, r.Height });
                            }
                        }
                        if (!boxes.empty()) {
                            textOut = TextNormalizer::mergeOcrBoxes(boxes);
                            if (!trim(textOut).empty()) errCode.clear();
                            else textOut.clear();
                        } else {
                            std::wstring full = result.Text().c_str();
                            std::string utf8 = trim(wideToUtf8(full));
                            if (!utf8.empty()) {
                                textOut = TextNormalizer::mergeLines(utf8);
                                errCode.clear();
                            }
                        }
                    }
                }
            } catch (...) {
                textOut.clear();
                errCode = "ocr_failed";
            }
            if (textOut.empty() && errCode == "ocr_failed") {
                // 若引擎正常识别但无字，上层按「未识别到文字」提示更贴切；区分逻辑：保持 empty_text
                errCode = "empty_text";
            }
            if (auto self = weakSelf.lock()) {
                MainThreadPoster p = self->poster;
                p([weakSelf, textOut, errCode]() {
                    if (auto alive = weakSelf.lock()) {
                        if (!alive->done) {
                            alive->done = true;
                            CompleteCallback cb = std::move(alive->callback);
                            alive->callback = nullptr;
                            if (cb) cb(textOut, false, textOut.empty() ? std::string("empty_text") : std::string(""));
                        }
                    }
                });
            }
        }).detach();
    }

    LRESULT wndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            paintOverlay(hdc);
            EndPaint(hWnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_SETCURSOR:
            SetCursor(LoadCursor(nullptr, IDC_CROSS));
            return TRUE;
        case WM_MOUSEMOVE:
            if (dragging) {
                currentPt.x = GET_X_LPARAM(lParam) + virtX;
                currentPt.y = GET_Y_LPARAM(lParam) + virtY;
                updateRegionAndRedraw();
            }
            return 0;
        case WM_LBUTTONDOWN:
            dragging = true;
            SetCapture(hWnd);
            startPt.x = GET_X_LPARAM(lParam) + virtX;
            startPt.y = GET_Y_LPARAM(lParam) + virtY;
            currentPt = startPt;
            updateRegionAndRedraw();
            return 0;
        case WM_LBUTTONUP:
            if (dragging) {
                dragging = false;
                ReleaseCapture();
                currentPt.x = GET_X_LPARAM(lParam) + virtX;
                currentPt.y = GET_Y_LPARAM(lParam) + virtY;
                finishOverlay(false);
            }
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                finishOverlay(true);
                return 0;
            }
            break;
        case WM_DESTROY:
            if (overlay == hWnd) overlay = nullptr;
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    static LRESULT CALLBACK wndProcStatic(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        Impl* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<Impl*>(cs->lpCreateParams);
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self) return self->wndProc(hWnd, msg, wParam, lParam);
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    bool createOverlayWindow() {
        HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{sizeof(WNDCLASSEXW)};
        if (!GetClassInfoExW(inst, kOverlayClassName, &wc)) {
            wc.lpfnWndProc = &Impl::wndProcStatic;
            wc.hInstance = inst;
            wc.lpszClassName = kOverlayClassName;
            wc.hCursor = LoadCursor(nullptr, IDC_CROSS);
            wc.hbrBackground = nullptr;
            RegisterClassExW(&wc);
        }
        virtX = GetSystemMetrics(SM_XVIRTUALSCREEN);
        virtY = GetSystemMetrics(SM_YVIRTUALSCREEN);
        virtW = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        virtH = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        overlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW,
                                  kOverlayClassName, L"截图框选", WS_POPUP,
                                  virtX, virtY, virtW, virtH, nullptr, nullptr, inst, this);
        if (!overlay) return false;
        SetLayeredWindowAttributes(overlay, 0, 165, LWA_ALPHA);
        ShowWindow(overlay, SW_SHOW);
        SetForegroundWindow(overlay);
        SetFocus(overlay);
        updateRegionAndRedraw();
        return true;
    }
};

ScreenshotOcrController::ScreenshotOcrController(MainThreadPoster poster)
    : impl_(std::make_shared<Impl>(std::move(poster))) {
}

ScreenshotOcrController::~ScreenshotOcrController() {
    // 析构时抑制回调，只负责关窗口
    impl_->done = true;
    impl_->callback = nullptr;
    if (impl_->overlay) {
        HWND h = impl_->overlay;
        impl_->overlay = nullptr;
        DestroyWindow(h);
    }
}

bool ScreenshotOcrController::start(CompleteCallback onComplete) {
    // 复用 Impl 前若上一次仍在运行则拒绝
    if (impl_->overlay && !impl_->done) return false;
    // 创建一个新的干净状态块，避免上一轮回调悬挂共享状态
    auto fresh = std::make_shared<Impl>(impl_->poster);
    fresh->callback = std::move(onComplete);
    if (!fresh->createOverlayWindow()) {
        return false;
    }
    impl_ = fresh;
    return true;
}

void ScreenshotOcrController::cancel() {
    if (!impl_) return;
    if (!impl_->done && impl_->overlay) {
        impl_->finishOverlay(true);
    } else {
        impl_->done = true;
        impl_->callback = nullptr;
    }
}

} // namespace dandan
