import Foundation
import Carbon

enum HotKeyUpdateResult: Equatable {
    case success
    case duplicate(HotKeyAction)
    case systemConflict(OSStatus)
    case invalid
}

@MainActor
final class HotKeyManager {
    nonisolated private static let signature: OSType = 0x44414E44
    static let legacyDefaultsKey = "globalHotKeyShortcut"
    static let defaultsKey = "dandanHotKeyShortcuts"
    private static var nextIdentifier: UInt32 = 0

    private struct Registration {
        let identifier: UInt32
        let ref: EventHotKeyRef
    }

    private let defaults: UserDefaults
    private let onTrigger: @MainActor (HotKeyAction) -> Void
    private var shortcuts: [HotKeyAction: HotKeyShortcut] = [:]
    private var registrations: [HotKeyAction: Registration] = [:]
    private var statuses: [HotKeyAction: OSStatus] = [:]
    private var duplicateConflicts: [HotKeyAction: HotKeyAction] = [:]
    private var eventHandlerRef: EventHandlerRef?

    convenience init(onTrigger: @escaping @MainActor (HotKeyAction) -> Void) {
        self.init(defaults: .standard, onTrigger: onTrigger)
    }

    init(defaults: UserDefaults, onTrigger: @escaping @MainActor (HotKeyAction) -> Void) {
        self.defaults = defaults
        self.onTrigger = onTrigger
        loadShortcuts()
    }

    func shortcut(for action: HotKeyAction) -> HotKeyShortcut {
        shortcuts[action] ?? action.defaultShortcut
    }

    func isRegistered(_ action: HotKeyAction) -> Bool {
        registrations[action] != nil
    }

    func registrationStatus(for action: HotKeyAction) -> OSStatus? {
        statuses[action]
    }

    func conflictDescription(for action: HotKeyAction) -> String? {
        if let owner = duplicateConflicts[action] {
            return "与「\(owner.title)」重复"
        }
        if let status = statuses[action], status != noErr {
            return Self.failureDescription(status)
        }
        return nil
    }

    var hasConflict: Bool {
        HotKeyAction.allCases.contains { conflictDescription(for: $0) != nil }
    }

    var toggleDisplayName: String {
        shortcut(for: .toggleInput).displayName
    }

    static func failureDescription(_ status: OSStatus) -> String {
        if status == OSStatus(eventHotKeyExistsErr) {
            return "已被占用"
        }
        return "注册失败（\(status)）"
    }

    func registerAll() {
        // 先注册唤起键，保证老用户已有自定义唤起键优先保留；若与新增入口重复，仅标记冲突的新增入口。
        for action in HotKeyAction.allCases {
            register(action)
        }
    }

    @discardableResult
    func register(_ action: HotKeyAction) -> OSStatus {
        guard registrations[action] == nil else { return noErr }
        let target = shortcut(for: action)
        if let owner = HotKeyAction.allCases.first(where: {
            $0 != action && registrations[$0] != nil && shortcut(for: $0) == target
        }) {
            duplicateConflicts[action] = owner
            statuses[action] = OSStatus(eventHotKeyExistsErr)
            return OSStatus(eventHotKeyExistsErr)
        }
        duplicateConflicts[action] = nil
        let (status, reg) = install(target)
        statuses[action] = status
        if status == noErr, let reg {
            registrations[action] = reg
        }
        return status
    }

    @discardableResult
    func update(_ action: HotKeyAction, to shortcut: HotKeyShortcut) -> HotKeyUpdateResult {
        guard shortcut.isValid else { return .invalid }
        if self.shortcut(for: action) == shortcut, isRegistered(action), duplicateConflicts[action] == nil {
            return .success
        }
        if let owner = existingOwner(of: shortcut, excluding: action) {
            return .duplicate(owner)
        }
        let (status, newReg) = install(shortcut)
        guard status == noErr, let newReg else {
            return .systemConflict(status)
        }
        if let old = registrations[action] {
            UnregisterEventHotKey(old.ref)
        }
        registrations[action] = newReg
        shortcuts[action] = shortcut
        statuses[action] = noErr
        duplicateConflicts[action] = nil
        // 迁移时因占用而禁用的入口，在原所有者换键后才有机会注册。
        for other in HotKeyAction.allCases where duplicateConflicts[other] == action {
            register(other)
        }
        persistShortcuts()
        return .success
    }

    func restoreDefaults() -> HotKeyUpdateResult {
        replaceAll(with: Dictionary(uniqueKeysWithValues: HotKeyAction.allCases.map { ($0, $0.defaultShortcut) }))
    }

