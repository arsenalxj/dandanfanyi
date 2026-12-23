#pragma once
// Win32 平台基础服务接口（供 settings/services 实现与主程序调用）
#include <windows.h>
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "../core/core.hpp"

namespace dandan {

struct LookupResult {
    enum class Status { definition, notFound, unavailable };
    Status status = Status::unavailable;
    std::string text; // UTF-8 释义文本
};

// 只读 ECDICT SQLite 查询（动态加载系统 winsqlite3.dll），非线程安全，统一在主线程调用
class LocalDictionary {
public:
    LocalDictionary();
    ~LocalDictionary();
    LocalDictionary(const LocalDictionary&) = delete;
    LocalDictionary& operator=(const LocalDictionary&) = delete;

    LookupResult query(const std::string& term, const std::wstring& dbPath);
    void close();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct Credentials {
    std::string alibabaAccessKeyID;
    std::string alibabaAccessKeySecret;
    std::string qwenAPIKey;
};

// Windows Credential Manager（单条 generic credential 存 UTF-8 JSON，原子读写）
class CredentialStore {
public:
    // 成功返回 true：存在凭据则填充 creds，从未保存过则 creds 置空且返回 true；读取异常返回 false 并填 error
    bool load(Credentials& creds, std::string& error);
    // 保存全部字段；若三字段全空则删除条目
    bool save(const Credentials& creds, std::string& error);
};

// 非敏感偏好设置（绝不存密钥、原文、译文）：%APPDATA%\Dandan\settings.json 原子写入
class SettingsStore {
public:
    SettingsStore();
    void load();
    std::wstring filePath() const { return path_; }

    bool pinOnDrag() const { return pinOnDrag_; }
    bool setPinOnDrag(bool v) { return update(pinOnDrag_, v); }
    bool instantDict() const { return instantDict_; }
    bool setInstantDict(bool v) { return update(instantDict_, v); }
    bool floatingOrbEnabled() const { return floatingOrbEnabled_; }
    bool setFloatingOrbEnabled(bool v) { return update(floatingOrbEnabled_, v); }
    bool privacyNoticeShown() const { return privacyNoticeShown_; }
    bool setPrivacyNoticeShown(bool v) { return update(privacyNoticeShown_, v); }

    const std::vector<ExcludedApp>& excludedApps() const { return excluded_; }
    bool addExcluded(const ExcludedApp& app);
    bool removeExcluded(const std::string& id);
    // exeName 为进程文件名（可带路径，内部取文件名并转小写比较）；自身 Dandan.exe 永远视为排除
    bool isExcluded(const std::wstring& processPathOrName) const;

    HotKeyShortcut hotkey(HotKeyAction action) const;
    bool setHotkeys(const std::array<HotKeyShortcut, 3>& shortcuts);

private:
    bool save() const;
    bool update(bool& field, bool value);
    std::wstring path_;
    bool pinOnDrag_ = true;
    bool instantDict_ = true;
    bool floatingOrbEnabled_ = false;
    bool privacyNoticeShown_ = false;
    std::vector<ExcludedApp> excluded_ = defaultExcludedApps();
    HotKeyShortcut toggle_ = HotKeyShortcut::defaultFor(HotKeyAction::toggleInput);
    HotKeyShortcut selection_ = HotKeyShortcut::defaultFor(HotKeyAction::translateSelection);
    HotKeyShortcut screenshot_ = HotKeyShortcut::defaultFor(HotKeyAction::translateScreenshot);
};

// 登录时启动（HKCU Run 注册表）
class LoginItem {
public:
    bool isEnabled() const;
    bool setEnabled(bool enabled, std::wstring& error);
};

// WinHTTP 请求句柄：cancel() 可从主线程调用中止后台阻塞请求；析构自动取消
class WinHttpRequest {
public:
    struct State; // 放 public 允许内部辅助函数按类型引用（字段仍封装在 cpp 内）
    void cancel();
private:
    friend class WinHttpClient;
    std::shared_ptr<State> state_;
};

// 回调保证通过构造传入的 poster 投递到主线程执行，且最多回调一次。
// 上层通过句柄析构/cancel 并核对请求 token 丢弃过期回调。
using MainThreadPoster = std::function<void(std::function<void()>)>;

class WinHttpClient {
public:
    explicit WinHttpClient(MainThreadPoster poster);
    ~WinHttpClient(); // 关闭主会话句柄（内部以 shared_ptr 保活到后台线程全部结束）
    WinHttpClient(const WinHttpClient&) = delete;

    std::shared_ptr<WinHttpRequest> send(const HttpRequestSpec& req,
                                         std::function<void(int httpStatus, const std::string& body,
                                                           bool cancelled, bool timedOut, bool networkError)> callback);
private:
    MainThreadPoster poster_;
    std::shared_ptr<void> sessionHandle_; // HINTERNET shared_ptr 管理，后台请求共享同一保活引用
};

} // namespace dandan
