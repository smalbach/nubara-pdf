import AppKit
import PDFCore
import PDFKit
import SwiftUI

enum Tool: String, CaseIterable, Identifiable {
    case select, editText, addText, highlight, draw, rectangle, ellipse, line, arrow, whiteout, redact
    var id: String { rawValue }

    var title: String {
        switch self {
        case .select: "Seleccionar"
        case .editText: "Editar texto"
        case .addText: "Añadir texto"
        case .highlight: "Resaltar"
        case .draw: "Dibujar"
        case .rectangle: "Rectángulo"
        case .ellipse: "Elipse"
        case .line: "Línea"
        case .arrow: "Flecha"
        case .whiteout: "Corrector"
        case .redact: "Censurar"
        }
    }
    var icon: String {
        switch self {
        case .select: "cursorarrow"
        case .editText: "character.cursor.ibeam"
        case .addText: "textformat"
        case .highlight: "highlighter"
        case .draw: "pencil.tip"
        case .rectangle: "rectangle"
        case .ellipse: "circle"
        case .line: "line.diagonal"
        case .arrow: "arrow.up.right"
        case .whiteout: "eraser"
        case .redact: "rectangle.fill"
        }
    }
    var hint: String {
        switch self {
        case .select: "Haz clic en un objeto o imagen para moverlo. Doble clic en un texto para cambiarlo. Arrastra para copiar texto."
        case .editText: "Haz clic en cualquier texto del PDF para cambiarlo. Vacíalo para borrarlo."
        case .addText: "Haz clic donde quieras escribir."
        case .highlight: "Arrastra sobre el texto que quieras resaltar."
        case .draw: "Dibuja a mano alzada sobre la página."
        case .rectangle, .ellipse, .line, .arrow: "Arrastra para dibujar. Mayúsculas mantiene la proporción."
        case .whiteout: "Arrastra para tapar una zona en blanco. El contenido sigue debajo: para eliminarlo usa Censurar."
        case .redact: "Arrastra sobre la zona: el texto y los píxeles de imagen se eliminan de verdad."
        }
    }
}

struct EditState {
    var file: PDFFile
    /// Added objects by page object id, so they follow their page when it moves.
    var elements: [Int: [Element]] = [:]
}

/// What is being typed right now.
struct TextSession {
    var page: Int
    var run: TextRun?
    var elementID: UUID?
    var original: TextStyle
    var isNew = false
}

@MainActor
final class EditorModel: ObservableObject {
    private(set) var state: EditState
    weak var canvas: CanvasView?
    weak var undoManager: UndoManager?
    let renderer = Renderer()
    /// Password the saved file will need, if any.
    var password: String?

    @Published var tool = Tool.select { didSet { if tool != oldValue { canvas?.toolChanged() } } }
    @Published private(set) var pageIDs: [Int] = []
    @Published var pageSelection = Set<Int>()
    @Published private(set) var thumbVersion: [Int: Int] = [:]
    @Published var currentPage = 0
    @Published var zoom: CGFloat = 1
    @Published var selection: (page: Int, element: UUID)? { didSet { canvas?.refresh() } }
    @Published var session: TextSession?
    @Published var notice: String?

    @Published var textStyle = TextStyle()
    @Published var strokeColor = RGBA(0.85, 0.1, 0.1)
    @Published var fillColor: RGBA?
    @Published var lineWidth: CGFloat = 2
    @Published var highlightColor = RGBA(1, 0.92, 0.23)

    @Published var showFind = false
    @Published var query = "" { didSet { if query != oldValue { runSearch() } } }
    @Published var replacement = ""
    @Published private(set) var matches: [PDFSelection] = []
    @Published private(set) var matchIndex = 0
    @Published var showSignatures = false

    private var contents: [Int: PageContent] = [:]
    private var cachedDoc: PDFDocument?
    private var lastKey: (String, Date)?

    init(file: PDFFile) {
        state = EditState(file: file)
        pageIDs = file.pages
        renderer.load(file.data())
    }

    // MARK: Access

    var pageCount: Int { state.file.pageCount }
    func elements(_ page: Int) -> [Element] { state.elements[state.file.pages[page]] ?? [] }

    func content(_ page: Int) -> PageContent {
        let id = state.file.pages[page]
        if let c = contents[id] { return c }
        let c = state.file.content(ofPage: page)
        contents[id] = c
        return c
    }

