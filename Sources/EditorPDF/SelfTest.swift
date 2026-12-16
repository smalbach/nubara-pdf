#if DEBUG
import AppKit
import PDFCore
import PDFKit
import SwiftUI

/// `EditorPDF --selftest in.pdf image.png outdir` drives the real window with synthetic events. Debug builds only.
@MainActor
enum SelfTest {
    static func runIfAsked() {
        let a = CommandLine.arguments
        guard let i = a.firstIndex(of: "--selftest"), a.count > i + 3 else { return }
        setvbuf(stdout, nil, _IONBF, 0)
        UserDefaults.standard.register(defaults: ["NSApplicationCrashOnExceptions": true])
        Task { await run(URL(fileURLWithPath: a[i + 1]), URL(fileURLWithPath: a[i + 2]), URL(fileURLWithPath: a[i + 3])); exit(0) }
    }

    private static func wait(_ s: Double = 0.5) async { try? await Task.sleep(nanoseconds: UInt64(s * 1e9)) }
    /// Lets AppKit finish the current event, which is what closes an undo step.
    private static func settle() async {
        NSApp.postEvent(NSEvent.otherEvent(with: .applicationDefined, location: .zero, modifierFlags: [], timestamp: 0, windowNumber: 0, context: nil, subtype: 0, data1: 0, data2: 0)!, atStart: false)
        await wait(0.1)
    }
    private static func check(_ ok: Bool, _ what: String) { print(ok ? "OK   " : "FAIL ", what) }

