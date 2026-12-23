#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <wincred.h>
#include <winhttp.h>
#include <shlobj.h>

#include "services.hpp"

#include <atomic>
#include <mutex>
#include <thread>
#include <utility>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "winhttp.lib")

namespace dandan {
namespace {

constexpr int kSqliteOk = 0;
constexpr int kSqliteRow = 100;
constexpr int kSqliteDone = 101;
constexpr int kSqliteText = 3;
constexpr int kSqliteOpenReadOnly = 0x1;
constexpr int kSqliteOpenNoMutex = 0x8000;

std::string normalizeLookupKey(const std::string& raw) {
    std::string key = lowerAscii(trim(raw));
    replaceAll(key, "\xE2\x80\x99", "'");
    return key;
}

} // namespace

// ==================== LocalDictionary ====================

struct LocalDictionary::Impl {
    // SQLite 在 Windows 上使用 __cdecl，因此函数指针不写 WINAPI
    using fn_open_v2 = int(*)(const char*, void**, int, const char*);
    using fn_close = int(*)(void*);
    using fn_prepare_v2 = int(*)(void*, const char*, int, void**, const char**);
    using fn_step = int(*)(void*);
    using fn_column_type = int(*)(void*, int);
    using fn_column_int = int(*)(void*, int);
    using fn_column_text = const unsigned char*(*)(void*, int);
    using fn_bind_text = int(*)(void*, int, const char*, int, void(*)(void*));
    using fn_reset = int(*)(void*);
    using fn_clear_bindings = int(*)(void*);
    using fn_finalize = int(*)(void*);
    using fn_exec = int(*)(void*, const char*, void*, void*, char**);

    HMODULE dll = nullptr;
    bool available = false;
    fn_open_v2 open_v2 = nullptr;
    fn_close close_db = nullptr;
    fn_prepare_v2 prepare_v2 = nullptr;
    fn_step step = nullptr;
    fn_column_type column_type = nullptr;
    fn_column_int column_int = nullptr;
    fn_column_text column_text = nullptr;
    fn_bind_text bind_text = nullptr;
    fn_reset reset = nullptr;
    fn_clear_bindings clear_bindings = nullptr;
    fn_finalize finalize = nullptr;
    fn_exec exec = nullptr;

    void* db = nullptr;
    void* stmt = nullptr;
    std::wstring cachedPath;

    struct Entry {
        std::string word;
        std::string phonetic;
        std::string translation;
        std::string exchange;

        std::string displayText() const {
            std::string heading = phonetic.empty() ? word : (word + "  /" + phonetic + "/");
            std::string tr = translation;
            replaceAll(tr, "\\n", "\n");
            return heading + "\n" + tr;
        }
    };

    Impl() {
        dll = LoadLibraryW(L"winsqlite3.dll");
        if (!dll) return;
        open_v2 = reinterpret_cast<fn_open_v2>(GetProcAddress(dll, "sqlite3_open_v2"));
        close_db = reinterpret_cast<fn_close>(GetProcAddress(dll, "sqlite3_close"));
        prepare_v2 = reinterpret_cast<fn_prepare_v2>(GetProcAddress(dll, "sqlite3_prepare_v2"));
        step = reinterpret_cast<fn_step>(GetProcAddress(dll, "sqlite3_step"));
        column_type = reinterpret_cast<fn_column_type>(GetProcAddress(dll, "sqlite3_column_type"));
        column_int = reinterpret_cast<fn_column_int>(GetProcAddress(dll, "sqlite3_column_int"));
        column_text = reinterpret_cast<fn_column_text>(GetProcAddress(dll, "sqlite3_column_text"));
        bind_text = reinterpret_cast<fn_bind_text>(GetProcAddress(dll, "sqlite3_bind_text"));
        reset = reinterpret_cast<fn_reset>(GetProcAddress(dll, "sqlite3_reset"));
        clear_bindings = reinterpret_cast<fn_clear_bindings>(GetProcAddress(dll, "sqlite3_clear_bindings"));
        finalize = reinterpret_cast<fn_finalize>(GetProcAddress(dll, "sqlite3_finalize"));
        exec = reinterpret_cast<fn_exec>(GetProcAddress(dll, "sqlite3_exec"));
        available = open_v2 && close_db && prepare_v2 && step && column_type && column_int &&
                    column_text && bind_text && reset && clear_bindings && finalize && exec;
    }

