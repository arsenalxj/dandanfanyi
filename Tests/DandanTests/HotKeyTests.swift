import AppKit
import Carbon
import XCTest
@testable import Dandan

final class HotKeyTests: XCTestCase, @unchecked Sendable {
    @MainActor
    private func event(keyCode: Int, flags: NSEvent.ModifierFlags, type: NSEvent.EventType = .keyDown) throws -> NSEvent {
        try XCTUnwrap(NSEvent.keyEvent(
            with: type, location: .zero, modifierFlags: flags, timestamp: 0,
            windowNumber: 0, context: nil, characters: "文", charactersIgnoringModifiers: "文",
            isARepeat: false, keyCode: UInt16(keyCode)
        ))
    }

    @MainActor
    func testDefaultsAndPhysicalKeyDisplayIgnoreInputCharacters() throws {
        XCTAssertEqual(HotKeyShortcut.defaultShortcut.displayName, "⌥⇧T")
        XCTAssertEqual(HotKeyShortcut.defaultSelection.displayName, "⌥⇧D")
        XCTAssertEqual(HotKeyShortcut.defaultScreenshot.displayName, "⌥⇧S")
        let shortcut = try XCTUnwrap(HotKeyShortcut(event: event(
            keyCode: kVK_ANSI_T, flags: [.control, .option, .command, .shift, .capsLock]
        )))
        XCTAssertEqual(shortcut.keyCode, UInt32(kVK_ANSI_T))
        XCTAssertEqual(shortcut.modifiers, UInt32(controlKey | optionKey | cmdKey | shiftKey))
        XCTAssertEqual(shortcut.displayName, "⌃⌥⇧⌘T")
        XCTAssertEqual(try JSONDecoder().decode(HotKeyShortcut.self, from: JSONEncoder().encode(shortcut)), shortcut)
    }

    @MainActor
    func testAllSupportedPhysicalKeys() throws {
        let letters = [kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E,
                       kVK_ANSI_F, kVK_ANSI_G, kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J,
                       kVK_ANSI_K, kVK_ANSI_L, kVK_ANSI_M, kVK_ANSI_N, kVK_ANSI_O,
                       kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R, kVK_ANSI_S, kVK_ANSI_T,
                       kVK_ANSI_U, kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X, kVK_ANSI_Y, kVK_ANSI_Z]
        let digits = [kVK_ANSI_0, kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4,
                      kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9]
        let functions = [kVK_F1, kVK_F2, kVK_F3, kVK_F4, kVK_F5, kVK_F6, kVK_F7,
                         kVK_F8, kVK_F9, kVK_F10, kVK_F11, kVK_F12, kVK_F13,
                         kVK_F14, kVK_F15, kVK_F16, kVK_F17, kVK_F18, kVK_F19, kVK_F20]
        let keys = letters + digits + functions + [kVK_Space, kVK_LeftArrow, kVK_RightArrow, kVK_UpArrow, kVK_DownArrow]
        var names = "ABCDEFGHIJKLMNOPQRSTUVWXYZ".map { String($0) }
        names += (0...9).map { String($0) }
        names += (1...20).map { "F\($0)" }
        names += ["空格", "←", "→", "↑", "↓"]
        for (key, name) in zip(keys, names) {
            let shortcut = try XCTUnwrap(HotKeyShortcut(event: event(keyCode: key, flags: [.option, .function, .numericPad])))
            XCTAssertEqual(shortcut.displayName, "⌥" + name)
            XCTAssertEqual(shortcut.modifiers, UInt32(optionKey))
        }
    }

    @MainActor
    func testRejectsMissingRequiredModifiersUnsupportedKeysAndKeyUp() throws {
        for flags in [NSEvent.ModifierFlags(), .shift, .capsLock, [.shift, .function]] {
            XCTAssertNil(HotKeyShortcut(event: try event(keyCode: kVK_ANSI_A, flags: flags)))
        }
        for key in [kVK_Escape, kVK_Return, kVK_Tab, kVK_Delete, kVK_Command, kVK_ANSI_Minus, 255] {
            XCTAssertNil(HotKeyShortcut(event: try event(keyCode: key, flags: .command)))
        }
        XCTAssertNil(HotKeyShortcut(event: try event(keyCode: kVK_ANSI_A, flags: .command, type: .keyUp)))
    }

