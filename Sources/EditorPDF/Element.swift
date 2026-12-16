import AppKit
import PDFCore

/// Picture or vector drawing placed on a page. Shared by reference between undo snapshots.
final class ImageAsset: Equatable {
    let data: Data
    let size: CGSize
    private let image: CGImage?
    private let page: CGPDFPage?

    init?(data: Data) {
        self.data = data
        if data.prefix(5) == Data("%PDF-".utf8) {
            guard let p = CGDataProvider(data: data as CFData).flatMap({ CGPDFDocument($0) })?.page(at: 1) else { return nil }
            page = p; image = nil
            size = p.getBoxRect(.mediaBox).size
        } else {
            guard let src = CGImageSourceCreateWithData(data as CFData, nil), CGImageSourceGetCount(src) > 0 else { return nil }
            let props = CGImageSourceCopyPropertiesAtIndex(src, 0, nil) as? [CFString: Any]
            let orientation = props?[kCGImagePropertyOrientation] as? Int ?? 1
            var img: CGImage?
            if orientation != 1 {
                // Phone photos store their rotation apart: apply it.
                img = CGImageSourceCreateThumbnailAtIndex(src, 0, [kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceCreateThumbnailWithTransform: true,
                                                                   kCGImageSourceThumbnailMaxPixelSize: 4000] as CFDictionary)
            } else { img = CGImageSourceCreateImageAtIndex(src, 0, nil) }
            guard let img else { return nil }
            image = img; page = nil
            size = CGSize(width: img.width, height: img.height)
        }
    }

    static func == (a: ImageAsset, b: ImageAsset) -> Bool { a === b }

    func draw(in ctx: CGContext, rect: CGRect) {
        if let image { ctx.interpolationQuality = .high; ctx.draw(image, in: rect); return }
        guard let page else { return }
        let box = page.getBoxRect(.mediaBox)
        ctx.saveGState()
        ctx.translateBy(x: rect.minX, y: rect.minY)
        ctx.scaleBy(x: rect.width / box.width, y: rect.height / box.height)
        ctx.translateBy(x: -box.minX, y: -box.minY)
        ctx.drawPDFPage(page)
        ctx.restoreGState()
    }

    func bitmap(maxSide: CGFloat) -> CGImage? {
        let s = image == nil ? maxSide / max(size.width, size.height) : min(1, maxSide / max(size.width, size.height))
        let w = max(1, Int(size.width * s)), h = max(1, Int(size.height * s))
        guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return nil }
        draw(in: ctx, rect: CGRect(x: 0, y: 0, width: w, height: h))
        return ctx.makeImage()
    }
}

struct TextStyle: Equatable {
    var fontName = "Helvetica"
    var size: CGFloat = 14
    var color = RGBA.black
    var alignment = NSTextAlignment.left

    func font(scale: CGFloat = 1) -> NSFont { NSFont(name: fontName, size: size * scale) ?? .systemFont(ofSize: size * scale) }
    var family: String { font().familyName ?? "Helvetica" }
    func has(_ t: NSFontTraitMask) -> Bool { NSFontManager.shared.traits(of: font()).contains(t) }

    mutating func toggle(_ t: NSFontTraitMask) {
        let m = NSFontManager.shared
        fontName = (has(t) ? m.convert(font(), toNotHaveTrait: t) : m.convert(font(), toHaveTrait: t)).fontName
    }
    mutating func setFamily(_ f: String) { fontName = NSFontManager.shared.convert(font(), toFamily: f).fontName }
}

struct TextBox: Equatable {
    var string: String
    var style: TextStyle
    /// Grows with the text until the user sets a width.
    var autoWidth = true
    var background: RGBA?

    private func lines(width: CGFloat) -> [(CTLine, CGFloat)] {
        let font = style.font()
        var out: [(CTLine, CGFloat)] = []
        for paragraph in string.components(separatedBy: "\n") {
            let a = NSAttributedString(string: paragraph.isEmpty ? " " : paragraph, attributes: [.font: font, NSAttributedString.Key(kCTForegroundColorAttributeName as String): style.color.cgColor])
            let ts = CTTypesetterCreateWithAttributedString(a)
            var start = 0
            while start < a.length {
                let n = max(1, autoWidth ? a.length : CTTypesetterSuggestLineBreak(ts, start, Double(width) + 0.5))
                let line = CTTypesetterCreateLine(ts, CFRange(location: start, length: n))
                out.append((line, CTLineGetTypographicBounds(line, nil, nil, nil) - CTLineGetTrailingWhitespaceWidth(line)))
                start += n
            }
        }
        return out
    }

