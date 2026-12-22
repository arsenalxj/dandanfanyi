import Foundation
import SQLite3

enum DictionaryLookupResult: Sendable, Equatable {
    case definition(String)
    case notFound
    case unavailable
}

actor LocalDictionary {
    static let shared = LocalDictionary()

    private final class Connection {
        var database: OpaquePointer?
        var statement: OpaquePointer?
        var path: String

        init(database: OpaquePointer, statement: OpaquePointer, path: String) {
            self.database = database
            self.statement = statement
            self.path = path
        }

        deinit {
            if let statement { sqlite3_finalize(statement) }
            if let database { sqlite3_close(database) }
        }
    }

    private var connection: Connection?

    nonisolated static func isCandidate(_ text: String) -> Bool {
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
        return await shared.query(term, databaseURL: url)
    }

    static func lookup(_ term: String, databaseURL: URL) async -> DictionaryLookupResult {
        await LocalDictionary().query(term, databaseURL: databaseURL)
    }

    func close() {
        connection = nil
    }

    func query(_ term: String, databaseURL: URL) -> DictionaryLookupResult {
        guard let statement = ensureStatement(for: databaseURL) else { return .unavailable }
        do {
            let key = Self.normalized(term)
            guard let found = try Self.entry(for: key, using: statement),
                  !found.translation.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
                return .notFound
            }
            var text = found.displayText
            if let field = found.exchange.split(separator: "/").first(where: { $0.hasPrefix("0:") }) {
                let lemma = Self.normalized(String(field.dropFirst(2)))
                if !lemma.isEmpty, lemma != key, let base = try Self.entry(for: lemma, using: statement),
                   !base.translation.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                    text += "\n\n原形释义 · " + base.displayText
                }
            }
            return .definition(text)
        } catch {
            close()
            return .unavailable
        }
    }

    private func ensureStatement(for url: URL) -> OpaquePointer? {
        if let connection, connection.path == url.path, let statement = connection.statement {
            return statement
        }
        close()
        var db: OpaquePointer?
        guard sqlite3_open_v2(url.path, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nil) == SQLITE_OK,
              let db else {
            sqlite3_close(db)
            return nil
        }
        var version: OpaquePointer?
        let versionOK = sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &version, nil) == SQLITE_OK
            && sqlite3_step(version) == SQLITE_ROW
            && sqlite3_column_int(version, 0) == 1
        sqlite3_finalize(version)
        guard versionOK else {
            sqlite3_close(db)
            return nil
        }
        var stmt: OpaquePointer?
        guard sqlite3_prepare_v2(
            db, "SELECT word, phonetic, translation, exchange FROM entries WHERE word = ?", -1, &stmt, nil
        ) == SQLITE_OK, let stmt else {
            sqlite3_finalize(stmt)
            sqlite3_close(db)
            return nil
        }
        connection = Connection(database: db, statement: stmt, path: url.path)
        return stmt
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

    private static func entry(for word: String, using statement: OpaquePointer) throws -> Entry? {
        try word.withCString { value in
            defer { sqlite3_reset(statement); sqlite3_clear_bindings(statement) }
            guard sqlite3_bind_text(statement, 1, value, -1, nil) == SQLITE_OK else { throw ReadError.invalidDatabase }
            switch sqlite3_step(statement) {
            case SQLITE_DONE: return nil
            case SQLITE_ROW:
                guard (0..<4).allSatisfy({ sqlite3_column_type(statement, Int32($0)) == SQLITE_TEXT }) else {
                    throw ReadError.invalidDatabase
                }
                return Entry(
                    word: String(cString: sqlite3_column_text(statement, 0)),
                    phonetic: String(cString: sqlite3_column_text(statement, 1)),
                    translation: String(cString: sqlite3_column_text(statement, 2)).replacingOccurrences(of: "\\n", with: "\n"),
                    exchange: String(cString: sqlite3_column_text(statement, 3))
                )
            default: throw ReadError.invalidDatabase
            }
        }
    }
}
