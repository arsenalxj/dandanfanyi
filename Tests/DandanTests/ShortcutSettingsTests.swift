import AppKit
import ServiceManagement
import XCTest
@testable import Dandan

final class ShortcutSettingsTests: XCTestCase, @unchecked Sendable {
    @MainActor
    func testRecordingRejectsPlainKeysSwitchesTargetAndEscapePreservesSavedShortcut() throws {
        _ = NSApplication.shared
        let suite = "Dandan.ShortcutSettingsTests.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }

        let manager = HotKeyManager(defaults: defaults) { _ in }
        defer { manager.unregisterAll() }
        let preferences = AppPreferences(defaults: defaults)
        let controller = SettingsViewController(
            hotKeyManager: manager,
            preferences: preferences,
            credentialsController: CredentialsViewController(store: CredentialStore())
        )
        defer { controller.stopInteractions() }
        controller.showShortcut()

        let toggleBtn = try XCTUnwrap(find("recordShortcut_toggleInput", in: controller.view) as? NSButton)
        let selectionBtn = try XCTUnwrap(find("recordShortcut_translateSelection", in: controller.view) as? NSButton)

        toggleBtn.performClick(nil)
        XCTAssertEqual(controller.recordingAction, .toggleInput)

        // 切换录制目标只改当前项
        selectionBtn.performClick(nil)
        XCTAssertEqual(controller.recordingAction, .translateSelection)

        // 无修饰键被拒绝且保留原键
        let plain = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [], timestamp: 0, windowNumber: 0, context: nil, characters: "k", charactersIgnoringModifiers: "k", isARepeat: false, keyCode: 40))
        XCTAssertTrue(controller.handleShortcutEvent(plain))
        XCTAssertEqual(manager.shortcut(for: .translateSelection), .defaultSelection)

        // Esc 取消录制不修改绑定
        let escape = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [], timestamp: 0, windowNumber: 0, context: nil, characters: "\u{1b}", charactersIgnoringModifiers: "\u{1b}", isARepeat: false, keyCode: 53))
        XCTAssertTrue(controller.handleShortcutEvent(escape))
        XCTAssertFalse(controller.isRecording)
        XCTAssertEqual(manager.shortcut(for: .translateSelection), .defaultSelection)
    }

    @MainActor
    func testLeavingShortcutPageStopsRecordingAndDoesNotConsumeServiceInput() throws {
        _ = NSApplication.shared
        let suite = "Dandan.ShortcutSettingsTests.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }

        let manager = HotKeyManager(defaults: defaults) { _ in }
        defer { manager.unregisterAll() }
        let controller = SettingsViewController(
            hotKeyManager: manager,
            preferences: AppPreferences(defaults: defaults),
            credentialsController: CredentialsViewController(store: CredentialStore())
        )
        defer { controller.stopInteractions() }
        controller.showShortcut()

        let toggleBtn = try XCTUnwrap(find("recordShortcut_toggleInput", in: controller.view) as? NSButton)
        toggleBtn.performClick(nil)
        XCTAssertTrue(controller.isRecording)

        controller.showServices()
        XCTAssertFalse(controller.isRecording)
        let event = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [.command], timestamp: 0, windowNumber: 0, context: nil, characters: "v", charactersIgnoringModifiers: "v", isARepeat: false, keyCode: 9))
        XCTAssertFalse(controller.handleShortcutEvent(event))
    }

    @MainActor
    func testTriggersTabGroupsPermissionsShortcutsAndCollapsibleOrbBlacklist() throws {
        _ = NSApplication.shared
        let suite = "Dandan.TriggersGrouping.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }

        let manager = HotKeyManager(defaults: defaults) { _ in }
        defer { manager.unregisterAll() }
        let prefs = AppPreferences(defaults: defaults)
        let controller = SettingsViewController(
            hotKeyManager: manager,
            preferences: prefs,
            credentialsController: CredentialsViewController(store: CredentialStore())
        )
        defer { controller.stopInteractions() }
        controller.showTab(.triggers)

        for id in [
            "recordShortcut_toggleInput",
            "recordShortcut_translateSelection",
            "recordShortcut_translateScreenshot",
            "accessibilityPermission",
            "screenRecordingPermission"
        ] {
            let control = try XCTUnwrap(find(id, in: controller.view))
            XCTAssertFalse(control.isHiddenOrHasHiddenAncestor, "\(id) 应在触发页可见")
        }

        let orbSwitch = try XCTUnwrap(find("floatingOrbSwitch", in: controller.view) as? NSSwitch)
        let addApp = try XCTUnwrap(find("addExcludedApp", in: controller.view))
        XCTAssertEqual(orbSwitch.state, .off)
        XCTAssertTrue(addApp.superview?.isHidden == true)

        orbSwitch.state = .on
        orbSwitch.sendAction(orbSwitch.action, to: orbSwitch.target)
        XCTAssertTrue(prefs.floatingOrbEnabled)
        XCTAssertFalse(addApp.superview?.isHidden ?? true)
    }

    @MainActor
    func testLoginItemApprovalAndFailuresTrackActualSystemState() throws {
        _ = NSApplication.shared
        let suite = "Dandan.Login.\(UUID())"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        var status = SMAppService.Status.notRegistered
        var opened = false
        var denied = false
        let login = LoginItem(status: { status }, setEnabled: { enabled in
            if denied { throw CocoaError(.fileWriteNoPermission) }
            status = enabled ? .requiresApproval : .notRegistered
        }, openSettings: { opened = true })
        let settings = SettingsViewController(hotKeyManager: HotKeyManager(defaults: defaults) { _ in },
            preferences: AppPreferences(defaults: defaults), credentialsController: CredentialsViewController(saveCredentials: { _ in }),
            loginItem: login)
        settings.showGeneral()
        let toggle = try XCTUnwrap(find("launchAtLoginSwitch", in: settings.view) as? NSSwitch)
        let approval = try XCTUnwrap(find("approveLoginItem", in: settings.view) as? NSButton)
        let failure = try XCTUnwrap(find("loginItemError", in: settings.view) as? NSTextField)
        toggle.state = .on
        toggle.sendAction(toggle.action, to: toggle.target)
        XCTAssertFalse(approval.isHidden)
        XCTAssertFalse(toggle.isEnabled)
        approval.performClick(nil)
        XCTAssertTrue(opened)
        status = .enabled
        settings.refreshAll()
        XCTAssertTrue(approval.isHidden)
        XCTAssertTrue(toggle.isEnabled)
        XCTAssertEqual(toggle.state, .on)
        denied = true
        for previous in [NSControl.StateValue.on, .off] {
            status = previous == .on ? .enabled : .notRegistered
            toggle.state = previous == .on ? .off : .on
            toggle.sendAction(toggle.action, to: toggle.target)
            XCTAssertEqual(toggle.state, previous)
            XCTAssertFalse(failure.isHidden)
            XCTAssertTrue(failure.stringValue.contains("失败"))
        }
        denied = false
        status = .enabled
        toggle.state = .off
        toggle.sendAction(toggle.action, to: toggle.target)
        XCTAssertTrue(failure.isHidden)
        XCTAssertEqual(toggle.state, .off)
    }


    @MainActor
    private func find(_ identifier: String, in view: NSView) -> NSView? {
        if view.accessibilityIdentifier() == identifier { return view }
        for child in view.subviews { if let match = find(identifier, in: child) { return match } }
        return nil
    }
}
