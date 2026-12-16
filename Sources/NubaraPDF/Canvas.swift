import AppKit
import PDFCore
import PDFKit

/// Maps unrotated page space (y up) to a flipped view showing the crop box, turned and zoomed.
struct PageGeometry {
    let crop: CGRect, rotation: Int, zoom: CGFloat
    var size: CGSize { rotation % 180 == 0 ? CGSize(width: crop.width * zoom, height: crop.height * zoom) : CGSize(width: crop.height * zoom, height: crop.width * zoom) }
    var toView: CGAffineTransform {
        let z = zoom
        switch rotation {
        case 90: return CGAffineTransform(a: 0, b: z, c: z, d: 0, tx: -crop.minY * z, ty: -crop.minX * z)
        case 180: return CGAffineTransform(a: -z, b: 0, c: 0, d: z, tx: crop.maxX * z, ty: -crop.minY * z)
        case 270: return CGAffineTransform(a: 0, b: -z, c: -z, d: 0, tx: crop.maxY * z, ty: crop.maxX * z)
        default: return CGAffineTransform(a: z, b: 0, c: 0, d: -z, tx: -crop.minX * z, ty: crop.maxY * z)
        }
    }
}

/// Shows one page: the rendered PDF, then added objects, then selection marks.
final class PageView: NSView {
    var index = 0
    unowned let canvas: CanvasView
    private var image: CGImage?
    private var renderedScale: CGFloat = 0
    private var pending: CGFloat = 0

    init(canvas: CanvasView) {
        self.canvas = canvas
        super.init(frame: .zero)
        wantsLayer = true
        layer?.shadowOpacity = 0.25; layer?.shadowRadius = 4; layer?.shadowOffset = CGSize(width: 0, height: -1)
    }
    required init?(coder: NSCoder) { fatalError() }
    override var isFlipped: Bool { true }

    /// Mouse events belong to the canvas, except inside a text editor.
    override func hitTest(_ point: NSPoint) -> NSView? {
        let hit = super.hitTest(point)
        return hit === self ? nil : hit
    }

    func invalidateImage(drop: Bool = false) { renderedScale = 0; pending = 0; if drop { image = nil }; needsDisplay = true; requestImage() }

    func requestImage() {
        let scale = canvas.model.zoom * (window?.backingScaleFactor ?? 2)
        guard scale != renderedScale, scale != pending else { return }
        pending = scale
        canvas.model.renderer.render(index, scale: scale) { [weak self] img in
            guard let self, self.pending == scale else { return }
            self.pending = 0
            self.renderedScale = scale
            self.image = img
            self.needsDisplay = true
        }
    }

    /// Lightest color just around an area: the paper behind a scanned word.
    func paperColor(around rect: CGRect) -> RGBA? {
        guard let image else { return nil }
        let r = rect.applying(canvas.geometry(index).toView), sx = CGFloat(image.width) / bounds.width, sy = CGFloat(image.height) / bounds.height
        var best: RGBA?
        for p in [CGPoint(x: r.minX - 2, y: r.minY - 1), CGPoint(x: r.maxX + 2, y: r.minY - 1), CGPoint(x: r.minX - 2, y: r.maxY + 1), CGPoint(x: r.maxX + 2, y: r.maxY + 1), CGPoint(x: r.midX, y: r.minY - 1)] {
            guard let px = image.cropping(to: CGRect(x: (p.x * sx).rounded(), y: (p.y * sy).rounded(), width: 1, height: 1)),
                  let c = NSBitmapImageRep(cgImage: px).colorAt(x: 0, y: 0).map({ RGBA($0) }) else { continue }
            if best == nil || c.r + c.g + c.b > best!.r + best!.g + best!.b { best = c }
        }
        return best
    }

    override func draw(_ dirtyRect: NSRect) {
        guard let ctx = NSGraphicsContext.current?.cgContext, index < canvas.model.pageCount else { return }
        ctx.setFillColor(.white)
        ctx.fill(bounds)
        if let image {
            ctx.saveGState()
            ctx.translateBy(x: 0, y: bounds.height); ctx.scaleBy(x: 1, y: -1)
            ctx.interpolationQuality = .high
            ctx.draw(image, in: bounds)
            ctx.restoreGState()
        }
        canvas.drawOverlay(page: index, in: ctx)
    }
}

/// Borderless editor placed right over the text being changed.
final class InlineEditor: NSTextView {
    var onCommit: (() -> Void)?
    var onCancel: (() -> Void)?
    var singleLine = false
    // Typing must not leave steps in the document's history that point to a closed editor.
    private let typing = UndoManager()
    override var undoManager: UndoManager? { typing }
    override func keyDown(with e: NSEvent) {
        if e.keyCode == 53 { onCancel?(); return }
        if singleLine, e.keyCode == 36 || e.keyCode == 76 { onCommit?(); return }
        super.keyDown(with: e)
    }
}

final class CanvasView: NSView, NSTextViewDelegate {
    let model: EditorModel
    private var frames: [CGRect] = []
    private var pages: [Int: PageView] = [:]
    private let gap: CGFloat = 18
    private var fitted = false
    private var fitToWidth = true

    // Interaction
    private enum Handle: Equatable { case move, resize(Int, Int), rotate }
    private struct Drag { var page: Int; var start: CGPoint; var handle: Handle?; var element: Element?; var before: EditState; var moved = false }
    private var drag: Drag?
    private var draft: (page: Int, element: Element)?
    private var inkPoints: [CGPoint] = []
    private var hover: (page: Int, rect: CGRect)?
    private var pageImage: (page: Int, item: ImageItem)?
    private var textSelection: (page: Int, selection: PDFSelection)?

    private var editor: InlineEditor?
    private var editorIsField = false
    private static var clipboard: (count: Int, element: Element)?

