#include "pdfobject.h"
#include <cmath>
#include <vector>

namespace pdf {

int Obj::toInt(int def) const
{
    const double v = number(std::nan(""));
    return std::isfinite(v) && std::abs(v) < 2147483647.0 ? int(v) : def;
}

static int hexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// MARK: Lexer

void Lexer::skipSpace()
{
    while (pos < d.size()) {
        if (isSpace(d[pos])) ++pos;
        else if (d[pos] == '%') while (pos < d.size() && d[pos] != '\n' && d[pos] != '\r') ++pos;
        else return;
    }
}

std::optional<qint64> Lexer::plainInt()
{
    skipSpace();
    const qsizetype start = pos;
    qint64 v = 0;
    while (pos < d.size() && d[pos] >= '0' && d[pos] <= '9' && pos - start < 18) v = v * 10 + (d[pos++] - '0');
    if (pos == start) return std::nullopt;
    return v;
}

std::optional<Obj> Lexer::next(int depth)
{
    skipSpace();
    if (pos >= d.size() || depth > 200) return std::nullopt;
    const char c = d[pos];
    switch (c) {
    case '/': return Obj::name(readName());
    case '(': return Obj::string(readLiteral());
    case '<':
        if (pos + 1 < d.size() && d[pos + 1] == '<') { pos += 2; return readDict(depth); }
        return Obj::string(readHex());
    case '[': {
        ++pos;
        Array items;
        while (true) {
            skipSpace();
            if (pos >= d.size()) break;
            if (d[pos] == ']') { ++pos; break; }
            auto o = next(depth + 1);
            if (!o) break;
            items.append(*o);
        }
        return Obj::array(items);
    }
    case '>': case ']': case ')': case '{': case '}':
        if (c == '>' && pos + 1 < d.size() && d[pos + 1] == '>') { pos += 2; return Obj::keyword(">>"); }
        ++pos;
        return Obj::keyword(QByteArray(1, c));
    default: break;
    }
    if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
        const Obj n = readNumber();
        if (refs && n.type() == Obj::Int && n.number() >= 0) {
            const qsizetype save = pos;
            if (plainInt()) {
                skipSpace();
                if (pos < d.size() && d[pos] == 'R' && (pos + 1 >= d.size() || isSpace(d[pos + 1]) || isDelimiter(d[pos + 1]))) {
                    ++pos;
                    return Obj::ref(n.toInt());
                }
            }
            pos = save;
        }
        return n;
    }
    const qsizetype start = pos;
    while (pos < d.size() && !isSpace(d[pos]) && !isDelimiter(d[pos])) ++pos;
    const QByteArray word = d.mid(start, pos - start);
    if (word == "true") return Obj::boolean(true);
    if (word == "false") return Obj::boolean(false);
    if (word == "null") return Obj();
    return Obj::keyword(word);
}

Obj Lexer::readNumber()
{
    bool neg = false, real = false;
    double v = 0, scale = 1;
    for (; pos < d.size(); ++pos) {
        const char c = d[pos];
        if (c == '-') neg = true;
        else if (c == '+') {}
        else if (c == '.') real = true;
        else if (c >= '0' && c <= '9') {
            if (real) { scale /= 10; v += (c - '0') * scale; } else v = v * 10 + (c - '0');
        } else break;
    }
    if (neg) v = -v;
    return real || std::abs(v) > 1e15 ? Obj::real(v) : Obj::integer(qint64(v));
}

QByteArray Lexer::readName()
{
    ++pos;
    QByteArray out;
    while (pos < d.size() && !isSpace(d[pos]) && !isDelimiter(d[pos])) {
        if (d[pos] == '#' && pos + 2 < d.size() && hexDigit(d[pos + 1]) >= 0 && hexDigit(d[pos + 2]) >= 0) {
            out.append(char(hexDigit(d[pos + 1]) << 4 | hexDigit(d[pos + 2])));
            pos += 3;
        } else out.append(d[pos++]);
    }
    return out;
}

