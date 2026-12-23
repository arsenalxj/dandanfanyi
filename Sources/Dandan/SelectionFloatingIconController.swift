import AppKit
import ApplicationServices

@MainActor
final class SelectionFloatingIconController {
    var shouldSuppress: (() -> Bool)?
    var onTrigger: ((NSPoint, SelectionCaptureService.SourceContext?) -> Void)?

    private let preferences: AppPreferences
    private var mouseMonitor: Any?
    private var dismissalMonitor: Any?
    private var appSwitchObserver: NSObjectProtocol?
    private var permissionPollTask: Task<Void, Never>?
    private var inspectTask: Task<Void, Never>?
    private var dismissTask: Task<Void, Never>?
    private var panel: OrbPanel?
    private var dragStart: NSPoint?
    private var anchorPoint: NSPoint?
    private var pendingContext: SelectionCaptureService.SourceContext?
    private var isHiding = false
    private var hideGeneration: UInt64 = 0

    init(preferences: AppPreferences) {
        self.preferences = preferences
    }

    var isMonitoring: Bool { mouseMonitor != nil || dismissalMonitor != nil }
    var isVisible: Bool { panel?.isVisible == true && !isHiding }

    func refreshMonitoring() {
        guard preferences.floatingOrbEnabled else {
            stopMonitoring()
            return
        }
        if PermissionManager.accessibility {
            permissionPollTask?.cancel()
            permissionPollTask = nil
            startMonitoring()
        } else {
            stopMouseMonitorOnly()
            startPermissionPolling()
        }
    }

    /// 用户在系统设置里刚勾选辅助功能时，无需重启或切回蛋蛋即可自动生效。
    private func startPermissionPolling() {
        guard permissionPollTask == nil else { return }
        permissionPollTask = Task { [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(for: .milliseconds(1500))
                guard !Task.isCancelled, let self, self.preferences.floatingOrbEnabled else { return }
                if PermissionManager.accessibility {
                    self.permissionPollTask = nil
                    self.startMonitoring()
                    return
                }
            }
        }
    }

    func startMonitoring() {
        guard mouseMonitor == nil, PermissionManager.accessibility else { return }
        mouseMonitor = NSEvent.addGlobalMonitorForEvents(
            matching: [.leftMouseDown, .leftMouseUp, .mouseMoved, .scrollWheel]
        ) { [weak self] event in
            // AppKit 在主线程派发全局事件，按原顺序处理，不为每次鼠标移动创建任务。
            MainActor.assumeIsolated { self?.handleEvent(event) }
        }

        if appSwitchObserver == nil {
            appSwitchObserver = NSWorkspace.shared.notificationCenter.addObserver(
                forName: NSWorkspace.didActivateApplicationNotification,
                object: nil,
                queue: .main
            ) { [weak self] _ in
                Task { @MainActor [weak self] in self?.hide(animated: true) }
            }
        }
    }

    func stopMonitoring() {
        permissionPollTask?.cancel()
        permissionPollTask = nil
        stopMouseMonitorOnly()
    }

    private func stopMouseMonitorOnly() {
        hide(animated: false)
        dragStart = nil
        if let mouseMonitor {
            NSEvent.removeMonitor(mouseMonitor)
            self.mouseMonitor = nil
        }
        if let appSwitchObserver {
            NSWorkspace.shared.notificationCenter.removeObserver(appSwitchObserver)
            self.appSwitchObserver = nil
        }
    }

    func hide(animated: Bool = false) {
        if let dismissalMonitor {
            NSEvent.removeMonitor(dismissalMonitor)
            self.dismissalMonitor = nil
        }
        inspectTask?.cancel()
        inspectTask = nil
        dismissTask?.cancel()
        dismissTask = nil
        anchorPoint = nil
        pendingContext = nil

        guard let panel else { return }
        guard animated, isVisible else {
            finishImmediateHide()
            return
        }

        isHiding = true
        let gen = hideGeneration &+ 1
        hideGeneration = gen
        panel.ignoresMouseEvents = true

        let reduceMotion = Motion.reduceMotion
        let duration = reduceMotion ? Motion.Duration.reducedFade : 0.10
        if !reduceMotion, let contentView = panel.contentView, let layer = contentView.layer {
            let exit = Motion.centeredTransform(bounds: contentView.bounds, scale: 0.80, dy: -2)
            Motion.animateTransform(on: layer, to: exit, duration: duration, timing: Motion.Curve.easeIn, key: "motion.orb.transform")
        }
        NSAnimationContext.runAnimationGroup({ ctx in
            ctx.duration = duration
            ctx.timingFunction = Motion.Curve.easeIn
            panel.animator().alphaValue = 0
        }, completionHandler: { [weak self] in
            MainActor.assumeIsolated {
                guard let self, self.hideGeneration == gen, self.isHiding else { return }
                self.finishImmediateHide()
            }
        })
    }

