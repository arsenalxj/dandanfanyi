// 不触碰用户偏好、剪贴板和凭据；通过实际 DirectWrite 布局测试可见操作。
#include "ui/views.hpp"
#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace dandan;
namespace fs = std::filesystem;

namespace {
void require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct TemporarySettings {
    fs::path dir = fs::temp_directory_path() / (L"DandanPreferences-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    TemporarySettings() {
        require(fs::create_directory(dir) && SetEnvironmentVariableW(L"APPDATA", dir.c_str()), "无法隔离偏好目录");
    }
    ~TemporarySettings() { std::error_code ec; fs::remove_all(dir, ec); }
};

void preferences() {
    TemporarySettings temp;
    SettingsStore store;
    const bool old = store.instantDict();
    require(store.setInstantDict(!old) && SettingsStore().instantDict() == !old, "本地设置未持久化");
    const auto path = store.filePath();
    HANDLE lock = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    require(lock != INVALID_HANDLE_VALUE, "无法锁定测试配置");
    const bool rejected = !store.setInstantDict(old) && !store.setPrivacyNoticeShown(true) &&
                          !store.addExcluded({"test.exe", "Test"});
    CloseHandle(lock);
    require(rejected && store.instantDict() == !old && !store.privacyNoticeShown() && !store.isExcluded(L"test.exe"),
            "无法替换配置文件时内存状态也必须回滚");
    require(!fs::exists(path + L".tmp") && SettingsStore().instantDict() == !old, "旧设置被覆盖或临时文件残留");
    require(store.addExcluded({"test.exe", "Test"}) && SettingsStore().isExcluded(L"test.exe"), "写入失败后不能正常恢复");
}

void click(auto& view, float x, float y) {
    view.onMouse(1, x, y, 0, motion::nowSeconds());
    view.onMouse(2, x, y, 0, motion::nowSeconds());
}

void resultActions(Canvas& canvas) {
    MainView view;
    auto& m = view.model;
    m.sourceText = L"hello";
    m.primary = Output{1, 1, OutputSource::machine, "first line\nsecond line"};
    m.primaryCurrent = true;
    m.ai = Output{2, 1, OutputSource::ai, "另一栏"};
    m.aiVisible = m.aiCurrent = true;
    std::wstring copied;
    view.callbacks.onCopy = [&](const std::wstring& text) { copied = text; return true; };
    const auto height = view.layout(canvas, motion::nowSeconds());
    click(view, 388, 201);
    require(copied == L"first line\nsecond line", "点击复制未取得主译文");
    copied.clear();
    for (int y = 220; y < height - 31; ++y) {
        if (view.tooltipAt(388, static_cast<float>(y)).find(L"复制完整 AI") != std::wstring::npos) {
            click(view, 388, static_cast<float>(y));
            break;
        }
    }
    require(copied == L"另一栏", "AI 复制串栏");
    view.onMouse(1, 270, 244, 0, 1);
    view.onMouse(0, 16, 223, 0, 1);
    view.onMouse(2, 16, 223, 0, 1);
    require(view.copySelection() && copied == L"first line\nsecond line", "跨行反向选择复制有误");
    view.onMouse(1, 16, 223, 0, 1);
    view.onMouse(2, 42, 223, 0, 1);
    require(view.copySelection() && !copied.empty() && copied.size() < 10 && std::wstring_view(L"first line").starts_with(copied), "部分复制未按字形命中");
    m.primaryCurrent = false;
    view.layout(canvas, 1);
    copied.clear();
    require(!view.copySelection(), "新任务保留了过期选区");
    click(view, 388, 201);
    require(copied.empty(), "过期译文仍可点击复制");
}

void confirmationAndSettings(Canvas& canvas) {
    MainView view;
    auto& m = view.model;
    m.sourceText = L"A sentence that needs machine translation.";
    m.pendingConfirmation = true;
    m.compactExternal = true;
    m.detailBanner = L"确认后才发送";
    m.statusColorKind = 2;
    int requests = 0, confirmed = 0;
    view.callbacks.onPrimaryTranslate = view.callbacks.onQwenTranslate = [&] { ++requests; };
    view.callbacks.onStatusAction = [&] { ++confirmed; };
    auto height = view.layout(canvas, 0);
    click(view, 50, 95);
    require(confirmed == 1 && requests == 0, "首次操作绕过联网确认");
    m.confirmAi = true;
    view.layout(canvas, 0);
    require(view.tooltipAt(50, 95).find(L"AI") != std::wstring::npos, "AI 二次确认没有明确服务");
    click(view, 50, 95);
    require(confirmed == 2 && requests == 0, "确认 AI 操作触发其他请求");
    int quit = 0, shortcuts = 0;
    view.callbacks.onQuit = [&] { ++quit; };
    view.callbacks.onOpenShortcutSettings = [&] { ++shortcuts; };
    view.onMouse(1, 35, height-15, 0, 1);
    view.onMouse(2, 390, height-15, 0, 1);
    require(!quit && !shortcuts, "跨控件释放误退出");
    click(view, 35, height-15);
    click(view, 390, height-15);
    require(quit == 1 && shortcuts == 1, "底栏链接未生效");

    SettingsView settings;
    settings.model.credsReady = true;
    settings.model.credsLoading = false;
    int removals = 0;
    settings.callbacks.onCredRequestRemoval = [&](int service) { if (service == 0) ++removals; };
    settings.setTab(2, false, 0);
    settings.layout(canvas, 460, 0);
    click(settings, 390, 198);
    require(!removals, "未配置的服务误触移除");
    settings.model.savedCreds.alibabaAccessKeyID = "local-test";
    settings.layout(canvas, 460, 0);
    click(settings, 390, 198);
    require(removals == 1, "可移除的服务没有进入二次确认");
}
} // namespace

int main() {
    try {
        preferences();
        Canvas canvas;
        resultActions(canvas);
        confirmationAndSettings(canvas);
        std::cout << "Windows 组件回归通过：配置写入失败、双栏复制、反向选区、过期结果、首次确认、禁用移除与底栏\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