QByteArray Lexer::readLiteral()
{
    ++pos;
    QByteArray out;
    int depth = 1;
    while (pos < d.size()) {
        const char c = d[pos++];
        if (c == '(') { ++depth; out.append(c); }
        else if (c == ')') { if (--depth == 0) return out; out.append(c); }
        else if (c == '\\') {
            if (pos >= d.size()) return out;
            const char e = d[pos++];
            switch (e) {
            case 'n': out.append('\n'); break;
            case 'r': out.append('\r'); break;
            case 't': out.append('\t'); break;
            case 'b': out.append('\b'); break;
            case 'f': out.append('\f'); break;
            case '\r': if (pos < d.size() && d[pos] == '\n') ++pos; break;
            case '\n': break;
            default:
                if (e >= '0' && e <= '7') {
                    int v = e - '0';
                    for (int n = 1; n < 3 && pos < d.size() && d[pos] >= '0' && d[pos] <= '7'; ++n) v = v * 8 + (d[pos++] - '0');
                    out.append(char(v));
                } else out.append(e);
            }
        } else out.append(c);
    }
    return out;
}

QByteArray Lexer::readHex()
{
    const qsizetype start = ++pos;
    while (pos < d.size() && d[pos] != '>') ++pos;
    const QByteArray body = d.mid(start, pos - start);
    if (pos < d.size()) ++pos;
    return filters::asciiHex(body);
}

Obj Lexer::readDict(int depth)
{
    Dict dict;
    while (true) {
        skipSpace();
        if (pos >= d.size()) break;
        if (d[pos] == '>') { pos += pos + 1 < d.size() && d[pos + 1] == '>' ? 2 : 1; break; }
        auto k = next(depth + 1);
        if (!k) break;
        if (k->type() != Obj::Name) continue;
        skipSpace();
        if (pos < d.size() && d[pos] == '>') continue;
        auto v = next(depth + 1);
        if (!v) break;
        dict.insert(k->bytes(), *v);
    }
    return Obj::dict(dict);
}

// MARK: Serializer

QByteArray formatNumber(double v, int decimals)
{
    if (!std::isfinite(v)) return "0";
    if (v == std::round(v) && std::abs(v) < 1e15) return QByteArray::number(qint64(v));
    QByteArray s = QByteArray::number(v, 'f', decimals);
    while (s.endsWith('0')) s.chop(1);
    if (s.endsWith('.')) s.chop(1);
    return s == "-0" ? QByteArray("0") : s;
}

void write(const Obj &o, QByteArray &out)
{
    switch (o.type()) {
    case Obj::Null: out += "null"; break;
    case Obj::Bool: out += o.toBool() ? "true" : "false"; break;
    case Obj::Int: out += QByteArray::number(qint64(o.number())); break;
    case Obj::Real: out += formatNumber(o.number()); break;
    case Obj::Keyword: out += o.bytes(); break;
    case Obj::Ref: out += QByteArray::number(o.refId()) + " 0 R"; break;
    case Obj::Name:
        out += '/';
        for (char c : o.bytes()) {
            const uchar u = uchar(c);
            if (u <= 32 || u >= 127 || isDelimiter(c) || c == '#') out += '#' + QByteArray(1, c).toHex().toUpper();
            else out += c;
        }
        break;
    case Obj::String: out += '<' + o.bytes().toHex().toUpper() + '>'; break;
    case Obj::ArrayT: {
        out += '[';
        bool first = true;
        for (const Obj &x : o.items()) { if (!first) out += ' '; first = false; write(x, out); }
        out += ']';
        break;
    }
    case Obj::DictT:
        out += "<<";
    {
        const Dict d = o.entries();
        for (auto it = d.begin(); it != d.end(); ++it) { write(Obj::name(it.key()), out); out += ' '; write(it.value(), out); out += '\n'; }
    }
        out += ">>";
        break;
    case Obj::Stream: {
        Dict d = o.entries();
        d["Length"] = Obj::integer(o.bytes().size());
        write(Obj::dict(d), out);
        out += "\nstream\n";
        out += o.bytes();
        out += "\nendstream";
        break;
    }
    }
}

// MARK: Filters

namespace filters {

namespace {
/// Small inflate decoder. Unlike qUncompress it keeps what it could read from a damaged stream.
struct Inflater {
    const QByteArray &in;
    qsizetype pos;
    quint32 acc = 0;
    int count = 0;
    bool ok = true;
    QByteArray out;