    private func finishImmediateHide() {
        hideGeneration &+= 1
        isHiding = false
        guard let panel else { return }
        panel.ignoresMouseEvents = false
        if let layer = panel.contentView?.layer {
            layer.removeAnimation(forKey: "motion.orb.transform")
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            layer.transform = CATransform3DIdentity
            CATransaction.commit()
        }
        panel.alphaValue = 1
        panel.orderOut(nil)
    }

    func handleEvent(_ event: NSEvent) {
        switch event.type {
        case .leftMouseDown:
            let mouse = NSEvent.mouseLocation
            if let panel, isVisible, panel.frame.contains(mouse) { return }
            hide(animated: true)
            let blockedMods = event.modifierFlags.intersection([.command, .control, .option])
            dragStart = blockedMods.isEmpty ? mouse : nil

        case .leftMouseUp:
            let mouse = NSEvent.mouseLocation
            let start = dragStart
            dragStart = nil
            if let panel, isVisible, panel.frame.contains(mouse) { return }
            guard preferences.floatingOrbEnabled, PermissionManager.accessibility else { return }
            guard shouldSuppress?() != true else { return }
            guard let frontmost = NSWorkspace.shared.frontmostApplication,
                  !preferences.isExcluded(bundleID: frontmost.bundleIdentifier) else {
                return
            }
            let distance = start.map { hypot(mouse.x - $0.x, mouse.y - $0.y) } ?? 0
            guard start != nil, distance >= 8 || (2...3).contains(event.clickCount) else { return }
            let pid = frontmost.processIdentifier

            inspect(near: mouse) {
                do { try await Task.sleep(for: .milliseconds(55)) } catch { return nil }
                guard !Task.isCancelled else { return nil }
                return await SelectionCaptureService.snapshotCurrentSourceAsync(expectedPID: pid, at: mouse)
            }

        case .mouseMoved:
            guard let anchorPoint else { return }
            let mouse = NSEvent.mouseLocation
            if hypot(mouse.x - anchorPoint.x, mouse.y - anchorPoint.y) > 96 { hide(animated: true) }
        case .scrollWheel, .keyDown:
            dragStart = nil
            hide(animated: true)
        default:
            break
        }
    }

    @discardableResult
    func inspect(near point: NSPoint, sample: @escaping @MainActor () async -> SelectionCaptureService.SourceContext?) -> Task<Void, Never> {
        hide()
        monitorDismissal()
        let task = Task { @MainActor [weak self] in
            guard !Task.isCancelled else { return }
            let context = await sample()
            // 每个替换操作都先取消旧任务。迟到的 nil 也不能去隐藏新浮标。
            guard !Task.isCancelled, let self else { return }
            self.inspectTask = nil
            guard self.shouldSuppress?() != true, let context, case .text = context.selection else {
                self.hide()
                return
            }
            self.show(near: point, context: context)
        }
        inspectTask = task
        return task
    }

    // 只在等待选区和浮标可见时关心按下事件，不读取键值或字符。
    private func monitorDismissal() {
        guard dismissalMonitor == nil else { return }
        dismissalMonitor = NSEvent.addGlobalMonitorForEvents(matching: .keyDown) { [weak self] event in
            MainActor.assumeIsolated { self?.handleEvent(event) }
        }
    }

    func show(near point: NSPoint, context: SelectionCaptureService.SourceContext) {
        monitorDismissal()
        if panel == nil {
            let orb = OrbPanel()
            orb.onClick = { [weak self] in self?.triggerFromOrb() }
            panel = orb
        }
        guard let panel else { return }
        let screen = NSScreen.screens.first { $0.frame.contains(point) } ?? NSScreen.main
        let visible = screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1440, height: 900)
        let size: CGFloat = 28
        let x = min(max(point.x + 12, visible.minX + 8), visible.maxX - size - 8)
        let y = min(max(point.y - size - 12, visible.minY + 8), visible.maxY - size - 8)
        hideGeneration &+= 1
        isHiding = false
        panel.ignoresMouseEvents = false
        panel.setFrame(NSRect(x: x, y: y, width: size, height: size), display: true)
        panel.alphaValue = 0
        panel.orderFrontRegardless()

