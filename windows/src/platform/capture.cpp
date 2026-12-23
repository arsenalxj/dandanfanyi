#include "capture.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windowsx.h>
#include <ole2.h>
#include <oleauto.h>
#include <oleacc.h>
#include <wrl/client.h>
#include <uiautomation.h>
#include <UIAutomationClient.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <condition_variable>
#include <new>
#include <atomic>
#include <mutex>
#include <chrono>
#include <memory>
#include <vector>
#include <utility>
#include <algorithm>
#include <cmath>

#include "../../resource.h"

// WinRT OCR
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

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

// 由系统线程池接管任务，提交失败时上下文仍归调用方，没有半启动的可 join 线程。
template<class Task>
bool submitWorker(Task task) {
    auto* context = new (std::nothrow) Task(std::move(task));
    if (!context) return false;
    if (TrySubmitThreadpoolCallback([](PTP_CALLBACK_INSTANCE, void* arg) {
        std::unique_ptr<Task> work(static_cast<Task*>(arg));
        (*work)();
    }, context, nullptr)) return true;
    delete context;
    return false;
}

struct Apartment {
    explicit Apartment(winrt::apartment_type type) { winrt::init_apartment(type); }
    ~Apartment() { winrt::uninit_apartment(); }
};

using Microsoft::WRL::ComPtr;
using CaptureStatus = CaptureOutcome::Status;

struct SelectionSource {
    HWND window = nullptr;
    DWORD pid = 0;
    HWND focus = nullptr;
    POINT point{};

    static SelectionSource current(POINT pt) {
        SelectionSource source;
        source.point = pt;
        source.window = GetForegroundWindow();
        GUITHREADINFO gui{sizeof(gui)};
        DWORD tid = GetWindowThreadProcessId(source.window, &source.pid);
        if (tid && GetGUIThreadInfo(tid, &gui)) source.focus = gui.hwndFocus;
        return source;
    }

    bool matches() const {
        if (!window || !pid || pid == GetCurrentProcessId()) return false;
        auto other = current(point);
        return window == other.window && pid == other.pid && focus == other.focus;
    }
};

// 预检快照只活在同一个 MTA 工作线程，不把 COM 指针传到主线程或跨 apartment 比较。
struct SelectionSnapshot {
    ComPtr<IUIAutomationElement> focused;
    ComPtr<IUIAutomationElement> owner;
    std::vector<ComPtr<IUIAutomationTextRange>> ranges;
    std::string text;
};

bool sameElement(IUIAutomation* uia, IUIAutomationElement* a, IUIAutomationElement* b) {
    BOOL same = FALSE;
    return SUCCEEDED(uia->CompareElements(a, b, &same)) && same;
}

// 必须沿原始树找到属于来源顶层窗口的原生控件。仅比较 exe 或进程不能区分同应用的多个窗口。
CaptureStatus checkElement(IUIAutomationTreeWalker* walker, IUIAutomationElement* element,
                           const SelectionSource& source) {
    ComPtr<IUIAutomationElement> node = element;
    for (int depth = 0; depth < 64 && node; ++depth) {
        int pid = 0;
        BOOL password = FALSE;
        UIA_HWND native{};
        if (FAILED(node->get_CurrentProcessId(&pid)) || static_cast<DWORD>(pid) != source.pid)
            return CaptureStatus::changed;
        if (FAILED(node->get_CurrentIsPassword(&password))) return CaptureStatus::none;
        if (password) return CaptureStatus::passwordProtected;
        if (FAILED(node->get_CurrentNativeWindowHandle(&native))) return CaptureStatus::none;
        if (native) {
            return GetAncestor(reinterpret_cast<HWND>(native), GA_ROOT) == source.window
                ? CaptureStatus::ok : CaptureStatus::changed;
        }
        ComPtr<IUIAutomationElement> parent;
        if (FAILED(walker->GetParentElement(node.Get(), &parent))) break;
        node = std::move(parent);
    }
    return CaptureStatus::none;
}

