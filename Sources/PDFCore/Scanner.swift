import CoreGraphics
import Foundation

struct ContentOp {
    var name: String
    var args: [PDFObj]
    var range: Range<Int>
    /// Inline image dictionary (`BI ... ID ... EI`).
    var inlineImage = false
}

func parseContent(_ bytes: Bytes) -> [ContentOp] {
    var l = Lexer(bytes), ops: [ContentOp] = [], args: [PDFObj] = []
    l.skipSpace()
    var start = l.pos
    while let t = l.next() {
        guard case .keyword(let k) = t else { args.append(t); if args.count > 4096 { args = [] }; continue }
        if k == "BI" {
            while let x = l.next() { if case .keyword("ID") = x { break } }
            // Image data ends at a free-standing EI.
            var p = l.pos + 1
            while p + 1 < bytes.count {
                if bytes[p] == 0x45, bytes[p + 1] == 0x49, isSpace(bytes[p - 1]), p + 2 >= bytes.count || isSpace(bytes[p + 2]) {
                    let after = bytes[min(p + 2, bytes.count)..<min(p + 12, bytes.count)]
                    if after.allSatisfy({ $0 < 128 && ($0 >= 32 || isSpace($0)) }) { break }
                }
                p += 1
            }
            l.pos = min(p + 2, bytes.count)
            ops.append(ContentOp(name: "BI", args: [], range: start..<l.pos, inlineImage: true))
        } else {
            ops.append(ContentOp(name: k, args: args, range: start..<l.pos))
        }
        args = []
        l.skipSpace()
        start = l.pos
    }
    return ops
}

public struct RGBA: Equatable, Hashable, Codable {
    public var r, g, b, a: Double
    public init(_ r: Double, _ g: Double, _ b: Double, _ a: Double = 1) { self.r = r; self.g = g; self.b = b; self.a = a }
    public static let black = RGBA(0, 0, 0)
    public var cgColor: CGColor { CGColor(srgbRed: r, green: g, blue: b, alpha: a) }
}

/// Where an operator lives: the chain of `Do` operators leading to its stream, then its index there.
struct OpLocation: Hashable {
    var path: [Int]
    var op: Int
}

struct Glyph {
    var text: String
    var code: Int
    var loc: OpLocation
    /// Position among the glyphs shown by the operator.
    var ordinal: Int
    /// Baseline start and end in page space.
    var origin: CGPoint
    var end: CGPoint
    var up: CGVector
    var font: FontInfo
    var state: TextState
    /// Length in page space of one unit of unscaled text space along the baseline.
    var unit: Double
    var color: RGBA

    var center: CGPoint { CGPoint(x: (origin.x + end.x) / 2 + up.dx * 0.3, y: (origin.y + end.y) / 2 + up.dy * 0.3) }
    var bounds: CGRect {
        let drop = CGVector(dx: up.dx * 0.22, dy: up.dy * 0.22), rise = CGVector(dx: up.dx * 0.8, dy: up.dy * 0.8)
        let xs: [CGFloat] = [origin.x - drop.dx, end.x - drop.dx, origin.x + rise.dx, end.x + rise.dx]
        let ys: [CGFloat] = [origin.y - drop.dy, end.y - drop.dy, origin.y + rise.dy, end.y + rise.dy]
        return CGRect(x: xs.min()!, y: ys.min()!, width: xs.max()! - xs.min()!, height: ys.max()! - ys.min()!)
    }
}

struct TextState {
    var charSpace = 0.0, wordSpace = 0.0, hScale = 1.0, leading = 0.0, size = 0.0, rise = 0.0, mode = 0
    var font: FontInfo?

    func advance(_ code: Int, _ font: FontInfo) -> Double {
        (font.width(code) * size + charSpace + (code == 32 && !font.isComposite ? wordSpace : 0)) * hScale
    }
}

/// An image painted on the page.
public struct ImageItem: Identifiable {
    public var id: Int
    var loc: OpLocation
    var matrix: CGAffineTransform
    var object: PDFObj?
    var inline: Bytes?
    var color: RGBA
    public var rect: CGRect { CGRect(x: 0, y: 0, width: 1, height: 1).applying(matrix) }
}

