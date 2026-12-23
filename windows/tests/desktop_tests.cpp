// 仅在无人操作的 Win11 交互会话运行：desktop_tests.exe <本次构建的 Dandan.exe 绝对路径>
// 所有操作走系统输入队列。只观察窗口、可见像素和测试页事件，不打开剪贴板。
#include <windows.h>
#include <imm.h>
#include <tlhelp32.h>
#include "platform/capture.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
namespace fs = std::filesystem;

void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

void await(const char* what, auto condition, int ms = 3500) {
    const auto end = GetTickCount64() + ms;
    do {
        if (condition()) return;
        Sleep(20);
    } while (GetTickCount64() < end);
    throw std::runtime_error(what);
}

void requireNoInstance() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    require(snapshot != INVALID_HANDLE_VALUE, "无法检查已有进程");
    PROCESSENTRY32W entry{sizeof(entry)};
    BOOL found = Process32FirstW(snapshot, &entry);
    while (found && _wcsicmp(entry.szExeFile, L"Dandan.exe") != 0) found = Process32NextW(snapshot, &entry);
    const DWORD error = GetLastError();
    CloseHandle(snapshot);
    require(!found && error == ERROR_NO_MORE_FILES, "已有 Dandan.exe 或无法完整枚举进程，拒绝启动");
    HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\DandanTranslator.SingleInstanceMutex");
    if (mutex) CloseHandle(mutex);
    require(!mutex && GetLastError() == ERROR_FILE_NOT_FOUND, "当前会话已有蛋蛋翻译实例");
}

struct Handle {
    HANDLE h;
    explicit Handle(HANDLE value) : h(value) {}
    Handle(const Handle&) = delete;
    ~Handle() { if (h) CloseHandle(h); }
};

struct Sandbox {
    fs::path root = fs::temp_directory_path() / (L"DandanDesktop-" + std::to_wstring(GetCurrentProcessId())
                                               + L"-" + std::to_wstring(GetTickCount64()));
    Handle job{CreateJobObjectW(nullptr, nullptr)};
    POINT cursor{};

    Sandbox() {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        require(job.h && SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
                "无法隔离测试进程树");
        require(GetCursorPos(&cursor) && GetDriveTypeW(root.root_path().c_str()) == DRIVE_FIXED &&
                fs::create_directory(root), "无法创建独立本机临时目录");
    }

    ~Sandbox() {
        // 先停止本次创建的作业（包括 Edge 子进程），再删除本次独占的目录。
        TerminateJobObject(job.h, 1);
        SetCursorPos(cursor.x, cursor.y);
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION stats{};
        const auto end = GetTickCount64() + 5000;
        while (QueryInformationJobObject(job.h, JobObjectBasicAccountingInformation, &stats, sizeof(stats), nullptr)
               && stats.ActiveProcesses && GetTickCount64() < end) Sleep(20);
        std::error_code ec;
        do {
            fs::remove_all(root, ec);
            if (ec.value() != ERROR_SHARING_VIOLATION) break;
            Sleep(50);
        } while (GetTickCount64() < end);
        if (ec) std::fprintf(stderr, "清理临时目录失败：%ls（%d）\n", root.c_str(), ec.value());
    }

    Handle launch(const fs::path& exe, const std::wstring& args) const {
        std::wstring command = L"\"" + exe.wstring() + L"\" " + args;
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        require(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr,
                               exe.parent_path().c_str(), &si, &pi) != FALSE, "无法启动测试程序");
        Handle thread(pi.hThread);
        if (!AssignProcessToJobObject(job.h, pi.hProcess) || ResumeThread(thread.h) == DWORD(-1)) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hProcess);
            throw std::runtime_error("无法将测试程序加入独立作业并启动");
        }
        return Handle(pi.hProcess);
    }
};

void writeFile(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
    out.close();
    require(out.good(), "写入测试页面或隔离设置失败");
}

// 标题仅由页面实际收到的 Esc 和真实 DOM 选区更新。
constexpr char page[] = R"html(<!doctype html><html lang="en"><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'">
<style>body{background:white}p{position:absolute;left:22vw;top:22vh;font:52px Arial;color:#1242ca;margin:0}</style>
<p>hello</p><div>another selection</div><script>
let escapes=0;
function report(){
  const s=getSelection().toString().trim();
  document.title=`Dandan desktop ${escapes}:${s==='hello'?'selected':s?'other':'empty'}`;
}
addEventListener('keydown', e=>{if(e.key==='Escape'){++escapes;report()}});
document.addEventListener('selectionchange',report);report();
</script></html>)html";

