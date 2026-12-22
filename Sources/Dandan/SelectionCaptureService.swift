import AppKit
import ApplicationServices

enum SelectionCaptureResult: Equatable, Sendable {
    case text(String)
    case empty
    case permissionDenied
    case manualPasteRequired
    case protectedField
}

@MainActor
enum SelectionCaptureService {
    private static let axManualAccessibilityAttribute = "AXManualAccessibility"
    private static let axEnhancedUserInterfaceAttribute = "AXEnhancedUserInterface"
    private static let axSelectedTextMarkerRangeAttribute = "AXSelectedTextMarkerRange"
    private static let axStringForTextMarkerRangeAttribute = "AXStringForTextMarkerRange"
    private static let axAttributedStringForTextMarkerRangeAttribute = "AXAttributedStringForTextMarkerRange"
    private static let axWebAreaRole = "AXWebArea"

    enum WebHostKind: Equatable {
        case chromium
        case electron
    }

    struct SourceContext {
        let pid: pid_t
        let focusedElement: AXUIElement
        let element: AXUIElement
        let selectionOwner: AXUIElement
        let window: AXUIElement?
        let ranges: [NSRange]?
        let markerRange: CFTypeRef?
        let selection: SelectionCaptureResult
    }

    /// 同步纯 AX 采样（不碰剪贴板）。
    static func snapshotCurrentSource(expectedPID: pid_t? = nil, at point: NSPoint? = nil, activate: Bool = true) -> SourceContext? {
        snapshotCurrentSourceDetailed(expectedPID: expectedPID, at: point, activate: activate).context
    }

    /// 异步纯 AX 采样：对首次激活 Chromium / Electron 网页 AX 树的进程，在仍停留在同一应用且未取消时短等 120ms 重采一次。
    static func snapshotCurrentSourceAsync(expectedPID: pid_t? = nil, at point: NSPoint? = nil) async -> SourceContext? {
        guard PermissionManager.accessibility,
              let pid = NSWorkspace.shared.frontmostApplication?.processIdentifier,
              pid != getpid() else { return nil }
        if let expectedPID, pid != expectedPID { return nil }

        let first = snapshotCurrentSourceDetailed(expectedPID: pid, at: point, activate: true)
        if let ctx = first.context {
            switch ctx.selection {
            case .text, .protectedField:
                return ctx
            default:
                break
            }
        }
        guard first.didActivateWebAX else { return first.context }
        do { try await Task.sleep(for: .milliseconds(120)) } catch { return nil }
        guard !Task.isCancelled,
              NSWorkspace.shared.frontmostApplication?.processIdentifier == pid else { return nil }
        return snapshotCurrentSourceDetailed(expectedPID: pid, at: point, activate: false).context
    }

    private static func snapshotCurrentSourceDetailed(
        expectedPID: pid_t?,
        at point: NSPoint?,
        activate: Bool
    ) -> (context: SourceContext?, didActivateWebAX: Bool) {
        guard PermissionManager.accessibility, let app = NSWorkspace.shared.frontmostApplication else {
            return (nil, false)
        }
        let pid = app.processIdentifier
        guard pid != getpid(), expectedPID == nil || expectedPID == pid else { return (nil, false) }

        var activated = false
        let focus = focusedElement(pid: pid) ?? (point != nil ? focusedWindow(pid: pid) : nil)
        guard let focus else {
            if activate { activated = enableWebAXIfNeeded(app) }
            return (nil, activated)
        }
        let context = Reader.system.snapshot(pid: pid, focus: focus, hit: {
            point.flatMap { elementAtPoint($0, pid: pid) }
        }, activateWebAX: {
            if activate { activated = enableWebAXIfNeeded(app) }
        })
        guard NSWorkspace.shared.frontmostApplication?.processIdentifier == pid else { return (nil, activated) }
        return (context, activated)
    }