    @MainActor
    private func isolatedDefaults() throws -> (UserDefaults, String) {
        let name = "HotKeyTests." + UUID().uuidString
        return (try XCTUnwrap(UserDefaults(suiteName: name)), name)
    }

    @MainActor
    func testLegacyMigrationPreservesCustomToggleAndMarksDuplicateNewAction() throws {
        let (defaults, suite) = try isolatedDefaults()
        defer { defaults.removePersistentDomain(forName: suite) }

        // 老用户将唤起键自定义为 ⌥⇧D（与新增划词默认键重复）
        defaults.set(try JSONEncoder().encode(HotKeyShortcut.defaultSelection), forKey: HotKeyManager.legacyDefaultsKey)
        let manager = HotKeyManager(defaults: defaults) { _ in }
        defer { manager.unregisterAll() }
        XCTAssertEqual(manager.shortcut(for: .toggleInput), .defaultSelection)
        XCTAssertEqual(manager.shortcut(for: .translateSelection), .defaultSelection)

        manager.register(.toggleInput)
        let selectionStatus = manager.register(.translateSelection)
        XCTAssertEqual(selectionStatus, OSStatus(eventHotKeyExistsErr))
        XCTAssertNotNil(manager.conflictDescription(for: .translateSelection))
        XCTAssertTrue(manager.hasConflict)
    }

    @MainActor
    private func registerExternally(_ shortcut: HotKeyShortcut) -> (OSStatus, EventHotKeyRef?) {
        var ref: EventHotKeyRef?
        let status = RegisterEventHotKey(
            shortcut.keyCode, shortcut.modifiers,
            EventHotKeyID(signature: 0x54455354, id: shortcut.keyCode),
            GetApplicationEventTarget(), UInt32(kEventHotKeyExclusive), &ref
        )
        return (status, ref)
    }

    @MainActor
    private func reserveAvailableShortcut() throws -> (HotKeyShortcut, EventHotKeyRef) {
        _ = NSApplication.shared
        for key in [kVK_F20, kVK_F19, kVK_F18, kVK_F17, kVK_F16, kVK_F15, kVK_F14, kVK_F13] {
            let shortcut = HotKeyShortcut(keyCode: UInt32(key), modifiers: UInt32(controlKey | optionKey | cmdKey | shiftKey))
            let (status, ref) = registerExternally(shortcut)
            if status == noErr { return (shortcut, try XCTUnwrap(ref)) }
            if let ref { UnregisterEventHotKey(ref) }
            guard status == OSStatus(eventHotKeyExistsErr) else {
                throw NSError(domain: "HotKeyTests.Carbon", code: Int(status))
            }
        }
        throw XCTSkip("测试专用 F13–F20 组合均已被其他程序占用")
    }

