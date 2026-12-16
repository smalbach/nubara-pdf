import CoreGraphics
import Foundation
import PDFKit

public enum PDFCoreError: LocalizedError {
    case unreadable, locked
    public var errorDescription: String? {
        switch self {
        case .unreadable: return "El archivo no es un PDF válido o está dañado."
        case .locked: return "El PDF está protegido con contraseña."
        }
    }
}

/// A whole PDF as an object table. It is a value type, so keeping an old copy is a cheap undo snapshot.
public struct PDFFile {
    public internal(set) var objects: [Int: PDFObj] = [:]
    var root = 0
    var info: Int?
    var nextID = 1
    /// Object ids of the pages, in order. Inherited attributes are already copied into each page.
    public internal(set) var pages: [Int] = []

    public var pageCount: Int { pages.count }

    // MARK: Loading

    /// An empty document with no pages.
    public init() {
        root = add(.dict(["Type": .name("Catalog")]))
        syncPageTree()
    }

    public init(data: Data, password: String? = nil) throws {
        if let file = try? PDFFile(parsing: Bytes(data)) { self = file; return }
        // Encrypted or damaged: let PDFKit open it and write a clean copy.
        guard let doc = PDFDocument(data: data) else { throw PDFCoreError.unreadable }
        if doc.isLocked { guard let password, doc.unlock(withPassword: password) else { throw PDFCoreError.locked } }
        self = try PDFFile(normalizing: doc)
    }

    /// Rebuilds the table from a PDFKit document, for instance after filling form fields.
    public init(normalizing doc: PDFDocument) throws {
        if let d = doc.dataRepresentation(), let file = try? PDFFile(parsing: Bytes(d)) { self = file; return }
        // Still encrypted: move the pages to a new, unprotected document.
        let copy = PDFDocument()
        for i in 0..<doc.pageCount { if let p = doc.page(at: i)?.copy() as? PDFPage { copy.insert(p, at: copy.pageCount) } }
        guard copy.pageCount > 0, let d = copy.dataRepresentation() else { throw PDFCoreError.unreadable }
        self = try PDFFile(parsing: Bytes(d))
    }

    private enum Entry { case offset(Int), packed(Int, Int) }

    private init(parsing bytes: Bytes) throws {
        // Some files carry junk before the header, and their offsets count from it.
        let head = bytes.prefix(1024)
        guard let base = Self.find("%PDF-", in: head, from: 0), let sx = Self.findLast("startxref", in: bytes) else { throw PDFCoreError.unreadable }
        var lex = Lexer(bytes, pos: sx + 9, allowRefs: true)
        guard var offset = lex.plainInt() else { throw PDFCoreError.unreadable }
        var entries: [Int: Entry] = [:], free = Set<Int>(), trailer: [String: PDFObj] = [:]
        var seen = Set<Int>(), queue: [Int] = []
        while true {
            if seen.insert(offset).inserted {
                let t = try Self.readXref(bytes, at: offset + base, base: base, into: &entries, free: &free)
                for (k, v) in t where trailer[k] == nil { trailer[k] = v }
                if let x = t["XRefStm"]?.intValue { queue.append(x) }
                if let p = t["Prev"]?.intValue { queue.append(p) }
            }
            guard !queue.isEmpty else { break }
            offset = queue.removeFirst()
        }
        guard trailer["Encrypt"] == nil || trailer["Encrypt"]!.isNull else { throw PDFCoreError.locked }
        guard let r = trailer["Root"]?.refValue else { throw PDFCoreError.unreadable }
        root = r
        info = trailer["Info"]?.refValue

        var packed: [Int: [(Int, Int)]] = [:]
        for (num, e) in entries {
            switch e {
            case .offset(let o): if let obj = Self.readObject(bytes, at: o, expecting: num, base: base, entries: entries) { objects[num] = obj }
            case .packed(let s, let i): packed[s, default: []].append((num, i))
            }
        }
        for (container, list) in packed {
            guard case .stream(let d, _)? = objects[container], let n = d["N"]?.intValue, let first = d["First"]?.intValue,
                  let data = decoded(objects[container]!) else { throw PDFCoreError.unreadable }
            var h = Lexer(data, allowRefs: true)
            var index: [(Int, Int)] = []
            for _ in 0..<max(0, n) { if let a = h.plainInt(), let b = h.plainInt() { index.append((a, b)) } }
            for (num, i) in list {
                let pair = i < index.count && index[i].0 == num ? index[i] : index.first { $0.0 == num }
                guard let pair, first + pair.1 < data.count else { continue }
                var l = Lexer(data, pos: first + pair.1, allowRefs: true)
                if let o = l.next() { objects[num] = o }
            }
        }
        for c in packed.keys { objects[c] = nil }
        nextID = (objects.keys.max() ?? 0) + 1

        guard let catalog = objects[root]?.dictValue, let top = catalog["Pages"] else { throw PDFCoreError.unreadable }
        var visited = Set<Int>()
        collectPages(top, inherited: [:], visited: &visited)
        guard !pages.isEmpty else { throw PDFCoreError.unreadable }
        syncPageTree()
    }