    var ascent: CGFloat { CTFontGetAscent(style.font()) }
    var lineHeight: CGFloat { let f = style.font(); return NSLayoutManager().defaultLineHeight(for: f) }

    func fittingSize(width: CGFloat) -> CGSize {
        let l = lines(width: width)
        return CGSize(width: autoWidth ? max(4, l.map(\.1).max() ?? 4) : width, height: CGFloat(l.count) * lineHeight)
    }

    func draw(in ctx: CGContext, rect: CGRect) {
        if let background { ctx.setFillColor(background.cgColor); ctx.fill(rect.insetBy(dx: -1.5, dy: 0)) }
        ctx.textMatrix = .identity
        ctx.setTextDrawingMode(.fill)
        var y = rect.maxY - ascent
        for (line, w) in lines(width: rect.width) {
            let x: CGFloat
            switch style.alignment {
            case .center: x = rect.midX - w / 2
            case .right: x = rect.maxX - w
            default: x = rect.minX
            }
            ctx.textPosition = CGPoint(x: x, y: y)
            CTLineDraw(line, ctx)
            y -= lineHeight
        }
    }
}

struct Element: Identifiable, Equatable {
    enum ShapeKind { case rectangle, ellipse, line, arrow }
    struct Shape: Equatable {
        var kind: ShapeKind
        var stroke: RGBA?
        var fill: RGBA?
        var width: CGFloat
        /// Line ends inside the unit box.
        var from = CGPoint(x: 0, y: 0), to = CGPoint(x: 1, y: 1)
    }
    struct Ink: Equatable {
        /// Points inside the unit box.
        var strokes: [[CGPoint]]
        var color: RGBA
        var width: CGFloat
    }
    enum Kind: Equatable {
        case text(TextBox), image(ImageAsset), shape(Shape), ink(Ink)
        /// Each rectangle is inside the unit box.
        case highlight([CGRect], RGBA)
    }

    var id = UUID()
    var kind: Kind
    /// Center, size and counter-clockwise angle in unrotated page space.
    var center: CGPoint
    var size: CGSize
    var angle: CGFloat = 0
    var opacity: CGFloat = 1

    init(_ kind: Kind, rect: CGRect, angle: CGFloat = 0) {
        self.kind = kind
        center = CGPoint(x: rect.midX, y: rect.midY)
        size = rect.size
        self.angle = angle
    }

    var local: CGRect { CGRect(x: -size.width / 2, y: -size.height / 2, width: size.width, height: size.height) }
    var transform: CGAffineTransform { CGAffineTransform(rotationAngle: angle).concatenating(CGAffineTransform(translationX: center.x, y: center.y)) }
    var text: TextBox? { if case .text(let t) = kind { return t }; return nil }
    var isLine: Bool { if case .shape(let s) = kind { return s.kind == .line || s.kind == .arrow }; return false }

    func hit(_ p: CGPoint, slop: CGFloat) -> Bool {
        let q = p.applying(transform.inverted())
        guard local.insetBy(dx: -slop, dy: -slop).contains(q) else { return false }
        guard case .shape(let s) = kind, isLine else { return true }
        let a = unit(s.from), b = unit(s.to), d = CGVector(dx: b.x - a.x, dy: b.y - a.y), len2 = d.dx * d.dx + d.dy * d.dy
        let t = len2 == 0 ? 0 : min(1, max(0, ((q.x - a.x) * d.dx + (q.y - a.y) * d.dy) / len2))
        return hypot(q.x - a.x - t * d.dx, q.y - a.y - t * d.dy) < slop + s.width
    }

    private func unit(_ p: CGPoint) -> CGPoint { CGPoint(x: local.minX + p.x * size.width, y: local.minY + p.y * size.height) }