/// A run of text on one baseline.
public struct TextRun: Identifiable {
    public var id: Int
    var glyphs: [Glyph]
    /// Text of each glyph, with a leading space where the gap reads as one.
    var pieces: [String]
    public var text: String
    public var rect: CGRect
    public var fontName: String
    public var fontSize: Double
    public var color: RGBA
    public var baseline: CGPoint
    /// Counter-clockwise, in degrees.
    public var angle: Double
    /// Text drawn invisibly over a scan (OCR): the visible letters belong to the image.
    public var isInvisible: Bool
    public var hasUnknownText: Bool { text.contains("\u{FFFD}") }
}

public struct PageContent {
    public var runs: [TextRun] = []
    public var images: [ImageItem] = []
    var glyphs: [Glyph] = []
}

final class ContentScanner {
    private let file: PDFFile
    private var fonts: [String: FontInfo] = [:]
    var content = PageContent()

    private struct GState {
        var ctm: CGAffineTransform
        var text = TextState()
        var fill = RGBA.black
        var tint = false
    }

    init(_ file: PDFFile) { self.file = file }

    private func font(_ name: String, _ resources: [String: PDFObj]) -> FontInfo? {
        guard let entry = file.resolve(resources["Font"]).dictValue?[name], let d = file.resolve(entry).dictValue else { return nil }
        let key = entry.refValue.map { "\($0)" } ?? "\(name)-\(d.count)-\(file.resolve(d["BaseFont"]).nameValue ?? "")"
        if let f = fonts[key] { return f }
        let f = FontInfo(d, file: file)
        fonts[key] = f
        return f
    }

