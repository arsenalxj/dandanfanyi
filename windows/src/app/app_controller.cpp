#include "app_controller.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <shellapi.h>
#include <shellscalingapi.h>
#include <dwmapi.h>
#include <richedit.h>
#include <shlobj.h>
#include <thread>
#include <cmath>
#include <algorithm>

namespace dandan {

namespace {

constexpr int kPassiveEscapeId = 0x4454;

std::wstring exeDirectoryPath() {
    wchar_t buf[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    std::wstring full(buf);
    size_t pos = full.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : full.substr(0, pos);
}

bool fileExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool trimString(std::string& s) {
    s = trim(s);
    return !s.empty();
}

std::string serviceNameFor(int service) {
    return service == 2 ? "Qwen-MT-Flash" : "阿里云机器翻译";
}

std::wstring hotkeyActionTitle(HotKeyAction a) {
    switch (a) {
    case HotKeyAction::toggleInput: return L"唤起窗口";
    case HotKeyAction::translateSelection: return L"划词翻译";
    case HotKeyAction::translateScreenshot: return L"截图翻译";
    }
    return L"";
}

// 收集当前桌面可见有标题窗口的进程候选（供「添加应用」菜单选择）
void collectVisibleProcessCandidates(std::vector<std::wstring>& exePathsOut) {
    struct Ctx { std::vector<std::wstring>* list; };
    Ctx ctx{&exePathsOut};
    EnumWindows([](HWND hWnd, LPARAM lParam) -> BOOL {
        auto* ctx = reinterpret_cast<Ctx*>(lParam);
        if (!IsWindowVisible(hWnd)) return TRUE;
        if (GetWindowTextLengthW(hWnd) <= 0) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hWnd, &pid);
        if (pid == 0 || pid == GetCurrentProcessId()) return TRUE;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (h) {
            wchar_t path[1024]{};
            DWORD len = static_cast<DWORD>(std::size(path));
            if (QueryFullProcessImageNameW(h, 0, path, &len)) {
                std::wstring p(path, len);
                // 去重
                bool exists = false;
                for (const auto& e : *ctx->list) if (_wcsicmp(e.c_str(), p.c_str()) == 0) { exists = true; break; }
                if (!exists) ctx->list->push_back(p);
            }
            CloseHandle(h);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
}

} // namespace

AppController::AppController() {
    session_ = Session::create("");
}

AppController::~AppController() {
    // 先取消一切异步回调与窗口，再让子对象析构
    releasePassiveEscape();
    cancelPendingWork();
    if (screenshot_) screenshot_->cancel();
    if (orb_) orb_->stop();
    removeTrayIcon();
    if (trayData_.hIcon) { DestroyIcon(trayData_.hIcon); trayData_.hIcon = nullptr; }
}

bool AppController::initialize(HINSTANCE inst, bool offline) {
    inst_ = inst;
    offline_ = offline;
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    exeDir_ = exeDirectoryPath();

    // 词库与品牌图定位（优先 exe 同目录便携布局；开发构建回退仓库路径）
    dbPath_ = exeDir_ + L"\\ECDICT.sqlite";
    if (!fileExists(dbPath_)) {
        std::wstring alt = exeDir_ + L"\\..\\..\\Sources\\Dandan\\Resources\\ECDICT.sqlite";
        if (fileExists(alt)) dbPath_ = alt;
    }
    brandPath_ = exeDir_ + L"\\BrandIcon.png";
    if (!fileExists(brandPath_)) {
        std::wstring alt = exeDir_ + L"\\resources\\BrandIcon.png";
        if (fileExists(alt)) brandPath_ = alt;
        else {
            std::wstring dev = exeDir_ + L"\\..\\..\\windows\\resources\\BrandIcon.png";
            if (fileExists(dev)) brandPath_ = dev;
        }
    }

    measureCanvas_ = std::make_unique<Canvas>();

    if (!window_.create(inst)) return false;

    darkMode_ = window_.isDarkMode();
    mainView_.setBrandImagePath(brandPath_);
    settingsView_.setBrandImagePath(brandPath_);
    session_ = Session::create("");

    loadCredentialsNow();
    wireCallbacks();

    // 主线程任务投递器：通过 PostMessage 把任意 lambda 安全投递到主线程消息循环执行
    poster_ = [h = hwnd()](std::function<void()> fn) { postToMain(h, std::move(fn)); };
    MainThreadPoster poster = poster_;
    if (!offline_) http_ = std::make_unique<WinHttpClient>(poster_);

    // 热键初始化
    hotkeys_ = std::make_unique<HotKeyController>(window_.hwnd());
    HotKeyShortcut hkT = settings_.hotkey(HotKeyAction::toggleInput);
    HotKeyShortcut hkD = settings_.hotkey(HotKeyAction::translateSelection);
    HotKeyShortcut hkS = settings_.hotkey(HotKeyAction::translateScreenshot);
    hotkeys_->initialize(hkT, hkD, hkS);
    for (int i = 0; i < 3; ++i) {
        hotkeyConflict_[i] = !hotkeys_->isRegistered(static_cast<HotKeyAction>(i));
    }

    // 划词浮标（默认关闭；关闭时不装任何钩子）
    orb_ = std::make_unique<SelectionOrbController>(window_.hwnd(), poster);
    orb_->setEnabled(settings_.floatingOrbEnabled(), settings_);

    // 截图 OCR
    screenshot_ = std::make_unique<ScreenshotOcrController>(poster);

    addTrayIcon();
    refreshHotkeyStatusLabels();
    refreshUI(false);
    if (!trayAdded_) presentPanel(PlacementKind::centerTop, true);
    return true;
}

void AppController::postToMain(HWND h, std::function<void()> fn) {
    if (!h || !fn) return;
    auto* heapFn = new std::function<void()>(std::move(fn));
    if (!PostMessageW(h, kMsgRunMainTask, 0, reinterpret_cast<LPARAM>(heapFn))) {
        delete heapFn;
    }
}

void AppController::runMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (window_.preTranslate(msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void AppController::quitApp() {
    PostQuitMessage(0);
}

void AppController::wireCallbacks() {
    window_.onDrawOverlay = [this](Canvas& c, const Theme& theme, double nowSec) {
        float nowH = window_.heightPx() / window_.dpiScale();
        if (showingSettings_) {
            settingsView_.layout(c, settingsHeightDip_, nowSec);
            settingsView_.draw(c, theme, nowSec);
        } else {
            mainView_.setPanelMaxHeight(currentMaxPanelHeightDip());
            mainView_.layout(c, nowSec);
            mainView_.draw(c, theme, nowSec);
        }
        (void)nowH;
        syncChildLayoutNow();
    };

    window_.onSourceChanged = [this] { onSourceChanged(); };
    window_.onSourceFocus = [this] {
        mainView_.clearSelection();
        window_.requestImmediateDraw();
        if (compactExternal_) {
            compactExternal_ = false;
            refreshUI();
        }
    };
    window_.onSaveService = [this](int service) { saveServiceCredentials(service); };
    window_.tooltipAt = [this](float x, float y) {
        return showingSettings_ ? std::wstring{} : mainView_.tooltipAt(x, y);
    };
    window_.handAt = [this](float x, float y) {
        return !showingSettings_ && mainView_.handAt(x, y);
    };
    window_.onRequestClose = [this] { closePanel(); };
    window_.onCompositionChanged = [this] { onCompositionStateChanged(); };
    window_.onKeyDown = [this](uint32_t vk, bool ctrl, bool alt, bool shift) {
        return handleKeyDown(vk, ctrl, alt, shift);
    };
    window_.onMouse = [this](int type, float x, float y, int delta) {
        double now = motion::nowSeconds();
        if (type == 5) type = 1; // Win32 的双击消息代替第二次按下
        if (showingSettings_) settingsView_.onMouse(type, x, y, delta, now);
        else mainView_.onMouse(type, x, y, delta, now);
        window_.requestRepaint(type == 0 || type == 4 ? 0.0 : 0.32);
        // 纯悬停移动不改变输入框位置（onDrawOverlay 内已按布局同步子窗口），只在按下/抬起/滚轮等交互时主动同步
        if (type != 0 && type != 4) syncChildLayoutNow();
    };

    window_.onTimer = [this](UINT_PTR id) {
        if (id == kTimerTrayRetry) {
            addTrayIcon();
        } else if (id == kTimerInstantLookup) {
            KillTimer(hwnd(), kTimerInstantLookup);
            runInstantLookup();
        } else if (id == kTimerOcr) {
            // KillTimer 不移除已入队的 WM_TIMER，不能让上一轮计时器中止新截图。
            if (ocrDeadline_ && GetTickCount64() >= ocrDeadline_) {
                screenshot_->cancel();
                applyOcrOutcome(ScreenshotOcrController::Status::timeout);
            }
        } else if (id == kTimerFocusCheck) {
            if (!window_.isVisible() || window_.isClosingAnimation()) return;
            HWND fg = GetForegroundWindow();
            if (!fg) return;
            DWORD pid = 0;
            GetWindowThreadProcessId(fg, &pid);
            if (fg != passiveSource_ || pid == GetCurrentProcessId()) {
                // 即使置顶或识别中也不能继续占用其他窗口的 Esc。
                setPassiveSource(nullptr);
            }
            if (captureInProgress_ || suppressAutoClose_ || isPinned_ || pid == GetCurrentProcessId()) return;
            if (!passiveSource_) {
                closePanel();
            } else {
                // 未启用划词浮标时没有鼠标钩子，保留快捷键划词和截图的外部点击检查。
                bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
                if (down && !prevLeftDown_) {
                    POINT pt{};
                    GetCursorPos(&pt);
                    HWND hit = WindowFromPoint(pt);
                    DWORD hitPid = 0;
                    if (hit) GetWindowThreadProcessId(hit, &hitPid);
                    if (!hit || hitPid != GetCurrentProcessId()) closePanel();
                }
                prevLeftDown_ = down;
            }
        }
    };

    window_.onDragFinished = [this] {
        if (settings_.pinOnDrag() && !isPinned_) {
            isPinned_ = true;
            applyPinStyle();
            refreshUI(false);
        }
    };

    window_.onHotKey = [this](WPARAM wParam) { handleGlobalHotKey(wParam); };

    window_.onSystemThemeChanged = [this](bool isNowDark) {
        darkMode_ = isNowDark;
        updateTrayTooltip();
    };

    window_.onCloseAnimationDone = [this] {
        setPassiveSource(nullptr);
        stopFocusTimerIfNeeded();
        KillTimer(hwnd(), kTimerInstantLookup);
    };

    window_.onUnhandledMessage = [this](UINT msg, WPARAM wParam, LPARAM lParam) -> bool {
        if (msg == kMsgShowExisting) {
            if (!captureInProgress_) {
                invalidateSelection();
                if (showingSettings_) backToTranslate();
                presentPanel(PlacementKind::centerTop, true);
                if (GetForegroundWindow() != hwnd() && !window_.isClosingAnimation()) {
                    DWORD foregroundPid = 0;
                    GetWindowThreadProcessId(GetForegroundWindow(), &foregroundPid);
                    if (foregroundPid != GetCurrentProcessId()) setPassiveSource(GetForegroundWindow());
                }
            }
            return true;
        }
        if (taskbarCreated_ && msg == taskbarCreated_) {
            trayAdded_ = false;
            addTrayIcon();
            return true;
        }
        if (msg == WM_ACTIVATEAPP && !wParam && recordingAction_) {
            stopRecording(false);
            refreshUI(false);
        }
        if (msg == WM_ACTIVATEAPP && wParam && passiveSource_) {
            // 点击面板或原生输入框后立即恢复本地按键路由（包括输入法组字）。
            setPassiveSource(nullptr);
        }
        if (msg == kDandanMsgOutsideClick) {
            if (passiveSource_ && !captureInProgress_ && !isPinned_ && !suppressAutoClose_ && !window_.isClosingAnimation()) closePanel();
            return true;
        }
        if (msg == kDandanMsgOrbPrecheck) {
            if (captureInProgress_) return true;
            // 鼠标划词浮标预检已由 SelectionOrbController 内部处理（消息同时会传给它的 handleAppMessage）
            return orb_ ? orb_->handleAppMessage(msg, 0, lParam) : false;
        }
        if (msg == kMsgRunMainTask) {
            std::unique_ptr<std::function<void()>> fn(reinterpret_cast<std::function<void()>*>(lParam));
            if (fn && *fn) (*fn)();
            return true;
        }
        if (msg == kMsgTrayCallback) {
            onTrayCallback(lParam);
            return true;
        }
        if (orb_ && orb_->handleAppMessage(msg, 0, lParam)) return true;
        if (msg == kDandanMsgOrbClicked) {
            if (!captureInProgress_) requestSelection(true);
            return true;
        }
        return false;
    };

    // 主界面回调
    mainView_.callbacks.onHistoryPrev = [this] { moveHistory(false); };
    mainView_.callbacks.onHistoryNext = [this] { moveHistory(true); };
    mainView_.callbacks.onTogglePin = [this] { togglePin(false); };
    mainView_.callbacks.onTriggerOcr = [this] { triggerScreenshotOcr(); };
    mainView_.callbacks.onOpenSettings = [this] { showSettings(0); };
    mainView_.callbacks.onOpenShortcutSettings = [this] { showSettings(0); };
    mainView_.callbacks.onQuit = [this] { quitApp(); };
    mainView_.callbacks.onFlipDirection = [this] { flipDirection(); };
    mainView_.callbacks.onMergeLines = [this] { mergeSourceLines(); };
    mainView_.callbacks.onClearSource = [this] { clearSource(); };
    mainView_.callbacks.onPrimaryTranslate = [this] { translatePrimary(); };
    mainView_.callbacks.onQwenTranslate = [this] { translateQwen(); };
    mainView_.callbacks.onStatusAction = [this] { handleStatusAction(); };

    mainView_.callbacks.onCopy = [this](const std::wstring& text) {
        bool ok = writeClipboardText(text);
        window_.requestRepaint(1.6);
        return ok;
    };
    // Settings 回调
    settingsView_.callbacks.onBack = [this] { backToTranslate(); };
    settingsView_.callbacks.onSelectTab = [this](size_t tab) { selectSettingsTab(tab); };
    settingsView_.callbacks.onRecorderClick = [this](HotKeyAction a) {
        if (recordingAction_ == a) {
            stopRecording(false);
            refreshUI(false);
        } else beginRecording(a);
    };
    settingsView_.callbacks.onRestoreDefaults = [this] {
        stopRecording(false);
        finishHotkeyChange(hotkeys_->restoreDefaults(), L"默认快捷键已被占用，保留原键");
    };
    settingsView_.callbacks.onAddAppClick = [this] { showAddExcludedMenu(); };
    settingsView_.callbacks.onRemoveExcluded = [this](std::string id) {
        reportSave(settings_.removeExcluded(id));
        orb_->refreshExclusions(settings_);
        refreshUI(false);
    };
    settingsView_.callbacks.onToggleFloatingOrb = [this](bool on) {
        reportSave(settings_.setFloatingOrbEnabled(on));
        orb_->setEnabled(settings_.floatingOrbEnabled(), settings_);
        refreshUI(false);
    };
    settingsView_.callbacks.onToggleLaunch = [this](bool on) {
        std::wstring err;
        if (!loginItem_.setEnabled(on, err)) {
            settingsView_.model.loginError = err;
        } else {
            settingsView_.model.loginError.clear();
        }
        syncSettingsModelFromState();
        refreshUI(false);
    };
    settingsView_.callbacks.onTogglePinOnDrag = [this](bool on) {
        reportSave(settings_.setPinOnDrag(on));
        refreshUI(false);
    };
    settingsView_.callbacks.onToggleInstantDict = [this](bool on) {
        reportSave(settings_.setInstantDict(on));
        if (settings_.instantDict()) scheduleInstantLookup(); else KillTimer(hwnd(), kTimerInstantLookup);
        refreshUI(false);
    };

    settingsView_.callbacks.onCredRetryLoad = [this] {
        settingsView_.model.credsLoading = true;
        settingsView_.model.credsLoadMessage = L"正在读取本机凭据…";
        settingsView_.model.credsLoadIsError = false;
        refreshUI(false);
        loadCredentialsNow();
        refreshUI(false);
    };
    settingsView_.callbacks.onCredSave = [this](int s) { saveServiceCredentials(s); };
    settingsView_.callbacks.onCredRequestRemoval = [this](int s) { credRequestRemoval(s); };
    settingsView_.callbacks.onCredConfirmRemoval = [this](int s) { credConfirmRemoval(s); };
    settingsView_.callbacks.onCredCancelRemoval = [this](int s) { credCancelRemoval(s); };
}

// ---------------- 浮窗定位、显示与 Pin ----------------

float AppController::currentMaxPanelHeightDip() const {
    HMONITOR mon = MonitorFromWindow(hwnd(), MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(MONITORINFO)};
    if (!GetMonitorInfoW(mon, &mi)) return 720.0f;
    float workHDip = static_cast<float>(mi.rcWork.bottom - mi.rcWork.top) / window_.dpiScale();
    return std::floor(workHDip * 0.78f);
}

void AppController::presentPanel(PlacementKind kind, bool activateAndFocus, const RECT* restore) {
    const bool alreadyVisible = window_.isVisible() && !window_.isClosingAnimation();
    RECT current{};
    if (isPinned_ && !restore) {
        if (alreadyVisible) {
            GetWindowRect(hwnd(), &current);
            restore = &current;
        } else if (hadWindowBeforeCapture_) {
            restore = &rectBeforeCapture_;
        }
    }
    setPassiveSource(activateAndFocus ? nullptr : GetForegroundWindow());
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR mon = restore ? MonitorFromRect(restore, MONITOR_DEFAULTTONEAREST)
                           : MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(MONITORINFO)};
    if (!GetMonitorInfoW(mon, &mi)) return;
    RECT work = mi.rcWork;
    UINT dpi = 96, dpiY = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dpiY))) dpi = GetDpiForWindow(hwnd());
    const float scale = dpi / 96.0f;
    const float widthDip = 420.0f;
    const float maxHeightDip = std::floor((work.bottom - work.top) / scale * 0.78f);
    mainView_.setPanelMaxHeight(maxHeightDip);
    float targetDip = settingsHeightDip_;
    if (!showingSettings_) {
        if (!ocrDeadline_) mainView_.model.sourceText = window_.sourceTextWide();
        targetDip = mainView_.layout(*measureCanvas_, motion::nowSeconds());
    }
    targetDip = std::min(std::ceil(targetDip), maxHeightDip);
    int widthPx = static_cast<int>(std::round(widthDip * scale));
    int heightPx = static_cast<int>(std::round(targetDip * scale));


    int xPx = 0, yPx = 0;
    float screenMarginDip = 8.0f;
    int marginPx = static_cast<int>(std::round(screenMarginDip * scale));

    if (restore) {
        xPx = restore->left;
        yPx = restore->top;
    } else if (kind == PlacementKind::trayBelow) {
        // 托盘图标精确矩形（Shell_NotifyIconGetRect），Windows 任务栏在底部时浮窗弹在图标上方留 6 DIP
        NOTIFYICONIDENTIFIER nii{sizeof(NOTIFYICONIDENTIFIER)};
        nii.hWnd = trayData_.hWnd;
        nii.uID = trayData_.uID;
        RECT iconRect{};
        bool gotRect = (Shell_NotifyIconGetRect(&nii, &iconRect) == S_OK);
        if (!gotRect) iconRect = RECT{cursor.x - 10, cursor.y - 20, cursor.x + 10, cursor.y + 2};

        int gapPx = static_cast<int>(std::round(6.0 * scale));
        xPx = static_cast<int>((iconRect.left + iconRect.right) / 2 - widthPx / 2);
        // 判断托盘图标在屏幕上半部还是下半部决定向上还是向下弹
        int monitorMidY = (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2;
        if ((iconRect.top + iconRect.bottom) / 2 < monitorMidY) {
            yPx = iconRect.bottom + gapPx; // 任务栏在顶部：弹在下方
        } else {
            yPx = iconRect.top - gapPx - heightPx; // 任务栏在底部：弹在上方
        }
    } else if (kind == PlacementKind::centerTop) {
        float topOffsetDip = std::max(48.0f, std::floor((static_cast<float>(work.bottom - work.top) / scale) * 0.18f));
        xPx = static_cast<int>((static_cast<double>(work.left + work.right) / 2.0) - widthPx / 2.0);
        // Mac topY = maxY - topOffset（Mac y 向上 maxY 为屏幕顶），映射到 Windows 顶边 = work.top + topOffset：
        yPx = static_cast<int>(work.top + topOffsetDip * scale);
    } else { // nearPoint：光标右下 12 DIP 就近弹出，靠边翻转
        int gap = static_cast<int>(std::round(12.0 * scale));
        xPx = cursor.x + gap;
        if (xPx + widthPx > work.right - marginPx) xPx = cursor.x - widthPx - gap;
        yPx = cursor.y + gap;
        if (yPx + heightPx > work.bottom - marginPx) {
            int flippedTop = cursor.y - gap - heightPx; // 翻到光标上方（顶边）
            if (flippedTop >= work.top + marginPx) yPx = flippedTop;
        }
    }

    // 钳制到当前显示器工作区内（至少保留边距）
    int minX = static_cast<int>(work.left) + marginPx;
    int maxX = std::max(minX, static_cast<int>(work.right) - widthPx - marginPx);
    xPx = std::min(std::max(xPx, minX), maxX);
    int minY = static_cast<int>(work.top) + marginPx;
    int maxY = std::max(minY, static_cast<int>(work.bottom) - heightPx - marginPx);
    yPx = std::min(std::max(yPx, minY), maxY);

    if (alreadyVisible) {
        // 窗口已显示时不重播进场动画，只按规则移动位置与高度
        translationHeightDip_ = targetDip;
        window_.applyRectPx(xPx, yPx, widthPx, heightPx, false);
        window_.syncVisualToFinal();
        if (activateAndFocus) {
            SetForegroundWindow(hwnd());
            window_.focusSource(true);
        }
    } else {
        translationHeightDip_ = targetDip;
        window_.present(kind, xPx, yPx, widthPx, heightPx, activateAndFocus);
    }

    startFocusTimerIfNeeded();
    refreshUI(false);
}

void AppController::closePanel() {
    invalidateSelection();
    if (recordingAction_) stopRecording(false);
    releasePassiveEscape(); // 不等退场动画结束，下一次 Esc 已属于来源应用
    if (captureInProgress_) {
        abandonCapture();
        refreshUI(false);
    }
    KillTimer(hwnd(), kTimerInstantLookup);
    window_.closeAnimated(false);
    stopFocusTimerIfNeeded();
}

void AppController::togglePin(bool /*fromShortcut*/) {
    isPinned_ = !isPinned_;
    applyPinStyle();
    refreshUI(false);
    // 切换置顶后 pop 动效由 IconButton active 自动播放
    window_.requestRepaint(0.3);
}

void CALLBACK AppController::foregroundChanged(HWINEVENTHOOK hook, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    // OUTOFCONTEXT 在安装线程派发。以当前前台为准，忽略已过期的窗口切换事件。
    auto* self = passiveOwner_;
    if (self && self->foregroundHook_ == hook && GetForegroundWindow() != self->passiveSource_)
        self->releasePassiveEscape();
}

void AppController::releasePassiveEscape() {
    if (passiveEscapeRegistered_) {
        UnregisterHotKey(hwnd(), kPassiveEscapeId);
        passiveEscapeRegistered_ = false;
    }
    if (foregroundHook_) {
        passiveOwner_ = nullptr;
        UnhookWinEvent(foregroundHook_);
        foregroundHook_ = nullptr;
    }
}

void AppController::setPassiveSource(HWND source) {
    if (source && GetWindowThreadProcessId(source, nullptr) == GetCurrentThreadId()) source = nullptr;
    if (!source && !passiveSource_) return;
    passiveSource_ = source;
    // 非激活展示时 WM_KEYDOWN 仍发往来源应用；仅在此期间接管无修饰键的 Esc。
    if (!source) {
        releasePassiveEscape();
    } else if (!passiveEscapeRegistered_) {
        foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                          nullptr, foregroundChanged, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (foregroundHook_) {
            passiveOwner_ = this;
            passiveEscapeRegistered_ = RegisterHotKey(hwnd(), kPassiveEscapeId, MOD_NOREPEAT, VK_ESCAPE) != FALSE;
            if (!passiveEscapeRegistered_) releasePassiveEscape();
        }
    }
    prevLeftDown_ = source && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    // SW_SHOWNOACTIVATE 保留原来的层级，浏览器最大化时会完全挡住浮窗。
    // 每次取词都重新抬高；进入面板或收起后只保留用户选择的置顶状态。
    applyPinStyle();
}

void AppController::applyPinStyle() {
    if (!hwnd()) return;
    SetWindowPos(hwnd(), (isPinned_ || passiveSource_) ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void AppController::updatePanelHeightAnimated(float preferredDip, bool animate) {
    if (!window_.isVisible() || window_.isClosingAnimation()) return;
    float maxDip = currentMaxPanelHeightDip();
    float hDip = std::min(std::ceil(preferredDip), maxDip);
    RECT wr{};
    GetWindowRect(hwnd(), &wr);
    int hPx = static_cast<int>(std::round(hDip * window_.dpiScale()));
    int wPx = static_cast<int>(std::round(420.0f * window_.dpiScale()));
    if (std::abs((wr.bottom - wr.top) - hPx) > 1) {
        MONITORINFO mi{sizeof(MONITORINFO)};
        int y = wr.top;
        if (GetMonitorInfoW(MonitorFromWindow(hwnd(), MONITOR_DEFAULTTONEAREST), &mi)) {
            y = std::clamp(y, static_cast<int>(mi.rcWork.top),
                           std::max<int>(mi.rcWork.top, mi.rcWork.bottom - hPx));
        }
        window_.applyRectPx(wr.left, y, wPx, hPx, animate);
    }
}

void AppController::startFocusTimerIfNeeded() {
    if (hwnd()) SetTimer(hwnd(), kTimerFocusCheck, 200, nullptr);
}

void AppController::stopFocusTimerIfNeeded() {
    if (hwnd()) KillTimer(hwnd(), kTimerFocusCheck);
}

void AppController::toggleTrayPanel() {
    invalidateSelection();
    if (window_.isVisible() && !window_.isClosingAnimation()) {
        if (isPinned_) {
            window_.focusSource(true);
            SetForegroundWindow(hwnd());
        } else {
            closePanel();
        }
    } else {
        if (showingSettings_) backToTranslate();
        presentPanel(PlacementKind::trayBelow, true);
    }
}

void AppController::toggleHotkeyPanel() {
    invalidateSelection();
    if (window_.isVisible() && !window_.isClosingAnimation()) {
        if (passiveSource_ && GetForegroundWindow() != hwnd()) {
            // 窗口以非激活方式弹出时，按唤起热键应先把焦点切进面板，而不是直接关掉
            SetForegroundWindow(hwnd());
            setPassiveSource(nullptr);
            if (!showingSettings_) window_.focusSource(true);
        } else if (isPinned_) {
            window_.focusSource(true);
            SetForegroundWindow(hwnd());
        } else {
            closePanel();
        }
    } else {
        if (showingSettings_) backToTranslate();
        presentPanel(PlacementKind::centerTop, true);
    }
}

// ---------------- 设置页切换 ----------------

void AppController::showSettings(size_t tab) {
    invalidateSelection();
    // 保存原文选区
    window_.getSourceSelection(session_.selStart, session_.selLen);
    KillTimer(hwnd(), kTimerInstantLookup);
    if (isComposing_) return;

    loadCredentialsNow();
    showingSettings_ = true;
    window_.setSettingsMode(true);
    settingsView_.setTab(tab, false, motion::nowSeconds());
    syncSettingsModelFromState();
    refreshUI(false);

    // 更新到设置高度 460（带动画 180ms），页面切换由窗口内容切换完成
    float maxDip = currentMaxPanelHeightDip();
    settingsHeightDip_ = std::min(460.0f, maxDip);
    updatePanelHeightAnimated(settingsHeightDip_, window_.isVisible());
    window_.requestImmediateDraw();
    syncChildLayoutNow();

    // 聚焦首个输入控件：服务页聚焦首个密钥框，其他页聚焦返回/主按钮
    if (tab == 2 && settingsView_.model.credsReady) {
        window_.focusKeyField(0);
    } else {
        SetForegroundWindow(hwnd());
        SetFocus(hwnd());
    }
}

void AppController::leaveSettings() {
    if (!showingSettings_) return;
    stopRecording(false);
    showingSettings_ = false;
    window_.setSettingsMode(false);
}

void AppController::backToTranslate() {
    if (!showingSettings_) return;
    leaveSettings();
    // 恢复原文与光标位置
    window_.setSourceText(utf8ToWide(session_.source), session_.selStart, session_.selLen);
    refreshUI(false);
    updatePanelHeightAnimated(translationHeightDip_, window_.isVisible());
    window_.requestImmediateDraw();
    syncChildLayoutNow();
    window_.focusSource(false);
    window_.setSourceSelection(session_.selStart, session_.selLen);
}

void AppController::selectSettingsTab(size_t /*tab*/) {
    // 离开触发页或切换 tab 时若正在录制，结束旧录制
    stopRecording(false);
    refreshUI(false);
}

void AppController::syncSettingsModelFromState() {
    auto& m = settingsView_.model;
    for (int i = 0; i < 3; ++i) {
        auto action = static_cast<HotKeyAction>(i);
        m.hotkeys[i] = hotkeys_ ? hotkeys_->current(action) : settings_.hotkey(action);
    }
    m.recordingAction = recordingAction_;
    m.floatingOrbOn = settings_.floatingOrbEnabled();
    m.excludedApps = settings_.excludedApps();
    m.launchAtLogin = loginItem_.isEnabled();
    m.pinOnDrag = settings_.pinOnDrag();
    m.instantDict = settings_.instantDict();
    m.credsReady = credentialsReady_;
    m.offline = offline_;
    m.credsSaving = credsSaving_;
    m.savedCreds = credentials_;
    m.confirmRemoveMachine = confirmRemoveMachine_;
    m.confirmRemoveAi = confirmRemoveAi_;
    m.machineMsg = machineMsg_;
    m.aiMsg = aiMsg_;
    m.machineMsgError = machineMsgErr_;
    m.aiMsgError = aiMsgErr_;
    if (!credentialsReady_) {
        m.credsLoadMessage = credLoadError_.empty() ? L"正在读取本机凭据…" : credLoadError_;
        m.credsLoadIsError = !offline_ && !credLoadError_.empty();
    } else {
        m.credsLoadMessage = L"";
        m.credsLoadIsError = false;
    }
    refreshHotkeyStatusLabels();
}

void AppController::syncChildLayoutNow() {
    if (showingSettings_) {
        window_.syncChildLayout(settingsView_.childLayout(true));
    } else {
        window_.syncChildLayout(mainView_.childLayout());
    }
}

// ---------------- 主界面刷新 ----------------

void AppController::refreshUI(bool animateHeight) {
    window_.setDarkMode(darkMode_);
    window_.setContinuousRepaint(showingSettings_ ? recordingAction_.has_value() : (activeService_ != 0 || ocrDeadline_ != 0));

    if (!showingSettings_) {
        // 若 RichEdit 实际文本与 session 不一致（非组字态才强制同步），先同步文本
        if (!window_.isSourceComposing() && !isComposing_) {
            std::string curUtf8 = window_.sourceTextUtf8();
            // RichEdit 把换行存为 \r\n，session 内部统一 \n
            std::string normalizedCur = curUtf8;
            replaceAll(normalizedCur, "\r\n", "\n");
            if (normalizedCur != session_.source) {
                window_.setSourceText(utf8ToWide(session_.source), session_.selStart, session_.selLen);
            }
        }

        MainViewModel& m = mainView_.model;
        bool isRecognizing = ocrDeadline_ != 0;
        m.isRecognizing = isRecognizing;
        m.compactExternal = compactExternal_ && !isRecognizing;
        m.sourcePlaceholder = isRecognizing ? L"正在识别截图文字…" : L"输入原文";
        m.primaryPlaceholder = isRecognizing ? L"" : L"↩ 翻译";
        m.sourceText = isRecognizing ? L"" : utf8ToWide(session_.source);

        // 只在发布版本变化时复制长译文，输入、悬停和状态更新复用同一份内容。
        auto publish = [isRecognizing](std::optional<Output>& dest, const std::optional<Output>& source) {
            if (isRecognizing || !source) dest.reset();
            else if (!dest || dest->publication != source->publication) dest = source;
        };
        publish(m.primary, session_.primary);
        publish(m.ai, session_.ai);
        m.primaryCurrent = !isPrimaryStale();
        m.aiCurrent = (session_.ai && session_.ai->version == session_.version);
        m.aiVisible = !isRecognizing && (session_.ai.has_value() || activeService_ == 2);

        m.directionTitle = session_.target == TargetLanguage::english ? L"中 → 英" : L"英 → 中";
        m.directionLocked = session_.locked;

        m.isWorking = (activeService_ != 0) || isRecognizing;
        m.pendingConfirmation = !offline_ && !isRecognizing && awaitingConfirmation() && (confirmAi_ || !canCopyPrimary());
        m.confirmAi = confirmAi_;
        m.pinned = isPinned_;
        m.canGoBackHistory = !isRecognizing && history_.canGoBack();
        m.canGoForwardHistory = !isRecognizing && history_.canGoForward();
        m.shortcutHint = hotkeyConflict_[0] || hotkeyConflict_[1] || hotkeyConflict_[2]
                             ? L"快捷键冲突"
                             : hotkeys_->current(HotKeyAction::toggleInput).displayName();
        m.screenshotShortcutHint = hotkeys_->current(HotKeyAction::translateScreenshot).displayName();
        m.shortcutConflict = (hotkeyConflict_[0] || hotkeyConflict_[1] || hotkeyConflict_[2]);

        bool pending = m.pendingConfirmation;
        if (m.isWorking) {
            m.statusText = isRecognizing ? L"识别中…" : (activeService_ == 2 ? L"AI 翻译中…" : L"翻译中…");
            m.statusColorKind = 0;
            m.statusActionTitle = L"取消";
            m.statusActionVisible = true;
        } else if (readingSelection_) {
            m.statusText = L"正在读取选区…";
            m.statusColorKind = 0;
            m.statusActionTitle.clear();
            m.statusActionVisible = false;
        } else if (pending) {
            m.statusText = statusMessage_;
            m.statusColorKind = 2;
            m.statusActionTitle.clear();
            m.statusActionVisible = false;
        } else if (!statusMessage_.empty()) {
            m.statusText = statusMessage_;
            m.statusColorKind = (recovery_ == RecoveryKind::None) ? 1 : 2; // 无 recovery 用 error 红，有 recovery 用 warning 黄
            if (recovery_ == RecoveryKind::MachineOnly) {
                m.statusActionTitle = L"继续机翻";
                m.statusActionVisible = true;
            } else if (recovery_ == RecoveryKind::OpenServices) {
                m.statusActionTitle = L"去配置";
                m.statusActionVisible = true;
            } else {
                m.statusActionTitle.clear();
                m.statusActionVisible = false;
            }
        } else if (isPrimaryStale() && !isRecognizing) {
            m.statusText = L"按 ↩ 更新"; // 源码硬编码文案原样保留
            m.statusColorKind = 0;
            m.statusActionTitle.clear();
            m.statusActionVisible = false;
        } else {
            m.statusText.clear();
            m.statusColorKind = 0;
            m.statusActionTitle.clear();
            m.statusActionVisible = false;
        }

        m.detailBannerIsWarning = pending;
        m.detailBanner = isRecognizing ? L"" : detailedError_;
        if (pending) {
            if (!m.detailBanner.empty()) m.detailBanner += L"\n";
            m.detailBanner += confirmAi_ ? L"本次文字将发送至阿里云 Qwen。" : L"仅文字发送至阿里云，截图留在本机。";
            m.detailBanner += L"确认后，后续划词和截图将自动翻译。";
        }
        if (passiveSource_ && !passiveEscapeRegistered_) m.shortcutHint = L"Esc 不可用，点击窗口后可按 Esc";

        mainView_.setPanelMaxHeight(currentMaxPanelHeightDip());
        float prefH = mainView_.layout(*measureCanvas_, motion::nowSeconds());
        translationHeightDip_ = prefH;
        if (window_.isVisible() && !window_.isClosingAnimation()) {
            updatePanelHeightAnimated(prefH, animateHeight);
        }
        // 给新内容 reveal / pop / 结果动画足够重绘时间
        window_.requestRepaint(0.4);
        window_.requestImmediateDraw();
        syncChildLayoutNow();
    } else {
        syncSettingsModelFromState();
        settingsView_.layout(*measureCanvas_, settingsHeightDip_, motion::nowSeconds());
        if (window_.isVisible() && !window_.isClosingAnimation()) {
            updatePanelHeightAnimated(settingsHeightDip_, animateHeight);
        }
        window_.requestRepaint(0.4);
        window_.requestImmediateDraw();
        syncChildLayoutNow();
    }
}

// ---------------- 输入、防抖与翻译路由 ----------------

void AppController::onSourceChanged() {
    if (isComposing_ || window_.isSourceComposing()) {
        cancelPendingWork();
        return; // 组字期间不查词、不提交；组字结束由 onCompositionStateChanged 排防抖
    }
    // 注意：refreshUI 内部程序性 setSourceText 也会触发 EN_CHANGE，通过比较文本避免自触发循环
    std::string textUtf8 = window_.sourceTextUtf8();
    replaceAll(textUtf8, "\r\n", "\n");
    if (textUtf8 == session_.source) {
        window_.getSourceSelection(session_.selStart, session_.selLen);
        lastObservedSelLen_ = session_.selLen;
        lastObservedSourceUtf16Len_ = session_.source.size();
        return;
    }

    size_t curSelStart = 0, curSelLen = 0;
    window_.getSourceSelection(curSelStart, curSelLen);

    cancelPendingWork();
    history_.beginEditing();
    statusMessage_.clear();
    detailedError_.clear();
    recovery_ = RecoveryKind::None;

    // 全选替换外部文本视为手动输入：解除首次外部确认标记
    compactExternal_ = false;
    bool wasFullSelect = (lastObservedSelLen_ > 0 &&
                          lastObservedSourceUtf16Len_ > 0 &&
                          lastObservedSelLen_ >= utf16Length(session_.source));
    bool externalConfirmBefore = session_.needsExternalConfirmation;
    session_ = Session::create(textUtf8, std::nullopt, &session_);
    session_.selStart = curSelStart;
    session_.selLen = curSelLen;
    if (wasFullSelect && externalConfirmBefore) {
        session_.needsExternalConfirmation = false;
    }

    lastObservedSelLen_ = curSelLen;
    lastObservedSourceUtf16Len_ = utf16Length(textUtf8);

    scheduleInstantLookup();
    refreshUI();
}

void AppController::onCompositionStateChanged() {
    isComposing_ = window_.isSourceComposing();
    if (isComposing_) {
        cancelPendingWork();
    } else {
        // 组字上屏：把提交后的最新文本纳入 session，并启动本地防抖
        std::string textUtf8 = window_.sourceTextUtf8();
        replaceAll(textUtf8, "\r\n", "\n");
        if (textUtf8 != session_.source) {
            size_t s = 0, l = 0;
            window_.getSourceSelection(s, l);
            session_ = Session::create(textUtf8, std::nullopt, &session_);
            session_.selStart = s;
            session_.selLen = l;
            history_.beginEditing();
        }
        scheduleInstantLookup();
        refreshUI();
    }
}

void AppController::scheduleInstantLookup() {
    KillTimer(hwnd(), kTimerInstantLookup);
    if (awaitingConfirmation() || !settings_.instantDict() || isComposing_ || window_.isSourceComposing()) return;
    std::string term = trim(session_.source);
    if (session_.target != TargetLanguage::chinese || term.size() < 2 || !isCandidate(session_.source)) return;
    SetTimer(hwnd(), kTimerInstantLookup, 180, nullptr);
}

void AppController::runInstantLookup() {
    if (!settings_.instantDict() || isComposing_ || window_.isSourceComposing() || activeService_ != 0) return;
    std::string term = trim(session_.source);
    if (term.size() < 2 || !isCandidate(session_.source)) return;

    uint64_t expectedVersion = session_.version;
    LookupResult r = dictionary_.query(term, dbPath_);
    if (session_.version != expectedVersion || !settings_.instantDict() || activeService_ != 0) return;

    if (r.status == LookupResult::Status::definition) {
        session_.publish(r.text, OutputSource::dictionary);
        statusMessage_.clear();
        recovery_ = RecoveryKind::None;
        detailedError_.clear();
        refreshUI(); // 即时查词不入历史栈
    } else if (r.status == LookupResult::Status::unavailable) {
        statusMessage_ = L"词库不可用";
        recovery_ = RecoveryKind::MachineOnly;
        recoveryVersion_ = expectedVersion;
        refreshUI();
    }
}

void AppController::cancelPendingWork() {
    KillTimer(hwnd(), kTimerInstantLookup);
    invalidateSelection();
    confirmAi_ = false;
    activeRequest_.reset(); // shared_ptr 释放触发 WinHttpRequest 取消
    ++activeRequestToken_;
    activeService_ = 0;
}

void AppController::cancelTranslation() {
    if (captureInProgress_) {
        screenshot_->cancel();
        applyOcrOutcome(ScreenshotOcrController::Status::cancelled);
        return;
    }
    cancelPendingWork();
    refreshUI();
}

void AppController::translateMachineOnly() {
    if (recovery_ != RecoveryKind::MachineOnly || recoveryVersion_ != session_.version) return;
    translateService(1, false); // 跳过词库只走机翻
}

void AppController::translateService(int service, bool lookupFirst) {
    if (captureInProgress_ || isComposing_ || window_.isSourceComposing()) return;
    std::string term = trim(session_.source);
    if (term.empty()) return;
    if (activeService_ == service) return; // 同一服务进行中不重复发送
    if (service == 2 && awaitingConfirmation() && !offline_) {
        if (canCopyPrimary()) {
            confirmAi_ = true;
            statusMessage_.clear();
            detailedError_.clear();
            refreshUI();
        }
        return;
    }

    cancelPendingWork();
    uint64_t expectedVersion = session_.version;
    std::string text = session_.source;
    TargetLanguage target = session_.target;
    bool shouldLookup = lookupFirst && service == 1 && target == TargetLanguage::chinese && isCandidate(text);

    statusMessage_.clear();
    detailedError_.clear();
    recovery_ = RecoveryKind::None;

    // 1. 本地词典优先查询
    if (shouldLookup) {
        LookupResult lr = dictionary_.query(term, dbPath_);
        if (session_.version != expectedVersion) return; // 极短窗口内被用户改动
        if (lr.status == LookupResult::Status::definition) {
            session_.publish(lr.text, OutputSource::dictionary);
            history_.record(session_);
            refreshUI();
            return;
        }
        if (lr.status == LookupResult::Status::unavailable) {
            statusMessage_ = L"词库不可用";
            recovery_ = RecoveryKind::MachineOnly;
            recoveryVersion_ = expectedVersion;
            refreshUI();
            return;
        }
        // notFound：继续走阿里云机翻
    }

    // 离线查词无需授权；只有需要离开本机的文字才进入确认流程。
    if (offline_) {
        statusMessage_ = L"离线模式，未联网翻译";
        refreshUI();
        return;
    }
    if (awaitingConfirmation()) {
        refreshUI();
        return;
    }
    // 2. 凭据校验
    bool hasCreds = (service == 1)
        ? (!trim(credentials_.alibabaAccessKeyID).empty() && !trim(credentials_.alibabaAccessKeySecret).empty())
        : !trim(credentials_.qwenAPIKey).empty();
    if (!credentialsReady_ || !hasCreds) {
        statusMessage_ = (service == 1) ? L"机翻未配置" : L"AI 未配置";
        recovery_ = RecoveryKind::OpenServices;
        refreshUI();
        return;
    }

    HttpRequestSpec spec;
    try {
        if (service == 1) {
            spec = buildAlibabaRequest(text, target, credentials_.alibabaAccessKeyID, credentials_.alibabaAccessKeySecret);
        } else {
            spec = buildQwenRequest(text, target, credentials_.qwenAPIKey);
        }
    } catch (const TranslationException& e) {
        std::string desc = e.fullMessage();
        statusMessage_ = utf8ToWide(utf16Length(desc) > 16 ? std::string("请求失败") : desc);
        detailedError_ = utf16Length(desc) > 16 ? utf8ToWide(desc) : L"";
        refreshUI();
        return;
    }

    activeService_ = service;
    uint64_t reqToken = ++activeRequestToken_;

    Credentials credSnap = credentials_;
    std::vector<std::string> privateValues = {text};
    if (service == 1) {
        privateValues.push_back(credSnap.alibabaAccessKeyID);
        privateValues.push_back(credSnap.alibabaAccessKeySecret);
        for (const auto& kv : spec.headers) {
            if (kv.first == "Authorization") privateValues.push_back(kv.second);
        }
    } else {
        privateValues.push_back(credSnap.qwenAPIKey);
        privateValues.push_back("Bearer " + credSnap.qwenAPIKey);
    }
    refreshUI();

    int svcCopy = service;
    auto handle = http_->send(spec, [this, expectedVersion, reqToken, svcCopy, privateValues](int httpStatus, const std::string& body, bool cancelled, bool timedOut, bool networkError) mutable {
        // 版本或请求令牌不匹配直接丢弃晚到回调
        if (reqToken != activeRequestToken_ || session_.version != expectedVersion) return;
        activeRequest_.reset(); // 释放当前已完成句柄（cancel 对已发回调 CAS 无效不重复投递）
        activeService_ = 0;

        std::string serviceName = serviceNameFor(svcCopy);
        try {
            if (cancelled) {
                // 用户主动取消：不报错保持现有界面
                refreshUI();
                return;
            }
            if (timedOut) {
                throw TranslationException(serviceName, 0, "", "请求超时，请手动重试");
            }
            if (networkError) {
                throw TranslationException(serviceName, 0, "", "网络请求失败，请检查网络连接后手动重试");
            }
            TranslationResult res = (svcCopy == 1)
                ? parseAlibabaResponse(httpStatus, body, privateValues)
                : parseQwenResponse(httpStatus, body, privateValues);
            session_.publish(res.text, svcCopy == 1 ? OutputSource::machine : OutputSource::ai);
            history_.record(session_);
        } catch (const TranslationException& e) {
            std::string desc = e.fullMessage();
            std::string shortMsg = (utf16Length(desc) > 16) ? "请求失败" : desc;
            statusMessage_ = utf8ToWide(shortMsg);
            detailedError_ = (utf16Length(desc) > 16) ? utf8ToWide(desc) : L"";
        } catch (...) {
            statusMessage_ = L"请求失败";
            detailedError_ = L"服务请求失败，请检查账户状态或稍后手动重试";
        }
        refreshUI();
    });
    activeRequest_ = std::move(handle);
}

// ---------------- 工具栏动作与历史 ----------------

void AppController::flipDirection() {
    if (trim(session_.source).empty() || isComposing_) return;
    cancelPendingWork();
    history_.beginEditing();
    TargetLanguage nextTarget = session_.target == TargetLanguage::english ? TargetLanguage::chinese : TargetLanguage::english;
    session_ = Session::create(session_.source, nextTarget, &session_);
    window_.getSourceSelection(session_.selStart, session_.selLen);
    statusMessage_.clear();
    recovery_ = RecoveryKind::None;
    translatePrimary();
}

void AppController::mergeSourceLines() {
    std::string cur = window_.sourceTextUtf8();
    replaceAll(cur, "\r\n", "\n");
    std::string merged = TextNormalizer::mergeLines(cur);
    if (merged == cur) return;
    // 标记为非手动全选替换（合行保留外部确认状态）
    window_.setSourceText(utf8ToWide(merged), utf16Length(merged), 0);
    cancelPendingWork();
    history_.beginEditing();
    session_ = Session::create(merged, session_.locked ? std::optional<TargetLanguage>(session_.target) : std::nullopt, &session_);
    session_.selStart = utf16Length(merged);
    session_.selLen = 0;
    statusMessage_.clear();
    recovery_ = RecoveryKind::None;
    translatePrimary();
}

void AppController::clearSource() {
    compactExternal_ = false;
    cancelPendingWork();
    history_.beginEditing();
    session_ = Session::create("");
    session_.needsExternalConfirmation = false;
    statusMessage_.clear();
    detailedError_.clear();
    recovery_ = RecoveryKind::None;
    window_.setSourceText(L"", 0, 0);
    lastObservedSelLen_ = 0;
    lastObservedSourceUtf16Len_ = 0;
    refreshUI();
    window_.focusSource(false);
}

void AppController::moveHistory(bool forward) {
    window_.getSourceSelection(session_.selStart, session_.selLen);
    auto target = history_.move(forward, session_);
    if (!target.has_value()) return;
    cancelPendingWork();
    session_ = *target;
    compactExternal_ = false;
    statusMessage_.clear();
    detailedError_.clear();
    recovery_ = RecoveryKind::None;
    window_.setSourceText(utf8ToWide(session_.source), session_.selStart, session_.selLen);
    // 浏览历史时显示横向 ±8 DIP reveal
    mainView_.model.historySlideDX = forward ? 8.0f : -8.0f;
    window_.focusSource(false);
    window_.setSourceSelection(session_.selStart, session_.selLen);
    refreshUI();
    window_.requestRepaint(0.25);
    mainView_.model.historySlideDX = 0.0f;
}

void AppController::handleStatusAction() {
    if (activeService_ != 0 || captureInProgress_) {
        cancelTranslation();
        return;
    }
    if (mainView_.model.pendingConfirmation) {
        if (isComposing_ || window_.isSourceComposing() || trim(session_.source).empty()) return;
        if (!settings_.setPrivacyNoticeShown(true)) {
            statusMessage_ = L"设置保存失败，未发送";
            detailedError_ = L"请检查设置目录是否可写，确认后再试。";
            refreshUI(false);
            return;
        }
        session_.needsExternalConfirmation = false;
        translateService(confirmAi_ ? 2 : 1, false);
        return;
    }
    switch (recovery_) {
    case RecoveryKind::MachineOnly:
        translateMachineOnly();
        break;
    case RecoveryKind::OpenServices:
        showSettings(2); // 服务页
        break;
    default:
        break;
    }
}

bool AppController::writeClipboardText(const std::wstring& text) {
    if (text.empty()) return false;
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) return false;
    void* dest = GlobalLock(memory);
    if (!dest) { GlobalFree(memory); return false; }
    memcpy(dest, text.c_str(), bytes);
    GlobalUnlock(memory);
    // 准备完成后才取得剪贴板所有权，避免分配失败先清空用户剪贴板。
    bool ok = false;
    if (OpenClipboard(hwnd())) {
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
        CloseClipboard();
    }
    if (!ok) GlobalFree(memory);
    return ok;
}

// ---------------- 划词与截图 OCR ----------------

void AppController::invalidateSelection() {
    ++selectionGeneration_;
    readingSelection_ = false;
}

void AppController::abandonCapture() {
    screenshot_->cancel();
    KillTimer(hwnd(), kTimerOcr);
    ocrDeadline_ = 0;
    captureInProgress_ = false;
    hadWindowBeforeCapture_ = false;
}

void AppController::requestSelection(bool fromOrb) {
    if (captureInProgress_) abandonCapture();
    cancelPendingWork();
    const uint64_t generation = selectionGeneration_;
    readingSelection_ = true;
    if (window_.isVisible()) refreshUI(false);
    auto complete = [this, generation](CaptureOutcome outcome) {
        finishSelection(generation, std::move(outcome));
    };
    if (fromOrb) orb_->confirmOrbSelection(std::move(complete));
    else {
        orb_->hideOrb();
        captureSelectionAsync(poster_, std::move(complete));
    }
}

void AppController::finishSelection(uint64_t generation, CaptureOutcome outcome) {
    if (generation != selectionGeneration_) return;
    readingSelection_ = false;
    using Status = CaptureOutcome::Status;
    if (outcome.status == Status::ok && !outcome.text.empty()) {
        acceptExternalText(outcome.text);
    } else {
        // 读取失败保留当前草稿，绝不把预检缓存送到翻译接口。
        leaveSettings();
        switch (outcome.status) {
        case Status::changed: statusMessage_ = L"选区已变化，请重新选择"; break;
        case Status::timeout: statusMessage_ = L"读取超时，请重新选择"; break;
        case Status::passwordProtected: statusMessage_ = L"无法读取受保护的选区"; break;
        default: statusMessage_ = L"请先选中文字"; break;
        }
        detailedError_.clear();
        recovery_ = RecoveryKind::None;
        refreshUI(false);
    }
    presentPanel(PlacementKind::nearPoint, false);
}

void AppController::triggerScreenshotOcr() {
    if (captureInProgress_) return;
    cancelPendingWork();
    orb_->hideOrb();
    settingsBeforeCapture_ = showingSettings_;
    tabBeforeCapture_ = settingsView_.selectedTab();
    hadWindowBeforeCapture_ = window_.isVisible() && !window_.isClosingAnimation();
    captureInProgress_ = true;
    if (hadWindowBeforeCapture_) GetWindowRect(hwnd(), &rectBeforeCapture_);
    if (window_.isVisible()) window_.closeAnimated(true);

    using Status = ScreenshotOcrController::Status;
    screenshot_->start([this] {
        leaveSettings();
        ocrDeadline_ = GetTickCount64() + kOcrTimeoutMs;
        if (!SetTimer(hwnd(), kTimerOcr, kOcrTimeoutMs, nullptr)) {
            screenshot_->cancel();
            applyOcrOutcome(ScreenshotOcrController::Status::failed);
            return;
        }
        refreshUI(false);
        presentPanel(PlacementKind::centerTop, false);
    }, [this](Status status, const std::string& text) {
        // WM_TIMER 的优先级低于任务消息；先到消息队列的迟到结果也不得提交。
        if (ocrDeadline_ && GetTickCount64() >= ocrDeadline_) status = Status::timeout;
        applyOcrOutcome(status, text);
    });
}

void AppController::applyOcrOutcome(ScreenshotOcrController::Status status, const std::string& textUtf8) {
    using Status = ScreenshotOcrController::Status;
    KillTimer(hwnd(), kTimerOcr);
    ocrDeadline_ = 0;
    captureInProgress_ = false;
    if (status == Status::success) {
        hadWindowBeforeCapture_ = false;
        acceptExternalText(textUtf8);
        return;
    } else if (status != Status::cancelled) {
        leaveSettings();
        detailedError_.clear();
        recovery_ = RecoveryKind::None;
        switch (status) {
        case Status::captureFailed: statusMessage_ = L"屏幕截图失败"; break;
        case Status::tooSmall: statusMessage_ = L"框选区域太小"; break;
        case Status::tooLarge: statusMessage_ = L"截图过大，请缩小范围"; break;
        case Status::noLanguage:
            statusMessage_ = L"缺少 OCR 语言包";
            detailedError_ = L"请在 Windows 设置 → 时间和语言 → 语言和区域中安装文字识别组件。";
            break;
        case Status::timeout: statusMessage_ = L"识别超时，请重试"; break;
        case Status::empty: statusMessage_ = L"未识别到文字"; break;
        default: statusMessage_ = L"系统文字识别失败"; break;
        }
    }
    if (status == Status::cancelled && !hadWindowBeforeCapture_) {
        if (window_.isVisible()) closePanel();
        refreshUI(false);
        return;
    }
    if (status == Status::cancelled && settingsBeforeCapture_) {
        showingSettings_ = true;
        window_.setSettingsMode(true);
        settingsView_.setTab(tabBeforeCapture_, false, motion::nowSeconds());
    }
    refreshUI(false);
    if (hadWindowBeforeCapture_) {
        presentPanel(PlacementKind::centerTop, false, &rectBeforeCapture_);
    } else if (!window_.isVisible()) {
        presentPanel(PlacementKind::centerTop, false);
    }
    hadWindowBeforeCapture_ = false;
}

void AppController::acceptExternalText(const std::string& textUtf8) {
    leaveSettings(); // 外部取词切回翻译页，但不把焦点从来源应用移走
    cancelPendingWork();
    history_.beginEditing();
    session_ = Session::create(textUtf8);
    compactExternal_ = true;
    session_.needsExternalConfirmation = !settings_.privacyNoticeShown();
    session_.selStart = utf16Length(textUtf8);
    session_.selLen = 0;
    window_.setSourceText(utf8ToWide(textUtf8), session_.selStart, 0);
    lastObservedSelLen_ = 0;
    lastObservedSourceUtf16Len_ = utf16Length(textUtf8);
    statusMessage_.clear();
    detailedError_.clear();
    recovery_ = RecoveryKind::None;
    translatePrimary();
}

// ---------------- 键盘与快捷键录制 ----------------

bool AppController::handleKeyDown(uint32_t vk, bool ctrl, bool alt, bool shift) {
    // 录制态优先捕获全部按键
    if (showingSettings_ && recordingAction_.has_value()) {
        return handleRecordingKey(vk, ctrl, alt, shift);
    }
    if (isComposing_ || window_.isSourceComposing()) return false;

    if (vk == VK_ESCAPE) {
        if (!showingSettings_ && confirmAi_) {
            confirmAi_ = false;
            refreshUI();
            return true;
        }
        if (showingSettings_) {
            backToTranslate();
            return true;
        }
        if (activeService_ != 0 || captureInProgress_) {
            cancelTranslation();
            return true;
        }
        closePanel();
        return true;
    }

    if (captureInProgress_) return true;
    // 设置页不触发翻译快捷键（与源码一致）
    if (showingSettings_) return false;

    if (vk == VK_RETURN) {
        if (ctrl && shift) { translateQwen(); return true; }
        if (ctrl && !alt) { translatePrimary(); return true; }
        if (!ctrl && !alt && !shift) { translatePrimary(); return true; } // 普通 Enter 主翻译，Shift+Enter 换行
        return false;
    }

    if (ctrl && !alt && !shift) {
        if (vk == 'L') { flipDirection(); return true; }
        if (vk == 'P') { togglePin(true); return true; }
        if (vk == VK_OEM_4) { moveHistory(false); return true; } // Ctrl+[
        if (vk == VK_OEM_6) { moveHistory(true); return true; }  // Ctrl+]
        if (vk == 'C') {
            if (mainView_.copySelection()) return true;
            size_t s = 0, l = 0;
            window_.getSourceSelection(s, l);
            if (l == 0 && canCopyPrimary()) {
                bool ok = writeClipboardText(utf8ToWide(session_.primary->text));
                mainView_.markPrimaryCopied(ok);
                window_.requestRepaint(1.6);
                return true;
            }
            return false;
        }
    }
    if (ctrl && shift && !alt && (vk == 'C')) {
        if (canCopyPrimary()) {
            bool ok = writeClipboardText(utf8ToWide(session_.primary->text));
            mainView_.markPrimaryCopied(ok);
            window_.requestRepaint(1.6);
        }
        return true;
    }
    if (ctrl && alt && !shift && (vk == 'C')) {
        if (canCopyAi()) {
            bool ok = writeClipboardText(utf8ToWide(session_.ai->text));
            mainView_.markAiCopied(ok);
            window_.requestRepaint(1.6);
        }
        return true;
    }
    return false;
}

void AppController::beginRecording(HotKeyAction action) {
    // 离开前一个录制目标时先结束旧录制
    recordingAction_ = action;
    recordConflictMessage_.clear();
    refreshHotkeyStatusLabels();
    refreshUI(false);
}

void AppController::stopRecording(bool /*keepConflictMessage*/) {
    recordingAction_.reset();
    refreshHotkeyStatusLabels();
}

bool AppController::handleRecordingKey(uint32_t vk, bool ctrl, bool alt, bool shift) {
    if (vk == VK_ESCAPE) {
        stopRecording(false);
        refreshUI(false);
        return true;
    }
    // 忽略单独的修饰键按下，等待物理按键
    if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
        vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
        vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
        vk == VK_LWIN || vk == VK_RWIN) {
        return true;
    }
    HotKeyShortcut sc;
    sc.vk = vk;
    if (ctrl) sc.modifiers |= kModCtrl;
    if (alt) sc.modifiers |= kModAlt;
    if (shift) sc.modifiers |= kModShift;

    if (!ctrl && !alt) {
        recordConflictMessage_ = L"请含 Ctrl 或 Alt 修饰键";
        refreshHotkeyStatusLabels();
        refreshUI(false);
        return true;
    }
    applyRecordedShortcut(sc, *recordingAction_);
    return true;
}

void AppController::applyRecordedShortcut(const HotKeyShortcut& sc, HotKeyAction target) {
    int idx = static_cast<int>(target);
    // 检查应用内其他绑定重复（包括冲突中保留的偏好键）
    for (int i = 0; i < 3; ++i) {
        if (i != idx && hotkeys_->current(static_cast<HotKeyAction>(i)) == sc) {
            recordingAction_.reset();
            recordConflictMessage_ = L"与「" + hotkeyActionTitle(static_cast<HotKeyAction>(i)) + L"」冲突，保留原键";
            refreshHotkeyStatusLabels();
            refreshUI(false);
            return;
        }
    }
    if (!sc.isValid()) {
        recordingAction_.reset();
        recordConflictMessage_ = L"无效组合，保留原键";
        refreshHotkeyStatusLabels();
        refreshUI(false);
        return;
    }
    recordingAction_.reset();
    finishHotkeyChange(hotkeys_->apply(target, sc), L"已被占用，保留原键");
}

void AppController::reportSave(bool ok) {
    settingsView_.model.saveError = ok ? L"" : L"设置未保存，请检查设置目录是否可写。";
}

void AppController::finishHotkeyChange(bool registered, const wchar_t* conflict) {
    if (!registered) {
        recordConflictMessage_ = conflict;
    } else {
        std::array<HotKeyShortcut, 3> previous{}, desired{};
        std::array<bool, 3> active{};
        for (int i = 0; i < 3; ++i) {
            auto a = static_cast<HotKeyAction>(i);
            previous[i] = settings_.hotkey(a);
            desired[i] = hotkeys_->current(a);
            active[i] = !hotkeyConflict_[i];
        }
        recordConflictMessage_.clear();
        const bool saved = settings_.setHotkeys(desired);
        reportSave(saved);
        if (!saved && !hotkeys_->replaceAll(previous, active)) {
            recordConflictMessage_ = L"旧快捷键已被占用，新绑定仅本次有效";
        }
        for (int i = 0; i < 3; ++i) hotkeyConflict_[i] = !hotkeys_->isRegistered(static_cast<HotKeyAction>(i));
        updateTrayTooltip();
    }
    refreshUI(false);
}

void AppController::refreshHotkeyStatusLabels() {
    std::vector<std::wstring> notices;
    if (!recordConflictMessage_.empty()) notices.push_back(recordConflictMessage_);
    const wchar_t* names[3] = {L"唤起窗口", L"划词翻译", L"截图翻译"};
    for (int i = 0; i < 3; ++i) {
        if (hotkeyConflict_[i]) {
            notices.push_back(std::wstring(names[i]) + L"：已被占用");
        }
    }
    std::wstring joined;
    for (size_t i = 0; i < notices.size(); ++i) {
        if (i > 0) joined += L" · ";
        joined += notices[i];
    }
    settingsView_.model.conflictLabelText = joined;
    settingsView_.model.recordingAction = recordingAction_;
}

void AppController::handleGlobalHotKey(WPARAM hotKeyId) {
    if (captureInProgress_ && !ocrDeadline_) return; // 框选遮罩自行处理 Esc
    if (hotKeyId == kPassiveEscapeId) {
        if (!passiveEscapeRegistered_ || !window_.isVisible() || window_.isClosingAnimation()) return;
        if (GetForegroundWindow() != passiveSource_) {
            setPassiveSource(nullptr);
            return;
        }
        // 来源窗口仍有焦点时，Esc 一次收起；进入面板后按原有逐层取消规则处理。
        if (activeService_ != 0) cancelTranslation();
        closePanel();
        return;
    }
    auto binding = hotkeys_->actionForId(hotKeyId);
    if (!binding) return;
    HotKeyAction action = *binding;

    // 设置页录制期间按全局热键也作为录入组合（Windows 拦截了原 WM_KEYDOWN 只发 WM_HOTKEY）
    if (showingSettings_ && recordingAction_.has_value()) {
        applyRecordedShortcut(hotkeys_->current(action), *recordingAction_);
        return;
    }

    switch (action) {
    case HotKeyAction::toggleInput:
        toggleHotkeyPanel();
        break;
    case HotKeyAction::translateSelection:
        requestSelection(false);
        break;
    case HotKeyAction::translateScreenshot:
        triggerScreenshotOcr();
        break;
    }
}

// ---------------- 凭据服务页 ----------------

void AppController::loadCredentialsNow() {
    settingsView_.model.credsLoading = false;
    if (offline_) {
        credentialsReady_ = false;
        credLoadError_ = L"离线模式下不读取或保存凭据";
        return;
    }
    std::string err;
    Credentials c;
    bool ok = credStore_.load(c, err);
    credentialsReady_ = ok;
    if (ok) {
        credentials_ = c;
        credLoadError_.clear();
    } else {
        credLoadError_ = utf8ToWide(err);
    }
    syncSettingsModelFromState();
}

void AppController::saveServiceCredentials(int service) {
    if (!credentialsReady_ || credsSaving_ || (service == 0 ? confirmRemoveMachine_ : confirmRemoveAi_)) return;
    Credentials next = credentials_;
    if (service == 0) {
        std::string id = wideToUtf8(window_.keyFieldText(0));
        std::string sk = wideToUtf8(window_.keyFieldText(1));
        trimString(id); trimString(sk);
        if (id.empty() || sk.empty()) {
            machineMsg_ = L"请填完整";
            machineMsgErr_ = true;
            refreshUI(false);
            return;
        }
        next.alibabaAccessKeyID = id;
        next.alibabaAccessKeySecret = sk;
    } else {
        std::string key = wideToUtf8(window_.keyFieldText(2));
        trimString(key);
        if (key.empty()) {
            aiMsg_ = L"请填写 API Key";
            aiMsgErr_ = true;
            refreshUI(false);
            return;
        }
        next.qwenAPIKey = key;
    }
    persistCredentials(next, service == 0, false);
}

void AppController::persistCredentials(const Credentials& next, bool isMachine, bool removing) {
    credsSaving_ = true;
    confirmRemoveMachine_ = false;
    confirmRemoveAi_ = false;
    if (isMachine) { machineMsg_ = removing ? L"正在移除…" : L"正在保存…"; machineMsgErr_ = false; }
    else { aiMsg_ = removing ? L"正在移除…" : L"正在保存…"; aiMsgErr_ = false; }
    refreshUI(false);

    std::string err;
    bool ok = credStore_.save(next, err);
    credsSaving_ = false;
    if (ok) {
        credentials_ = next;
        credentialsReady_ = true;
        // 清空输入框（不回填已存密钥）
        if (isMachine) {
            window_.setKeyFieldText(0, L"");
            window_.setKeyFieldText(1, L"");
        } else {
            window_.setKeyFieldText(2, L"");
        }
        if (isMachine) { machineMsg_ = removing ? L"已移除" : L"已保存"; machineMsgErr_ = false; }
        else { aiMsg_ = removing ? L"已移除" : L"已保存"; aiMsgErr_ = false; }
    } else {
        if (isMachine) { machineMsg_ = utf8ToWide(err); machineMsgErr_ = true; }
        else { aiMsg_ = utf8ToWide(err); aiMsgErr_ = true; }
    }
    refreshUI(false);
}

void AppController::credRequestRemoval(int service) {
    if (!credentialsReady_ || credsSaving_) return;
    if (service == 0) {
        if (credentials_.alibabaAccessKeyID.empty() && credentials_.alibabaAccessKeySecret.empty()) return;
        confirmRemoveMachine_ = true;
    } else {
        if (credentials_.qwenAPIKey.empty()) return;
        confirmRemoveAi_ = true;
    }
    refreshUI(false);
}

void AppController::credConfirmRemoval(int service) {
    if (!credentialsReady_ || credsSaving_) return;
    Credentials next = credentials_;
    if (service == 0) {
        if (!confirmRemoveMachine_) return;
        if (next.alibabaAccessKeyID.empty() && next.alibabaAccessKeySecret.empty()) return;
        next.alibabaAccessKeyID.clear();
        next.alibabaAccessKeySecret.clear();
        persistCredentials(next, true, true);
    } else {
        if (!confirmRemoveAi_) return;
        if (next.qwenAPIKey.empty()) return;
        next.qwenAPIKey.clear();
        persistCredentials(next, false, true);
    }
}

void AppController::credCancelRemoval(int service) {
    if (credsSaving_) return;
    if (service == 0) confirmRemoveMachine_ = false;
    else confirmRemoveAi_ = false;
    refreshUI(false);
}

// ---------------- 排除应用菜单 ----------------

void AppController::showAddExcludedMenu() {
    // 候选列表：常见应用 + 当前运行中的可见窗口进程，过滤掉已在排除列表中的项
    struct CandidatePreset { const wchar_t* id; const char* name; };
    static const CandidatePreset presets[] = {
        {L"code.exe", "VS Code"}, {L"cursor.exe", "Cursor"}, {L"chrome.exe", "Chrome"},
        {L"msedge.exe", "Edge"}, {L"firefox.exe", "Firefox"}, {L"devenv.exe", "Visual Studio"},
        {L"windowsterminal.exe", "Windows Terminal"}, {L"notepad.exe", "记事本"},
        {L"figma.exe", "Figma"}, {L"warp.exe", "Warp"}, {L"wechat.exe", "微信"}
    };
    std::vector<ExcludedApp> candidates;
    auto alreadyExcluded = [&](const std::string& idLower) -> bool {
        for (const auto& e : settings_.excludedApps()) if (lowerAscii(e.id) == idLower) return true;
        return false;
    };
    auto pushUnique = [&](const std::string& id, const std::string& name) {
        std::string low = lowerAscii(id);
        if (low.empty() || low == "dandan.exe" || alreadyExcluded(low)) return;
        for (const auto& c : candidates) if (lowerAscii(c.id) == low) return;
        candidates.push_back(ExcludedApp{low, name});
    };
    for (const auto& p : presets) pushUnique(wideToUtf8(p.id), p.name);

    std::vector<std::wstring> running;
    collectVisibleProcessCandidates(running);
    for (const auto& path : running) {
        std::wstring name = path.substr(path.find_last_of(L"\\") + 1);
        std::string id = lowerAscii(wideToUtf8(name));
        std::string friendly = wideToUtf8(name.substr(0, name.size() >= 4 ? name.size() - 4 : name.size()));
        pushUnique(id, friendly);
    }

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    menuCandidates_ = candidates;
    if (candidates.empty()) {
        AppendMenuW(menu, MF_STRING | MF_DISABLED, 1, L"暂无更多可添加应用");
    } else {
        for (size_t i = 0; i < candidates.size(); ++i) {
            std::wstring item = utf8ToWide(candidates[i].name);
            AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(1000 + i), item.c_str());
        }
    }
    POINT pt{};
    GetCursorPos(&pt);
    suppressAutoClose_ = true;
    UINT picked = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd(), nullptr);
    suppressAutoClose_ = false;
    DestroyMenu(menu);

