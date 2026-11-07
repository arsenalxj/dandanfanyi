import AppKit
import XCTest
@testable import Dandan

final class CredentialSettingsTests: XCTestCase, @unchecked Sendable {
    private let existing = APICredentials(alibabaAccessKeyID: "stored-id", alibabaAccessKeySecret: "stored-secret", qwenAPIKey: "stored-ai")

    @MainActor
    private func control<T: NSView>(_ identifier: String, in controller: CredentialsViewController,
                                    as type: T.Type) throws -> T {
        func find(_ view: NSView) -> NSView? {
            if view.accessibilityIdentifier() == identifier { return view }
            for child in view.subviews {
                if let match = find(child) { return match }
            }
            return nil
        }
        return try XCTUnwrap(find(controller.view) as? T, identifier)
    }

    @MainActor
    private func field(_ identifier: String, in controller: CredentialsViewController) throws -> NSSecureTextField {
        try control(identifier, in: controller, as: NSSecureTextField.self)
    }

    @MainActor
    private func button(_ identifier: String, in controller: CredentialsViewController) throws -> NSButton {
        try control(identifier, in: controller, as: NSButton.self)
    }

    @MainActor
    func testLoadedSecretsAreNeverFilledAndBothCardsRemainPresent() throws {
        _ = NSApplication.shared
        let controller = CredentialsViewController(saveCredentials: { _ in XCTFail("Unexpected save") })
        controller.updateCredentials(existing)
        for identifier in ["alibabaAccessKeyID", "alibabaAccessKeySecret", "qwenAPIKey"] {
            XCTAssertEqual(try field(identifier, in: controller).stringValue, "")
        }
        for prefix in ["machine", "ai"] {
            XCTAssertFalse(try control("\(prefix)CredentialCard", in: controller, as: NSView.self).isHidden)
            XCTAssertEqual(try control("\(prefix)CredentialStatus", in: controller, as: NSTextField.self).stringValue, "已配置")
        }
        XCTAssertTrue(try control("credentialServicesScroll", in: controller, as: NSScrollView.self).hasVerticalScroller)
    }

    @MainActor
    func testSavingOneServicePreservesOtherDraftMessageAndStoredCredentials() async throws {
        _ = NSApplication.shared
        var writes: [APICredentials] = []
        let controller = CredentialsViewController(saveCredentials: { writes.append($0) })
        controller.updateCredentials(existing)
        try button("aiSaveCredentials", in: controller).performClick(nil)
        let aiMessage = try control("aiCredentialMessage", in: controller, as: NSTextField.self).stringValue
        XCTAssertFalse(aiMessage.isEmpty)
        try field("alibabaAccessKeyID", in: controller).stringValue = " new-id "
        try field("alibabaAccessKeySecret", in: controller).stringValue = " new-secret "
        try field("qwenAPIKey", in: controller).stringValue = "unsaved-ai"
        controller.onSaved = { controller.updateCredentials($0) }
        defer { controller.onSaved = nil }
        try button("machineSaveCredentials", in: controller).performClick(nil)
        XCTAssertFalse(try button("aiSaveCredentials", in: controller).isEnabled)
        XCTAssertFalse(try button("aiRemoveCredentials", in: controller).isEnabled)
        await controller.saveTask?.value
        XCTAssertEqual(writes, [APICredentials(alibabaAccessKeyID: "new-id", alibabaAccessKeySecret: "new-secret", qwenAPIKey: "stored-ai")])
        XCTAssertEqual(try field("alibabaAccessKeyID", in: controller).stringValue, "")
        XCTAssertEqual(try field("alibabaAccessKeySecret", in: controller).stringValue, "")
        XCTAssertEqual(try field("qwenAPIKey", in: controller).stringValue, "unsaved-ai")
        XCTAssertEqual(try control("aiCredentialMessage", in: controller, as: NSTextField.self).stringValue, aiMessage)
        try button("aiSaveCredentials", in: controller).performClick(nil)
        await controller.saveTask?.value
        XCTAssertEqual(writes.last, APICredentials(alibabaAccessKeyID: "new-id", alibabaAccessKeySecret: "new-secret", qwenAPIKey: "unsaved-ai"))
        XCTAssertEqual(try field("qwenAPIKey", in: controller).stringValue, "")
    }

    @MainActor
    func testFailureRetainsDraftAndUnlocksBothServices() async throws {
        _ = NSApplication.shared
        let controller = CredentialsViewController(saveCredentials: { _ in throw TestError.denied })
        controller.updateCredentials(existing)
        try field("qwenAPIKey", in: controller).stringValue = "keep-this-draft"
        try button("aiSaveCredentials", in: controller).performClick(nil)
        await controller.saveTask?.value
        XCTAssertEqual(try field("qwenAPIKey", in: controller).stringValue, "keep-this-draft")
        XCTAssertEqual(try control("aiCredentialMessage", in: controller, as: NSTextField.self).stringValue, "测试写入失败")
        XCTAssertTrue(try button("machineSaveCredentials", in: controller).isEnabled)
        XCTAssertTrue(try button("aiSaveCredentials", in: controller).isEnabled)
    }