DWORD pid(HWND window) {
    DWORD id = 0;
    GetWindowThreadProcessId(window, &id);
    return id;
}

HWND findWindow(DWORD id, const wchar_t* cls, bool visible = true) {
    struct Search { DWORD id; const wchar_t* cls; bool visible; HWND result; } search{id, cls, visible, nullptr};
    EnumWindows([](HWND h, LPARAM arg) -> BOOL {
        auto& s = *reinterpret_cast<Search*>(arg);
        if (pid(h) != s.id || (s.visible && !IsWindowVisible(h))) return TRUE;
        wchar_t name[80]{};
        if (!GetClassNameW(h, name, 80) || _wcsicmp(name, s.cls)) return TRUE;
        s.result = h;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.result;
}

RECT bounds(HWND h) {
    RECT r{};
    require(GetWindowRect(h, &r) != FALSE, "目标窗口已消失");
    return r;
}

POINT center(RECT r) { return {(r.left + r.right) / 2, (r.top + r.bottom) / 2}; }

// 只读屏上实际合成的像素。PrintWindow 无法证明 DirectComposition 面板和原文框没有被遮住。
void pixels(RECT r, auto visit) {
    const int w = r.right - r.left, h = r.bottom - r.top;
    HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    void* data = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &data, nullptr, 0);
    HGDIOBJ old = SelectObject(mem, bitmap);
    bool ok = screen && old && BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT) && GdiFlush();
    if (ok) {
        const auto* p = static_cast<const DWORD*>(data);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            DWORD value = *p++;
            visit(x, y, int((value >> 16) & 255), int((value >> 8) & 255), int(value & 255));
        }
    }
    SelectObject(mem, old);
    DeleteObject(bitmap);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    require(ok, "读取可见屏幕像素失败");
}

RECT locateHello(HWND browser) {
    RECT r = bounds(browser);
    int w = r.right - r.left, h = r.bottom - r.top;
    RECT area{r.left + w / 8, r.top + h / 5, r.left + w / 2, r.top + h * 3 / 5};
    RECT word{w, h, 0, 0};
    int count = 0;
    pixels(area, [&](LONG x, LONG y, int red, int green, int blue) {
        if (blue > 165 && green < 100 && red < 70) {
            word.left = std::min(word.left, x); word.right = std::max(word.right, x);
            word.top = std::min(word.top, y); word.bottom = std::max(word.bottom, y);
            ++count;
        }
    });
    require(count > 300 && word.right - word.left < w / 3 && word.bottom - word.top < h / 4,
            "未找到完整蓝色 hello，请检查 Edge 首次运行提示或桌面遮挡");
    OffsetRect(&word, area.left, area.top);
    return word;
}

void moveMouse(POINT p) {
    auto coord = [](int v, int start, int size) { return ((v - start) * 65536LL + 32768) / size; };
    mouse_event(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK,
                static_cast<DWORD>(coord(p.x, GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_CXVIRTUALSCREEN))),
                static_cast<DWORD>(coord(p.y, GetSystemMetrics(SM_YVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN))), 0, 0);
}

void mouse(HWND target, POINT start, const POINT* end = nullptr) {
    moveMouse(start);
    Sleep(75);
    POINT actual{};
    require(GetCursorPos(&actual) && GetAncestor(WindowFromPoint(actual), GA_ROOT) == target &&
            abs(start.x - actual.x) <= 1 && abs(start.y - actual.y) <= 1, "点击位置被遮挡或鼠标已移动");
    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    Sleep(45);
    if (end) {
        for (int i = 1; i <= 15; ++i) {
            moveMouse({start.x + (end->x - start.x) * i / 15, start.y + (end->y - start.y) * i / 15});
            Sleep(16);
        }
        Sleep(60);
    }
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
}

