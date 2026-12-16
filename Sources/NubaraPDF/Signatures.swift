import AppKit
import PDFCore
import SwiftUI
import UniformTypeIdentifiers

/// Signatures saved on this Mac for reuse.
@MainActor
final class SignatureStore: ObservableObject {
    static let shared = SignatureStore()
    struct Item: Identifiable { let url: URL; let asset: ImageAsset; var id: URL { url } }
    @Published private(set) var items: [Item] = []

    private let dir = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appendingPathComponent("NubaraPDF/Firmas", isDirectory: true)

    private init() { reload() }

    func reload() {
        let urls = (try? FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil)) ?? []
        items = urls.sorted { $0.lastPathComponent > $1.lastPathComponent }.compactMap { u in (try? Data(contentsOf: u)).flatMap { ImageAsset(data: $0) }.map { Item(url: u, asset: $0) } }
    }

    func save(_ asset: ImageAsset) throws {
        // Only this user can read them.
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700])
        let ext = asset.data.prefix(5) == Data("%PDF-".utf8) ? "pdf" : "png"
        let url = dir.appendingPathComponent("\(Int(Date().timeIntervalSince1970 * 1000)).\(ext)")
        try asset.data.write(to: url, options: .atomic)
        try FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: url.path)
        reload()
    }

    func delete(_ i: Item) { try? FileManager.default.removeItem(at: i.url); reload() }
}

/// Captures pen strokes; y grows upwards.
struct SignaturePad: NSViewRepresentable {
    @Binding var strokes: [[CGPoint]]
    var color: RGBA
    var width: CGFloat

    final class Pad: NSView {
        var strokes: [[CGPoint]] = [], color = RGBA.black, width: CGFloat = 3
        var changed: (([[CGPoint]]) -> Void)?
        override var acceptsFirstResponder: Bool { true }
        override func acceptsFirstMouse(for e: NSEvent?) -> Bool { true }
        override func mouseDown(with e: NSEvent) { strokes.append([convert(e.locationInWindow, from: nil)]); needsDisplay = true }
        override func mouseDragged(with e: NSEvent) {
            guard !strokes.isEmpty else { return }
            strokes[strokes.count - 1].append(convert(e.locationInWindow, from: nil)); needsDisplay = true
        }
        override func mouseUp(with e: NSEvent) { changed?(strokes) }
        override func resetCursorRects() { addCursorRect(bounds, cursor: .crosshair) }
        override func draw(_ r: NSRect) {
            guard let ctx = NSGraphicsContext.current?.cgContext else { return }
            ctx.setFillColor(.white); ctx.fill(bounds)
            ctx.setStrokeColor(CGColor(gray: 0.8, alpha: 1)); ctx.setLineWidth(1)
            ctx.move(to: CGPoint(x: 24, y: 44)); ctx.addLine(to: CGPoint(x: bounds.width - 24, y: 44)); ctx.strokePath()
            SignaturePad.draw(strokes, color, width, in: ctx)
        }
    }

    static func draw(_ strokes: [[CGPoint]], _ color: RGBA, _ width: CGFloat, in ctx: CGContext) {
        ctx.setStrokeColor(color.cgColor); ctx.setLineWidth(width); ctx.setLineCap(.round); ctx.setLineJoin(.round)
        for s in strokes { ctx.addPath(Element.smooth(s.count == 1 ? [s[0], s[0]] : s)) }
        ctx.strokePath()
    }

    func makeNSView(context: Context) -> Pad { let p = Pad(); p.setAccessibilityLabel("Zona para dibujar la firma"); return p }
    func updateNSView(_ p: Pad, context: Context) {
        p.strokes = strokes; p.color = color; p.width = width
        p.changed = { strokes = $0 }
        p.needsDisplay = true
    }
}