    static func capture(context: SourceContext?, at point: NSPoint? = nil) async -> SelectionCaptureResult {
        guard PermissionManager.accessibility else { return .permissionDenied }
        guard !Task.isCancelled else { return .empty }
        if let context, case .text = context.selection {
            return verifiedSelection(context, current: snapshotCurrentSource(expectedPID: context.pid, at: point, activate: false))
        }
        if let context, context.selection == .protectedField {
            return .protectedField
        }
        // 首次在 Edge / Chrome 触发快捷键时，允许在仍保持焦点且未取消的前提下等待刚激活的网页 AX 树就绪一次。
        let retry = await snapshotCurrentSourceAsync(expectedPID: context?.pid, at: point)
        guard !Task.isCancelled else { return .empty }
        guard let retry else { return .manualPasteRequired }
        return retry.selection
    }

    // 只有触发时已有确定文字才复核。焦点、鼠标命中节点和 Marker 所有者可能是三个不同的元素。
    static func verifiedSelection(_ original: SourceContext?, current: @autoclosure () -> SourceContext?) -> SelectionCaptureResult {
        guard let original else { return .manualPasteRequired }
        guard case .text = original.selection else { return original.selection }
        guard let current = current() else { return .manualPasteRequired }
        if current.selection == .protectedField { return .protectedField }
        guard original.pid == current.pid,
              CFEqual(original.focusedElement, current.focusedElement),
              CFEqual(original.element, current.element),
              CFEqual(original.selectionOwner, current.selectionOwner),
              equalCF(original.window, current.window),
              original.ranges == current.ranges,
              equalCF(original.markerRange, current.markerRange),
              original.selection == current.selection else { return .empty }
        return current.selection
    }