        let reduceMotion = Motion.reduceMotion
        if !reduceMotion, let contentView = panel.contentView, let layer = contentView.layer {
            let start = Motion.centeredTransform(bounds: contentView.bounds, scale: 0.72, dy: -4)
            Motion.animateSpringTransform(on: layer, from: start, to: CATransform3DIdentity, spring: .orb, key: "motion.orb.transform")
        } else if let layer = panel.contentView?.layer {
            layer.removeAnimation(forKey: "motion.orb.transform")
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            layer.transform = CATransform3DIdentity
            CATransaction.commit()
        }
        NSAnimationContext.runAnimationGroup { ctx in
            ctx.duration = reduceMotion ? Motion.Duration.reducedFade : 0.12
            ctx.timingFunction = Motion.Curve.easeOut
            panel.animator().alphaValue = 1
        }
        anchorPoint = point
        pendingContext = context

        dismissTask?.cancel()
        dismissTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(3500))
            if !Task.isCancelled { self?.hide(animated: true) }
        }
    }

    private func triggerFromOrb() {
        let point = anchorPoint ?? NSEvent.mouseLocation
        let context = pendingContext
        hide()
        onTrigger?(point, context)
    }
}

@MainActor
private final class OrbPanel: NSPanel {
    var onClick: (() -> Void)?

    init() {
        super.init(
            contentRect: NSRect(x: 0, y: 0, width: 28, height: 28),
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        level = .floating
        collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .transient]
        isOpaque = false
        backgroundColor = .clear
        hasShadow = true

        let button = OrbButton(frame: NSRect(x: 0, y: 0, width: 28, height: 28))
        button.target = self
        button.action = #selector(clicked)
        contentView = button
    }

    override var canBecomeKey: Bool { false }
    override var canBecomeMain: Bool { false }

    @objc private func clicked() { onClick?() }
}

@MainActor
private final class OrbButton: NSButton {
    private let icon = NSImageView()
    private var hovered = false {
        didSet {
            guard hovered != oldValue else { return }
            updateColors(animated: true)
            updateIconTransform()
        }
    }
    private var pressed = false {
        didSet {
            guard pressed != oldValue else { return }
            updateIconTransform()
        }
    }

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        isBordered = false
        title = ""
        wantsLayer = true
        clipsToBounds = true
        layer?.cornerRadius = 8
        layer?.borderWidth = 0.5
        layer?.masksToBounds = true
        if let url = AppResources.bundle?.url(forResource: "BrandIcon", withExtension: "png") {
            icon.image = NSImage(contentsOf: url)
        }
        icon.imageScaling = .scaleProportionallyUpOrDown
        icon.frame = NSRect(x: 5, y: 5, width: 18, height: 18)
        icon.wantsLayer = true
        icon.layer?.cornerRadius = 4
        icon.layer?.masksToBounds = true
        addSubview(icon)
        setAccessibilityLabel("翻译选中文本")
        updateColors(animated: false)
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        for area in trackingAreas { removeTrackingArea(area) }
        addTrackingArea(NSTrackingArea(rect: bounds, options: [.mouseEnteredAndExited, .activeAlways], owner: self))
    }

    override func mouseEntered(with event: NSEvent) { hovered = true }
    override func mouseExited(with event: NSEvent) { hovered = false }

    override func highlight(_ flag: Bool) {
        super.highlight(flag)
        pressed = flag
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        updateColors(animated: false)
    }

    private func updateIconTransform() {
        let scale: CGFloat = pressed ? 0.88 : (hovered ? 1.08 : 1.0)
        let target = Motion.centeredTransform(bounds: icon.bounds, scale: scale)
        if pressed {
            Motion.animateTransform(on: icon.layer, to: target, duration: Motion.Duration.press, timing: Motion.Curve.easeOut, key: "motion.orb.icon")
        } else {
            Motion.animateSpringTransform(on: icon.layer, to: target, spring: .tactile, key: "motion.orb.icon")
        }
    }

    private func updateColors(animated: Bool) {
        effectiveAppearance.performAsCurrentDrawingAppearance {
            let bg = (hovered ? AppColors.subtle : AppColors.background).cgColor
            let border = (hovered ? AppColors.text.withAlphaComponent(0.25) : AppColors.outerBorder).cgColor
            Motion.setBackgroundColor(on: layer, to: bg, animated: animated && window != nil)
            Motion.setBorderColor(on: layer, to: border, animated: animated && window != nil)
        }
    }
}
