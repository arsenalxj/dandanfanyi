import Foundation

enum TextNormalizer {
    struct Fragment {
        let text: String
        let boundingBox: CGRect
    }

    static func mergeLines(_ text: String) -> String {
        var result = ""
        var breaks = 0
        for line in text.split(omittingEmptySubsequences: false, whereSeparator: \.isNewline) {
            let words = line.split { $0 == " " || $0 == "\t" || $0 == "　" }
            if let first = words.first {
                if !result.isEmpty {
                    if breaks > 1 {
                        result.append(String(repeating: "\n", count: breaks))
                    } else if let last = result.last, ".?!。？！:：".contains(last) {
                        result.append("\n")
                    } else if result.last == "-", result.dropLast().last?.isEnglishLetter == true,
                              first.first?.isEnglishLetter == true {
                        result.removeLast()
                    } else {
                        separate(&result, from: first.first)
                    }
                }
                result.append(contentsOf: first)
                for word in words.dropFirst() {
                    result.append(" ")
                    result.append(contentsOf: word)
                }
                breaks = 0
            }
            breaks += 1
        }
        return result
    }

    static func mergeFragments(_ fragments: [Fragment]) -> String {
        // Vision 的原点在左下。先按行中心分组，再按横坐标处理同一行的多个识别框。
        let sorted = fragments.sorted { $0.boundingBox.midY > $1.boundingBox.midY }
        var lines = ""
        var previous: CGRect?
        var remaining = sorted[...]
        while let top = remaining.first?.boundingBox {
            let row = remaining.prefix { fragment in
                let box = fragment.boundingBox
                return top.midY - box.midY <= max(top.height, box.height) * 0.5
            }
            let bounds = row.reduce(top) { $0.union($1.boundingBox) }
            if let previous {
                let gap = previous.minY - bounds.maxY
                lines.append(gap >= max(previous.height, bounds.height) ? "\n\n" : "\n")
            }
            for (index, fragment) in row.sorted(by: { $0.boundingBox.minX < $1.boundingBox.minX }).enumerated() {
                if index > 0 { separate(&lines, from: fragment.text.first) }
                lines.append(fragment.text)
            }
            previous = bounds
            remaining = remaining.dropFirst(row.count)
        }
        return mergeLines(lines)
    }

    private static func separate(_ text: inout String, from next: Character?) {
        guard let last = text.last, let next, !last.isChinese,
              !"，、；：（《「『".contains(last), !".,?!:;，。？！、；：）》」』".contains(next) else { return }
        text.append(" ")
    }
}

private extension Character {
    var isEnglishLetter: Bool { isASCII && isLetter }
    var isChinese: Bool {
        guard let value = unicodeScalars.first?.value else { return false }
        return (0x3400...0x9FFF).contains(value) || (0x20000...0x323AF).contains(value)
    }
}
