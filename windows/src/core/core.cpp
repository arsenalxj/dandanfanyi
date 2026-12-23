#include "core/core.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <random>
#include <regex>
#include <set>
#include <sstream>

namespace dandan {
namespace {

// ---------- UTF-8 解码辅助 ----------
struct CodePoint {
    uint32_t value = 0xFFFD;
    size_t length = 1; // 消费的字节数
};

CodePoint decodeOne(std::string_view s, size_t pos) {
    unsigned char b0 = static_cast<unsigned char>(s[pos]);
    if (b0 < 0x80) return {b0, 1};
    size_t need = 0;
    uint32_t cp = 0;
    uint32_t minCp = 0;
    if ((b0 & 0xE0) == 0xC0) { need = 2; cp = b0 & 0x1F; minCp = 0x80; }
    else if ((b0 & 0xF0) == 0xE0) { need = 3; cp = b0 & 0x0F; minCp = 0x800; }
    else if ((b0 & 0xF8) == 0xF0) { need = 4; cp = b0 & 0x07; minCp = 0x10000; }
    else return {0xFFFD, 1};
    if (pos + need > s.size()) return {0xFFFD, 1};
    for (size_t i = 1; i < need; ++i) {
        unsigned char bi = static_cast<unsigned char>(s[pos + i]);
        if ((bi & 0xC0) != 0x80) return {0xFFFD, 1};
        cp = (cp << 6) | (bi & 0x3F);
    }
    if (cp < minCp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return {0xFFFD, 1};
    return {cp, need};
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool isAsciiSpace(unsigned char b) {
    return b == ' ' || b == '\t' || b == '\r' || b == '\n' || b == '\v' || b == '\f';
}

bool isTrimSpaceAt(std::string_view s, size_t pos, size_t& len) {
    unsigned char b = static_cast<unsigned char>(s[pos]);
    if (isAsciiSpace(b)) { len = 1; return true; }
    if (s.substr(pos, 2) == "\xC2\xA0") { len = 2; return true; }     // U+00A0
    if (s.substr(pos, 3) == "\xE3\x80\x80") { len = 3; return true; } // U+3000
    return false;
}

uint32_t lastCodePoint(const std::string& s) {
    if (s.empty()) return 0;
    size_t pos = s.size() - 1;
    while (pos > 0 && (static_cast<unsigned char>(s[pos]) & 0xC0) == 0x80) --pos;
    return decodeOne(s, pos).value;
}

uint32_t firstCodePoint(const std::string& s) {
    if (s.empty()) return 0;
    return decodeOne(s, 0).value;
}

bool isChineseCp(uint32_t cp) {
    return (cp >= 0x3400 && cp <= 0x9FFF) || (cp >= 0x20000 && cp <= 0x323AF);
}

bool isAsciiLetterCp(uint32_t cp) {
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z');
}

void appendSeparate(std::string& out, uint32_t nextCp) {
    if (out.empty() || nextCp == 0) return;
    uint32_t last = lastCodePoint(out);
    if (isChineseCp(last)) return;
    // 禁后标点：！"，、；：（《「『"
    static const std::vector<uint32_t> trailingBan = {
        '!', 0xFF0C /*，*/, 0x3001 /*、*/, 0xFF1B /*；*/, 0xFF1A /*：*/,
        0xFF08 /*（*/, 0x300A /*《*/, 0x300C /*「*/, 0x300E /*『*/
    };
    for (uint32_t c : trailingBan) if (c == last) return;
    // 禁前标点：.,?!:;，。？！、；：）》」』
    static const std::vector<uint32_t> leadingBan = {
        '.', ',', '?', '!', ':', ';',
        0xFF0C /*，*/, 0x3002 /*。*/, 0xFF1F /*？*/, 0xFF01 /*！*/, 0x3001 /*、*/,
        0xFF1B /*；*/, 0xFF1A /*：*/, 0xFF09 /*）*/, 0x300B /*》*/, 0x300D /*」*/, 0x300F /*』*/
    };
    for (uint32_t c : leadingBan) if (c == nextCp) return;
    out.push_back(' ');
}

// ---------- SHA-256 ----------
uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

std::array<uint8_t, 32> sha256Raw(const uint8_t* data, size_t len) {
    static constexpr uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    std::vector<uint8_t> msg(data, data + len);
    uint64_t bitLen = static_cast<uint64_t>(len) * 8;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 7; i >= 0; --i) msg.push_back(static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFF));
    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            size_t p = off + i * 4;
            w[i] = (static_cast<uint32_t>(msg[p]) << 24) | (static_cast<uint32_t>(msg[p + 1]) << 16) |
                   (static_cast<uint32_t>(msg[p + 2]) << 8) | static_cast<uint32_t>(msg[p + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    std::array<uint8_t, 32> digest{};
    for (int i = 0; i < 8; ++i) {
        digest[i * 4] = static_cast<uint8_t>(h[i] >> 24);
        digest[i * 4 + 1] = static_cast<uint8_t>(h[i] >> 16);
        digest[i * 4 + 2] = static_cast<uint8_t>(h[i] >> 8);
        digest[i * 4 + 3] = static_cast<uint8_t>(h[i]);
    }
    return digest;
}

std::string toHex(const uint8_t* data, size_t len) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(hex[data[i] >> 4]);
        out.push_back(hex[data[i] & 0xF]);
    }
    return out;
}

std::string toHex(const std::array<uint8_t, 32>& d) { return toHex(d.data(), d.size()); }

// 大小写不敏感替换（按 ASCII 规则折叠）
void replaceAllCaseInsensitive(std::string& s, const std::string& from, const std::string& to) {
    if (from.empty()) return;
    auto fold = [](char c) { return lowerAscii(std::string(1, c))[0]; };
    size_t pos = 0;
    while (pos + from.size() <= s.size()) {
        size_t i = 0;
        while (i < from.size() && fold(s[pos + i]) == fold(from[i])) ++i;
        if (i == from.size()) {
            s.replace(pos, from.size(), to);
            pos += to.size();
        } else {
            ++pos;
        }
    }
}

std::string sanitizeMessage(const std::string& value, const std::vector<std::string>& privateValues) {
    std::string result = value;
    std::set<std::string> uniqueSecrets;
    for (const auto& pv : privateValues) {
        if (pv.empty()) continue;
        std::vector<std::string> fragments{pv};
        std::string cur;
        for (size_t i = 0; i < pv.size(); ++i) {
            char c = pv[i];
            if (c == '\n' || c == '\r') {
                fragments.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
        fragments.push_back(cur);
        for (const auto& frag : fragments) {
            if (trim(frag).empty()) continue;
            uniqueSecrets.insert(frag);
            uniqueSecrets.insert(formEncode(frag));
            uniqueSecrets.insert(jsonEscape(frag));
        }
    }
    std::vector<std::string> secrets(uniqueSecrets.begin(), uniqueSecrets.end());
    std::sort(secrets.begin(), secrets.end(), [](const std::string& a, const std::string& b) {
        if (a.size() != b.size()) return a.size() > b.size();
        return a < b;
    });
    for (const auto& sec : secrets) replaceAllCaseInsensitive(result, sec, "[已脱敏]");
    static const std::regex bearerRe("(authorization\\s*[:=]\\s*|bearer\\s+)[^\\s,;\\\"}]+",
                                     std::regex_constants::ECMAScript | std::regex_constants::icase);
    result = std::regex_replace(result, bearerRe, "[已脱敏]");
    // 截断到最多 300 个 Unicode 码点
    size_t count = 0, pos = 0;
    while (pos < result.size() && count < 300) {
        pos += decodeOne(result, pos).length;
        ++count;
    }
    result.resize(pos);
    return result;
}

[[noreturn]] void throwFailure(const std::string& service, int status, const std::string& code,
                               const std::string& message) {
    throw TranslationException(service, status, code, message);
}

std::string httpMessage(int status) {
    switch (status) {
        case 401: return "认证失败，请检查本服务凭据";
        case 403: return "无调用权限，请检查服务开通状态和账户权限";
        case 429: return "请求过于频繁，请稍后手动重试";
        default: return "服务请求失败，请检查账户状态或稍后手动重试";
    }
}

[[noreturn]] void throwServiceFailure(const std::string& service, int status, const std::string& code,
                                      const std::string& message,
                                      const std::vector<std::string>& privateValues) {
    std::string normalized = lowerAscii(code);
    std::string explanation;
    auto starts = [&](const char* p) { return normalized.rfind(p, 0) == 0; };
    if (normalized == "10001") explanation = "请求超时，请手动重试";
    else if (normalized == "10008") explanation = "文本长度超出限制，请缩短原文后手动重试";
    else if (normalized == "10009" || normalized == "10011")
        explanation = "无调用权限，请检查阿里云机器翻译服务和 RAM 权限";
    else if (normalized == "10010") explanation = "机器翻译服务未开通，请在阿里云控制台开通通用版";
    else if (normalized == "signaturedoesnotmatch")
        explanation = "阿里云签名错误，请检查 AccessKey ID 与 Secret 是否配套";
    else if (starts("invalidaccesskeyid")) explanation = "阿里云认证失败，请检查 AccessKey ID 和 Secret";
    else if (starts("forbidden")) explanation = "无调用权限，请检查阿里云服务开通状态和 RAM 权限";
    else if (normalized == "10013" || normalized == "arrearage" || normalized == "insufficient_quota" ||
             normalized == "insufficientquota")
        explanation = "账户余额或额度不足，请充值或检查账户额度";
    else if (normalized == "rate_limit_exceeded" || starts("throttling"))
        explanation = "请求过于频繁，请稍后手动重试";
    else if (normalized == "invalid_api_key" || normalized == "invalidapikey" || normalized == "authenticationerror")
        explanation = "认证失败，请检查中国内地百炼 API Key";
    else if (normalized == "accessdenied" || normalized == "permissiondenied" || normalized == "permission_denied")
        explanation = "无调用权限，请检查百炼账户和模型权限";
    else if (normalized == "modelnotfound" || normalized == "model_not_found" || normalized == "invalidmodel")
        explanation = "qwen-mt-flash 不可用，请检查该模型的地域和调用权限，不会自动换模型";
    else if (normalized == "invalidparameter" || normalized == "invalid_parameter" || normalized == "context_length_exceeded")
        explanation = "请求参数或文本长度不被服务接受，请缩短文本后手动重试";
    else
        explanation = httpMessage(status);
    std::string safeMessage = sanitizeMessage(message, privateValues);
    std::string safeCode = code.empty() ? "" : sanitizeMessage(code, privateValues);
    throwFailure(service, status, safeCode, explanation + (safeMessage.empty() ? "" : "；服务说明：" + safeMessage));
}

std::optional<std::string> optString(const json::Value& v, const std::string& key) {
    const auto& item = v.at(key);
    if (item.type == json::Value::Type::String) return item.str;
    return std::nullopt;
}

void validateInput(const std::string& text, const std::vector<std::string>& credentials,
                   const std::string& service) {
    if (trim(text).empty()) throwFailure(service, 0, "", "请输入需要翻译的原文");
    for (const auto& c : credentials) {
        if (trim(c).empty()) throwFailure(service, 0, "", "缺少本服务凭据，请配置后再翻译");
    }
}

std::string iso8601NowUtc() {
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    return buf;
}

std::string uuidV4Lower() {
    static std::mt19937_64 rng(std::random_device{}());
    uint8_t b[16];
    for (int i = 0; i < 16; i += 8) {
        uint64_t r = rng();
        for (int j = 0; j < 8; ++j) b[i + j] = static_cast<uint8_t>((r >> (j * 8)) & 0xFF);
    }
    b[6] = static_cast<uint8_t>((b[6] & 0x0F) | 0x40);
    b[8] = static_cast<uint8_t>((b[8] & 0x3F) | 0x80);
    static const char* hex = "0123456789abcdef";
    std::string out;
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out.push_back('-');
        out.push_back(hex[b[i] >> 4]);
        out.push_back(hex[b[i] & 0xF]);
    }
    return out;
}

uint64_t nextCounter() {
    static std::atomic<uint64_t> counter{0};
    return ++counter;
}

// ---------- JSON 递归下降解析器 ----------
class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}