CaptureStatus readRanges(IUIAutomationTextPattern* pattern, SelectionSnapshot& snapshot,
                         bool saveRanges, const SelectionSnapshot* expected) {
    constexpr int limit = 5000;
    ComPtr<IUIAutomationTextRangeArray> ranges;
    int count = 0;
    if (FAILED(pattern->GetSelection(&ranges)) || !ranges || FAILED(ranges->get_Length(&count)))
        return CaptureStatus::none;
    if (expected && expected->ranges.size() != static_cast<size_t>(count)) return CaptureStatus::changed;
    if (count <= 0 || count > limit) return CaptureStatus::none;
    std::wstring combined;
    for (int i = 0; i < count; ++i) {
        ComPtr<IUIAutomationTextRange> range;
        if (FAILED(ranges->GetElement(i, &range)) || !range) return CaptureStatus::none;
        if (expected) {
            BOOL equal = FALSE;
            // Compare 要求两端点都相同；相同文字出现在别处不能通过复核。
            if (FAILED(range->Compare(expected->ranges[i].Get(), &equal)) || !equal) return CaptureStatus::changed;
        } else if (saveRanges) {
            ComPtr<IUIAutomationTextRange> copy;
            if (FAILED(range->Clone(&copy)) || !copy) return CaptureStatus::none;
            snapshot.ranges.push_back(std::move(copy));
        }
        BstrGuard b;
        if (FAILED(range->GetText(limit + 1 - static_cast<int>(combined.size()), &b.v)) || !b.v)
            return CaptureStatus::none;
        std::wstring_view piece(b.v, SysStringLen(b.v));
        if (piece.empty()) continue;
        auto asciiAlnum = [](wchar_t c) {
            return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
        };
        if (!combined.empty() && asciiAlnum(combined.back()) && asciiAlnum(piece.front())) combined.push_back(L' ');
        if (combined.size() + piece.size() > limit) return CaptureStatus::none;
        combined.append(piece);
    }
    snapshot.text = trim(wideToUtf8(combined));
    if (expected && snapshot.text != expected->text) return CaptureStatus::changed;
    return snapshot.text.empty() ? CaptureStatus::none : CaptureStatus::ok;
}