    @MainActor
    func testRealConflictAndDuplicatePreserveOldRegistrationThenReplacementPersists() throws {
        let (defaults, suite) = try isolatedDefaults()
        defer { defaults.removePersistentDomain(forName: suite) }

        let (k1, r1) = try reserveAvailableShortcut()
        var hold1: EventHotKeyRef? = r1
        defer { if let hold1 { UnregisterEventHotKey(hold1) } }
        let (k2, r2) = try reserveAvailableShortcut()
        var hold2: EventHotKeyRef? = r2
        defer { if let hold2 { UnregisterEventHotKey(hold2) } }
        let (k3, r3) = try reserveAvailableShortcut()
        var hold3: EventHotKeyRef? = r3
        defer { if let hold3 { UnregisterEventHotKey(hold3) } }
        let (k4, r4) = try reserveAvailableShortcut()
        var hold4: EventHotKeyRef? = r4
        defer { if let hold4 { UnregisterEventHotKey(hold4) } }

        let saved: [String: HotKeyShortcut] = [
            HotKeyAction.toggleInput.rawValue: k1,
            HotKeyAction.translateSelection.rawValue: k2,
            HotKeyAction.translateScreenshot.rawValue: k3
        ]
        defaults.set(try JSONEncoder().encode(saved), forKey: HotKeyManager.defaultsKey)

        UnregisterEventHotKey(r1); hold1 = nil
        UnregisterEventHotKey(r2); hold2 = nil
        UnregisterEventHotKey(r3); hold3 = nil

        let manager = HotKeyManager(defaults: defaults) { _ in }
        defer { manager.unregisterAll() }
        manager.registerAll()

        // 应用内重复冲突拒绝
        XCTAssertEqual(manager.update(.toggleInput, to: k2), .duplicate(.translateSelection))
        XCTAssertEqual(manager.shortcut(for: .toggleInput), k1)

        // 系统占用冲突保留旧键（k4 被外部占用）
        XCTAssertEqual(manager.update(.toggleInput, to: k4), .systemConflict(OSStatus(eventHotKeyExistsErr)))
        XCTAssertEqual(manager.shortcut(for: .toggleInput), k1)
        XCTAssertTrue(manager.isRegistered(.toggleInput))

        // 释放 k4 后替换成功并释放旧键 k1
        UnregisterEventHotKey(r4); hold4 = nil
        XCTAssertEqual(manager.update(.toggleInput, to: k4), .success)
        XCTAssertEqual(manager.shortcut(for: .toggleInput), k4)
        let (oldStatus, oldRef) = registerExternally(k1)
        hold1 = oldRef
        XCTAssertEqual(oldStatus, noErr)
    }

    @MainActor
    func testRestoreDefaultsReassignsExistingRegistrationsWithoutReleasingThem() throws {
        let (defaults, suite) = try isolatedDefaults()
        defer { defaults.removePersistentDomain(forName: suite) }
        var reserved: [(HotKeyShortcut, EventHotKeyRef)] = []
        defer { for (_, ref) in reserved { UnregisterEventHotKey(ref) } }
        for _ in HotKeyAction.allCases { reserved.append(try reserveAvailableShortcut()) }
        let keys = reserved.map(\.0)
        let targets: [HotKeyAction: HotKeyShortcut] = [.toggleInput: keys[0], .translateSelection: keys[1], .translateScreenshot: keys[2]]
        let manager = HotKeyManager(defaults: defaults) { _ in }
        defer { manager.unregisterAll() }
        for (_, ref) in reserved { UnregisterEventHotKey(ref) }
        reserved.removeAll()
        XCTAssertEqual(manager.replaceAll(with: [.toggleInput: keys[1], .translateSelection: keys[0], .translateScreenshot: keys[2]]), .success)
        XCTAssertEqual(manager.replaceAll(with: targets), .success)
        for action in HotKeyAction.allCases {
            let expected = try XCTUnwrap(targets[action])
            XCTAssertEqual(manager.shortcut(for: action), expected)
            let (status, ref) = registerExternally(expected)
            if let ref { UnregisterEventHotKey(ref) }
            XCTAssertEqual(status, OSStatus(eventHotKeyExistsErr))
        }
    }

