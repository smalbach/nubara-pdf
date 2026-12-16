import Foundation

public typealias Bytes = [UInt8]

/// A parsed PDF object. Names and keywords keep their raw bytes as Latin-1 scalars so they round-trip.
public indirect enum PDFObj {
    case null
    case bool(Bool)
    case int(Int)
    case real(Double)
    case name(String)
    case string(Bytes)
    case array([PDFObj])
    case dict([String: PDFObj])
    case stream([String: PDFObj], ArraySlice<UInt8>)
    case ref(Int)
    case keyword(String)

    public var number: Double? {
        switch self {
        case .int(let i): return Double(i)
        case .real(let r): return r
        default: return nil
        }
    }
    public var intValue: Int? {
        guard let n = number, n.isFinite, abs(n) < 1e15 else { return nil }
        return Int(n)
    }
    public var nameValue: String? { if case .name(let n) = self { return n }; return nil }
    public var arrayValue: [PDFObj]? { if case .array(let a) = self { return a }; return nil }
    public var stringValue: Bytes? { if case .string(let s) = self { return s }; return nil }
    public var refValue: Int? { if case .ref(let r) = self { return r }; return nil }
    /// The dictionary of a dict or of a stream.
    public var dictValue: [String: PDFObj]? {
        switch self {
        case .dict(let d): return d
        case .stream(let d, _): return d
        default: return nil
        }
    }
    public var isNull: Bool { if case .null = self { return true }; return false }
}

func latin1(_ bytes: some Sequence<UInt8>) -> String {
    var s = String.UnicodeScalarView()
    for b in bytes { s.append(Unicode.Scalar(b)) }
    return String(s)
}

func latin1Bytes(_ s: String) -> Bytes { s.unicodeScalars.map { UInt8(truncatingIfNeeded: $0.value) } }

@inline(__always) func isSpace(_ b: UInt8) -> Bool { b == 32 || b == 10 || b == 13 || b == 9 || b == 12 || b == 0 }
@inline(__always) func isDelimiter(_ b: UInt8) -> Bool {
    switch b {
    case 0x28, 0x29, 0x3C, 0x3E, 0x5B, 0x5D, 0x7B, 0x7D, 0x2F, 0x25: return true
    default: return false
    }
}
func hexDigit(_ b: UInt8) -> UInt8? {
    switch b {
    case 0x30...0x39: return b - 0x30
    case 0x41...0x46: return b - 0x41 + 10
    case 0x61...0x66: return b - 0x61 + 10
    default: return nil
    }
}

// MARK: - Lexer

/// Reads PDF objects and bare keywords. Used for files, content streams and CMaps.
struct Lexer {
    let bytes: Bytes
    var pos: Int
    private let end: Int
    /// `N G R` only means a reference inside files, never in content streams.
    let allowRefs: Bool

    init(_ bytes: Bytes, pos: Int = 0, allowRefs: Bool = false) {
        self.bytes = bytes
        self.pos = pos
        self.end = bytes.count
        self.allowRefs = allowRefs
    }

    mutating func skipSpace() {
        while pos < end {
            let b = bytes[pos]
            if isSpace(b) { pos += 1 }
            else if b == 0x25 { while pos < end, bytes[pos] != 10, bytes[pos] != 13 { pos += 1 } }
            else { return }
        }
    }

    mutating func next(depth: Int = 0) -> PDFObj? {
        skipSpace()
        guard pos < end, depth < 200 else { return nil }
        let b = bytes[pos]
        switch b {
        case 0x2F: return .name(readName())
        case 0x28: return .string(readLiteral())
        case 0x3C:
            if pos + 1 < end, bytes[pos + 1] == 0x3C { pos += 2; return readDict(depth) }
            return .string(readHex())
        case 0x5B:
            pos += 1
            var items: [PDFObj] = []
            while true {
                skipSpace()
                guard pos < end else { break }
                if bytes[pos] == 0x5D { pos += 1; break }
                guard let o = next(depth: depth + 1) else { break }
                items.append(o)
            }
            return .array(items)
        case 0x3E, 0x5D, 0x29, 0x7B, 0x7D:
            pos += (b == 0x3E && pos + 1 < end && bytes[pos + 1] == 0x3E) ? 2 : 1
            return .keyword(b == 0x3E ? ">>" : String(UnicodeScalar(b)))
        default: break
        }
        if b == 0x2B || b == 0x2D || b == 0x2E || (b >= 0x30 && b <= 0x39) {
            let n = readNumber()
            if allowRefs, case .int(let num) = n, num >= 0 {
                let save = pos
                if let gen = plainInt(), gen >= 0 {
                    skipSpace()
                    if pos < end, bytes[pos] == 0x52, pos + 1 >= end || isSpace(bytes[pos + 1]) || isDelimiter(bytes[pos + 1]) {
                        pos += 1
                        return .ref(num)
                    }
                }
                pos = save
            }
            return n
        }
        let start = pos
        while pos < end, !isSpace(bytes[pos]), !isDelimiter(bytes[pos]) { pos += 1 }
        let word = latin1(bytes[start..<pos])
        switch word {
        case "true": return .bool(true)
        case "false": return .bool(false)
        case "null": return .null
        default: return .keyword(word)
        }
    }

    mutating func plainInt() -> Int? {
        skipSpace()
        let start = pos
        var v = 0
        while pos < end, bytes[pos] >= 0x30, bytes[pos] <= 0x39, pos - start < 18 { v = v * 10 + Int(bytes[pos] - 0x30); pos += 1 }
        return pos > start ? v : nil
    }