    /// PDFKit's view of the current file, for search, selection and forms. Added objects are not in it.
    var pdf: PDFDocument {
        if let d = cachedDoc { return d }
        let d = PDFDocument(data: state.file.data()) ?? PDFDocument()
        cachedDoc = d
        return d
    }

    var selectedElement: Element? {
        guard let s = selection, s.page < pageCount else { return nil }
        return elements(s.page).first { $0.id == s.element }
    }

    // MARK: Changes and undo

    /// Runs an edit and records it for undo. Repeated edits with the same key join into one step.
    func perform(_ name: String, base: Bool = false, key: String? = nil, _ body: (inout EditState) -> Void) {
        // Work on a copy: the edit may read the model while it runs.
        let old = state
        var new = state
        body(&new)
        state = new
        let joins = key != nil && lastKey?.0 == key && Date().timeIntervalSince(lastKey!.1) < 1
        lastKey = key.map { ($0, Date()) }
        if !joins { register(old, name, base: base) }
        changed(base: base)
    }

    /// Live change while dragging; `commit` records the whole gesture.
    func update(page: Int, _ element: Element) {
        let id = state.file.pages[page]
        guard let i = state.elements[id]?.firstIndex(where: { $0.id == element.id }) else { return }
        state.elements[id]![i] = element
        canvas?.refresh()
    }

    func commit(_ name: String, from old: EditState) {
        lastKey = nil
        register(old, name, base: false)
        changed(base: false)
    }

    private func register(_ old: EditState, _ name: String, base: Bool) {
        undoManager?.registerUndo(withTarget: self) { m in
            let now = m.state
            m.canvas?.cancelEditing()
            m.state = old
            m.register(now, name, base: base)
            m.changed(base: base)
        }
        undoManager?.setActionName(name)
    }

    private func changed(base: Bool) {
        if base {
            contents = [:]
            cachedDoc = nil
            renderer.load(state.file.data())
            if pageIDs != state.file.pages { pageIDs = state.file.pages }
            pageSelection.formIntersection(pageIDs)
            currentPage = min(currentPage, max(0, pageCount - 1))
            if !query.isEmpty { runSearch(jump: false) }
        }
        if let s = selection, s.page >= pageCount || !elements(s.page).contains(where: { $0.id == s.element }) { selection = nil }
        for id in pageIDs where base || state.elements[id] != nil || thumbVersion[id] != nil { thumbVersion[id, default: 0] += 1 }
        canvas?.reload(base: base)
    }

    // MARK: Objects

    func add(_ e: Element, page: Int, name: String, select: Bool = true) {
        perform(name) { $0.elements[$0.file.pages[page], default: []].append(e) }
        if select { selection = (page, e.id) }
    }

    func modifySelected(_ name: String, key: String? = nil, _ body: (inout Element) -> Void) {
        guard let s = selection, var e = selectedElement else { return }
        body(&e)
        perform(name, key: key.map { "\($0)-\(e.id)" }) { st in
            let id = st.file.pages[s.page]
            if let i = st.elements[id]?.firstIndex(where: { $0.id == e.id }) { st.elements[id]![i] = e }
        }
    }

    func deleteSelected() {
        guard let s = selection else { return }
        selection = nil
        perform("Eliminar objeto") { $0.elements[$0.file.pages[s.page]]?.removeAll { $0.id == s.element } }
    }

    func duplicateSelected() {
        guard let s = selection, var e = selectedElement else { return }
        e.id = UUID(); e.center.x += 12; e.center.y -= 12
        add(e, page: s.page, name: "Duplicar objeto")
    }

    func arrange(front: Bool) {
        guard let s = selection, let e = selectedElement else { return }
        perform("Ordenar") { st in
            let id = st.file.pages[s.page]
            st.elements[id]?.removeAll { $0.id == e.id }
            let end = st.elements[id]?.count ?? 0
            st.elements[id]?.insert(e, at: front ? end : 0)
        }
    }

    /// Angle that makes new objects look upright on a rotated page.
    func uprightAngle(_ page: Int) -> CGFloat { CGFloat(state.file.rotation(page)) * .pi / 180 }