    func scan(_ bytes: Bytes, _ resources: [String: PDFObj], _ ctm: CGAffineTransform, path: [Int] = []) {
        var g = GState(ctm: ctm), stack: [GState] = []
        var tm = CGAffineTransform.identity, tlm = CGAffineTransform.identity
        func matrix(_ a: [Double]) -> CGAffineTransform? {
            a.count >= 6 ? CGAffineTransform(a: a[0], b: a[1], c: a[2], d: a[3], tx: a[4], ty: a[5]) : nil
        }
        func moveLine(_ x: Double, _ y: Double) { tlm = CGAffineTransform(translationX: x, y: y).concatenating(tlm); tm = tlm }

        for (index, op) in parseContent(bytes).enumerated() {
            let n = op.args.compactMap(\.number), loc = OpLocation(path: path, op: index)
            func show(_ items: [PDFObj]) {
                guard let font = g.text.font else { return }
                var ordinal = 0
                for item in items {
                    if let adj = item.number {
                        tm = CGAffineTransform(translationX: -adj / 1000 * g.text.size * g.text.hScale, y: 0).concatenating(tm)
                        continue
                    }
                    guard let s = item.stringValue else { continue }
                    for code in font.codes(s) {
                        let m = tm.concatenating(g.ctm), ts = g.text
                        let o = CGPoint(x: 0, y: ts.rise).applying(m)
                        let e = CGPoint(x: font.width(code) * ts.size * ts.hScale, y: ts.rise).applying(m)
                        font.markUsed(code)
                        content.glyphs.append(Glyph(text: font.string(code), code: code, loc: loc, ordinal: ordinal, origin: o, end: e,
                                                    up: CGVector(dx: m.c * ts.size, dy: m.d * ts.size), font: font, state: ts,
                                                    unit: hypot(m.a, m.b), color: g.fill))
                        ordinal += 1
                        tm = CGAffineTransform(translationX: ts.advance(code, font), y: 0).concatenating(tm)
                    }
                }
            }
            switch op.name {
            case "q": stack.append(g)
            case "Q": if let s = stack.popLast() { g = s }
            case "cm": if let m = matrix(n) { g.ctm = m.concatenating(g.ctm) }
            case "BT": tm = .identity; tlm = .identity
            case "Tc": g.text.charSpace = n.first ?? 0
            case "Tw": g.text.wordSpace = n.first ?? 0
            case "Tz": g.text.hScale = (n.first ?? 100) / 100
            case "TL": g.text.leading = n.first ?? 0
            case "Ts": g.text.rise = n.first ?? 0
            case "Tr": g.text.mode = Int(n.first ?? 0)
            case "Tf":
                if let name = op.args.first?.nameValue { g.text.font = font(name, resources) }
                g.text.size = n.last ?? 0
            case "gs":
                if let name = op.args.first?.nameValue, let gs = file.resolve(file.resolve(resources["ExtGState"]).dictValue?[name]).dictValue,
                   let f = file.resolve(gs["Font"]).arrayValue, f.count == 2, let d = file.resolve(f[0]).dictValue {
                    g.text.font = FontInfo(d, file: file)
                    g.text.size = file.resolve(f[1]).number ?? 0
                }
            case "Td": if n.count >= 2 { moveLine(n[0], n[1]) }
            case "TD": if n.count >= 2 { g.text.leading = -n[1]; moveLine(n[0], n[1]) }
            case "Tm": if let m = matrix(n) { tlm = m; tm = m }
            case "T*": moveLine(0, -g.text.leading)
            case "Tj": show(op.args)
            case "TJ": show(op.args.first?.arrayValue ?? [])
            case "'": moveLine(0, -g.text.leading); show(op.args)
            case "\"":
                if n.count >= 2 { g.text.wordSpace = n[0]; g.text.charSpace = n[1] }
                moveLine(0, -g.text.leading)
                show(op.args.filter { $0.stringValue != nil })
            case "g": if let v = n.first { g.fill = RGBA(v, v, v) }
            case "rg": if n.count >= 3 { g.fill = RGBA(n[0], n[1], n[2]) }
            case "k": if n.count >= 4 { g.fill = cmyk(n) }
            case "cs":
                g.fill = .black
                let name = op.args.first?.nameValue ?? ""
                let space = file.resolve(file.resolve(resources["ColorSpace"]).dictValue?[name])
                let kind = file.resolve(space.arrayValue?.first).nameValue
                g.tint = kind == "Separation" || kind == "DeviceN" || kind == "Indexed"
            case "sc", "scn":
                if g.tint { if let v = n.first, n.count == 1 { g.fill = RGBA(1 - v, 1 - v, 1 - v) } }
                else if n.count == 1 { g.fill = RGBA(n[0], n[0], n[0]) }
                else if n.count == 3 { g.fill = RGBA(n[0], n[1], n[2]) }
                else if n.count == 4 { g.fill = cmyk(n) }
            case "BI":
                content.images.append(ImageItem(id: content.images.count, loc: loc, matrix: g.ctm, object: nil, inline: Bytes(bytes[op.range]), color: g.fill))
            case "Do":
                guard let name = op.args.first?.nameValue, let entry = file.resolve(resources["XObject"]).dictValue?[name] else { break }
                let x = file.resolve(entry)
                guard let d = x.dictValue else { break }
                switch file.resolve(d["Subtype"]).nameValue {
                case "Image":
                    content.images.append(ImageItem(id: content.images.count, loc: loc, matrix: g.ctm, object: entry, inline: nil, color: g.fill))
                case "Form":
                    guard path.count < 8, let data = file.decoded(x) else { break }
                    let m = matrix(file.resolve(d["Matrix"]).arrayValue?.compactMap { file.resolve($0).number } ?? []) ?? .identity
                    scan(data, file.resolve(d["Resources"]).dictValue ?? resources, m.concatenating(g.ctm), path: path + [index])
                default: break
                }
            default: break
            }
        }
    }

    private func cmyk(_ c: [Double]) -> RGBA { RGBA((1 - c[0]) * (1 - c[3]), (1 - c[1]) * (1 - c[3]), (1 - c[2]) * (1 - c[3])) }
}

