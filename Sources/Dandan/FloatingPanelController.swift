import AppKit

enum PanelPlacement: Equatable, Sendable {
    case belowStatusItem(NSRect)
    case centerTop
    case nearPoint(NSPoint)
}

struct PanelAnchor: Equatable, Sendable {
    var x: CGFloat
    var topY: CGFloat
}

enum FloatingPanelLayout {
    static let panelWidth: CGFloat = 420
    static let screenMargin: CGFloat = 8
    static let maxHeightRatio: CGFloat = 0.78

    static func maxHeight(in visibleFrame: NSRect) -> CGFloat {
        floor(visibleFrame.height * maxHeightRatio)
    }

    static func preferredAnchor(
        for placement: PanelPlacement,
        size: NSSize,
        visibleFrame: NSRect
    ) -> PanelAnchor {
        switch placement {
        case .belowStatusItem(let buttonRect):
            return PanelAnchor(x: buttonRect.midX - size.width / 2, topY: buttonRect.minY - 6)
        case .centerTop:
            let topOffset = max(48, floor(visibleFrame.height * 0.18))
            return PanelAnchor(x: visibleFrame.midX - size.width / 2, topY: visibleFrame.maxY - topOffset)
        case .nearPoint(let point):
            var x = point.x + 12
            if x + size.width > visibleFrame.maxX - screenMargin {
                x = point.x - size.width - 12
            }
            var topY = point.y - 12
            if topY - size.height < visibleFrame.minY + screenMargin {
                let flippedTopY = point.y + 12 + size.height
                if flippedTopY <= visibleFrame.maxY - screenMargin {
                    topY = flippedTopY
                }
            }
            return PanelAnchor(x: x, topY: topY)
        }
    }

    /// 优先固定顶边向下展开，触底才上移；保证整窗处于屏幕可见区。
    static func frame(
        for anchor: PanelAnchor,
        desiredHeight: CGFloat,
        visibleFrame: NSRect
    ) -> NSRect {
        let width = min(panelWidth, max(0, visibleFrame.width - 2 * screenMargin))
        let height = min(max(220, ceil(desiredHeight)), maxHeight(in: visibleFrame))
        let minX = visibleFrame.minX + screenMargin
        let maxX = max(minX, visibleFrame.maxX - width - screenMargin)
        let clampedX = min(max(anchor.x, minX), maxX)

        let minY = visibleFrame.minY + screenMargin
        let maxY = max(minY, visibleFrame.maxY - height - screenMargin)
        let idealY = anchor.topY - height
        let clampedY = min(max(idealY, minY), maxY)
        return NSRect(x: round(clampedX), y: round(clampedY), width: width, height: height)
    }

    /// 先保证非结果区固定高度，再分配两栏结果正文的可滚动高度（单栏上限 240pt）。
    static func allocateResultHeights(
        availableForResults: CGFloat,
        primaryDesired: CGFloat,
        aiDesired: CGFloat,
        aiVisible: Bool
    ) -> (primary: CGFloat, ai: CGFloat) {
        let available = max(0, availableForResults)
        guard aiVisible else { return (min(primaryDesired, available), 0) }
        let usable = max(0, available - 1)
        let primary = max(64, primaryDesired)
        let ai = max(64, aiDesired)
        if primary + ai <= usable { return (primary, ai) }
        let half = floor(usable / 2)
        if primary <= half { return (primary, usable - primary) }
        if ai <= half { return (usable - ai, ai) }
        return (half, usable - half)
    }
}

@MainActor
final class FloatingPanelController: NSObject, NSWindowDelegate {
    let panel: FloatingPanel
    private let preferences: AppPreferences
    private var anchor: PanelAnchor?
    private var targetHeight: CGFloat = 280
    private var currentScreen: NSScreen?
    private var outsideClickMonitor: Any? {
        didSet {
            if let oldValue { NSEvent.removeMonitor(oldValue) }
        }
    }
    private var lastAutoCloseTime: TimeInterval = 0
    private var lastPlacement: PanelPlacement = .centerTop
    private var isClosing = false
    private var closeGeneration: UInt64 = 0

    var isPinned = false {
        didSet {
            if isPinned != oldValue {
                refreshOutsideClickMonitor()
                onPinChanged?(isPinned)
            }
        }
    }