void keys(HWND target, std::initializer_list<WORD> chord, bool unicode = false) {
    require(GetForegroundWindow() == target, "前台窗口已切换，停止发送输入");
    INPUT events[6]{};
    const UINT n = static_cast<UINT>(chord.size());
    UINT i = 0;
    for (WORD k : chord) {
        INPUT& down = events[i];
        down.type = INPUT_KEYBOARD;
        if (unicode) { down.ki.wScan = k; down.ki.dwFlags = KEYEVENTF_UNICODE; }
        else down.ki.wVk = k;
        INPUT& up = events[2 * n - 1 - i++];
        up = down;
        up.ki.dwFlags |= KEYEVENTF_KEYUP;
    }
    require(SendInput(2 * n, events, sizeof(INPUT)) == 2 * n, "系统拒绝键盘输入");
}

void exited(HANDLE process, const char* failure) {
    DWORD status = 1;
    require(WaitForSingleObject(process, 4000) == WAIT_OBJECT_0 && GetExitCodeProcess(process, &status) && !status, failure);
}

struct Desktop {
    HWND browser{}, panel{}, editor{};
    DWORD app{};
    WORD toggle{}, selection{}, screenshot{};
    int escapes = 0;

    std::string settings() {
        WORD candidate = 'J';
        auto pick = [&](WORD& key) {
            for (; candidate <= 'Z'; ++candidate) {
                if (!RegisterHotKey(nullptr, 17, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, candidate)) continue;
                UnregisterHotKey(nullptr, 17);
                key = candidate++;
                return "{\"vk\":" + std::to_string(key) + ",\"mods\":3}";
            }
            throw std::runtime_error("没有三组可用的测试快捷键");
        };
        auto json = std::string(R"({"floatingOrbEnabled":true,"privacyNoticeShown":false,"instantDict":false,)");
        json += "\"hkToggle\":" + pick(toggle);
        json += ",\"hkSelection\":" + pick(selection);
        return json + ",\"hkScreenshot\":" + pick(screenshot) + "}";
    }

    bool pageState(bool selected) const {
        wchar_t title[256]{};
        GetWindowTextW(browser, title, 256);
        return std::wstring_view(title).starts_with(L"Dandan desktop " + std::to_wstring(escapes) +
                                                    (selected ? L":selected" : L":empty"));
    }

    void pageEsc(bool selected) {
        keys(browser, {VK_ESCAPE});
        ++escapes;
        await("真实 Esc 未归还浏览器或选区丢失", [&]{ return pageState(selected); });
    }

    void closed() const {
        await("面板或原文框未收起，或残留置顶", [&]{
            return IsWindow(panel) && !IsWindowVisible(panel) && !IsWindowVisible(editor) &&
                   !(GetWindowLongPtrW(panel, GWL_EXSTYLE) & WS_EX_TOPMOST);
        });
    }

    std::wstring source() const {
        wchar_t text[256]{};
        DWORD_PTR length{};
        require(SendMessageTimeoutW(editor, WM_GETTEXT, 256, reinterpret_cast<LPARAM>(text), SMTO_ABORTIFHUNG,
                                    750, &length) != 0, "原文框无响应");
        return {text, length};
    }

    bool focused() const {
        GUITHREADINFO info{sizeof(info)};
        return pid(GetForegroundWindow()) == app && GetGUIThreadInfo(GetWindowThreadProcessId(editor, nullptr), &info)
               && info.hwndFocus == editor && IsWindowVisible(editor);
    }

    void editKeys(std::initializer_list<WORD> chord, bool unicode = false) const {
        HWND target = GetForegroundWindow();
        require(pid(target) == app && focused(), "原文框失去焦点");
        keys(target, chord, unicode);
    }

    // 不把面板出现或高度变化当成翻译成功：检查原文笔画、离线专属绿色标记、词头和释义两行。
    bool definition() const {
        RECT r = bounds(panel), e = bounds(editor);
        if (WindowFromPoint(center(e)) != editor || WindowFromPoint({r.left + 40, r.top + 18}) != panel) return false;
        const UINT dpi = GetDpiForWindow(panel);
        auto dip = [dpi](int n) { return MulDiv(n, dpi, 96); };
        int firstGreen = 0, marker = 0, heading = 0, entry = 0, meaning = 0, ink = 0;
        int bg = -1;
        RECT strip{r.left, r.top, r.left + dip(140), r.bottom - dip(31)};
        pixels(strip, [&](int x, int y, int red, int green, int blue) {
            const int lum = (red + 2 * green + blue) / 4;
            if (x == dip(120) && y == dip(38)) bg = lum;
            if (bg < 0) return;
            const bool visible = abs(lum - bg) > 65;
            if (y >= e.top - r.top && y < e.bottom - r.top && x >= e.left - r.left && visible) ++ink;
            if (y < e.bottom - r.top) return;
            if (green - red > 45 && green - blue > 22) {
                if (x < dip(4)) { if (!firstGreen) firstGreen = y; ++marker; }
                if (x >= dip(14) && x < dip(46)) ++heading;
            }
            if (!firstGreen || !visible || x < dip(15)) return;
            int offset = y - firstGreen;
            if (offset >= dip(25) && offset < dip(44)) ++entry;
            if (offset >= dip(46)) ++meaning;
        });
        return ink > 24 && marker > dip(30) && heading > 6 && entry > 20 && meaning > 20;
    }