    init(model: EditorModel) {
        self.model = model
        super.init(frame: CGRect(x: 0, y: 0, width: 600, height: 800))
        model.canvas = self
        registerForDraggedTypes([.fileURL, .png, .tiff])
        setAccessibilityElement(true)
        setAccessibilityRole(.group)
        setAccessibilityLabel("Página del PDF")
    }
    required init?(coder: NSCoder) { fatalError() }
    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }
    override func becomeFirstResponder() -> Bool { true }
    func focus() { window?.makeFirstResponder(self) }

    // MARK: Layout

    func geometry(_ page: Int) -> PageGeometry { PageGeometry(crop: model.state.file.cropBox(page), rotation: model.state.file.rotation(page), zoom: model.zoom) }

    private var viewport: CGRect { enclosingScrollView?.documentVisibleRect ?? bounds }

    func layoutPages() {
        let clip = enclosingScrollView?.contentView.bounds.size ?? bounds.size
        let sizes = (0..<model.pageCount).map { geometry($0).size }
        let width = max(clip.width, (sizes.map(\.width).max() ?? 0) + gap * 2)
        var y = gap
        frames = sizes.map { s in
            defer { y += s.height + gap }
            return CGRect(x: ((width - s.width) / 2).rounded(), y: y.rounded(), width: s.width.rounded(), height: s.height.rounded())
        }
        setFrameSize(CGSize(width: width, height: max(y, clip.height)))
        tile()
        placeEditor()
    }

    /// Keeps views only for the pages near the visible area.
    func tile() {
        let area = viewport.insetBy(dx: 0, dy: -viewport.height * 0.6)
        let wanted = Set(frames.indices.filter { frames[$0].intersects(area) })
        for (i, v) in pages where !wanted.contains(i) && editor?.superview !== v { v.removeFromSuperview(); pages[i] = nil }
        for i in wanted {
            let v = pages[i] ?? {
                let v = PageView(canvas: self)
                v.index = i
                addSubview(v)
                pages[i] = v
                return v
            }()
            if v.frame != frames[i] { v.frame = frames[i]; v.needsDisplay = true }
            if !inLiveZoom { v.requestImage() }
        }
        if let i = frames.indices.min(by: { distance($0) < distance($1) }), i != model.currentPage { DispatchQueue.main.async { if i < self.model.pageCount { self.model.currentPage = i } } }
    }

    private func distance(_ i: Int) -> CGFloat { let y = viewport.minY + viewport.height * 0.4; return frames[i].minY > y ? frames[i].minY - y : max(0, y - frames[i].maxY) }

    func viewportResized() {
        guard let w = enclosingScrollView?.contentView.bounds.width, w > 50, model.pageCount > 0 else { return }
        if fitToWidth { fitWidth() } else { layoutPages() }
        if !fitted { fitted = true; scroll(toPage: 0) }
    }

    func reload(base: Bool) {
        if base {
            pageImage = nil; hover = nil; textSelection = nil
            for (i, v) in pages where i >= model.pageCount { v.removeFromSuperview(); pages[i] = nil }
            for v in pages.values { v.invalidateImage() }
            layoutPages()
        }
        refresh()
    }

    func refresh() { for v in pages.values { v.needsDisplay = true } }

    func scroll(toPage i: Int, rect: CGRect? = nil) {
        guard frames.indices.contains(i), let sv = enclosingScrollView else { return }
        if let rect {
            let r = rect.applying(geometry(i).toView).offsetBy(dx: frames[i].minX, dy: frames[i].minY)
            scrollToVisible(r.insetBy(dx: -60, dy: -viewport.height * 0.3))
        } else {
            sv.contentView.scroll(to: CGPoint(x: viewport.minX, y: min(frames[i].minY - gap, max(0, frame.height - viewport.height))))
            sv.reflectScrolledClipView(sv.contentView)
        }
        tile()
    }

    func visibleCenter(_ page: Int) -> CGPoint? {
        guard frames.indices.contains(page) else { return nil }
        let r = frames[page].intersection(viewport)
        guard !r.isNull, r.height > 40 else { return nil }
        return CGPoint(x: r.midX - frames[page].minX, y: r.midY - frames[page].minY).applying(geometry(page).toView.inverted())
    }

    func paperColor(page: Int, around rect: CGRect) -> RGBA? { pages[page]?.paperColor(around: rect) }

    // MARK: Zoom

    private var inLiveZoom = false

    func setZoom(_ z: CGFloat, anchor: CGPoint? = nil, fit: Bool = false) {
        guard let sv = enclosingScrollView else { return }
        fitToWidth = fit
        let z = min(5, max(0.15, z)), a = anchor ?? CGPoint(x: viewport.midX, y: viewport.midY)
        let page = frames.indices.last { frames[$0].minY <= a.y } ?? 0
        let offset = CGPoint(x: a.x - viewport.minX, y: a.y - viewport.minY)
        let rel = frames.isEmpty ? .zero : CGPoint(x: (a.x - frames[page].minX) / model.zoom, y: (a.y - frames[page].minY) / model.zoom)
        model.zoom = z
        layoutPages()
        guard frames.indices.contains(page) else { return }
        sv.contentView.scroll(to: sv.contentView.constrainBoundsRect(CGRect(origin: CGPoint(x: frames[page].minX + rel.x * z - offset.x, y: frames[page].minY + rel.y * z - offset.y), size: viewport.size)).origin)
        sv.reflectScrolledClipView(sv.contentView)
        tile()
    }

    func fitWidth() {
        guard let w = enclosingScrollView?.contentView.bounds.width, model.pageCount > 0 else { return }
        let widest = (0..<model.pageCount).map { let g = geometry($0); return g.size.width / g.zoom }.max()!
        setZoom(min(2, (w - gap * 2) / widest), fit: true)
    }

    override func magnify(with e: NSEvent) {
        inLiveZoom = e.phase != .ended && e.phase != .cancelled
        setZoom(model.zoom * (1 + e.magnification), anchor: convert(e.locationInWindow, from: nil))
    }

    override func scrollWheel(with e: NSEvent) {
        if e.modifierFlags.contains(.command) { setZoom(model.zoom * (1 + e.scrollingDeltaY * 0.005), anchor: convert(e.locationInWindow, from: nil)) }
        else { super.scrollWheel(with: e) }
    }

    // MARK: Drawing on top of pages

    func drawOverlay(page: Int, in ctx: CGContext) {
        let g = geometry(page), t = g.toView
        ctx.saveGState()
        ctx.clip(to: CGRect(origin: .zero, size: g.size))
        ctx.concatenate(t)
        for e in model.elements(page) where e.id != model.session?.elementID { e.draw(in: ctx) }
        if let d = draft, d.page == page { d.element.draw(in: ctx) }
        if !inkPoints.isEmpty, drag?.page == page {
            ctx.setStrokeColor(model.strokeColor.cgColor); ctx.setLineWidth(model.lineWidth); ctx.setLineCap(.round); ctx.setLineJoin(.round)
            ctx.addPath(Element.smooth(inkPoints)); ctx.strokePath()
        }
        ctx.restoreGState()

        let accent = NSColor.controlAccentColor
        if model.showFind, !model.matches.isEmpty, let p = model.pdf.page(at: page) {
            for (i, m) in model.matches.enumerated() where m.pages.contains(p) {
                ctx.setFillColor((i == model.matchIndex ? NSColor.systemOrange : .systemYellow).withAlphaComponent(0.45).cgColor)
                ctx.fill(m.bounds(for: p).applying(t))
            }
        }
        if let s = textSelection, s.page == page, let p = model.pdf.page(at: page) {
            ctx.setFillColor(NSColor.selectedTextBackgroundColor.withAlphaComponent(0.45).cgColor)
            for l in s.selection.selectionsByLine() { ctx.fill(l.bounds(for: p).applying(t)) }
        }
        if let h = hover, h.page == page, editor == nil {
            let r = h.rect.applying(t).insetBy(dx: -2, dy: -1)
            ctx.setFillColor(accent.withAlphaComponent(0.1).cgColor); ctx.fill(r)
            ctx.setStrokeColor(accent.cgColor); ctx.setLineWidth(1); ctx.setLineDash(phase: 0, lengths: [4, 3]); ctx.stroke(r); ctx.setLineDash(phase: 0, lengths: [])
        }
        if let i = pageImage, i.page == page { drawFrame(Element(.shape(.init(kind: .rectangle, stroke: nil, fill: nil, width: 0)), rect: i.item.rect), t, ctx, rotate: false) }
        if let s = model.selection, s.page == page, let e = model.selectedElement, e.id != model.session?.elementID { drawFrame(e, t, ctx, rotate: true) }
    }

    private func handles(_ e: Element) -> [(Int, Int)] {
        if e.text != nil { return [(-1, -1), (1, -1), (-1, 1), (1, 1), (-1, 0), (1, 0)] }
        return [(-1, -1), (1, -1), (-1, 1), (1, 1), (-1, 0), (1, 0), (0, -1), (0, 1)]
    }

    private func handlePoint(_ e: Element, _ h: (Int, Int), _ t: CGAffineTransform) -> CGPoint {
        CGPoint(x: CGFloat(h.0) * e.size.width / 2, y: CGFloat(h.1) * e.size.height / 2).applying(e.transform).applying(t)
    }

    private func rotatePoint(_ e: Element, _ t: CGAffineTransform) -> CGPoint {
        CGPoint(x: 0, y: e.size.height / 2 + 22 / model.zoom).applying(e.transform).applying(t)
    }

    private func drawFrame(_ e: Element, _ t: CGAffineTransform, _ ctx: CGContext, rotate: Bool) {
        let corners = [(-1, -1), (1, -1), (1, 1), (-1, 1)].map { handlePoint(e, $0, t) }
        ctx.setStrokeColor(NSColor.controlAccentColor.cgColor); ctx.setLineWidth(1.5)
        ctx.addLines(between: corners + [corners[0]])
        let top = handlePoint(e, (0, 1), t), knob = rotatePoint(e, t)
        if rotate { ctx.move(to: top); ctx.addLine(to: knob) }
        ctx.strokePath()
        ctx.setFillColor(.white)
        for h in handles(e) {
            let p = handlePoint(e, h, t), r = CGRect(x: p.x - 4, y: p.y - 4, width: 8, height: 8)
            ctx.addEllipse(in: r)
        }
        if rotate { ctx.addEllipse(in: CGRect(x: knob.x - 5, y: knob.y - 5, width: 10, height: 10)) }
        ctx.drawPath(using: .fillStroke)
    }

    // MARK: Mouse

    private func locate(_ e: NSEvent) -> (page: Int, point: CGPoint, view: CGPoint)? {
        let p = convert(e.locationInWindow, from: nil)
        guard let i = frames.firstIndex(where: { $0.contains(p) }) else { return nil }
        return place(p, i)
    }
    private func place(_ p: CGPoint, _ i: Int) -> (page: Int, point: CGPoint, view: CGPoint) {
        let v = CGPoint(x: p.x - frames[i].minX, y: p.y - frames[i].minY)
        return (i, v.applying(geometry(i).toView.inverted()), v)
    }

    private func handle(at v: CGPoint, of e: Element, page: Int, rotate: Bool) -> Handle? {
        let t = geometry(page).toView
        if rotate { let k = rotatePoint(e, t); if hypot(k.x - v.x, k.y - v.y) < 9 { return .rotate } }
        for h in handles(e) { let p = handlePoint(e, h, t); if hypot(p.x - v.x, p.y - v.y) < 8 { return .resize(h.0, h.1) } }
        return nil
    }

    private func run(at p: CGPoint, page: Int) -> TextRun? {
        model.content(page).runs.filter { $0.rect.insetBy(dx: -2, dy: -1).contains(p) }.min { $0.rect.width * $0.rect.height < $1.rect.width * $1.rect.height }
    }

    /// Topmost image in the page content, leaving out full-page scans and backgrounds.
    private func image(at p: CGPoint, page: Int) -> ImageItem? {
        let box = model.state.file.cropBox(page)
        return model.content(page).images.last { let r = $0.rect.intersection(box); return $0.rect.contains(p) && r.width * r.height < box.width * box.height * 0.85 }
    }

    private func widget(at p: CGPoint, page: Int) -> (Int, PDFAnnotation)? {
        guard let list = model.pdf.page(at: page)?.annotations else { return nil }
        for (i, a) in list.enumerated().reversed() where a.type == "Widget" && a.bounds.contains(p) && !a.isReadOnly { return (i, a) }
        return nil
    }

    override func mouseDown(with e: NSEvent) {
        endEditing()
        focus()
        textSelection = nil; hover = nil
        guard let loc = locate(e) else { model.selection = nil; pageImage = nil; refresh(); return }
        let (page, p, v) = loc
        drag = Drag(page: page, start: p, before: model.state)
        switch model.tool {
        case .select: selectDown(e, page, p, v)
        case .editText:
            drag = nil
            if let el = model.elements(page).last(where: { $0.text != nil && $0.hit(p, slop: 2) }) { editElement(el, page: page) }
            else if let r = run(at: p, page: page) { editRun(r, page: page, at: e) }
        case .addText:
            drag = nil
            if let el = model.elements(page).last(where: { $0.text != nil && $0.hit(p, slop: 2) }) { editElement(el, page: page); return }
            let box = TextBox(string: "", style: model.textStyle), h = box.lineHeight, a = model.uprightAngle(page)
            let off = CGPoint(x: 2, y: 0).applying(CGAffineTransform(rotationAngle: a))
            let el = Element(.text(box), rect: CGRect(x: p.x + off.x - 2, y: p.y + off.y - h / 2, width: 4, height: h), angle: a)
            model.selection = nil
            beginEditing(page: page, element: el, isNew: true)
        case .draw: inkPoints = [p]; model.selection = nil
        default: model.selection = nil
        }
        refresh()
    }

    private func selectDown(_ e: NSEvent, _ page: Int, _ p: CGPoint, _ v: CGPoint) {
        // Handles of the current selection win over anything below them.
        if let s = model.selection, s.page == page, let el = model.selectedElement, let h = handle(at: v, of: el, page: page, rotate: true) {
            drag?.handle = h; drag?.element = el; return
        }
        if let i = pageImage, i.page == page {
            let frame = Element(.shape(.init(kind: .rectangle, stroke: nil, fill: nil, width: 0)), rect: i.item.rect)
            if let h = handle(at: v, of: frame, page: page, rotate: false) { drag?.handle = h; return }
        }
        if let el = model.elements(page).last(where: { $0.hit(p, slop: 4 / model.zoom) }) {
            pageImage = nil
            model.selection = (page, el.id)
            if e.clickCount == 2, el.text != nil { drag = nil; editElement(el, page: page); return }
            drag?.handle = .move; drag?.element = el
            return
        }
        model.selection = nil
        if let w = widget(at: p, page: page) { drag = nil; editField(w.0, w.1, page: page); return }
        if e.clickCount == 2, let r = run(at: p, page: page) { drag = nil; pageImage = nil; editRun(r, page: page, at: e); return }
        if run(at: p, page: page) == nil, let img = image(at: p, page: page) {
            pageImage = (page, img)
            drag?.handle = .move
            return
        }
        pageImage = nil
    }

    override func mouseDragged(with e: NSEvent) {
        guard var d = drag else { return }
        autoscroll(with: e)
        let (_, p, _) = place(convert(e.locationInWindow, from: nil), d.page), shift = e.modifierFlags.contains(.shift)
        if !d.moved, hypot(p.x - d.start.x, p.y - d.start.y) * model.zoom < 3 { return }
        d.moved = true
        defer { drag = d; refresh() }
        switch model.tool {
        case .select:
            if d.element == nil, d.handle != nil, let i = pageImage {
                model.lift(i.item, page: i.page)
                pageImage = nil
                d.before = model.state
                d.element = model.selectedElement
            }
            if let h = d.handle, let el = d.element { model.update(page: d.page, transform(el, h, from: d.start, to: p, free: shift)) }
            else if d.handle == nil, let s = model.pdf.page(at: d.page)?.selection(from: d.start, to: p) { textSelection = (d.page, s) }
        case .draw: inkPoints.append(p)
        case .highlight, .rectangle, .ellipse, .line, .arrow, .whiteout, .redact: draft = (d.page, makeDraft(d.page, d.start, p, shift))
        default: break
        }
    }

    private func transform(_ e: Element, _ h: Handle, from a: CGPoint, to b: CGPoint, free: Bool) -> Element {
        var r = e
        switch h {
        case .move:
            r.center.x += b.x - a.x; r.center.y += b.y - a.y
        case .rotate:
            var angle = atan2(b.y - e.center.y, b.x - e.center.x) - .pi / 2
            let step = CGFloat.pi / 12, snap = (angle / step).rounded() * step
            if free || abs(angle - (angle / (.pi / 2)).rounded() * .pi / 2) < 0.04 { angle = free ? snap : (angle / (.pi / 2)).rounded() * .pi / 2 }
            r.angle = angle
        case .resize(let hx, let hy):
            let q = b.applying(e.transform.inverted())
            var w = hx != 0 ? max(6, CGFloat(hx) * q.x + e.size.width / 2) : e.size.width
            var h = hy != 0 ? max(6, CGFloat(hy) * q.y + e.size.height / 2) : e.size.height
            if case .text(var t) = e.kind {
                if hy == 0 { t.autoWidth = false; h = t.fittingSize(width: w).height }
                else {
                    let s = max(w / e.size.width, h / e.size.height)
                    t.style.size = min(400, max(2, t.style.size * s))
                    w = e.size.width * s
                    let f = t.fittingSize(width: w)
                    w = t.autoWidth ? f.width : w; h = f.height
                }
                r.kind = .text(t)
            } else if hx != 0, hy != 0 {
                var keep = free
                if case .image = e.kind { keep = !free }
                if case .ink = e.kind { keep = !free }
                if keep { let s = max(w / e.size.width, h / e.size.height); w = e.size.width * s; h = e.size.height * s }
            }
            let dy = e.text != nil && hy == 0 ? (e.size.height - h) / 2 : CGFloat(hy) * (h - e.size.height) / 2
            let off = CGPoint(x: CGFloat(hx) * (w - e.size.width) / 2, y: dy).applying(CGAffineTransform(rotationAngle: e.angle))
            r.size = CGSize(width: w, height: h)
            r.center = CGPoint(x: e.center.x + off.x, y: e.center.y + off.y)
        }
        return r
    }

    private func makeDraft(_ page: Int, _ a: CGPoint, _ b0: CGPoint, _ square: Bool) -> Element {
        var b = b0
        let dx = b.x - a.x, dy = b.y - a.y
        if square {
            if model.tool == .line || model.tool == .arrow {
                let s = CGFloat.pi / 4, an = (atan2(dy, dx) / s).rounded() * s, l = hypot(dx, dy)
                b = CGPoint(x: a.x + cos(an) * l, y: a.y + sin(an) * l)
            } else { let m = max(abs(dx), abs(dy)); b = CGPoint(x: a.x + (dx < 0 ? -m : m), y: a.y + (dy < 0 ? -m : m)) }
        }
        let r = CGRect(x: min(a.x, b.x), y: min(a.y, b.y), width: max(1, abs(b.x - a.x)), height: max(1, abs(b.y - a.y)))
        switch model.tool {
        case .highlight:
            // Snap to the lines of text touched; on scans use the rectangle itself.
            let hits = model.content(page).runs.filter { $0.angle == 0 && $0.rect.intersects(r) }.map { run -> CGRect in
                CGRect(x: max(run.rect.minX, r.minX), y: run.rect.minY, width: min(run.rect.maxX, r.maxX) - max(run.rect.minX, r.minX), height: run.rect.height)
            }
            guard let first = hits.first else { return Element(.highlight([CGRect(x: 0, y: 0, width: 1, height: 1)], model.highlightColor), rect: r) }
            let u = hits.dropFirst().reduce(first) { $0.union($1) }
            return Element(.highlight(hits.map { CGRect(x: ($0.minX - u.minX) / u.width, y: ($0.minY - u.minY) / u.height, width: $0.width / u.width, height: $0.height / u.height) }, model.highlightColor), rect: u)
        case .whiteout: return Element(.shape(.init(kind: .rectangle, stroke: nil, fill: RGBA(1, 1, 1), width: 0)), rect: r)
        case .redact: return Element(.shape(.init(kind: .rectangle, stroke: nil, fill: .black, width: 0)), rect: r)
        case .ellipse: return Element(.shape(.init(kind: .ellipse, stroke: model.strokeColor, fill: model.fillColor, width: model.lineWidth)), rect: r)
        case .line, .arrow:
            return Element(.shape(.init(kind: model.tool == .line ? .line : .arrow, stroke: model.strokeColor, fill: nil, width: model.lineWidth,
                                        from: CGPoint(x: a.x <= b.x ? 0 : 1, y: a.y <= b.y ? 0 : 1), to: CGPoint(x: a.x <= b.x ? 1 : 0, y: a.y <= b.y ? 1 : 0))), rect: r)
        default: return Element(.shape(.init(kind: .rectangle, stroke: model.strokeColor, fill: model.fillColor, width: model.lineWidth)), rect: r)
        }
    }

    override func mouseUp(with e: NSEvent) {
        guard let d = drag else { return }
        drag = nil
        let made = draft
        draft = nil
        defer { refresh() }
        if model.tool == .draw {
            let pts = inkPoints
            inkPoints = []
            if let el = Element.ink([pts.count == 1 ? [pts[0], pts[0]] : pts], color: model.strokeColor, width: model.lineWidth) { model.add(el, page: d.page, name: "Dibujar", select: false) }
            return
        }
        if let made {
            if model.tool == .redact { model.redact(CGRect(x: made.element.center.x - made.element.size.width / 2, y: made.element.center.y - made.element.size.height / 2, width: made.element.size.width, height: made.element.size.height), page: d.page) }
            else { model.add(made.element, page: d.page, name: model.tool.title, select: model.tool != .highlight && model.tool != .whiteout) }
            if [.rectangle, .ellipse, .line, .arrow].contains(model.tool) { model.tool = .select }
            return
        }
        if d.moved, let h = d.handle, d.element != nil { model.commit(h == .move ? "Mover" : h == .rotate ? "Girar" : "Cambiar tamaño", from: d.before) }
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .activeInKeyWindow, .inVisibleRect], owner: self))
    }

    override func mouseMoved(with e: NSEvent) {
        let old = hover
        hover = nil
        var cursor = NSCursor.arrow
        if editor == nil, let (page, p, v) = locate(e) {
            switch model.tool {
            case .editText:
                if let r = run(at: p, page: page) { hover = (page, r.rect); cursor = .iBeam }
                else if model.elements(page).contains(where: { $0.text != nil && $0.hit(p, slop: 2) }) { cursor = .iBeam }
            case .addText: cursor = .iBeam
            case .select:
                if let s = model.selection, s.page == page, let el = model.selectedElement, let h = handle(at: v, of: el, page: page, rotate: true) { cursor = h == .rotate ? .openHand : .crosshair }
                else if model.elements(page).contains(where: { $0.hit(p, slop: 4 / model.zoom) }) { cursor = .openHand }
                else if run(at: p, page: page) != nil { cursor = .iBeam }
                else if let i = image(at: p, page: page) { hover = (page, i.rect); cursor = .openHand }
            default: cursor = .crosshair
            }
        }
        cursor.set()
        if old?.page != hover?.page || old?.rect != hover?.rect { refresh() }
    }

    // MARK: Keyboard and clipboard

    override func keyDown(with e: NSEvent) {
        let step: CGFloat = e.modifierFlags.contains(.shift) ? 10 : 1
        switch e.keyCode {
        case 51, 117: delete(nil)
        case 53: model.selection = nil; pageImage = nil; textSelection = nil; model.tool = .select; refresh()
        case 123...126 where model.selection != nil:
            let d: [UInt16: (CGFloat, CGFloat)] = [123: (-1, 0), 124: (1, 0), 125: (0, -1), 126: (0, 1)]
            let (x, y) = d[e.keyCode]!, off = CGPoint(x: x * step, y: y * step).applying(CGAffineTransform(rotationAngle: model.uprightAngle(model.selection!.page)))
            model.modifySelected("Mover", key: "nudge") { $0.center.x += off.x; $0.center.y += off.y }
        default: super.keyDown(with: e)
        }
    }

    @objc func delete(_ sender: Any?) {
        if let i = pageImage { pageImage = nil; model.deleteImage(i.item, page: i.page) } else { model.deleteSelected() }
    }

    @objc func copy(_ sender: Any?) {
        let pb = NSPasteboard.general
        if let e = model.selectedElement {
            pb.clearContents()
            if case .text(let t) = e.kind { pb.setString(t.string, forType: .string) }
            if case .image(let a) = e.kind, let img = a.bitmap(maxSide: 3000) { pb.setData(NSBitmapImageRep(cgImage: img).representation(using: .png, properties: [:]), forType: .png) }
            Self.clipboard = (pb.changeCount, e)
        } else if let s = textSelection?.selection.string { pb.clearContents(); pb.setString(s, forType: .string) }
    }

    @objc func cut(_ sender: Any?) { if model.selectedElement != nil { copy(sender); model.deleteSelected() } }

    @objc func paste(_ sender: Any?) {
        guard model.pageCount > 0 else { return }
        let pb = NSPasteboard.general, page = model.currentPage
        if let c = Self.clipboard, c.count == pb.changeCount {
            var e = c.element
            e.id = UUID()
            if let v = visibleCenter(page), !model.state.file.cropBox(page).insetBy(dx: 20, dy: 20).contains(e.center) { e.center = v } else { e.center.x += 14; e.center.y -= 14 }
            Self.clipboard = (c.count, e)
            model.add(e, page: page, name: "Pegar")
        } else if let urls = pb.readObjects(forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true]) as? [URL], !urls.isEmpty { urls.forEach { model.placeFile($0) } }
        else if let d = pb.data(forType: .png) ?? pb.data(forType: .tiff), let a = ImageAsset(data: d) { model.placeImage(a, name: "Pegar imagen") }
        else if let s = pb.string(forType: .string), !s.isEmpty {
            var box = TextBox(string: s.replacingOccurrences(of: "\r\n", with: "\n"), style: model.textStyle)
            let crop = model.state.file.cropBox(page)
            if box.fittingSize(width: 0).width > crop.width * 0.8 { box.autoWidth = false }
            let size = box.fittingSize(width: crop.width * 0.7), c = visibleCenter(page) ?? CGPoint(x: crop.midX, y: crop.midY)
            model.tool = .select
            model.add(Element(.text(box), rect: CGRect(x: c.x - size.width / 2, y: c.y - size.height / 2, width: size.width, height: size.height), angle: model.uprightAngle(page)), page: page, name: "Pegar texto")
        }
    }

    override func menu(for e: NSEvent) -> NSMenu? {
        guard let (page, p, _) = locate(e) else { return nil }
        if let el = model.elements(page).last(where: { $0.hit(p, slop: 4) }) { pageImage = nil; model.selection = (page, el.id) }
        else if let i = image(at: p, page: page) { model.selection = nil; pageImage = (page, i); refresh() }
        let m = NSMenu()
        if let el = model.selectedElement {
            m.addItem(withTitle: "Copiar", action: #selector(copy(_:)), keyEquivalent: "")
            m.addItem(withTitle: "Duplicar", action: #selector(duplicateObject), keyEquivalent: "")
            if case .image = el.kind { m.addItem(withTitle: "Quitar fondo", action: #selector(removeBackground), keyEquivalent: "") }
            m.addItem(.separator())
            m.addItem(withTitle: "Traer al frente", action: #selector(bringFront), keyEquivalent: "")
            m.addItem(withTitle: "Enviar atrás", action: #selector(sendBack), keyEquivalent: "")
            m.addItem(.separator())
        } else { m.addItem(withTitle: "Pegar", action: #selector(paste(_:)), keyEquivalent: "") }
        if model.selectedElement != nil || pageImage != nil { m.addItem(withTitle: "Eliminar", action: #selector(delete(_:)), keyEquivalent: "") }
        return m
    }
    @objc func duplicateObject() { model.duplicateSelected() }
    @objc func removeBackground() { model.removeBackground() }
    @objc func bringFront() { model.arrange(front: true) }
    @objc func sendBack() { model.arrange(front: false) }

    // MARK: Drag and drop

    override func draggingEntered(_ s: NSDraggingInfo) -> NSDragOperation { .copy }
    override func performDragOperation(_ s: NSDraggingInfo) -> Bool {
        let p = convert(s.draggingLocation, from: nil)
        let i = frames.firstIndex { $0.contains(p) } ?? model.currentPage, pb = s.draggingPasteboard
        guard frames.indices.contains(i) else { return false }
        let at = place(p, i).point
        if let urls = pb.readObjects(forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true]) as? [URL], !urls.isEmpty {
            let pdfs = urls.filter { $0.pathExtension.lowercased() == "pdf" }
            if !pdfs.isEmpty { model.insert(files: pdfs, at: i + 1) }
            for u in urls where !pdfs.contains(u) { model.placeFile(u, page: i, at: at) }
            return true
        }
        guard let d = pb.data(forType: .png) ?? pb.data(forType: .tiff), let a = ImageAsset(data: d) else { return false }
        model.placeImage(a, page: i, at: at)
        return true
    }

    // MARK: Text editing

    func toolChanged() { endEditing(); pageImage = nil; hover = nil; textSelection = nil; if model.tool != .select { model.selection = nil }; refresh() }

    private func editRun(_ r: TextRun, page: Int, at e: NSEvent) {
        let s = model.style(of: r)
        model.selection = nil
        model.textStyle = s
        model.session = TextSession(page: page, run: r, original: s)
        openEditor(text: model.displayText(r, page: page), page: page, background: paperColor(page: page, around: r.rect) ?? RGBA(1, 1, 1))
        editor?.mouseDownToPlaceCaret(e)
    }

    private func editElement(_ el: Element, page: Int) { beginEditing(page: page, element: el, isNew: false) }

    private var editedElement: Element?

    private func beginEditing(page: Int, element: Element, isNew: Bool) {
        guard let t = element.text else { return }
        editedElement = element
        model.textStyle = t.style
        model.session = TextSession(page: page, elementID: element.id, original: t.style, isNew: isNew)
        openEditor(text: t.string, page: page, background: nil)
        if !isNew { editor?.selectAll(nil) }
    }

    private func openEditor(text: String, page: Int, background: RGBA?) {
        guard let host = pages[page] else { return }
        let ed = InlineEditor(frame: .zero)
        ed.isRichText = false
        ed.textContainerInset = .zero
        ed.textContainer?.lineFragmentPadding = 0
        ed.isAutomaticQuoteSubstitutionEnabled = false
        ed.isAutomaticDashSubstitutionEnabled = false
        ed.isAutomaticTextReplacementEnabled = false
        ed.isAutomaticSpellingCorrectionEnabled = false
        ed.allowsUndo = true
        ed.drawsBackground = background != nil
        if let background { ed.backgroundColor = background.nsColor }
        ed.singleLine = model.session?.run != nil
        ed.string = text
        ed.delegate = self
        ed.onCommit = { [weak self] in self?.endEditing(); self?.focus() }
        ed.onCancel = { [weak self] in self?.cancelEditing(); self?.focus() }
        ed.wantsLayer = true
        ed.layer?.borderColor = NSColor.controlAccentColor.cgColor
        ed.layer?.borderWidth = 1
        ed.setAccessibilityLabel("Editor de texto")
        host.addSubview(ed)
        editor = ed
        restyleEditor()
        window?.makeFirstResponder(ed)
        refresh()
    }

    func restyleEditor() {
        guard let ed = editor, !editorIsField else { return }
        let s = model.textStyle, all = NSRange(location: 0, length: (ed.string as NSString).length)
        let para = NSMutableParagraphStyle()
        para.alignment = s.alignment
        let attrs: [NSAttributedString.Key: Any] = [.font: s.font(scale: model.zoom), .foregroundColor: s.color.nsColor, .paragraphStyle: para]
        ed.textStorage?.setAttributes(attrs, range: all)
        ed.typingAttributes = attrs
        ed.defaultParagraphStyle = para
        ed.insertionPointColor = s.color.r + s.color.g + s.color.b > 2.4 && ed.backgroundColor == .white ? .black : s.color.nsColor
        placeEditor()
    }

    func textDidChange(_ n: Notification) { placeEditor() }
    func textDidEndEditing(_ n: Notification) {
        // Clicking a style control must not close the editor; the canvas closes it on click.
    }

    private func placeEditor() {
        guard let ed = editor, let s = model.session, let lm = ed.layoutManager, let tc = ed.textContainer, s.page < model.pageCount else { return }
        let g = geometry(s.page), t = g.toView
        var fixed: CGFloat?
        if let el = editedElement, let box = el.text, !box.autoWidth { fixed = el.size.width * g.zoom }
        ed.isHorizontallyResizable = false; ed.isVerticallyResizable = false
        tc.widthTracksTextView = false
        tc.size = CGSize(width: fixed ?? 100_000, height: 100_000)
        lm.ensureLayout(for: tc)
        let font = model.textStyle.font(scale: g.zoom), used = lm.usedRect(for: tc)
        var w = fixed ?? 0
        if fixed == nil {
            // Unlimited containers put centered text far away: measure lines alone.
            for line in ed.string.components(separatedBy: "\n") { w = max(w, (line as NSString).size(withAttributes: [.font: font]).width) }
            w = ceil(w) + 3
            tc.size = CGSize(width: w, height: 100_000)
        }
        let h = max(used.height, lm.defaultLineHeight(for: font))
        var origin: CGPoint
        if let r = s.run {
            let b = r.baseline.applying(t)
            origin = CGPoint(x: b.x, y: b.y - font.ascender)
        } else if let el = editedElement {
            let top = CGPoint(x: -el.size.width / 2, y: el.size.height / 2).applying(el.transform).applying(t)
            origin = top
            if fixed == nil {
                if model.textStyle.alignment == .center { origin.x -= (w - el.size.width * g.zoom) / 2 }
                if model.textStyle.alignment == .right { origin.x -= w - el.size.width * g.zoom }
            }
        } else { return }
        let minW: CGFloat = s.run.map { max(w, $0.rect.applying(t).width + 3) } ?? w
        ed.frame = CGRect(x: origin.x, y: origin.y, width: max(minW, 6), height: h)
        ed.needsDisplay = true
    }

    func cancelEditing() {
        guard let ed = editor else { return }
        editor = nil; editedElement = nil; editorIsField = false
        ed.removeFromSuperview()
        model.session = nil
        refresh()
    }

    func endEditing() {
        if editorIsField { commitField(); return }
        guard let ed = editor, let s = model.session else { return }
        let text = ed.string, element = editedElement, style = model.textStyle
        cancelEditing()
        if let r = s.run {
            let restyled = style != s.original
            guard restyled || text != model.displayText(r, page: s.page) else { return }
            model.perform("Editar texto", base: true) { model.replace(r, page: s.page, with: text, style: style, styleChanged: restyled, in: &$0) }
        } else if var el = element, case .text(var t) = el.kind {
            let empty = text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
            if empty {
                if !s.isNew { model.selection = (s.page, el.id); model.deleteSelected() }
                return
            }
            guard s.isNew || t.string != text || t.style != style else { return }
            t.string = text; t.style = style
            el.kind = .text(t)
            el.refit()
            if s.isNew { model.add(el, page: s.page, name: "Añadir texto", select: false) }
            else { model.selection = (s.page, el.id); model.modifySelected("Editar texto") { $0 = el } }
        }
    }

    // MARK: Form fields

    private var field: (index: Int, page: Int, original: String)?

    private func editField(_ index: Int, _ a: PDFAnnotation, page: Int) {
        switch a.widgetFieldType {
        case .button where a.widgetControlType != .pushButtonControl:
            let on = a.buttonWidgetState == .onState
            model.setField(page: page, widget: index) { $0.buttonWidgetState = on ? .offState : .onState }
        case .choice:
            let menu = NSMenu()
            for o in a.choices ?? [] {
                let item = NSMenuItem(title: o, action: #selector(pickChoice(_:)), keyEquivalent: "")
                item.representedObject = o
                item.target = self
                item.state = o == a.widgetStringValue ? .on : .off
                menu.addItem(item)
            }
            field = (index, page, "")
            let r = a.bounds.applying(geometry(page).toView).offsetBy(dx: frames[page].minX, dy: frames[page].minY)
            menu.popUp(positioning: nil, at: CGPoint(x: r.minX, y: r.maxY), in: self)
        case .text:
            guard let host = pages[page] else { return }
            let ed = InlineEditor(frame: a.bounds.applying(geometry(page).toView))
            ed.isRichText = false
            ed.singleLine = !a.isMultiline
            ed.font = .systemFont(ofSize: a.isMultiline ? 12 * model.zoom : min(ed.frame.height * 0.65, 14 * model.zoom))
            ed.textColor = .black; ed.backgroundColor = NSColor(srgbRed: 0.92, green: 0.96, blue: 1, alpha: 1); ed.insertionPointColor = .black
            ed.string = a.widgetStringValue ?? ""
            ed.onCommit = { [weak self] in self?.endEditing(); self?.focus() }
            ed.onCancel = { [weak self] in self?.field = nil; self?.cancelEditing(); self?.focus() }
            host.addSubview(ed)
            editor = ed; editorIsField = true
            field = (index, page, ed.string)
            window?.makeFirstResponder(ed)
        default: break
        }
    }

    @objc private func pickChoice(_ item: NSMenuItem) {
        guard let f = field, let v = item.representedObject as? String else { return }
        field = nil
        model.setField(page: f.page, widget: f.index) { $0.widgetStringValue = v }
    }

    private func commitField() {
        guard let ed = editor, let f = field else { return }
        let text = ed.string
        field = nil
        cancelEditing()
        if text != f.original { model.setField(page: f.page, widget: f.index) { $0.widgetStringValue = text } }
    }
}

extension NSTextView {
    /// Puts the caret where the opening click happened.
    func mouseDownToPlaceCaret(_ e: NSEvent) {
        let i = characterIndexForInsertion(at: convert(e.locationInWindow, from: nil))
        setSelectedRange(NSRange(location: min(i, (string as NSString).length), length: 0))
    }
}

final class CanvasScrollView: NSScrollView {
    let canvas: CanvasView
    init(model: EditorModel) {
        canvas = CanvasView(model: model)
        super.init(frame: .zero)
        documentView = canvas
        hasVerticalScroller = true; hasHorizontalScroller = true
        autohidesScrollers = true
        drawsBackground = true
        backgroundColor = .underPageBackgroundColor
        contentView.postsBoundsChangedNotifications = true
        NotificationCenter.default.addObserver(self, selector: #selector(scrolled), name: NSView.boundsDidChangeNotification, object: contentView)
        contentView.postsFrameChangedNotifications = true
        NotificationCenter.default.addObserver(self, selector: #selector(resized), name: NSView.frameDidChangeNotification, object: contentView)
    }
    required init?(coder: NSCoder) { fatalError() }
    @objc private func scrolled() { canvas.tile() }
    // Scrollers that take up room change this size without a layout pass of the scroll view.
    @objc private func resized() {
        guard contentView.frame.size != lastSize, !resizing else { return }
        resizing = true
        lastSize = contentView.frame.size
        canvas.viewportResized()
        resizing = false
    }
    private var lastSize = CGSize.zero, resizing = false
    override func layout() { super.layout(); resized() }
}