    /// Carbon 按注册 ID 路由。即使两个动作互换组合，也只需交换 ID 的归属，无需释放再抢回。
    func replaceAll(with targets: [HotKeyAction: HotKeyShortcut]) -> HotKeyUpdateResult {
        guard targets.count == HotKeyAction.allCases.count, targets.values.allSatisfy(\.isValid) else { return .invalid }
        var next: [HotKeyAction: Registration] = [:]
        var staged: [Registration] = []
        for action in HotKeyAction.allCases {
            guard let target = targets[action] else { return .invalid }
            if let owner = next.keys.first(where: { targets[$0] == target }) {
                for reg in staged { UnregisterEventHotKey(reg.ref) }
                cleanupHandlerIfIdle()
                return .duplicate(owner)
            }
            if let held = registrations.first(where: { shortcut(for: $0.key) == target }) {
                next[action] = held.value
                continue
            }
            let (status, registration) = install(target)
            guard status == noErr, let registration else {
                for reg in staged { UnregisterEventHotKey(reg.ref) }
                cleanupHandlerIfIdle()
                return .systemConflict(status)
            }
            staged.append(registration)
            next[action] = registration
        }
        let previous = registrations
        registrations = next
        shortcuts = targets
        duplicateConflicts.removeAll()
        for action in HotKeyAction.allCases { statuses[action] = noErr }
        for reg in previous.values where !next.values.contains(where: { $0.identifier == reg.identifier }) {
            UnregisterEventHotKey(reg.ref)
        }
        persistShortcuts()
        return .success
    }

    func unregisterAll() {
        for (_, reg) in registrations {
            UnregisterEventHotKey(reg.ref)
        }
        registrations.removeAll()
        statuses.removeAll()
        duplicateConflicts.removeAll()
        if let eventHandlerRef {
            RemoveEventHandler(eventHandlerRef)
            self.eventHandlerRef = nil
        }
    }

    private func existingOwner(of candidate: HotKeyShortcut, excluding action: HotKeyAction) -> HotKeyAction? {
        for other in HotKeyAction.allCases where other != action {
            if shortcut(for: other) == candidate, duplicateConflicts[other] == nil {
                return other
            }
        }
        return nil
    }

    private func loadShortcuts() {
        for action in HotKeyAction.allCases {
            shortcuts[action] = action.defaultShortcut
        }
        if let data = defaults.data(forKey: Self.defaultsKey),
           let saved = try? JSONDecoder().decode([String: HotKeyShortcut].self, from: data) {
            for action in HotKeyAction.allCases {
                if let custom = saved[action.rawValue], custom.isValid {
                    shortcuts[action] = custom
                }
            }
            return
        }
        // 兼容迁移旧版单热键 globalHotKeyShortcut -> toggleInput。
        if let legacyData = defaults.data(forKey: Self.legacyDefaultsKey),
           let legacy = try? JSONDecoder().decode(HotKeyShortcut.self, from: legacyData),
           legacy.isValid {
            shortcuts[.toggleInput] = legacy
        }
    }

    private func persistShortcuts() {
        var encoded: [String: HotKeyShortcut] = [:]
        for action in HotKeyAction.allCases {
            encoded[action.rawValue] = shortcut(for: action)
        }
        if let data = try? JSONEncoder().encode(encoded) {
            defaults.set(data, forKey: Self.defaultsKey)
        }
    }

    private func installHandler() -> OSStatus {
        guard eventHandlerRef == nil else { return noErr }
        var eventType = EventTypeSpec(
            eventClass: OSType(kEventClassKeyboard),
            eventKind: UInt32(kEventHotKeyPressed)
        )
        return InstallEventHandler(
            GetApplicationEventTarget(),
            { callRef, event, userData in HotKeyManager.handleEvent(callRef, event, userData) },
            1,
            &eventType,
            Unmanaged.passUnretained(self).toOpaque(),
            &eventHandlerRef
        )
    }

    private func install(_ shortcut: HotKeyShortcut) -> (OSStatus, Registration?) {
        guard shortcut.isValid else { return (OSStatus(paramErr), nil) }
        let handlerStatus = installHandler()
        guard handlerStatus == noErr else { return (handlerStatus, nil) }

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
        guard status == noErr, let newRef else {
            cleanupHandlerIfIdle()
            return (status, nil)
        }
        return (noErr, Registration(identifier: identifier, ref: newRef))
    }

    private func cleanupHandlerIfIdle() {
        if registrations.isEmpty, let eventHandlerRef {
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
        guard hotKeyID.signature == signature else { return OSStatus(eventNotHandledErr) }

        let manager = Unmanaged<HotKeyManager>.fromOpaque(userData).takeUnretainedValue()
        return MainActor.assumeIsolated {
            guard let match = manager.registrations.first(where: { $0.value.identifier == hotKeyID.id })?.key else {
                return OSStatus(eventNotHandledErr)
            }
            manager.onTrigger(match)
            return noErr
        }
    }
}
