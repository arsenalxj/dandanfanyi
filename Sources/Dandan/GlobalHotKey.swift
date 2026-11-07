import Foundation
import Carbon

@MainActor
final class GlobalHotKey {
    nonisolated private static let signature: OSType = 0x44414E44
    static let defaultsKey = "globalHotKeyShortcut"
    private static var nextIdentifier: UInt32 = 0

    private let onPressed: @MainActor () -> Void
    private let defaults: UserDefaults
    private(set) var shortcut: HotKeyShortcut
    private(set) var registrationStatus: OSStatus?
    private var activeIdentifier: UInt32?
    private var hotKeyRef: EventHotKeyRef?
    private var eventHandlerRef: EventHandlerRef?

    convenience init(onPressed: @escaping @MainActor () -> Void) {
        self.init(defaults: .standard, onPressed: onPressed)
    }

    init(defaults: UserDefaults, onPressed: @escaping @MainActor () -> Void) {
        self.defaults = defaults
        self.onPressed = onPressed
        if let data = defaults.data(forKey: Self.defaultsKey),
           let saved = try? JSONDecoder().decode(HotKeyShortcut.self, from: data), saved.isValid {
            shortcut = saved
        } else {
            shortcut = .defaultShortcut
        }
    }

    var isRegistered: Bool { hotKeyRef != nil }

    var statusDescription: String {
        if isRegistered { return "快捷键 \(shortcut.displayName) 已启用" }
        if let registrationStatus, registrationStatus != noErr {
            return "快捷键 \(shortcut.displayName)：\(Self.failureDescription(registrationStatus))；请使用菜单栏图标。"
        }
        return "快捷键尚未启用"
    }

    static func failureDescription(_ status: OSStatus) -> String {
        if status == OSStatus(eventHotKeyExistsErr) {
            return "该快捷键已被占用，请选择其他组合"
        }
        return "快捷键注册失败（错误码 \(status)）"
    }

    @discardableResult
    func register() -> OSStatus {
        guard !isRegistered else { return noErr }
        let status = install(shortcut)
        registrationStatus = status
        return status
    }

    @discardableResult
    func update(_ shortcut: HotKeyShortcut) -> OSStatus {
        if shortcut == self.shortcut, isRegistered { return noErr }
        guard shortcut.isValid,
              let data = try? JSONEncoder().encode(shortcut) else { return OSStatus(paramErr) }
        let status = install(shortcut)
        guard status == noErr else { return status }
        self.shortcut = shortcut
        registrationStatus = noErr
        defaults.set(data, forKey: Self.defaultsKey)
        return noErr
    }

    private func installHandler() -> OSStatus {
        guard eventHandlerRef == nil else { return noErr }
        var eventType = EventTypeSpec(
            eventClass: OSType(kEventClassKeyboard),
            eventKind: UInt32(kEventHotKeyPressed)
        )
        return InstallEventHandler(
            GetApplicationEventTarget(),
            { callRef, event, userData in GlobalHotKey.handleEvent(callRef, event, userData) },
            1,
            &eventType,
            Unmanaged.passUnretained(self).toOpaque(),
            &eventHandlerRef
        )
    }

    private func install(_ shortcut: HotKeyShortcut) -> OSStatus {
        guard shortcut.isValid else { return OSStatus(paramErr) }
        let handlerStatus = installHandler()
        guard handlerStatus == noErr else { return handlerStatus }

        Self.nextIdentifier &+= 1
        let identifier = Self.nextIdentifier
        var newRef: EventHotKeyRef?
        let status = RegisterEventHotKey(
            shortcut.keyCode,
            shortcut.modifiers,
            EventHotKeyID(signature: Self.signature, id: identifier),
            GetApplicationEventTarget(),
            UInt32(kEventHotKeyExclusive),
            &newRef
        )
        guard status == noErr else {
            if !isRegistered, let eventHandlerRef {
                RemoveEventHandler(eventHandlerRef)
                self.eventHandlerRef = nil
            }
            return status
        }

        let previousRef = hotKeyRef
        hotKeyRef = newRef
        activeIdentifier = identifier
        if let previousRef { UnregisterEventHotKey(previousRef) }
        return noErr
    }

    func unregister() {
        activeIdentifier = nil
        registrationStatus = nil
        if let hotKeyRef {
            UnregisterEventHotKey(hotKeyRef)
            self.hotKeyRef = nil
        }
        if let eventHandlerRef {
            RemoveEventHandler(eventHandlerRef)
            self.eventHandlerRef = nil
        }
    }

    nonisolated private static func handleEvent(
        _: EventHandlerCallRef?,
        _ event: EventRef?,
        _ userData: UnsafeMutableRawPointer?
    ) -> OSStatus {
        guard let event, let userData else { return OSStatus(eventNotHandledErr) }

        var hotKeyID = EventHotKeyID()
        let status = GetEventParameter(
            event,
            EventParamName(kEventParamDirectObject),
            EventParamType(typeEventHotKeyID),
            nil,
            MemoryLayout<EventHotKeyID>.size,
            nil,
            &hotKeyID
        )
        guard status == noErr else { return status }
        guard hotKeyID.signature == signature else {
            return OSStatus(eventNotHandledErr)
        }

        let hotKey = Unmanaged<GlobalHotKey>.fromOpaque(userData).takeUnretainedValue()
        // Carbon 的 application target 由主线程事件循环同步分发；注册与注销也仅在主 actor。
        return MainActor.assumeIsolated {
            guard hotKey.isRegistered, hotKey.activeIdentifier == hotKeyID.id else {
                return OSStatus(eventNotHandledErr)
            }
            hotKey.onPressed()
            return noErr
        }
    }
}
