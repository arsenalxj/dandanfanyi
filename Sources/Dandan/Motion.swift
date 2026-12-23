import AppKit
import QuartzCore

/// 蛋蛋翻译统一动效引擎：收口弹簧物理、曲线节奏、减动效降级与省电呼吸态。
@MainActor
enum Motion {
    /// 测试注入开关；正式运行时为 nil，直接读取系统「减少动态效果」设置。
    static var overrideReduceMotion: Bool?

    static var reduceMotion: Bool {
        overrideReduceMotion ?? NSWorkspace.shared.accessibilityDisplayShouldReduceMotion
    }

    enum Duration {
        static let hover: TimeInterval = 0.10
        static let press: TimeInterval = 0.085
        static let panelOut: TimeInterval = 0.11
        static let panelResize: TimeInterval = 0.18
        static let pageSwitch: TimeInterval = 0.18
        static let contentFade: TimeInterval = 0.16
        static let reducedFade: TimeInterval = 0.08
        static let pulseHalf: TimeInterval = 0.78
    }

    @MainActor
    enum Curve {
        static let easeOut = CAMediaTimingFunction(controlPoints: 0.22, 1.0, 0.36, 1.0)
        static let easeIn = CAMediaTimingFunction(controlPoints: 0.4, 0.0, 1.0, 1.0)
        static let easeInOut = CAMediaTimingFunction(controlPoints: 0.37, 0.0, 0.63, 1.0)
    }

    struct SpringSpec: Sendable {
        let stiffness: CGFloat
        let damping: CGFloat
        let mass: CGFloat

        /// 浮窗浮出、分段滑块：稳健克制、几乎无晃动（约 190ms）
        static let snappy = SpringSpec(stiffness: 420, damping: 33, mass: 1.0)
        /// 划词浮标：小元素轻快弹出（约 170ms）
        static let orb = SpringSpec(stiffness: 500, damping: 30, mass: 0.85)
        /// 按钮按压回弹、置顶/方向轻反馈（约 150ms）
        static let tactile = SpringSpec(stiffness: 560, damping: 32, mass: 0.8)

        func makeAnimation(keyPath: String) -> CASpringAnimation {
            let anim = CASpringAnimation(keyPath: keyPath)
            anim.stiffness = stiffness
            anim.damping = damping
            anim.mass = mass
            anim.initialVelocity = 0
            anim.duration = anim.settlingDuration
            return anim
        }
    }

    /// 绕指定局部坐标点进行缩放与位移，不修改 `layer.anchorPoint`，避免与 AppKit AutoLayout 冲突。
    static func transform(
        around anchor: CGPoint,
        scale: CGFloat = 1,
        dx: CGFloat = 0,
        dy: CGFloat = 0
    ) -> CATransform3D {
        var t = CATransform3DIdentity
        t = CATransform3DTranslate(t, anchor.x + dx, anchor.y + dy, 0)
        if scale != 1 {
            t = CATransform3DScale(t, scale, scale, 1)
        }
        t = CATransform3DTranslate(t, -anchor.x, -anchor.y, 0)
        return t
    }

    static func centeredTransform(
        bounds: CGRect,
        scale: CGFloat = 1,
        dx: CGFloat = 0,
        dy: CGFloat = 0
    ) -> CATransform3D {
        transform(around: CGPoint(x: bounds.midX, y: bounds.midY), scale: scale, dx: dx, dy: dy)
    }

    /// 弹簧过渡到目标 transform，自动从当前 `presentation()` 承接，支持中途打断无缝转向。
    static func animateSpringTransform(
        on layer: CALayer?,
        from explicitFrom: CATransform3D? = nil,
        to target: CATransform3D,
        spring: SpringSpec = .snappy,
        key: String = "motion.transform"
    ) {
        guard let layer else { return }
        if reduceMotion {
            layer.removeAnimation(forKey: key)
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            layer.transform = target
            CATransaction.commit()
            return
        }
        let fromValue = explicitFrom ?? layer.presentation()?.transform ?? layer.transform
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        layer.transform = target
        CATransaction.commit()

        let anim = spring.makeAnimation(keyPath: "transform")
        anim.fromValue = NSValue(caTransform3D: fromValue)
        anim.toValue = NSValue(caTransform3D: target)
        layer.add(anim, forKey: key)
    }