    void translated(bool passive) const {
        await("翻译窗口或编辑器未显示", [&]{ return IsWindowVisible(panel) && IsWindowVisible(editor); }, 11500);
        await("未显示预期 hello 原文", [&]{ return source() == L"hello"; });
        await("原文不可见或 ECDICT 离线标记、词头、释义未同时绘出", [&]{ return definition(); });
        require(source() == L"hello", "Enter 插入了额外字符");
        if (passive) require(GetForegroundWindow() == browser, "非激活弹窗抢走浏览器焦点");
        MONITORINFO mi{sizeof(mi)};
        RECT r = bounds(panel), intersection{};
        require(GetMonitorInfoW(MonitorFromWindow(browser, MONITOR_DEFAULTTONEAREST), &mi) &&
                IntersectRect(&intersection, &r, &mi.rcWork) && EqualRect(&intersection, &r), "面板越出来源屏幕工作区");
    }

    void dismiss(bool selected) {
        translated(true);
        keys(browser, {VK_ESCAPE});
        closed();
        Sleep(160);
        require(pageState(selected), "收起面板的 Esc 泄漏到了网页或选区丢失");
        pageEsc(selected);
    }

    void editorTests(HANDLE process) const {
        keys(browser, {VK_CONTROL, VK_MENU, toggle});
        await("唤起后原文框没有焦点", [&]{ return focused(); });
        require(source().empty(), "初次唤起原文不为空");
        // WM_IME_CONTROL 的只读查询值，桌面 SDK 的 imm.h 未公开这两项名称。
        constexpr WPARAM getOpenStatus = 0x0005, getConversionMode = 0x0001;
        auto ime = ImmGetDefaultIMEWnd(editor);
        auto mode = [ime](WPARAM query) {
            DWORD_PTR value = 0;
            if (ime) SendMessageTimeoutW(ime, WM_IME_CONTROL, query, 0, SMTO_ABORTIFHUNG, 500, &value);
            return value;
        };
        const auto layout = reinterpret_cast<ULONG_PTR>(GetKeyboardLayout(GetWindowThreadProcessId(editor, nullptr)));
        if (PRIMARYLANGID(LOWORD(layout)) == LANG_CHINESE && !(GetKeyState(VK_CAPITAL) & 1) &&
            mode(getOpenStatus) && (mode(getConversionMode) & IME_CMODE_NATIVE)) {
            for (int i = 0; i < 2; ++i) {
                for (auto k : std::wstring_view(L"HELLO")) editKeys({k});
                Sleep(220);
                editKeys({static_cast<WORD>(i ? VK_RETURN : VK_ESCAPE)});
                Sleep(300);
                require(focused() && source() == (i ? L"hello" : L""), "IME Esc 取消或 Enter 提交组字异常");
            }
            puts("通过：中文 IME 取消和提交组字");
        } else {
            puts("跳过：当前未检测到已启用的中文 IME 原生输入模式，不切换用户输入法");
            for (auto ch : std::wstring_view(L"hello")) editKeys({ch}, true);
        }
        await("键入 hello 失败", [&]{ return source() == L"hello"; });
        require(!definition(), "未按翻译键就提前提交了输入");
        editKeys({VK_RETURN});
        translated(false);
        editKeys({VK_SHIFT, VK_RETURN});
        editKeys({L'x'}, true);
        await("Shift+Enter 未恰好插入一次换行", [&]{
            auto text = source();
            return text == L"hello\r\nx" || text == L"hello\rx" || text == L"hello\nx" || text == L"hello\vx";
        });
        puts("通过：Enter 翻译不换行、Shift+Enter 插入换行");

        auto batch = [&](wchar_t ch){
            const std::wstring expected(24, ch);
            editKeys({VK_CONTROL, 'A'});
            for (auto c : expected) editKeys({c}, true);
            await("连续输入刷新丢字", [&]{ return source() == expected; });
            Sleep(80);
        };
        batch(L'x'); // 预热字体和输入状态，再比较同一终态；交替内容，避免读到上一批
        const DWORD before = GetGuiResources(process, GR_GDIOBJECTS);
        for (auto ch : std::wstring_view(L"yxyx")) batch(ch);
        const DWORD after = GetGuiResources(process, GR_GDIOBJECTS);
        std::printf("96 次输入刷新 GDI 对象：%lu -> %lu\n", before, after);
        require(before && after && after <= before + 3, "连续编辑后 GDI 对象持续增长");
        editKeys({VK_ESCAPE});
        closed();
    }

