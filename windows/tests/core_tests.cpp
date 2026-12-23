#include "core/core.hpp"

#include <iostream>
#include <string>

using namespace dandan;

static int failures = 0;
static int totalChecks = 0;

#define CHECK(cond) do { \
    ++totalChecks; \
    if (!(cond)) { \
        ++failures; \
        std::cerr << "FAIL line " << __LINE__ << ": " #cond << std::endl; \
    } \
} while (0)

static std::string headerValue(const HttpRequestSpec& req, const std::string& name) {
    for (const auto& kv : req.headers) {
        if (lowerAscii(kv.first) == lowerAscii(name)) return kv.second;
    }
    return "";
}

int main() {
    // 1. 加密与自检验证
    CHECK(alibabaSignatureSelfCheck());
    CHECK(sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    // RFC 4231 Test Case 1: Key = 20 bytes of 0x0b, Data = "Hi There"
    CHECK(hmacSha256Hex(std::string(20, '\x0b'), "Hi There") ==
          "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    CHECK(formEncode("a b+c/~") == "a%20b%2Bc%2F~");

    // 2. UTF 编解码与长度
    CHECK(utf16Length("😀") == 2);
    std::string mixed = "A中😀B";
    CHECK(wideToUtf8(utf8ToWide(mixed)) == mixed);
    CHECK(utf16Length(mixed) == 5);
    CHECK(utf16IndexFromByte(mixed, mixed.size()) == 5);
    CHECK(trim(" \t\xC2\xA0你好\xE3\x80\x80\n ") == "你好");

    // 3. buildAlibabaRequest
    std::string ok2500;
    for (int i = 0; i < 2500; ++i) ok2500 += "😀";
    bool threw5000 = false;
    try {
        auto req = buildAlibabaRequest(ok2500, TargetLanguage::chinese, "AK", "SK");
        CHECK(utf16Length(ok2500) == 5000);
        CHECK(req.host == L"mt.cn-hangzhou.aliyuncs.com");
        CHECK(req.pathAndQuery == L"/");
    } catch (const TranslationException&) {
        threw5000 = true;
    }
    CHECK(!threw5000);

    std::string tooLong = ok2500 + "😀";
    try {
        (void)buildAlibabaRequest(tooLong, TargetLanguage::chinese, "AK", "SK");
        CHECK(false);
    } catch (const TranslationException& e) {
        CHECK(std::string(e.what()).find("阿里云单次最多 5000 个 UTF-16 单元") != std::string::npos);
        CHECK(e.fullMessage().find("阿里云机器翻译：") == 0);
    }
    auto aliReq = buildAlibabaRequest("hello world", TargetLanguage::english, "AK", "SK");
    CHECK(aliReq.body.find(' ') == std::string::npos);
    CHECK(aliReq.body.find("TargetLanguage=en") != std::string::npos);
    CHECK(aliReq.body.find("SourceText=hello%20world") != std::string::npos);
    CHECK(headerValue(aliReq, "Authorization").rfind("ACS3-HMAC-SHA256 Credential=AK,SignedHeaders=", 0) == 0);

    // validate 报错文案
    try {
        (void)buildAlibabaRequest("   ", TargetLanguage::chinese, "AK", "SK");
        CHECK(false);
    } catch (const TranslationException& e) {
        CHECK(e.fullMessage() == "阿里云机器翻译：请输入需要翻译的原文");
    }
    try {
        (void)buildAlibabaRequest("hi", TargetLanguage::chinese, "  ", "SK");
        CHECK(false);
    } catch (const TranslationException& e) {
        CHECK(e.fullMessage() == "阿里云机器翻译：缺少本服务凭据，请配置后再翻译");
    }

    // 4. buildQwenRequest
    std::string tricky = "他说 \"你好\" \\ 路径\n下一行\t制表";
    auto qReq = buildQwenRequest(tricky, TargetLanguage::chinese, "sk-test");
    auto parsedBody = json::parse(qReq.body);
    CHECK(parsedBody.has_value());
    CHECK(parsedBody->at("messages").arr[0].at("content").str == tricky);
    CHECK(parsedBody->at("translation_options").at("target_lang").str == "Chinese");
    auto qReqEn = buildQwenRequest("hello", TargetLanguage::english, "sk-test");
    CHECK(json::parse(qReqEn.body)->at("translation_options").at("target_lang").str == "English");
    CHECK(qReq.host == L"dashscope.aliyuncs.com");
    CHECK(headerValue(qReq, "Authorization") == "Bearer sk-test");

    // 5. parseAlibabaResponse
    auto okRes = parseAlibabaResponse(200, "{\"Code\":\"200\",\"Data\":{\"Translated\":\"你好\"}}", {});
    CHECK(okRes.text == "你好");
    CHECK(okRes.httpStatus == 200);
    auto okResNumCode = parseAlibabaResponse(200, "{\"Code\":200,\"Data\":{\"Translated\":\"ok\"}}", {});
    CHECK(okResNumCode.text == "ok");

    std::string secretAk = "LTAI5tSecretAK123";
    std::string secretSk = "VerySecretSK999";
    std::string sourceText = "机密原文 hello world";
    std::string errBody = "{\"Code\":\"InvalidAccessKeyId.NotFound\",\"Message\":\"AccessKey " +
                          secretAk + " invalid, sk=" + secretSk +                           " text=" + sourceText +
                          " token Bearer abc-def-123   extra\"}";
    try {
        (void)parseAlibabaResponse(403, errBody, {sourceText, secretAk, secretSk});
        CHECK(false);
    } catch (const TranslationException& e) {
        CHECK(e.fullMessage().find(secretAk) == std::string::npos);
        CHECK(e.fullMessage().find(secretSk) == std::string::npos);
        CHECK(e.fullMessage().find(sourceText) == std::string::npos);
        CHECK(e.fullMessage().find("abc-def-123") == std::string::npos);
        CHECK(e.fullMessage().find("[已脱敏]") != std::string::npos);
        CHECK(e.fullMessage().find("HTTP 403") != std::string::npos);
        CHECK(e.fullMessage().find("错误码") != std::string::npos);
        CHECK(e.fullMessage().find("：") != std::string::npos);
    }

    try {
        (void)parseAlibabaResponse(403, "{\"Code\":\"10010\",\"Message\":\"   \"}", {});
        CHECK(false);
    } catch (const TranslationException& e) {
        CHECK(e.fullMessage().find("机器翻译服务未开通") != std::string::npos);
        CHECK(e.fullMessage().find("   ") != std::string::npos); // 纯空白片段未吃掉说明中的空格
    }
    try {
        (void)parseAlibabaResponse(200, "not json", {});
        CHECK(false);
    } catch (const TranslationException& e) {
        CHECK(e.fullMessage().find("服务返回无效 JSON") != std::string::npos);
    }

    // 6. parseQwenResponse
    try {
        (void)parseQwenResponse(200, "{\"model\":\"qwen-mt-flash\",\"choices\":[{\"finish_reason\":\"length\",\"message\":{\"content\":\"半截\"}}]}", {});
        CHECK(false);
    } catch (const TranslationException& e) {
        CHECK(e.fullMessage().find("译文未完整返回") != std::string::npos);
    }
    auto qOk = parseQwenResponse(200, "{\"model\":\"qwen-mt-flash-2025\",\"choices\":[{\"finish_reason\":\"stop\",\"message\":{\"content\":\"译文\"}}]}", {});
    CHECK(qOk.text == "译文");
    CHECK(qOk.responseModel == "qwen-mt-flash-2025");
    try {
        (void)parseQwenResponse(400, "{\"error\":{\"code\":\"invalid_api_key\",\"message\":\"bad key\"}}", {});
        CHECK(false);
    } catch (const TranslationException& e) {
        CHECK(e.fullMessage().find("认证失败，请检查中国内地百炼 API Key") != std::string::npos);
        CHECK(e.code == "invalid_api_key");
    }

    // 7. isCandidate
    CHECK(isCandidate("take off"));
    CHECK(isCandidate("c++"));
    CHECK(isCandidate("c#"));
    CHECK(isCandidate("don't"));
    CHECK(isCandidate("it’s"));
    CHECK(isCandidate("hello world foo bar"));
    CHECK(!isCandidate("one two three four five"));
    CHECK(!isCandidate("你好"));
    CHECK(!isCandidate("hello."));
    CHECK(!isCandidate(std::string(49, 'a')));
    CHECK(!isCandidate("123"));
    CHECK(!isCandidate(""));
    CHECK(isCandidate("  hello  "));

    // 8. translationTarget
    CHECK(translationTarget("你好") == TargetLanguage::english);
    CHECK(translationTarget("hello") == TargetLanguage::chinese);
    CHECK(translationTarget("𠀀") == TargetLanguage::english);
    CHECK(targetCode(TargetLanguage::chinese) == "zh");
    CHECK(targetCode(TargetLanguage::english) == "en");

    // 9. mergeLines / mergeOcrBoxes
    CHECK(TextNormalizer::mergeLines("En-\ngine") == "Engine");
    CHECK(TextNormalizer::mergeLines("第一段\n\n第二段") == "第一段\n\n第二段");
    CHECK(TextNormalizer::mergeLines("hello\nworld") == "hello world");
    CHECK(TextNormalizer::mergeLines("你好\n世界") == "你好世界");
    CHECK(TextNormalizer::mergeLines("英文\n中文") == "英文中文");
    CHECK(TextNormalizer::mergeLines("句末。\n下一句") == "句末。\n下一句");
    CHECK(TextNormalizer::mergeLines("english\n中文") == "english 中文");
    std::vector<OcrBox> boxes = {
        {"world", 60, 10, 40, 20},
        {"hello", 10, 10, 40, 20},
        {"下一段", 10, 60, 50, 20}
    };
    CHECK(TextNormalizer::mergeOcrBoxes(boxes) == "hello world\n\n下一段");

    // 10. Session 与 SessionHistory
    Session s0 = Session::create("hello");
    CHECK(!s0.locked && s0.target == TargetLanguage::chinese);
    s0.publish("你好", OutputSource::machine);
    CHECK(s0.primary.has_value() && !s0.ai.has_value());
    Session s1 = Session::create("world", std::nullopt, &s0);
    CHECK(s1.primary.has_value() && s1.primary->version == s0.version);
    s1.publish("世界", OutputSource::machine);
    CHECK(s1.primary->version == s1.version);
    s1.publish("AI译文", OutputSource::ai);
    CHECK(s1.ai.has_value() && s1.ai->version == s1.version);
    Session oldVer = s1; // primary.version == s1.version
    Session s2 = Session::create("新的", TargetLanguage::english);
    CHECK(s2.locked && s2.target == TargetLanguage::english);
    s2.publish("AI", OutputSource::ai); // primary 属于旧 version 或空 -> 清空
    CHECK(s2.primary.has_value() == false && s2.ai.has_value());
    (void)oldVer;

    SessionHistory hist;
    CHECK(!hist.canGoBack() && !hist.canGoForward());
    Session cur = Session::create("草稿原文");
    for (int i = 0; i < 12; ++i) {
        Session s = Session::create("句" + std::to_string(i));
        s.publish("译" + std::to_string(i), OutputSource::machine);
        hist.record(s);
    }
    CHECK(hist.entries.size() == 10);
    CHECK(hist.index.has_value() && *hist.index == 9);
    // 同 version 原地替换
    Session replaceTarget = hist.entries[9];
    replaceTarget.source = "替换后";
    hist.record(replaceTarget);
    CHECK(hist.entries.size() == 10 && hist.entries[9].source == "替换后");
    // move 后退：index 有值时只写回 selection；beginEditing 后再后退会把 current 存入 draft
    auto back1 = hist.move(false, cur);
    CHECK(back1.has_value() && hist.index.value() == 8);
    CHECK(!hist.draft.has_value());
    hist.beginEditing();
    CHECK(!hist.index.has_value());
    auto backFromDraft = hist.move(false, cur);
    CHECK(backFromDraft.has_value() && hist.index.value() == 9);
    CHECK(hist.draft.has_value() && hist.draft->source == "草稿原文");
    CHECK(hist.canGoForward()); // 末尾存在 draft 时可前进
    // 从末尾前进 -> 返回 draft 并清空 index
    auto step = hist.move(true, cur);
    CHECK(!hist.index.has_value() && !hist.draft.has_value());
    CHECK(step.has_value() && step->source == "草稿原文");

    // 空版本输出不 record
    SessionHistory h2;
    h2.record(Session::create("无输出"));
    CHECK(h2.entries.empty());

    // 11. HotKeyShortcut
    CHECK(HotKeyShortcut::defaultFor(HotKeyAction::toggleInput).displayName() == L"Alt+Shift+T");
    CHECK(HotKeyShortcut::defaultFor(HotKeyAction::translateSelection).displayName() == L"Alt+Shift+D");
    CHECK(HotKeyShortcut::defaultFor(HotKeyAction::translateScreenshot).displayName() == L"Alt+Shift+S");
    CHECK((!HotKeyShortcut{0x54, kModShift}.isValid()));
    CHECK((!HotKeyShortcut{0x54, 0}.isValid()));
    CHECK((!HotKeyShortcut{0x54, kModCtrl | kModWin}.isValid()));
    CHECK((HotKeyShortcut{0x20, kModCtrl}.displayName() == L"Ctrl+空格"));
    CHECK((HotKeyShortcut{0x70, kModAlt}.keyName() == L"F1"));
    CHECK(defaultExcludedApps().size() == 8);

    // 12. JSON 解析器补充
    CHECK(!json::parse("{\"a\":1} trailing").has_value());
    CHECK(!json::parse("{\"a\":}").has_value());
    auto emojiJson = json::parse("\"\\uD83D\\uDE00\\n\"");
    CHECK(emojiJson.has_value() && emojiJson->str == "😀\n");
    CHECK(sourceLabel(OutputSource::ai) == "AI · Qwen-MT-Flash");

    std::cout << "断言总数: " << totalChecks << ", 失败数: " << failures << std::endl;
    return failures == 0 ? 0 : 1;
}
