import AppKit

@MainActor
enum AppColors {
    static let background = adaptive(0xFFFFFF, 0x141413)
    static let subtle = adaptive(0xF5F5F3, 0x1F1F1D)
    static let separator = NSColor(name: nil) { appearance in
        appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            ? .white.withAlphaComponent(0.09) : NSColor(srgbRed: 234/255, green: 234/255, blue: 230/255, alpha: 1)
    }
    static let controlBorder = NSColor(name: nil) { appearance in
        appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            ? .white.withAlphaComponent(0.16) : NSColor(srgbRed: 224/255, green: 224/255, blue: 218/255, alpha: 1)
    }
    static let outerBorder = NSColor(name: nil) { appearance in
        appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            ? .white.withAlphaComponent(0.11) : NSColor(srgbRed: 17/255, green: 17/255, blue: 16/255, alpha: 0.11)
    }
    static let text = adaptive(0x111110, 0xF3F3F1)
    static let secondaryText = adaptive(0x73726E, 0x989790)
    static let accent = text
    static let onAccent = background
    static let success = adaptive(0x1E7A4C, 0x5AC98E)
    static let warning = adaptive(0x8A5D0C, 0xE8B84B)
    static let error = adaptive(0xC0392B, 0xF26D6D)

    private static func adaptive(_ light: UInt32, _ dark: UInt32) -> NSColor {
        NSColor(name: nil) { appearance in
            let hex = appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua ? dark : light
            return NSColor(srgbRed: CGFloat((hex >> 16) & 255) / 255,
                           green: CGFloat((hex >> 8) & 255) / 255,
                           blue: CGFloat(hex & 255) / 255, alpha: 1)
        }
    }
}

@MainActor
enum Style {
    static func background() -> NSView { PaperView(frame: NSRect(x: 0, y: 0, width: 420, height: 440)) }

    static func separator() -> NSView { HairlineView() }

    static func brandIcon(size: CGFloat = 18) -> NSImageView {
        let icon = NSImageView()
        if let url = AppResources.bundle?.url(forResource: "BrandIcon", withExtension: "png") {
            icon.image = NSImage(contentsOf: url)
        }
        icon.imageScaling = .scaleProportionallyUpOrDown
        icon.wantsLayer = true
        icon.layer?.cornerRadius = 4
        icon.layer?.masksToBounds = true
        icon.setAccessibilityElement(false)
        icon.translatesAutoresizingMaskIntoConstraints = false
        icon.widthAnchor.constraint(equalToConstant: size).isActive = true
        icon.heightAnchor.constraint(equalToConstant: size).isActive = true
        return icon
    }

    static func button(_ button: NSButton, primary: Bool = false) {
        let cell = ActionCell(textCell: button.title)
        cell.primary = primary
        cell.target = button.target
        cell.action = button.action
        cell.isEnabled = button.isEnabled
        cell.setButtonType(.momentaryPushIn)
        cell.alignment = .center
        button.cell = cell
        button.isBordered = false
        button.wantsLayer = true
        button.clipsToBounds = true
        button.font = .systemFont(ofSize: 12, weight: primary ? .semibold : .medium)
        button.translatesAutoresizingMaskIntoConstraints = false
        button.heightAnchor.constraint(equalToConstant: 28).isActive = true
    }

    static func iconButton(
        symbol: String,
        toolTip: String,
        identifier: String,
        target: AnyObject,
        action: Selector
    ) -> IconButton {
        let button = IconButton(symbol: symbol)
        button.toolTip = toolTip
        button.setAccessibilityLabel(toolTip)
        button.setAccessibilityIdentifier(identifier)
        button.target = target
        button.action = action
        return button
    }
}

@MainActor
class PaperView: NSView {
    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        clipsToBounds = true
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override var wantsUpdateLayer: Bool { true }

    override func updateLayer() {
        effectiveAppearance.performAsCurrentDrawingAppearance {
            layer?.backgroundColor = AppColors.background.cgColor
        }
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }
}

@MainActor
final class HairlineView: NSView {
    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        clipsToBounds = true
        translatesAutoresizingMaskIntoConstraints = false
        heightAnchor.constraint(equalToConstant: 1).isActive = true
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override var wantsUpdateLayer: Bool { true }