    void screenshotTest(RECT word) {
        auto begin = [&]{
            keys(browser, {VK_CONTROL, VK_MENU, screenshot});
            HWND layer{};
            await("截图遮罩未打开或未获得焦点", [&]{
                layer = findWindow(app, L"DandanScreenshotOverlayWindow");
                return layer && GetForegroundWindow() == layer;
            });
            return layer;
        };
        HWND layer = begin();
        keys(layer, {VK_MENU, VK_F4});
        await("Alt+F4 未取消截图", [&]{ return !IsWindow(layer) && GetForegroundWindow() == browser; });
        closed();
        layer = begin();
        POINT end{word.right + 15, word.bottom + 12};
        mouse(layer, {word.left - 15, word.top - 12}, &end);
        dismiss(false);
        puts("通过：Alt+F4 取消后再截图，OCR hello 自动显示离线释义，Esc 归还浏览器");
    }

    void selectionTest(RECT word, bool useOrb) {
        POINT end{word.right - 2, center(word).y};
        mouse(browser, {word.left + 4, end.y}, &end);
        HWND orb{};
        await("Edge 未选中 hello 或未显示浮标", [&]{
            orb = findWindow(app, L"DandanSelectionOrbWindow");
            return orb && pageState(true);
        });
        if (useOrb) mouse(orb, center(bounds(orb)));
        else keys(browser, {VK_CONTROL, VK_MENU, selection});
        dismiss(true);
        puts(useOrb ? "通过：点划词浮标自动翻译，保留选区并归还 Esc" : "通过：划词快捷键自动翻译，保留选区并归还 Esc");
    }

    void settingsTest() const {
        const int dpi = GetDpiForWindow(panel);
        auto click = [&](int x, int y) {
            RECT r = bounds(panel);
            mouse(panel, {r.left + MulDiv(x, dpi, 96), r.top + MulDiv(y, dpi, 96)});
        };
        RECT r = bounds(panel);
        mouse(panel, {r.left + MulDiv(32, dpi, 96), r.bottom - MulDiv(15, dpi, 96)});
        await("点底栏未进入快捷键设置", [&] {return !IsWindowVisible(editor);});
        Sleep(260);
        click(337, 63);
        HWND key{};
        await("服务页未显示输入框", [&] {return !!(key = findWindow(app, L"Edit"));});
        mouse(key, center(bounds(key)));
        await("服务页输入框未获焦", [=] {return GetForegroundWindow() == key;});
        keys(key, {VK_TAB});
        await("Tab 未切换到下一输入框", [&] {
            HWND current = GetForegroundWindow();
            return current != key && current != panel && pid(current) == app;
        });
        keys(GetForegroundWindow(), {VK_SHIFT, VK_TAB});
        await("Shift+Tab 未回到原框", [=] {return GetForegroundWindow() == key;});
        keys(key, {VK_ESCAPE});
        await("设置页 Esc 未回到原文", [&]{return focused() && source() == L"hello" && !IsWindowVisible(key);});
        puts("通过：底栏进入设置、服务页 Tab 和 Shift+Tab、Esc 恢复原文");
    }