    static func find(_ s: String, in b: ArraySlice<UInt8>, from: Int) -> Int? {
        let p = Array(s.utf8)
        guard b.count >= p.count else { return nil }
        var i = max(from, b.startIndex)
        while i <= b.endIndex - p.count {
            if b[i] == p[0], b[i..<i + p.count].elementsEqual(p) { return i }
            i += 1
        }
        return nil
    }

    private static func findLast(_ s: String, in b: Bytes) -> Int? {
        let p = Array(s.utf8)
        var i = b.count - p.count
        while i >= 0 { if b[i] == p[0], b[i..<i + p.count].elementsEqual(p) { return i }; i -= 1 }
        return nil
    }

    private static func readXref(_ b: Bytes, at pos: Int, base: Int, into e: inout [Int: Entry], free: inout Set<Int>) throws -> [String: PDFObj] {
        guard pos >= 0, pos < b.count else { throw PDFCoreError.unreadable }
        var l = Lexer(b, pos: pos, allowRefs: true)
        guard let first = l.next() else { throw PDFCoreError.unreadable }
        if case .keyword("xref") = first {
            while true {
                let save = l.pos
                guard let start = l.plainInt(), let count = l.plainInt() else { l.pos = save; break }
                for i in 0..<count {
                    guard let off = l.plainInt(), l.plainInt() != nil, case .keyword(let k)? = l.next() else { throw PDFCoreError.unreadable }
                    let n = start + i
                    guard e[n] == nil, !free.contains(n) else { continue }
                    if k == "n" { e[n] = .offset(off + base) } else { free.insert(n) }
                }
            }
            guard case .keyword("trailer")? = l.next(), case .dict(let t)? = l.next() else { throw PDFCoreError.unreadable }
            return t
        }
        guard case .int = first, let obj = readObject(b, at: pos, expecting: nil, base: base, entries: [:]),
              case .stream(let d, _) = obj, let w = d["W"]?.arrayValue?.compactMap(\.intValue), w.count == 3, w.allSatisfy({ 0...8 ~= $0 }),
              let data = PDFFile.decode(obj, resolve: { $0 ?? .null }) else { throw PDFCoreError.unreadable }
        let index = d["Index"]?.arrayValue?.compactMap(\.intValue) ?? [0, d["Size"]?.intValue ?? 0]
        var p = 0
        func field(_ n: Int, _ def: Int) -> Int {
            guard n > 0 else { return def }
            var v = 0
            for _ in 0..<n { v = v << 8 | Int(data[p]); p += 1 }
            return v
        }
        for s in stride(from: 0, to: index.count - 1, by: 2) {
            for i in 0..<max(0, index[s + 1]) {
                guard p + w[0] + w[1] + w[2] <= data.count else { break }
                let t = field(w[0], 1), a = field(w[1], 0), c = field(w[2], 0), n = index[s] + i
                guard e[n] == nil, !free.contains(n) else { continue }
                switch t {
                case 1: e[n] = .offset(a + base)
                case 2: e[n] = .packed(a, c)
                default: free.insert(n)
                }
            }
        }
        return d
    }