    std::optional<json::Value> run() {
        skipWs();
        auto v = parseValue(0);
        if (!v) return std::nullopt;
        skipWs();
        if (pos_ != s_.size()) return std::nullopt;
        return v;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++pos_;
            else break;
        }
    }

    std::optional<json::Value> parseValue(int depth) {
        if (depth > 256) return std::nullopt;
        if (pos_ >= s_.size()) return std::nullopt;
        char c = s_[pos_];
        if (c == '{') return parseObject(depth + 1);
        if (c == '[') return parseArray(depth + 1);
        if (c == '"') {
            auto str = parseString();
            if (!str) return std::nullopt;
            json::Value v; v.type = json::Value::Type::String; v.str = std::move(*str);
            return v;
        }
        if (c == 't' || c == 'f') {
            bool val = (c == 't');
            std::string_view lit = val ? "true" : "false";
            if (s_.compare(pos_, lit.size(), lit) != 0) return std::nullopt;
            pos_ += lit.size();
            json::Value v; v.type = json::Value::Type::Bool; v.boolean = val;
            return v;
        }
        if (c == 'n') {
            if (s_.compare(pos_, 4, "null") != 0) return std::nullopt;
            pos_ += 4;
            return json::Value{};
        }
        return parseNumber();
    }

    std::optional<json::Value> parseObject(int depth) {
        json::Value v; v.type = json::Value::Type::Object;
        ++pos_; // '{'
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return v; }
        while (true) {
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != '"') return std::nullopt;
            auto key = parseString();
            if (!key) return std::nullopt;
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') return std::nullopt;
            ++pos_;
            skipWs();
            auto val = parseValue(depth);
            if (!val) return std::nullopt;
            v.obj[std::move(*key)] = std::move(*val);
            skipWs();
            if (pos_ >= s_.size()) return std::nullopt;
            if (s_[pos_] == ',') { ++pos_; continue; }
            if (s_[pos_] == '}') { ++pos_; return v; }
            return std::nullopt;
        }
    }

    std::optional<json::Value> parseArray(int depth) {
        json::Value v; v.type = json::Value::Type::Array;
        ++pos_; // '['
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return v; }
        while (true) {
            skipWs();
            auto val = parseValue(depth);
            if (!val) return std::nullopt;
            v.arr.push_back(std::move(*val));
            skipWs();
            if (pos_ >= s_.size()) return std::nullopt;
            if (s_[pos_] == ',') { ++pos_; continue; }
            if (s_[pos_] == ']') { ++pos_; return v; }
            return std::nullopt;
        }
    }

    std::optional<uint32_t> parseHex4() {
        if (pos_ + 4 > s_.size()) return std::nullopt;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return std::nullopt;
        }
        return v;
    }

    std::optional<std::string> parseString() {
        ++pos_; // '"'
        std::string out;
        while (pos_ < s_.size()) {
            unsigned char c = static_cast<unsigned char>(s_[pos_++]);
            if (c == '"') return out;
            if (c < 0x20) return std::nullopt;
            if (c != '\\') { out.push_back(static_cast<char>(c)); continue; }
            if (pos_ >= s_.size()) return std::nullopt;
            char esc = s_[pos_++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    auto u1 = parseHex4();
                    if (!u1) return std::nullopt;
                    uint32_t cp = *u1;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') return std::nullopt;
                        pos_ += 2;
                        auto u2 = parseHex4();
                        if (!u2 || *u2 < 0xDC00 || *u2 > 0xDFFF) return std::nullopt;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (*u2 - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        cp = 0xFFFD;
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::optional<json::Value> parseNumber() {
        size_t start = pos_;
        if (pos_ < s_.size() && s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) return std::nullopt;
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            return std::nullopt;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            size_t fracStart = pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
            if (pos_ == fracStart) return std::nullopt;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            size_t expStart = pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
            if (pos_ == expStart) return std::nullopt;
        }
        json::Value v; v.type = json::Value::Type::Number;
        std::string numText = s_.substr(start, pos_ - start);
        v.number = std::strtod(numText.c_str(), nullptr);
        return v;
    }
};

} // namespace

// ---------- UTF-8 / UTF-16 编码工具 ----------
std::wstring utf8ToWide(std::string_view utf8) {
    std::wstring out;
    size_t pos = 0;
    while (pos < utf8.size()) {
        CodePoint cp = decodeOne(utf8, pos);
        pos += cp.length;
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp.value <= 0xFFFF) {
                out.push_back(static_cast<wchar_t>(cp.value));
            } else {
                uint32_t v = cp.value - 0x10000;
                out.push_back(static_cast<wchar_t>(0xD800 + (v >> 10)));
                out.push_back(static_cast<wchar_t>(0xDC00 + (v & 0x3FF)));
            }
        } else {
            out.push_back(static_cast<wchar_t>(cp.value));
        }
    }
    return out;
}

