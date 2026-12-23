#include "../app/app_controller.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <shellapi.h>
#include <objbase.h>
#include <cstdio>
#include <string_view>

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR lpCmdLine, int /*nCmdShow*/) {
    // DPI PerMonitorV2 已在 app.manifest 声明，这里再显式兜底一次
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const std::wstring_view args = lpCmdLine ? lpCmdLine : L"";
    const bool offline = args == L"--offline";
    const bool startup = args == L"--startup";
    // 登录启动保持安静；手动重开则把显示请求交给现有实例。
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\DandanTranslator.SingleInstanceMutex");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        if (!startup) {
            // 连续双击时首个进程可能尚未创建窗口。
            HWND existing = nullptr;
            const auto deadline = GetTickCount64() + 2000;
            while (!(existing = FindWindowW(L"DandanFloatingWindowClass", nullptr)) && GetTickCount64() < deadline) Sleep(30);
            DWORD pid = 0;
            if (existing) GetWindowThreadProcessId(existing, &pid);
            if (pid) AllowSetForegroundWindow(pid);
            if (!existing || !PostMessageW(existing, dandan::kMsgShowExisting, 0, 0)) {
                MessageBoxW(nullptr, L"蛋蛋翻译已在运行，请从系统托盘打开。", L"蛋蛋翻译", MB_OK | MB_ICONINFORMATION);
            }
        }
        return 0;
    }

    // STA 初始化 COM（WIC、UIA、托盘等），后台线程自行初始化各自 COM/WinRT apartment
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool shouldUninitCom = SUCCEEDED(hrCom);

    int exitCode = 0;
    {
        dandan::AppController controller;
        if (!controller.initialize(hInstance, offline)) {
            DWORD err = GetLastError();
            wchar_t msg[256]{};
            swprintf_s(msg, L"蛋蛋翻译启动失败（窗口初始化未通过，系统错误码 %lu / 0x%lX）。", err, err);
            MessageBoxW(nullptr, msg, L"蛋蛋翻译", MB_OK | MB_ICONERROR);
            exitCode = 1;
        } else {
            controller.runMessageLoop();
        }
    }

    if (shouldUninitCom) CoUninitialize();
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    (void)lpCmdLine;
    return exitCode;
}