    private static func readObject(_ b: Bytes, at pos: Int, expecting: Int?, base: Int, entries: [Int: Entry]) -> PDFObj? {
        guard pos >= 0, pos < b.count else { return nil }
        var l = Lexer(b, pos: pos, allowRefs: true)
        guard let n = l.plainInt(), expecting == nil || n == expecting, l.plainInt() != nil,
              case .keyword("obj")? = l.next(), let o = l.next() else { return nil }
        guard case .dict(let d) = o else { return o }
        let save = l.pos
        guard case .keyword("stream")? = l.next() else { l.pos = save; return o }
        var s = l.pos
        if s < b.count, b[s] == 13 { s += 1 }
        if s < b.count, b[s] == 10 { s += 1 }
        var length = d["Length"]?.intValue
        if let r = d["Length"]?.refValue, case .offset(let lo)? = entries[r] {
            length = readObject(b, at: lo, expecting: r, base: base, entries: [:])?.intValue
        }
        if let len = length, len >= 0, s + len <= b.count {
            var t = Lexer(b, pos: s + len)
            if case .keyword("endstream")? = t.next() { return .stream(d, b[s..<s + len]) }
        }
        guard var e = find("endstream", in: b[...], from: s) else { return nil }
        if e > s, b[e - 1] == 10 { e -= 1 }
        if e > s, b[e - 1] == 13 { e -= 1 }
        return .stream(d, b[s..<e])
    }

    private mutating func collectPages(_ node: PDFObj, inherited: [String: PDFObj], visited: inout Set<Int>) {
        guard let id = node.refValue, visited.insert(id).inserted, var d = objects[id]?.dictValue else { return }
        var inh = inherited
        for k in ["Resources", "MediaBox", "CropBox", "Rotate"] { if let v = d[k] { inh[k] = v } }
        if let kids = resolve(d["Kids"]).arrayValue {
            for k in kids { collectPages(k, inherited: inh, visited: &visited) }
            objects[id] = nil
        } else {
            for (k, v) in inh { d[k] = v }
            objects[id] = .dict(d)
            pages.append(id)
        }
    }

    /// Writes `pages` back as a flat page tree.
    mutating func syncPageTree() {
        var catalog = objects[root]?.dictValue ?? [:]
        let tree = catalog["Pages"]?.refValue ?? newID()
        objects[tree] = .dict(["Type": .name("Pages"), "Kids": .array(pages.map { .ref($0) }), "Count": .int(pages.count)])
        catalog["Pages"] = .ref(tree)
        objects[root] = .dict(catalog)
        for p in pages {
            guard var d = objects[p]?.dictValue, d["Parent"]?.refValue != tree else { continue }
            d["Parent"] = .ref(tree)
            objects[p] = .dict(d)
        }
    }

    // MARK: Access

    mutating func newID() -> Int { defer { nextID += 1 }; return nextID }

    @discardableResult mutating func add(_ o: PDFObj) -> Int {
        let id = newID()
        objects[id] = o
        return id
    }

    mutating func addStream(_ bytes: Bytes, _ dict: [String: PDFObj] = [:]) -> Int {
        var d = dict
        d["Filter"] = .name("FlateDecode")
        d["DecodeParms"] = nil
        return add(.stream(d, Filters.deflate(bytes)[...]))
    }

    public func resolve(_ o: PDFObj?) -> PDFObj {
        var cur = o ?? .null
        for _ in 0..<20 {
            guard case .ref(let r) = cur else { return cur }
            cur = objects[r] ?? .null
        }
        return .null
    }

    func decoded(_ o: PDFObj) -> Bytes? { Self.decode(resolve(o), resolve: { self.resolve($0) }) }