    @MainActor
    func testLoadFailureRequiresRetryAndNeverWritesEmptySnapshot() throws {
        _ = NSApplication.shared
        var writes = 0
        var retries = 0
        let controller = CredentialsViewController(saveCredentials: { _ in writes += 1 })
        controller.showLoadError("读取失败")
        controller.onRetryLoad = { retries += 1 }
        XCTAssertFalse(try button("machineSaveCredentials", in: controller).isEnabled)
        XCTAssertFalse(try button("aiRemoveCredentials", in: controller).isEnabled)
        try button("machineSaveCredentials", in: controller).performClick(nil)
        XCTAssertEqual(writes, 0)
        try button("retryLoadCredentials", in: controller).performClick(nil)
        XCTAssertEqual(retries, 1)
        XCTAssertFalse(try button("machineSaveCredentials", in: controller).isEnabled)
        controller.updateCredentials(existing)
        XCTAssertTrue(try button("machineSaveCredentials", in: controller).isEnabled)
    }

    @MainActor
    func testRemovalRequiresInlineConfirmationAndPreservesOtherService() async throws {
        _ = NSApplication.shared
        var writes: [APICredentials] = []
        let controller = CredentialsViewController(saveCredentials: { writes.append($0) })
        controller.updateCredentials(existing)
        try field("qwenAPIKey", in: controller).stringValue = "other-draft"
        try button("machineRemoveCredentials", in: controller).performClick(nil)
        XCTAssertEqual(writes.count, 0)
        try button("machineCancelRemoval", in: controller).performClick(nil)
        XCTAssertEqual(writes.count, 0)
        XCTAssertTrue(try button("machineRemoveCredentials", in: controller).isEnabled)
        try button("machineRemoveCredentials", in: controller).performClick(nil)
        try button("machineConfirmRemoval", in: controller).performClick(nil)
        await controller.saveTask?.value
        XCTAssertEqual(writes, [APICredentials(qwenAPIKey: "stored-ai")])
        XCTAssertEqual(try field("qwenAPIKey", in: controller).stringValue, "other-draft")
        XCTAssertFalse(try button("machineRemoveCredentials", in: controller).isEnabled)
    }

    @MainActor
    func testCancellationBeforeWriteUnlocksWithoutLosingDraft() async throws {
        _ = NSApplication.shared
        var writes = 0
        let controller = CredentialsViewController(saveCredentials: { _ in writes += 1 })
        controller.updateCredentials(existing)
        try field("qwenAPIKey", in: controller).stringValue = "draft"
        try button("aiSaveCredentials", in: controller).performClick(nil)
        let task = controller.saveTask
        controller.cancelSave()
        await task?.value
        XCTAssertEqual(writes, 0)
        XCTAssertEqual(try field("qwenAPIKey", in: controller).stringValue, "draft")
        XCTAssertTrue(try button("aiSaveCredentials", in: controller).isEnabled)
        XCTAssertNil(controller.saveTask)
    }

    @MainActor
    func testCancellationDuringUninterruptibleWriteReconcilesSuccessBeforeUnlocking() async throws {
        _ = NSApplication.shared
        var resumeWrite: CheckedContinuation<Void, Never>?
        var saved: APICredentials?
        let writeStarted = expectation(description: "写入已开始")
        let controller = CredentialsViewController(saveCredentials: { _ in
            await withCheckedContinuation {
                resumeWrite = $0
                writeStarted.fulfill()
            }
        })
        controller.updateCredentials(existing)
        controller.onSaved = { saved = $0 }
        try field("qwenAPIKey", in: controller).stringValue = "committed-key"
        try button("aiSaveCredentials", in: controller).performClick(nil)
        await fulfillment(of: [writeStarted], timeout: 1)
        let continuation = try XCTUnwrap(resumeWrite)
        let task = controller.saveTask
        controller.cancelSave()
        XCTAssertFalse(try button("machineSaveCredentials", in: controller).isEnabled)
        continuation.resume()
        await task?.value
        XCTAssertEqual(saved?.qwenAPIKey, "committed-key")
        XCTAssertTrue(try button("machineSaveCredentials", in: controller).isEnabled)
        XCTAssertNil(controller.saveTask)
    }

    private enum TestError: LocalizedError {
        case denied
        var errorDescription: String? { "测试写入失败" }
    }
}
