import AppKit
import Foundation

/// What the editor needs to know about a PDF font: code widths and the code <-> text mapping.
final class FontInfo {
    let baseName: String
    let isComposite: Bool
    /// Codes that can be safely written with this font (subset fonts lack most glyphs).
    private(set) var encode: [String: Int] = [:]
    private var widths: [Int: Double] = [:]
    private var defaultWidth = 0.0
    private var text: [Int: String] = [:]
    private var explicit = Set<Int>()
    private let isSubset: Bool
    private let isEmbedded: Bool
    private let scale: Double

    init(_ d: [String: PDFObj], file: PDFFile) {
        let subtype = file.resolve(d["Subtype"]).nameValue ?? ""
        isComposite = subtype == "Type0"
        let descendant = file.resolve(file.resolve(d["DescendantFonts"]).arrayValue?.first).dictValue
        let desc = file.resolve((descendant ?? d)["FontDescriptor"]).dictValue ?? [:]
        var name = file.resolve(d["BaseFont"]).nameValue ?? "Helvetica"
        let parts = name.split(separator: "+", maxSplits: 1)
        isSubset = (parts.count == 2 && parts[0].count == 6) || subtype == "Type3"
        if parts.count == 2, parts[0].count == 6 { name = String(parts[1]) }
        baseName = name
        isEmbedded = subtype == "Type3" || ["FontFile", "FontFile2", "FontFile3"].contains { desc[$0] != nil }
        if subtype == "Type3", let m = file.resolve(d["FontMatrix"]).arrayValue?.compactMap({ file.resolve($0).number }), m.count == 6 { scale = m[0] } else { scale = 0.001 }

        if isComposite {
            defaultWidth = file.resolve(descendant?["DW"]).number ?? 1000
            let w = file.resolve(descendant?["W"]).arrayValue ?? []
            var i = 0
            while i + 1 < w.count {
                guard let a = file.resolve(w[i]).intValue else { break }
                let second = file.resolve(w[i + 1])
                if let list = second.arrayValue {
                    for (k, x) in list.enumerated() { widths[a + k] = file.resolve(x).number }
                    i += 2
                } else if let b = second.intValue, i + 2 < w.count, let v = file.resolve(w[i + 2]).number {
                    if b >= a, b - a < 65536 { for c in a...b { widths[c] = v } }
                    i += 3
                } else { break }
            }
        } else {
            let enc = file.resolve(d["Encoding"])
            let flags = file.resolve(desc["Flags"]).intValue ?? 0
            let baseEnc = enc.nameValue ?? file.resolve(enc.dictValue?["BaseEncoding"]).nameValue
            let standard = baseEnc == nil && subtype != "TrueType" && flags & 4 == 0 && isEmbedded
            for c in 32..<256 {
                let b = UInt8(c)
                var s: String?
                if baseEnc == "MacRomanEncoding" { s = String(bytes: [b], encoding: .macOSRoman) }
                else if standard, c >= 128 { s = nil }
                else { s = String(bytes: [b], encoding: .windowsCP1252) }
                if c == 127 { s = nil }
                text[c] = s
            }
            var code = 0
            for x in file.resolve(enc.dictValue?["Differences"]).arrayValue ?? [] {
                let x = file.resolve(x)
                if let n = x.intValue { code = n }
                else if let g = x.nameValue { text[code] = GlyphNames.text(g); explicit.insert(code); code += 1 }
            }
            defaultWidth = file.resolve(desc["MissingWidth"]).number ?? 0
            let first = file.resolve(d["FirstChar"]).intValue ?? 0
            if let ws = file.resolve(d["Widths"]).arrayValue {
                for (k, x) in ws.enumerated() { widths[first + k] = file.resolve(x).number }
            } else {
                // The 14 standard fonts may leave the widths out.
                let font = FontMatcher.font(named: baseName, size: 1000)
                for (c, s) in text {
                    guard let u = s.utf16.first else { continue }
                    var ch = u, g = CGGlyph()
                    if CTFontGetGlyphsForCharacters(font, &ch, &g, 1) {
                        widths[c] = CTFontGetAdvancesForGlyphs(font, .horizontal, &g, nil, 1)
                    }
                }
            }
        }

        var mapped = Set<Int>()
        if let cmap = file.decoded(d["ToUnicode"] ?? .null) {
            let m = Self.parseCMap(cmap)
            for (c, s) in m where !s.isEmpty && s != "\0" { text[c] = s }
            // A map covering nearly everything says nothing about which glyphs exist.
            if m.count < 5000 { mapped = Set(m.keys) }
        }
        let usable: Set<Int>
        if isComposite { usable = mapped }
        else if !isSubset || !isEmbedded { usable = Set(text.keys) }
        else { usable = mapped }
        for c in usable.sorted(by: >) { if let s = text[c], isComposite || widths[c] ?? 0 > 0 { encode[s] = c } }
    }

