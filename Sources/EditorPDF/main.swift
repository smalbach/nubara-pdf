import AppKit
import SwiftUI
import UniformTypeIdentifiers

@MainActor
enum Welcome {
    private static var window: NSWindow?

    static func show() {
        if window == nil {
            let w = NSWindow(contentRect: CGRect(x: 0, y: 0, width: 560, height: 400), styleMask: [.titled, .closable, .fullSizeContentView], backing: .buffered, defer: false)
            w.title = "Editor PDF"
            w.titlebarAppearsTransparent = true
            w.isReleasedWhenClosed = false
            w.contentView = NSHostingView(rootView: WelcomeView())
            w.center()
            window = w
        }
        window?.makeKeyAndOrderFront(nil)
    }
    static func close() { window?.close() }
}

struct WelcomeView: View {
    @LocalState private var over = false
    private let recents = NSDocumentController.shared.recentDocumentURLs.prefix(5)

    var body: some View {
        VStack(spacing: 16) {
            VStack(spacing: 10) {
                Image(systemName: "doc.badge.arrow.up").font(.system(size: 42)).foregroundStyle(Color.accentColor)
                Text("Arrastra un PDF aquí").font(.title2.bold())
                HStack {
                    Button("Abrir…") { NSDocumentController.shared.openDocument(nil) }.keyboardShortcut(.defaultAction)
                    Button("Documento en blanco") { NSDocumentController.shared.newDocument(nil) }
                }.controlSize(.large)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(RoundedRectangle(cornerRadius: 12).fill(over ? Color.accentColor.opacity(0.12) : .clear))
            .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(over ? Color.accentColor : .secondary.opacity(0.5), style: StrokeStyle(lineWidth: 1.5, dash: [6])))
            if !recents.isEmpty {
                VStack(alignment: .leading, spacing: 4) {
                    Text("Recientes").font(.headline)
                    ForEach(recents, id: \.self) { u in
                        Button { open([u]) } label: { Label(u.lastPathComponent, systemImage: "doc.richtext").lineLimit(1) }.buttonStyle(.link)
                    }
                }.frame(maxWidth: .infinity, alignment: .leading)
            }
        }
        .padding(24).padding(.top, 12)
        .frame(width: 560, height: 400)
        .dropDestination(for: URL.self) { urls, _ in open(urls); return true } isTargeted: { over = $0 }
    }