    /// Recomputes a text box after its text, font or width changed, keeping its top edge (and aligned side) in place.
    mutating func refit() {
        guard case .text(let t) = kind else { return }
        let new = t.fittingSize(width: size.width)
        let dx: CGFloat = t.style.alignment == .left ? (new.width - size.width) / 2 : t.style.alignment == .right ? (size.width - new.width) / 2 : 0
        let shift = CGPoint(x: dx, y: (size.height - new.height) / 2).applying(CGAffineTransform(rotationAngle: angle))
        center.x += shift.x; center.y += shift.y
        size = new
    }

    func draw(in ctx: CGContext) {
        ctx.saveGState()
        defer { ctx.restoreGState() }
        ctx.concatenate(transform)
        if opacity < 1 { ctx.setAlpha(opacity); ctx.beginTransparencyLayer(auxiliaryInfo: nil) }
        switch kind {
        case .text(let t): t.draw(in: ctx, rect: local)
        case .image(let a): a.draw(in: ctx, rect: local)
        case .highlight(let rects, let color):
            ctx.setBlendMode(.multiply)
            ctx.setFillColor(color.cgColor)
            for r in rects { ctx.fill(CGRect(x: local.minX + r.minX * size.width, y: local.minY + r.minY * size.height, width: r.width * size.width, height: r.height * size.height)) }
        case .ink(let ink):
            ctx.setStrokeColor(ink.color.cgColor)
            ctx.setLineWidth(ink.width); ctx.setLineCap(.round); ctx.setLineJoin(.round)
            for s in ink.strokes { ctx.addPath(Self.smooth(s.map(unit))) }
            ctx.strokePath()
        case .shape(let s):
            ctx.setLineWidth(s.width)
            if let f = s.fill { ctx.setFillColor(f.cgColor) }
            if let c = s.stroke { ctx.setStrokeColor(c.cgColor) }
            let mode: CGPathDrawingMode? = s.fill != nil ? (s.stroke != nil ? .fillStroke : .fill) : s.stroke != nil ? .stroke : nil
            switch s.kind {
            case .rectangle: ctx.addRect(local); if let mode { ctx.drawPath(using: mode) }
            case .ellipse: ctx.addEllipse(in: local); if let mode { ctx.drawPath(using: mode) }
            case .line, .arrow:
                let a = unit(s.from)
                var b = unit(s.to)
                let tip = b, dir = atan2(b.y - a.y, b.x - a.x), head = max(8, s.width * 4)
                ctx.setLineCap(.round)
                if s.kind == .arrow { b = CGPoint(x: b.x - cos(dir) * head * 0.8, y: b.y - sin(dir) * head * 0.8) }
                ctx.move(to: a); ctx.addLine(to: b); ctx.strokePath()
                if s.kind == .arrow {
                    ctx.setFillColor((s.stroke ?? .black).cgColor)
                    ctx.move(to: tip)
                    for side in [0.42, -0.42] { ctx.addLine(to: CGPoint(x: tip.x - cos(dir + side) * head, y: tip.y - sin(dir + side) * head)) }
                    ctx.fillPath()
                }
            }
        }
        if opacity < 1 { ctx.endTransparencyLayer() }
    }

    static func smooth(_ p: [CGPoint]) -> CGPath {
        let path = CGMutablePath()
        guard let first = p.first else { return path }
        path.move(to: first)
        if p.count < 3 { path.addLine(to: p.last!); return path }
        for i in 1..<p.count - 1 { path.addQuadCurve(to: CGPoint(x: (p[i].x + p[i + 1].x) / 2, y: (p[i].y + p[i + 1].y) / 2), control: p[i]) }
        path.addLine(to: p.last!)
        return path
    }

    static func ink(_ strokes: [[CGPoint]], color: RGBA, width: CGFloat) -> Element? {
        let all = strokes.flatMap { $0 }
        guard let x0 = all.map(\.x).min(), let x1 = all.map(\.x).max(), let y0 = all.map(\.y).min(), let y1 = all.map(\.y).max() else { return nil }
        let r = CGRect(x: x0, y: y0, width: max(x1 - x0, 1), height: max(y1 - y0, 1))
        let unit = strokes.map { $0.map { CGPoint(x: ($0.x - r.minX) / r.width, y: ($0.y - r.minY) / r.height) } }
        return Element(.ink(Ink(strokes: unit, color: color, width: width)), rect: r)
    }
}

