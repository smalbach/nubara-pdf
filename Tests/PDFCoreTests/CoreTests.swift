import AppKit
import PDFKit
import Testing
@testable import PDFCore

func makePDF(pages: Int = 1, size: CGSize = CGSize(width: 400, height: 300), _ draw: (Int, CGContext) -> Void) -> Data {
    let data = NSMutableData()
    var box = CGRect(origin: .zero, size: size)
    let ctx = CGContext(consumer: CGDataConsumer(data: data)!, mediaBox: &box, nil)!
    for i in 0..<pages { ctx.beginPDFPage(nil); draw(i, ctx); ctx.endPDFPage() }
    ctx.closePDF()
    return data as Data
}

func text(_ s: String, _ x: Double, _ y: Double, _ c: CGContext, font: String = "Helvetica", size: Double = 14) {
    c.textPosition = CGPoint(x: x, y: y)
    CTLineDraw(CTLineCreateWithAttributedString(NSAttributedString(string: s, attributes: [.font: NSFont(name: font, size: size)!])), c)
}

func string(_ f: PDFFile, _ page: Int = 0) -> String { PDFDocument(data: f.data())!.page(at: page)!.string ?? "" }

func pixel(_ f: PDFFile, _ p: CGPoint) -> [Int] {
    let page = CGPDFDocument(CGDataProvider(data: f.data() as CFData)!)!.page(at: 1)!
    let c = CGContext(data: nil, width: 1, height: 1, bitsPerComponent: 8, bytesPerRow: 4, space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    c.setFillColor(.white); c.fill(CGRect(x: 0, y: 0, width: 1, height: 1))
    c.translateBy(x: -p.x, y: -p.y)
    c.drawPDFPage(page)
    return (0..<3).map { Int(c.data!.assumingMemoryBound(to: UInt8.self)[$0]) }
}

func solidImage(_ color: CGColor) -> CGImage {
    let c = CGContext(data: nil, width: 50, height: 50, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    c.setFillColor(color); c.fill(CGRect(x: 0, y: 0, width: 50, height: 50))
    return c.makeImage()!
}

@Test func findsRunsWithStyle() throws {
    let f = try PDFFile(data: makePDF { _, c in
        c.setFillColor(CGColor(srgbRed: 1, green: 0, blue: 0, alpha: 1))
        text("Factura número 123", 50, 200, c, font: "TimesNewRomanPSMT", size: 18)
        text("Total", 300, 200, c)
    })
    let runs = f.content(ofPage: 0).runs
    #expect(runs.map(\.text).sorted() == ["Factura número 123", "Total"])
    let r = try #require(runs.first { $0.text.hasPrefix("Factura") })
    #expect(abs(r.fontSize - 18) < 0.1)
    #expect(r.fontName.contains("Times"))
    #expect(abs(r.baseline.x - 50) < 1 && abs(r.baseline.y - 200) < 0.5)
}

@Test func removedTextIsGone() throws {
    var f = try PDFFile(data: makePDF { _, c in text("Secreto", 50, 200, c); text("Público", 50, 100, c) })
    let runs = f.content(ofPage: 0).runs
    f.removeText(runs.filter { $0.text == "Secreto" }, page: 0)
    #expect(!string(f).contains("Secreto"))
    #expect(string(f).contains("Público"))
}

@Test func replacesInPlaceWithEmbeddedFont() throws {
    var f = try PDFFile(data: makePDF { _, c in text("Total 1200 pesos", 50, 200, c); text("3456789", 50, 100, c) })
    let run = try #require(f.content(ofPage: 0).runs.first { $0.text.hasPrefix("Total") })
    let replaced = f.replaceText(run, with: "Total 98700 pesos", page: 0)
    #expect(replaced)
    #expect(string(f).contains("Total 98700 pesos"))
    #expect(string(f).contains("3456789"))
    let after = try #require(f.content(ofPage: 0).runs.first { $0.text.hasPrefix("Total") })
    #expect(abs(after.baseline.x - run.baseline.x) < 0.01)
    #expect(after.fontName == run.fontName)
    // "Ñ" is not in the subset: the engine must decline and change nothing.
    let before = f.data()
    let declined = !f.replaceText(after, with: "Ñandú", page: 0)
    #expect(declined)
    #expect(f.data() == before)
}

@Test func pageOperations() throws {
    var f = try PDFFile(data: makePDF(pages: 5) { i, c in text("Page \(i)", 50, 200, c) })
    func order() -> [String] { let d = PDFDocument(data: f.data())!; return (0..<d.pageCount).map { (d.page(at: $0)?.string ?? "").trimmingCharacters(in: .whitespacesAndNewlines) } }
    f.deletePages([1])
    #expect(order() == ["Page 0", "Page 2", "Page 3", "Page 4"])
    f.movePages([0], to: 3)
    #expect(order() == ["Page 2", "Page 3", "Page 0", "Page 4"])
    f.movePages([2, 3], to: 0)
    #expect(order() == ["Page 0", "Page 4", "Page 2", "Page 3"])
    let copy = f
    f.insertPages(from: copy, [1], at: 2)
    #expect(order() == ["Page 0", "Page 4", "Page 4", "Page 2", "Page 3"])
    f.insertBlankPage(size: CGSize(width: 200, height: 200), at: 0)
    #expect(order().first == "" && f.pageCount == 6)
    f.rotatePages([1], by: 90); f.rotatePages([1], by: 180)
    #expect(PDFDocument(data: f.data())!.page(at: 1)!.rotation == 270)
    let x = f.extracting([1, 5])
    #expect(x.pageCount == 2 && x.data().count < f.data().count)
}

@Test func stampKeepsBothLayersAndStaysEditable() throws {
    var f = try PDFFile(data: makePDF { _, c in c.scaleBy(x: 0.5, y: 0.5); text("Base", 100, 400, c) })
    try f.stamp(makePDF { _, c in text("Encima", 50, 100, c) }, onPage: 0)
    f = try PDFFile(data: f.data())
    let runs = f.content(ofPage: 0).runs
    #expect(Set(runs.map(\.text)) == ["Base", "Encima"])
    let over = try #require(runs.first { $0.text == "Encima" })
    #expect(abs(over.baseline.x - 50) < 0.5 && abs(over.baseline.y - 100) < 0.5)
    f.removeText([over], page: 0)
    #expect(!string(f).contains("Encima") && string(f).contains("Base"))
}

@Test func imagesCanBeFoundLiftedAndRemoved() throws {
    var f = try PDFFile(data: makePDF { _, c in c.draw(solidImage(CGColor(srgbRed: 1, green: 0, blue: 0, alpha: 1)), in: CGRect(x: 100, y: 100, width: 80, height: 40)) })
    let img = try #require(f.content(ofPage: 0).images.first)
    #expect(abs(img.rect.minX - 100) < 0.1 && abs(img.rect.width - 80) < 0.1)
    let lifted = try PDFFile(data: f.extractImage(img))
    #expect(pixel(lifted, CGPoint(x: 40, y: 20))[0] > 200 && pixel(lifted, CGPoint(x: 40, y: 20))[1] < 60)
    f.removeImages([img], page: 0)
    #expect(pixel(f, CGPoint(x: 120, y: 120)) == [255, 255, 255])
}

@Test func redactionBlackensPixelsAndDeletesText() throws {
    for nested in [false, true] {
        let pdf = makePDF { _, c in
            c.draw(solidImage(CGColor(srgbRed: 1, green: 0, blue: 0, alpha: 1)), in: CGRect(x: 100, y: 100, width: 80, height: 40))
            text("Clave", 105, 110, c); text("Visible", 105, 200, c)
        }
        var f = try PDFFile(data: pdf)
        if nested { f = try PDFFile(data: makePDF { _, _ in }); try f.stamp(pdf, onPage: 0) }
        f.redact(CGRect(x: 90, y: 95, width: 50, height: 60), page: 0)
        #expect(!string(f).contains("Clave") && string(f).contains("Visible"))
        #expect(pixel(f, CGPoint(x: 120, y: 120)) == [0, 0, 0])
        #expect(pixel(f, CGPoint(x: 165, y: 120))[0] > 200)
    }
}

@Test func opensEncryptedFiles() throws {
    let doc = PDFDocument(data: makePDF { _, c in text("Hola", 50, 100, c) })!
    let data = try #require(doc.dataRepresentation(options: [PDFDocumentWriteOption.userPasswordOption: "abc", PDFDocumentWriteOption.ownerPasswordOption: "abc"]))
    #expect(throws: PDFCoreError.self) { try PDFFile(data: data) }
    let f = try PDFFile(data: data, password: "abc")
    #expect(string(f).contains("Hola"))
}

/// Round-trips PDFs found on this Mac: same text after saving, and a word edited on each sampled page.
@Test func realFiles() throws {
    let dirs = ["/usr/share/doc/bash", "/usr/share/cups/ipptool", "/Library/Developer/CommandLineTools/Library/Developer"]
    for dir in dirs {
        for name in (try? FileManager.default.contentsOfDirectory(atPath: dir)) ?? [] where name.hasSuffix(".pdf") {
            let data = try Data(contentsOf: URL(fileURLWithPath: dir + "/" + name))
            guard let original = PDFDocument(data: data), original.pageCount > 0 else { continue }
            let t0 = Date()
            var f = try PDFFile(data: data)
            let t1 = Date()
            let saved = PDFDocument(data: f.data())!
            #expect(saved.pageCount == original.pageCount)
            var edited = 0, tried = 0
            for p in stride(from: 0, to: f.pageCount, by: max(1, f.pageCount / 8)) {
                #expect(saved.page(at: p)?.string == original.page(at: p)?.string, "\(name) p\(p)")
                let runs = f.content(ofPage: p).runs
                let mine = runs.map(\.text).joined().filter { !$0.isWhitespace }.count
                let theirs = (original.page(at: p)?.string ?? "").filter { !$0.isWhitespace }.count
                #expect(abs(mine - theirs) <= max(6, theirs / 20), "\(name) p\(p): \(mine) vs \(theirs)")
                guard let run = runs.first(where: { $0.text.count > 8 && $0.text.contains("e") }) else { continue }
                tried += 1
                if f.replaceText(run, with: run.text.replacingOccurrences(of: "e", with: "ee"), page: p) { edited += 1 }
            }
            print("\(name): \(f.pageCount) pages, parse \(String(format: "%.2f", t1.timeIntervalSince(t0)))s, edited \(edited)/\(tried)")
        }
    }
}