struct SignatureSheet: View {
    @ObservedObject var model: EditorModel
    @ObservedObject private var store = SignatureStore.shared
    @Environment(\.dismiss) private var dismiss
    @LocalState private var mode = 0
    @LocalState private var strokes: [[CGPoint]] = []
    @LocalState private var typed = NSFullUserName()
    @LocalState private var font = "SnellRoundhand-Bold"
    @LocalState private var picture: ImageAsset?
    @LocalState private var clean = true
    @LocalState private var cleaned: ImageAsset?
    @LocalState private var color = RGBA(0.05, 0.1, 0.45)
    @LocalState private var keep = true
    @LocalState private var error: String?

    private let inks = [RGBA.black, RGBA(0.05, 0.1, 0.45), RGBA(0.1, 0.3, 0.8)]
    private let fonts = ["SnellRoundhand-Bold", "BradleyHandITCTT-Bold", "SavoyeLetPlain", "SignPainter-HouseScript", "Noteworthy-Light"].filter { NSFont(name: $0, size: 12) != nil }

    private var result: ImageAsset? {
        switch mode {
        case 0:
            let all = strokes.flatMap { $0 }
            guard let x0 = all.map(\.x).min(), let x1 = all.map(\.x).max(), let y0 = all.map(\.y).min(), let y1 = all.map(\.y).max() else { return nil }
            let box = CGRect(x: 0, y: 0, width: x1 - x0 + 8, height: y1 - y0 + 8)
            return ImageAsset(data: EditorModel.pdf(box: box) { $0.translateBy(x: 4 - x0, y: 4 - y0); SignaturePad.draw(strokes, color, 3, in: $0) })
        case 1:
            let name = typed.trimmingCharacters(in: .whitespaces)
            guard !name.isEmpty else { return nil }
            let box = TextBox(string: name, style: TextStyle(fontName: font, size: 48, color: color)), s = box.fittingSize(width: 0)
            // Script fonts draw outside their own box.
            let r = CGRect(x: 0, y: 0, width: s.width + 36, height: s.height + 20)
            return ImageAsset(data: EditorModel.pdf(box: r) { box.draw(in: $0, rect: CGRect(x: 14, y: 10, width: s.width + 8, height: s.height)) })
        default: return clean ? cleaned : picture
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("Firmar").font(.title2.bold())
            if !store.items.isEmpty {
                Text("Firmas guardadas").font(.headline)
                ScrollView(.horizontal) {
                    HStack(spacing: 10) {
                        ForEach(store.items) { item in
                            Button { use(item.asset) } label: { preview(item.asset).frame(width: 140, height: 64) }
                                .buttonStyle(.plain)
                                .help("Colocar esta firma en la página")
                                .overlay(alignment: .topTrailing) {
                                    Button { store.delete(item) } label: { Image(systemName: "xmark.circle.fill").symbolRenderingMode(.palette).foregroundStyle(.white, .gray) }
                                        .buttonStyle(.plain).padding(3).help("Borrar firma guardada").accessibilityLabel("Borrar firma guardada")
                                }
                        }
                    }
                }
                Divider()
            }
            Picker("", selection: $mode) { Text("Dibujar").tag(0); Text("Escribir").tag(1); Text("Desde imagen").tag(2) }
                .pickerStyle(.segmented).labelsHidden()
            Group {
                switch mode {
                case 0:
                    SignaturePad(strokes: $strokes, color: color, width: 3)
                        .clipShape(RoundedRectangle(cornerRadius: 8))
                        .overlay(RoundedRectangle(cornerRadius: 8).stroke(.separator))
                case 1:
                    VStack {
                        HStack {
                            TextField("Tu nombre", text: $typed).textFieldStyle(.roundedBorder)
                            Picker("Estilo", selection: $font) { ForEach(fonts, id: \.self) { Text(NSFont(name: $0, size: 12)?.familyName ?? $0).tag($0) } }.frame(width: 220)
                        }
                        if let r = result { preview(r) } else { Spacer() }
                    }
                default:
                    if picture != nil {
                        VStack {
                            if let r = result { preview(r) } else { Text("No se encontró ningún trazo en la imagen.").frame(maxWidth: .infinity, maxHeight: .infinity) }
                            HStack { Toggle("Quitar el fondo del papel", isOn: $clean); Spacer(); Button("Cambiar imagen…", action: choose) }
                        }
                    } else {
                        Button(action: choose) {
                            VStack(spacing: 8) {
                                Image(systemName: "photo.badge.plus").font(.largeTitle)
                                Text("Elige o arrastra una foto de tu firma")
                                Text("El papel se vuelve transparente").font(.caption).foregroundStyle(.secondary)
                            }
                            .frame(maxWidth: .infinity, maxHeight: .infinity)
                            .background(RoundedRectangle(cornerRadius: 8).strokeBorder(.secondary, style: StrokeStyle(lineWidth: 1, dash: [5])))
                            .contentShape(Rectangle())
                        }.buttonStyle(.plain)
                    }
                }
            }
            .frame(height: 190)
            .dropDestination(for: URL.self) { urls, _ in urls.first.map(load) ?? false }
            HStack {
                if mode < 2 {
                    Text("Tinta")
                    ForEach(inks, id: \.self) { c in Swatch(color: c, selected: c == color) { color = c } }
                }
                if mode == 0 { Button("Borrar trazo") { strokes = [] }.disabled(strokes.isEmpty) }
                Spacer()
                Toggle("Guardar para usarla otra vez", isOn: $keep)
            }
            if let error { Text(error).foregroundStyle(.red).font(.callout) }
            HStack {
                Text("Es una firma visual, no un certificado digital.").font(.caption).foregroundStyle(.secondary)
                Spacer()
                Button("Cancelar") { dismiss() }.keyboardShortcut(.cancelAction)
                Button("Colocar firma") {
                    guard let r = result else { return }
                    if keep { do { try store.save(r) } catch { self.error = "No se pudo guardar la firma: \(error.localizedDescription)"; return } }
                    use(r)
                }.keyboardShortcut(.defaultAction).disabled(result == nil)
            }
        }
        .padding(20)
        .frame(width: 580)
    }