    /// A code seen on the page certainly has a glyph.
    func markUsed(_ code: Int) { if let s = text[code], encode[s] == nil { encode[s] = code } }

    /// Advance in text space for a size of 1.
    func width(_ code: Int) -> Double { (widths[code] ?? defaultWidth) * scale }
    func string(_ code: Int) -> String { text[code] ?? "\u{FFFD}" }

    func codes(_ s: Bytes) -> [Int] {
        guard isComposite else { return s.map(Int.init) }
        return stride(from: 0, to: s.count - 1, by: 2).map { Int(s[$0]) << 8 | Int(s[$0 + 1]) }
    }
    func bytes(_ code: Int) -> Bytes { isComposite ? [UInt8(code >> 8 & 255), UInt8(code & 255)] : [UInt8(code & 255)] }

    static func parseCMap(_ data: Bytes) -> [Int: String] {
        var l = Lexer(data), stack: [PDFObj] = [], out: [Int: String] = [:]
        func code(_ b: Bytes) -> Int { b.prefix(4).reduce(0) { $0 << 8 | Int($1) } }
        func text(_ b: Bytes) -> String {
            if b.count == 1 { return latin1(b) }
            return String(decoding: stride(from: 0, to: b.count - 1, by: 2).map { UInt16(b[$0]) << 8 | UInt16(b[$0 + 1]) }, as: UTF16.self)
        }
        while let t = l.next() {
            guard case .keyword(let k) = t else { stack.append(t); continue }
            if k == "endbfchar" {
                for i in stride(from: 0, to: stack.count - 1, by: 2) {
                    if let a = stack[i].stringValue, let b = stack[i + 1].stringValue { out[code(a)] = text(b) }
                }
            } else if k == "endbfrange" {
                for i in stride(from: 0, to: stack.count - 2, by: 3) {
                    guard let a = stack[i].stringValue, let b = stack[i + 1].stringValue else { continue }
                    let lo = code(a), hi = code(b)
                    guard hi >= lo, hi - lo < 65536 else { continue }
                    if let arr = stack[i + 2].arrayValue {
                        for (n, x) in arr.enumerated() where lo + n <= hi { if let s = x.stringValue { out[lo + n] = text(s) } }
                    } else if var s = stack[i + 2].stringValue, !s.isEmpty {
                        for c in lo...hi {
                            out[c] = text(s)
                            var j = s.count - 1
                            while j >= 0 { s[j] &+= 1; if s[j] != 0 { break }; j -= 1 }
                        }
                    }
                }
            }
            stack = []
        }
        return out
    }
}

public enum FontMatcher {
    /// The closest installed font for a PDF font name.
    public static func font(named raw: String, size: CGFloat) -> NSFont {
        let std = ["ArialMT": "ArialMT", "TimesNewRoman": "TimesNewRomanPSMT", "TimesNewRoman,Bold": "TimesNewRomanPS-BoldMT",
                   "Arial,Bold": "Arial-BoldMT", "Arial": "ArialMT", "CourierNew": "CourierNewPSMT"]
        if let f = NSFont(name: std[raw] ?? raw, size: size) { return f }
        let n = raw.lowercased()
        var traits: NSFontTraitMask = []
        if n.contains("bold") || n.contains("black") || n.contains("heavy") || n.contains("semibold") || n.hasPrefix("cmbx") { traits.insert(.boldFontMask) }
        if n.contains("italic") || n.contains("oblique") || n.hasPrefix("cmti") { traits.insert(.italicFontMask) }
        // "OpenSans-Bold" -> "Open Sans"
        let stem = raw.split(whereSeparator: { "-,".contains($0) }).first.map(String.init) ?? raw
        var spaced = ""
        for c in stem { if c.isUppercase, let l = spaced.last, l.isLowercase { spaced.append(" ") }; spaced.append(c) }
        let manager = NSFontManager.shared
        for family in [stem, spaced] where manager.availableFontFamilies.contains(family) {
            if let f = manager.font(withFamily: family, traits: traits, weight: 5, size: size) { return f }
        }
        let family: String
        if n.contains("courier") || n.contains("mono") || n.contains("consol") || n.hasPrefix("cmtt") { family = "Courier New" }
        else if ["times", "serif", "roman", "georgia", "garamond", "cambria", "minion", "palatino", "book", "cmr", "cmbx", "cmti", "nimbusrom", "liberationserif"].contains(where: n.contains), !n.contains("sans") { family = "Times New Roman" }
        else if n.contains("calibri") || n.contains("carlito") { family = "Helvetica Neue" }
        else { family = "Helvetica" }
        return manager.font(withFamily: family, traits: traits, weight: 5, size: size) ?? .systemFont(ofSize: size)
    }
}