std::string wideToUtf8(std::wstring_view wide) {
    std::string out;
    for (size_t i = 0; i < wide.size(); ++i) {
        uint32_t cp = static_cast<uint32_t>(wide[i]);
        if constexpr (sizeof(wchar_t) == 2) {
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < wide.size()) {
                uint32_t lo = static_cast<uint32_t>(wide[i + 1]);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    ++i;
                } else cp = 0xFFFD;
            } else if (cp >= 0xD800 && cp <= 0xDFFF) {
                cp = 0xFFFD;
            }
        }
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
        appendUtf8(out, cp);
    }
    return out;
}

size_t utf16Length(std::string_view utf8) {
    size_t total = 0, pos = 0;
    while (pos < utf8.size()) {
        CodePoint cp = decodeOne(utf8, pos);
        pos += cp.length;
        total += cp.value > 0xFFFF ? 2 : 1;
    }
    return total;
}

size_t utf16IndexFromByte(std::string_view utf8, size_t byteOffset) {
    if (byteOffset > utf8.size()) byteOffset = utf8.size();
    size_t total = 0, pos = 0;
    while (pos < byteOffset) {
        CodePoint cp = decodeOne(utf8, pos);
        pos += cp.length;
        total += cp.value > 0xFFFF ? 2 : 1;
    }
    return total;
}

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size()) {
        size_t len = 0;
        if (isTrimSpaceAt(s, start, len)) start += len;
        else break;
    }
    // 从尾部按完整码点回退检查
    size_t end = start;
    size_t pos = start;
    while (pos < s.size()) {
        CodePoint cp = decodeOne(s, pos);
        bool ws = cp.value == ' ' || (cp.value >= 0x09 && cp.value <= 0x0D) ||
                  cp.value == 0x00A0 || cp.value == 0x3000;
        pos += cp.length;
        if (!ws) end = pos;
    }
    if (end < start) return "";
    return s.substr(start, end - start);
}

