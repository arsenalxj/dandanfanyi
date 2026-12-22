import Foundation
import TranslationCore

struct TranslationSession {
    struct Output {
        enum Source: String {
            case dictionary = "离线 · ECDICT"
            case machine = "机翻 · 阿里云"
            case ai = "AI · Qwen-MT-Flash"
        }
        let publication = UUID()
        let version: UUID
        let source: Source
        let text: String
    }

    let version = UUID()
    let source: String
    let target: TargetLanguage
    let locked: Bool
    var needsExternalConfirmation = false
    var primary: Output?
    var ai: Output?
    var selection = NSRange(location: 0, length: 0)

    init(_ source: String = "", lock: TargetLanguage? = nil, retaining old: TranslationSession? = nil) {
        self.source = source
        target = lock ?? translationTarget(for: source)
        locked = lock != nil
        if !source.isEmpty {
            needsExternalConfirmation = old?.needsExternalConfirmation ?? false
            primary = old?.primary
            ai = old?.ai
        }
    }

    mutating func publish(_ text: String, from provider: Output.Source) {
        let output = Output(version: version, source: provider, text: text)
        if provider == .ai {
            ai = output
            // 新原文单独触发 AI 翻译成功时，清除上一条过期的旧主译文，避免跨任务残留。
            if primary?.version != version { primary = nil }
        } else {
            primary = output
            // 新原文产出新主译文/词典结果时，清除上一条过期的旧 AI 译文，避免旧 AI 占屏残留。
            if ai?.version != version { ai = nil }
        }
    }
}

/// 浏览指针不占名额；在旧记录中重译只替换该记录，编辑后的新版本追加到末尾。
struct SessionHistory {
    private var entries: [TranslationSession] = []
    private var draft: TranslationSession?
    private var index: Int?

    var canGoBack: Bool { (index ?? entries.count) > 0 }
    var canGoForward: Bool {
        guard let index else { return false }
        return index + 1 < entries.count || draft != nil
    }

    mutating func beginEditing() {
        index = nil
        draft = nil
    }

    mutating func record(_ session: TranslationSession) {
        var entry = session
        if entry.primary?.version != entry.version { entry.primary = nil }
        if entry.ai?.version != entry.version { entry.ai = nil }
        guard entry.primary != nil || entry.ai != nil else { return }
        if let index, entries[index].version == entry.version {
            entries[index] = entry
        } else {
            entries.append(entry)
            if entries.count > 10 { entries.removeFirst() }
            index = entries.count - 1
        }
    }

    mutating func move(forward: Bool, from current: TranslationSession) -> TranslationSession? {
        guard forward ? canGoForward : canGoBack else { return nil }
        if let index { entries[index].selection = current.selection } else { draft = current }
        let next = (index ?? entries.count) + (forward ? 1 : -1)
        if next == entries.count {
            defer { beginEditing() }
            return draft
        }
        index = next
        return entries[next]
    }
}