    override func updateLayer() {
        effectiveAppearance.performAsCurrentDrawingAppearance {
            layer?.backgroundColor = AppColors.separator.cgColor
        }
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }
}

@MainActor
final class IconButton: NSButton {
    var activeState = false {
        didSet {
            let changed = activeState != oldValue
            updateAppearance(animated: changed && window != nil)
            if changed, window != nil {
                Motion.animatePop(layer: glyphView.layer, bounds: glyphView.bounds, fromScale: 0.84)
            }
        }
    }
    private var hovered = false {
        didSet {
            if hovered != oldValue { updateAppearance(animated: true) }
        }
    }
    private let glyphView = NSImageView()

    init(symbol: String) {
        super.init(frame: NSRect(x: 0, y: 0, width: 26, height: 26))
        isBordered = false
        title = ""
        imagePosition = .noImage
        wantsLayer = true
        clipsToBounds = true
        layer?.cornerRadius = 6
        translatesAutoresizingMaskIntoConstraints = false
        setContentHuggingPriority(.required, for: .horizontal)
        setContentHuggingPriority(.required, for: .vertical)
        widthAnchor.constraint(equalToConstant: 26).isActive = true
        heightAnchor.constraint(equalToConstant: 26).isActive = true

        glyphView.wantsLayer = true
        glyphView.imageScaling = .scaleProportionallyDown
        glyphView.translatesAutoresizingMaskIntoConstraints = false
        addSubview(glyphView)
        NSLayoutConstraint.activate([
            glyphView.centerXAnchor.constraint(equalTo: centerXAnchor),
            glyphView.centerYAnchor.constraint(equalTo: centerYAnchor),
            glyphView.widthAnchor.constraint(equalToConstant: 14),
            glyphView.heightAnchor.constraint(equalToConstant: 14)
        ])
        setSymbol(symbol)
        updateAppearance(animated: false)
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override var intrinsicContentSize: NSSize { NSSize(width: 26, height: 26) }

    func setSymbol(_ name: String) {
        let config = NSImage.SymbolConfiguration(pointSize: 12, weight: .medium)
        let img = NSImage(systemSymbolName: name, accessibilityDescription: nil)?.withSymbolConfiguration(config)
        img?.isTemplate = true
        if glyphView.image != nil, window != nil {
            Motion.crossfade(layer: glyphView.layer, duration: 0.12)
        }
        glyphView.image = img
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        for area in trackingAreas { removeTrackingArea(area) }
        addTrackingArea(NSTrackingArea(rect: bounds, options: [.mouseEnteredAndExited, .activeAlways], owner: self))
    }

    override func mouseEntered(with event: NSEvent) { hovered = true }
    override func mouseExited(with event: NSEvent) { hovered = false }

    override func highlight(_ flag: Bool) {
        super.highlight(flag)
        guard isEnabled else { return }
        if flag {
            let pressed = Motion.centeredTransform(bounds: glyphView.bounds, scale: 0.86)
            Motion.animateTransform(on: glyphView.layer, to: pressed, duration: Motion.Duration.press, timing: Motion.Curve.easeOut, key: "motion.press")
        } else {
            Motion.animateSpringTransform(on: glyphView.layer, to: CATransform3DIdentity, spring: .tactile, key: "motion.press")
        }
    }

    override var isEnabled: Bool {
        didSet { updateAppearance(animated: false) }
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        updateAppearance(animated: false)
    }

    private func updateAppearance(animated: Bool) {
        alphaValue = isEnabled ? 1.0 : 0.32
        glyphView.contentTintColor = (activeState || hovered) && isEnabled ? AppColors.text : AppColors.secondaryText
        effectiveAppearance.performAsCurrentDrawingAppearance {
            let bg = ((activeState || hovered) && isEnabled ? AppColors.subtle : .clear).cgColor
            Motion.setBackgroundColor(on: layer, to: bg, animated: animated && window != nil)
        }
    }
}

@MainActor
final class ActionButton: NSButton {
    private var hovered = false {
        didSet {
            guard hovered != oldValue else { return }
            (cell as? ActionCell)?.isHovered = hovered
            if window != nil {
                Motion.crossfade(layer: layer, duration: Motion.Duration.hover)
            }
            needsDisplay = true
        }
    }

