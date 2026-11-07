import Foundation
import SQLite3
import XCTest
@testable import Dandan

final class LocalDictionaryTests: XCTestCase, @unchecked Sendable {
    func testCandidateRoutingIncludesShortEnglishTermsAndExcludesChineseAndSentences() {
        for text in ["temporary", " take off ", "mother-in-law", "don't", "don’t", "C++", "C#", "mp3", "one two three four", String(repeating: "a", count: 48)] {
            XCTAssertTrue(LocalDictionary.isCandidate(text), text)
        }
        for text in ["", "  ", "123", "😀", "临时文件", "银行", "𠀀", "English中文", "This is a temporary file.", "你好，世界", "bank\nriver", "bank\rriver", "bank\triver", "one two three four five", "hello!", "bank/river", String(repeating: "a", count: 49)] {
            XCTAssertFalse(LocalDictionary.isCandidate(text), text)
        }
    }

    func testDefinitionsRetainAllSensesAndDecodeLiteralNewlines() async throws {
        let url = try database(entries: [
            ("bank", "bæŋk", "n. 银行\\n河岸\\n\\nvt. 存款", "")
        ])
        defer { try? FileManager.default.removeItem(at: url) }

        let result = await LocalDictionary.lookup("bank", databaseURL: url)
        let definition = try definitionText(result)
        for sense in ["银行", "河岸", "存款"] {
            XCTAssertTrue(definition.contains(sense), sense)
        }
        XCTAssertTrue(definition.contains("银行\n河岸\n\nvt. 存款"))
        XCTAssertFalse(definition.contains("\\n"))
    }

    func testLookupNormalizesCaseWhitespaceAndApostrophes() async throws {
        let url = try database(entries: [
            ("bank", "", "银行", ""),
            ("don't", "", "不要", ""),
            ("take off", "", "起飞；脱下", "")
        ])
        defer { try? FileManager.default.removeItem(at: url) }

        for (term, expected) in [(" \nBANK\t ", "银行"), (" DON'T ", "不要"), (" Don’T ", "不要"), (" TAKE OFF ", "起飞；脱下")] {
            let result = await LocalDictionary.lookup(term, databaseURL: url)
            XCTAssertTrue(try definitionText(result).contains(expected), term)
        }
    }

    func testInflectedWordRetainsItsSensesAndAllLemmaSenses() async throws {
        let url = try database(entries: [
            ("gave", "ɡeɪv", "v. 给了\\n交付了", "p:gave/0:give/d:given"),
            ("give", "ɡɪv", "v. 给\\n赠送\\n让步", "p:gave/d:given")
        ])
        defer { try? FileManager.default.removeItem(at: url) }

        let result = await LocalDictionary.lookup("gave", databaseURL: url)
        let definition = try definitionText(result)
        for sense in ["给了", "交付了", "赠送", "让步"] {
            XCTAssertTrue(definition.contains(sense), sense)
        }
        XCTAssertTrue(definition.contains("v. 给\n"))
    }

    func testMissingLemmaDoesNotDiscardExistingDefinition() async throws {
        let url = try database(entries: [("gave", "", "给了\\n交付了", "0:give")])
        defer { try? FileManager.default.removeItem(at: url) }

        let result = await LocalDictionary.lookup("gave", databaseURL: url)
        let definition = try definitionText(result)
        XCTAssertTrue(definition.contains("给了"))
        XCTAssertTrue(definition.contains("交付了"))
    }

    func testLemmaLookupStopsAfterOneHopEvenWhenExchangeCycles() async throws {
        let url = try database(entries: [
            ("gave", "", "过去式义项", "0:give"),
            ("give", "", "原形义项", "0:given"),
            ("given", "", "不应出现的第三跳义项", "0:gave"),
            ("self", "", "自身义项", "0:self")
        ])
        defer { try? FileManager.default.removeItem(at: url) }

        let result = await LocalDictionary.lookup("gave", databaseURL: url)
        let definition = try definitionText(result)
        XCTAssertTrue(definition.contains("过去式义项"))
        XCTAssertTrue(definition.contains("原形义项"))
        XCTAssertFalse(definition.contains("不应出现的第三跳义项"))

        let selfResult = await LocalDictionary.lookup("self", databaseURL: url)
        XCTAssertTrue(try definitionText(selfResult).contains("自身义项"))
    }

    func testMissingAndWhitespaceOnlyDefinitionsAreNotFound() async throws {
        let url = try database(entries: [
            ("empty", "", "", ""),
            ("blank", "blæŋk", " \n\t ", ""),
            ("escaped", "", " \\n ", "")
        ])
        defer { try? FileManager.default.removeItem(at: url) }

        for term in ["absent", "empty", "blank", "escaped"] {
            let result = await LocalDictionary.lookup(term, databaseURL: url)
            XCTAssertEqual(result, .notFound, term)
        }
    }

