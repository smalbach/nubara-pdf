import CoreGraphics
import Foundation

extension PDFFile {
    public mutating func deletePages(_ set: IndexSet) {
        for i in set.sorted(by: >) where pages.indices.contains(i) {
            // Dropping the object itself keeps bookmarks or links from holding the deleted content.
            objects[pages.remove(at: i)] = nil
        }
        syncPageTree()
    }

    /// Moves pages so that they land before the page that was at `destination`.
    public mutating func movePages(_ set: IndexSet, to destination: Int) {
        let moving = set.map { pages[$0] }
        let at = destination - set.count(in: 0..<max(0, destination))
        for i in set.sorted(by: >) { pages.remove(at: i) }
        pages.insert(contentsOf: moving, at: min(max(0, at), pages.count))
        syncPageTree()
    }

    public mutating func rotatePages(_ set: IndexSet, by degrees: Int) {
        for i in set where pages.indices.contains(i) {
            let r = ((rotation(i) + degrees) % 360 + 360) % 360
            setPageKey(i, "Rotate", .int(r))
        }
    }

    public mutating func setCropBox(_ page: Int, _ r: CGRect) {
        setPageKey(page, "CropBox", .array([r.minX, r.minY, r.maxX, r.maxY].map { .real($0) }))
    }

    mutating func setPageKey(_ page: Int, _ key: String, _ value: PDFObj?) {
        guard var d = objects[pages[page]]?.dictValue else { return }
        d[key] = value
        objects[pages[page]] = .dict(d)
    }

    public mutating func insertBlankPage(size: CGSize, at index: Int) {
        let id = add(.dict([
            "Type": .name("Page"), "Resources": .dict([:]),
            "MediaBox": .array([.int(0), .int(0), .real(size.width), .real(size.height)]),
        ]))
        pages.insert(id, at: min(max(0, index), pages.count))
        syncPageTree()
    }

    /// Copies pages from another document (or from a copy of this one).
    public mutating func insertPages(from src: PDFFile, _ indices: IndexSet, at index: Int) {
        let wanted = indices.filter { src.pages.indices.contains($0) }.map { src.pages[$0] }
        guard !wanted.isEmpty else { return }
        var map: [Int: Int] = [:], imported: [Int] = []
        // Links to pages that stay behind must not drag them in.
        let blocked = Set(src.pages).subtracting(wanted)
        for p in wanted { imported.append(importObject(p, from: src, map: &map, blocked: blocked)) }

        // Keep imported form fields alive.
        let srcForm = src.resolve(src.objects[src.root]?.dictValue?["AcroForm"]).dictValue
        if let srcForm {
            var roots: [PDFObj] = []
            for f in src.resolve(srcForm["Fields"]).arrayValue ?? [] { if let r = f.refValue, let m = map[r] { roots.append(.ref(m)) } }
            if !roots.isEmpty, var catalog = objects[root]?.dictValue {
                if var form = resolve(catalog["AcroForm"]).dictValue {
                    form["Fields"] = .array((resolve(form["Fields"]).arrayValue ?? []) + roots)
                    catalog["AcroForm"] = .dict(form)
                } else {
                    var form = srcForm
                    form["Fields"] = nil
                    form["XFA"] = nil
                    var copy = remap(.dict(form), from: src, map: &map, blocked: blocked).dictValue ?? [:]
                    copy["Fields"] = .array(roots)
                    catalog["AcroForm"] = .dict(copy)
                }
                objects[root] = .dict(catalog)
            }
        }
        pages.insert(contentsOf: imported, at: min(max(0, index), pages.count))
        syncPageTree()
    }

    public func extracting(_ set: IndexSet) -> PDFFile {
        var f = PDFFile()
        f.insertPages(from: self, set, at: 0)
        return f
    }

    mutating func importObject(_ id: Int, from src: PDFFile, map: inout [Int: Int], blocked: Set<Int> = []) -> Int {
        if let m = map[id] { return m }
        let top = newID()
        map[id] = top
        // Iterative, because linked lists such as outlines would overflow a recursive copy.
        var queue = [id]
        while let cur = queue.popLast() {
            var o = src.objects[cur] ?? .null
            if case .dict(var d) = o, d["Type"]?.nameValue == "Page" {
                for k in ["Parent", "StructParents", "B"] { d[k] = nil }
                o = .dict(d)
            }
            objects[map[cur]!] = rewriteRefs(o) { r in
                if blocked.contains(r) || src.objects[r] == nil { return .null }
                if let m = map[r] { return .ref(m) }
                let n = newID()
                map[r] = n
                queue.append(r)
                return .ref(n)
            }
        }
        return top
    }

    mutating func remap(_ o: PDFObj, from src: PDFFile, map: inout [Int: Int], blocked: Set<Int> = []) -> PDFObj {
        rewriteRefs(o) { r in
            blocked.contains(r) || src.objects[r] == nil ? .null : .ref(importObject(r, from: src, map: &map, blocked: blocked))
        }
    }

    private func rewriteRefs(_ o: PDFObj, _ f: (Int) -> PDFObj) -> PDFObj {
        switch o {
        case .ref(let r): return f(r)
        case .array(let a): return .array(a.map { rewriteRefs($0, f) })
        case .dict(let d): return .dict(d.mapValues { rewriteRefs($0, f) })
        case .stream(let d, let raw): return .stream(d.mapValues { rewriteRefs($0, f) }, raw)
        default: return o
        }
    }
}

extension PDFFile {
    /// Whether the file carries a certificate signature, which any change invalidates.
    public var hasDigitalSignature: Bool {
        objects.values.contains { o in
            guard let d = o.dictValue else { return false }
            return d["ByteRange"] != nil && d["Contents"] != nil
        }
    }
}
