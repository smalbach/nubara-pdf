import AppKit
import Foundation

/// Pending changes for one page, keyed by operator.
struct ContentEdits {
    /// Glyphs to drop, by ordinal. The space they took is kept so nothing else moves.
    var removed: [OpLocation: Set<Int>] = [:]
    /// Extra `TJ` items to show where the first removed glyph of the operator was.
    var inserted: [OpLocation: [PDFObj]] = [:]
    var replaced: [OpLocation: Bytes] = [:]
    /// Added to the resources of every stream touched, so replacements can refer to them.
    var xobjects: [String: PDFObj] = [:]
    var states: [OpLocation: (TextState, FontInfo)] = [:]

    mutating func remove(_ glyphs: [Glyph]) {
        for g in glyphs { removed[g.loc, default: []].insert(g.ordinal); states[g.loc] = (g.state, g.font) }
    }
}

extension PDFFile {
    mutating func apply(_ edits: ContentEdits, toPage page: Int) {
        guard let r = rewrite(contentBytes(page), pageResources(page), [], edits) else { return }
        setPageKey(page, "Contents", .ref(addStream(r.0)))
        setPageKey(page, "Resources", .dict(r.1))
    }

    private mutating func rewrite(_ bytes: Bytes, _ resources: [String: PDFObj], _ path: [Int], _ e: ContentEdits) -> (Bytes, [String: PDFObj])? {
        let touched = Set(e.removed.keys).union(e.replaced.keys).filter { $0.path.starts(with: path) }
        guard !touched.isEmpty else { return nil }
        let direct = Set(touched.filter { $0.path.count == path.count }.map(\.op))
        let nested = Set(touched.filter { $0.path.count > path.count }.map { $0.path[path.count] })
        var out = Bytes(), resources = resources, last = 0
        for (i, op) in parseContent(bytes).enumerated() where direct.contains(i) || nested.contains(i) {
            out += bytes[last..<op.range.lowerBound]
            last = op.range.upperBound
            let loc = OpLocation(path: path, op: i)
            if nested.contains(i) {
                // Edit a private copy of the form: other pages may share the original.
                var xobjects = resolve(resources["XObject"]).dictValue ?? [:]
                guard let name = op.args.first?.nameValue, case .stream(let d, _) = resolve(xobjects[name]), let data = decoded(xobjects[name] ?? .null),
                      let r = rewrite(data, resolve(d["Resources"]).dictValue ?? resources, path + [i], e) else { out += bytes[op.range]; continue }
                var nd = d
                nd["Resources"] = .dict(r.1)
                nd["Filter"] = nil
                let id = addStream(r.0, nd), fresh = "Ed\(id)"
                xobjects[fresh] = .ref(id)
                resources["XObject"] = .dict(xobjects)
                out += "/\(fresh) Do".utf8
            } else if let r = e.replaced[loc] {
                out += r
            } else if let (ts, font) = e.states[loc] {
                out += Self.rewriteShow(op, ts, font, e.removed[loc] ?? [], e.inserted[loc] ?? [])
            }
        }
        out += bytes[last...]
        if !e.xobjects.isEmpty {
            resources["XObject"] = .dict((resolve(resources["XObject"]).dictValue ?? [:]).merging(e.xobjects) { _, new in new })
        }
        return (out, resources)
    }

    /// Width of `TJ` items, in unscaled text space.
    private static func width(_ items: [PDFObj], _ ts: TextState, _ font: FontInfo) -> Double {
        items.reduce(0) { sum, o in
            if let n = o.number { return sum - n / 1000 * ts.size * ts.hScale }
            return sum + font.codes(o.stringValue ?? []).reduce(0) { $0 + ts.advance($1, font) }
        }
    }