    func placeImage(_ asset: ImageAsset, page: Int? = nil, at point: CGPoint? = nil, maxWidth: CGFloat? = nil, name: String = "Añadir imagen") {
        canvas?.endEditing()
        let page = page ?? currentPage
        let box = state.file.cropBox(page), limit = maxWidth ?? min(box.width, box.height) * 0.5
        // Pixels are shown at 72 dpi at most, and never larger than half the page.
        let s = min(limit / asset.size.width, box.height * 0.6 / asset.size.height, maxWidth == nil ? 1 : .infinity)
        let size = CGSize(width: asset.size.width * s, height: asset.size.height * s)
        let c = point ?? canvas?.visibleCenter(page) ?? CGPoint(x: box.midX, y: box.midY)
        tool = .select
        add(Element(.image(asset), rect: CGRect(x: c.x - size.width / 2, y: c.y - size.height / 2, width: size.width, height: size.height), angle: uprightAngle(page)), page: page, name: name)
        canvas?.focus()
    }

    func chooseImage() {
        let p = NSOpenPanel()
        p.allowedContentTypes = [.image]
        p.allowsMultipleSelection = true
        p.message = "Elige una o varias imágenes para colocarlas en la página"
        guard p.runModal() == .OK else { return }
        for url in p.urls { placeFile(url) }
    }

    @discardableResult func placeFile(_ url: URL, page: Int? = nil, at point: CGPoint? = nil) -> Bool {
        guard let d = try? Data(contentsOf: url), let a = ImageAsset(data: d) else { fail("No se pudo abrir la imagen “\(url.lastPathComponent)”."); return false }
        placeImage(a, page: page, at: point)
        return true
    }

    func removeBackground() {
        guard let e = selectedElement, case .image(let a) = e.kind else { return }
        guard let b = BackgroundRemover.run(a) else { fail("No se encontró un trazo que conservar en la imagen."); return }
        modifySelected("Quitar fondo") {
            $0.kind = .image(b)
            $0.size.height = $0.size.width * b.size.height / b.size.width
        }
    }

    // MARK: Page content

    /// Takes an image out of the page content and turns it into a movable object.
    func lift(_ item: ImageItem, page: Int) {
        guard let a = ImageAsset(data: state.file.extractImage(item)) else { return }
        let e = Element(.image(a), rect: item.rect)
        perform("Mover imagen", base: true) {
            $0.file.removeImages([item], page: page)
            $0.elements[$0.file.pages[page], default: []].insert(e, at: 0)
        }
        selection = (page, e.id)
    }

    func deleteImage(_ item: ImageItem, page: Int) { perform("Eliminar imagen", base: true) { $0.file.removeImages([item], page: page) } }

    func style(of run: TextRun) -> TextStyle {
        TextStyle(fontName: FontMatcher.font(named: run.fontName, size: run.fontSize).fontName, size: (run.fontSize * 10).rounded() / 10, color: run.color)
    }

    func displayText(_ run: TextRun, page: Int) -> String {
        guard run.hasUnknownText else { return run.text }
        return pdf.page(at: page)?.selection(for: run.rect)?.string?.trimmingCharacters(in: .newlines) ?? run.text
    }

    func replace(_ run: TextRun, page: Int, with text: String, style new: TextStyle, styleChanged: Bool, in st: inout EditState) {
        if text.trimmingCharacters(in: .whitespaces).isEmpty { st.file.removeText([run], page: page); return }
        if !styleChanged, !run.isInvisible, !run.hasUnknownText, !text.contains("\n"), st.file.replaceText(run, with: text, page: page) { return }
        st.file.removeText([run], page: page)
        var box = TextBox(string: text, style: new)
        if run.isInvisible { box.background = canvas?.paperColor(page: page, around: run.rect) ?? RGBA(1, 1, 1) }
        let size = box.fittingSize(width: 0), a = run.angle * .pi / 180
        // Keep the baseline: from its start, go to the center of the box in the direction of the text.
        let off = CGPoint(x: size.width / 2, y: box.ascent - size.height / 2).applying(CGAffineTransform(rotationAngle: a))
        let c = CGPoint(x: run.baseline.x + off.x, y: run.baseline.y + off.y)
        st.elements[st.file.pages[page], default: []].append(Element(.text(box), rect: CGRect(x: c.x - size.width / 2, y: c.y - size.height / 2, width: size.width, height: size.height), angle: a))
    }

    func redact(_ rect: CGRect, page: Int) {
        perform("Censurar", base: true) { st in
            st.file.redact(rect, page: page)
            let id = st.file.pages[page]
            // Objects added in this session lose what is under the mark too.
            st.elements[id]?.removeAll { rect.contains($0.center) }
            st.elements[id, default: []].append(Element(.shape(.init(kind: .rectangle, stroke: nil, fill: .black, width: 0)), rect: rect))
        }
    }