    @MainActor
    func testRelaunchHandsOffAllKeysAndRollsBackInvalidReplacement() async throws {
        let (defaults, suite) = try isolatedDefaults()
        defer { defaults.removePersistentDomain(forName: suite) }
        var reserved: [(HotKeyShortcut, EventHotKeyRef)] = []
        defer { for (_, ref) in reserved { UnregisterEventHotKey(ref) } }
        for _ in HotKeyAction.allCases { reserved.append(try reserveAvailableShortcut()) }
        let bindings = Dictionary(uniqueKeysWithValues: zip(HotKeyAction.allCases, reserved.map(\.0)))
        let original = HotKeyManager(defaults: defaults) { _ in }
        let replacement: HotKeyManager
        defer { original.unregisterAll() }
        for (_, ref) in reserved { UnregisterEventHotKey(ref) }
        reserved.removeAll()
        XCTAssertEqual(original.replaceAll(with: bindings), .success)
        replacement = HotKeyManager(defaults: defaults) { _ in }
        defer { replacement.unregisterAll() }
        var exits = 0
        for pid in [pid_t(-1), getpid(), pid_t(0)] {
            do {
                try await PermissionManager.relaunchApp(hotKeys: original, start: {
                    if pid < 0 { throw CocoaError(.executableNotLoadable) }
                    return pid
                }, terminate: { exits += 1 })
                XCTFail("启动失败或仍指向当前实例时不能退出")
            } catch {
                XCTAssertEqual(exits, 0)
                for action in HotKeyAction.allCases { XCTAssertTrue(original.isRegistered(action)) }
            }
        }
        try await PermissionManager.relaunchApp(hotKeys: original, start: {
            replacement.registerAll()
            for action in HotKeyAction.allCases {
                XCTAssertTrue(replacement.isRegistered(action))
                XCTAssertEqual(replacement.shortcut(for: action), bindings[action])
            }
            return getpid() + 1
        }, terminate: { exits += 1 })
        XCTAssertEqual(exits, 1)
        for action in HotKeyAction.allCases { XCTAssertFalse(original.isRegistered(action)) }
    }

    @MainActor
    func testRestoreDefaultsRollsBackAtomicallyOnExternalConflict() throws {
        let (defaults, suite) = try isolatedDefaults()
        defer { defaults.removePersistentDomain(forName: suite) }

        let (k1, r1) = try reserveAvailableShortcut()
        var hold1: EventHotKeyRef? = r1
        defer { if let hold1 { UnregisterEventHotKey(hold1) } }
        let (k2, r2) = try reserveAvailableShortcut()
        var hold2: EventHotKeyRef? = r2
        defer { if let hold2 { UnregisterEventHotKey(hold2) } }
        let (k3, r3) = try reserveAvailableShortcut()
        var hold3: EventHotKeyRef? = r3
        defer { if let hold3 { UnregisterEventHotKey(hold3) } }

        let saved: [String: HotKeyShortcut] = [
            HotKeyAction.toggleInput.rawValue: k1,
            HotKeyAction.translateSelection.rawValue: k2,
            HotKeyAction.translateScreenshot.rawValue: k3
        ]
        defaults.set(try JSONEncoder().encode(saved), forKey: HotKeyManager.defaultsKey)
        UnregisterEventHotKey(r1); hold1 = nil
        UnregisterEventHotKey(r2); hold2 = nil
        UnregisterEventHotKey(r3); hold3 = nil

        let manager = HotKeyManager(defaults: defaults) { _ in }
        defer { manager.unregisterAll() }
        manager.registerAll()

        // 外部抢占默认截图键 ⌥⇧S，验证恢复默认整体回滚，不出现半成功状态
        let (blockStatus, blockRef) = registerExternally(.defaultScreenshot)
        defer { if let blockRef { UnregisterEventHotKey(blockRef) } }
        // 默认键已被用户的应用注册时，直接利用现有冲突，不注销对方的绑定。
        XCTAssertTrue(blockStatus == noErr || blockStatus == OSStatus(eventHotKeyExistsErr))

        XCTAssertEqual(manager.restoreDefaults(), .systemConflict(OSStatus(eventHotKeyExistsErr)))
        XCTAssertEqual(manager.shortcut(for: .toggleInput), k1)
        XCTAssertEqual(manager.shortcut(for: .translateSelection), k2)
        XCTAssertEqual(manager.shortcut(for: .translateScreenshot), k3)
        XCTAssertTrue(manager.isRegistered(.toggleInput))
        XCTAssertTrue(manager.isRegistered(.translateSelection))
        XCTAssertTrue(manager.isRegistered(.translateScreenshot))
    }
}