    if (picked >= 1000 && picked - 1000 < menuCandidates_.size()) {
        const auto& chosen = menuCandidates_[picked - 1000];
        reportSave(settings_.addExcluded(chosen));
        orb_->refreshExclusions(settings_);
        refreshUI(false);
    }
}

// ---------------- 托盘 ----------------

void AppController::addTrayIcon() {
    if (!hwnd() || trayAdded_) return;
    if (trayData_.hIcon) DestroyIcon(trayData_.hIcon);
    trayData_ = NOTIFYICONDATAW{};
    trayData_.cbSize = sizeof(NOTIFYICONDATAW);
    trayData_.hWnd = hwnd();
    trayData_.uID = 0x4455;
    trayData_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    trayData_.uCallbackMessage = kMsgTrayCallback;

    trayData_.hIcon = static_cast<HICON>(LoadImageW(inst_, MAKEINTRESOURCEW(102), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    updateTrayTooltip();
    trayAdded_ = Shell_NotifyIconW(NIM_ADD, &trayData_) != FALSE;
    if (trayAdded_) KillTimer(hwnd(), kTimerTrayRetry);
    else SetTimer(hwnd(), kTimerTrayRetry, 3000, nullptr);
}

void AppController::removeTrayIcon() {
    if (!trayAdded_) return;
    Shell_NotifyIconW(NIM_DELETE, &trayData_);
    trayAdded_ = false;
}

void AppController::updateTrayTooltip() {
    if (!hwnd()) return;
    std::wstring t = L"蛋蛋翻译 · " + hotkeys_->current(HotKeyAction::toggleInput).displayName()
                   + L" 唤起 · " + hotkeys_->current(HotKeyAction::translateSelection).displayName()
                   + L" 划词 · " + hotkeys_->current(HotKeyAction::translateScreenshot).displayName()
                   + L" 截图";
    wcsncpy_s(trayData_.szTip, static_cast<rsize_t>(std::size(trayData_.szTip)), t.c_str(), _TRUNCATE);
    trayData_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    if (trayAdded_) Shell_NotifyIconW(NIM_MODIFY, &trayData_);
}

void AppController::onTrayCallback(LPARAM lParam) {
    UINT ev = static_cast<UINT>(lParam & 0xFFFF);
    if (ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK) {
        toggleTrayPanel();
    } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, 1, L"显示蛋蛋翻译");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 2, L"退出");
        POINT pt{}; GetCursorPos(&pt);
        suppressAutoClose_ = true;
        UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd(), nullptr);
        suppressAutoClose_ = false;
        DestroyMenu(menu);
        if (cmd == 1) {
            if (showingSettings_) backToTranslate();
            presentPanel(PlacementKind::trayBelow, true);
        } else if (cmd == 2) {
            if (mainView_.callbacks.onQuit) mainView_.callbacks.onQuit();
        }
    }
}

} // namespace dandan
