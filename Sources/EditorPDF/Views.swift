import AppKit
import PDFCore
import SwiftUI
import UniformTypeIdentifiers

struct EditorView: View {
    @ObservedObject var model: EditorModel
    @LocalState private var sidebar = true

    var body: some View {
        VStack(spacing: 0) {
            ToolStrip(model: model, sidebar: $sidebar)
            Divider()
            OptionsBar(model: model).frame(height: 38)
            Divider()
            if model.showFind { FindBar(model: model); Divider() }
            HStack(spacing: 0) {
                if sidebar { PageSidebar(model: model).frame(width: 190); Divider() }
                CanvasHost(model: model)
            }
            Divider()
            StatusBar(model: model)
        }
        .frame(minWidth: 860, minHeight: 500)
        .sheet(isPresented: $model.showSignatures) { SignatureSheet(model: model) }
    }
}

struct CanvasHost: NSViewRepresentable {
    let model: EditorModel
    func makeNSView(context: Context) -> CanvasScrollView { CanvasScrollView(model: model) }
    func updateNSView(_ v: CanvasScrollView, context: Context) {}
}

struct ToolStrip: View {
    @ObservedObject var model: EditorModel
    @Binding var sidebar: Bool

    var body: some View {
        HStack(spacing: 2) {
            button("Páginas", "sidebar.left", on: sidebar) { sidebar.toggle() }
            separator
            tool(.select); tool(.editText); tool(.addText)
            separator
            button("Imagen", "photo") { model.chooseImage() }.help("Colocar una imagen. También puedes arrastrarla o pegarla.")
            button("Firmar", "signature") { model.canvas?.endEditing(); model.showSignatures = true }.help("Firmar con un trazo, tu nombre o una foto de tu firma")
            separator
            tool(.highlight); tool(.draw)
            Menu {
                ForEach([Tool.rectangle, .ellipse, .line, .arrow]) { t in Button { model.tool = t } label: { Label(t.title, systemImage: t.icon) } }
            } label: { label("Formas", "square.on.circle", on: [.rectangle, .ellipse, .line, .arrow].contains(model.tool)) }
                .menuStyle(.button).buttonStyle(.plain).menuIndicator(.hidden).fixedSize()
            separator
            tool(.whiteout); tool(.redact)
            Spacer(minLength: 8)
            button("Buscar", "magnifyingglass", on: model.showFind) { model.showFind ? model.closeFind() : (model.showFind = true) }
        }
        .padding(.horizontal, 8).padding(.vertical, 5)
        .background(.bar)
    }

    private var separator: some View { Divider().frame(height: 30).padding(.horizontal, 4) }
    private func tool(_ t: Tool) -> some View { button(t.title, t.icon, on: model.tool == t) { model.tool = t }.help(t.hint) }
    private func button(_ title: String, _ icon: String, on: Bool = false, action: @escaping () -> Void) -> some View {
        Button(action: action) { label(title, icon, on: on) }.buttonStyle(.plain).accessibilityLabel(title).accessibilityAddTraits(on ? .isSelected : [])
    }
    private func label(_ title: String, _ icon: String, on: Bool) -> some View {
        VStack(spacing: 2) {
            Image(systemName: icon).font(.system(size: 16)).frame(height: 20)
            Text(title).font(.system(size: 10)).lineLimit(1)
        }
        .foregroundStyle(on ? Color.accentColor : .primary)
        .frame(minWidth: 50).padding(.horizontal, 5).padding(.vertical, 4)
        .background(RoundedRectangle(cornerRadius: 6).fill(on ? Color.accentColor.opacity(0.14) : .clear))
        .contentShape(Rectangle())
    }
}

struct OptionsBar: View {
    @ObservedObject var model: EditorModel

    private var element: Element? { model.session == nil ? model.selectedElement : nil }
    private var isText: Bool { model.session != nil || element?.text != nil || (element == nil && model.tool == .addText) }
    private var isShape: Bool {
        switch element?.kind {
        case .shape, .ink: true
        case nil: [.draw, .rectangle, .ellipse, .line, .arrow].contains(model.tool)
        default: false
        }
    }
    private var canFill: Bool {
        if case .shape? = element?.kind { return !element!.isLine }
        return element == nil && (model.tool == .rectangle || model.tool == .ellipse)
    }
    private var isHighlight: Bool { if case .highlight? = element?.kind { return true }; return element == nil && model.tool == .highlight }
    private let markers = [RGBA(1, 0.92, 0.23), RGBA(0.55, 0.95, 0.5), RGBA(0.5, 0.85, 1), RGBA(1, 0.65, 0.8), RGBA(1, 0.75, 0.4)]

