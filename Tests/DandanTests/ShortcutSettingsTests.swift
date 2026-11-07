import AppKit
import XCTest
@testable import Dandan

final class ShortcutSettingsTests: XCTestCase, @unchecked Sendable {
    @MainActor
    func testRecordingRejectsPlainKeysAndEscapePreservesSavedShortcut() throws {
        _ = NSApplication.shared
        let suite = "Dandan.ShortcutSettingsTests.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let hotKey = GlobalHotKey(defaults: defaults, onPressed: {})
        let controller = SettingsViewController(hotKey: hotKey, credentialsController: CredentialsViewController(store: CredentialStore()))
        defer { controller.stopInteractions() }
        let recorder = try XCTUnwrap(find("recordShortcut", in: controller.view) as? NSButton)
        let save = try XCTUnwrap(find("saveShortcut", in: controller.view) as? NSButton)
        recorder.performClick(nil)
        XCTAssertTrue(controller.isRecording)
        let plain = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [], timestamp: 0, windowNumber: 0, context: nil, characters: "k", charactersIgnoringModifiers: "k", isARepeat: false, keyCode: 40))
        XCTAssertTrue(controller.handleShortcutEvent(plain))
        XCTAssertFalse(save.isEnabled)
        let valid = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [.control, .option], timestamp: 0, windowNumber: 0, context: nil, characters: "k", charactersIgnoringModifiers: "k", isARepeat: false, keyCode: 40))
        XCTAssertTrue(controller.handleShortcutEvent(valid))
        XCTAssertTrue(save.isEnabled)
        let escape = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [], timestamp: 0, windowNumber: 0, context: nil, characters: "\u{1b}", charactersIgnoringModifiers: "\u{1b}", isARepeat: false, keyCode: 53))
        XCTAssertTrue(controller.handleShortcutEvent(escape))
        XCTAssertFalse(controller.isRecording)
        XCTAssertEqual(hotKey.shortcut, .defaultShortcut)
        XCTAssertFalse(controller.handleRegisteredShortcut())
    }

    @MainActor
    func testLeavingShortcutPageStopsRecordingAndDoesNotConsumeServiceInput() throws {
        _ = NSApplication.shared
        let suite = "Dandan.ShortcutSettingsTests.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let controller = SettingsViewController(hotKey: GlobalHotKey(defaults: defaults, onPressed: {}), credentialsController: CredentialsViewController(store: CredentialStore()))
        defer { controller.stopInteractions() }
        let recorder = try XCTUnwrap(find("recordShortcut", in: controller.view) as? NSButton)
        recorder.performClick(nil)
        controller.showServices()
        XCTAssertFalse(controller.isRecording)
        let event = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [.command], timestamp: 0, windowNumber: 0, context: nil, characters: "v", charactersIgnoringModifiers: "v", isARepeat: false, keyCode: 9))
        XCTAssertFalse(controller.handleShortcutEvent(event))
    }

    @MainActor
    private func find(_ identifier: String, in view: NSView) -> NSView? {
        if view.accessibilityIdentifier() == identifier { return view }
        for child in view.subviews { if let match = find(identifier, in: child) { return match } }
        return nil
    }
}
