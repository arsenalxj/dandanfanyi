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
    func testDefaultAndPhysicalKeyDisplayIgnoreInputCharacters() throws {
        XCTAssertEqual(HotKeyShortcut.defaultShortcut.displayName, "⌃⌥⌘T")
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
        for flag in [NSEvent.ModifierFlags.control, .option, .command] {
            XCTAssertNotNil(HotKeyShortcut(event: try event(keyCode: kVK_ANSI_A, flags: flag)))
        }
    }

    @MainActor
    private func isolatedDefaults() throws -> (UserDefaults, String) {
        let name = "HotKeyTests." + UUID().uuidString
        return (try XCTUnwrap(UserDefaults(suiteName: name)), name)
    }

    @MainActor
    func testMissingCorruptAndInvalidPreferencesFallBackWithoutOverwriting() throws {
        let (defaults, suite) = try isolatedDefaults()
        defer { defaults.removePersistentDomain(forName: suite) }
        let absent = GlobalHotKey(defaults: defaults) {}
        XCTAssertEqual(absent.shortcut, .defaultShortcut)
        XCTAssertNil(absent.registrationStatus)
        XCTAssertFalse(absent.isRegistered)
        XCTAssertNil(defaults.object(forKey: GlobalHotKey.defaultsKey))
        let invalidValues = [
            Data("not json".utf8),
            try JSONEncoder().encode(HotKeyShortcut(keyCode: UInt32(kVK_ANSI_T), modifiers: UInt32(shiftKey))),
            try JSONEncoder().encode(HotKeyShortcut(keyCode: 255, modifiers: UInt32(cmdKey))),
            try JSONEncoder().encode(HotKeyShortcut(keyCode: UInt32(kVK_ANSI_T), modifiers: UInt32(cmdKey) | (1 << 31)))
        ]
        for data in invalidValues {
            defaults.set(data, forKey: GlobalHotKey.defaultsKey)
            let hotKey = GlobalHotKey(defaults: defaults) {}
            XCTAssertEqual(hotKey.shortcut, .defaultShortcut)
            XCTAssertEqual(defaults.data(forKey: GlobalHotKey.defaultsKey), data)
        }
        XCTAssertTrue(GlobalHotKey.failureDescription(OSStatus(eventHotKeyExistsErr)).contains("占用"))
        XCTAssertTrue(GlobalHotKey.failureDescription(OSStatus(paramErr)).contains(String(paramErr)))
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
    func testRealConflictPreservesOldRegistrationThenReplacementPersistsAndReleasesIt() throws {
        let (defaults, suite) = try isolatedDefaults()
        defer { defaults.removePersistentDomain(forName: suite) }
        let (oldShortcut, reservedOld) = try reserveAvailableShortcut()
        var oldReservation: EventHotKeyRef? = reservedOld
        defer { if let oldReservation { UnregisterEventHotKey(oldReservation) } }
        let (newShortcut, reservedNew) = try reserveAvailableShortcut()
        var newReservation: EventHotKeyRef? = reservedNew
        defer { if let newReservation { UnregisterEventHotKey(newReservation) } }
        let oldData = try JSONEncoder().encode(oldShortcut)
        defaults.set(oldData, forKey: GlobalHotKey.defaultsKey)
        let hotKey = GlobalHotKey(defaults: defaults) {}
        defer { hotKey.unregister() }
        XCTAssertEqual(hotKey.shortcut, oldShortcut)
        UnregisterEventHotKey(reservedOld)
        oldReservation = nil
        XCTAssertEqual(hotKey.register(), noErr)
        XCTAssertEqual(hotKey.register(), noErr)
        XCTAssertEqual(hotKey.update(oldShortcut), noErr)
        XCTAssertTrue(hotKey.isRegistered)
        XCTAssertEqual(hotKey.registrationStatus, noErr)
        XCTAssertEqual(hotKey.update(newShortcut), OSStatus(eventHotKeyExistsErr))
        XCTAssertEqual(hotKey.shortcut, oldShortcut)
        XCTAssertEqual(hotKey.registrationStatus, noErr)
        XCTAssertTrue(hotKey.isRegistered)
        XCTAssertEqual(defaults.data(forKey: GlobalHotKey.defaultsKey), oldData)
        let (oldStatus, unexpectedOldRef) = registerExternally(oldShortcut)
        if let unexpectedOldRef { UnregisterEventHotKey(unexpectedOldRef) }
        XCTAssertEqual(oldStatus, OSStatus(eventHotKeyExistsErr))

        UnregisterEventHotKey(reservedNew)
        newReservation = nil
        XCTAssertEqual(hotKey.update(newShortcut), noErr)
        XCTAssertEqual(hotKey.shortcut, newShortcut)
        XCTAssertTrue(hotKey.statusDescription.contains(newShortcut.displayName))
        XCTAssertEqual(GlobalHotKey(defaults: defaults) {}.shortcut, newShortcut)
        let (releasedOldStatus, releasedOldRef) = registerExternally(oldShortcut)
        oldReservation = releasedOldRef
        XCTAssertEqual(releasedOldStatus, noErr)
        hotKey.unregister()
        hotKey.unregister()
        XCTAssertFalse(hotKey.isRegistered)
        XCTAssertNil(hotKey.registrationStatus)
        let (releasedNewStatus, releasedNewRef) = registerExternally(newShortcut)
        newReservation = releasedNewRef
        XCTAssertEqual(releasedNewStatus, noErr)
    }

    @MainActor
    func testStartupFailureRetainsStatusAndFailedUpdatesDoNotChangeState() throws {
        let (defaults, suite) = try isolatedDefaults()
        defer { defaults.removePersistentDomain(forName: suite) }
        let (occupiedShortcut, reservation) = try reserveAvailableShortcut()
        var blocker: EventHotKeyRef? = reservation
        defer { if let blocker { UnregisterEventHotKey(blocker) } }
        let data = try JSONEncoder().encode(occupiedShortcut)
        defaults.set(data, forKey: GlobalHotKey.defaultsKey)
        let hotKey = GlobalHotKey(defaults: defaults) {}
        defer { hotKey.unregister() }
        XCTAssertEqual(hotKey.update(occupiedShortcut), OSStatus(eventHotKeyExistsErr))
        XCTAssertNil(hotKey.registrationStatus)
        XCTAssertFalse(hotKey.isRegistered)
        XCTAssertEqual(hotKey.register(), OSStatus(eventHotKeyExistsErr))
        XCTAssertEqual(hotKey.registrationStatus, OSStatus(eventHotKeyExistsErr))
        XCTAssertTrue(hotKey.statusDescription.contains("占用"))
        XCTAssertEqual(hotKey.update(occupiedShortcut), OSStatus(eventHotKeyExistsErr))
        XCTAssertEqual(hotKey.update(HotKeyShortcut(keyCode: 255, modifiers: 0)), OSStatus(paramErr))
        XCTAssertEqual(hotKey.registrationStatus, OSStatus(eventHotKeyExistsErr))
        XCTAssertEqual(hotKey.shortcut, occupiedShortcut)
        XCTAssertEqual(defaults.data(forKey: GlobalHotKey.defaultsKey), data)
        UnregisterEventHotKey(reservation)
        blocker = nil
        XCTAssertEqual(hotKey.register(), noErr)
        XCTAssertEqual(hotKey.registrationStatus, noErr)
        XCTAssertTrue(hotKey.isRegistered)
    }
}