    // MARK: Style of whatever is active

    var activeText: TextStyle { session != nil ? textStyle : selectedElement?.text?.style ?? textStyle }

    func setText(_ body: (inout TextStyle) -> Void) {
        var s = activeText
        body(&s)
        s.size = min(400, max(2, s.size))
        textStyle = s
        if session != nil { canvas?.restyleEditor(); return }
        if selectedElement?.text != nil {
            modifySelected("Formato de texto", key: "text") { e in
                guard case .text(var t) = e.kind else { return }
                t.style = s
                e.kind = .text(t)
                e.refit()
            }
        }
    }

    var activeStroke: RGBA? {
        switch selectedElement?.kind {
        case .shape(let s): s.stroke
        case .ink(let i): i.color
        default: strokeColor
        }
    }
    var activeFill: RGBA? { if case .shape(let s)? = selectedElement?.kind { return s.fill }; return fillColor }
    var activeWidth: CGFloat {
        switch selectedElement?.kind {
        case .shape(let s): s.width
        case .ink(let i): i.width
        default: lineWidth
        }
    }
    var activeHighlight: RGBA { if case .highlight(_, let c)? = selectedElement?.kind { return c }; return highlightColor }

    func setStroke(_ c: RGBA) {
        strokeColor = c
        modifySelected("Color", key: "stroke") {
            if case .shape(var s) = $0.kind { s.stroke = c; if s.width == 0 { s.width = 1 }; $0.kind = .shape(s) }
            if case .ink(var i) = $0.kind { i.color = c; $0.kind = .ink(i) }
        }
    }
    func setFill(_ c: RGBA?) {
        fillColor = c
        modifySelected("Relleno", key: "fill") { if case .shape(var s) = $0.kind { s.fill = c; $0.kind = .shape(s) } }
    }
    func setWidth(_ w: CGFloat) {
        lineWidth = w
        modifySelected("Grosor", key: "width") {
            if case .shape(var s) = $0.kind { s.width = w; $0.kind = .shape(s) }
            if case .ink(var i) = $0.kind { i.width = w; $0.kind = .ink(i) }
        }
    }
    func setHighlight(_ c: RGBA) {
        highlightColor = c
        modifySelected("Color", key: "highlight") { if case .highlight(let r, _) = $0.kind { $0.kind = .highlight(r, c) } }
    }

    // MARK: Pages

    /// Selected pages, or the current one.
    var targetPages: IndexSet {
        let s = IndexSet(pageIDs.indices.filter { pageSelection.contains(pageIDs[$0]) })
        return s.isEmpty && pageCount > 0 ? [currentPage] : s
    }

    func deletePages(_ set: IndexSet? = nil) {
        canvas?.endEditing()
        let set = set ?? targetPages
        guard set.count < pageCount else { fail("Un PDF necesita al menos una página. No se pueden eliminar todas."); return }
        perform(set.count == 1 ? "Eliminar página" : "Eliminar páginas", base: true) { st in
            for i in set { st.elements[st.file.pages[i]] = nil }
            st.file.deletePages(set)
        }
    }

    func movePages(_ set: IndexSet, to: Int) { canvas?.endEditing(); perform("Mover páginas", base: true) { $0.file.movePages(set, to: to) } }
    func rotatePages(_ degrees: Int) { canvas?.endEditing(); let t = targetPages; perform("Girar páginas", base: true) { $0.file.rotatePages(t, by: degrees) } }

    func duplicatePages() {
        canvas?.endEditing()
        let t = targetPages
        perform("Duplicar páginas", base: true) { st in
            let copy = st.file, at = t.last! + 1
            st.file.insertPages(from: copy, t, at: at)
            for (n, i) in t.enumerated() {
                st.elements[st.file.pages[at + n]] = st.elements[copy.pages[i]]?.map { var e = $0; e.id = UUID(); return e }
            }
        }
    }

    func insertBlank() {
        canvas?.endEditing()
        let at = (targetPages.last ?? -1) + 1
        let size = pageCount > 0 ? state.file.cropBox(max(0, at - 1)).size : CGSize(width: 595, height: 842)
        perform("Insertar página", base: true) { $0.file.insertBlankPage(size: size, at: at) }
        canvas?.scroll(toPage: at)
    }