    var isRecordingPulse = false {
        didSet {
            guard isRecordingPulse != oldValue else { return }
            updateRecordingPulse()
        }
    }

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
    }

    convenience init(title: String, target: AnyObject? = nil, action: Selector? = nil) {
        self.init(frame: .zero)
        self.title = title
        self.target = target
        self.action = action
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        for area in trackingAreas { removeTrackingArea(area) }
        addTrackingArea(NSTrackingArea(rect: bounds, options: [.mouseEnteredAndExited, .activeAlways], owner: self))
    }

    override func mouseEntered(with event: NSEvent) {
        guard isEnabled else { return }
        hovered = true
    }

    override func mouseExited(with event: NSEvent) {
        hovered = false
    }

    override func highlight(_ flag: Bool) {
        super.highlight(flag)
        guard isEnabled else { return }
        if flag {
            let pressed = Motion.centeredTransform(bounds: bounds, scale: 0.965)
            Motion.animateTransform(on: layer, to: pressed, duration: Motion.Duration.press, timing: Motion.Curve.easeOut, key: "motion.press")
        } else {
            Motion.animateSpringTransform(on: layer, to: CATransform3DIdentity, spring: .tactile, key: "motion.press")
        }
    }

    override var isEnabled: Bool {
        didSet {
            if !isEnabled { hovered = false }
        }
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        updateRecordingPulse()
    }

    override func viewDidHide() {
        super.viewDidHide()
        layer?.removeAnimation(forKey: "motion.recordPulse")
    }

    override func viewDidUnhide() {
        super.viewDidUnhide()
        updateRecordingPulse()
    }

    private func updateRecordingPulse() {
        layer?.removeAnimation(forKey: "motion.recordPulse")
        (cell as? ActionCell)?.isRecording = isRecordingPulse
        needsDisplay = true
        guard isRecordingPulse, window != nil, !isHidden, !Motion.reduceMotion else { return }
        let anim = CABasicAnimation(keyPath: "opacity")
        anim.fromValue = Float(1.0)
        anim.toValue = Float(0.62)
        anim.duration = Motion.Duration.pulseHalf
        anim.autoreverses = true
        anim.repeatCount = .infinity
        anim.timingFunction = Motion.Curve.easeInOut
        layer?.add(anim, forKey: "motion.recordPulse")
    }
}

@MainActor
final class PillButton: NSButton {
    var locked = false {
        didSet { needsDisplay = true }
    }
    private var hovered = false {
        didSet {
            guard hovered != oldValue else { return }
            if window != nil { Motion.crossfade(layer: layer, duration: Motion.Duration.hover) }
            needsDisplay = true
        }
    }

    init(title: String) {
        super.init(frame: .zero)
        self.title = title
        isBordered = false
        wantsLayer = true
        clipsToBounds = true
        font = .systemFont(ofSize: 11.5, weight: .medium)
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    func pulseFlip() {
        guard window != nil else { return }
        Motion.crossfade(layer: layer, duration: 0.12)
        Motion.animatePop(layer: layer, bounds: bounds, fromScale: 0.93)
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        for area in trackingAreas { removeTrackingArea(area) }
        addTrackingArea(NSTrackingArea(rect: bounds, options: [.mouseEnteredAndExited, .activeAlways], owner: self))
    }

    override func mouseEntered(with event: NSEvent) {
        guard isEnabled else { return }
        hovered = true
    }

    override func mouseExited(with event: NSEvent) {
        hovered = false
    }

    override func highlight(_ flag: Bool) {
        super.highlight(flag)
        guard isEnabled else { return }
        if flag {
            let pressed = Motion.centeredTransform(bounds: bounds, scale: 0.95)
            Motion.animateTransform(on: layer, to: pressed, duration: Motion.Duration.press, timing: Motion.Curve.easeOut, key: "motion.press")
        } else {
            Motion.animateSpringTransform(on: layer, to: CATransform3DIdentity, spring: .tactile, key: "motion.press")
        }
    }

    override var isEnabled: Bool {
        didSet { if !isEnabled { hovered = false } }
    }

    override var intrinsicContentSize: NSSize {
        let text = (title as NSString).size(withAttributes: [.font: font ?? NSFont.systemFont(ofSize: 11.5, weight: .medium)])
        return NSSize(width: ceil(text.width) + (locked ? 26 : 18), height: 22)
    }

    override func draw(_ dirtyRect: NSRect) {
        let rect = bounds.insetBy(dx: 0.5, dy: 0.5)
        let path = NSBezierPath(roundedRect: rect, xRadius: rect.height / 2, yRadius: rect.height / 2)
        (hovered && isEnabled ? AppColors.separator : AppColors.subtle).setFill()
        path.fill()
        if locked {
            AppColors.text.setStroke()
            path.lineWidth = 1
            path.stroke()
        }
        var textX: CGFloat = 9
        if locked {
            AppColors.text.setFill()
            NSBezierPath(ovalIn: NSRect(x: 8, y: bounds.midY - 2.5, width: 5, height: 5)).fill()
            textX = 17
        }
        let attrs: [NSAttributedString.Key: Any] = [
            .font: font ?? NSFont.systemFont(ofSize: 11.5, weight: .medium),
            .foregroundColor: isEnabled ? AppColors.text : AppColors.secondaryText
        ]
        let size = (title as NSString).size(withAttributes: attrs)
        (title as NSString).draw(at: NSPoint(x: textX, y: bounds.midY - size.height / 2), withAttributes: attrs)
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }
}

/// 方案二极简单色分段标签栏（去系统亮蓝），带弹簧滑动选中胶囊。
@MainActor
final class MonochromeTabBar: NSView {
    var onSelect: ((Int) -> Void)?
    private(set) var selectedIndex: Int = 0
    private var buttons: [TabButton] = []
    private let thumbView = NSView()
    private let stack = NSStackView()
    private var hasLaidOutThumb = false
    private var lastLaidOutBounds: CGRect = .zero

