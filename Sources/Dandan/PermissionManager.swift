import AppKit
import ApplicationServices

@MainActor
enum PermissionManager {
    static var accessibility: Bool { AXIsProcessTrusted() }
    static var screenRecording: Bool { CGPreflightScreenCaptureAccess() }

    static func openAccessibility() {
        if !accessibility {
            let options = ["AXTrustedCheckOptionPrompt": true] as CFDictionary
            _ = AXIsProcessTrustedWithOptions(options)
        }
        open("Accessibility")
    }

    static func openScreenRecording() {
        if !screenRecording { _ = CGRequestScreenCaptureAccess() }
        open("ScreenCapture")
    }

    static func relaunchApp(
        hotKeys: HotKeyManager,
        start: @MainActor () async throws -> pid_t = startReplacement,
        terminate: @MainActor () -> Void = { NSApplication.shared.terminate(nil) }
    ) async throws {
        // 新进程在 applicationDidFinishLaunching 就会独占注册，不能等旧进程退出才释放。
        hotKeys.unregisterAll()
        do {
            let pid = try await start()
            guard pid > 0, pid != getpid() else { throw CocoaError(.executableNotLoadable) }
        } catch {
            hotKeys.registerAll()
            throw error
        }
        terminate()
    }

    private static func startReplacement() async throws -> pid_t {
        let url = Bundle.main.bundleURL
        guard url.pathExtension == "app" else { throw CocoaError(.executableNotLoadable) }
        let config = NSWorkspace.OpenConfiguration()
        config.createsNewApplicationInstance = true
        let replacement = try await NSWorkspace.shared.openApplication(at: url, configuration: config)
        guard !replacement.isTerminated else { throw CocoaError(.executableNotLoadable) }
        return replacement.processIdentifier
    }

    private static func open(_ section: String) {
        if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_\(section)") {
            NSWorkspace.shared.open(url)
        }
    }
}