CaptureStatus readSelection(IUIAutomation* uia, const SelectionSource& source, bool orb,
                            SelectionSnapshot& snapshot, const SelectionSnapshot* expected) {
    if (!source.matches()) return CaptureStatus::changed;
    ComPtr<IUIAutomationTreeWalker> walker;
    if (FAILED(uia->get_RawViewWalker(&walker)) || !walker ||
        FAILED(uia->GetFocusedElement(&snapshot.focused)) || !snapshot.focused) return CaptureStatus::none;
    auto status = checkElement(walker.Get(), snapshot.focused.Get(), source);
    if (status != CaptureStatus::ok) return status;
    if (expected && !sameElement(uia, snapshot.focused.Get(), expected->focused.Get())) return CaptureStatus::changed;

    // 鼠标划词绑定抬起位置，快捷键优先用焦点；仅无 TextPattern 时才查另一入口。
    for (int pass = 0; pass < 2; ++pass) {
        ComPtr<IUIAutomationElement> node;
        if ((pass == 0) == orb) {
            if (GetAncestor(WindowFromPoint(source.point), GA_ROOT) != source.window) return CaptureStatus::changed;
            if (FAILED(uia->ElementFromPoint(source.point, &node)) || !node) return CaptureStatus::none;
            status = checkElement(walker.Get(), node.Get(), source);
            if (status != CaptureStatus::ok) return status;
        } else {
            node = snapshot.focused;
        }
        for (int depth = 0; depth < 5 && node; ++depth) {
            ComPtr<IUIAutomationTextPattern> pattern;
            HRESULT hr = node->GetCurrentPatternAs(UIA_TextPatternId, IID_PPV_ARGS(&pattern));
            if (FAILED(hr) && hr != UIA_E_NOTSUPPORTED && hr != E_NOINTERFACE) return CaptureStatus::none;
            if (pattern) {
                if (depth) {
                    status = checkElement(walker.Get(), node.Get(), source);
                    if (status != CaptureStatus::ok) return status;
                }
                if (expected && !sameElement(uia, node.Get(), expected->owner.Get())) return CaptureStatus::changed;
                snapshot.owner = std::move(node);
                return readRanges(pattern.Get(), snapshot, orb && !expected, expected);
            }
            ComPtr<IUIAutomationElement> parent;
            if (FAILED(walker->GetParentElement(node.Get(), &parent))) return CaptureStatus::none;
            node = std::move(parent);
        }
    }
    return CaptureStatus::none;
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
// HotKeyController：保持旧注册直到新组合全部到位，不以相同 ID 叠加注册。
// ============================================================================

HotKeyController::HotKeyController(HWND messageHwnd) : hwnd_(messageHwnd) {
    for (int i = 0; i < 3; ++i) current_[i] = HotKeyShortcut::defaultFor(static_cast<HotKeyAction>(i));
}

HotKeyController::~HotKeyController() {
    for (int id : ids_) unregisterId(id);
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
    if (hwnd_ && id) UnregisterHotKey(hwnd_, id);
}

std::optional<HotKeyAction> HotKeyController::actionForId(WPARAM id) const {
    for (size_t i = 0; i < ids_.size(); ++i) {
        if (id && id == static_cast<WPARAM>(ids_[i])) return static_cast<HotKeyAction>(i);
    }
    return std::nullopt;
}

bool HotKeyController::initialize(const HotKeyShortcut& toggle, const HotKeyShortcut& selection, const HotKeyShortcut& screenshot) {
    Bindings desired{toggle, selection, screenshot};
    if (ids_[0] || ids_[1] || ids_[2]) return replaceAll(desired);
    // 首次启动时允许部分可用；偏好与各动作的实际注册状态分别保留。
    current_ = desired;
    for (size_t i = 0; i < ids_.size(); ++i) {
        if (registerId(kIds[i], desired[i])) ids_[i] = kIds[i];
    }
    return ids_[0] && ids_[1] && ids_[2];
}

bool HotKeyController::replaceAll(const Bindings& desired, const std::array<bool, 3>& active) {
    std::array<int, 3> next{};
    for (size_t i = 0; i < next.size(); ++i) {
        if (!active[i]) continue;
        for (size_t j = 0; j < i; ++j) {
            if (active[j] && desired[i] == desired[j]) return false;
        }
        // 默认组合可能已由另一动作占用；只换映射，不释放组合再抢注。
        for (size_t j = 0; j < ids_.size(); ++j) {
            if (ids_[j] && current_[j] == desired[i]) next[i] = ids_[j];
        }
    }
    for (size_t i = 0; i < next.size(); ++i) {
        if (!active[i] || next[i]) continue;
        // 六个 ID 足以同时持有全套新旧组合，且不含前台 Esc 的 0x4454。
        int freeId = *std::find_if(std::begin(kIds), std::end(kIds), [&](int id) {
            return !actionForId(id) && std::find(next.begin(), next.end(), id) == next.end();
        });
        if (!registerId(freeId, desired[i])) {
            for (int id : next) if (id && !actionForId(id)) unregisterId(id);
            return false;
        }
        next[i] = freeId;
    }
    ids_.swap(next);
    current_ = desired;
    for (int id : next) if (id && !actionForId(id)) unregisterId(id);
    return true;
}

bool HotKeyController::apply(HotKeyAction action, const HotKeyShortcut& desired) {
    size_t idx = static_cast<size_t>(action);
    if (idx >= ids_.size()) return false;
    auto bindings = current_;
    bindings[idx] = desired;
    std::array<bool, 3> active{};
    for (size_t i = 0; i < ids_.size(); ++i) active[i] = i == idx || ids_[i];
    return replaceAll(bindings, active);
}

bool HotKeyController::restoreDefaults() {
    return replaceAll({HotKeyShortcut::defaultFor(HotKeyAction::toggleInput),
                       HotKeyShortcut::defaultFor(HotKeyAction::translateSelection),
                       HotKeyShortcut::defaultFor(HotKeyAction::translateScreenshot)});
}

// ============================================================================
// 纯 UIA 异步划词
// ============================================================================

namespace {

using Clock = std::chrono::steady_clock;
using CaptureCallback = std::function<void(CaptureOutcome)>;

struct CaptureRequest : std::enable_shared_from_this<CaptureRequest> {
    SelectionSource source;
    MainThreadPoster poster;
    CaptureCallback callback;
    Clock::time_point deadline;
    std::mutex mutex;
    std::condition_variable done;

    void finish(CaptureOutcome result) {
        CaptureCallback cb;
        {
            std::lock_guard lock(mutex);
            if (!callback) return;
            cb = std::exchange(callback, nullptr);
        }
        done.notify_one();
        poster([src = source, until = deadline, cb = std::move(cb), result = std::move(result)]() mutable {
            if (Clock::now() >= until) result = {CaptureStatus::timeout};
            else if (result.status == CaptureStatus::ok && !src.matches()) result = {CaptureStatus::changed};
            cb(std::move(result));
        });
    }

    bool watch() {
        if (submitWorker([self = shared_from_this()] {
            std::unique_lock lock(self->mutex);
            if (self->done.wait_until(lock, self->deadline, [&] { return !self->callback; })) return;
            lock.unlock();
            self->finish({CaptureStatus::timeout});
        })) return true;
        finish({});
        return false;
    }
};

// 唯一允许进入第二次读取的路径是尚未失效的浮标点击。取消时唤醒工作线程就地释放 UIA 对象。
struct OrbSession {
    std::mutex mutex;
    std::condition_variable ready;
    std::shared_ptr<CaptureRequest> confirmation;
    bool closed = false;

    void close(std::shared_ptr<CaptureRequest> request = {}) {
        std::unique_lock lock(mutex);
        if (closed) {
            lock.unlock();
            if (request) request->finish({CaptureStatus::changed});
            return;
        }
        closed = true;
        confirmation = std::move(request);
        ready.notify_one();
    }

    std::shared_ptr<CaptureRequest> waitForClick() {
        std::unique_lock lock(mutex);
        ready.wait_for(lock, std::chrono::seconds(7), [&] { return closed; });
        closed = true;
        return std::move(confirmation);
    }
};

std::shared_ptr<CaptureRequest> makeRequest(SelectionSource source, MainThreadPoster poster,
                                            CaptureCallback cb, int timeoutMs) {
    auto request = std::make_shared<CaptureRequest>();
    request->source = source;
    request->poster = std::move(poster);
    request->callback = std::move(cb);
    request->deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    return request;
}

void runCapture(std::shared_ptr<CaptureRequest> request, const std::shared_ptr<OrbSession>& orb) {
    try {
        Apartment apt(winrt::apartment_type::multi_threaded);
        ComPtr<IUIAutomation2> uia;
        if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) || !uia)
            return request->finish({});
        uia->put_ConnectionTimeout(2000);
        uia->put_TransactionTimeout(2000);
        SelectionSnapshot first;
        auto status = readSelection(uia.Get(), request->source, !!orb, first, nullptr);
        if (status != CaptureStatus::ok) return request->finish({status});
        if (orb) {
            // 预检不把文字传出工作线程；明确点击后重新取值，绝不提交快照里的文字。
            request->finish({CaptureStatus::ok});
            request = orb->waitForClick();
            if (!request) return;
            SelectionSnapshot fresh;
            status = readSelection(uia.Get(), request->source, true, fresh, &first);
            if (status != CaptureStatus::ok) return request->finish({status});
            first = std::move(fresh);
        }
        request->finish({CaptureStatus::ok, std::move(first.text), processNameOfWindow(request->source.window)});
    } catch (const winrt::hresult_error&) {
        request->finish({});
    } catch (const std::exception&) {
        request->finish({});
    }
}