    ~Impl() {
        close();
        if (dll) FreeLibrary(dll);
        dll = nullptr;
    }

    void close() {
        if (stmt && finalize) {
            finalize(stmt);
        }
        stmt = nullptr;
        if (db && close_db) {
            close_db(db);
        }
        db = nullptr;
        cachedPath.clear();
    }

    bool ensureConnection(const std::wstring& dbPath) {
        if (!available) return false;
        if (db && stmt && cachedPath == dbPath) return true;
        close();

        std::string utf8Path = wideToUtf8(dbPath);
        void* newDb = nullptr;
        if (open_v2(utf8Path.c_str(), &newDb, kSqliteOpenReadOnly | kSqliteOpenNoMutex, nullptr) != kSqliteOk || !newDb) {
            if (newDb) close_db(newDb);
            return false;
        }
        db = newDb;

        void* versionStmt = nullptr;
        bool versionOk = (prepare_v2(db, "PRAGMA user_version", -1, &versionStmt, nullptr) == kSqliteOk) &&
                         (step(versionStmt) == kSqliteRow) &&
                         (column_int(versionStmt, 0) == 1);
        if (versionStmt) finalize(versionStmt);
        if (!versionOk) {
            close();
            return false;
        }

        if (exec(db, "PRAGMA cache_size = -2000;", nullptr, nullptr, nullptr) != kSqliteOk) {
            close();
            return false;
        }

        void* newStmt = nullptr;
        if (prepare_v2(db, "SELECT word, phonetic, translation, exchange FROM entries WHERE word = ?",
                       -1, &newStmt, nullptr) != kSqliteOk || !newStmt) {
            if (newStmt) finalize(newStmt);
            close();
            return false;
        }
        stmt = newStmt;
        cachedPath = dbPath;
        return true;
    }

    // 返回值：true 表示查询过程正常（found 指示是否命中）；false 表示数据库读取异常需重连
    bool queryOne(const std::string& key, Entry& out, bool& found) {
        found = false;
        if (!stmt) return false;
        reset(stmt);
        clear_bindings(stmt);

        bool ok = true;
        if (bind_text(stmt, 1, key.c_str(), -1, nullptr) != kSqliteOk) {
            ok = false;
        } else {
            int rc = step(stmt);
            if (rc == kSqliteDone) {
                found = false;
            } else if (rc == kSqliteRow) {
                if (column_type(stmt, 0) != kSqliteText ||
                    column_type(stmt, 1) != kSqliteText ||
                    column_type(stmt, 2) != kSqliteText ||
                    column_type(stmt, 3) != kSqliteText) {
                    ok = false;
                } else {
                    auto col = [this](int i) -> std::string {
                        const unsigned char* p = column_text(stmt, i);
                        return p ? reinterpret_cast<const char*>(p) : std::string();
                    };
                    out.word = col(0);
                    out.phonetic = col(1);
                    out.translation = col(2);
                    out.exchange = col(3);
                    found = true;
                }
            } else {
                ok = false;
            }
        }

        reset(stmt);
        clear_bindings(stmt);
        return ok;
    }
};

LocalDictionary::LocalDictionary() = default;
LocalDictionary::~LocalDictionary() = default;

void LocalDictionary::close() {
    if (impl_) impl_->close();
}

LookupResult LocalDictionary::query(const std::string& term, const std::wstring& dbPath) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    Impl& impl = *impl_;
    if (!impl.available || !impl.ensureConnection(dbPath)) {
        return {LookupResult::Status::unavailable, {}};
    }

    std::string key = normalizeLookupKey(term);
    Impl::Entry entry;
    bool found = false;
    if (!impl.queryOne(key, entry, found)) {
        impl.close();
        return {LookupResult::Status::unavailable, {}};
    }
    if (!found || trim(entry.translation).empty()) {
        return {LookupResult::Status::notFound, {}};
    }