    /// Decoded bytes of a stream, or nil when it uses an image codec such as JPEG.
    static func decode(_ o: PDFObj, resolve: (PDFObj?) -> PDFObj) -> Bytes? {
        guard case .stream(let d, let raw) = o else { return nil }
        let f = resolve(d["Filter"] ?? d["F"]), p = resolve(d["DecodeParms"] ?? d["DP"])
        let filters = f.nameValue.map { [$0] } ?? f.arrayValue?.compactMap { resolve($0).nameValue } ?? []
        let parms = p.arrayValue?.map { resolve($0).dictValue ?? [:] } ?? [p.dictValue ?? [:]]
        if filters.isEmpty { return Bytes(raw) }
        var data = raw
        for (i, name) in filters.enumerated() {
            let pd = i < parms.count ? parms[i] : [:]
            func num(_ k: String, _ def: Int) -> Int { resolve(pd[k]).intValue ?? def }
            var out: Bytes
            switch name {
            case "FlateDecode", "Fl": out = Filters.inflate(data)
            case "LZWDecode", "LZW": out = Filters.lzw(data, early: num("EarlyChange", 1))
            case "ASCII85Decode", "A85": out = Filters.ascii85(data)
            case "ASCIIHexDecode", "AHx": out = Filters.asciiHex(data)
            case "RunLengthDecode", "RL": out = Filters.runLength(data)
            default: return nil
            }
            if name.hasPrefix("F") || name.hasPrefix("L") {
                out = Filters.unpredict(out, predictor: num("Predictor", 1), colors: num("Colors", 1), bpc: num("BitsPerComponent", 8), columns: num("Columns", 1))
            }
            data = out[...]
        }
        return Bytes(data)
    }

    func rect(_ o: PDFObj?) -> CGRect? {
        guard let a = resolve(o).arrayValue?.compactMap({ resolve($0).number }), a.count == 4 else { return nil }
        return CGRect(x: min(a[0], a[2]), y: min(a[1], a[3]), width: abs(a[2] - a[0]), height: abs(a[3] - a[1]))
    }

    public func mediaBox(_ page: Int) -> CGRect {
        guard let r = rect(objects[pages[page]]?.dictValue?["MediaBox"]), r.width > 0, r.height > 0 else { return CGRect(x: 0, y: 0, width: 612, height: 792) }
        return r
    }

    /// The visible area, in unrotated page space.
    public func cropBox(_ page: Int) -> CGRect {
        let m = mediaBox(page)
        guard let c = rect(objects[pages[page]]?.dictValue?["CropBox"])?.intersection(m), !c.isNull, c.width > 0, c.height > 0 else { return m }
        return c
    }

    public func rotation(_ page: Int) -> Int {
        let r = resolve(objects[pages[page]]?.dictValue?["Rotate"]).intValue ?? 0
        return ((r / 90 * 90) % 360 + 360) % 360
    }

    // MARK: Writing

    func refs(in o: PDFObj, _ visit: (Int) -> Void) {
        switch o {
        case .ref(let r): visit(r)
        case .array(let a): for x in a { refs(in: x, visit) }
        case .dict(let d), .stream(let d, _): for x in d.values { refs(in: x, visit) }
        default: break
        }
    }

    /// Serializes only what is still reachable, so removed text and pages are really gone from the file.
    public func data() -> Data {
        var live = Set<Int>(), stack = [root] + (info.map { [$0] } ?? [])
        while let id = stack.popLast() {
            guard let o = objects[id], live.insert(id).inserted else { continue }
            refs(in: o) { if !live.contains($0) { stack.append($0) } }
        }
        var out = Bytes("%PDF-1.7\n%".utf8) + [0xE2, 0xE3, 0xCF, 0xD3, 10]
        let ids = live.sorted(), size = (ids.last ?? 0) + 1
        var offsets = [Int](repeating: 0, count: size)
        for id in ids {
            offsets[id] = out.count
            out += "\(id) 0 obj\n".utf8
            write(objects[id]!, to: &out)
            out += "\nendobj\n".utf8
        }
        let xref = out.count
        out += "xref\n0 \(size)\n".utf8
        for (i, o) in offsets.enumerated() {
            if o == 0 { out += (i == 0 ? "0000000000 65535 f \n" : "0000000000 00001 f \n").utf8; continue }
            let s = String(o)
            out += (String(repeating: "0", count: max(0, 10 - s.count)) + s + " 00000 n \n").utf8
        }
        var t: [String: PDFObj] = ["Size": .int(size), "Root": .ref(root)]
        if let info, live.contains(info) { t["Info"] = .ref(info) }
        out += "trailer\n".utf8
        write(.dict(t), to: &out)
        out += "\nstartxref\n\(xref)\n%%EOF\n".utf8
        return Data(out)
    }
}