    /// 曲线过渡到目标 transform（用于按压、退场等干脆动作）。
    static func animateTransform(
        on layer: CALayer?,
        to target: CATransform3D,
        duration: TimeInterval,
        timing: CAMediaTimingFunction = Curve.easeOut,
        key: String = "motion.transform"
    ) {
        guard let layer else { return }
        if reduceMotion {
            layer.removeAnimation(forKey: key)
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            layer.transform = target
            CATransaction.commit()
            return
        }
        let fromValue = layer.presentation()?.transform ?? layer.transform
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        layer.transform = target
        CATransaction.commit()

        let anim = CABasicAnimation(keyPath: "transform")
        anim.fromValue = NSValue(caTransform3D: fromValue)
        anim.toValue = NSValue(caTransform3D: target)
        anim.duration = duration
        anim.timingFunction = timing
        layer.add(anim, forKey: key)
    }

    /// 新内容出现：保持 model layer 为终态（不干扰布局与截图），以轻淡入 + 微位移交代新内容到达。
    static func animateReveal(
        layer: CALayer?,
        dx: CGFloat = 0,
        dy: CGFloat = 4,
        duration: TimeInterval = Duration.contentFade
    ) {
        guard let layer else { return }
        layer.removeAnimation(forKey: "motion.reveal.opacity")
        layer.removeAnimation(forKey: "motion.reveal.transform")

        let fade = CABasicAnimation(keyPath: "opacity")
        fade.fromValue = Float(0)
        fade.toValue = Float(1)
        fade.duration = reduceMotion ? Duration.reducedFade : duration
        fade.timingFunction = Curve.easeOut
        layer.add(fade, forKey: "motion.reveal.opacity")

        guard !reduceMotion, (dx != 0 || dy != 0) else { return }
        let move = CABasicAnimation(keyPath: "transform")
        move.fromValue = NSValue(caTransform3D: CATransform3DMakeTranslation(dx, dy, 0))
        move.toValue = NSValue(caTransform3D: CATransform3DIdentity)
        move.duration = duration
        move.timingFunction = Curve.easeOut
        layer.add(move, forKey: "motion.reveal.transform")
    }

    /// 轻量弹性确认（复制成功、置顶切换、方向翻转等）：不改 model layer，瞬间响应。
    static func animatePop(
        layer: CALayer?,
        bounds: CGRect,
        fromScale: CGFloat = 0.90,
        spring: SpringSpec = .tactile
    ) {
        guard let layer, !reduceMotion, bounds.width > 0, bounds.height > 0 else { return }
        let start = centeredTransform(bounds: bounds, scale: fromScale)
        let anim = spring.makeAnimation(keyPath: "transform")
        anim.fromValue = NSValue(caTransform3D: start)
        anim.toValue = NSValue(caTransform3D: CATransform3DIdentity)
        layer.add(anim, forKey: "motion.pop")
    }

    /// 文本或小状态变化时的极短交叉淡换。
    static func crossfade(layer: CALayer?, duration: TimeInterval = 0.12) {
        guard let layer else { return }
        let transition = CATransition()
        transition.type = .fade
        transition.duration = reduceMotion ? Duration.reducedFade : duration
        transition.timingFunction = Curve.easeOut
        layer.add(transition, forKey: "motion.crossfade")
    }

    /// 平滑过渡图层背景色。
    static func setBackgroundColor(
        on layer: CALayer?,
        to color: CGColor,
        animated: Bool = true,
        duration: TimeInterval = Duration.hover
    ) {
        guard let layer else { return }
        let current = layer.presentation()?.backgroundColor ?? layer.backgroundColor
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        layer.backgroundColor = color
        CATransaction.commit()
        guard animated, let current, current != color else { return }
        let anim = CABasicAnimation(keyPath: "backgroundColor")
        anim.fromValue = current
        anim.toValue = color
        anim.duration = reduceMotion ? Duration.reducedFade : duration
        anim.timingFunction = Curve.easeOut
        layer.add(anim, forKey: "motion.bgColor")
    }