    init(labels: [String]) {
        super.init(frame: .zero)
        wantsLayer = true
        clipsToBounds = true
        layer?.cornerRadius = 8
        translatesAutoresizingMaskIntoConstraints = false
        heightAnchor.constraint(equalToConstant: 30).isActive = true

        thumbView.wantsLayer = true
        thumbView.layer?.cornerRadius = 6
        thumbView.layer?.shadowOpacity = 0.08
        thumbView.layer?.shadowRadius = 2
        thumbView.layer?.shadowOffset = CGSize(width: 0, height: -1)
        addSubview(thumbView)

        stack.orientation = .horizontal
        stack.alignment = .centerY
        stack.distribution = .fillEqually
        stack.spacing = 2
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 3),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -3),
            stack.topAnchor.constraint(equalTo: topAnchor, constant: 3),
            stack.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -3)
        ])

        for (index, label) in labels.enumerated() {
            let btn = TabButton(title: label, target: self, action: #selector(tapped(_:)))
            btn.tag = index
            btn.isBordered = false
            btn.font = .systemFont(ofSize: 12, weight: .medium)
            btn.wantsLayer = true
            btn.layer?.cornerRadius = 6
            btn.translatesAutoresizingMaskIntoConstraints = false
            btn.heightAnchor.constraint(equalToConstant: 24).isActive = true
            btn.onHoverChanged = { [weak self] in self?.updateButtonColors(animated: true) }
            buttons.append(btn)
            stack.addArrangedSubview(btn)
        }
        updateAppearance(animated: false)
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    func select(_ index: Int, animated: Bool = true) {
        guard index >= 0, index < buttons.count else { return }
        let changed = selectedIndex != index
        selectedIndex = index
        updateButtonColors(animated: animated && changed)
        positionThumb(animated: animated && changed && hasLaidOutThumb && window != nil)
    }

    @objc private func tapped(_ sender: NSButton) {
        let changed = sender.tag != selectedIndex
        select(sender.tag, animated: true)
        if changed { onSelect?(sender.tag) }
    }

    override func layout() {
        super.layout()
        if !hasLaidOutThumb || bounds != lastLaidOutBounds {
            positionThumb(animated: false)
            if bounds.width > 0 {
                hasLaidOutThumb = true
                lastLaidOutBounds = bounds
            }
        }
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        updateAppearance(animated: false)
    }

    private func targetThumbFrame() -> NSRect {
        guard !buttons.isEmpty, selectedIndex >= 0, selectedIndex < buttons.count,
              bounds.width > 6, bounds.height > 6 else { return .zero }
        let count = CGFloat(buttons.count)
        let inset: CGFloat = 3
        let spacing: CGFloat = 2
        let innerWidth = bounds.width - inset * 2
        let innerHeight = bounds.height - inset * 2
        let itemWidth = (innerWidth - spacing * (count - 1)) / count
        let x = inset + CGFloat(selectedIndex) * (itemWidth + spacing)
        return NSRect(x: x, y: inset, width: itemWidth, height: innerHeight)
    }

    private func positionThumb(animated: Bool) {
        let target = targetThumbFrame()
        guard target.width > 0, target.height > 0 else { return }
        guard animated, !Motion.reduceMotion, let thumbLayer = thumbView.layer else {
            thumbView.layer?.removeAnimation(forKey: "motion.thumb.pos")
            thumbView.layer?.removeAnimation(forKey: "motion.thumb.bounds")
            thumbView.frame = target
            return
        }
        let fromPos = thumbLayer.presentation()?.position ?? thumbLayer.position
        let fromBounds = thumbLayer.presentation()?.bounds ?? thumbLayer.bounds
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        thumbView.frame = target
        CATransaction.commit()
        let toPos = thumbLayer.position
        let toBounds = thumbLayer.bounds

        let posAnim = Motion.SpringSpec.snappy.makeAnimation(keyPath: "position")
        posAnim.fromValue = NSValue(point: fromPos)
        posAnim.toValue = NSValue(point: toPos)
        thumbLayer.add(posAnim, forKey: "motion.thumb.pos")

        if abs(fromBounds.width - toBounds.width) > 0.5 {
            let boundsAnim = Motion.SpringSpec.snappy.makeAnimation(keyPath: "bounds")
            boundsAnim.fromValue = NSValue(rect: fromBounds)
            boundsAnim.toValue = NSValue(rect: toBounds)
            thumbLayer.add(boundsAnim, forKey: "motion.thumb.bounds")
        }
    }

    private func updateAppearance(animated: Bool) {
        effectiveAppearance.performAsCurrentDrawingAppearance {
            layer?.backgroundColor = AppColors.subtle.cgColor
            thumbView.layer?.backgroundColor = AppColors.background.cgColor
            thumbView.layer?.shadowColor = NSColor.black.cgColor
        }
        updateButtonColors(animated: animated)
    }

    private func updateButtonColors(animated: Bool) {
        effectiveAppearance.performAsCurrentDrawingAppearance {
            for (index, btn) in buttons.enumerated() {
                let active = index == selectedIndex
                if animated, window != nil {
                    Motion.crossfade(layer: btn.layer, duration: Motion.Duration.hover)
                }
                btn.contentTintColor = (active || btn.isHovered) ? AppColors.text : AppColors.secondaryText
            }
        }
    }
}

