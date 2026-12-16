import Compression
import Foundation

enum Filters {
    static func inflate(_ input: ArraySlice<UInt8>) -> Bytes {
        guard input.count > 2 else { return [] }
        // Compression wants raw deflate: skip the two-byte zlib header when there is one.
        let b0 = Int(input[input.startIndex]), b1 = Int(input[input.startIndex + 1])
        let hasHeader = b0 & 15 == 8 && (b0 << 8 | b1) % 31 == 0
        let body = hasHeader ? input.dropFirst(2) : input
        return run(body, COMPRESSION_STREAM_DECODE)
    }

    static func deflate(_ input: Bytes) -> Bytes {
        var out: Bytes = [0x78, 0x9C]
        out += run(input[...], COMPRESSION_STREAM_ENCODE)
        var a: UInt32 = 1, b: UInt32 = 0
        for x in input { a = (a + UInt32(x)) % 65521; b = (b + a) % 65521 }
        let adler = b << 16 | a
        for s in [24, 16, 8, 0] { out.append(UInt8(truncatingIfNeeded: adler >> UInt32(s))) }
        return out
    }

    private static func run(_ input: ArraySlice<UInt8>, _ op: compression_stream_operation) -> Bytes {
        var out = Bytes()
        let cap = 1 << 16
        let buf = UnsafeMutablePointer<UInt8>.allocate(capacity: cap)
        defer { buf.deallocate() }
        input.withUnsafeBufferPointer { src in
            var s = compression_stream(dst_ptr: buf, dst_size: cap, src_ptr: src.baseAddress ?? UnsafePointer(buf), src_size: 0, state: nil)
            guard compression_stream_init(&s, op, COMPRESSION_ZLIB) == COMPRESSION_STATUS_OK else { return }
            defer { compression_stream_destroy(&s) }
            s.src_ptr = src.baseAddress ?? UnsafePointer(buf)
            s.src_size = src.count
            while true {
                s.dst_ptr = buf
                s.dst_size = cap
                let st = compression_stream_process(&s, Int32(COMPRESSION_STREAM_FINALIZE.rawValue))
                let produced = cap - s.dst_size
                out.append(contentsOf: UnsafeBufferPointer(start: buf, count: produced))
                // Damaged streams keep whatever decoded before the error.
                if st != COMPRESSION_STATUS_OK || (produced == 0 && s.src_size == 0) { break }
            }
        }
        return out
    }

    static func ascii85(_ input: ArraySlice<UInt8>) -> Bytes {
        var out = Bytes(), group: [UInt32] = []
        func flush(_ g: [UInt32], _ n: Int) {
            var v: UInt32 = 0
            for d in g { v = v &* 85 &+ d }
            for i in 0..<n { out.append(UInt8(truncatingIfNeeded: v >> UInt32(24 - 8 * i))) }
        }
        for b in input {
            if b == 0x7E { break }
            if b == 0x7A, group.isEmpty { out += [0, 0, 0, 0]; continue }
            guard b >= 0x21, b <= 0x75 else { continue }
            group.append(UInt32(b - 0x21))
            if group.count == 5 { flush(group, 4); group = [] }
        }
        if group.count > 1 {
            let n = group.count - 1
            flush(group + Array(repeating: 84, count: 5 - group.count), n)
        }
        return out
    }

    static func asciiHex(_ input: ArraySlice<UInt8>) -> Bytes {
        var out = Bytes(), high: UInt8?
        for b in input {
            if b == 0x3E { break }
            guard let d = hexDigit(b) else { continue }
            if let h = high { out.append(h << 4 | d); high = nil } else { high = d }
        }
        if let h = high { out.append(h << 4) }
        return out
    }

    static func runLength(_ input: ArraySlice<UInt8>) -> Bytes {
        var out = Bytes(), i = input.startIndex
        while i < input.endIndex {
            let n = Int(input[i]); i += 1
            if n == 128 { break }
            if n < 128 { let e = min(i + n + 1, input.endIndex); out += input[i..<e]; i = e }
            else if i < input.endIndex { out += repeatElement(input[i], count: 257 - n); i += 1 }
        }
        return out
    }

    static func lzw(_ input: ArraySlice<UInt8>, early: Int) -> Bytes {
        var out = Bytes(), table: [Bytes] = []
        func reset() { table = (0..<256).map { [UInt8($0)] } + [[], []] }
        reset()
        var width = 9, acc = 0, bits = 0, prev: Bytes?
        for b in input {
            acc = (acc << 8 | Int(b)) & 0xFFFFFF; bits += 8
            guard bits >= width else { continue }
            let code = acc >> (bits - width) & (1 << width - 1)
            bits -= width
            if code == 257 { break }
            if code == 256 { reset(); width = 9; prev = nil; continue }
            let entry: Bytes
            if code < table.count { entry = table[code] }
            else if let p = prev { entry = p + [p[0]] }
            else { break }
            out += entry
            if let p = prev, table.count < 4096 { table.append(p + [entry[0]]) }
            prev = entry
            let n = table.count + early
            width = n >= 2048 ? 12 : n >= 1024 ? 11 : n >= 512 ? 10 : 9
        }
        return out
    }

    static func unpredict(_ data: Bytes, predictor: Int, colors: Int, bpc: Int, columns: Int) -> Bytes {
        guard predictor >= 10, colors > 0, bpc > 0, columns > 0 else { return data }
        let bpp = max(1, colors * bpc / 8), row = (colors * bpc * columns + 7) / 8
        var out = Bytes(), prev = Bytes(repeating: 0, count: row), i = 0
        out.reserveCapacity(data.count)
        while i < data.count {
            let type = data[i]; i += 1
            var cur = Bytes(data[i..<min(i + row, data.count)])
            i += row
            let n = cur.count
            for x in 0..<n {
                let a = x >= bpp ? Int(cur[x - bpp]) : 0, b = Int(prev[x]), c = x >= bpp ? Int(prev[x - bpp]) : 0
                let add: Int
                switch type {
                case 1: add = a
                case 2: add = b
                case 3: add = (a + b) / 2
                case 4:
                    let p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c)
                    add = pa <= pb && pa <= pc ? a : pb <= pc ? b : c
                default: add = 0
                }
                cur[x] = UInt8(truncatingIfNeeded: Int(cur[x]) + add)
            }
            out += cur
            if n < row { break }
            prev = cur
        }
        return out
    }
}