    void rejectChangedSelection(RECT word) {
        require(source().empty(), "复核前原文应为空");
        POINT end{word.right - 2, center(word).y};
        mouse(browser, {word.left + 4, end.y}, &end);
        HWND orb{};
        await("复核场景未显示浮标", [&]{
            orb = findWindow(app, L"DandanSelectionOrbWindow");
            return orb && pageState(true);
        });
        // 在原页面按键改变选区，不触发新的鼠标选词或切换窗口。
        keys(browser, {VK_CONTROL, 'A'});
        await("浏览器未选中不同文字", [&]{
            wchar_t title[256]{};
            GetWindowTextW(browser, title, 256);
            return wcsstr(title, L":other") != nullptr;
        });
        mouse(orb, center(bounds(orb)));
        await("选区变化后未显示重新选择提示", [&]{return IsWindowVisible(panel) && IsWindowVisible(editor);});
        require(source().empty() && !definition(), "选区变化后翻译了新文字或缓存旧文字");
        keys(browser, {VK_ESCAPE});
        closed();
        puts("通过：点击浮标前改变选区，不提交旧文或新文");
    }

    void toggleCycles(int count) const {
        for (int i = 0; i < count; ++i) {
            keys(browser, {VK_CONTROL, VK_MENU, toggle});
            await("快速开关未唤起", [&]{ return focused(); });
            if (!i) {
                // 每条外部路径都必须重新取到 hello，不能拿前一次的结果冒充成功。
                editKeys({VK_CONTROL, 'A'});
                editKeys({VK_DELETE});
                await("清空上轮原文失败", [&]{ return source().empty(); });
            }
            editKeys({VK_CONTROL, VK_MENU, toggle});
            closed();
            await("快速收起后未回到浏览器", [&]{ return GetForegroundWindow() == browser; });
        }
    }

    RECT prepareBrowser() const {
        ShowWindow(browser, SW_MAXIMIZE);
        SetForegroundWindow(browser);
        await("无法将独立 Edge 置于前台", [&]{ return GetForegroundWindow() == browser && IsZoomed(browser); });
        Sleep(650);
        RECT r = bounds(browser);
        mouse(browser, {r.left + (r.right - r.left) * 2 / 3, r.bottom - 90});
        await("浏览器选区未清除", [&]{ return pageState(false); });
        return locateHello(browser);
    }

    void secondMonitor() {
        struct Monitors { HMONITOR first; HMONITOR other; } monitors{MonitorFromWindow(browser, MONITOR_DEFAULTTONEAREST), nullptr};
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR h, HDC, LPRECT, LPARAM p) -> BOOL {
            auto& m = *reinterpret_cast<Monitors*>(p);
            if (h == m.first) return TRUE;
            m.other = h;
            return FALSE;
        }, reinterpret_cast<LPARAM>(&monitors));
        if (!monitors.other) { puts("跳过：未检测到第二块显示器"); return; }
        toggleCycles(1);
        MONITORINFO mi{sizeof(mi)};
        require(GetMonitorInfoW(monitors.other, &mi) != FALSE, "读取第二块显示器失败");
        ShowWindow(browser, SW_RESTORE);
        RECT r = mi.rcWork;
        require(SetWindowPos(browser, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER) != FALSE,
                "移动独立 Edge 到第二块显示器失败");
        RECT word = prepareBrowser();
        require(MonitorFromWindow(browser, MONITOR_DEFAULTTONEAREST) == monitors.other, "Edge 未切换屏幕");
        screenshotTest(word);
        puts("通过：第二块显示器框选、识别与面板定位");
    }
};

// 仅在独立交互验收中短暂注册尚未占用的热键；失败和成功都自动释放。
void hotkeyTests() {
    using namespace dandan;
    const auto modifiers = MOD_CONTROL | MOD_SHIFT | MOD_ALT | MOD_NOREPEAT;
    HWND owner = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    require(owner != nullptr, "无法创建热键测试窗口");
    struct Cleanup { HWND owner; ~Cleanup() { DestroyWindow(owner); } } cleanup{owner};
    std::array<HotKeyShortcut, 5> combinations{};
    size_t count = 0;
    for (unsigned int key = 'A'; key <= 'Z' && count < combinations.size(); ++key) {
        if (!RegisterHotKey(owner, 40, modifiers, key)) continue;
        UnregisterHotKey(owner, 40);
        combinations[count++] = {key, kModCtrl | kModShift | kModAlt};
    }
    require(count == combinations.size(), "没有可用的测试热键组");
    const auto [a,b,c,d,e] = combinations;
    HotKeyController hotkeys(owner);
    require(hotkeys.initialize(a,b,c) && hotkeys.apply(HotKeyAction::toggleInput,d), "首次注册或换键失败");
    require(RegisterHotKey(owner, 40, modifiers, a.vk) != 0, "更换后旧热键仍被占用");
    require(!hotkeys.replaceAll({e,a,c}), "使用已占用的组合仍然成功");
    require(RegisterHotKey(owner, 41, modifiers, e.vk) != 0, "事务失败后未释放临时组合");
    require(!RegisterHotKey(owner, 42, modifiers, d.vk) && !RegisterHotKey(owner, 43, modifiers, b.vk),
            "冲突未保留旧绑定");
    require(hotkeys.replaceAll({b,d,c}) && hotkeys.current(HotKeyAction::translateSelection) == d &&
            hotkeys.actionForId(0x4452) == HotKeyAction::toggleInput, "交换已注册组合时映射错误");
    puts("通过：更换热键、交换组合、冲突回滚及旧键释放");
}