    /// 优先级：TextMarkerRange（精确 DOM 选区） > 直接 AXSelectedText > 多/单 CFRange 读取。
    static func selectedText(
        _ direct: String?,
        ranges: [NSRange]?,
        markerText: String? = nil,
        hasMarkerRange: Bool = false,
        read: (NSRange) -> String?
    ) -> SelectionCaptureResult {
        if hasMarkerRange, let markerText {
            return markerText.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? .empty : .text(markerText)
        }
        if let direct, !direct.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            return .text(direct)
        }
        guard let ranges else { return direct == nil ? .manualPasteRequired : .empty }
        var parts: [String] = []
        for range in ranges where range.length > 0 {
            guard let part = read(range), !part.isEmpty else { return .manualPasteRequired }
            parts.append(part)
        }
        let text = parts.joined(separator: "\n")
        return text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? .empty : .text(text)
    }

    // MARK: - 选区来源与读取

    @MainActor
    struct Reader {
        let attribute: @MainActor (String, AXUIElement) -> CFTypeRef?
        let parameterized: @MainActor (String, AXUIElement, CFTypeRef) -> CFTypeRef?

        static let system = Reader(attribute: SelectionCaptureService.attribute, parameterized: { name, element, range in
            var value: CFTypeRef?
            guard AXUIElementCopyParameterizedAttributeValue(element, name as CFString, range, &value) == .success else { return nil }
            return value
        })

        func snapshot(pid: pid_t, focus: AXUIElement, hit: () -> AXUIElement?, activateWebAX: () -> Void = {}) -> SourceContext {
            let focused = inspect(pid: pid, focus: focus, element: focus, hitWindow: nil)
            guard focused.canHit else { return focused.context }
            if let candidate = hit(), !CFEqual(candidate, focus), let window = focused.context.window {
                let result = inspect(pid: pid, focus: focus, element: candidate, hitWindow: window).context
                switch result.selection {
                case .protectedField, .text: return result
                default: break
                }
            }
            activateWebAX()
            return focused.context
        }

        private func inspect(pid: pid_t, focus: AXUIElement, element: AXUIElement,
                             hitWindow: AXUIElement?) -> (context: SourceContext, canHit: Bool) {
            var window: AXUIElement?
            var owner = element
            var marker: CFTypeRef?
            var ranges: [NSRange]?
            func result(_ selection: SelectionCaptureResult, canHit: Bool = false) -> (SourceContext, Bool) {
                (SourceContext(pid: pid, focusedElement: focus, element: element, selectionOwner: owner,
                               window: window, ranges: ranges, markerRange: marker, selection: selection), canHit)
            }

            // 先检查完整的祖先保护边界，再读取任何文字。只允许在当前网页内向上寻找 Marker。
            var node = element
            var role = ""
            var native = false
            var web = false
            var insideFocus = hitWindow == nil
            for depth in 0..<64 {
                let nodeRole = attribute(kAXRoleAttribute, node) as? String ?? ""
                if nodeRole == "AXSecureTextField" || attribute(kAXSubroleAttribute, node) as? String == kAXSecureTextFieldSubrole {
                    return result(.protectedField)
                }
                if depth == 0 {
                    role = nodeRole
                    native = ["AXTextField", "AXTextArea", "AXComboBox", "AXSearchField"].contains(role)
                }
                if CFEqual(node, focus) { insideFocus = true }
                if nodeRole == "AXWindow" { window = node; break }
                if nodeRole == "AXApplication" { break }
                if !web, marker == nil, depth == 0 || !native,
                   let range = attribute(axSelectedTextMarkerRangeAttribute, node) {
                    marker = range
                    owner = node
                }
                if nodeRole == axWebAreaRole { web = true }
                guard let parent = attribute(kAXParentAttribute, node), CFGetTypeID(parent) == AXUIElementGetTypeID() else { break }
                guard depth < 63 else { return result(.manualPasteRequired) }
                node = parent as! AXUIElement
            }
            if let hitWindow {
                guard web, insideFocus, let window, CFEqual(window, hitWindow) else { return result(.empty) }
            }
            let markerText = marker.flatMap {
                string(for: $0, of: owner, names: [axStringForTextMarkerRangeAttribute, axAttributedStringForTextMarkerRangeAttribute])
            }
            var direct: String?
            if markerText == nil {
                owner = element
                ranges = selectedRanges(element)
                direct = attribute(kAXSelectedTextAttribute, element) as? String
            }
            let selection = SelectionCaptureService.selectedText(direct, ranges: ranges, markerText: markerText,
                                                                 hasMarkerRange: marker != nil) { range in
                var raw = CFRange(location: range.location, length: range.length)
                guard let parameter = AXValueCreate(.cfRange, &raw) else { return nil }
                return string(for: parameter, of: element, names: [kAXStringForRangeParameterizedAttribute, kAXAttributedStringForRangeParameterizedAttribute])
            }
            let container = role == "AXWindow" || role == "AXGroup" || role == axWebAreaRole || role == "AXApplication"
            let unavailable = selection == .manualPasteRequired || (selection == .empty && ranges == nil && role != axWebAreaRole)
            return result(selection, canHit: container && unavailable && marker == nil)
        }

        private func string(for range: CFTypeRef, of element: AXUIElement, names: [String]) -> String? {
            for name in names {
                let value = parameterized(name, element, range)
                if let text = value as? String { return text }
                if let attributed = value as? NSAttributedString { return attributed.string }
            }
            return nil
        }

        private func selectedRanges(_ element: AXUIElement) -> [NSRange]? {
            func range(_ value: CFTypeRef) -> NSRange? {
                guard CFGetTypeID(value) == AXValueGetTypeID() else { return nil }
                var raw = CFRange()
                guard AXValueGetValue(value as! AXValue, .cfRange, &raw),
                      raw.location >= 0, raw.length >= 0, raw.location != NSNotFound,
                      raw.length <= Int.max - raw.location else { return nil }
                return NSRange(location: raw.location, length: raw.length)
            }
            if let values = attribute(kAXSelectedTextRangesAttribute, element) as? [AnyObject], !values.isEmpty {
                let ranges = values.compactMap(range)
                return ranges.count == values.count ? ranges : nil
            }
            guard let value = attribute(kAXSelectedTextRangeAttribute, element), let single = range(value) else { return nil }
            return [single]
        }
    }

    static func webHostKind(bundleID: String?, bundleURL: URL?) -> WebHostKind? {
        switch bundleID {
        case "com.google.Chrome", "com.google.Chrome.beta", "com.google.Chrome.canary", "com.google.Chrome.dev",
             "org.chromium.Chromium",
             "com.microsoft.edgemac", "com.microsoft.edgemac.Beta", "com.microsoft.edgemac.Dev", "com.microsoft.edgemac.Canary",
             "com.brave.Browser", "company.thebrowser.Browser", "company.thebrowser.dia",
             "com.vivaldi.Vivaldi", "com.operasoftware.Opera", "ai.perplexity.comet":
            return .chromium
        default:
            guard let bundleURL else { return nil }
            if FileManager.default.fileExists(atPath: bundleURL.appendingPathComponent("Contents/Frameworks/Electron Framework.framework").path) {
                return .electron
            }
            return nil
        }
    }

    static func isWebHost(bundleID: String?, bundleURL: URL?) -> Bool {
        webHostKind(bundleID: bundleID, bundleURL: bundleURL) != nil
    }

    /// Chromium 浏览器（Chrome / Edge / Brave / Arc 等）通过 AXEnhancedUserInterface 启用网页 AX 树；Electron 优先 AXManualAccessibility。
    @discardableResult
    private static func enableWebAXIfNeeded(_ app: NSRunningApplication) -> Bool {
        guard let kind = webHostKind(bundleID: app.bundleIdentifier, bundleURL: app.bundleURL),
              app.isActive, !app.isTerminated else { return false }
        let element = AXUIElementCreateApplication(app.processIdentifier)
        let attrs: [String] = kind == .chromium
            ? [axEnhancedUserInterfaceAttribute, axManualAccessibilityAttribute]
            : [axManualAccessibilityAttribute, axEnhancedUserInterfaceAttribute]
        for attr in attrs {
            if attribute(attr, of: element) as? Bool == true {
                return false
            }
            let status = AXUIElementSetAttributeValue(element, attr as CFString, kCFBooleanTrue)
            if status == .success {
                return true
            }
        }
        return false
    }

    private static func elementAtPoint(_ cocoaPoint: NSPoint, pid: pid_t) -> AXUIElement? {
        guard let primaryHeight = NSScreen.screens.first?.frame.height else { return nil }
        let cgPoint = CGPoint(x: cocoaPoint.x, y: primaryHeight - cocoaPoint.y)
        let appElement = AXUIElementCreateApplication(pid)
        var elementRef: AXUIElement?
        guard AXUIElementCopyElementAtPosition(appElement, Float(cgPoint.x), Float(cgPoint.y), &elementRef) == .success,
              let element = elementRef else { return nil }
        var actual: pid_t = 0
        guard AXUIElementGetPid(element, &actual) == .success, actual == pid else { return nil }
        return element
    }

    private static func attribute(_ name: String, of element: AXUIElement) -> CFTypeRef? {
        var value: CFTypeRef?
        guard AXUIElementCopyAttributeValue(element, name as CFString, &value) == .success else { return nil }
        return value
    }

    private static func focusedElement(pid: pid_t) -> AXUIElement? {
        for root in [AXUIElementCreateSystemWide(), AXUIElementCreateApplication(pid)] {
            guard let ref = attribute(kAXFocusedUIElementAttribute, of: root),
                  CFGetTypeID(ref) == AXUIElementGetTypeID() else { continue }
            let element = ref as! AXUIElement
            var actual: pid_t = 0
            if AXUIElementGetPid(element, &actual) == .success, actual == pid {
                return element
            }
        }
        return nil
    }

    private static func focusedWindow(pid: pid_t) -> AXUIElement? {
        let appElement = AXUIElementCreateApplication(pid)
        guard let ref = attribute(kAXFocusedWindowAttribute, of: appElement),
              CFGetTypeID(ref) == AXUIElementGetTypeID() else { return nil }
        let element = ref as! AXUIElement
        var actual: pid_t = 0
        guard AXUIElementGetPid(element, &actual) == .success, actual == pid else { return nil }
        return element
    }

    private static func equalCF(_ lhs: CFTypeRef?, _ rhs: CFTypeRef?) -> Bool {
        switch (lhs, rhs) {
        case (nil, nil): return true
        case let (a?, b?): return CFEqual(a, b)
        default: return false
        }
    }
}