    private func open(_ urls: [URL]) {
        for u in urls { NSDocumentController.shared.openDocument(withContentsOf: u, display: true) { _, _, e in if let e, (e as? CocoaError)?.code != .userCancelled { NSApp.presentError(e) } } }
    }
}

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    func applicationWillFinishLaunching(_ n: Notification) { NSApp.mainMenu = makeMenu() }
    func applicationDidFinishLaunching(_ n: Notification) {
        DispatchQueue.main.async { if NSDocumentController.shared.documents.isEmpty { Welcome.show() } }
        NSApp.activate()
        #if DEBUG
        SelfTest.runIfAsked()
        #endif
    }
    func applicationShouldOpenUntitledFile(_ s: NSApplication) -> Bool { false }
    func applicationShouldHandleReopen(_ s: NSApplication, hasVisibleWindows v: Bool) -> Bool { if !v { Welcome.show() }; return false }
    func applicationSupportsSecureRestorableState(_ app: NSApplication) -> Bool { true }

    private func makeMenu() -> NSMenu {
        let main = NSMenu()
        func menu(_ title: String, _ build: (NSMenu) -> Void) -> NSMenu {
            let m = NSMenu(title: title), item = NSMenuItem()
            build(m)
            item.submenu = m
            main.addItem(item)
            return m
        }
        func add(_ m: NSMenu, _ title: String, _ sel: Selector?, _ key: String = "", _ mods: NSEvent.ModifierFlags = .command) {
            m.addItem(withTitle: title, action: sel, keyEquivalent: key).keyEquivalentModifierMask = mods
        }
        typealias D = EditorDocument
        _ = menu("Editor PDF") { m in
            add(m, "Acerca de Editor PDF", #selector(NSApplication.orderFrontStandardAboutPanel(_:)))
            m.addItem(.separator())
            add(m, "Ocultar Editor PDF", #selector(NSApplication.hide(_:)), "h")
            add(m, "Ocultar otros", #selector(NSApplication.hideOtherApplications(_:)), "h", [.command, .option])
            add(m, "Mostrar todo", #selector(NSApplication.unhideAllApplications(_:)))
            m.addItem(.separator())
            add(m, "Salir de Editor PDF", #selector(NSApplication.terminate(_:)), "q")
        }
        _ = menu("Archivo") { m in
            add(m, "Nuevo", #selector(NSDocumentController.newDocument(_:)), "n")
            add(m, "Abrir…", #selector(NSDocumentController.openDocument(_:)), "o")
            let recent = NSMenu(title: "Abrir recientes")
            add(recent, "Vaciar menú", #selector(NSDocumentController.clearRecentDocuments(_:)))
            recent.perform(NSSelectorFromString("_setMenuName:"), with: "NSRecentDocumentsMenu")
            let r = NSMenuItem(title: "Abrir recientes", action: nil, keyEquivalent: "")
            r.submenu = recent
            m.addItem(r)
            m.addItem(.separator())
            add(m, "Cerrar", #selector(NSWindow.performClose(_:)), "w")
            add(m, "Guardar", #selector(NSDocument.save(_:)), "s")
            add(m, "Guardar como…", #selector(NSDocument.saveAs(_:)), "s", [.command, .shift])
            add(m, "Volver a la versión guardada", #selector(NSDocument.revertToSaved(_:)))
            m.addItem(.separator())
            add(m, "Proteger con contraseña…", #selector(D.setPassword(_:)))
            add(m, "Exportar páginas como imagen…", #selector(D.exportImages(_:)))
            m.addItem(.separator())
            add(m, "Imprimir…", #selector(NSDocument.printDocument(_:)), "p")
        }
        _ = menu("Edición") { m in
            add(m, "Deshacer", Selector(("undo:")), "z")
            add(m, "Rehacer", Selector(("redo:")), "z", [.command, .shift])
            m.addItem(.separator())
            add(m, "Cortar", #selector(NSText.cut(_:)), "x")
            add(m, "Copiar", #selector(NSText.copy(_:)), "c")
            add(m, "Pegar", #selector(NSText.paste(_:)), "v")
            add(m, "Duplicar objeto", #selector(CanvasView.duplicateObject), "d")
            add(m, "Eliminar", #selector(NSText.delete(_:)))
            add(m, "Seleccionar todo", #selector(NSText.selectAll(_:)), "a")
            m.addItem(.separator())
            add(m, "Buscar y reemplazar…", #selector(D.find(_:)), "f")
        }
        _ = menu("Herramientas") { m in
            for (i, t) in Tool.allCases.enumerated() {
                add(m, t.title, #selector(D.selectTool(_:)), i < 9 ? "\(i + 1)" : "")
                m.items.last!.representedObject = t.rawValue
            }
            m.addItem(.separator())
            add(m, "Colocar imagen…", #selector(D.insertImage(_:)), "i", [.command, .shift])
            add(m, "Firmar…", #selector(D.sign(_:)), "f", [.command, .shift])
        }
        _ = menu("Páginas") { m in
            add(m, "Insertar página en blanco", #selector(D.insertBlank(_:)), "n", [.command, .option])
            add(m, "Insertar PDF o imágenes…", #selector(D.insertFiles(_:)))
            m.addItem(.separator())
            add(m, "Girar a la derecha", #selector(D.rotateRight(_:)), "r")
            add(m, "Girar a la izquierda", #selector(D.rotateLeft(_:)), "l")
            add(m, "Duplicar", #selector(D.duplicatePages(_:)))
            add(m, "Extraer a un PDF nuevo…", #selector(D.extractPages(_:)))
            m.addItem(.separator())
            add(m, "Eliminar", #selector(D.deletePages(_:)), "\u{8}")
        }
        _ = menu("Visualización") { m in
            add(m, "Acercar", #selector(D.zoomIn(_:)), "+")
            add(m, "Alejar", #selector(D.zoomOut(_:)), "-")
            add(m, "Tamaño real", #selector(D.actualSize(_:)), "0")
            add(m, "Ajustar al ancho", #selector(D.fitWidth(_:)), "0", [.command, .option])
        }
        NSApp.windowsMenu = menu("Ventana") { m in
            add(m, "Minimizar", #selector(NSWindow.performMiniaturize(_:)), "m")
            add(m, "Zoom", #selector(NSWindow.performZoom(_:)))
        }
        return main
    }
}

let app = NSApplication.shared
let delegate = MainActor.assumeIsolated { AppDelegate() }
app.delegate = delegate
app.setActivationPolicy(.regular)
app.run()
