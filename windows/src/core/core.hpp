#pragma once
// 蛋蛋翻译 Windows 版核心纯逻辑契约（C++20 标准库，绝不 include windows.h，可在 macOS 编译测试）
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace dandan {

// ---------- UTF-8 / UTF-16 编码工具 ----------
std::wstring utf8ToWide(std::string_view utf8);
std::string wideToUtf8(std::wstring_view wide);
// 计算 UTF-8 字符串对应的 UTF-16 code unit 数量（WinHTTP/阿里云长度上限按 UTF-16 计）
size_t utf16Length(std::string_view utf8);
// 将 UTF-8 字节下标转为对应的 UTF-16 code unit 下标（用于富文本 run 定位）
size_t utf16IndexFromByte(std::string_view utf8, size_t byteOffset);
std::string trim(const std::string& s);
std::string lowerAscii(std::string s);
void replaceAll(std::string& s, const std::string& from, const std::string& to);

// ---------- 方向与候选词 ----------
enum class TargetLanguage { chinese, english };
std::string targetCode(TargetLanguage t); // "zh" / "en"
TargetLanguage translationTarget(const std::string& text);
bool isCandidate(const std::string& text);

// ---------- 加密与编码 ----------
std::string sha256Hex(std::string_view data);
std::string hmacSha256Hex(std::string_view key, std::string_view data);
std::string formEncode(std::string_view value); // RFC3986 百分号编码（A-Za-z0-9-._~ 保留）
std::string jsonEscape(std::string_view value); // 不含首尾引号的 JSON 字符串转义

// ---------- 极简 JSON 解析器（容错，不抛异常） ----------
namespace json {
struct Value {
    enum class Type { Null, Bool, Number, String, Object, Array };
    using Object = std::map<std::string, Value>;
    using Array = std::vector<Value>;

    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::string str;
    Object obj;
    Array arr;

    bool has(const std::string& key) const;
    const Value& at(const std::string& key) const; // 缺失时返回静态 Null Value
    // 支持 string 直接返回、number 转十进制字符串返回（对应 Swift ServiceCode string/int 兼容）
    std::optional<std::string> stringLike(const std::string& key) const;
};
std::optional<Value> parse(const std::string& text);
}

// ---------- 网络请求与签名 ----------
struct HttpRequestSpec {
    std::wstring host;
    std::wstring pathAndQuery;
    bool secure = true;
    unsigned short port = 443;
    std::string method = "POST";
    std::vector<std::pair<std::string, std::string>> headers; // 全部通过此列表传给 WinHTTP
    std::string body;
};

class TranslationException : public std::runtime_error {
public:
    TranslationException(std::string service, int httpStatus, std::string code, std::string message);
    // 已按 Mac TranslationError.errorDescription 拼接好的完整描述：
    // service + (" · HTTP x" if status>0) + (" · 错误码 c" if !code.empty) + "：" + message
    const std::string& fullMessage() const { return fullMessage_; }
    std::string service;
    int httpStatus = 0;
    std::string code;
private:
    std::string fullMessage_;
};

struct AlibabaSigned {
    std::string authorization;
    std::string signature;
    std::string canonicalHash;
};
AlibabaSigned alibabaAuthorization(const std::map<std::string, std::string>& headers,
                                   const std::string& canonicalQuery,
                                   const std::string& accessKeyID,
                                   const std::string& accessKeySecret);
bool alibabaSignatureSelfCheck();

// 失败时抛 TranslationException
HttpRequestSpec buildAlibabaRequest(const std::string& text, TargetLanguage target,
                                    const std::string& accessKeyID, const std::string& accessKeySecret);
HttpRequestSpec buildQwenRequest(const std::string& text, TargetLanguage target, const std::string& apiKey);

struct TranslationResult {
    std::string text;
    int httpStatus = 0;
    std::string responseModel;
};
// 失败抛 TranslationException（内部完整实现脱敏 sanitize、错误码映射 serviceFailure）
TranslationResult parseAlibabaResponse(int status, const std::string& body,
                                       const std::vector<std::string>& privateValues);
TranslationResult parseQwenResponse(int status, const std::string& body,
                                    const std::vector<std::string>& privateValues);

// ---------- 文本合行（TextNormalizer） ----------
struct OcrBox {
    std::string text;
    double left = 0, top = 0, width = 0, height = 0; // 屏幕坐标系（左上角原点，y 向下）
};
namespace TextNormalizer {
std::string mergeLines(const std::string& text);
std::string mergeOcrBoxes(const std::vector<OcrBox>& boxes);
}

// ---------- 会话、双结果与历史 ----------
enum class OutputSource { dictionary, machine, ai };
std::string sourceLabel(OutputSource source); // 离线 · ECDICT / 机翻 · 阿里云 / AI · Qwen-MT-Flash

struct Output {
    uint64_t publication = 0;
    uint64_t version = 0;
    OutputSource source = OutputSource::machine;
    std::string text;
};

enum class HotKeyAction { toggleInput = 0, translateSelection = 1, translateScreenshot = 2 };
constexpr uint32_t kModAlt = 1;
constexpr uint32_t kModCtrl = 2;
constexpr uint32_t kModShift = 4;
constexpr uint32_t kModWin = 8;

struct HotKeyShortcut {
    uint32_t vk = 0;
    uint32_t modifiers = 0;

    static HotKeyShortcut defaultFor(HotKeyAction action);
    bool isValid() const; // 必须含 Ctrl 或 Alt，允许附加 Shift，不允许 Win；vk 须在已知键表内
    std::wstring displayName() const; // 如 "Alt+Shift+T"
    std::wstring keyName() const;
    bool operator==(const HotKeyShortcut& o) const { return vk == o.vk && modifiers == o.modifiers; }
};

struct Session {
    uint64_t version = 0; // 单调递增唯一版本号（替代 UUID）
    std::string source;
    TargetLanguage target = TargetLanguage::chinese;
    bool locked = false;
    bool needsExternalConfirmation = false;
    std::optional<Output> primary;
    std::optional<Output> ai;
    size_t selStart = 0, selLen = 0; // UTF-16 下标

    static Session create(const std::string& source,
                          std::optional<TargetLanguage> lock = std::nullopt,
                          const Session* retaining = nullptr);
    void publish(const std::string& text, OutputSource provider); // 分配新 publication 并处理跨版本清理规则
};

struct SessionHistory {
    std::vector<Session> entries;
    std::optional<Session> draft;
    std::optional<size_t> index;

    bool canGoBack() const;
    bool canGoForward() const;
    void beginEditing();
    void record(const Session& session);
    std::optional<Session> move(bool forward, const Session& current); // 完全复刻 Mac 语义
};

struct ExcludedApp {
    std::string id;   // Windows 小写 exe 名（如 "code.exe"）作为唯一标识
    std::string name; // 显示名（如 "VS Code"）
};
std::vector<ExcludedApp> defaultExcludedApps();

} // namespace dandan