    std::string text = entry.displayText();
    std::string lemma;
    size_t pos = 0;
    while (pos <= entry.exchange.size()) {
        size_t slash = entry.exchange.find('/', pos);
        std::string seg = entry.exchange.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if (seg.rfind("0:", 0) == 0) {
            lemma = normalizeLookupKey(seg.substr(2));
            break;
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }

    if (!lemma.empty() && lemma != key) {
        Impl::Entry base;
        bool baseFound = false;
        if (!impl.queryOne(lemma, base, baseFound)) {
            impl.close();
            return {LookupResult::Status::unavailable, {}};
        }
        if (baseFound && !trim(base.translation).empty()) {
            text += "\n\n原形释义 · " + base.displayText();
        }
    }

    return {LookupResult::Status::definition, std::move(text)};
}

// ==================== CredentialStore ====================

namespace {
constexpr LPCWSTR kCredentialTarget = L"Dandan/Credentials";

std::string jsonStringField(const json::Value& obj, const std::string& key) {
    if (obj.type != json::Value::Type::Object) return {};
    const auto& v = obj.at(key);
    return v.type == json::Value::Type::String ? v.str : std::string();
}
} // namespace

bool CredentialStore::load(Credentials& creds, std::string& error) {
    error.clear();
    PCREDENTIALW raw = nullptr;
    if (!CredReadW(kCredentialTarget, CRED_TYPE_GENERIC, 0, &raw)) {
        DWORD err = GetLastError();
        if (err == ERROR_NOT_FOUND) {
            creds = {};
            return true;
        }
        error = "读取本机凭据失败（错误码 " + std::to_string(err) + "）";
        return false;
    }

    std::string payload;
    if (raw->CredentialBlobSize > 0 && raw->CredentialBlob != nullptr) {
        payload.assign(reinterpret_cast<const char*>(raw->CredentialBlob), raw->CredentialBlobSize);
    }
    CredFree(raw);

    auto parsed = json::parse(payload);
    if (!parsed || parsed->type != json::Value::Type::Object) {
        error = "凭据格式损坏，请重新保存";
        return false;
    }

    creds.alibabaAccessKeyID = jsonStringField(*parsed, "ak");
    creds.alibabaAccessKeySecret = jsonStringField(*parsed, "sk");
    creds.qwenAPIKey = jsonStringField(*parsed, "qk");
    return true;
}

bool CredentialStore::save(const Credentials& creds, std::string& error) {
    error.clear();
    if (creds.alibabaAccessKeyID.empty() && creds.alibabaAccessKeySecret.empty() && creds.qwenAPIKey.empty()) {
        if (CredDeleteW(kCredentialTarget, CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND) {
            return true;
        }
        DWORD err = GetLastError();
        error = "删除本机凭据失败（错误码 " + std::to_string(err) + "）";
        return false;
    }

    std::string payload = "{\"ak\":\"" + jsonEscape(creds.alibabaAccessKeyID) +
                          "\",\"sk\":\"" + jsonEscape(creds.alibabaAccessKeySecret) +
                          "\",\"qk\":\"" + jsonEscape(creds.qwenAPIKey) + "\"}";
    CREDENTIALW cred{};
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = const_cast<LPWSTR>(kCredentialTarget);
    cred.CredentialBlobSize = static_cast<DWORD>(payload.size());
    cred.CredentialBlob = payload.empty() ? nullptr : reinterpret_cast<LPBYTE>(payload.data());
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if (!CredWriteW(&cred, 0)) {
        DWORD err = GetLastError();
        error = "保存本机凭据失败（错误码 " + std::to_string(err) + "）";
        return false;
    }
    return true;
}

// ==================== SettingsStore ====================

namespace {
std::wstring settingsDirectoryOf(const std::wstring& filePath) {
    size_t pos = filePath.find_last_of(L"\\");
    return pos == std::wstring::npos ? L"." : filePath.substr(0, pos);
}

bool readWholeFile(const std::wstring& path, std::string& content) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    content.clear();
    char buf[8192];
    bool ok = true;
    for (;;) {
        DWORD readBytes = 0;
        if (!ReadFile(h, buf, sizeof(buf), &readBytes, nullptr)) {
            ok = false;
            break;
        }
        if (readBytes == 0) break;
        content.append(buf, readBytes);
    }
    CloseHandle(h);
    return ok;
}
} // namespace

SettingsStore::SettingsStore() {
    std::vector<wchar_t> appData(32768, L'\0');
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appData.data(), static_cast<DWORD>(appData.size()));
    if (n > 0 && n < appData.size()) {
        path_ = std::wstring(appData.data(), n) + L"\\Dandan\\settings.json";
    } else {
        std::vector<wchar_t> modPath(32768, L'\0');
        DWORD m = GetModuleFileNameW(nullptr, modPath.data(), static_cast<DWORD>(modPath.size()));
        std::wstring dir = (m > 0 && m < modPath.size()) ? std::wstring(modPath.data(), m) : L".";
        size_t pos = dir.find_last_of(L"\\/");
        if (pos != std::wstring::npos) dir = dir.substr(0, pos);
        path_ = dir + L"\\settings.json";
    }
    load();
}