void run(const fs::path& exe) {
    require(exe.is_absolute() && GetDriveTypeW(exe.root_path().c_str()) == DRIVE_FIXED &&
            !_wcsicmp(exe.filename().c_str(), L"Dandan.exe") && fs::is_regular_file(exe), "请传本机 Dandan.exe 绝对路径");
    requireNoInstance();
    hotkeyTests();
    Sandbox box;
    Desktop test;
    const auto fixture = box.root / L"fixture.html";
    writeFile(fixture, page);
    fs::create_directories(box.root / L"Dandan");
    writeFile(box.root / L"Dandan" / L"settings.json", test.settings());
    wchar_t programs[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"ProgramFiles(x86)", programs, MAX_PATH);
    require(n && n < MAX_PATH, "找不到 ProgramFiles(x86)");
    fs::path edge = fs::path(programs) / L"Microsoft/Edge/Application/msedge.exe";
    auto browser = box.launch(edge, L"--no-first-run --no-default-browser-check --disable-background-networking "
        L"--disable-component-update --disable-sync --disable-extensions --disable-background-mode "
        L"--host-resolver-rules=\"MAP * ~NOTFOUND\" --proxy-server=http://offline.invalid:1 "
        L"--start-maximized --user-data-dir=\"" + (box.root / L"Edge").wstring() +
        L"\" --new-window \"" + fixture.wstring() + L"\"");
    await("独立 Edge 未打开本机测试页", [&]{
        test.browser = findWindow(GetProcessId(browser.h), L"Chrome_WidgetWin_1");
        return test.browser && test.pageState(false);
    }, 15000);
    auto word = test.prepareBrowser();
    test.pageEsc(false);
    requireNoInstance();
    require(SetEnvironmentVariableW(L"APPDATA", box.root.c_str()) != FALSE, "无法隔离 APPDATA");
    auto process = box.launch(exe, L"--offline");
    test.app = GetProcessId(process.h);
    require(WaitForInputIdle(process.h, 6000) == 0, "Dandan 未完成初始化");
    await("未找到测试实例主窗口和原文框", [&]{
        test.panel = findWindow(test.app, L"DandanFloatingWindowClass", false);
        test.editor = findWindow(test.app, L"RICHEDIT50W", false);
        return test.panel && test.editor;
    });
    test.closed();
    test.editorTests(process.h);
    await("编辑器收起后浏览器未恢复焦点", [&]{ return GetForegroundWindow() == test.browser; });
    test.screenshotTest(word);
    test.toggleCycles(5);
    puts("通过：连续五次唤起和收起");
    test.rejectChangedSelection(word);
    test.selectionTest(test.prepareBrowser(), true);
    test.toggleCycles(1);
    test.selectionTest(test.prepareBrowser(), false);
    test.secondMonitor();

    auto second = box.launch(exe, L"--offline");
    exited(second.h, "重复启动的实例未正常退出");
    await("重复启动未唤起原实例", [&]{ return test.focused(); });
    Sleep(300);
    test.settingsTest();
    Sleep(300);
    RECT r = bounds(test.panel);
    const int dpi = GetDpiForWindow(test.panel);
    mouse(test.panel, {r.right - MulDiv(30, dpi, 96), r.bottom - MulDiv(15, dpi, 96)});
    exited(process.h, "点击底栏退出未正常结束原进程");
    puts("通过：重复运行唤起原实例，底栏退出正常结束进程");
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        require(argc == 2, "用法：desktop_tests.exe <本次构建的 Dandan.exe 绝对路径>");
        run(argv[1]);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "桌面验收失败：%s\n", e.what());
        return 1;
    }
}