@MainActor
private final class TabButton: NSButton {
    var onHoverChanged: (() -> Void)?
    private(set) var isHovered = false

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        for area in trackingAreas { removeTrackingArea(area) }
        addTrackingArea(NSTrackingArea(rect: bounds, options: [.mouseEnteredAndExited, .activeAlways], owner: self))
    }

    override func mouseEntered(with event: NSEvent) {
        isHovered = true
        onHoverChanged?()
    }

    override func mouseExited(with event: NSEvent) {
        isHovered = false
        onHoverChanged?()
    }
}

@MainActor
final class MicroPillButton: NSButton {
    private var hovered = false {
        didSet {
            guard hovered != oldValue else { return }
            if window != nil { Motion.crossfade(layer: layer, duration: Motion.Duration.hover) }
            needsDisplay = true
        }
    }

    init(title: String = "") {
        super.init(frame: .zero)
        self.title = title
        isBordered = false
        wantsLayer = true
        clipsToBounds = true
        font = .systemFont(ofSize: 11, weight: .medium)
        translatesAutoresizingMaskIntoConstraints = false
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override var title: String {
        didSet {
            invalidateIntrinsicContentSize()
            needsDisplay = true
        }
    }

    override var intrinsicContentSize: NSSize {
        let attrs: [NSAttributedString.Key: Any] = [.font: font ?? NSFont.systemFont(ofSize: 11, weight: .medium)]
        let size = (title as NSString).size(withAttributes: attrs)
        return NSSize(width: ceil(size.width) + 16, height: 22)
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        for area in trackingAreas { removeTrackingArea(area) }
        addTrackingArea(NSTrackingArea(rect: bounds, options: [.mouseEnteredAndExited, .activeAlways], owner: self))
    }

    override func mouseEntered(with event: NSEvent) { hovered = true }
    override func mouseExited(with event: NSEvent) { hovered = false }

    override func highlight(_ flag: Bool) {
        super.highlight(flag)
        guard isEnabled else { return }
        if flag {
            let pressed = Motion.centeredTransform(bounds: bounds, scale: 0.95)
            Motion.animateTransform(on: layer, to: pressed, duration: Motion.Duration.press, timing: Motion.Curve.easeOut, key: "motion.press")
        } else {
            Motion.animateSpringTransform(on: layer, to: CATransform3DIdentity, spring: .tactile, key: "motion.press")
        }
    }

    override var contentTintColor: NSColor? {
        didSet { needsDisplay = true }
    }

    override func draw(_ dirtyRect: NSRect) {
        let path = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: 6, yRadius: 6)
        (hovered ? AppColors.separator : AppColors.subtle).setFill()
        path.fill()
        let baseColor = contentTintColor ?? AppColors.secondaryText
        let color = hovered && contentTintColor == nil ? AppColors.text : baseColor
        let attrs: [NSAttributedString.Key: Any] = [
            .font: font ?? NSFont.systemFont(ofSize: 11, weight: .medium),
            .foregroundColor: color
        ]
        let size = (title as NSString).size(withAttributes: attrs)
        (title as NSString).draw(at: NSPoint(x: round(bounds.midX - size.width / 2), y: round(bounds.midY - size.height / 2)), withAttributes: attrs)
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }
}