extension RGBA {
    init(_ c: NSColor) {
        let s = c.usingColorSpace(.sRGB) ?? .black
        self.init(s.redComponent, s.greenComponent, s.blueComponent, s.alphaComponent)
    }
    var nsColor: NSColor { NSColor(srgbRed: r, green: g, blue: b, alpha: a) }
}

enum BackgroundRemover {
    /// Turns paper transparent and keeps the ink. Tolerates uneven light, as in a phone photo of a signature.
    static func run(_ asset: ImageAsset) -> ImageAsset? {
        guard let img = asset.bitmap(maxSide: 1600) else { return nil }
        let w = img.width, h = img.height
        guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return nil }
        ctx.setFillColor(.white)
        ctx.fill(CGRect(x: 0, y: 0, width: w, height: h))
        ctx.draw(img, in: CGRect(x: 0, y: 0, width: w, height: h))
        guard let px = ctx.data?.assumingMemoryBound(to: UInt8.self) else { return nil }
        func lum(_ i: Int) -> Float { 0.299 * Float(px[i * 4]) + 0.587 * Float(px[i * 4 + 1]) + 0.114 * Float(px[i * 4 + 2]) }
        // Paper brightness per cell, smoothed, then interpolated.
        let cell = max(8, max(w, h) / 24), gw = w / cell + 1, gh = h / cell + 1
        var grid = [Float](repeating: 0, count: gw * gh)
        for y in 0..<h { for x in 0..<w { let g = y / cell * gw + x / cell; grid[g] = max(grid[g], lum(y * w + x)) } }
        for _ in 0..<2 {
            let old = grid
            for y in 0..<gh { for x in 0..<gw {
                var s: Float = 0, n: Float = 0
                for yy in max(0, y - 1)...min(gh - 1, y + 1) { for xx in max(0, x - 1)...min(gw - 1, x + 1) { s += old[yy * gw + xx]; n += 1 } }
                grid[y * gw + x] = s / n
            } }
        }
        var dark = [Float](repeating: 0, count: w * h), hist = [Int](repeating: 0, count: 256)
        for y in 0..<h {
            let fy = min(max(Float(y) / Float(cell) - 0.5, 0), Float(gh - 1)), y0 = Int(fy), y1 = min(gh - 1, y0 + 1), ty = fy - Float(y0)
            for x in 0..<w {
                let fx = min(max(Float(x) / Float(cell) - 0.5, 0), Float(gw - 1)), x0 = Int(fx), x1 = min(gw - 1, x0 + 1), tx = fx - Float(x0)
                let top = grid[y0 * gw + x0] * (1 - tx) + grid[y0 * gw + x1] * tx, bottom = grid[y1 * gw + x0] * (1 - tx) + grid[y1 * gw + x1] * tx
                let paper = max(1, top * (1 - ty) + bottom * ty)
                let d = min(1, max(0, 1 - lum(y * w + x) / paper))
                dark[y * w + x] = d
                hist[Int(d * 255)] += 1
            }
        }
        // The darkest 0.5 % is taken as full ink.
        var count = 0, top = 255
        while top > 40, count < w * h / 200 { count += hist[top]; top -= 1 }
        let ink = Float(max(top, 40)) / 255
        var x0 = w, x1 = -1, y0 = h, y1 = -1
        for y in 0..<h { for x in 0..<w {
            let i = y * w + x, t = min(1, max(0, (dark[i] / ink - 0.25) / 0.4)), a = t * t * (3 - 2 * t)
            for c in 0..<3 { px[i * 4 + c] = UInt8(min(Float(px[i * 4 + c]) * a, 255 * a)) }
            px[i * 4 + 3] = UInt8(a * 255)
            if a > 0.4 { x0 = min(x0, x); x1 = max(x1, x); y0 = min(y0, y); y1 = max(y1, y) }
        } }
        guard x1 > x0, y1 > y0, let full = ctx.makeImage() else { return nil }
        let crop = CGRect(x: x0 - 4, y: y0 - 4, width: x1 - x0 + 9, height: y1 - y0 + 9).intersection(CGRect(x: 0, y: 0, width: w, height: h))
        guard let cut = full.cropping(to: crop), let png = NSBitmapImageRep(cgImage: cut).representation(using: .png, properties: [:]) else { return nil }
        return ImageAsset(data: png)
    }
}