    /// 平滑过渡图层边框色。
    static func setBorderColor(
        on layer: CALayer?,
        to color: CGColor,
        animated: Bool = true,
        duration: TimeInterval = Duration.hover
    ) {
        guard let layer else { return }
        let current = layer.presentation()?.borderColor ?? layer.borderColor
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        layer.borderColor = color
        CATransaction.commit()
        guard animated, let current, current != color else { return }
        let anim = CABasicAnimation(keyPath: "borderColor")
        anim.fromValue = current
        anim.toValue = color
        anim.duration = reduceMotion ? Duration.reducedFade : duration
        anim.timingFunction = Curve.easeOut
        layer.add(anim, forKey: "motion.borderColor")
    }
}

/// 静谧等待态呼吸圆点：进入 / 无缝呼吸循环 / 收尾隐藏；离窗或隐藏时自动暂停省电，减动效模式显示静息点。
@MainActor
final class PulseDotView: NSView {
    private let dotLayer = CALayer()
    private(set) var isAnimating = false

    var dotColor: NSColor = AppColors.secondaryText {
        didSet { updateDotColor() }
    }

    init(diameter: CGFloat = 6) {
        super.init(frame: NSRect(x: 0, y: 0, width: diameter, height: diameter))
        wantsLayer = true
        translatesAutoresizingMaskIntoConstraints = false
        setContentHuggingPriority(.required, for: .horizontal)
        setContentHuggingPriority(.required, for: .vertical)
        widthAnchor.constraint(equalToConstant: diameter).isActive = true
        heightAnchor.constraint(equalToConstant: diameter).isActive = true
        isHidden = true

        dotLayer.frame = NSRect(x: 0, y: 0, width: diameter, height: diameter)
        dotLayer.cornerRadius = diameter / 2
        dotLayer.opacity = 0.75
        layer?.addSublayer(dotLayer)
        updateDotColor()
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    func setActive(_ active: Bool) {
        if active {
            isHidden = false
            if !isAnimating {
                isAnimating = true
                applyPulseIfVisible()
            }
        } else {
            isAnimating = false
            removePulseAnimations()
            isHidden = true
        }
    }

    /// 供窗口隐藏或后台时显式暂停循环动画，再次展示时自动恢复。
    func suspendAnimation() {
        removePulseAnimations()
    }

    func resumeAnimationIfActive() {
        applyPulseIfVisible()
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        if window == nil {
            removePulseAnimations()
        } else {
            applyPulseIfVisible()
        }
    }

    override func viewDidHide() {
        super.viewDidHide()
        removePulseAnimations()
    }

    override func viewDidUnhide() {
        super.viewDidUnhide()
        applyPulseIfVisible()
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        updateDotColor()
    }

    override func layout() {
        super.layout()
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        dotLayer.frame = bounds
        dotLayer.cornerRadius = min(bounds.width, bounds.height) / 2
        CATransaction.commit()
    }

    private func updateDotColor() {
        effectiveAppearance.performAsCurrentDrawingAppearance {
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            dotLayer.backgroundColor = dotColor.cgColor
            CATransaction.commit()
        }
    }

    private func applyPulseIfVisible() {
        guard isAnimating, !isHidden, window != nil else { return }
        removePulseAnimations()
        if Motion.reduceMotion {
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            dotLayer.opacity = 0.7
            dotLayer.transform = CATransform3DIdentity
            CATransaction.commit()
            return
        }

        let opacity = CABasicAnimation(keyPath: "opacity")
        opacity.fromValue = Float(0.28)
        opacity.toValue = Float(0.95)
        opacity.duration = Motion.Duration.pulseHalf
        opacity.autoreverses = true
        opacity.repeatCount = .infinity
        opacity.timingFunction = Motion.Curve.easeInOut

        let scale = CABasicAnimation(keyPath: "transform.scale")
        scale.fromValue = CGFloat(0.84)
        scale.toValue = CGFloat(1.06)
        scale.duration = Motion.Duration.pulseHalf
        scale.autoreverses = true
        scale.repeatCount = .infinity
        scale.timingFunction = Motion.Curve.easeInOut

        dotLayer.add(opacity, forKey: "motion.pulse.opacity")
        dotLayer.add(scale, forKey: "motion.pulse.scale")
    }

    private func removePulseAnimations() {
        dotLayer.removeAnimation(forKey: "motion.pulse.opacity")
        dotLayer.removeAnimation(forKey: "motion.pulse.scale")
    }
}