extension PDFFile {
    func contentBytes(_ page: Int) -> Bytes {
        let c = resolve(objects[pages[page]]?.dictValue?["Contents"])
        if let parts = c.arrayValue { return Bytes(parts.map { decoded($0) ?? [] }.joined(separator: [10])) }
        return decoded(c) ?? []
    }

    func pageResources(_ page: Int) -> [String: PDFObj] { resolve(objects[pages[page]]?.dictValue?["Resources"]).dictValue ?? [:] }

    /// Finds the text runs and images of a page, in unrotated page space.
    public func content(ofPage page: Int) -> PageContent {
        let s = ContentScanner(self)
        s.scan(contentBytes(page), pageResources(page), .identity)
        s.content.runs = Self.buildRuns(s.content.glyphs)
        return s.content
    }

    private static func buildRuns(_ all: [Glyph]) -> [TextRun] {
        // Work in a frame turned with the text, so rotated text groups like horizontal text.
        struct Placed { var g: Glyph; var x0, x1, y, size: Double; var angle: Int }
        var items: [Placed] = []
        for g in all {
            let size = hypot(g.up.dx, g.up.dy)
            guard size > 0.5, g.origin.x.isFinite, g.origin.y.isFinite else { continue }
            let a = atan2(-g.up.dx, g.up.dy)
            let c = cos(a), s = sin(a)
            let x0 = g.origin.x * c + g.origin.y * s, x1 = g.end.x * c + g.end.y * s, y = -g.origin.x * s + g.origin.y * c
            items.append(Placed(g: g, x0: min(x0, x1), x1: max(x0, x1), y: y, size: size, angle: Int((a * 180 / .pi).rounded())))
        }
        var lines: [[Placed]] = []
        var buckets: [Int: [Int]] = [:]   // y bucket -> line indices
        for p in items {
            let key = Int((p.y / 4).rounded(.down))
            let near = [key - 1, key, key + 1].flatMap { buckets[$0] ?? [] }
            if let i = near.last(where: { let l = lines[$0][0]; return l.angle == p.angle && abs(l.y - p.y) < 0.2 * max(l.size, p.size) }) {
                lines[i].append(p)
            } else {
                lines.append([p])
                buckets[key, default: []].append(lines.count - 1)
            }
        }
        var runs: [TextRun] = []
        for line in lines {
            // Stable by x: fakes such as double-struck bold stay in drawing order.
            let sorted = line.enumerated().sorted { ($0.element.x0, $0.offset) < ($1.element.x0, $1.offset) }.map(\.element)
            var cur: [Placed] = [], pieces: [String] = []
            func flush() {
                defer { cur = []; pieces = [] }
                while let l = cur.last, l.g.text.allSatisfy(\.isWhitespace) { cur.removeLast(); pieces.removeLast() }
                while let f = cur.first, f.g.text.allSatisfy(\.isWhitespace) { cur.removeFirst(); pieces.removeFirst() }
                guard let f = cur.first else { return }
                pieces[0] = f.g.text
                let rect = cur.dropFirst().reduce(f.g.bounds) { $0.union($1.g.bounds) }
                runs.append(TextRun(id: runs.count, glyphs: cur.map(\.g), pieces: pieces, text: pieces.joined(), rect: rect, fontName: f.g.font.baseName,
                                    fontSize: f.size, color: f.g.color, baseline: f.g.origin, angle: Double(f.angle), isInvisible: cur.allSatisfy { $0.g.state.mode == 3 }))
            }
            for p in sorted {
                if let l = cur.last {
                    let gap = p.x0 - l.x1, em = max(l.size, p.size)
                    if gap > 1.2 * em || l.g.font !== p.g.font && gap > 0.8 * em { flush() }
                    else {
                        let spaced = gap > 0.17 * em && !l.g.text.hasSuffix(" ") && !p.g.text.hasPrefix(" ")
                        cur.append(p); pieces.append(spaced ? " " + p.g.text : p.g.text)
                        continue
                    }
                }
                cur.append(p); pieces.append(p.g.text)
            }
            flush()
        }
        return runs
    }
}