    func insertFromFiles() {
        let p = NSOpenPanel()
        p.allowedContentTypes = [.pdf, .image]
        p.allowsMultipleSelection = true
        p.message = "Elige los PDF o imágenes que quieras insertar como páginas"
        guard p.runModal() == .OK else { return }
        insert(files: p.urls, at: (targetPages.last ?? -1) + 1)
    }

    func insert(files: [URL], at index: Int) {
        canvas?.endEditing()
        var parts: [PDFFile] = []
        for url in files {
            do {
                let d = try Data(contentsOf: url)
                if d.prefix(1024).range(of: Data("%PDF-".utf8)) != nil { parts.append(try PDFFile(data: d)) }
                else if let a = ImageAsset(data: d) { parts.append(try PDFFile(data: Self.page(for: a))) }
                else { fail("“\(url.lastPathComponent)” no es un PDF ni una imagen.") }
            } catch { fail("No se pudo insertar “\(url.lastPathComponent)”. \(error.localizedDescription)") }
        }
        guard !parts.isEmpty else { return }
        perform("Insertar páginas", base: true) { st in
            var at = index
            for f in parts { st.file.insertPages(from: f, IndexSet(0..<f.pageCount), at: at); at += f.pageCount }
        }
        canvas?.scroll(toPage: index)
    }

    /// An A4 page with the image fitted inside.
    static func page(for a: ImageAsset) -> Data {
        let wide = a.size.width > a.size.height
        let size = wide ? CGSize(width: 842, height: 595) : CGSize(width: 595, height: 842)
        let s = min(size.width / a.size.width, size.height / a.size.height), w = a.size.width * s, h = a.size.height * s
        return pdf(box: CGRect(origin: .zero, size: size)) { a.draw(in: $0, rect: CGRect(x: (size.width - w) / 2, y: (size.height - h) / 2, width: w, height: h)) }
    }

    static func pdf(box: CGRect, _ draw: (CGContext) -> Void) -> Data {
        let data = NSMutableData()
        var box = box
        let ctx = CGContext(consumer: CGDataConsumer(data: data)!, mediaBox: &box, nil)!
        ctx.beginPDFPage(nil)
        draw(ctx)
        ctx.endPDFPage()
        ctx.closePDF()
        return data as Data
    }

    func extractPages() {
        canvas?.endEditing()
        let p = NSSavePanel()
        p.allowedContentTypes = [.pdf]
        p.nameFieldStringValue = "Páginas extraídas.pdf"
        guard p.runModal() == .OK, let url = p.url else { return }
        do { try baked().extracting(targetPages).data().write(to: url) } catch { fail(error.localizedDescription) }
    }

    func exportImages() {
        canvas?.endEditing()
        let p = NSOpenPanel()
        p.canChooseDirectories = true; p.canChooseFiles = false; p.canCreateDirectories = true
        p.prompt = "Exportar"
        p.message = "Carpeta donde guardar cada página seleccionada como PNG"
        guard p.runModal() == .OK, let dir = p.url else { return }
        do {
            guard let doc = PDFDocument(data: try baked().data()) else { return }
            for i in targetPages {
                guard let img = doc.page(at: i).flatMap({ Renderer.image($0, scale: 200 / 72) }),
                      let png = NSBitmapImageRep(cgImage: img).representation(using: .png, properties: [:]) else { continue }
                var url = dir.appendingPathComponent("Página \(i + 1).png"), n = 2
                while FileManager.default.fileExists(atPath: url.path) { url = dir.appendingPathComponent("Página \(i + 1) (\(n)).png"); n += 1 }
                try png.write(to: url)
            }
        } catch { fail(error.localizedDescription) }
    }

    // MARK: Forms

    func setField(page: Int, widget index: Int, _ body: (PDFAnnotation) -> Void) {
        guard let doc = PDFDocument(data: state.file.data()), let p = doc.page(at: page), index < p.annotations.count else { return }
        body(p.annotations[index])
        guard let file = try? PDFFile(normalizing: doc), file.pageCount == pageCount else { fail("No se pudo rellenar el campo."); return }
        perform("Rellenar campo", base: true) { st in
            // PDFKit renumbers objects, so carry the added objects over by position.
            var moved: [Int: [Element]] = [:]
            for (i, id) in st.file.pages.enumerated() { moved[file.pages[i]] = st.elements[id] }
            st = EditState(file: file, elements: moved)
        }
    }

    // MARK: Search

