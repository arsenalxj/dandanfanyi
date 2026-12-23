import AppKit
import ApplicationServices
import XCTest
@testable import Dandan

final class MotionTests: XCTestCase, @unchecked Sendable {
    @MainActor
    func testPanelCloseCanBeInterruptedByReopenWithoutLateOrderOut() async throws {
        _ = NSApplication.shared
        Motion.overrideReduceMotion = false
        defer { Motion.overrideReduceMotion = nil }

        let suite = "Dandan.Motion.Panel.\(UUID())"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }

        let content = NSViewController()
        content.view = NSView(frame: NSRect(x: 0, y: 0, width: 420, height: 280))
        let controller = FloatingPanelController(contentViewController: content, preferences: AppPreferences(defaults: defaults))
        defer { controller.close(animated: false) }

        controller.show(placement: .centerTop, height: 280, keepPositionIfPinned: false)
        XCTAssertTrue(controller.isVisible)

        // 发起动画关闭，逻辑可见态立刻变 false
        controller.close(animated: true)
        XCTAssertFalse(controller.isVisible)

        // 关闭动画尚未结束时立即重新唤起，必须打断退场且不被旧回调关闭
        controller.show(placement: .centerTop, height: 280, keepPositionIfPinned: false)
        XCTAssertTrue(controller.isVisible)
        XCTAssertFalse(controller.panel.ignoresMouseEvents)

        try? await Task.sleep(for: .milliseconds(220))
        XCTAssertTrue(controller.isVisible)
        XCTAssertTrue(controller.panel.isVisible)
        XCTAssertEqual(controller.panel.alphaValue, 1, accuracy: 0.01)

        // 完整动画关闭后物理窗口最终收起并复原透明度和交互态
        controller.close(animated: true)
        XCTAssertFalse(controller.isVisible)
        try? await Task.sleep(for: .milliseconds(220))
        XCTAssertFalse(controller.panel.isVisible)
        XCTAssertFalse(controller.panel.ignoresMouseEvents)
        XCTAssertEqual(controller.panel.alphaValue, 1, accuracy: 0.01)
    }

    @MainActor
    func testOrbAnimatedHideCanBeInterruptedByNewShow() async throws {
        _ = NSApplication.shared
        Motion.overrideReduceMotion = false
        defer { Motion.overrideReduceMotion = nil }

        let suite = "Dandan.Motion.Orb.\(UUID())"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }

        let orb = SelectionFloatingIconController(preferences: AppPreferences(defaults: defaults))
        defer { orb.stopMonitoring() }

        let element = AXUIElementCreateApplication(getpid())
        let context = SelectionCaptureService.SourceContext(
            pid: getpid(), focusedElement: element, element: element,
            selectionOwner: element, window: nil, ranges: nil, markerRange: nil, selection: .text("hello")
        )

        orb.show(near: NSPoint(x: 200, y: 200), context: context)
        XCTAssertTrue(orb.isVisible)

        orb.hide(animated: true)
        XCTAssertFalse(orb.isVisible)

        orb.show(near: NSPoint(x: 220, y: 220), context: context)
        XCTAssertTrue(orb.isVisible)

        try? await Task.sleep(for: .milliseconds(200))
        XCTAssertTrue(orb.isVisible)
    }

    @MainActor
    func testPulseDotRespectsReduceMotionAndSuspendsWhenHidden() {
        _ = NSApplication.shared
        defer { Motion.overrideReduceMotion = nil }

        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 100, height: 100), styleMask: [.titled], backing: .buffered, defer: false)
        defer { window.orderOut(nil) }
        let dot = PulseDotView(diameter: 6)
        window.contentView?.addSubview(dot)
        window.orderBack(nil)

        Motion.overrideReduceMotion = false
        dot.setActive(true)
        XCTAssertFalse(dot.isHidden)
        XCTAssertTrue(dot.isAnimating)
        let sublayer = dot.layer?.sublayers?.first
        XCTAssertNotNil(sublayer?.animation(forKey: "motion.pulse.opacity"))

        dot.suspendAnimation()
        XCTAssertNil(sublayer?.animation(forKey: "motion.pulse.opacity"))

        Motion.overrideReduceMotion = true
        dot.resumeAnimationIfActive()
        XCTAssertNil(sublayer?.animation(forKey: "motion.pulse.opacity"))

        dot.setActive(false)
        XCTAssertTrue(dot.isHidden)
        XCTAssertFalse(dot.isAnimating)
    }

    @MainActor
    func testMonochromeTabBarMovesThumbAcrossTabsWithoutLosingSelection() {
        _ = NSApplication.shared
        Motion.overrideReduceMotion = false
        defer { Motion.overrideReduceMotion = nil }

        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 380, height: 60), styleMask: [.titled], backing: .buffered, defer: false)
        defer { window.orderOut(nil) }
        let bar = MonochromeTabBar(labels: ["触发", "常规", "服务"])
        window.contentView?.addSubview(bar)
        NSLayoutConstraint.activate([
            bar.leadingAnchor.constraint(equalTo: window.contentView!.leadingAnchor, constant: 10),
            bar.trailingAnchor.constraint(equalTo: window.contentView!.trailingAnchor, constant: -10),
            bar.centerYAnchor.constraint(equalTo: window.contentView!.centerYAnchor)
        ])
        window.contentView?.layoutSubtreeIfNeeded()
        window.orderBack(nil)

        let thumb = bar.subviews.first
        let initialX = thumb?.frame.minX ?? -1
        XCTAssertGreaterThan(thumb?.frame.width ?? 0, 50)

        bar.select(2, animated: true)
        XCTAssertEqual(bar.selectedIndex, 2)
        XCTAssertGreaterThan(thumb?.frame.minX ?? 0, initialX + 100)
        // 触发同尺寸重排不应清空正在进行的滑块动画
        bar.layoutSubtreeIfNeeded()
        XCTAssertNotNil(thumb?.layer?.animation(forKey: "motion.thumb.pos"))
    }
}
