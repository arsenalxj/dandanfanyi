#include "../app/app_controller.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <shellapi.h>
#include <objbase.h>
#include <cstdio>

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR lpCmdLine, int /*nCmdShow*/) {
    // DPI PerMonitorV2 已在 app.manifest 声明，这里再显式兜底一次
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // 单实例互斥：避免多开实例抢占全局快捷键或托盘混乱
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\DandanTranslator.SingleInstanceMutex");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }

    // STA 初始化 COM（WIC、UIA、托盘等），后台线程自行初始化各自 COM/WinRT apartment
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool shouldUninitCom = SUCCEEDED(hrCom);

    int exitCode = 0;
    {
        dandan::AppController controller;
        if (!controller.initialize(hInstance)) {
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
