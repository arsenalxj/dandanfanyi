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
        didSet { updateAppearance() }
    }
    private var hovered = false {
        didSet { updateAppearance() }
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
        updateAppearance()
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override var intrinsicContentSize: NSSize { NSSize(width: 26, height: 26) }

    func setSymbol(_ name: String) {
        let config = NSImage.SymbolConfiguration(pointSize: 12, weight: .medium)
        let img = NSImage(systemSymbolName: name, accessibilityDescription: nil)?.withSymbolConfiguration(config)
        img?.isTemplate = true
        glyphView.image = img
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        for area in trackingAreas { removeTrackingArea(area) }
        addTrackingArea(NSTrackingArea(rect: bounds, options: [.mouseEnteredAndExited, .activeAlways], owner: self))
    }

    override func mouseEntered(with event: NSEvent) { hovered = true }
    override func mouseExited(with event: NSEvent) { hovered = false }

    override var isEnabled: Bool {
        didSet { updateAppearance() }
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        updateAppearance()
    }

    private func updateAppearance() {
        alphaValue = isEnabled ? 1.0 : 0.32
        glyphView.contentTintColor = (activeState || hovered) && isEnabled ? AppColors.text : AppColors.secondaryText
        effectiveAppearance.performAsCurrentDrawingAppearance {
            layer?.backgroundColor = ((activeState || hovered) && isEnabled ? AppColors.subtle : .clear).cgColor
        }
    }
}

@MainActor
final class PillButton: NSButton {
    var locked = false {
        didSet { needsDisplay = true }
    }

    init(title: String) {
        super.init(frame: .zero)
        self.title = title
        isBordered = false
        clipsToBounds = true
        font = .systemFont(ofSize: 11.5, weight: .medium)
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override var intrinsicContentSize: NSSize {
        let text = (title as NSString).size(withAttributes: [.font: font ?? NSFont.systemFont(ofSize: 11.5, weight: .medium)])
        return NSSize(width: ceil(text.width) + (locked ? 26 : 18), height: 22)
    }

    override func draw(_ dirtyRect: NSRect) {
        let rect = bounds.insetBy(dx: 0.5, dy: 0.5)
        let path = NSBezierPath(roundedRect: rect, xRadius: rect.height / 2, yRadius: rect.height / 2)
        AppColors.subtle.setFill()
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

/// 方案二极简单色分段标签栏（去系统亮蓝）。
@MainActor
final class MonochromeTabBar: NSView {
    var onSelect: ((Int) -> Void)?
    private(set) var selectedIndex: Int = 0
    private var buttons: [NSButton] = []

    init(labels: [String]) {
        super.init(frame: .zero)
        wantsLayer = true
        clipsToBounds = true
        layer?.cornerRadius = 8
        translatesAutoresizingMaskIntoConstraints = false
        heightAnchor.constraint(equalToConstant: 30).isActive = true

        let stack = NSStackView()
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
            let btn = NSButton(title: label, target: self, action: #selector(tapped(_:)))
            btn.tag = index
            btn.isBordered = false
            btn.font = .systemFont(ofSize: 12, weight: .medium)
            btn.wantsLayer = true
            btn.layer?.cornerRadius = 6
            btn.translatesAutoresizingMaskIntoConstraints = false
            btn.heightAnchor.constraint(equalToConstant: 24).isActive = true
            buttons.append(btn)
            stack.addArrangedSubview(btn)
        }
        updateAppearance()
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    func select(_ index: Int) {
        guard index >= 0, index < buttons.count else { return }
        selectedIndex = index
        updateAppearance()
    }

    @objc private func tapped(_ sender: NSButton) {
        select(sender.tag)
        onSelect?(sender.tag)
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        updateAppearance()
    }

    private func updateAppearance() {
        effectiveAppearance.performAsCurrentDrawingAppearance {
            layer?.backgroundColor = AppColors.subtle.cgColor
            for (index, btn) in buttons.enumerated() {
                let active = index == selectedIndex
                btn.contentTintColor = active ? AppColors.text : AppColors.secondaryText
                btn.layer?.backgroundColor = (active ? AppColors.background : .clear).cgColor
                btn.layer?.shadowOpacity = active ? 0.08 : 0
                btn.layer?.shadowRadius = 2
                btn.layer?.shadowOffset = CGSize(width: 0, height: -1)
            }
        }
    }
}

@MainActor
final class MicroPillButton: NSButton {
    private var hovered = false {
        didSet { needsDisplay = true }
    }

    init(title: String = "") {
        super.init(frame: .zero)
        self.title = title
        isBordered = false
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
        let fill = primary ? AppColors.accent : (isHighlighted ? AppColors.subtle : AppColors.background)
        fill.withAlphaComponent(isEnabled ? (isHighlighted ? 0.85 : 1) : (primary ? 0.35 : 0.65)).setFill()
        path.fill()
        if !primary {
            let border = AppColors.controlBorder.usingColorSpace(.sRGB) ?? AppColors.controlBorder
            let stroke = isEnabled ? border : border.withAlphaComponent(border.alphaComponent * 0.6)
            stroke.setStroke()
            path.lineWidth = 1
            path.stroke()
        }
        let text = formattedTitle()
        let size = text.size()
        text.draw(at: NSPoint(x: round(frame.midX - size.width / 2), y: round(frame.midY - size.height / 2)))
    }
}