std::string lowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

void replaceAll(std::string& s, const std::string& from, const std::string& to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

TargetLanguage translationTarget(const std::string& text) {
    size_t pos = 0;
    while (pos < text.size()) {
        CodePoint cp = decodeOne(text, pos);
        uint32_t v = cp.value;
        pos += cp.length;
        if ((v >= 0x3400 && v <= 0x4DBF) || (v >= 0x4E00 && v <= 0x9FFF) || (v >= 0xF900 && v <= 0xFAFF) ||
            (v >= 0x20000 && v <= 0x2A6DF) || (v >= 0x2A700 && v <= 0x2B73F) || (v >= 0x2B740 && v <= 0x2B81F) ||
            (v >= 0x2B820 && v <= 0x2CEAF) || (v >= 0x2CEB0 && v <= 0x2EBEF) || (v >= 0x2EBF0 && v <= 0x2EE5F) ||
            (v >= 0x2F800 && v <= 0x2FA1F) || (v >= 0x30000 && v <= 0x3134F) || (v >= 0x31350 && v <= 0x323AF) ||
            (v >= 0x323B0 && v <= 0x3347F)) {
            return TargetLanguage::english;
        }
    }
    return TargetLanguage::chinese;
}

std::string targetCode(TargetLanguage t) {
    return t == TargetLanguage::english ? "en" : "zh";
}

bool isCandidate(const std::string& text) {
    std::string term = trim(text);
    if (term.empty()) return false;
    bool hasLetter = false;
    size_t cpCount = 0;
    std::vector<uint32_t> cps;
    size_t pos = 0;
    while (pos < term.size()) {
        CodePoint cp = decodeOne(term, pos);
        pos += cp.length;
        cps.push_back(cp.value);
        if (++cpCount > 48) return false;
        uint32_t v = cp.value;
        if (v >= 'A' && v <= 'Z') hasLetter = true;
        else if (v >= 'a' && v <= 'z') hasLetter = true;
        else if ((v >= '0' && v <= '9') || v == 32 || v == 39 || v == 45 || v == 43 || v == 35 || v == 0x2019) {}
        else return false;
    }
    size_t words = 0;
    bool inWord = false;
    for (uint32_t v : cps) {
        if (v == ' ') inWord = false;
        else if (!inWord) { inWord = true; ++words; }
    }
    return hasLetter && words <= 4;
}

// ---------- 加密与编码 ----------
std::string sha256Hex(std::string_view data) {
    return toHex(sha256Raw(reinterpret_cast<const uint8_t*>(data.data()), data.size()));
}

std::string hmacSha256Hex(std::string_view key, std::string_view data) {
    uint8_t kBlock[64] = {};
    if (key.size() > 64) {
        auto kh = sha256Raw(reinterpret_cast<const uint8_t*>(key.data()), key.size());
        std::memcpy(kBlock, kh.data(), 32);
    } else {
        std::memcpy(kBlock, key.data(), key.size());
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) { ipad[i] = kBlock[i] ^ 0x36; opad[i] = kBlock[i] ^ 0x5c; }
    std::string inner(reinterpret_cast<char*>(ipad), 64);
    inner.append(data.data(), data.size());
    auto innerHash = sha256Raw(reinterpret_cast<const uint8_t*>(inner.data()), inner.size());
    std::string outer(reinterpret_cast<char*>(opad), 64);
    outer.append(reinterpret_cast<char*>(innerHash.data()), innerHash.size());
    return toHex(sha256Raw(reinterpret_cast<const uint8_t*>(outer.data()), outer.size()));
}

std::string formEncode(std::string_view value) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char b : value) {
        if ((b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') || (b >= '0' && b <= '9') ||
            b == '-' || b == '.' || b == '_' || b == '~') {
            out.push_back(static_cast<char>(b));
        } else {
            out.push_back('%');
            out.push_back(hex[b >> 4]);
            out.push_back(hex[b & 0xF]);
        }
    }
    return out;
}