    private static func rewriteShow(_ op: ContentOp, _ ts: TextState, _ font: FontInfo, _ removed: Set<Int>, _ inserted: [PDFObj]) -> Bytes {
        var out = Bytes()
        if op.name == "'" { out += "T* ".utf8 }
        if op.name == "\"" {
            let n = op.args.compactMap(\.number)
            if n.count >= 2 { out += "\(formatNumber(n[0])) Tw \(formatNumber(n[1])) Tc T* ".utf8 }
        }
        let source = op.name == "TJ" ? op.args.first?.arrayValue ?? [] : op.args.filter { $0.stringValue != nil }
        var items: [PDFObj] = [], ordinal = 0, pending = inserted, debt = 0.0
        let em = ts.size * ts.hScale
        func settle() { if abs(debt) > 1e-6, em != 0 { items.append(.real(-debt / em * 1000)) }; debt = 0 }
        for item in source {
            guard let s = item.stringValue else { if item.number != nil { settle(); items.append(item) }; continue }
            var keep = Bytes()
            for code in font.codes(s) {
                if removed.contains(ordinal) {
                    if !keep.isEmpty { items.append(.string(keep)); keep = [] }
                    if !pending.isEmpty { settle(); items += pending; debt -= width(pending, ts, font); pending = [] }
                    debt += ts.advance(code, font)
                } else {
                    settle()
                    keep += font.bytes(code)
                }
                ordinal += 1
            }
            if !keep.isEmpty { items.append(.string(keep)) }
        }
        settle()
        write(.array(items), to: &out)
        out += " TJ".utf8
        return out
    }

    // MARK: Text

    public mutating func removeText(_ runs: [TextRun], page: Int) {
        var e = ContentEdits()
        for r in runs { e.remove(r.glyphs) }
        apply(e, toPage: page)
    }

    /// Changes a run in place with its own embedded font. Returns false, leaving the page alone,
    /// when the font lacks one of the characters or the run mixes styles.
    public mutating func replaceText(_ run: TextRun, with text: String, page: Int) -> Bool {
        guard let first = run.glyphs.first, first.state.size != 0, !text.isEmpty else { return false }
        let font = first.font, ts = first.state
        let chars = text.precomposedStringWithCanonicalMapping.map(String.init)
        guard run.glyphs.allSatisfy({ $0.font === font && abs($0.unit * $0.state.size - first.unit * ts.size) < 0.01 && $0.color == first.color }) else { return false }
        let em = ts.size * ts.hScale
        guard em != 0, first.unit > 0 else { return false }

        // Items of the original run: what each glyph reads as and the gap before it.
        struct Item { var text: String; var gap: Double; var code: Int? }
        let dir = CGVector(dx: cos(run.angle * .pi / 180), dy: sin(run.angle * .pi / 180))
        func along(_ p: CGPoint) -> Double { (p.x * dir.dx + p.y * dir.dy) / first.unit }
        var items: [Item] = [], gaps: [Double] = []
        for (i, g) in run.glyphs.enumerated() {
            var gap = 0.0
            if i > 0 { let p = run.glyphs[i - 1]; gap = along(g.origin) - along(p.origin) - ts.advance(p.code, font) }
            if i > 0, run.pieces[i].hasPrefix(" "), !g.text.hasPrefix(" ") {
                gaps.append(gap)
                items.append(Item(text: " ", gap: gap, code: nil))
                items.append(Item(text: g.text, gap: 0, code: g.code))
            } else { items.append(Item(text: g.text, gap: gap, code: g.code)) }
        }
        let old = items.map(\.text).joined().map(String.init)
        // Keep the untouched start and end exactly as they were, spacing included.
        func matched(_ items: [Item], _ chars: [String]) -> Int {
            var used = 0, count = 0
            for it in items {
                let c = it.text.map(String.init)
                guard used + c.count <= chars.count, Array(chars[used..<used + c.count]) == c else { break }
                used += c.count; count += 1
            }
            return count
        }
        guard old != chars else { return true }
        let head = matched(items, chars)
        let headLen = items[..<head].reduce(0) { $0 + $1.text.count }
        let restItems = Array(items[head...]), restChars = Array(chars[headLen...])
        var tail = 0, tailLen = 0
        for it in restItems.reversed() {
            let c = it.text.map(String.init), end = restChars.count - tailLen
            guard end >= c.count, Array(restChars[(end - c.count)..<end]) == c else { break }
            tail += 1; tailLen += c.count
        }
        let spaceGap = gaps.isEmpty ? 0.28 * em : gaps.reduce(0, +) / Double(gaps.count)
        var new = Array(items[..<head])
        for c in restChars.dropLast(tailLen) {
            if c == " ", !gaps.isEmpty || font.encode[" "] == nil { new.append(Item(text: " ", gap: spaceGap, code: nil)) }
            else if let code = font.encode[c] { new.append(Item(text: c, gap: 0, code: code)) }
            else { return false }
        }
        new += restItems.suffix(tail)

        var show: [PDFObj] = [], pendingGap = 0.0
        for it in new {
            pendingGap += it.gap
            guard let code = it.code else { continue }
            if abs(pendingGap) > 0.001 * abs(em) { show.append(.real(-pendingGap / em * 1000)) }
            pendingGap = 0
            if case .string(let s)? = show.last { show[show.count - 1] = .string(s + font.bytes(code)) } else { show.append(.string(font.bytes(code))) }
        }
        guard !show.isEmpty else { return false }
        var e = ContentEdits()
        e.remove(run.glyphs)
        // Glyphs come sorted by position, so make sure the new text goes where the first one was drawn.
        guard !run.glyphs.contains(where: { $0.loc == first.loc && $0.ordinal < first.ordinal }) else { return false }
        e.inserted[first.loc] = show
        apply(e, toPage: page)
        return true
    }