    var body: some View {
        HStack(spacing: 10) {
            if isText { textControls }
            else if isHighlight { ForEach(markers, id: \.self) { c in Swatch(color: c, selected: c == model.activeHighlight) { model.setHighlight(c) } } }
            else if isShape { shapeControls }
            else if case .image? = element?.kind { Button { model.removeBackground() } label: { Label("Quitar fondo", systemImage: "wand.and.stars") }.help("Vuelve transparente el papel de una firma o sello") }
            if element != nil { elementControls } else if model.session == nil { Text(model.tool.hint).foregroundStyle(.secondary).lineLimit(1).truncationMode(.tail) }
            if model.session?.run != nil { Text("Intro para aplicar, Esc para cancelar").foregroundStyle(.secondary).lineLimit(1) }
            Spacer(minLength: 0)
        }
        .font(.callout).controlSize(.small)
        .padding(.horizontal, 12)
        .frame(maxHeight: .infinity)
    }

    @ViewBuilder private var textControls: some View {
        let s = model.activeText
        Picker("Fuente", selection: Binding(get: { s.family }, set: { f in model.setText { $0.setFamily(f) } })) {
            ForEach(Self.families, id: \.self) { Text($0).tag($0) }
            if !Self.families.contains(s.family) { Text(s.family).tag(s.family) }
        }.labelsHidden().frame(width: 170)
        HStack(spacing: 2) {
            TextField("Tamaño", value: Binding(get: { Double(s.size) }, set: { v in model.setText { $0.size = v } }), format: .number.precision(.fractionLength(0...1))).frame(width: 44).textFieldStyle(.roundedBorder)
            Stepper("Tamaño", value: Binding(get: { Double(s.size) }, set: { v in model.setText { $0.size = v } }), in: 2...400, step: 1).labelsHidden()
        }
        toggle("bold", "Negrita", s.has(.boldFontMask)) { model.setText { $0.toggle(.boldFontMask) } }
        toggle("italic", "Cursiva", s.has(.italicFontMask)) { model.setText { $0.toggle(.italicFontMask) } }
        color("Color del texto", s.color) { c in model.setText { $0.color = c } }
        if model.session?.run == nil {
            toggle("text.alignleft", "Alinear a la izquierda", s.alignment == .left) { model.setText { $0.alignment = .left } }
            toggle("text.aligncenter", "Centrar", s.alignment == .center) { model.setText { $0.alignment = .center } }
            toggle("text.alignright", "Alinear a la derecha", s.alignment == .right) { model.setText { $0.alignment = .right } }
        }
    }

    @ViewBuilder private var shapeControls: some View {
        Text("Trazo")
        color("Color del trazo", model.activeStroke ?? .black) { model.setStroke($0) }
        if canFill {
            Toggle("Relleno", isOn: Binding(get: { model.activeFill != nil }, set: { model.setFill($0 ? RGBA(1, 1, 0.8) : nil) }))
            if let f = model.activeFill { color("Color del relleno", f) { model.setFill($0) } }
        }
        Text("Grosor")
        Slider(value: Binding(get: { model.activeWidth }, set: { model.setWidth($0) }), in: 0.5...20).frame(width: 110).accessibilityLabel("Grosor")
    }

    @ViewBuilder private var elementControls: some View {
        Divider().frame(height: 18)
        Text("Opacidad")
        Slider(value: Binding(get: { element?.opacity ?? 1 }, set: { v in model.modifySelected("Opacidad", key: "opacity") { $0.opacity = v } }), in: 0.1...1).frame(width: 90).accessibilityLabel("Opacidad")
        icon("square.3.layers.3d.top.filled", "Traer al frente") { model.arrange(front: true) }
        icon("square.3.layers.3d.bottom.filled", "Enviar atrás") { model.arrange(front: false) }
        icon("plus.square.on.square", "Duplicar") { model.duplicateSelected() }
        icon("trash", "Eliminar") { model.deleteSelected() }
    }