void SettingsStore::load() {
    pinOnDrag_ = true;
    instantDict_ = true;
    floatingOrbEnabled_ = false;
    privacyNoticeShown_ = false;
    excluded_ = defaultExcludedApps();
    toggle_ = HotKeyShortcut::defaultFor(HotKeyAction::toggleInput);
    selection_ = HotKeyShortcut::defaultFor(HotKeyAction::translateSelection);
    screenshot_ = HotKeyShortcut::defaultFor(HotKeyAction::translateScreenshot);

    std::string content;
    if (!readWholeFile(path_, content) || content.empty()) return;
    auto root = json::parse(content);
    if (!root || root->type != json::Value::Type::Object) return;

    auto readBool = [&](const char* key, bool& target) {
        const auto& v = root->at(key);
        if (v.type == json::Value::Type::Bool) target = v.boolean;
    };
    readBool("pinOnDrag", pinOnDrag_);
    readBool("instantDict", instantDict_);
    readBool("floatingOrbEnabled", floatingOrbEnabled_);
    readBool("privacyNoticeShown", privacyNoticeShown_);

    if (root->has("excludedApps") && root->at("excludedApps").type == json::Value::Type::Array) {
        std::vector<ExcludedApp> apps;
        for (const auto& item : root->at("excludedApps").arr) {
            if (item.type != json::Value::Type::Object) continue;
            std::string id = lowerAscii(jsonStringField(item, "id"));
            std::string name = jsonStringField(item, "name");
            if (!id.empty()) apps.push_back({std::move(id), std::move(name)});
        }
        excluded_ = std::move(apps);
    }

    auto readHotkey = [&](const char* key, HotKeyShortcut& target) {
        const auto& obj = root->at(key);
        if (obj.type != json::Value::Type::Object) return;
        const auto& vk = obj.at("vk");
        const auto& mods = obj.at("mods");
        if (vk.type != json::Value::Type::Number || mods.type != json::Value::Type::Number) return;
        if (vk.number < 0 || mods.number < 0 || vk.number > 4294967295.0 || mods.number > 4294967295.0) return;
        HotKeyShortcut hk{static_cast<uint32_t>(vk.number), static_cast<uint32_t>(mods.number)};
        if (hk.isValid()) target = hk;
    };
    readHotkey("hkToggle", toggle_);
    readHotkey("hkSelection", selection_);
    readHotkey("hkScreenshot", screenshot_);
}