    private func use(_ a: ImageAsset) {
        dismiss()
        model.placeImage(a, maxWidth: 170, name: "Firmar")
    }

    private func choose() {
        let p = NSOpenPanel()
        p.allowedContentTypes = [.image]
        if p.runModal() == .OK, let u = p.url { _ = load(u) }
    }

    private func load(_ u: URL) -> Bool {
        guard let d = try? Data(contentsOf: u), let a = ImageAsset(data: d) else { error = "No se pudo abrir esa imagen."; return false }
        error = nil; picture = a; cleaned = BackgroundRemover.run(a); mode = 2
        return true
    }

    private func preview(_ a: ImageAsset) -> some View {
        Canvas { c, size in
            c.withCGContext { ctx in
                let s = min((size.width - 12) / a.size.width, (size.height - 12) / a.size.height), w = a.size.width * s, h = a.size.height * s
                ctx.translateBy(x: 0, y: size.height); ctx.scaleBy(x: 1, y: -1)
                a.draw(in: ctx, rect: CGRect(x: (size.width - w) / 2, y: (size.height - h) / 2, width: w, height: h))
            }
        }
        .background(.white)
        .clipShape(RoundedRectangle(cornerRadius: 8))
        .overlay(RoundedRectangle(cornerRadius: 8).stroke(.separator))
    }
}

struct Swatch: View {
    var color: RGBA
    var selected: Bool
    var action: () -> Void
    var body: some View {
        Button(action: action) {
            Circle().fill(Color(nsColor: color.nsColor)).frame(width: 18, height: 18)
                .overlay(Circle().stroke(.separator))
                .padding(2)
                .overlay(Circle().stroke(selected ? Color.accentColor : .clear, lineWidth: 2))
        }.buttonStyle(.plain).accessibilityLabel("Color").accessibilityAddTraits(selected ? .isSelected : [])
    }
}