@MainActor
private final class ActionCell: NSButtonCell {
    var primary = false
    var isHovered = false
    var isRecording = false

    private func formattedTitle() -> NSAttributedString {
        let color = primary ? AppColors.onAccent : (isEnabled ? AppColors.text : AppColors.secondaryText)
        let text = NSMutableAttributedString(
            string: title,
            attributes: [.font: font ?? NSFont.systemFont(ofSize: 12, weight: primary ? .semibold : .medium), .foregroundColor: color]
        )
        let hintRange = (title as NSString).range(of: "⌘")
        let returnRange = (title as NSString).range(of: "↩")
        let keyStart = hintRange.location != NSNotFound ? hintRange.location : returnRange.location
        if keyStart != NSNotFound {
            text.addAttributes(
                [.foregroundColor: color.withAlphaComponent(0.68), .font: NSFont.systemFont(ofSize: 10.5, weight: .regular)],
                range: NSRange(location: keyStart, length: text.length - keyStart)
            )
        }
        return text
    }

    override var cellSize: NSSize {
        let size = formattedTitle().size()
        return NSSize(width: ceil(size.width) + 22, height: 28)
    }

    override func cellSize(forBounds rect: NSRect) -> NSSize {
        cellSize
    }

    override func draw(withFrame frame: NSRect, in view: NSView) {
        let path = NSBezierPath(roundedRect: frame.insetBy(dx: 0.5, dy: 0.5), xRadius: 6, yRadius: 6)
        let fill: NSColor
        let alpha: CGFloat
        if primary {
            fill = AppColors.accent
            alpha = isEnabled ? (isHighlighted ? 0.82 : (isHovered ? 0.90 : 1)) : 0.35
        } else {
            fill = (isHighlighted || isHovered || isRecording) ? AppColors.subtle : AppColors.background
            alpha = isEnabled ? (isHighlighted ? 0.88 : 1) : 0.65
        }
        fill.withAlphaComponent(alpha).setFill()
        path.fill()
        if !primary {
            let baseBorder = isRecording ? AppColors.text : AppColors.controlBorder
            let border = baseBorder.usingColorSpace(.sRGB) ?? baseBorder
            let stroke = isEnabled ? border : border.withAlphaComponent(border.alphaComponent * 0.6)
            stroke.setStroke()
            path.lineWidth = isRecording ? 1.2 : 1
            path.stroke()
        }
        let text = formattedTitle()
        let size = text.size()
        text.draw(at: NSPoint(x: round(frame.midX - size.width / 2), y: round(frame.midY - size.height / 2)))
    }
}