bool SettingsStore::save() const {
    std::string jsonText = "{";
    jsonText += "\"pinOnDrag\":" + std::string(pinOnDrag_ ? "true" : "false") + ",";
    jsonText += "\"instantDict\":" + std::string(instantDict_ ? "true" : "false") + ",";
    jsonText += "\"floatingOrbEnabled\":" + std::string(floatingOrbEnabled_ ? "true" : "false") + ",";
    jsonText += "\"privacyNoticeShown\":" + std::string(privacyNoticeShown_ ? "true" : "false") + ",";
    jsonText += "\"excludedApps\":[";
    for (size_t i = 0; i < excluded_.size(); ++i) {
        if (i > 0) jsonText += ",";
        jsonText += "{\"id\":\"" + jsonEscape(excluded_[i].id) + "\",\"name\":\"" +
                    jsonEscape(excluded_[i].name) + "\"}";
    }
    jsonText += "],";
    auto hkJson = [](const HotKeyShortcut& hk) {
        return std::string("{\"vk\":") + std::to_string(hk.vk) + ",\"mods\":" +
               std::to_string(hk.modifiers) + "}";
    };
    jsonText += "\"hkToggle\":" + hkJson(toggle_) + ",";
    jsonText += "\"hkSelection\":" + hkJson(selection_) + ",";
    jsonText += "\"hkScreenshot\":" + hkJson(screenshot_) + "}";

    std::wstring dir = settingsDirectoryOf(path_);
    CreateDirectoryW(dir.c_str(), nullptr);

    std::wstring tmpPath = path_ + L".tmp";
    HANDLE h = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    size_t written = 0;
    bool ok = true;
    while (written < jsonText.size()) {
        DWORD chunk = 0;
        DWORD toWrite = static_cast<DWORD>(jsonText.size() - written);
        if (!WriteFile(h, jsonText.data() + written, toWrite, &chunk, nullptr) || chunk == 0) {
            ok = false;
            break;
        }
        written += chunk;
    }
    if (!CloseHandle(h)) ok = false;
    if (ok && MoveFileExW(tmpPath.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(tmpPath.c_str());
    return false;
}

bool SettingsStore::update(bool& field, bool value) {
    if (field == value) return true;
    field = value;
    if (save()) return true;
    field = !value;
    return false;
}

bool SettingsStore::addExcluded(const ExcludedApp& app) {
    std::string id = lowerAscii(app.id);
    if (id.empty()) return false;
    for (const auto& existing : excluded_) if (existing.id == id) return true;
    excluded_.push_back({std::move(id), app.name});
    if (save()) return true;
    excluded_.pop_back();
    return false;
}

bool SettingsStore::removeExcluded(const std::string& id) {
    std::string target = lowerAscii(id);
    if (target == "dandan.exe") return false;
    for (auto it = excluded_.begin(); it != excluded_.end(); ++it) {
        if (it->id != target) continue;
        auto saved = std::move(*it);
        auto next = excluded_.erase(it);
        if (save()) return true;
        excluded_.insert(next, std::move(saved));
        return false;
    }
    return true;
}

bool SettingsStore::isExcluded(const std::wstring& processPathOrName) const {
    size_t pos = processPathOrName.find_last_of(L"\\/");
    std::wstring fileName = pos == std::wstring::npos ? processPathOrName : processPathOrName.substr(pos + 1);
    std::string lowerName = lowerAscii(wideToUtf8(fileName));
    if (lowerName == "dandan.exe") return true;
    for (const auto& app : excluded_) {
        if (lowerAscii(app.id) == lowerName) return true;
    }
    return false;
}

HotKeyShortcut SettingsStore::hotkey(HotKeyAction action) const {
    switch (static_cast<int>(action)) {
        case 0: return toggle_;
        case 1: return selection_;
        default: return screenshot_;
    }
}

bool SettingsStore::setHotkeys(const std::array<HotKeyShortcut, 3>& shortcuts) {
    const auto old = std::array{toggle_, selection_, screenshot_};
    toggle_ = shortcuts[0];
    selection_ = shortcuts[1];
    screenshot_ = shortcuts[2];
    if (save()) return true;
    toggle_ = old[0];
    selection_ = old[1];
    screenshot_ = old[2];
    return false;
}

// ==================== LoginItem ====================

namespace {
constexpr wchar_t kRunSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"DandanTranslator";
}

bool LoginItem::isEnabled() const {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunSubKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    wchar_t buffer[2048]{};
    DWORD size = sizeof(buffer);
    DWORD type = 0;
    LONG rc = RegQueryValueExW(key, kRunValueName, nullptr, &type, reinterpret_cast<LPBYTE>(buffer), &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) return false;
    if (type != REG_SZ && type != REG_EXPAND_SZ) return false;
    size_t chars = size / sizeof(wchar_t);
    return chars > 0 && buffer[0] != L'\0';
}

bool LoginItem::setEnabled(bool enabled, std::wstring& error) {
    error.clear();
    if (!enabled) {
        HKEY key = nullptr;
        LONG openRc = RegOpenKeyExW(HKEY_CURRENT_USER, kRunSubKey, 0, KEY_SET_VALUE, &key);
        if (openRc == ERROR_FILE_NOT_FOUND) return true;
        if (openRc != ERROR_SUCCESS) {
            error = L"关闭登录启动失败（错误码 " + std::to_wstring(openRc) + L"）";
            return false;
        }
        LONG delRc = RegDeleteValueW(key, kRunValueName);
        RegCloseKey(key);
        if (delRc != ERROR_SUCCESS && delRc != ERROR_FILE_NOT_FOUND) {
            error = L"关闭登录启动失败（错误码 " + std::to_wstring(delRc) + L"）";
            return false;
        }
        return true;
    }

    std::vector<wchar_t> exe(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (n == 0 || n >= exe.size()) {
        error = L"获取程序路径失败（错误码 " + std::to_wstring(GetLastError()) + L"）";
        return false;
    }
    std::wstring data = L"\"" + std::wstring(exe.data(), n) + L"\" --startup";
    LONG rc = RegSetKeyValueW(HKEY_CURRENT_USER, kRunSubKey, kRunValueName, REG_SZ,
                             data.c_str(), static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
    if (rc != ERROR_SUCCESS) {
        error = L"开启登录启动失败（错误码 " + std::to_wstring(rc) + L"）";
        return false;
    }
    return true;
}

// ==================== WinHttpClient / WinHttpRequest ====================

struct WinHttpRequest::State {
    std::mutex mutex;
    HINTERNET hRequest = nullptr;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> callbackSent{false};
    std::function<void(bool cancelled, bool timedOut, bool networkError, int status, std::string body)> deliver;
};

namespace {
void closeStateRequest(const std::shared_ptr<WinHttpRequest::State>& state) {
    HINTERNET h = nullptr;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        h = state->hRequest;
        state->hRequest = nullptr;
    }
    if (h) WinHttpCloseHandle(h);
}
} // namespace

void WinHttpRequest::cancel() {
    auto state = state_;
    if (!state) return;
    state->cancelled.store(true);
    closeStateRequest(state);
    if (state->deliver) state->deliver(true, false, false, 0, std::string());
}

WinHttpClient::WinHttpClient(MainThreadPoster poster) : poster_(std::move(poster)) {
    HINTERNET session = WinHttpOpen(L"DandanTranslator/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    sessionHandle_ = std::shared_ptr<void>(static_cast<void*>(session), [](void* p) {
        if (p) WinHttpCloseHandle(static_cast<HINTERNET>(p));
    });
}

WinHttpClient::~WinHttpClient() {
    sessionHandle_.reset();
}

std::shared_ptr<WinHttpRequest> WinHttpClient::send(
    const HttpRequestSpec& req,
    std::function<void(int httpStatus, const std::string& body,
                       bool cancelled, bool timedOut, bool networkError)> callback) {
    auto state = std::make_shared<WinHttpRequest::State>();
    MainThreadPoster poster = poster_; // 拷贝投递器，后台线程绝不捕获 this

    state->deliver = [weak = std::weak_ptr<WinHttpRequest::State>(state), cb = std::move(callback),
                      poster](bool cancelled, bool timedOut, bool networkError, int status,
                              std::string body) mutable {
        auto s = weak.lock();
        if (!s) return;
        bool expected = false;
        if (!s->callbackSent.compare_exchange_strong(expected, true)) return;
        if (poster) {
            poster([cb, status, body = std::move(body), cancelled, timedOut, networkError]() mutable {
                cb(status, body, cancelled, timedOut, networkError);
            });
        }
    };

    // 自定义 deleter 保证外部最后一个 shared_ptr<WinHttpRequest> 释放时立即触发 cancel
    auto handle = std::shared_ptr<WinHttpRequest>(new WinHttpRequest(), [](WinHttpRequest* p) {
        if (p) {
            p->cancel();
            delete p;
        }
    });
    handle->state_ = state;

    std::shared_ptr<void> session = sessionHandle_;
    if (!session) {
        state->deliver(false, false, true, 0, std::string());
        return handle;
    }

    std::thread([state, req, session]() {
        HINTERNET hSession = static_cast<HINTERNET>(session.get());
        HINTERNET hConnect = nullptr;
        auto closeConnect = [&]() {
            if (hConnect) {
                WinHttpCloseHandle(hConnect);
                hConnect = nullptr;
            }
        };
        auto fail = [&](bool cancelledAlreadyHandled, bool timedOut) {
            closeStateRequest(state);
            closeConnect();
            if (state->cancelled.load() || cancelledAlreadyHandled) return;
            if (timedOut) state->deliver(false, true, false, 0, std::string());
            else state->deliver(false, false, true, 0, std::string());
        };

        try {
            hConnect = WinHttpConnect(hSession, req.host.c_str(), req.port, 0);
            if (!hConnect) {
                fail(false, false);
                return;
            }

            std::wstring methodW = utf8ToWide(req.method);
            DWORD flags = req.secure ? WINHTTP_FLAG_SECURE : 0;
            HINTERNET hReq = WinHttpOpenRequest(hConnect, methodW.c_str(), req.pathAndQuery.c_str(),
                                                nullptr, WINHTTP_NO_REFERER,
                                                WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
            if (!hReq) {
                fail(false, GetLastError() == ERROR_WINHTTP_TIMEOUT);
                return;
            }

            bool alreadyCancelled = false;
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (state->cancelled.load()) {
                    alreadyCancelled = true;
                } else {
                    state->hRequest = hReq;
                }
            }
            if (alreadyCancelled) {
                WinHttpCloseHandle(hReq);
                closeConnect();
                return;
            }

            WinHttpSetTimeouts(hReq, 15000, 15000, 15000, 30000);

            std::wstring headerLines;
            for (const auto& kv : req.headers) {
                headerLines += utf8ToWide(kv.first + ": " + kv.second + "\r\n");
            }
            if (!headerLines.empty()) {
                WinHttpAddRequestHeaders(hReq, headerLines.c_str(), static_cast<DWORD>(headerLines.size()),
                                         WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
            }

            LPVOID bodyPtr = req.body.empty() ? nullptr : const_cast<char*>(req.body.data());
            DWORD bodySize = static_cast<DWORD>(req.body.size());
            if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, bodyPtr, bodySize, bodySize, 0)) {
                fail(false, GetLastError() == ERROR_WINHTTP_TIMEOUT);
                return;
            }
            if (!WinHttpReceiveResponse(hReq, nullptr)) {
                fail(false, GetLastError() == ERROR_WINHTTP_TIMEOUT);
                return;
            }

            DWORD statusCode = 0;
            DWORD codeSize = sizeof(statusCode);
            if (!WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                     WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &codeSize,
                                     WINHTTP_NO_HEADER_INDEX)) {
                fail(false, GetLastError() == ERROR_WINHTTP_TIMEOUT);
                return;
            }

            std::string body;
            while (!state->cancelled.load()) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(hReq, &avail)) {
                    fail(false, GetLastError() == ERROR_WINHTTP_TIMEOUT);
                    return;
                }
                if (avail == 0) break;
                if (avail > 65536) avail = 65536;
                std::vector<char> buf(avail);
                DWORD readBytes = 0;
                if (!WinHttpReadData(hReq, buf.data(), avail, &readBytes)) {
                    fail(false, GetLastError() == ERROR_WINHTTP_TIMEOUT);
                    return;
                }
                if (readBytes == 0) break;
                body.append(buf.data(), readBytes);
                if (body.size() > 4 * 1024 * 1024) {
                    body.resize(4 * 1024 * 1024);
                    break;
                }
            }

            closeStateRequest(state);
            closeConnect();
            if (!state->cancelled.load()) {
                state->deliver(false, false, false, static_cast<int>(statusCode), std::move(body));
            }
        } catch (...) {
            fail(false, false);
        }
    }).detach();

    return handle;
}

} // namespace dandan