void startCapture(const std::shared_ptr<CaptureRequest>& request, std::shared_ptr<OrbSession> orb = {}) {
    if (!request->source.matches()) return request->finish({CaptureStatus::changed});
    if (!request->watch()) return;
    if (!submitWorker([request, orb = std::move(orb)] { runCapture(request, orb); })) request->finish({});
}

} // namespace

void captureSelectionAsync(MainThreadPoster poster, CaptureCallback callback, int timeoutMs) {
    POINT point{};
    GetCursorPos(&point);
    startCapture(makeRequest(SelectionSource::current(point), std::move(poster), std::move(callback), timeoutMs));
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
    HWINEVENTHOOK focusHook = nullptr;
    HWND orbWnd = nullptr;

    bool leftDown = false;
    POINT downPt{};
    POINT lastUpPt{};
    DWORD lastUpTick = 0;
    SelectionSource source;
    std::shared_ptr<OrbSession> session;
    UINT_PTR precheckGeneration = 0;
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
        focusHook = SetWinEventHook(EVENT_OBJECT_FOCUS, EVENT_OBJECT_FOCUS, nullptr,
                                    &Impl::foregroundChangedProc, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (!mouseHook || !fgHook || !focusHook) uninstallHooks();
    }

    void uninstallHooks() {
        if (mouseHook) { UnhookWindowsHookEx(mouseHook); mouseHook = nullptr; }
        if (fgHook) { UnhookWinEvent(fgHook); fgHook = nullptr; }
        if (focusHook) { UnhookWinEvent(focusHook); focusHook = nullptr; }
        if (activeInstance == this) activeInstance = nullptr;
    }

    static void CALLBACK foregroundChangedProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD) {
        Impl* self = activeInstance;
        if (!self || !self->source.window || hwnd == self->orbWnd) return;
        // 浏览器会对同一焦点重复派发 EVENT_OBJECT_FOCUS。只在真正切走时取消，
        // 点击时仍在工作线程复核 UIA 元素和选区两端，不能以事件本身代替比较。
        if (!self->source.matches()) self->hideOrbInternal();
    }

    void hideOrbInternal() {
        ++precheckGeneration;
        if (session) std::exchange(session, nullptr)->close();
        source = {};
        hideWindow();
    }

    void hideWindow() {
        if (visible) {
            visible = false;
            if (orbWnd) {
                KillTimer(orbWnd, kDandanTimerOrbLifecycle);
                KillTimer(orbWnd, kDandanTimerOrbEntrance);
                ShowWindow(orbWnd, SW_HIDE);
            }
        }
    }

    void showOrbAt(POINT cursorPt) {
        if (!orbWnd) createOrbWindow();
        if (!orbWnd) return hideOrbInternal();

        HMONITOR mon = MonitorFromPoint(cursorPt, MONITOR_DEFAULTTONEAREST);
        UINT dpi = 96, dpiY = 96;
        if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dpiY))) dpi = GetDpiForWindow(mainHwnd);
        const float dpiScale = dpi / 96.0f;
        const int sizePx = static_cast<int>(std::round(28.0f * dpiScale));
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
        if (!SetTimer(orbWnd, kDandanTimerOrbLifecycle, 120, nullptr)) return hideOrbInternal();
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
    void startPrecheck() {
        if (!enabled || !source.matches() || isExcludedProcessName(processNameOfWindow(source.window), excluded))
            return hideOrbInternal();
        session = std::make_shared<OrbSession>();
        auto request = makeRequest(source, poster, [weak = std::weak_ptr(session)](CaptureOutcome outcome) {
            auto live = weak.lock();
            Impl* self = activeInstance;
            if (!live || !self || self->session != live) return;
            if (outcome.status == CaptureStatus::ok) self->showOrbAt(self->source.point);
            else self->hideOrbInternal();
        }, 2500);
        startCapture(request, session);
    }

    static LRESULT CALLBACK lowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
        Impl* self = activeInstance;
        if (nCode == HC_ACTION && self) {
            auto* ms = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);
            if (wParam == WM_LBUTTONDOWN) {
                RECT orbRect{};
                bool onOrb = self->visible && GetWindowRect(self->orbWnd, &orbRect) && PtInRect(&orbRect, ms->pt);
                self->leftDown = !onOrb;
                self->downPt = ms->pt;
                if (!onOrb) self->hideOrbInternal();
                // 浏览器仍在前台时，短按不会切换焦点，也可能完全落在两次定时检查之间。
                RECT panel{};
                if (IsWindowVisible(self->mainHwnd) && GetWindowRect(self->mainHwnd, &panel) &&
                    !PtInRect(&panel, ms->pt) && !self->visible) {
                    PostMessageW(self->mainHwnd, kDandanMsgOutsideClick, 0, 0);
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
                    self->source = SelectionSource::current(ms->pt);
                    PostMessageW(self->mainHwnd, kDandanMsgOrbPrecheck, 0, static_cast<LPARAM>(self->precheckGeneration));
                }
            } else if (wParam == WM_MOUSEWHEEL || wParam == WM_MOUSEHWHEEL || wParam == WM_RBUTTONDOWN) {
                self->hideOrbInternal();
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
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_LBUTTONUP: {
            if (!visible) return 0;
            hideWindow(); // 只收起外观，保留当前代次的唯一一次确认机会。
            if (!PostMessageW(mainHwnd, kDandanMsgOrbClicked, 0, static_cast<LPARAM>(precheckGeneration)))
                hideOrbInternal();
            return 0;
        }
        case WM_TIMER:
            if (!visible) return 0;
            if (wParam == kDandanTimerOrbLifecycle) {
                // 3.5 秒超时关闭；或鼠标移离浮标过远提前关闭
                if (orbWnd) {
                    RECT r{};
                    GetWindowRect(orbWnd, &r);
                    POINT pt{};
                    GetCursorPos(&pt);
                    POINT center{ (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
                    double dist = std::hypot(pt.x - center.x, pt.y - center.y);
                    if (dist > 220.0 || GetTickCount() - entranceStartTick >= 3500 || !source.matches()) {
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
                hideOrbInternal();
            }
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    void drawOrb(HDC hdc) {
        RECT client{};
        GetClientRect(orbWnd, &client);
        HDC mem = CreateCompatibleDC(hdc);
        int w = client.right, h = client.bottom;
        HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);

        HBRUSH bgBrush = CreateSolidBrush(systemPrefersDark() ? RGB(31, 31, 29) : RGB(255, 255, 255));
        FillRect(mem, &client, bgBrush);
        DeleteObject(bgBrush);

        double s = std::max(0.3, entranceScale);
        int pad = static_cast<int>(std::round((1.0 - std::min(1.0, s)) * (w / 2.0)));
        RECT card{pad, pad, w - pad, h - pad};
        HBRUSH cardBrush = CreateSolidBrush(systemPrefersDark() ? RGB(31, 31, 29) : RGB(255, 255, 255));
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
        stop();
    }
}

void SelectionOrbController::stop() {
    impl_->enabled = false;
    impl_->leftDown = false;
    impl_->lastUpTick = 0;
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
    impl_->hideOrbInternal();
    impl_->excluded = settings.excludedApps();
}

void SelectionOrbController::confirmOrbSelection(CaptureCallback callback) {
    auto session = impl_->session;
    if (!session || !impl_->source.matches()) {
        impl_->hideOrbInternal();
        callback({CaptureStatus::changed});
        return;
    }
    impl_->hideWindow();
    auto request = makeRequest(impl_->source, impl_->poster,
        [session, cb = std::move(callback)](CaptureOutcome outcome) mutable {
            auto self = Impl::activeInstance;
            if (!self || self->session != session) outcome = {CaptureStatus::changed};
            else self->hideOrbInternal();
            cb(std::move(outcome));
        }, 3000);
    if (request->watch()) session->close(std::move(request));
}

bool SelectionOrbController::handleAppMessage(UINT msg, WPARAM, LPARAM lParam) {
    if (msg != kDandanMsgOrbPrecheck && msg != kDandanMsgOrbClicked) return false;
    if (static_cast<UINT_PTR>(lParam) != impl_->precheckGeneration || !impl_->enabled) return true;
    if (msg == kDandanMsgOrbClicked) return !impl_->session;
    impl_->startPrecheck();
    return true;
}

bool SelectionOrbController::handleTimer(UINT_PTR) {
    return false;
}

// ============================================================================
// 全屏截图框选 + WinRT OCR（内存 SoftwareBitmap，不落盘）
// ============================================================================

struct ScreenshotOcrController::Impl : std::enable_shared_from_this<Impl> {
    MainThreadPoster poster;
    std::function<void()> onRecognizing;
    CompleteCallback callback;
    HWND overlay = nullptr;
    bool dragging = false;
    POINT startPt{};   // 屏幕物理像素坐标
    POINT currentPt{}; // 屏幕物理像素坐标
    int virtX = 0, virtY = 0, virtW = 0, virtH = 0;

    using Buffer = winrt::Windows::Storage::Streams::Buffer;
    using AsyncInfo = winrt::Windows::Foundation::IAsyncInfo;
    static inline std::atomic_flag recognizing{};
    std::atomic_bool cancelled{false};
    std::mutex operationMutex;
    AsyncInfo operation{nullptr};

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
        if (!SetWindowRgn(overlay, rgnAll, TRUE)) DeleteObject(rgnAll); // 仅成功时由系统接管
        RedrawWindow(overlay, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
    }

    void paintOverlay(HDC hdc) {
        RECT client{0, 0, virtW, virtH};
        HBRUSH black = CreateSolidBrush(RGB(10, 10, 10));
        FillRect(hdc, &client, black);
        DeleteObject(black);

        RECT sel = selectionRectScreen();
        RECT cr{ sel.left - virtX, sel.top - virtY, sel.right - virtX, sel.bottom - virtY };
        if (cr.right - cr.left >= 2 && cr.bottom - cr.top >= 2) {
            HBRUSH white = CreateSolidBrush(RGB(255, 255, 255));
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

    static bool grabPixelsBGRA(RECT rc, const Buffer& pixels) {
        // 所有可能抛异常的 WinRT 访问都在 GDI 资源获取前完成。
        auto* destination = pixels.data();
        const auto length = pixels.Length();
        const int outW = rc.right - rc.left;
        const int outH = rc.bottom - rc.top;
        HDC hdcScreen = GetDC(nullptr);
        if (!hdcScreen) return false;
        HDC hdcMem = CreateCompatibleDC(hdcScreen);
        if (!hdcMem) {
            ReleaseDC(nullptr, hdcScreen);
            return false;
        }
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
            return false;
        }
        HGDIOBJ oldObj = SelectObject(hdcMem, hBmp);
        bool copied = bits && oldObj && BitBlt(hdcMem, 0, 0, outW, outH, hdcScreen, rc.left, rc.top, SRCCOPY | CAPTUREBLT);
        if (copied) copied = GdiFlush() != FALSE;
        if (copied) memcpy(destination, bits, length);
        if (oldObj) SelectObject(hdcMem, oldObj);
        DeleteObject(hBmp);
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return copied;
    }

    void closeOverlay() {
        if (HWND h = std::exchange(overlay, nullptr)) DestroyWindow(h);
    }

    // 仅在主线程消费完成回调。移除框选层不代表识别已经结束。
    void complete(Status status, const std::string& text = {}) {
        if (auto cb = std::exchange(callback, nullptr)) cb(status, text);
    }

    void cancel() {
        callback = nullptr;
        cancelled = true;
        closeOverlay();
        AsyncInfo pending{nullptr};
        {
            std::lock_guard lock(operationMutex);
            pending = std::move(operation);
        }
        if (!pending) return;
        try {
            pending.Cancel();
        } catch (const winrt::hresult_error&) {
            // 操作可能已结束；工作线程仍会根据 cancelled 丢弃结果。
        } catch (const std::bad_alloc&) {
            // 内存不足时同样保留取消标记。
        }
    }

    Status recognize(Buffer pixels, int width, int height, std::string& text) {
        using namespace winrt::Windows::Graphics::Imaging;
        using namespace winrt::Windows::Media::Ocr;
        using namespace winrt::Windows::Globalization;
        if (cancelled) return Status::cancelled;
        auto engine = OcrEngine::TryCreateFromLanguage(Language(L"zh-Hans"));
        if (!engine) engine = OcrEngine::TryCreateFromLanguage(Language(L"en-US"));
        if (!engine) engine = OcrEngine::TryCreateFromUserProfileLanguages();
        if (!engine) return Status::noLanguage;
        if (cancelled) return Status::cancelled;

        // BitBlt 不保证 alpha 通道有效，按不透明像素处理。
        auto* data = pixels.data();
        const auto length = pixels.Length();
        for (size_t i = 3; i < length; i += 4) data[i] = 255;
        if (cancelled) return Status::cancelled;
        auto bitmap = SoftwareBitmap::CreateCopyFromBuffer(pixels, BitmapPixelFormat::Bgra8,
                                                           width, height, BitmapAlphaMode::Ignore);
        pixels = nullptr;
        if (cancelled) return Status::cancelled;
        auto async = engine.RecognizeAsync(bitmap);
        auto result = [&] {
            // 在 MTA 退出前清掉取消句柄；Cancel 和 get 不持互斥锁。
            struct OperationGuard {
                Impl& owner;
                ~OperationGuard() {
                    std::lock_guard lock(owner.operationMutex);
                    owner.operation = nullptr;
                }
            } guard{*this};
            bool abort;
            {
                std::lock_guard lock(operationMutex);
                abort = cancelled.load();
                if (!abort) operation = async.as<AsyncInfo>();
            }
            if (abort) async.Cancel();
            return async.get();
        }();
        if (cancelled) return Status::cancelled;
        std::vector<OcrBox> boxes;
        auto lines = result.Lines();
        uint32_t lineCount = lines ? lines.Size() : 0;
        for (uint32_t li = 0; li < lineCount; ++li) {
            if (cancelled) return Status::cancelled;
            auto words = lines.GetAt(li).Words();
            uint32_t wordCount = words ? words.Size() : 0;
            for (uint32_t wi = 0; wi < wordCount; ++wi) {
                auto word = words.GetAt(wi);
                auto value = wideToUtf8(word.Text());
                if (trim(value).empty()) continue;
                auto r = word.BoundingRect();
                boxes.push_back(OcrBox{std::move(value), r.X, r.Y, r.Width, r.Height});
            }
        }
        if (cancelled) return Status::cancelled;
        if (!boxes.empty()) text = TextNormalizer::mergeOcrBoxes(boxes);
        else text = TextNormalizer::mergeLines(trim(wideToUtf8(result.Text())));
        return trim(text).empty() ? Status::empty : Status::success;
    }

    void runOcr(Buffer pixels, int width, int height) {
        Status status = Status::failed;
        std::string text;
        try {
            Apartment apt(winrt::apartment_type::multi_threaded);
            status = recognize(std::move(pixels), width, height, text);
        } catch (const winrt::hresult_error&) {
            status = Status::failed;
        } catch (const std::exception&) {
            status = Status::failed;
        }
        recognizing.clear();
        if (cancelled) return;
        try {
            poster([weak = weak_from_this(), status, text = std::move(text)] {
                if (auto self = weak.lock()) self->complete(status, text);
            });
        } catch (const std::bad_alloc&) {
            // 投递器自身无法分配消息时由主线程已启动的识别超时定时器收尾。
        }
    }

    void finishOverlay(bool abort) {
        auto keepAlive = shared_from_this();
        if (!overlay) return;
        dragging = false;
        closeOverlay();
        if (!callback) return;
        if (abort) return complete(Status::cancelled);

        RECT rc = selectionRectScreen();
        const int width = rc.right - rc.left, height = rc.bottom - rc.top;
        if (width < 4 || height < 4) return complete(Status::tooSmall);
        // 即使 WinRT 正忙或取消未完成，也绝不为第二份截图排队分配像素。
        if (recognizing.test_and_set()) return complete(Status::failed);
        Status failure = Status::captureFailed;
        try {
            Apartment apt(winrt::apartment_type::single_threaded);
            const auto maxDimension = winrt::Windows::Media::Ocr::OcrEngine::MaxImageDimension();
            const uint64_t bytes = uint64_t(width) * height * 4;
            if (static_cast<uint32_t>(std::max(width, height)) > maxDimension || bytes > UINT32_MAX) {
                failure = Status::tooLarge;
            } else {
                Buffer pixels(static_cast<uint32_t>(bytes));
                pixels.Length(static_cast<uint32_t>(bytes));
                if (grabPixelsBGRA(rc, pixels)) {
                    failure = Status::failed;
                    // 必须抓取完再展示面板；启动回调也可能同步取消本次识别。
                    onRecognizing();
                    if (!cancelled && submitWorker([self = keepAlive, pixels = std::move(pixels), width, height]() mutable {
                        self->runOcr(std::move(pixels), width, height);
                    })) return;
                }
            }
        } catch (const winrt::hresult_error&) {
            failure = Status::failed;
        } catch (const std::exception&) {
            failure = Status::failed;
        }
        recognizing.clear();
        complete(failure);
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
        case WM_CAPTURECHANGED:
            if (dragging && overlay) finishOverlay(true);
            return 0;
        case WM_CANCELMODE:
        case WM_CLOSE:
            finishOverlay(true);
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) {
                finishOverlay(true);
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                finishOverlay(true);
                return 0;
            }
            break;
        case WM_DESTROY: {
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, 0);
            // 主动收起早已交换掉 overlay；只有外部销毁才在这里取消一次。
            if (overlay == hWnd) {
                auto keepAlive = shared_from_this();
                overlay = nullptr;
                dragging = false;
                complete(Status::cancelled);
            }
            return 0;
        }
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
        if (!SetLayeredWindowAttributes(overlay, 0, 165, LWA_ALPHA)) {
            closeOverlay();
            return false;
        }
        ShowWindow(overlay, SW_SHOW);
        if (overlay) SetForegroundWindow(overlay);
        if (overlay) SetFocus(overlay);
        updateRegionAndRedraw();
        return overlay != nullptr;
    }
};

ScreenshotOcrController::ScreenshotOcrController(MainThreadPoster poster)
    : impl_(std::make_shared<Impl>(std::move(poster))) {
}

ScreenshotOcrController::~ScreenshotOcrController() {
    cancel();
}

void ScreenshotOcrController::start(std::function<void()> onRecognizing, CompleteCallback onComplete) {
    cancel();
    try {
        impl_ = std::make_shared<Impl>(impl_->poster);
    } catch (const std::bad_alloc&) {
        onComplete(Status::failed, {});
        return;
    }
    auto current = impl_;
    current->onRecognizing = std::move(onRecognizing);
    current->callback = std::move(onComplete);
    if (!current->createOverlayWindow()) current->complete(Status::captureFailed);
}

void ScreenshotOcrController::cancel() {
    impl_->cancel();
}

} // namespace dandan