    struct Huffman { quint16 count[16] = {}; std::vector<quint16> symbol; };

    int bits(int n)
    {
        while (count < n) {
            if (pos >= in.size()) { ok = false; return 0; }
            acc |= quint32(uchar(in[pos++])) << count;
            count += 8;
        }
        const int v = int(acc & ((1u << n) - 1));
        acc >>= n;
        count -= n;
        return v;
    }
    static Huffman build(const uchar *len, int n)
    {
        Huffman h;
        h.symbol.resize(size_t(n));
        for (int i = 0; i < n; ++i) ++h.count[len[i]];
        int offs[16] = {};
        for (int i = 1; i < 15; ++i) offs[i + 1] = offs[i] + h.count[i];
        for (int i = 0; i < n; ++i) if (len[i]) h.symbol[size_t(offs[len[i]]++)] = quint16(i);
        return h;
    }
    int decode(const Huffman &h)
    {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; ++len) {
            code |= bits(1);
            if (!ok) return -1;
            const int c = h.count[len];
            if (code - c < first) return h.symbol[size_t(index + (code - first))];
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        ok = false;
        return -1;
    }
    void codes(const Huffman &lit, const Huffman &dist)
    {
        static const int lens[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
        static const int lext[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
        static const int dists[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
        static const int dext[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
        while (ok) {
            int s = decode(lit);
            if (!ok || s == 256) return;
            if (s < 256) { out.append(char(s)); continue; }
            s -= 257;
            if (s >= 29) { ok = false; return; }
            const int len = lens[s] + bits(lext[s]), ds = decode(dist);
            if (!ok || ds < 0 || ds >= 30) { ok = false; return; }
            const qsizetype back = dists[ds] + bits(dext[ds]);
            if (back > out.size()) { ok = false; return; }
            for (int i = 0; i < len; ++i) out.append(char(out[out.size() - back]));
        }
    }
    void run()
    {
        bool last = false;
        while (ok && !last) {
            last = bits(1);
            const int type = bits(2);
            if (!ok) return;
            if (type == 0) {
                acc = 0; count = 0;
                if (pos + 4 > in.size()) return;
                const int len = uchar(in[pos]) | uchar(in[pos + 1]) << 8;
                pos += 4;
                out += in.mid(pos, len);
                pos += len;
                if (pos > in.size()) return;
            } else if (type == 1) {
                static const auto fixed = [] {
                    uchar l[320];
                    for (int i = 0; i < 288; ++i) l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
                    for (int i = 288; i < 318; ++i) l[i] = 5;
                    return std::pair(build(l, 288), build(l + 288, 30));
                }();
                codes(fixed.first, fixed.second);
            } else if (type == 2) {
                static const int order[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                const int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
                uchar l[320] = {};
                for (int i = 0; i < ncode; ++i) l[order[i]] = uchar(bits(3));
                const Huffman lc = build(l, 19);
                int i = 0;
                uchar len[320] = {};
                while (ok && i < nlen + ndist) {
                    int s = decode(lc);
                    if (!ok) return;
                    if (s < 16) { len[i++] = uchar(s); continue; }
                    int prev = 0, rep;
                    if (s == 16) { if (i == 0) { ok = false; return; } prev = len[i - 1]; rep = 3 + bits(2); }
                    else rep = s == 17 ? 3 + bits(3) : 11 + bits(7);
                    if (i + rep > nlen + ndist) { ok = false; return; }
                    while (rep--) len[i++] = uchar(prev);
                }
                if (ok) codes(build(len, nlen), build(len + nlen, ndist));
            } else return;
        }
    }
};
}

QByteArray inflate(const QByteArray &in)
{
    if (in.size() < 3) return {};
    const int b0 = uchar(in[0]), b1 = uchar(in[1]);
    const bool header = (b0 & 15) == 8 && (b0 << 8 | b1) % 31 == 0;
    Inflater z{in, header ? 2 : 0, 0, 0, true, {}};
    z.out.reserve(in.size() * 4);
    z.run();
    return z.out;
}

// qCompress adds four bytes of length before a regular zlib stream.
QByteArray deflate(const QByteArray &in) { return in.isEmpty() ? QByteArray::fromHex("789c030000000001") : qCompress(in).mid(4); }

QByteArray ascii85(const QByteArray &in)
{
    QByteArray out;
    quint32 v = 0;
    int n = 0;
    for (char c : in) {
        if (c == '~') break;
        if (c == 'z' && n == 0) { out.append(4, '\0'); continue; }
        if (c < '!' || c > 'u') continue;
        v = v * 85 + quint32(c - '!');
        if (++n == 5) { for (int i = 0; i < 4; ++i) out.append(char(v >> (24 - 8 * i))); v = 0; n = 0; }
    }
    if (n > 1) {
        for (int i = n; i < 5; ++i) v = v * 85 + 84;
        for (int i = 0; i < n - 1; ++i) out.append(char(v >> (24 - 8 * i)));
    }
    return out;
}

QByteArray asciiHex(const QByteArray &in)
{
    QByteArray out;
    int high = -1;
    for (char c : in) {
        if (c == '>') break;
        const int d = hexDigit(c);
        if (d < 0) continue;
        if (high >= 0) { out.append(char(high << 4 | d)); high = -1; } else high = d;
    }
    if (high >= 0) out.append(char(high << 4));
    return out;
}

QByteArray runLength(const QByteArray &in)
{
    QByteArray out;
    for (qsizetype i = 0; i < in.size();) {
        const int n = uchar(in[i++]);
        if (n == 128) break;
        if (n < 128) { out += in.mid(i, n + 1); i += n + 1; }
        else if (i < in.size()) out.append(257 - n, in[i++]);
    }
    return out;
}

QByteArray lzw(const QByteArray &in, int early)
{
    QByteArray out, prev;
    QList<QByteArray> table;
    auto reset = [&] { table.clear(); for (int i = 0; i < 256; ++i) table.append(QByteArray(1, char(i))); table.append(QByteArray()); table.append(QByteArray()); };
    reset();
    int width = 9, bits = 0;
    quint32 acc = 0;
    for (char b : in) {
        acc = (acc << 8 | uchar(b)) & 0xFFFFFF;
        bits += 8;
        if (bits < width) continue;
        const int code = int(acc >> (bits - width)) & ((1 << width) - 1);
        bits -= width;
        if (code == 257) break;
        if (code == 256) { reset(); width = 9; prev.clear(); continue; }
        QByteArray entry;
        if (code < table.size()) entry = table[code];
        else if (!prev.isEmpty()) entry = prev + prev[0];
        if (entry.isEmpty()) break;
        out += entry;
        if (!prev.isEmpty() && table.size() < 4096) table.append(prev + entry[0]);
        prev = entry;
        const int n = int(table.size()) + early;
        width = n >= 2048 ? 12 : n >= 1024 ? 11 : n >= 512 ? 10 : 9;
    }
    return out;
}

QByteArray unpredict(const QByteArray &in, int predictor, int colors, int bpc, int columns)
{
    if (predictor < 10 || colors <= 0 || bpc <= 0 || columns <= 0) return in;
    const int bpp = std::max(1, colors * bpc / 8), row = int((qint64(colors) * bpc * columns + 7) / 8);
    QByteArray out, prev(row, 0);
    out.reserve(in.size());
    for (qsizetype i = 0; i < in.size();) {
        const int type = uchar(in[i++]);
        QByteArray cur = in.mid(i, row);
        i += row;
        for (int x = 0; x < cur.size(); ++x) {
            const int a = x >= bpp ? uchar(cur[x - bpp]) : 0, b = uchar(prev[x]), c = x >= bpp ? uchar(prev[x - bpp]) : 0;
            int add = 0;
            if (type == 1) add = a;
            else if (type == 2) add = b;
            else if (type == 3) add = (a + b) / 2;
            else if (type == 4) {
                const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                add = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            cur[x] = char(uchar(cur[x]) + add);
        }
        out += cur;
        if (cur.size() < row) break;
        prev = cur;
    }
    return out;
}
}
}