    var onPinChanged: ((Bool) -> Void)?
    var onDidClose: (() -> Void)?
    var onResignKey: (() -> Void)?
    var onMaxHeightChange: ((CGFloat) -> Void)?
    private var suspendedForScreenshot = false
    var onKeyEquivalent: ((NSEvent) -> Bool)?
    var onEscape: (() -> Void)?

    var isVisible: Bool { panel.isVisible && !isClosing }

    /// 防止点击菜单栏图标时：mouseDown 先触发外部关闭、mouseUp 又立刻重开。
    var recentlyAutoClosed: Bool {
        ProcessInfo.processInfo.systemUptime - lastAutoCloseTime < 0.25
    }

    init(contentViewController: NSViewController, preferences: AppPreferences) {
        self.preferences = preferences
        panel = FloatingPanel(contentRect: NSRect(x: 0, y: 0, width: FloatingPanelLayout.panelWidth, height: 280))
        super.init()
        panel.delegate = self
        panel.onKeyEquivalent = { [weak self] event in self?.onKeyEquivalent?(event) ?? false }
        panel.onEscape = { [weak self] in self?.onEscape?() }
        panel.onUserMoved = { [weak self] in self?.handleUserMoved() }
        panel.contentViewController = contentViewController
        if let content = panel.contentView {
            content.wantsLayer = true
            content.layer?.cornerRadius = 14
            content.layer?.masksToBounds = true
            content.layer?.borderWidth = 0.5
        }
        updateBorderColor()
        NotificationCenter.default.addObserver(
            self,
            selector: #selector(screenParametersDidChange),
            name: NSApplication.didChangeScreenParametersNotification,
            object: nil
        )
    }

    deinit {
        NotificationCenter.default.removeObserver(self)
    }

    var currentMaxHeight: CGFloat {
        FloatingPanelLayout.maxHeight(in: activeVisibleFrame)
    }

    func maxHeight(for placement: PanelPlacement, keepPositionIfPinned: Bool) -> CGFloat {
        if keepPositionIfPinned && isPinned && isVisible { return currentMaxHeight }
        return FloatingPanelLayout.maxHeight(in: screen(for: placement)?.visibleFrame ?? activeVisibleFrame)
    }

    func suspendForScreenshot() {
        // 替换截图任务时窗口已经隐藏，保留首次悬挂的恢复权，直到新任务完成或用户主动唤起。
        guard isVisible, !isPinned else { return }
        suspendedForScreenshot = true
        stopOutsideClickMonitor()
        finishImmediateOrderOut()
    }

    func resumeAfterCancellation() {
        guard suspendedForScreenshot else { return }
        suspendedForScreenshot = false
        presentPanel(placement: lastPlacement, wasHidden: true, wasClosing: false)
    }

