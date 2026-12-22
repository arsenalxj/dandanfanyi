import Foundation
import ServiceManagement

@MainActor
final class AppPreferences {
    struct ExcludedApp: Codable, Equatable, Sendable {
        let bundleID: String
        let name: String
    }

    static let defaultExcludedApps: [ExcludedApp] = [
        .init(bundleID: "com.apple.dt.Xcode", name: "Xcode"),
        .init(bundleID: "com.microsoft.VSCode", name: "VS Code"),
        .init(bundleID: "com.todesktop.230313mzl4w4u92", name: "Cursor"),
        .init(bundleID: "com.apple.Terminal", name: "Terminal"),
        .init(bundleID: "com.googlecode.iterm2", name: "iTerm2"),
        .init(bundleID: "dev.warp.Warp-Stable", name: "Warp"),
        .init(bundleID: "com.figma.Desktop", name: "Figma"),
        .init(bundleID: "local.dandan.translator", name: "蛋蛋翻译")
    ]

    private enum Keys {
        static let pinOnDrag = "dandan.pinOnDrag"
        static let instantDict = "dandan.instantDict"
        static let floatingOrbEnabled = "dandan.floatingOrbEnabled"
        static let excludedApps = "dandan.excludedApps"
        static let privacyNoticeShown = "dandan.privacyNoticeShown"
    }

    private let defaults: UserDefaults
    var onChange: (() -> Void)?

    init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
    }

    var pinOnDrag: Bool {
        get { defaults.object(forKey: Keys.pinOnDrag) as? Bool ?? true }
        set { defaults.set(newValue, forKey: Keys.pinOnDrag); onChange?() }
    }

    var instantDict: Bool {
        get { defaults.object(forKey: Keys.instantDict) as? Bool ?? true }
        set { defaults.set(newValue, forKey: Keys.instantDict); onChange?() }
    }

    var floatingOrbEnabled: Bool {
        get { defaults.object(forKey: Keys.floatingOrbEnabled) as? Bool ?? false }
        set { defaults.set(newValue, forKey: Keys.floatingOrbEnabled); onChange?() }
    }

    var privacyNoticeShown: Bool {
        get { defaults.bool(forKey: Keys.privacyNoticeShown) }
        set { defaults.set(newValue, forKey: Keys.privacyNoticeShown) }
    }

    var excludedApps: [ExcludedApp] {
        get {
            guard let data = defaults.data(forKey: Keys.excludedApps),
                  let decoded = try? JSONDecoder().decode([ExcludedApp].self, from: data) else {
                return Self.defaultExcludedApps
            }
            return decoded
        }
        set {
            if let data = try? JSONEncoder().encode(newValue) {
                defaults.set(data, forKey: Keys.excludedApps)
            }
            onChange?()
        }
    }

    func isExcluded(bundleID: String?) -> Bool {
        guard let bundleID else { return false }
        if bundleID == Bundle.main.bundleIdentifier || bundleID == "local.dandan.translator" { return true }
        return excludedApps.contains { $0.bundleID == bundleID }
    }

    func addExcluded(_ app: ExcludedApp) {
        var list = excludedApps
        guard !list.contains(where: { $0.bundleID == app.bundleID }) else { return }
        list.append(app)
        excludedApps = list
    }

    func removeExcluded(bundleID: String) {
        excludedApps = excludedApps.filter { $0.bundleID != bundleID }
    }

}

@MainActor
struct LoginItem {
    let status: () -> SMAppService.Status
    let setEnabled: (Bool) throws -> Void
    let openSettings: () -> Void

    static let mainApp = LoginItem(
        status: { SMAppService.mainApp.status },
        setEnabled: { enabled in
            if enabled { try SMAppService.mainApp.register() }
            else { try SMAppService.mainApp.unregister() }
        },
        openSettings: { SMAppService.openSystemSettingsLoginItems() }
    )
}