    private func color(_ label: String, _ c: RGBA, _ set: @escaping (RGBA) -> Void) -> some View {
        ColorPicker(label, selection: Binding(get: { c.cgColor }, set: { if let n = NSColor(cgColor: $0) { set(RGBA(n)) } }), supportsOpacity: false).labelsHidden().help(label)
    }
    private func icon(_ name: String, _ label: String, _ action: @escaping () -> Void) -> some View {
        Button(action: action) { Image(systemName: name) }.buttonStyle(.borderless).help(label).accessibilityLabel(label)
    }
    private func toggle(_ name: String, _ label: String, _ on: Bool, _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: name).frame(width: 22, height: 20).background(RoundedRectangle(cornerRadius: 4).fill(on ? Color.accentColor.opacity(0.25) : .clear)).contentShape(Rectangle())
        }.buttonStyle(.plain).help(label).accessibilityLabel(label).accessibilityAddTraits(on ? .isSelected : [])
    }
    static let families = NSFontManager.shared.availableFontFamilies.filter { !$0.hasPrefix(".") }
}

struct FindBar: View {
    @ObservedObject var model: EditorModel
    @FocusState private var focused: Bool
    var body: some View {
        HStack(spacing: 8) {
            TextField("Buscar en el documento", text: $model.query).frame(width: 220).focused($focused).onSubmit { model.stepMatch(1) }
            Button { model.stepMatch(-1) } label: { Image(systemName: "chevron.up") }.accessibilityLabel("Anterior").disabled(model.matches.isEmpty)
            Button { model.stepMatch(1) } label: { Image(systemName: "chevron.down") }.accessibilityLabel("Siguiente").disabled(model.matches.isEmpty)
            Text(model.query.isEmpty ? "" : model.matches.isEmpty ? "Sin resultados" : "\(model.matchIndex + 1) de \(model.matches.count)").foregroundStyle(.secondary).monospacedDigit().frame(minWidth: 80, alignment: .leading)
            Divider().frame(height: 18)
            TextField("Reemplazar por", text: $model.replacement).frame(width: 180)
            Button("Reemplazar todo") { model.replaceAll() }.disabled(model.matches.isEmpty)
            if let n = model.notice { Text(n).foregroundStyle(.secondary).lineLimit(1) }
            Spacer()
            Button("Cerrar") { model.closeFind() }.keyboardShortcut(.cancelAction)
        }
        .textFieldStyle(.roundedBorder).controlSize(.small).padding(.horizontal, 12).padding(.vertical, 6)
        .onAppear { focused = true; model.notice = nil }
        .onChange(of: model.query) { model.notice = nil }
    }
}

struct StatusBar: View {
    @ObservedObject var model: EditorModel
    var body: some View {
        HStack(spacing: 8) {
            Text("Página \(model.currentPage + 1) de \(model.pageIDs.count)").monospacedDigit()
            if model.password != nil { Label("Con contraseña", systemImage: "lock.fill") }
            Spacer()
            Button { model.canvas?.setZoom(model.zoom / 1.2) } label: { Image(systemName: "minus") }.accessibilityLabel("Alejar")
            Text("\(Int((model.zoom * 100).rounded())) %").monospacedDigit().frame(width: 46)
            Button { model.canvas?.setZoom(model.zoom * 1.2) } label: { Image(systemName: "plus") }.accessibilityLabel("Acercar")
            Button("Ajustar al ancho") { model.canvas?.fitWidth() }
        }
        .buttonStyle(.borderless).font(.callout).foregroundStyle(.secondary).padding(.horizontal, 12).frame(height: 26)
    }
}

// MARK: - Pages

struct PageSidebar: View {
    @ObservedObject var model: EditorModel

