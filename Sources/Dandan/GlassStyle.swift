import AppKit

/// 色值来自 zhongguo-traditional-colors/assets/data/images.js，保留色库原值。
@MainActor
enum AppColors {
    static let background = adaptive(0xEEF7F2, 0x0F1A20) // 月白 / 墨黑
    static let surface = adaptive(0xFFFEF8, 0x101F30) // 象牙白 / 暗蓝
    static let text = adaptive(0x0F1A20, 0xEEF7F2) // 墨黑 / 月白
    static let secondaryText = adaptive(0x3B4F5C, 0xC6D7DB) // 黛色 / 月白天青
    static let accent = adaptive(0x1A3A5F, 0x93D5DC) // 青黛 / 清水蓝
    static let onAccent = adaptive(0xFFFEF8, 0x0F1A20) // 象牙白 / 墨黑
    static let success = adaptive(0x1A6840, 0xA0D6B4) // 荷叶绿 / 松花绿
    static let error = adaptive(0xB34B43, 0xFF6B6B) // 梅红 / 霞绯
    static let warning = adaptive(0x553B18, 0xE6C24D) // 焦茶绿 / 鸦黄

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
enum GlassStyle {
    static func background() -> NSView {
        let view = NSVisualEffectView(frame: NSRect(x: 0, y: 0, width: 420, height: 480))
        view.material = .popover
        view.blendingMode = .behindWindow
        view.state = .active
        let tint = GlassBackgroundView(frame: view.bounds)
        tint.autoresizingMask = [.width, .height]
        view.addSubview(tint)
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
        let cell = GlassButtonCell(textCell: button.title)
        cell.primary = primary
        cell.target = button.target
        cell.action = button.action
        cell.isEnabled = button.isEnabled
        cell.setButtonType(.momentaryPushIn)
        cell.alignment = .center
        button.cell = cell
        button.bezelStyle = .rounded
        button.isBordered = true
        button.font = .systemFont(ofSize: 12, weight: primary ? .semibold : .regular)
        button.controlSize = .regular
        button.bezelColor = primary ? AppColors.accent : AppColors.surface
        button.contentTintColor = primary ? AppColors.onAccent : AppColors.text
    }

}

/// AppKit 会对带 bezelColor 的禁用按钮反转文字色；只接管标题绘制，保留原生按键与焦点行为。
@MainActor
private final class GlassButtonCell: NSButtonCell {
    var primary = false

    override func drawTitle(_ title: NSAttributedString, withFrame frame: NSRect, in controlView: NSView) -> NSRect {
        let styled = NSMutableAttributedString(attributedString: title)
        let color = isEnabled ? (primary ? AppColors.onAccent : AppColors.text) : AppColors.secondaryText
        styled.addAttribute(.foregroundColor, value: color, range: NSRange(location: 0, length: styled.length))
        styled.draw(in: frame)
        return frame
    }
}

@MainActor
private final class GlassBackgroundView: NSView {
    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        AppColors.background.setFill()
        dirtyRect.fill()
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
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
        effectiveAppearance.performAsCurrentDrawingAppearance {
            layer?.backgroundColor = AppColors.surface.cgColor
            layer?.borderColor = AppColors.secondaryText.withAlphaComponent(0.16).cgColor
        }
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }
}