    private static func run(_ pdf: URL, _ image: URL, _ out: URL) async {
        let doc = try! EditorDocument(contentsOf: pdf, ofType: "com.adobe.pdf")
        NSDocumentController.shared.addDocument(doc)
        doc.makeWindowControllers(); doc.showWindows()
        await wait(1.5)
        let m = doc.model!, c = m.canvas!, w = doc.windowControllers[0].window!
        func shot(_ n: String, _ win: NSWindow? = nil) {
            let v = (win ?? w).contentView!.superview!
            let r = v.bitmapImageRepForCachingDisplay(in: v.bounds)!
            v.cacheDisplay(in: v.bounds, to: r)
            try! r.representation(using: .png, properties: [:])!.write(to: out.appendingPathComponent(n + ".png"))
        }
        func at(_ p: CGPoint, _ page: Int) -> CGPoint {
            let v = c.subviews.compactMap { $0 as? PageView }.first { $0.index == page }!
            return v.convert(p.applying(c.geometry(page).toView), to: nil)
        }
        func event(_ t: NSEvent.EventType, _ p: CGPoint, _ n: Int = 1) -> NSEvent {
            NSEvent.mouseEvent(with: t, location: p, modifierFlags: [], timestamp: 0, windowNumber: w.windowNumber, context: nil, eventNumber: 0, clickCount: n, pressure: 1)!
        }
        func click(_ p: CGPoint, _ page: Int = 0, _ n: Int = 1) { let q = at(p, page); c.mouseDown(with: event(.leftMouseDown, q, n)); c.mouseUp(with: event(.leftMouseUp, q, n)) }
        func drag(_ a: CGPoint, _ b: CGPoint, _ page: Int = 0) {
            c.mouseDown(with: event(.leftMouseDown, at(a, page)))
            for i in 1...5 { let t = CGFloat(i) / 5; c.mouseDragged(with: event(.leftMouseDragged, at(CGPoint(x: a.x + (b.x - a.x) * t, y: a.y + (b.y - a.y) * t), page))) }
            c.mouseUp(with: event(.leftMouseUp, at(b, page)))
        }
        func text(_ page: Int = 0) -> String { PDFDocument(data: try! m.output())!.page(at: page)!.string ?? "" }
        func editor() -> InlineEditor? { w.firstResponder as? InlineEditor }

        shot("1-abierto")
        m.tool = .editText
        click(CGPoint(x: 120, y: 644))
        check(editor()?.string == "Importe total: 1.250,00 EUR", "clic abre editor: \(editor()?.string ?? "nil")")
        await settle()
        await wait(); shot("2-editando")
        editor()?.selectAll(nil); editor()?.insertText("Importe total: 2.500,00 EUR", replacementRange: NSRange(location: NSNotFound, length: 0))
        editor()?.onCommit?()
        check(editor() == nil, "editor cerrado")
        await settle()
        check(text().contains("2.500,00") && !text().contains("1.250,00"), "texto cambiado con la fuente original")
        await settle()
        check(m.elements(0).isEmpty, "sin capa superpuesta")
        await settle()
        click(CGPoint(x: 100, y: 664))
        editor()?.selectAll(nil); editor()?.insertText("Cliente: Ñandú & Wagner GmbH", replacementRange: NSRange(location: NSNotFound, length: 0))
        click(CGPoint(x: 500, y: 200))
        check(text().contains("Ñandú & Wagner") && !text().contains("Andina"), "texto con letras que la fuente no trae")
        await settle()

        m.tool = .addText
        click(CGPoint(x: 330, y: 340))
        editor()?.insertText("Texto nuevo\nsegunda línea", replacementRange: NSRange(location: NSNotFound, length: 0))
        m.setText { $0.toggle(.boldFontMask); $0.color = RGBA(0.8, 0, 0); $0.size = 16 }
        await wait(0.2); shot("3-texto-nuevo")
        m.tool = .select
        check(text().contains("segunda línea"), "texto añadido")
        await settle()

        m.tool = .highlight; drag(CGPoint(x: 70, y: 575), CGPoint(x: 400, y: 560))
        m.tool = .arrow; drag(CGPoint(x: 450, y: 480), CGPoint(x: 300, y: 400))
        m.tool = .select
        m.placeFile(image, page: 0, at: CGPoint(x: 160, y: 340)); m.removeBackground()
        check({ if case .image(let a)? = m.selectedElement?.kind { return a.size.width < 800 }; return false }(), "fondo de firma recortado")
        await settle()
        let before = m.selectedElement!.center
        drag(before, CGPoint(x: before.x + 20, y: before.y - 10))
        check(abs(m.selectedElement!.center.x - before.x - 20) < 1, "firma movida")
        await settle()
        let e = m.selectedElement!
        drag(CGPoint(x: e.center.x + e.size.width / 2, y: e.center.y + e.size.height / 2), CGPoint(x: e.center.x, y: e.center.y))
        check(m.selectedElement!.size.width < e.size.width * 0.6, "firma reducida")
        await settle()
        await wait(); shot("4-firma")

        c.mouseDown(with: event(.leftMouseDown, at(CGPoint(x: 90, y: 760), 0))); c.mouseUp(with: event(.leftMouseUp, at(CGPoint(x: 90, y: 760), 0)))
        drag(CGPoint(x: 90, y: 760), CGPoint(x: 480, y: 700))
        check(m.content(0).images.isEmpty && m.selectedElement != nil, "imagen original movida")
        await settle()
        m.tool = .redact; drag(CGPoint(x: 55, y: 615), CGPoint(x: 280, y: 632))
        check(!text().contains("12 de enero"), "censura elimina el texto")
        await settle()
        m.tool = .select; m.selection = nil
        await wait(); shot("5-movida-censura")

        m.pageSelection = [m.pageIDs[0]]; m.rotatePages(90)
        await wait(); shot("6-girada")
        m.tool = .addText; click(CGPoint(x: 350, y: 250)); editor()?.insertText("Derecho", replacementRange: NSRange(location: NSNotFound, length: 0)); m.tool = .select
        await wait(); shot("7-girada-texto")
        m.movePages([0], to: 3)
        check(m.elements(2).count > 3, "objetos siguen a su página")
        await settle()
        m.pageSelection = [m.pageIDs[0]]; m.deletePages()
        check(m.pageCount == 3, "página eliminada")
        await settle()
        m.insertBlank(); m.insert(files: [pdf, image], at: 1)
        check(m.pageCount == 9, "páginas insertadas: \(m.pageCount)")
        await settle()
        m.query = "proveedor"
        check(m.matches.count == 56, "búsqueda: \(m.matches.count)")
        await settle()
        m.replacement = "prestador"; m.showFind = true
        await settle()
        m.replaceAll()
        check(m.matches.isEmpty, "reemplazar todo: \(m.notice ?? "")")
        await settle()
        await wait(1); shot("8-buscar")
        m.closeFind()

        let url = out.appendingPathComponent("salida.pdf")
        try! doc.data(ofType: "com.adobe.pdf").write(to: url)
        let saved = PDFDocument(url: url)!
        check(saved.pageCount == 9, "guardado reabre")
        await settle()
        for i in 0..<saved.pageCount where saved.page(at: i)!.string?.contains("segunda") == true {
            let img = Renderer.image(saved.page(at: i)!, scale: 1.5)!
            try! NSBitmapImageRep(cgImage: img).representation(using: .png, properties: [:])!.write(to: out.appendingPathComponent("9-guardada.png"))
        }
        m.password = "x"
        check(PDFDocument(data: try! m.output())!.isLocked, "contraseña aplicada")
        await settle()
        m.password = nil
        check(doc.isDocumentEdited || doc.undoManager!.canUndo, "cambios registrados")
        await settle()
        doc.undoManager!.undo()
        check(m.matches.isEmpty && PDFDocument(data: try! m.output())!.findString("proveedor", withOptions: []).count == 56 && m.pageCount == 9, "deshacer solo el último cambio")
        await settle()
        await settle()
        doc.undoManager!.redo()
        await settle()
        var n = 0
        while doc.undoManager!.canUndo, n < 200 { doc.undoManager!.undo(); n += 1 }
        check(m.pageCount == 4 && text().contains("1.250,00") && n >= 12 && m.state.elements.values.allSatisfy(\.isEmpty), "deshacer todo (\(n)): \(m.pageCount)")
        await settle()
        while doc.undoManager!.canRedo { doc.undoManager!.redo() }
        check(m.pageCount == 9, "rehacer todo")
        await settle()
        let form = PDFDocument(), fp = PDFPage()
        form.insert(fp, at: 0)
        let field = PDFAnnotation(bounds: CGRect(x: 50, y: 600, width: 200, height: 24), forType: .widget, withProperties: nil)
        field.widgetFieldType = .text; field.fieldName = "nombre"
        let box = PDFAnnotation(bounds: CGRect(x: 50, y: 560, width: 18, height: 18), forType: .widget, withProperties: nil)
        box.widgetFieldType = .button; box.widgetControlType = .checkBoxControl; box.fieldName = "acepto"; box.buttonWidgetStateString = "Yes"
        fp.addAnnotation(field); fp.addAnnotation(box)
        let fm = EditorModel(file: try! PDFFile(data: form.dataRepresentation()!))
        fm.add(Element(.text(TextBox(string: "extra", style: TextStyle())), rect: CGRect(x: 50, y: 400, width: 40, height: 16)), page: 0, name: "")
        fm.setField(page: 0, widget: 0) { $0.widgetStringValue = "Ana Pérez" }
        fm.setField(page: 0, widget: 1) { $0.buttonWidgetState = .onState }
        let filled = PDFDocument(data: try! fm.output())!.page(at: 0)!
        check(filled.annotations.first?.widgetStringValue == "Ana Pérez" && filled.annotations.last?.buttonWidgetState == .onState, "formulario rellenado")
        check(filled.string?.contains("extra") == true, "objetos conservados tras rellenar")
        try! NSBitmapImageRep(cgImage: Renderer.image(filled, scale: 1)!).representation(using: .png, properties: [:])!.write(to: out.appendingPathComponent("12-formulario.png"))
        m.showSignatures = true
        await wait(1); if let s = w.attachedSheet { shot("10-firmar", s) }
        Welcome.show(); await wait(0.5)
        if let ww = NSApp.windows.first(where: { $0.title == "Editor PDF" }) { shot("11-inicio", ww) }
    }
}
#endif