std::string jsonEscape(std::string_view value) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    for (unsigned char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[c >> 4]);
                    out.push_back(hex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

// ---------- JSON Value ----------
bool json::Value::has(const std::string& key) const {
    return type == Type::Object && obj.find(key) != obj.end();
}

const json::Value& json::Value::at(const std::string& key) const {
    static const Value kNull{};
    if (type != Type::Object) return kNull;
    auto it = obj.find(key);
    return it == obj.end() ? kNull : it->second;
}

std::optional<std::string> json::Value::stringLike(const std::string& key) const {
    const Value& v = at(key);
    if (v.type == Type::String) return v.str;
    if (v.type == Type::Number) {
        double d = v.number;
        if (std::isfinite(d) && std::floor(d) == d && d >= -9e18 && d <= 9e18) {
            return std::to_string(static_cast<long long>(d));
        }
        std::ostringstream oss;
        oss << d;
        return oss.str();
    }
    return std::nullopt;
}

std::optional<json::Value> json::parse(const std::string& text) {
    try {
        return JsonParser(text).run();
    } catch (...) {
        return std::nullopt;
    }
}

// ---------- 签名与请求 ----------
TranslationException::TranslationException(std::string service_, int httpStatus_, std::string code_,
                                           std::string message)
    : std::runtime_error(service_ + "：" + message),
      service(std::move(service_)), httpStatus(httpStatus_), code(std::move(code_)) {
    std::string full = service;
    if (httpStatus > 0) full += " · HTTP " + std::to_string(httpStatus);
    if (!code.empty()) full += " · 错误码 " + code;
    full += "：" + message;
    fullMessage_ = std::move(full);
}

AlibabaSigned alibabaAuthorization(const std::map<std::string, std::string>& headers,
                                   const std::string& canonicalQuery,
                                   const std::string& accessKeyID,
                                   const std::string& accessKeySecret) {
    std::string signedHeaders, canonicalHeaders;
    for (const auto& [k, v] : headers) {
        if (!signedHeaders.empty()) signedHeaders += ';';
        signedHeaders += k;
        canonicalHeaders += k + ":" + v + "\n";
    }
    auto it = headers.find("x-acs-content-sha256");
    std::string contentSha = it == headers.end() ? "" : it->second;
    std::string canonicalRequest = "POST\n/\n" + canonicalQuery + "\n" + canonicalHeaders +
                                  "\n" + signedHeaders + "\n" + contentSha;
    std::string canonicalHash = sha256Hex(canonicalRequest);
    std::string signature = hmacSha256Hex(accessKeySecret, "ACS3-HMAC-SHA256\n" + canonicalHash);
    std::string authorization = "ACS3-HMAC-SHA256 Credential=" + accessKeyID +
                                ",SignedHeaders=" + signedHeaders + ",Signature=" + signature;
    return {authorization, signature, canonicalHash};
}

bool alibabaSignatureSelfCheck() {
    std::map<std::string, std::string> headers = {
        {"host", "ecs.cn-shanghai.aliyuncs.com"},
        {"x-acs-action", "RunInstances"}, {"x-acs-version", "2014-05-26"},
        {"x-acs-date", "2023-10-26T10:22:32Z"},
        {"x-acs-signature-nonce", "3156853299f313e23d1673dc12e1703d"},
        {"x-acs-content-sha256", sha256Hex("")}
    };
    auto signedInfo = alibabaAuthorization(
        headers, "ImageId=win2019_1809_x64_dtc_zh-cn_40G_alibase_20230811.vhd&RegionId=cn-shanghai",
        "YourAccessKeyId", "YourAccessKeySecret");
    return signedInfo.canonicalHash == "7ea06492da5221eba5297e897ce16e55f964061054b7695beedaac1145b1e259" &&
           signedInfo.signature == "06563a9e1b43f5dfe96b81484da74bceab24a1d853912eee15083a6f0f3283c0";
}

HttpRequestSpec buildAlibabaRequest(const std::string& text, TargetLanguage target,
                                    const std::string& accessKeyID, const std::string& accessKeySecret) {
    const std::string service = "阿里云机器翻译";
    validateInput(text, {accessKeyID, accessKeySecret}, service);
    if (utf16Length(text) > 5000)
        throwFailure(service, 0, "", "阿里云单次最多 5000 个 UTF-16 单元，请缩短原文");
    std::string body = "FormatType=text&SourceLanguage=auto&TargetLanguage=" + formEncode(targetCode(target)) +
                       "&SourceText=" + formEncode(text) + "&Scene=general";
    std::map<std::string, std::string> headers = {
        {"host", "mt.cn-hangzhou.aliyuncs.com"},
        {"content-type", "application/x-www-form-urlencoded"},
        {"x-acs-action", "TranslateGeneral"},
        {"x-acs-version", "2018-10-12"},
        {"x-acs-date", iso8601NowUtc()},
        {"x-acs-signature-nonce", uuidV4Lower()},
        {"x-acs-content-sha256", sha256Hex(body)}
    };
    auto signedInfo = alibabaAuthorization(headers, "", accessKeyID, accessKeySecret);
    HttpRequestSpec req;
    req.host = L"mt.cn-hangzhou.aliyuncs.com";
    req.pathAndQuery = L"/";
    req.body = body;
    for (const auto& kv : headers) req.headers.push_back(kv);
    req.headers.emplace_back("Authorization", signedInfo.authorization);
    return req;
}

HttpRequestSpec buildQwenRequest(const std::string& text, TargetLanguage target, const std::string& apiKey) {
    const std::string service = "Qwen-MT-Flash";
    validateInput(text, {apiKey}, service);
    std::string targetLang = target == TargetLanguage::chinese ? "Chinese" : "English";
    HttpRequestSpec req;
    req.host = L"dashscope.aliyuncs.com";
    req.pathAndQuery = L"/compatible-mode/v1/chat/completions";
    req.headers.emplace_back("Authorization", "Bearer " + apiKey);
    req.headers.emplace_back("Content-Type", "application/json");
    req.body = "{\"model\":\"qwen-mt-flash\",\"messages\":[{\"role\":\"user\",\"content\":\"" +
               jsonEscape(text) +
               "\"}],\"translation_options\":{\"source_lang\":\"auto\",\"target_lang\":\"" + targetLang +
               "\"},\"stream\":false}";
    return req;
}

TranslationResult parseAlibabaResponse(int status, const std::string& body,
                                       const std::vector<std::string>& privateValues) {
    const std::string service = "阿里云机器翻译";
    auto root = json::parse(body);
    bool shapeOk = root && root->type == json::Value::Type::Object;
    if (shapeOk) {
        const auto& codeVal = root->at("Code");
        if (codeVal.type != json::Value::Type::Null && codeVal.type != json::Value::Type::String &&
            codeVal.type != json::Value::Type::Number) shapeOk = false;
        const auto& dataVal = root->at("Data");
        if (dataVal.type != json::Value::Type::Null && dataVal.type != json::Value::Type::Object) shapeOk = false;
    }
    if (!shapeOk) {
        throwFailure(service, status, "",
                     (status >= 200 && status < 300) ? "服务返回无效 JSON，请手动重试" : httpMessage(status));
    }
    std::string code = root->stringLike("Code").value_or("");
    std::string message = optString(*root, "Message").value_or("");
    bool okStatus = status >= 200 && status < 300;
    if (!okStatus || code != "200") {
        throwServiceFailure(service, status, code, message, privateValues);
    }
    auto translated = optString(root->at("Data"), "Translated");
    if (!translated || trim(*translated).empty()) {
        throwFailure(service, status, code, "服务未返回有效译文，请手动重试");
    }
    return {*translated, status, ""};
}

TranslationResult parseQwenResponse(int status, const std::string& body,
                                    const std::vector<std::string>& privateValues) {
    const std::string service = "Qwen-MT-Flash";
    auto root = json::parse(body);
    if (!root || root->type != json::Value::Type::Object) {
        throwFailure(service, status, "",
                     (status >= 200 && status < 300) ? "服务返回无效 JSON，请手动重试" : httpMessage(status));
    }
    if (root->at("error").type == json::Value::Type::Object) {
        const auto& err = root->at("error");
        throwServiceFailure(service, status, err.stringLike("code").value_or(""),
                            optString(err, "message").value_or(""), privateValues);
    }
    bool okStatus = status >= 200 && status < 300;
    if (!okStatus) {
        throwServiceFailure(service, status, root->stringLike("code").value_or(""),
                            optString(*root, "message").value_or(""), privateValues);
    }
    const auto& choices = root->at("choices");
    if (choices.type != json::Value::Type::Array || choices.arr.empty()) {
        throwFailure(service, status, "", "服务未返回有效译文，请手动重试");
    }
    const auto& choice = choices.arr.front();
    if (optString(choice, "finish_reason").value_or("") != "stop") {
        throwFailure(service, status, "", "译文未完整返回，请缩短文本后手动重试");
    }
    auto translated = optString(choice.at("message"), "content");
    if (!translated || trim(*translated).empty()) {
        throwFailure(service, status, "", "服务未返回有效译文，请手动重试");
    }
    return {*translated, status, optString(*root, "model").value_or("")};
}

// ---------- 文本合行 ----------
namespace TextNormalizer {

std::string mergeLines(const std::string& text) {
    // 先按换行符切分（\r\n 视作一个换行）
    std::vector<std::string> lines;
    std::string cur;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            lines.push_back(cur); cur.clear();
        } else if (c == '\n' || c == '\v' || c == '\f') {
            lines.push_back(cur); cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    lines.push_back(cur);

    std::string result;
    int breaks = 0;
    for (const auto& line : lines) {
        // 按半角空格、制表符、全角空格 U+3000 切词并忽略空段
        std::vector<std::string> words;
        std::string w;
        size_t p = 0;
        while (p < line.size()) {
            unsigned char b = static_cast<unsigned char>(line[p]);
            if (b == ' ' || b == '\t') { if (!w.empty()) { words.push_back(w); w.clear(); } ++p; }
            else if (line.compare(p, 3, "\xE3\x80\x80") == 0) {
                if (!w.empty()) { words.push_back(w); w.clear(); }
                p += 3;
            } else {
                w.push_back(line[p++]);
            }
        }
        if (!w.empty()) words.push_back(w);
        if (!words.empty()) {
            const std::string& first = words.front();
            if (!result.empty()) {
                if (breaks > 1) {
                    result.append(static_cast<size_t>(breaks), '\n');
                } else {
                    uint32_t last = lastCodePoint(result);
                    bool punctEnd = (last == '.' || last == '?' || last == '!' || last == ':' ||
                                     last == 0x3002 /*。*/ || last == 0xFF1F /*？*/ || last == 0xFF01 /*！*/ ||
                                     last == 0xFF1A /*：*/);
                    uint32_t firstCp = firstCodePoint(first);
                    if (punctEnd) {
                        result.push_back('\n');
                    } else if (last == '-' && result.size() >= 2) {
                        // 检查 '-' 前的字符是否英文字母
                        std::string before = result.substr(0, result.size() - 1);
                        uint32_t prevCp = lastCodePoint(before);
                        if (isAsciiLetterCp(prevCp) && isAsciiLetterCp(firstCp)) {
                            result.pop_back();
                        } else {
                            appendSeparate(result, firstCp);
                        }
                    } else {
                        appendSeparate(result, firstCp);
                    }
                }
            }
            result += first;
            for (size_t i = 1; i < words.size(); ++i) {
                result.push_back(' ');
                result += words[i];
            }
            breaks = 0;
        }
        ++breaks;
    }
    return result;
}

std::string mergeOcrBoxes(const std::vector<OcrBox>& boxes) {
    std::vector<OcrBox> sorted = boxes;
    std::sort(sorted.begin(), sorted.end(), [](const OcrBox& a, const OcrBox& b) {
        double ma = a.top + a.height * 0.5, mb = b.top + b.height * 0.5;
        if (ma != mb) return ma < mb;
        return a.left < b.left;
    });
    std::string lines;
    double prevTop = 0, prevHeight = 0;
    bool hasPrev = false;
    size_t pos = 0;
    while (pos < sorted.size()) {
        const OcrBox& topBox = sorted[pos];
        double topMid = topBox.top + topBox.height * 0.5;
        size_t end = pos;
        double boundsLeft = topBox.left, boundsTop = topBox.top;
        double boundsRight = topBox.left + topBox.width, boundsBottom = topBox.top + topBox.height;
        while (end < sorted.size()) {
            const OcrBox& b = sorted[end];
            double boxMid = b.top + b.height * 0.5;
            if (std::abs(topMid - boxMid) <= std::max(topBox.height, b.height) * 0.5) {
                boundsLeft = std::min(boundsLeft, b.left);
                boundsTop = std::min(boundsTop, b.top);
                boundsRight = std::max(boundsRight, b.left + b.width);
                boundsBottom = std::max(boundsBottom, b.top + b.height);
                ++end;
            } else break;
        }
        double boundsHeight = boundsBottom - boundsTop;
        if (hasPrev) {
            double gap = boundsTop - (prevTop + prevHeight);
            lines += (gap >= std::max(prevHeight, boundsHeight)) ? "\n\n" : "\n";
        }
        std::vector<OcrBox> row(sorted.begin() + static_cast<long>(pos), sorted.begin() + static_cast<long>(end));
        std::sort(row.begin(), row.end(), [](const OcrBox& a, const OcrBox& b) { return a.left < b.left; });
        for (size_t i = 0; i < row.size(); ++i) {
            if (i > 0) appendSeparate(lines, firstCodePoint(row[i].text));
            lines += row[i].text;
        }
        prevTop = boundsTop;
        prevHeight = boundsHeight;
        hasPrev = true;
        pos = end;
    }
    return mergeLines(lines);
}

} // namespace TextNormalizer

// ---------- 会话、双结果与历史 ----------
std::string sourceLabel(OutputSource source) {
    switch (source) {
        case OutputSource::dictionary: return "离线 · ECDICT";
        case OutputSource::machine: return "机翻 · 阿里云";
        case OutputSource::ai: return "AI · Qwen-MT-Flash";
    }
    return "";
}

HotKeyShortcut HotKeyShortcut::defaultFor(HotKeyAction action) {
    switch (action) {
        case HotKeyAction::toggleInput: return {0x54, kModAlt | kModShift};
        case HotKeyAction::translateSelection: return {0x44, kModAlt | kModShift};
        case HotKeyAction::translateScreenshot: return {0x53, kModAlt | kModShift};
    }
    return {0, 0};
}

std::wstring HotKeyShortcut::keyName() const {
    if (vk >= 0x41 && vk <= 0x5A) return std::wstring(1, static_cast<wchar_t>(L'A' + (vk - 0x41)));
    if (vk >= 0x30 && vk <= 0x39) return std::wstring(1, static_cast<wchar_t>(L'0' + (vk - 0x30)));
    if (vk == 0x20) return L"空格";
    if (vk == 0x25) return L"←";
    if (vk == 0x27) return L"→";
    if (vk == 0x26) return L"↑";
    if (vk == 0x28) return L"↓";
    if (vk >= 0x70 && vk <= 0x7B) return L"F" + std::to_wstring(vk - 0x70 + 1);
    return L"";
}

bool HotKeyShortcut::isValid() const {
    return (modifiers & (kModCtrl | kModAlt)) != 0 &&
           (modifiers & ~(kModCtrl | kModAlt | kModShift)) == 0 &&
           !keyName().empty();
}

std::wstring HotKeyShortcut::displayName() const {
    std::wstring out;
    if (modifiers & kModCtrl) out += L"Ctrl+";
    if (modifiers & kModAlt) out += L"Alt+";
    if (modifiers & kModShift) out += L"Shift+";
    if (modifiers & kModWin) out += L"Win+";
    out += keyName();
    return out;
}

Session Session::create(const std::string& source, std::optional<TargetLanguage> lock,
                        const Session* retaining) {
    Session s;
    s.version = nextCounter();
    s.source = source;
    s.target = lock.value_or(translationTarget(source));
    s.locked = lock.has_value();
    if (!source.empty()) {
        s.needsExternalConfirmation = retaining ? retaining->needsExternalConfirmation : false;
        if (retaining) { s.primary = retaining->primary; s.ai = retaining->ai; }
    }
    return s;
}

void Session::publish(const std::string& text, OutputSource provider) {
    Output out{nextCounter(), version, provider, text};
    if (provider == OutputSource::ai) {
        ai = out;
        if (!primary || primary->version != version) primary.reset();
    } else {
        primary = out;
        if (!ai || ai->version != version) ai.reset();
    }
}

bool SessionHistory::canGoBack() const {
    return index.value_or(entries.size()) > 0;
}

bool SessionHistory::canGoForward() const {
    if (!index) return false;
    return (*index + 1 < entries.size()) || draft.has_value();
}

void SessionHistory::beginEditing() {
    index.reset();
    draft.reset();
}

void SessionHistory::record(const Session& session) {
    Session entry = session;
    if (entry.primary && entry.primary->version != entry.version) entry.primary.reset();
    if (entry.ai && entry.ai->version != entry.version) entry.ai.reset();
    if (!entry.primary && !entry.ai) return;
    if (index && *index < entries.size() && entries[*index].version == entry.version) {
        entries[*index] = entry;
    } else {
        entries.push_back(entry);
        if (entries.size() > 10) entries.erase(entries.begin());
        index = entries.size() - 1;
    }
}

std::optional<Session> SessionHistory::move(bool forward, const Session& current) {
    if (!(forward ? canGoForward() : canGoBack())) return std::nullopt;
    if (index) {
        if (*index < entries.size()) {
            entries[*index].selStart = current.selStart;
            entries[*index].selLen = current.selLen;
        }
    } else {
        draft = current;
    }
    long long next = static_cast<long long>(index.value_or(entries.size())) + (forward ? 1LL : -1LL);
    if (next == static_cast<long long>(entries.size())) {
        std::optional<Session> result = draft;
        beginEditing();
        return result;
    }
    if (next < 0 || next >= static_cast<long long>(entries.size())) return std::nullopt;
    index = static_cast<size_t>(next);
    return entries[index.value()];
}

std::vector<ExcludedApp> defaultExcludedApps() {
    return {
        {"devenv.exe", "Visual Studio"},
        {"code.exe", "VS Code"},
        {"cursor.exe", "Cursor"},
        {"windowsterminal.exe", "Windows Terminal"},
        {"wt.exe", "Terminal"},
        {"warp.exe", "Warp"},
        {"figma.exe", "Figma"},
        {"dandan.exe", "蛋蛋翻译"}
    };
}

} // namespace dandan