    func show(placement: PanelPlacement, height: CGFloat, keepPositionIfPinned: Bool) {
        suspendedForScreenshot = false
        targetHeight = height
        lastPlacement = placement
        let keepCurrent = keepPositionIfPinned && isPinned && isVisible && anchor != nil
        if !keepCurrent {
            let screen = screen(for: placement)
            currentScreen = screen
            let visible = screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1440, height: 900)
            let clampedSize = NSSize(
                width: min(FloatingPanelLayout.panelWidth, visible.width - 16),
                height: min(max(220, ceil(height)), FloatingPanelLayout.maxHeight(in: visible))
            )
            anchor = FloatingPanelLayout.preferredAnchor(for: placement, size: clampedSize, visibleFrame: visible)
        }
        let wasHidden = !panel.isVisible
        let wasClosing = isClosing
        applyFrame(animated: false)
        updateBorderColor()
        presentPanel(placement: placement, wasHidden: wasHidden, wasClosing: wasClosing)
    }

    private func presentPanel(placement: PanelPlacement, wasHidden: Bool, wasClosing: Bool) {
        let currentTransform = panel.contentView?.layer?.presentation()?.transform
        closeGeneration &+= 1
        isClosing = false
        panel.ignoresMouseEvents = false

        let reduceMotion = Motion.reduceMotion
        if wasHidden {
            panel.alphaValue = 0
        }
        // 非激活面板直接前置并成为 key window：全屏应用上方浮出不切桌面，也不抢走原应用菜单栏。
        panel.orderFrontRegardless()
        panel.makeKey()
        refreshOutsideClickMonitor()

        guard wasHidden || wasClosing else {
            panel.alphaValue = 1
            if let layer = panel.contentView?.layer {
                layer.removeAnimation(forKey: "motion.panel.transform")
                CATransaction.begin()
                CATransaction.setDisableActions(true)
                layer.transform = CATransform3DIdentity
                CATransaction.commit()
            }
            return
        }

        if let contentView = panel.contentView, let layer = contentView.layer {
            if reduceMotion {
                layer.removeAnimation(forKey: "motion.panel.transform")
                CATransaction.begin()
                CATransaction.setDisableActions(true)
                layer.transform = CATransform3DIdentity
                CATransaction.commit()
            } else {
                let startTransform = wasClosing
                    ? (currentTransform ?? CATransform3DIdentity)
                    : entranceTransform(for: placement, in: contentView.bounds)
                Motion.animateSpringTransform(
                    on: layer,
                    from: startTransform,
                    to: CATransform3DIdentity,
                    spring: .snappy,
                    key: "motion.panel.transform"
                )
            }
        }

        NSAnimationContext.runAnimationGroup { ctx in
            ctx.duration = reduceMotion ? Motion.Duration.reducedFade : 0.15
            ctx.timingFunction = Motion.Curve.easeOut
            panel.animator().alphaValue = 1
        }
    }

    func updateHeight(_ height: CGFloat, animated: Bool = true) {
        targetHeight = height
        guard isVisible, !panel.didDragMove else { return }
        applyFrame(animated: animated)
    }

    func close(animated: Bool = true, autoDismissed: Bool = false) {
        suspendedForScreenshot = false
        stopOutsideClickMonitor()
        guard isVisible else {
            if !animated && panel.isVisible { finishImmediateOrderOut() }
            return
        }
        if autoDismissed {
            lastAutoCloseTime = ProcessInfo.processInfo.systemUptime
        }
        isClosing = true
        panel.ignoresMouseEvents = true
        onDidClose?()

        guard animated else {
            finishImmediateOrderOut()
            return
        }

        let gen = closeGeneration &+ 1
        closeGeneration = gen
        let reduceMotion = Motion.reduceMotion
        let duration = reduceMotion ? Motion.Duration.reducedFade : Motion.Duration.panelOut

        if !reduceMotion, let contentView = panel.contentView, let layer = contentView.layer {
            let exit = exitTransform(for: lastPlacement, in: contentView.bounds)
            Motion.animateTransform(
                on: layer,
                to: exit,
                duration: duration,
                timing: Motion.Curve.easeIn,
                key: "motion.panel.transform"
            )
        }

        NSAnimationContext.runAnimationGroup({ ctx in
            ctx.duration = duration
            ctx.timingFunction = Motion.Curve.easeIn
            panel.animator().alphaValue = 0
        }, completionHandler: { [weak self] in
            MainActor.assumeIsolated {
                guard let self, self.closeGeneration == gen, self.isClosing else { return }
                self.finishImmediateOrderOut()
            }
        })
    }

    private func finishImmediateOrderOut() {
        closeGeneration &+= 1
        isClosing = false
        panel.ignoresMouseEvents = false
        if let layer = panel.contentView?.layer {
            layer.removeAnimation(forKey: "motion.panel.transform")
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            layer.transform = CATransform3DIdentity
            CATransaction.commit()
        }
        panel.alphaValue = 1
        panel.orderOut(nil)
    }

    private func entranceTransform(for placement: PanelPlacement, in bounds: CGRect) -> CATransform3D {
        switch placement {
        case .belowStatusItem:
            return Motion.transform(around: CGPoint(x: bounds.midX, y: bounds.height), scale: 0.97, dy: 6)
        case .centerTop:
            return Motion.transform(around: CGPoint(x: bounds.midX, y: bounds.height), scale: 0.975, dy: 7)
        case .nearPoint:
            return Motion.centeredTransform(bounds: bounds, scale: 0.955, dy: 4)
        }
    }

    private func exitTransform(for placement: PanelPlacement, in bounds: CGRect) -> CATransform3D {
        switch placement {
        case .belowStatusItem:
            return Motion.transform(around: CGPoint(x: bounds.midX, y: bounds.height), scale: 0.975, dy: 4)
        case .centerTop:
            return Motion.transform(around: CGPoint(x: bounds.midX, y: bounds.height), scale: 0.98, dy: 4)
        case .nearPoint:
            return Motion.centeredTransform(bounds: bounds, scale: 0.96, dy: 2)
        }
    }

    func windowDidResignKey(_ notification: Notification) {
        onResignKey?()
        if !suspendedForScreenshot, !isPinned, isVisible {
            close(autoDismissed: true)
        }
    }

    func windowDidChangeScreen(_ notification: Notification) {
        guard !panel.didDragMove, let screen = panel.screen else { return }
        currentScreen = screen
        onMaxHeightChange?(currentMaxHeight)
    }

    @objc private func screenParametersDidChange() {
        guard isVisible, !panel.didDragMove else { return }
        currentScreen = panel.screen ?? NSScreen.main
        onMaxHeightChange?(currentMaxHeight)
        applyFrame(animated: false)
    }

    private func refreshOutsideClickMonitor() {
        if isVisible && !isPinned {
            guard outsideClickMonitor == nil else { return }
            outsideClickMonitor = NSEvent.addGlobalMonitorForEvents(matching: [.leftMouseDown, .rightMouseDown]) { [weak self] _ in
                Task { @MainActor [weak self] in
                    guard let self, self.isVisible, !self.isPinned else { return }
                    let mouse = NSEvent.mouseLocation
                    if !self.panel.frame.contains(mouse) {
                        self.close(autoDismissed: true)
                    }
                }
            }
        } else {
            stopOutsideClickMonitor()
        }
    }

    private func stopOutsideClickMonitor() {
        outsideClickMonitor = nil
    }

    private func handleUserMoved() {
        currentScreen = panel.screen ?? currentScreen
        anchor = PanelAnchor(x: panel.frame.minX, topY: panel.frame.maxY)
        // 先按落点更新锚点，再分配新屏幕的高度；拖动中累积的内容变化在此只定位一次。
        onMaxHeightChange?(currentMaxHeight)
        if preferences.pinOnDrag, !isPinned {
            isPinned = true
        }
        applyFrame(animated: false)
    }

    private func applyFrame(animated: Bool) {
        let visible = activeVisibleFrame
        let currentAnchor = anchor ?? FloatingPanelLayout.preferredAnchor(
            for: .centerTop,
            size: NSSize(width: FloatingPanelLayout.panelWidth, height: targetHeight),
            visibleFrame: visible
        )
        let target = FloatingPanelLayout.frame(for: currentAnchor, desiredHeight: targetHeight, visibleFrame: visible)
        guard abs(panel.frame.width - target.width) > 0.5
                || abs(panel.frame.height - target.height) > 0.5
                || abs(panel.frame.origin.x - target.origin.x) > 0.5
                || abs(panel.frame.origin.y - target.origin.y) > 0.5 else { return }
        let reduceMotion = Motion.reduceMotion
        if animated && !reduceMotion {
            NSAnimationContext.runAnimationGroup { ctx in
                ctx.duration = Motion.Duration.panelResize
                ctx.timingFunction = Motion.Curve.easeOut
                ctx.allowsImplicitAnimation = true
                panel.animator().setFrame(target, display: true)
            }
        } else {
            panel.setFrame(target, display: true)
        }
    }

    private var activeVisibleFrame: NSRect {
        let screen = currentScreen ?? panel.screen ?? NSScreen.screens.first { $0.frame.contains(NSEvent.mouseLocation) } ?? NSScreen.main
        return screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1440, height: 900)
    }

    private func screen(for placement: PanelPlacement) -> NSScreen? {
        switch placement {
        case .belowStatusItem(let rect):
            return NSScreen.screens.first { $0.frame.intersects(rect) } ?? NSScreen.main
        case .nearPoint(let point):
            return NSScreen.screens.first { $0.frame.contains(point) } ?? NSScreen.main
        case .centerTop:
            let mouse = NSEvent.mouseLocation
            return NSScreen.screens.first { $0.frame.contains(mouse) } ?? NSScreen.main
        }
    }

    private func updateBorderColor() {
        panel.effectiveAppearance.performAsCurrentDrawingAppearance {
            panel.contentView?.layer?.borderColor = AppColors.outerBorder.cgColor
        }
    }
}