    private func runSearch(jump: Bool = true) {
        matches = query.isEmpty ? [] : pdf.findString(query, withOptions: [.caseInsensitive, .diacriticInsensitive])
        matchIndex = jump ? 0 : min(matchIndex, max(0, matches.count - 1))
        if jump { showMatch() } else { canvas?.refresh() }
    }

    func stepMatch(_ d: Int) {
        guard !matches.isEmpty else { return }
        matchIndex = (matchIndex + d + matches.count) % matches.count
        showMatch()
    }

    private func showMatch() {
        canvas?.refresh()
        guard matchIndex < matches.count, let p = matches[matchIndex].pages.first else { return }
        let i = pdf.index(for: p)
        guard i != NSNotFound else { return }
        canvas?.scroll(toPage: i, rect: matches[matchIndex].bounds(for: p))
    }

    func closeFind() { showFind = false; query = ""; canvas?.focus() }

    func replaceAll() {
        canvas?.endEditing()
        guard !matches.isEmpty else { notice = "Sin coincidencias."; return }
        var count = 0
        perform("Reemplazar todo", base: true) { st in
            for p in 0..<st.file.pageCount {
                // Each replacement changes the operators, so look the page up again after every one.
                var done = 0
                while true {
                    let runs = st.file.content(ofPage: p).runs.filter { $0.text.range(of: query, options: .caseInsensitive) != nil }
                    guard done < runs.count else { break }
                    let run = runs[done], new = run.text.replacingOccurrences(of: query, with: replacement, options: .caseInsensitive)
                    let before = runs.count
                    count += 1
                    replace(run, page: p, with: new, style: style(of: run), styleChanged: false, in: &st)
                    // A replaced run that still matches (or an overlay) must not be visited twice.
                    let after = st.file.content(ofPage: p).runs.filter { $0.text.range(of: query, options: .caseInsensitive) != nil }.count
                    if after >= before { done += 1 }
                }
            }
        }
        notice = count == 0 ? "Sin coincidencias editables." : "Reemplazado en \(count) \(count == 1 ? "línea" : "líneas")."
    }

    // MARK: Output

    /// The file with every added object written into its page.
    func baked() throws -> PDFFile {
        var f = state.file
        for p in 0..<f.pageCount {
            guard let list = state.elements[f.pages[p]], !list.isEmpty else { continue }
            try f.stamp(Self.pdf(box: f.mediaBox(p)) { ctx in for e in list { e.draw(in: ctx) } }, onPage: p)
        }
        return f
    }

    func output() throws -> Data {
        let data = try baked().data()
        guard let password, !password.isEmpty else { return data }
        guard let locked = PDFDocument(data: data)?.dataRepresentation(options: [PDFDocumentWriteOption.userPasswordOption: password, PDFDocumentWriteOption.ownerPasswordOption: password]) else { throw PDFCoreError.unreadable }
        return locked
    }

    func fail(_ message: String) {
        let a = NSAlert()
        a.alertStyle = .warning
        a.messageText = message
        a.runModal()
    }
}

/// Draws pages away from the main thread, with its own copy of the document.
final class Renderer {
    private let queue = DispatchQueue(label: "render", qos: .userInitiated)
    private var doc: PDFDocument?
    private var generation = 0

    func load(_ data: Data) {
        generation += 1
        queue.async { self.doc = PDFDocument(data: data) }
    }

    func render(_ page: Int, scale: CGFloat, _ done: @escaping @MainActor (CGImage?) -> Void) {
        let g = generation
        queue.async {
            let img = self.doc?.page(at: page).flatMap { Self.image($0, scale: scale) }
            DispatchQueue.main.async { if g == self.generation { done(img) } }
        }
    }

    static func image(_ page: PDFPage, scale: CGFloat) -> CGImage? {
        let box = page.bounds(for: .cropBox), turned = page.rotation % 180 != 0
        let size = turned ? CGSize(width: box.height, height: box.width) : box.size
        let s = min(scale, sqrt(36_000_000 / max(1, size.width * size.height)))
        let w = max(1, Int((size.width * s).rounded())), h = max(1, Int((size.height * s).rounded()))
        guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue) else { return nil }
        ctx.setFillColor(.white)
        ctx.fill(CGRect(x: 0, y: 0, width: w, height: h))
        ctx.scaleBy(x: CGFloat(w) / size.width, y: CGFloat(h) / size.height)
        page.draw(with: .cropBox, to: ctx)
        return ctx.makeImage()
    }
}