    var body: some View {
        VStack(spacing: 0) {
            ScrollViewReader { proxy in
                List(selection: $model.pageSelection) {
                    ForEach(Array(model.pageIDs.enumerated()), id: \.element) { i, id in
                        Thumbnail(model: model, id: id, number: i + 1, current: i == model.currentPage)
                            .tag(id)
                            .id(id)
                    }
                    .onMove { model.movePages($0, to: $1) }
                    .onInsert(of: [.fileURL]) { at, items in load(items) { model.insert(files: $0, at: at) } }
                }
                .listStyle(.sidebar)
                .contextMenu(forSelectionType: Int.self) { ids in
                    Group {
                        Button("Girar a la derecha") { target(ids); model.rotatePages(90) }
                        Button("Girar a la izquierda") { target(ids); model.rotatePages(-90) }
                        Button("Duplicar") { target(ids); model.duplicatePages() }
                        Divider()
                        Button("Insertar página en blanco") { target(ids); model.insertBlank() }
                        Button("Insertar PDF o imágenes…") { target(ids); model.insertFromFiles() }
                        Divider()
                        Button("Extraer a un PDF nuevo…") { target(ids); model.extractPages() }
                        Button("Exportar como imagen…") { target(ids); model.exportImages() }
                        Divider()
                        Button("Eliminar", role: .destructive) { target(ids); model.deletePages() }
                    }
                }
                .onDeleteCommand { model.deletePages() }
                .onChange(of: model.pageSelection) { old, new in
                    if new.count == 1, let i = model.pageIDs.firstIndex(of: new.first!), i != model.currentPage { model.canvas?.scroll(toPage: i) }
                }
                .onChange(of: model.currentPage) { if model.pageIDs.indices.contains(model.currentPage) { proxy.scrollTo(model.pageIDs[model.currentPage]) } }
            }
            Divider()
            HStack(spacing: 12) {
                Menu {
                    Button("Página en blanco") { model.insertBlank() }
                    Button("PDF o imágenes…") { model.insertFromFiles() }
                } label: { Image(systemName: "plus") }.menuIndicator(.hidden).fixedSize().help("Insertar páginas").accessibilityLabel("Insertar páginas")
                button("rotate.right", "Girar página") { model.rotatePages(90) }
                button("plus.square.on.square", "Duplicar página") { model.duplicatePages() }
                button("square.and.arrow.up", "Extraer a un PDF nuevo") { model.extractPages() }
                Spacer()
                button("trash", "Eliminar página") { model.deletePages() }
            }
            .buttonStyle(.borderless).menuStyle(.borderlessButton).padding(.horizontal, 12).frame(height: 32)
        }
    }

    private func target(_ ids: Set<Int>) { if !ids.isEmpty { model.pageSelection = ids } }
    private func button(_ icon: String, _ label: String, _ action: @escaping () -> Void) -> some View {
        Button(action: action) { Image(systemName: icon) }.help(label).accessibilityLabel(label)
    }
    private func load(_ items: [NSItemProvider], _ done: @escaping @MainActor ([URL]) -> Void) {
        Task { @MainActor in
            var urls: [URL] = []
            for i in items {
                let u: URL? = await withCheckedContinuation { c in _ = i.loadObject(ofClass: URL.self) { u, _ in c.resume(returning: u) } }
                if let u { urls.append(u) }
            }
            if !urls.isEmpty { done(urls) }
        }
    }
}

struct Thumbnail: View {
    @ObservedObject var model: EditorModel
    let id: Int, number: Int, current: Bool
    @LocalState private var image: CGImage?

    private struct Key: Equatable { var version: Int; var number: Int }

    var body: some View {
        VStack(spacing: 4) {
            Group {
                if let image { Image(decorative: image, scale: 2).resizable().aspectRatio(contentMode: .fit) } else { Rectangle().fill(.white).aspectRatio(0.75, contentMode: .fit) }
            }
            .overlay(Rectangle().stroke(current ? Color.accentColor : Color.gray.opacity(0.4), lineWidth: current ? 2 : 1))
            .frame(maxWidth: 130, maxHeight: 160)
            Text("\(number)").font(.caption).monospacedDigit()
        }
        .frame(maxWidth: .infinity).padding(.vertical, 4)
        .accessibilityElement(children: .ignore).accessibilityLabel("Página \(number)")
        .task(id: Key(version: model.thumbVersion[id] ?? 0, number: number)) { model.thumbnail(id) { image = $0 } }
    }
}

extension EditorModel {
    func thumbnail(_ id: Int, _ done: @escaping (CGImage) -> Void) {
        guard let page = state.file.pages.firstIndex(of: id) else { return }
        let g0 = PageGeometry(crop: state.file.cropBox(page), rotation: state.file.rotation(page), zoom: 1)
        let scale = 320 / max(g0.size.width, g0.size.height)
        renderer.render(page, scale: scale) { [weak self] img in
            guard let self, let img else { return }
            let list = self.state.elements[id] ?? []
            guard !list.isEmpty, let ctx = CGContext(data: nil, width: img.width, height: img.height, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                                     bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { done(img); return }
            ctx.draw(img, in: CGRect(x: 0, y: 0, width: img.width, height: img.height))
            ctx.translateBy(x: 0, y: CGFloat(img.height)); ctx.scaleBy(x: 1, y: -1)
            ctx.concatenate(PageGeometry(crop: g0.crop, rotation: g0.rotation, zoom: scale).toView)
            for e in list { e.draw(in: ctx) }
            ctx.makeImage().map(done)
        }
    }
}