    private mutating func readNumber() -> PDFObj {
        var neg = false, isReal = false
        var v = 0.0, scale = 1.0
        while pos < end {
            let b = bytes[pos]
            if b == 0x2D { neg = true }
            else if b == 0x2B {}
            else if b == 0x2E { isReal = true }
            else if b >= 0x30, b <= 0x39 {
                if isReal { scale /= 10; v += Double(b - 0x30) * scale } else { v = v * 10 + Double(b - 0x30) }
            } else { break }
            pos += 1
        }
        if neg { v = -v }
        // Junk right after a number (e.g. "0.5abc") would otherwise loop; it is read as a keyword next.
        return isReal || abs(v) > 1e15 ? .real(v) : .int(Int(v))
    }

    private mutating func readName() -> String {
        pos += 1
        var out = Bytes()
        while pos < end, !isSpace(bytes[pos]), !isDelimiter(bytes[pos]) {
            if bytes[pos] == 0x23, pos + 2 < end, let h = hexDigit(bytes[pos + 1]), let l = hexDigit(bytes[pos + 2]) {
                out.append(h << 4 | l); pos += 3
            } else { out.append(bytes[pos]); pos += 1 }
        }
        return latin1(out)
    }

    private mutating func readLiteral() -> Bytes {
        pos += 1
        var out = Bytes(), depth = 1
        while pos < end {
            let b = bytes[pos]; pos += 1
            switch b {
            case 0x28: depth += 1; out.append(b)
            case 0x29:
                depth -= 1
                if depth == 0 { return out }
                out.append(b)
            case 0x5C:
                guard pos < end else { return out }
                let e = bytes[pos]; pos += 1
                switch e {
                case 0x6E: out.append(10)
                case 0x72: out.append(13)
                case 0x74: out.append(9)
                case 0x62: out.append(8)
                case 0x66: out.append(12)
                case 0x30...0x37:
                    var v = Int(e - 0x30), n = 1
                    while n < 3, pos < end, bytes[pos] >= 0x30, bytes[pos] <= 0x37 { v = v * 8 + Int(bytes[pos] - 0x30); pos += 1; n += 1 }
                    out.append(UInt8(truncatingIfNeeded: v))
                case 13: if pos < end, bytes[pos] == 10 { pos += 1 }
                case 10: break
                default: out.append(e)
                }
            default: out.append(b)
            }
        }
        return out
    }

    private mutating func readHex() -> Bytes {
        pos += 1
        var out = Bytes(), high: UInt8?
        while pos < end {
            let b = bytes[pos]; pos += 1
            if b == 0x3E { break }
            guard let d = hexDigit(b) else { continue }
            if let h = high { out.append(h << 4 | d); high = nil } else { high = d }
        }
        if let h = high { out.append(h << 4) }
        return out
    }

    private mutating func readDict(_ depth: Int) -> PDFObj {
        var d: [String: PDFObj] = [:]
        while true {
            skipSpace()
            guard pos < end else { break }
            if bytes[pos] == 0x3E { pos += pos + 1 < end && bytes[pos + 1] == 0x3E ? 2 : 1; break }
            guard let k = next(depth: depth + 1) else { break }
            guard case .name(let key) = k else { continue }
            skipSpace()
            if pos < end, bytes[pos] == 0x3E { continue }
            guard let v = next(depth: depth + 1) else { break }
            d[key] = v
        }
        return .dict(d)
    }
}

// MARK: - Serializer

func formatNumber(_ v: Double) -> String {
    guard v.isFinite else { return "0" }
    if v == v.rounded(), abs(v) < 1e15 { return String(Int(v)) }
    var s = String(format: "%.5f", locale: Locale(identifier: "en_US_POSIX"), v)
    while s.hasSuffix("0") { s.removeLast() }
    if s.hasSuffix(".") { s.removeLast() }
    return s == "-0" ? "0" : s
}

func write(_ o: PDFObj, to out: inout Bytes) {
    switch o {
    case .null: out += "null".utf8
    case .bool(let b): out += (b ? "true" : "false").utf8
    case .int(let i): out += String(i).utf8
    case .real(let r): out += formatNumber(r).utf8
    case .keyword(let k): out += latin1Bytes(k)
    case .ref(let r): out += "\(r) 0 R".utf8
    case .name(let n):
        out.append(0x2F)
        for b in latin1Bytes(n) {
            if b <= 32 || b >= 127 || isDelimiter(b) || b == 0x23 { out += String(format: "#%02X", b).utf8 } else { out.append(b) }
        }
    case .string(let s):
        let hex = Array("0123456789ABCDEF".utf8)
        out.append(0x3C)
        for b in s { out.append(hex[Int(b >> 4)]); out.append(hex[Int(b & 15)]) }
        out.append(0x3E)
    case .array(let a):
        out.append(0x5B)
        for (i, x) in a.enumerated() { if i > 0 { out.append(32) }; write(x, to: &out) }
        out.append(0x5D)
    case .dict(let d):
        out += "<<".utf8
        for k in d.keys.sorted() { write(.name(k), to: &out); out.append(32); write(d[k]!, to: &out); out.append(10) }
        out += ">>".utf8
    case .stream(var d, let raw):
        d["Length"] = .int(raw.count)
        write(.dict(d), to: &out)
        out += "\nstream\n".utf8
        out += raw
        out += "\nendstream".utf8
    }
}
