import Foundation
import SQLite3

enum DictionaryLookupResult: Sendable, Equatable {
    case definition(String)
    case notFound
    case unavailable
}

struct LocalDictionary {
    static func isCandidate(_ text: String) -> Bool {
        let term = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !term.isEmpty, term.count <= 48 else { return false }
        var hasLetter = false
        for scalar in term.unicodeScalars {
            switch scalar.value {
            case 65...90, 97...122: hasLetter = true
            case 48...57, 32, 39, 45, 43, 35, 0x2019: break
            default: return false
            }
        }
        return hasLetter && term.split(separator: " ").count <= 4
    }

    static func lookup(_ term: String) async -> DictionaryLookupResult {
        guard let url = AppResources.bundle?.url(forResource: "ECDICT", withExtension: "sqlite") else {
            return .unavailable
        }
        return await lookup(term, databaseURL: url)
    }

    static func lookup(_ term: String, databaseURL: URL) async -> DictionaryLookupResult {
        await Task.detached(priority: .userInitiated) {
            read(term, databaseURL: databaseURL)
        }.value
    }

    private struct Entry {
        let word: String
        let phonetic: String
        let translation: String
        let exchange: String

        var displayText: String {
            let heading = phonetic.isEmpty ? word : "\(word)  /\(phonetic)/"
            return heading + "\n" + translation
        }
    }

    private enum ReadError: Error { case invalidDatabase }

    private static func normalized(_ term: String) -> String {
        term.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
            .replacingOccurrences(of: "’", with: "'")
    }

    private static func read(_ term: String, databaseURL: URL) -> DictionaryLookupResult {
        var database: OpaquePointer?
        let opened = sqlite3_open_v2(databaseURL.path, &database, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nil)
        defer { sqlite3_close(database) }
        guard opened == SQLITE_OK else { return .unavailable }

        var version: OpaquePointer?
        defer { sqlite3_finalize(version) }
        guard sqlite3_prepare_v2(database, "PRAGMA user_version", -1, &version, nil) == SQLITE_OK,
              sqlite3_step(version) == SQLITE_ROW, sqlite3_column_int(version, 0) == 1 else { return .unavailable }

        var statement: OpaquePointer?
        defer { sqlite3_finalize(statement) }
        guard sqlite3_prepare_v2(database,
            "SELECT word, phonetic, translation, exchange FROM entries WHERE word = ?", -1, &statement, nil) == SQLITE_OK
        else { return .unavailable }

        func entry(for word: String) throws -> Entry? {
            try word.withCString { value in
                // 字符串在 step 完成前保持存活，避免 SQLite 再复制查询键。
                defer { sqlite3_reset(statement); sqlite3_clear_bindings(statement) }
                guard sqlite3_bind_text(statement, 1, value, -1, nil) == SQLITE_OK else { throw ReadError.invalidDatabase }
                switch sqlite3_step(statement) {
                case SQLITE_DONE: return nil
                case SQLITE_ROW:
                    guard (0..<4).allSatisfy({ sqlite3_column_type(statement, Int32($0)) == SQLITE_TEXT }) else {
                        throw ReadError.invalidDatabase
                    }
                    return Entry(word: String(cString: sqlite3_column_text(statement, 0)),
                                 phonetic: String(cString: sqlite3_column_text(statement, 1)),
                                 translation: String(cString: sqlite3_column_text(statement, 2)).replacingOccurrences(of: "\\n", with: "\n"),
                                 exchange: String(cString: sqlite3_column_text(statement, 3)))
                default: throw ReadError.invalidDatabase
                }
            }
        }

        do {
            let key = normalized(term)
            guard let found = try entry(for: key),
                  !found.translation.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return .notFound }
            var text = found.displayText
            if let field = found.exchange.split(separator: "/").first(where: { $0.hasPrefix("0:") }) {
                let lemma = normalized(String(field.dropFirst(2)))
                if !lemma.isEmpty, lemma != key, let base = try entry(for: lemma),
                   !base.translation.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                    text += "\n\n原形释义 · " + base.displayText
                }
            }
            return .definition(text)
        } catch {
            return .unavailable
        }
    }
}
