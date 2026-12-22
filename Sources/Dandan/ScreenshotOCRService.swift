import Darwin
import Foundation
import Vision

enum ScreenshotOutcome: Sendable {
    case text(String), empty, failed, cancelled
}

@MainActor
final class ScreenshotOCRService {
    private let files = ScreenshotFiles(temporaryDirectory: FileManager.default.temporaryDirectory)
    private var current: Task<ScreenshotOutcome, Never>?

    func cleanUpAbandonedCaptures() {
        files.cleanUpAbandonedCaptures()
    }

    func capture(onCaptured: @escaping @MainActor () -> Void) async -> ScreenshotOutcome {
        guard !Task.isCancelled else { return .cancelled }
        current?.cancel()
        let operation = Task { [files] () -> ScreenshotOutcome in
            guard !Task.isCancelled else { return .cancelled }
            guard let image = files.newImageURL() else { return .failed }
            defer { unlink(image.path) }
            let process = Process()
            process.executableURL = URL(fileURLWithPath: "/usr/sbin/screencapture")
            process.arguments = ["-i", "-x", image.path]
            let errors = Pipe()
            process.standardError = errors
            process.standardOutput = FileHandle.nullDevice
            guard await Self.run(process), !Task.isCancelled else {
                return Task.isCancelled ? .cancelled : .failed
            }
            guard FileManager.default.fileExists(atPath: image.path) else {
                // Esc 可能以状态 1 退出；系统报告错误时不能当作用户取消。
                return process.terminationReason == .exit && (0...1).contains(process.terminationStatus)
                    && errors.fileHandleForReading.availableData.isEmpty ? .cancelled : .failed
            }
            guard process.terminationStatus == 0 else { return .failed }
            onCaptured()
            return await Self.recognize(image)
        }
        current = operation
        let outcome = await withTaskCancellationHandler {
            await operation.value
        } onCancel: {
            operation.cancel()
        }
        guard current == operation else { return .cancelled }
        current = nil
        return Task.isCancelled ? .cancelled : outcome
    }

    private static func run(_ process: Process) async -> Bool {
        await withTaskCancellationHandler {
            await withCheckedContinuation { continuation in
                process.terminationHandler = { _ in continuation.resume(returning: true) }
                do {
                    try process.run()
                } catch {
                    process.terminationHandler = nil
                    continuation.resume(returning: false)
                }
            }
        } onCancel: {
            // 启动与终止都在主线程串行；等子进程退出后再删除文件。
            Task { @MainActor in
                if process.isRunning { process.terminate() }
            }
        }
    }

    nonisolated static func recognize(_ image: URL) async -> ScreenshotOutcome {
        guard !Task.isCancelled else { return .cancelled }
        let request = VNRecognizeTextRequest()
        request.recognitionLevel = .accurate
        request.recognitionLanguages = ["en-US", "zh-Hans", "zh-Hant"]
        request.usesLanguageCorrection = true
        request.automaticallyDetectsLanguage = true
        let canceller = SendableBox(request)
        return await withTaskCancellationHandler {
            do {
                try VNImageRequestHandler(url: image, options: [:]).perform([canceller.value])
                guard !Task.isCancelled else { return .cancelled }
                let fragments = (canceller.value.results ?? []).compactMap { observation -> TextNormalizer.Fragment? in
                    guard let text = observation.topCandidates(1).first?.string,
                          text.contains(where: { !$0.isWhitespace }) else { return nil }
                    return .init(text: text, boundingBox: observation.boundingBox)
                }
                let text = TextNormalizer.mergeFragments(fragments)
                return text.isEmpty ? .empty : .text(text)
            } catch {
                return Task.isCancelled ? .cancelled : .failed
            }
        } onCancel: {
            canceller.value.cancel()
        }
    }
}

private final class SendableBox<T>: @unchecked Sendable {
    let value: T
    init(_ value: T) { self.value = value }
}

struct ScreenshotFiles {
    let directory: URL

    init(temporaryDirectory: URL) {
        directory = temporaryDirectory.appendingPathComponent("local.dandan.translator.captures", isDirectory: true)
    }

    func newImageURL() -> URL? {
        guard mkdir(directory.path, 0o700) == 0 || (errno == EEXIST && isPrivateDirectory) else { return nil }
        return directory.appendingPathComponent("\(getpid()).\(UUID().uuidString).png")
    }

    func cleanUpAbandonedCaptures() {
        guard isPrivateDirectory,
              let names = try? FileManager.default.contentsOfDirectory(atPath: directory.path) else { return }
        for name in names {
            let parts = name.split(separator: ".", omittingEmptySubsequences: false)
            guard parts.count == 3, parts[2] == "png", UUID(uuidString: String(parts[1])) != nil,
                  let pid = pid_t(parts[0]), pid > 0, kill(pid, 0) == -1, errno == ESRCH else { continue }
            // 只删除符合本应用命名规则的文件，不递归，也不清理其他运行实例的截图。
            unlink(directory.appendingPathComponent(name).path)
        }
    }

    private var isPrivateDirectory: Bool {
        var info = stat()
        return lstat(directory.path, &info) == 0 && info.st_uid == geteuid()
            && (info.st_mode & S_IFMT) == S_IFDIR && info.st_mode & 0o077 == 0
    }
}
