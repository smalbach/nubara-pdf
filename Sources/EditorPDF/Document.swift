import AppKit
import PDFCore
import PDFKit
import SwiftUI

@objc(EditorDocument)
final class EditorDocument: NSDocument {
    private(set) var model: EditorModel!

    override init() { super.init() }

    /// File > New: one blank A4 page.
    convenience init(type typeName: String) throws {
        self.init()
        fileType = typeName
        var f = PDFFile()
        f.insertBlankPage(size: CGSize(width: 595, height: 842), at: 0)
        MainActor.assumeIsolated { setUp(f, password: nil) }
    }

    // Overwriting the original should always be the user's decision.
    override class var autosavesInPlace: Bool { false }
    override class var readableTypes: [String] { ["com.adobe.pdf"] }
    override class var writableTypes: [String] { ["com.adobe.pdf"] }
    override class func isNativeType(_ type: String) -> Bool { type == "com.adobe.pdf" }

    @MainActor private func setUp(_ file: PDFFile, password: String?) {
        model = EditorModel(file: file)
        model.password = password
        model.undoManager = undoManager
        if let w = windowControllers.first?.window { w.contentView = NSHostingView(rootView: EditorView(model: model)) }
    }

    override func read(from data: Data, ofType typeName: String) throws {
        try MainActor.assumeIsolated {
            var password: String?
            if let doc = PDFDocument(data: data), doc.isEncrypted {
                // Respect files whose author forbids changes until the owner password is given.
                var message = "Este PDF está protegido. Escribe la contraseña para abrirlo."
                func ready() -> Bool { !doc.isLocked && (doc.permissionsStatus == .owner || doc.allowsDocumentChanges) }
                while !ready() {
                    if !doc.isLocked { message = "El autor no permite modificar este PDF. Escribe la contraseña de propietario para editarlo." }
                    guard let p = Self.askPassword(message) else { throw CocoaError(.userCancelled) }
                    password = p
                    if !doc.unlock(withPassword: p) { message = "Contraseña incorrecta. Inténtalo otra vez." }
                }
            }
            let file = try PDFFile(data: data, password: password)
            setUp(file, password: password)
            if file.hasDigitalSignature {
                DispatchQueue.main.async {
                    let a = NSAlert()
                    a.messageText = "Este PDF tiene una firma digital"
                    a.informativeText = "Si lo cambias y guardas, esa firma dejará de ser válida. Guarda una copia con otro nombre si quieres conservar el original."
                    a.runModal()
                }
            }
        }
    }

    private static func askPassword(_ message: String) -> String? {
        let a = NSAlert(), f = NSSecureTextField(frame: CGRect(x: 0, y: 0, width: 240, height: 24))
        a.messageText = message
        a.accessoryView = f
        a.addButton(withTitle: "Aceptar"); a.addButton(withTitle: "Cancelar")
        a.window.initialFirstResponder = f
        return a.runModal() == .alertFirstButtonReturn ? f.stringValue : nil
    }

    override func data(ofType typeName: String) throws -> Data {
        try MainActor.assumeIsolated {
            model.canvas?.endEditing()
            return try model.output()
        }
    }

    override func makeWindowControllers() {
        MainActor.assumeIsolated {
            let w = NSWindow(contentRect: CGRect(x: 0, y: 0, width: 1120, height: 800), styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
            w.contentView = NSHostingView(rootView: EditorView(model: model))
            w.center()
            w.setFrameAutosaveName("Editor")
            w.tabbingMode = .preferred
            addWindowController(NSWindowController(window: w))
            Welcome.close()
            DispatchQueue.main.async { self.model.canvas?.focus() }
        }
    }

    override func printOperation(withSettings settings: [NSPrintInfo.AttributeKey: Any]) throws -> NSPrintOperation {
        try MainActor.assumeIsolated {
            model.canvas?.endEditing()
            guard let d = PDFDocument(data: try model.baked().data()), let op = d.printOperation(for: printInfo, scalingMode: .pageScaleToFit, autoRotate: true) else { throw PDFCoreError.unreadable }
            return op
        }
    }

    // MARK: Menu actions

    @MainActor @objc func find(_ s: Any?) { model.showFind = true }
    @MainActor @objc func zoomIn(_ s: Any?) { model.canvas?.setZoom(model.zoom * 1.2) }
    @MainActor @objc func zoomOut(_ s: Any?) { model.canvas?.setZoom(model.zoom / 1.2) }
    @MainActor @objc func actualSize(_ s: Any?) { model.canvas?.setZoom(1) }
    @MainActor @objc func fitWidth(_ s: Any?) { model.canvas?.fitWidth() }
    @MainActor @objc func insertImage(_ s: Any?) { model.chooseImage() }
    @MainActor @objc func sign(_ s: Any?) { model.canvas?.endEditing(); model.showSignatures = true }
    @MainActor @objc func insertBlank(_ s: Any?) { model.insertBlank() }
    @MainActor @objc func insertFiles(_ s: Any?) { model.insertFromFiles() }
    @MainActor @objc func rotateRight(_ s: Any?) { model.rotatePages(90) }
    @MainActor @objc func rotateLeft(_ s: Any?) { model.rotatePages(-90) }
    @MainActor @objc func duplicatePages(_ s: Any?) { model.duplicatePages() }
    @MainActor @objc func extractPages(_ s: Any?) { model.extractPages() }
    @MainActor @objc func exportImages(_ s: Any?) { model.exportImages() }
    @MainActor @objc func deletePages(_ s: Any?) { model.deletePages() }
    @MainActor @objc func selectTool(_ s: NSMenuItem) { if let r = s.representedObject as? String, let t = Tool(rawValue: r) { model.tool = t } }

    @MainActor @objc func setPassword(_ s: Any?) {
        let a = NSAlert(), stack = NSStackView(frame: CGRect(x: 0, y: 0, width: 260, height: 56))
        let one = NSSecureTextField(), two = NSSecureTextField()
        one.placeholderString = "Contraseña nueva"; two.placeholderString = "Repite la contraseña"
        stack.orientation = .vertical; stack.spacing = 8
        for f in [one, two] { stack.addArrangedSubview(f); f.widthAnchor.constraint(equalToConstant: 260).isActive = true }
        a.messageText = "Proteger con contraseña"
        a.informativeText = "Se pedirá al abrir el archivo guardado. Déjala vacía para guardar sin contraseña. Si la olvidas, no se puede recuperar."
        a.accessoryView = stack
        a.addButton(withTitle: "Aplicar"); a.addButton(withTitle: "Cancelar")
        a.window.initialFirstResponder = one
        guard a.runModal() == .alertFirstButtonReturn else { return }
        guard one.stringValue == two.stringValue else { model.fail("Las contraseñas no coinciden. No se cambió nada."); return }
        model.password = one.stringValue.isEmpty ? nil : one.stringValue
        model.objectWillChange.send()
        updateChangeCount(.changeDone)
    }

    override func validateUserInterfaceItem(_ item: NSValidatedUserInterfaceItem) -> Bool {
        if item.action == #selector(selectTool(_:)), let m = item as? NSMenuItem {
            m.state = MainActor.assumeIsolated { model.tool.rawValue == m.representedObject as? String } ? .on : .off
        }
        return super.validateUserInterfaceItem(item)
    }
}