@MainActor
final class FloatingPanel: NSPanel {
    var onKeyEquivalent: ((NSEvent) -> Bool)?
    var onEscape: (() -> Void)?
    var onUserMoved: (() -> Void)?

    private var dragOriginWindow: NSPoint?
    private var dragOriginMouse: NSPoint?
    private(set) var didDragMove = false

    init(contentRect: NSRect) {
        super.init(
            contentRect: contentRect,
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        level = .floating
        collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .transient]
        isOpaque = false
        backgroundColor = .clear
        hasShadow = true
        isMovable = false
        hidesOnDeactivate = false
        animationBehavior = .none
    }

    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { false }

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if let textView = firstResponder as? NSTextView, textView.hasMarkedText() {
            return super.performKeyEquivalent(with: event)
        }
        if onKeyEquivalent?(event) == true { return true }
        // 非激活面板下系统主菜单不拦截编辑快捷键，手动路由标准 ⌘A/C/V/X/Z/⇧Z 到当前编辑框。
        if handleStandardEditShortcut(event) { return true }
        return super.performKeyEquivalent(with: event)
    }

    private func handleStandardEditShortcut(_ event: NSEvent) -> Bool {
        let mods = event.modifierFlags.intersection([.command, .control, .option, .shift])
        guard mods == .command || mods == [.command, .shift] else { return false }
        switch (event.keyCode, mods) {
        case (0, .command): return NSApp.sendAction(#selector(NSText.selectAll(_:)), to: nil, from: self)
        case (8, .command): return NSApp.sendAction(#selector(NSText.copy(_:)), to: nil, from: self)
        case (9, .command): return NSApp.sendAction(#selector(NSText.paste(_:)), to: nil, from: self)
        case (7, .command): return NSApp.sendAction(#selector(NSText.cut(_:)), to: nil, from: self)
        case (6, .command): return NSApp.sendAction(Selector(("undo:")), to: nil, from: self)
        case (6, [.command, .shift]): return NSApp.sendAction(Selector(("redo:")), to: nil, from: self)
        default: return false
        }
    }

    override func cancelOperation(_ sender: Any?) {
        if let textView = firstResponder as? NSTextView, textView.hasMarkedText() {
            textView.cancelOperation(sender)
            return
        }
        onEscape?()
    }

    override func keyDown(with event: NSEvent) {
        if event.keyCode == 53 {
            if let textView = firstResponder as? NSTextView, textView.hasMarkedText() {
                super.keyDown(with: event)
                return
            }
            onEscape?()
            return
        }
        super.keyDown(with: event)
    }

    override func sendEvent(_ event: NSEvent) {
        switch event.type {
        case .leftMouseDown:
            if shouldBeginTopbarDrag(for: event) {
                dragOriginWindow = frame.origin
                dragOriginMouse = convertPoint(toScreen: event.locationInWindow)
                didDragMove = false
                return
            }
        case .leftMouseDragged:
            if let origin = dragOriginWindow, let start = dragOriginMouse {
                let now = convertPoint(toScreen: event.locationInWindow)
                let dx = now.x - start.x
                let dy = now.y - start.y
                if hypot(dx, dy) >= 2 {
                    didDragMove = true
                    setFrameOrigin(NSPoint(x: round(origin.x + dx), y: round(origin.y + dy)))
                }
                return
            }
        case .leftMouseUp:
            if dragOriginWindow != nil {
                dragOriginWindow = nil
                dragOriginMouse = nil
                if didDragMove { onUserMoved?() }
                didDragMove = false
                return
            }
        default:
            break
        }
        super.sendEvent(event)
    }

    /// 沿父视图链检查，避免命中 NSButton 内部多层子视图（如 NSButtonTextField -> NSTextFieldSimpleLabel）时误吞点击，同时允许按住标题文字直接拖拽。
    func shouldBeginTopbarDrag(for event: NSEvent) -> Bool {
        guard let contentView else { return false }
        let point = contentView.convert(event.locationInWindow, from: nil)
        guard point.y >= contentView.bounds.height - 38 else { return false }
        var current = contentView.hitTest(point)
        while let view = current, view !== contentView {
            if let field = view as? NSTextField, !field.isEditable, !field.isSelectable {
                current = view.superview
                continue
            }
            if view is NSControl { return false }
            current = view.superview
        }
        return true
    }
}