    // MARK: Images

    public mutating func removeImages(_ images: [ImageItem], page: Int) {
        var e = ContentEdits()
        for i in images { e.replaced[i.loc] = [] }
        apply(e, toPage: page)
    }

    /// A one-page PDF holding only that image, at full quality.
    public func extractImage(_ item: ImageItem) -> Data {
        var f = PDFFile()
        let r = item.rect, m = item.matrix, c = item.color
        f.insertBlankPage(size: r.size, at: 0)
        var body = Bytes("q \([c.r, c.g, c.b].map(formatNumber).joined(separator: " ")) rg \([m.a, m.b, m.c, m.d, m.tx - r.minX, m.ty - r.minY].map(formatNumber).joined(separator: " ")) cm ".utf8)
        if let inline = item.inline { body += inline }
        else if let o = item.object {
            var map: [Int: Int] = [:]
            let ref: PDFObj
            if o.refValue != nil { ref = f.remap(o, from: self, map: &map) } else { let copy = f.remap(o, from: self, map: &map); ref = .ref(f.add(copy)) }
            f.setPageKey(0, "Resources", .dict(["XObject": .dict(["Im": ref])]))
            body += "/Im Do".utf8
        }
        body += " Q".utf8
        f.setPageKey(0, "Contents", .ref(f.addStream(body)))
        return f.data()
    }

    // MARK: Redaction

    /// Deletes the text under `rect` and blacks out the pixels of any image it touches.
    public mutating func redact(_ rect: CGRect, page: Int) {
        let c = content(ofPage: page)
        var e = ContentEdits()
        e.remove(c.glyphs.filter { rect.contains($0.center) })
        var xobjects: [String: PDFObj] = [:]
        for item in c.images where item.rect.intersects(rect) {
            if rect.contains(item.rect) { e.replaced[item.loc] = []; continue }
            guard abs(item.matrix.a * item.matrix.d - item.matrix.b * item.matrix.c) > 1e-9, let id = blackenedImage(item, rect) else { continue }
            let r = item.rect, name = "Rd\(id)"
            xobjects[name] = .ref(id)
            // Undo the current matrix, so the replacement is placed in page space.
            let place = CGAffineTransform(a: r.width, b: 0, c: 0, d: r.height, tx: r.minX, ty: r.minY).concatenating(item.matrix.inverted())
            let n = [place.a, place.b, place.c, place.d, place.tx, place.ty].map { String(format: "%.9f", locale: Locale(identifier: "en_US_POSIX"), $0) }
            e.replaced[item.loc] = Bytes("q \(n.joined(separator: " ")) cm /\(name) Do Q".utf8)
        }
        e.xobjects = xobjects
        apply(e, toPage: page)
    }