    func testMissingDatabaseIsUnavailableAndNeverCreated() async {
        let url = temporaryDatabaseURL()
        defer { try? FileManager.default.removeItem(at: url) }
        XCTAssertFalse(FileManager.default.fileExists(atPath: url.path))

        let result = await LocalDictionary.lookup("bank", databaseURL: url)

        XCTAssertEqual(result, .unavailable)
        XCTAssertFalse(FileManager.default.fileExists(atPath: url.path))
    }

    func testCorruptDatabaseIsUnavailableAndUnchanged() async throws {
        let url = temporaryDatabaseURL()
        defer { try? FileManager.default.removeItem(at: url) }
        let original = Data("not a SQLite database".utf8)
        try original.write(to: url)

        let result = await LocalDictionary.lookup("bank", databaseURL: url)

        XCTAssertEqual(result, .unavailable)
        XCTAssertEqual(try Data(contentsOf: url), original)
    }

    func testIncompatibleSchemaAndVersionAreUnavailable() async throws {
        let schemas = [
            "PRAGMA user_version=1; CREATE TABLE unrelated(word TEXT);",
            "PRAGMA user_version=1; CREATE TABLE entries(word TEXT PRIMARY KEY, translation TEXT NOT NULL) WITHOUT ROWID;",
            Self.schema.replacingOccurrences(of: "user_version=1", with: "user_version=0"),
            Self.schema.replacingOccurrences(of: "user_version=1", with: "user_version=2")
        ]
        for schema in schemas {
            let url = try database(schema: schema)
            defer { try? FileManager.default.removeItem(at: url) }
            let original = try Data(contentsOf: url)

            let result = await LocalDictionary.lookup("bank", databaseURL: url)

            XCTAssertEqual(result, .unavailable, schema)
            XCTAssertEqual(try Data(contentsOf: url), original)
        }
    }

    func testSQLSpecialCharactersNeverMatchOtherEntriesOrChangeDatabase() async throws {
        let url = try database(entries: [
            ("bank", "", "银行", ""),
            ("don't", "", "不要", "")
        ])
        defer { try? FileManager.default.removeItem(at: url) }
        let original = try Data(contentsOf: url)

        for term in ["' OR 1=1 --", "bank' OR 'x'='x", "bank'; DROP TABLE entries; --", "%", "_"] {
            let result = await LocalDictionary.lookup(term, databaseURL: url)
            XCTAssertEqual(result, .notFound, term)
        }
        let apostropheResult = await LocalDictionary.lookup("don't", databaseURL: url)
        XCTAssertTrue(try definitionText(apostropheResult).contains("不要"))
        let bankResult = await LocalDictionary.lookup("bank", databaseURL: url)
        XCTAssertTrue(try definitionText(bankResult).contains("银行"))
        XCTAssertEqual(try Data(contentsOf: url), original)
    }

    private static let schema = """
        PRAGMA user_version=1;
        CREATE TABLE entries(
            word TEXT PRIMARY KEY,
            phonetic TEXT NOT NULL,
            translation TEXT NOT NULL,
            exchange TEXT NOT NULL
        ) WITHOUT ROWID;
        """

    private func temporaryDatabaseURL() -> URL {
        FileManager.default.temporaryDirectory
            .appendingPathComponent("dandan-dictionary-\(UUID().uuidString).sqlite")
    }

    private func database(
        entries: [(String, String, String, String)] = [],
        schema: String = LocalDictionaryTests.schema
    ) throws -> URL {
        let url = temporaryDatabaseURL()
        var database: OpaquePointer?
        let status = sqlite3_open_v2(url.path, &database, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nil)
        defer { sqlite3_close(database) }
        do {
            guard status == SQLITE_OK, let database else {
                throw NSError(domain: "LocalDictionaryTests.SQLite", code: Int(status))
            }
            let inserts = entries.map { word, phonetic, translation, exchange in
                let values = [word, phonetic, translation, exchange].map {
                    "'" + $0.replacingOccurrences(of: "'", with: "''") + "'"
                }.joined(separator: ",")
                return "INSERT INTO entries(word, phonetic, translation, exchange) VALUES (\(values));"
            }.joined(separator: "\n")
            let result = sqlite3_exec(database, schema + "\n" + inserts, nil, nil, nil)
            guard result == SQLITE_OK else {
                throw NSError(domain: "LocalDictionaryTests.SQLite", code: Int(result), userInfo: [
                    NSLocalizedDescriptionKey: String(cString: sqlite3_errmsg(database))
                ])
            }
            return url
        } catch {
            try? FileManager.default.removeItem(at: url)
            throw error
        }
    }

    private func definitionText(
        _ result: DictionaryLookupResult,
        file: StaticString = #filePath,
        line: UInt = #line
    ) throws -> String {
        guard case let .definition(text) = result else {
            XCTFail("Expected a dictionary definition, received \(result)", file: file, line: line)
            throw NSError(domain: "LocalDictionaryTests.Definition", code: 1)
        }
        return text
    }
}