enum GlyphNames {
    static func text(_ name: String) -> String? {
        if let s = table[name] { return s }
        let stem = String(name.split(separator: ".", omittingEmptySubsequences: false).first ?? "")
        if stem != name, !stem.isEmpty { return text(stem) }
        if name.hasPrefix("uni"), name.count >= 7, let v = UInt32(name.dropFirst(3).prefix(4), radix: 16), let u = UnicodeScalar(v) { return String(u) }
        if name.hasPrefix("u"), let v = UInt32(name.dropFirst(1), radix: 16), v > 31, let u = UnicodeScalar(v) { return String(u) }
        return name.count == 1 ? name : nil
    }

    private static let table: [String: String] = {
        let s = """
        exclam ! quotedbl " numbersign # dollar $ percent % ampersand & quotesingle ' parenleft ( parenright ) asterisk * plus + comma , \
        hyphen - minus − period . slash / zero 0 one 1 two 2 three 3 four 4 five 5 six 6 seven 7 eight 8 nine 9 colon : semicolon ; less < \
        equal = greater > question ? at @ bracketleft [ backslash \\ bracketright ] asciicircum ^ underscore _ grave ` quoteleft ‘ quoteright ’ \
        braceleft { bar | braceright } asciitilde ~ exclamdown ¡ cent ¢ sterling £ currency ¤ yen ¥ brokenbar ¦ section § dieresis ¨ copyright © \
        ordfeminine ª guillemotleft « logicalnot ¬ registered ® macron ¯ degree ° plusminus ± twosuperior ² threesuperior ³ acute ´ mu µ \
        paragraph ¶ periodcentered · cedilla ¸ onesuperior ¹ ordmasculine º guillemotright » onequarter ¼ onehalf ½ threequarters ¾ questiondown ¿ \
        AE Æ ae æ OE Œ oe œ Oslash Ø oslash ø germandbls ß Eth Ð eth ð Thorn Þ thorn þ multiply × divide ÷ dotlessi ı Lslash Ł lslash ł \
        endash – emdash — quotesinglbase ‚ quotedblleft “ quotedblright ” quotedblbase „ dagger † daggerdbl ‡ bullet • ellipsis … perthousand ‰ \
        guilsinglleft ‹ guilsinglright › fraction ⁄ Euro € trademark ™ circumflex ˆ tilde ˜ caron ˇ breve ˘ dotaccent ˙ ring ˚ ogonek ˛ hungarumlaut ˝ \
        fi fi fl fl ff ff ffi ffi ffl ffl
        """
        let t = s.split(separator: " ").map(String.init)
        var m = ["space": " ", "nbspace": " ", "nonbreakingspace": " ", "sfthyphen": "-"]
        for i in stride(from: 0, to: t.count - 1, by: 2) { m[t[i]] = t[i + 1] }
        let marks: [(String, String)] = [("acute", "\u{301}"), ("grave", "\u{300}"), ("circumflex", "\u{302}"), ("dieresis", "\u{308}"),
                                         ("tilde", "\u{303}"), ("ring", "\u{30A}"), ("cedilla", "\u{327}"), ("caron", "\u{30C}")]
        for c in "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz" {
            for (n, mark) in marks {
                let composed = (String(c) + mark).precomposedStringWithCanonicalMapping
                if composed.unicodeScalars.count == 1 { m[String(c) + n] = composed }
            }
        }
        return m
    }()
}