    private mutating func blackenedImage(_ item: ImageItem, _ rect: CGRect) -> Int? {
        let r = item.rect
        guard r.width > 0, r.height > 0, let provider = CGDataProvider(data: extractImage(item) as CFData), let page = CGPDFDocument(provider)?.page(at: 1) else { return nil }
        let d = resolve(item.object).dictValue
        let native = max(Double(resolve(d?["Width"]).intValue ?? 0) / r.width, Double(resolve(d?["Height"]).intValue ?? 0) / r.height)
        let s = min(max(native, 2), 6000 / max(r.width, r.height))
        let w = max(1, Int((r.width * s).rounded())), h = max(1, Int((r.height * s).rounded()))
        guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return nil }
        ctx.scaleBy(x: Double(w) / r.width, y: Double(h) / r.height)
        ctx.drawPDFPage(page)
        ctx.setFillColor(.black)
        ctx.fill(rect.offsetBy(dx: -r.minX, dy: -r.minY))
        guard let px = ctx.data?.assumingMemoryBound(to: UInt8.self) else { return nil }
        var rgb = Bytes(repeating: 0, count: w * h * 3), alpha = Bytes(repeating: 255, count: w * h), opaque = true
        for i in 0..<w * h {
            let a = Int(px[i * 4 + 3])
            if a != 255 { opaque = false; alpha[i] = UInt8(a) }
            for c in 0..<3 { rgb[i * 3 + c] = a == 0 ? 0 : UInt8(min(255, Int(px[i * 4 + c]) * 255 / a)) }
        }
        var dict: [String: PDFObj] = ["Type": .name("XObject"), "Subtype": .name("Image"), "Width": .int(w), "Height": .int(h),
                                      "BitsPerComponent": .int(8), "ColorSpace": .name("DeviceRGB")]
        if !opaque {
            var mask = dict
            mask["ColorSpace"] = .name("DeviceGray")
            dict["SMask"] = .ref(addStream(alpha, mask))
        }
        return addStream(rgb, dict)
    }

    private mutating func addXObjects(_ x: [String: PDFObj], page: Int) {
        var res = pageResources(page), all = resolve(res["XObject"]).dictValue ?? [:]
        all.merge(x) { _, new in new }
        res["XObject"] = .dict(all)
        setPageKey(page, "Resources", .dict(res))
    }

    // MARK: Overlay

    /// Draws a one-page PDF on top of a page, as real page content. Both share the same coordinates.
    public mutating func stamp(_ overlay: Data, onPage page: Int) throws {
        let src = try PDFFile(data: overlay)
        var map: [Int: Int] = [:]
        let res = remap(.dict(src.pageResources(0)), from: src, map: &map)
        let box = src.mediaBox(0)
        let form = addStream(src.contentBytes(0), [
            "Type": .name("XObject"), "Subtype": .name("Form"), "Resources": res,
            "BBox": .array([box.minX, box.minY, box.maxX, box.maxY].map { .real($0) }),
        ])
        let name = "Ov\(form)"
        addXObjects([name: .ref(form)], page: page)
        // Isolate the original content so its graphics state cannot leak into the overlay.
        let body = contentBytes(page)
        var depth = 0
        for op in parseContent(body) { if op.name == "q" { depth += 1 } else if op.name == "Q" { depth = max(0, depth - 1) } }
        let out = Bytes("q\n".utf8) + body + Bytes(("\n" + String(repeating: "Q ", count: depth + 1) + "/\(name) Do\n").utf8)
        setPageKey(page, "Contents", .ref(addStream(out)))
    }
}
