import Foundation

/// SwiftPM 可执行目标默认在 bundle 根目录找资源；签名 App 的资源位于 Contents/Resources。
enum AppResources {
    static let bundle: Bundle? = {
        if Bundle.main.bundleURL.pathExtension == "app" {
            guard let url = Bundle.main.resourceURL?.appendingPathComponent("Dandan_Dandan.bundle") else { return nil }
            return Bundle(url: url)
        }
        return Bundle.module
    }()
}
