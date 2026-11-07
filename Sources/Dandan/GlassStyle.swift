import AppKit

@MainActor
enum GlassStyle {
    static func background() -> NSView {
        let view = NSVisualEffectView(frame: NSRect(x: 0, y: 0, width: 420, height: 480))
        view.material = .popover
        view.blendingMode = .behindWindow
        view.state = .active
        return view
    }

    static func card(containing content: NSView, inset: CGFloat = 12) -> NSView {
        let card = GlassCardView()
        content.translatesAutoresizingMaskIntoConstraints = false
        card.addSubview(content)
        NSLayoutConstraint.activate([
            content.leadingAnchor.constraint(equalTo: card.leadingAnchor, constant: inset),
            content.trailingAnchor.constraint(equalTo: card.trailingAnchor, constant: -inset),
            content.topAnchor.constraint(equalTo: card.topAnchor, constant: inset),
            content.bottomAnchor.constraint(equalTo: card.bottomAnchor, constant: -inset)
        ])
        return card
    }

    static func button(_ button: NSButton, primary: Bool = false) {
        button.bezelStyle = .rounded
        button.isBordered = true
        button.font = .systemFont(ofSize: 12, weight: primary ? .semibold : .regular)
        button.controlSize = .regular
        if primary {
            button.bezelColor = .controlAccentColor
            button.contentTintColor = .white
        }
    }
}

@MainActor
private final class GlassCardView: NSView {
    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        layer?.cornerRadius = 14
        layer?.borderWidth = 0.5
        layer?.masksToBounds = true
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }
    override var wantsUpdateLayer: Bool { true }

    override func updateLayer() {
        let dark = effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        layer?.backgroundColor = (dark ? NSColor(white: 0.18, alpha: 0.84)
                                      : NSColor(white: 1, alpha: 0.82)).cgColor
        layer?.borderColor = (dark ? NSColor.white.withAlphaComponent(0.10)
                                  : NSColor.black.withAlphaComponent(0.06)).cgColor
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }
}
