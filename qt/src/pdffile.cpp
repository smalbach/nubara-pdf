#include "pdffile.h"
#include "crypto.h"
#include <QCryptographicHash>
#include <algorithm>
#include <functional>

namespace pdf {

using Hash = QCryptographicHash;

// MARK: Encryption (standard security handler)

struct File::Security {
    enum Method { None, RC4, AES128, AES256 };
    QByteArray key;
    Method strings = RC4, streams = RC4;
    bool metadata = true, canModify = true;

    static QByteArray le32(quint32 v) { QByteArray b; for (int i = 0; i < 4; ++i) b.append(char(v >> (8 * i))); return b; }

    static QByteArray padded(const QByteArray &pw)
    {
        static const QByteArray pad = QByteArray::fromHex("28bf4e5e4e758a4164004e56fffa01082e2e00b6d0683e802f0ca9fe6453697a");
        return (pw + pad).left(32);
    }

    /// Revision 6 password hash.
    static QByteArray hash6(const QByteArray &pw, const QByteArray &salt, const QByteArray &udata, int revision)
    {
        QByteArray k = Hash::hash(pw + salt + udata, Hash::Sha256);
        if (revision < 6) return k;
        for (int i = 0;; ++i) {
            const QByteArray k1 = (pw + k + udata).repeated(64);
            const QByteArray e = crypto::aesEncrypt(k.left(16), k.mid(16, 16), k1);
            int mod = 0;
            for (int j = 0; j < 16; ++j) mod += uchar(e[j]);
            k = Hash::hash(e, mod % 3 == 0 ? Hash::Sha256 : mod % 3 == 1 ? Hash::Sha384 : Hash::Sha512);
            if (i >= 63 && uchar(e.back()) <= i - 31) break;
        }
        return k.left(32);
    }

    void open(const File &f, const Dict &enc, const Dict &trailer, const QByteArray &password)
    {
        auto val = [&](const char *k) { return f.resolve(enc.value(k)); };
        if (val("Filter").nameValue() != "Standard") throw Error(Error::Unreadable);
        const int v = val("V").toInt(), r = val("R").toInt();
        const QByteArray o = val("O").bytes(), u = val("U").bytes();
        const quint32 p = quint32(qint64(val("P").number()));
        const Obj em = val("EncryptMetadata");
        metadata = em.isNull() || em.toBool(true);
        int n = v == 1 ? 5 : std::clamp(val("Length").toInt(40) / 8, 5, 32);
        if (v >= 4) {
            auto method = [&](const char *which) {
                const QByteArray name = val(which).nameValue();
                const Obj cf = f.resolve(f.resolve(val("CF").entries().value(name)));
                const QByteArray m = f.resolve(cf["CFM"]).nameValue();
                return m == "V2" ? RC4 : m == "AESV2" ? AES128 : m == "AESV3" ? AES256 : None;
            };
            streams = method("StmF");
            strings = method("StrF");
            if (v == 4) n = 16;
        }
        bool owner = false;
        if (r >= 5) {
            const QByteArray pw = password.left(127), zero(16, 0), u48 = u.left(48);
            if (o.size() < 48 || u.size() < 48) throw Error(Error::Unreadable);
            if (hash6(pw, o.mid(32, 8), u48, r) == o.left(32)) {
                owner = true;
                key = crypto::aesDecrypt(hash6(pw, o.mid(40, 8), u48, r), zero, val("OE").bytes().left(32));
            } else if (hash6(pw, u.mid(32, 8), {}, r) == u.left(32)) {
                key = crypto::aesDecrypt(hash6(pw, u.mid(40, 8), {}, r), zero, val("UE").bytes().left(32));
            } else throw Error(Error::Locked);
        } else {
            const QByteArray id = f.resolve(f.resolve(trailer.value("ID")).items().value(0)).bytes();
            auto userKey = [&](const QByteArray &pw) {
                QByteArray k = Hash::hash(padded(pw) + o.left(32) + le32(p) + id + (r >= 4 && !metadata ? QByteArray(4, char(0xFF)) : QByteArray()), Hash::Md5);
                if (r >= 3) for (int i = 0; i < 50; ++i) k = Hash::hash(k.left(n), Hash::Md5);
                return k.left(n);
            };
            auto xored = [](QByteArray k, int x) { for (char &c : k) c = char(c ^ x); return k; };
            auto valid = [&](const QByteArray &k) {
                if (r == 2) return crypto::rc4(k, padded({})) == u.left(32);
                QByteArray h = Hash::hash(padded({}) + id, Hash::Md5);
                for (int i = 0; i < 20; ++i) h = crypto::rc4(xored(k, i), h);
                return h == u.left(16);
            };
            QByteArray ok = Hash::hash(padded(password), Hash::Md5);
            if (r >= 3) for (int i = 0; i < 50; ++i) ok = Hash::hash(ok.left(n), Hash::Md5);
            ok = ok.left(n);
            QByteArray user = o.left(32);
            if (r == 2) user = crypto::rc4(ok, user);
            else for (int i = 19; i >= 0; --i) user = crypto::rc4(xored(ok, i), user);
            if (valid(userKey(user))) { owner = true; key = userKey(user); }
            else if (valid(userKey(password))) key = userKey(password);
            else throw Error(Error::Locked);
        }
        canModify = owner || (p & 8);
    }

    QByteArray decrypt(const QByteArray &data, Method m, int num, int gen) const
    {
        if (m == None) return data;
        if (m == AES256) return crypto::aesOpen(key, data);
        QByteArray k = key + le32(quint32(num)).left(3) + le32(quint32(gen)).left(2);
        if (m == AES128) k += "sAlT";
        k = Hash::hash(k, Hash::Md5).left(std::min<qsizetype>(key.size() + 5, 16));
        return m == RC4 ? crypto::rc4(k, data) : crypto::aesOpen(k, data);
    }

    static Obj mapStrings(const Obj &o, const std::function<QByteArray(const QByteArray &)> &fn)
    {
        switch (o.type()) {
        case Obj::String: return Obj::string(fn(o.bytes()));
        case Obj::ArrayT: { Array a; for (const Obj &x : o.items()) a.append(mapStrings(x, fn)); return Obj::array(a); }
        case Obj::DictT: case Obj::Stream: {
            Dict d;
            for (const auto &[k, v] : o.entries().asKeyValueRange()) d.insert(k, mapStrings(v, fn));
            return o.isStream() ? Obj::stream(d, o.bytes()) : Obj::dict(d);
        }
        default: return o;
        }
    }

    Obj decrypt(const Obj &o, int num, int gen) const
    {
        const QByteArray type = o["Type"].nameValue();
        if (o.isStream() && type == "XRef") return o;
        Obj r = mapStrings(o, [&](const QByteArray &s) { return decrypt(s, strings, num, gen); });
        if (!r.isStream()) return r;
        const Obj filter = r["Filter"];
        const bool custom = filter.nameValue() == "Crypt" || (filter.isArray() && !filter.items().isEmpty() && filter.items().first().nameValue() == "Crypt");
        if (custom || (type == "Metadata" && !metadata)) return r;
        return Obj::stream(r.entries(), decrypt(r.bytes(), streams, num, gen));
    }
};

// MARK: Loading

File::File()
{
    m_root = add(Obj::dict({{"Type", Obj::name("Catalog")}}));
    syncPageTree();
}

File::File(const QByteArray &data, const QByteArray &password) { parse(data, password); }

void File::parse(const QByteArray &d, const QByteArray &password)
{
    const qsizetype base = d.left(1024).indexOf("%PDF-");
    if (base < 0) throw Error(Error::Unreadable);
    try {
        const qsizetype sx = d.lastIndexOf("startxref");
        if (sx < 0) throw Error(Error::Unreadable);
        Lexer lex(d, sx + 9, true);
        const auto first = lex.plainInt();
        if (!first) throw Error(Error::Unreadable);
        QHash<int, Entry> entries;
        QSet<int> freed;
        QSet<qint64> seen;
        QList<qint64> queue{*first};
        Dict trailer;
        while (!queue.isEmpty()) {
            const qint64 at = queue.takeFirst();
            if (seen.contains(at)) continue;
            seen.insert(at);
            const Dict t = readXref(d, at + base, base, entries, freed);
            for (auto it = t.begin(); it != t.end(); ++it) if (!trailer.contains(it.key())) trailer.insert(it.key(), it.value());
            if (t.contains("XRefStm")) queue.append(qint64(t["XRefStm"].number()));
            if (t.contains("Prev")) queue.append(qint64(t["Prev"].number()));
        }
        loadObjects(d, entries, trailer, password);
    } catch (const Error &e) {
        if (e.kind != Error::Unreadable) throw;
        // Broken index: find the objects by reading the whole file.
        *this = File();
        m_objects.clear();
        m_pages.clear();
        QHash<int, Entry> entries;
        const Dict trailer = recover(d, entries);
        loadObjects(d, entries, trailer, password);
    }
}

Dict File::recover(const QByteArray &d, QHash<int, Entry> &e)
{
    Dict trailer;
    QList<int> containers;
    for (qsizetype p = d.indexOf(" obj"); p >= 0; p = d.indexOf(" obj", p + 4)) {
        qsizetype a = p - 1;
        while (a >= 0 && d[a] >= '0' && d[a] <= '9') --a;
        if (a == p - 1 || a < 0 || !isSpace(d[a])) continue;
        while (a >= 0 && isSpace(d[a])) --a;
        const qsizetype end = a;
        while (a >= 0 && d[a] >= '0' && d[a] <= '9') --a;
        if (a == end) continue;
        const int num = d.mid(a + 1, end - a).toInt();
        Entry x;
        x.offset = a + 1;
        e.insert(num, x);
        const auto o = readObject(d, a + 1, num, {});
        if (!o) continue;
        const QByteArray type = (*o)["Type"].nameValue();
        if (type == "Catalog") trailer["Root"] = Obj::ref(num);
        if (type == "XRef") for (const char *k : {"Root", "Info", "Encrypt", "ID"}) if (o->entries().contains(k)) trailer[k] = (*o)[k];
        if (type == "ObjStm") containers.append(num);
    }
    for (int c : containers) {
        const auto o = readObject(d, e[c].offset, c, e);
        if (!o || trailer.contains("Encrypt")) continue;
        Lexer l(File().decoded(*o), 0, true);
        for (int i = 0, n = (*o)["N"].toInt(); i < n; ++i) {
            const auto num = l.plainInt();
            if (!num || !l.plainInt()) break;
            if (!e.contains(int(*num))) { Entry x; x.container = c; x.index = i; e.insert(int(*num), x); }
        }
    }
    for (qsizetype p = d.indexOf("trailer"); p >= 0; p = d.indexOf("trailer", p + 7)) {
        Lexer l(d, p + 7, true);
        if (const auto t = l.next(); t && t->isDict())
            for (const auto &[k, v] : t->entries().asKeyValueRange()) trailer[k] = v;
    }
    return trailer;
}

void File::loadObjects(const QByteArray &d, const QHash<int, Entry> &entries, const Dict &trailer, const QByteArray &password)
{
    m_root = trailer.value("Root").refId();
    m_info = trailer.value("Info").refId();
    QHash<int, int> gens;
    QHash<int, QList<int>> packed;
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->offset < 0) { packed[it->container].append(it.key()); continue; }
        int gen = 0;
        if (auto o = readObject(d, it->offset, it.key(), entries, &gen)) { m_objects.insert(it.key(), *o); gens[it.key()] = gen; }
    }
    if (const Obj enc = resolve(trailer.value("Encrypt")); enc.isDict()) {
        Security s;
        s.open(*this, enc.entries(), trailer, password);
        if (!s.canModify) throw Error(Error::OwnerLocked);
        const int skip = trailer.value("Encrypt").refId();
        for (auto it = m_objects.begin(); it != m_objects.end(); ++it) if (it.key() != skip) it.value() = s.decrypt(it.value(), it.key(), gens.value(it.key()));
        m_objects.remove(skip);
    }
    for (auto it = packed.begin(); it != packed.end(); ++it) {
        const Obj box = m_objects.value(it.key());
        if (!box.isStream()) throw Error(Error::Unreadable);
        const QByteArray data = decoded(box);
        const int n = resolve(box["N"]).toInt(), first = resolve(box["First"]).toInt();
        Lexer h(data, 0, true);
        QHash<int, qint64> offsets;
        for (int i = 0; i < n; ++i) { const auto a = h.plainInt(), b = h.plainInt(); if (a && b) offsets.insert(int(*a), *b); }
        for (int num : it.value()) {
            if (!offsets.contains(num) || first + offsets[num] >= data.size()) continue;
            Lexer l(data, first + offsets[num], true);
            if (auto o = l.next()) m_objects.insert(num, *o);
        }
    }
    for (auto it = packed.begin(); it != packed.end(); ++it) m_objects.remove(it.key());
    m_next = 1;
    for (auto it = m_objects.begin(); it != m_objects.end(); ++it) m_next = std::max(m_next, it.key() + 1);
    QSet<int> visited;
    collectPages(m_objects.value(m_root)["Pages"], {}, visited);
    if (m_pages.isEmpty()) throw Error(Error::Unreadable);
    syncPageTree();
}

Dict File::readXref(const QByteArray &d, qint64 pos, qint64 base, QHash<int, Entry> &e, QSet<int> &freed)
{
    if (pos < 0 || pos >= d.size()) throw Error(Error::Unreadable);
    Lexer l(d, pos, true);
    const auto first = l.next();
    if (!first) throw Error(Error::Unreadable);
    if (first->isKeyword("xref")) {
        while (true) {
            const qsizetype save = l.pos;
            const auto start = l.plainInt(), count = start ? l.plainInt() : std::nullopt;
            if (!count) { l.pos = save; break; }
            for (qint64 i = 0; i < *count; ++i) {
                const auto off = l.plainInt(), gen = l.plainInt();
                const auto k = l.next();
                if (!off || !gen || !k || k->type() != Obj::Keyword) throw Error(Error::Unreadable);
                const int n = int(*start + i);
                if (e.contains(n) || freed.contains(n)) continue;
                if (k->bytes() == "n") { Entry x; x.offset = *off + base; e.insert(n, x); } else freed.insert(n);
            }
        }
        const auto kw = l.next(), t = l.next();
        if (!kw || !kw->isKeyword("trailer") || !t || !t->isDict()) throw Error(Error::Unreadable);
        return t->entries();
    }
    const auto o = readObject(d, pos, -1, {});
    if (!o || !o->isStream()) throw Error(Error::Unreadable);
    QList<int> w, index;
    for (const Obj &x : (*o)["W"].items()) w.append(x.toInt());
    for (const Obj &x : (*o)["Index"].items()) index.append(x.toInt());
    if (w.size() != 3 || std::any_of(w.begin(), w.end(), [](int x) { return x < 0 || x > 8; })) throw Error(Error::Unreadable);
    if (index.isEmpty()) index = {0, (*o)["Size"].toInt()};
    const QByteArray data = File().decoded(*o);
    qsizetype p = 0;
    auto field = [&](int n, qint64 def) { if (!n) return def; qint64 v = 0; while (n--) v = v << 8 | uchar(data[p++]); return v; };
    for (int s = 0; s + 1 < index.size(); s += 2) {
        for (int i = 0; i < index[s + 1] && p + w[0] + w[1] + w[2] <= data.size(); ++i) {
            const qint64 t = field(w[0], 1), a = field(w[1], 0), c = field(w[2], 0);
            const int n = index[s] + i;
            if (e.contains(n) || freed.contains(n)) continue;
            Entry x;
            if (t == 1) { x.offset = a + base; e.insert(n, x); }
            else if (t == 2) { x.container = int(a); x.index = int(c); e.insert(n, x); }
            else freed.insert(n);
        }
    }
    return o->entries();
}

std::optional<Obj> File::readObject(const QByteArray &d, qint64 pos, int expecting, const QHash<int, Entry> &e, int *gen)
{
    if (pos < 0 || pos >= d.size()) return std::nullopt;
    Lexer l(d, pos, true);
    const auto n = l.plainInt(), g = l.plainInt();
    if (!n || !g || (expecting >= 0 && *n != expecting)) return std::nullopt;
    if (gen) *gen = int(*g);
    const auto kw = l.next();
    if (!kw || !kw->isKeyword("obj")) return std::nullopt;
    const auto o = l.next();
    if (!o || !o->isDict()) return o;
    const auto s = l.next();
    if (!s || !s->isKeyword("stream")) return o;
    qsizetype start = l.pos;
    if (start < d.size() && d[start] == '\r') ++start;
    if (start < d.size() && d[start] == '\n') ++start;
    qint64 len = -1;
    const Obj lo = (*o)["Length"];
    if (lo.isNumber()) len = qint64(lo.number());
    else if (lo.isRef() && e.contains(lo.refId()) && e[lo.refId()].offset >= 0) { if (auto x = readObject(d, e[lo.refId()].offset, lo.refId(), {})) len = qint64(x->number(-1)); }
    if (len >= 0 && start + len <= d.size()) {
        Lexer t(d, start + len);
        if (const auto k = t.next(); k && k->isKeyword("endstream")) return Obj::stream(o->entries(), d.mid(start, len));
    }
    qsizetype end = d.indexOf("endstream", start);
    if (end < 0) return std::nullopt;
    if (end > start && d[end - 1] == '\n') --end;
    if (end > start && d[end - 1] == '\r') --end;
    return Obj::stream(o->entries(), d.mid(start, end - start));
}

void File::collectPages(const Obj &node, Dict inherited, QSet<int> &visited)
{
    const int id = node.refId();
    if (id < 0 || visited.contains(id) || !m_objects.value(id).isDict()) return;
    visited.insert(id);
    Dict d = m_objects[id].entries();
    for (const char *k : {"Resources", "MediaBox", "CropBox", "Rotate"}) if (d.contains(k)) inherited[k] = d[k];
    if (const Obj kids = resolve(d.value("Kids")); kids.isArray()) {
        for (const Obj &k : kids.items()) collectPages(k, inherited, visited);
        m_objects.remove(id);
    } else {
        for (auto it = inherited.begin(); it != inherited.end(); ++it) d[it.key()] = it.value();
        m_objects[id] = Obj::dict(d);
        m_pages.append(id);
    }
}

/// Writes the pages back as a flat tree.
void File::syncPageTree()
{
    Dict catalog = m_objects.value(m_root).entries();
    int tree = catalog.value("Pages").refId();
    if (tree < 0) tree = m_next++;
    Array kids;
    for (int p : m_pages) kids.append(Obj::ref(p));
    m_objects[tree] = Obj::dict({{"Type", Obj::name("Pages")}, {"Kids", Obj::array(kids)}, {"Count", Obj::integer(kids.size())}});
    catalog["Pages"] = Obj::ref(tree);
    m_objects[m_root] = Obj::dict(catalog);
    for (int p : m_pages) {
        Dict d = m_objects.value(p).entries();
        if (d.value("Parent").refId() == tree) continue;
        d["Parent"] = Obj::ref(tree);
        m_objects[p] = Obj::dict(d);
    }
}

// MARK: Access

int File::add(const Obj &o) { const int id = m_next++; m_objects[id] = o; return id; }

int File::addStream(const QByteArray &bytes, Dict dict)
{
    dict["Filter"] = Obj::name("FlateDecode");
    dict.remove("DecodeParms");
    return add(Obj::stream(dict, filters::deflate(bytes)));
}

Obj File::resolve(const Obj &o) const
{
    Obj cur = o;
    for (int i = 0; i < 20 && cur.isRef(); ++i) cur = m_objects.value(cur.refId());
    return cur.isRef() ? Obj() : cur;
}

QByteArray File::decoded(const Obj &object, bool *ok) const
{
    const Obj o = resolve(object);
    if (ok) *ok = o.isStream();
    if (!o.isStream()) return {};
    auto pick = [&](const char *a, const char *b) { return resolve(o.entries().contains(a) ? o[a] : o[b]); };
    const Obj f = pick("Filter", "F"), p = pick("DecodeParms", "DP");
    QList<QByteArray> names;
    if (f.type() == Obj::Name) names.append(f.nameValue());
    for (const Obj &x : f.items()) names.append(resolve(x).nameValue());
    QByteArray data = o.bytes();
    for (int i = 0; i < names.size(); ++i) {
        const Dict pd = p.isArray() ? resolve(p.items().value(i)).entries() : p.entries();
        auto num = [&](const char *k, int def) { return resolve(pd.value(k)).toInt(def); };
        const QByteArray n = names[i];
        if (n == "FlateDecode" || n == "Fl") data = filters::inflate(data);
        else if (n == "LZWDecode" || n == "LZW") data = filters::lzw(data, num("EarlyChange", 1));
        else if (n == "ASCII85Decode" || n == "A85") data = filters::ascii85(data);
        else if (n == "ASCIIHexDecode" || n == "AHx") data = filters::asciiHex(data);
        else if (n == "RunLengthDecode" || n == "RL") data = filters::runLength(data);
        else if (n == "Crypt") continue;
        else { if (ok) *ok = false; return {}; }
        if (n.startsWith('F') || n.startsWith('L')) data = filters::unpredict(data, num("Predictor", 1), num("Colors", 1), num("BitsPerComponent", 8), num("Columns", 1));
    }
    return data;
}

QRectF File::rectOf(const Obj &o) const
{
    const Array a = resolve(o).items();
    if (a.size() != 4) return {};
    double v[4];
    for (int i = 0; i < 4; ++i) v[i] = resolve(a[i]).number();
    return QRectF(QPointF(v[0], v[1]), QPointF(v[2], v[3])).normalized();
}

QRectF File::mediaBox(int page) const
{
    const QRectF r = rectOf(pageDict(page).value("MediaBox"));
    return r.width() > 0 && r.height() > 0 ? r : QRectF(0, 0, 612, 792);
}

QRectF File::cropBox(int page) const
{
    const QRectF m = mediaBox(page), c = rectOf(pageDict(page).value("CropBox")).intersected(m);
    return c.width() > 0 && c.height() > 0 ? c : m;
}

int File::rotation(int page) const { return ((resolve(pageDict(page).value("Rotate")).toInt() / 90 * 90) % 360 + 360) % 360; }

bool File::hasDigitalSignature() const
{
    return std::any_of(m_objects.begin(), m_objects.end(), [](const Obj &o) { return o.hasDict() && o.entries().contains("ByteRange") && o.entries().contains("Contents"); });
}

void File::setPageKey(int page, const char *key, const Obj &value)
{
    Dict d = pageDict(page);
    d[key] = value;
    m_objects[m_pages[page]] = Obj::dict(d);
}

// MARK: Writing

static void collectRefs(const Obj &o, QList<int> &out)
{
    if (o.isRef()) out.append(o.refId());
    for (const Obj &x : o.items()) collectRefs(x, out);
    for (const Obj &x : o.entries()) collectRefs(x, out);
}

QByteArray File::data(const QByteArray &password) const
{
    QSet<int> live;
    QList<int> stack{m_root};
    if (m_info >= 0) stack.append(m_info);
    while (!stack.isEmpty()) {
        const int id = stack.takeLast();
        if (live.contains(id) || !m_objects.contains(id)) continue;
        live.insert(id);
        collectRefs(m_objects[id], stack);
    }
    QList<int> ids(live.begin(), live.end());
    std::sort(ids.begin(), ids.end());
    int size = ids.last() + 1;

    QByteArray fileKey;
    Obj encrypt;
    int encryptId = 0;
    if (!password.isEmpty()) {
        // AES-256, revision 6. The same password opens and owns the file.
        const QByteArray pw = password.left(127), zero(16, 0);
        fileKey = crypto::random(32);
        const QByteArray us = crypto::random(16), os = crypto::random(16);
        const QByteArray u = Security::hash6(pw, us.left(8), {}, 6) + us;
        const QByteArray ue = crypto::aesEncrypt(Security::hash6(pw, us.mid(8), {}, 6), zero, fileKey);
        const QByteArray o = Security::hash6(pw, os.left(8), u, 6) + os;
        const QByteArray oe = crypto::aesEncrypt(Security::hash6(pw, os.mid(8), u, 6), zero, fileKey);
        const QByteArray perms = crypto::aesEncrypt(fileKey, zero, Security::le32(0xFFFFFFFCu) + QByteArray(4, char(0xFF)) + "Tadb" + crypto::random(4));
        const Obj cf = Obj::dict({{"CFM", Obj::name("AESV3")}, {"AuthEvent", Obj::name("DocOpen")}, {"Length", Obj::integer(32)}});
        encrypt = Obj::dict({{"Filter", Obj::name("Standard")}, {"V", Obj::integer(5)}, {"R", Obj::integer(6)}, {"Length", Obj::integer(256)}, {"P", Obj::integer(-4)},
                             {"U", Obj::string(u)}, {"UE", Obj::string(ue)}, {"O", Obj::string(o)}, {"OE", Obj::string(oe)}, {"Perms", Obj::string(perms)},
                             {"CF", Obj::dict({{"StdCF", cf}})}, {"StmF", Obj::name("StdCF")}, {"StrF", Obj::name("StdCF")}});
        encryptId = size++;
    }

    QByteArray out = "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n";
    QList<qint64> offsets(size, 0);
    auto put = [&](int id, const Obj &o) {
        offsets[id] = out.size();
        out += QByteArray::number(id) + " 0 obj\n";
        write(o, out);
        out += "\nendobj\n";
    };
    for (int id : ids) {
        Obj o = m_objects[id];
        if (!fileKey.isEmpty()) {
            o = Security::mapStrings(o, [&](const QByteArray &s) { return crypto::aesSeal(fileKey, s); });
            if (o.isStream()) o = Obj::stream(o.entries(), crypto::aesSeal(fileKey, o.bytes()));
        }
        put(id, o);
    }
    if (encryptId) put(encryptId, encrypt);
    const qint64 xref = out.size();
    out += "xref\n0 " + QByteArray::number(size) + "\n";
    for (int i = 0; i < size; ++i) {
        if (!offsets[i]) out += i == 0 ? "0000000000 65535 f \n" : "0000000000 00001 f \n";
        else out += QByteArray::number(offsets[i]).rightJustified(10, '0') + " 00000 n \n";
    }
    Dict t{{"Size", Obj::integer(size)}, {"Root", Obj::ref(m_root)}};
    if (live.contains(m_info)) t["Info"] = Obj::ref(m_info);
    if (encryptId) {
        t["Encrypt"] = Obj::ref(encryptId);
        const Obj id = Obj::string(crypto::random(16));
        t["ID"] = Obj::array({id, id});
    }
    out += "trailer\n";
    write(Obj::dict(t), out);
    out += "\nstartxref\n" + QByteArray::number(xref) + "\n%%EOF\n";
    return out;
}

// MARK: Pages

void File::deletePages(const Indices &set)
{
    for (auto it = set.rbegin(); it != set.rend(); ++it)
        // Dropping the object itself keeps bookmarks or links from holding the deleted content.
        if (*it >= 0 && *it < pageCount()) m_objects.remove(m_pages.takeAt(*it));
    syncPageTree();
}

void File::movePages(const Indices &set, int destination)
{
    QList<int> moving;
    int at = destination;
    for (int i : set) { moving.append(m_pages[i]); if (i < destination) --at; }
    for (auto it = set.rbegin(); it != set.rend(); ++it) m_pages.removeAt(*it);
    at = std::clamp(at, 0, pageCount());
    for (int id : moving) m_pages.insert(at++, id);
    syncPageTree();
}

void File::rotatePages(const Indices &set, int degrees)
{
    for (int i : set) setPageKey(i, "Rotate", Obj::integer(((rotation(i) + degrees) % 360 + 360) % 360));
}

void File::insertBlankPage(QSizeF size, int at)
{
    const int id = add(Obj::dict({{"Type", Obj::name("Page")}, {"Resources", Obj::dict({})},
                                  {"MediaBox", Obj::array({Obj::integer(0), Obj::integer(0), Obj::real(size.width()), Obj::real(size.height())})}}));
    m_pages.insert(std::clamp(at, 0, pageCount()), id);
    syncPageTree();
}

static Obj rewriteRefs(const Obj &o, const std::function<Obj(int)> &fn)
{
    switch (o.type()) {
    case Obj::Ref: return fn(o.refId());
    case Obj::ArrayT: { Array a; for (const Obj &x : o.items()) a.append(rewriteRefs(x, fn)); return Obj::array(a); }
    case Obj::DictT: case Obj::Stream: {
        Dict d;
        for (const auto &[k, v] : o.entries().asKeyValueRange()) d.insert(k, rewriteRefs(v, fn));
        return o.isStream() ? Obj::stream(d, o.bytes()) : Obj::dict(d);
    }
    default: return o;
    }
}

int File::importObject(int id, const File &src, QHash<int, int> &map, const QSet<int> &blocked)
{
    if (map.contains(id)) return map[id];
    const int top = m_next++;
    map[id] = top;
    // Iterative, because linked lists such as outlines would overflow a recursive copy.
    QList<int> queue{id};
    while (!queue.isEmpty()) {
        const int cur = queue.takeLast();
        Obj o = src.m_objects.value(cur);
        if (o.isDict() && o["Type"].nameValue() == "Page") {
            Dict d = o.entries();
            for (const char *k : {"Parent", "StructParents", "B"}) d.remove(k);
            o = Obj::dict(d);
        }
        m_objects[map[cur]] = rewriteRefs(o, [&](int r) {
            if (blocked.contains(r) || !src.m_objects.contains(r)) return Obj();
            if (!map.contains(r)) { map[r] = m_next++; queue.append(r); }
            return Obj::ref(map[r]);
        });
    }
    return top;
}

Obj File::remap(const Obj &o, const File &src, QHash<int, int> &map, const QSet<int> &blocked)
{
    return rewriteRefs(o, [&](int r) { return blocked.contains(r) || !src.m_objects.contains(r) ? Obj() : Obj::ref(importObject(r, src, map, blocked)); });
}

void File::insertPages(const File &src, const Indices &set, int at)
{
    QList<int> wanted;
    for (int i : set) if (i >= 0 && i < src.pageCount()) wanted.append(src.m_pages[i]);
    if (wanted.isEmpty()) return;
    // Links to pages that stay behind must not drag them in.
    QSet<int> blocked(src.m_pages.begin(), src.m_pages.end());
    for (int p : wanted) blocked.remove(p);
    QHash<int, int> map;
    QList<int> imported;
    for (int p : wanted) imported.append(importObject(p, src, map, blocked));

    // Keep imported form fields alive.
    const Obj srcForm = src.resolve(src.m_objects.value(src.m_root)["AcroForm"]);
    if (srcForm.isDict()) {
        Array roots;
        for (const Obj &f : src.resolve(srcForm["Fields"]).items()) if (map.contains(f.refId())) roots.append(Obj::ref(map[f.refId()]));
        if (!roots.isEmpty()) {
            Dict catalog = m_objects[m_root].entries();
            Dict form = resolve(catalog.value("AcroForm")).entries();
            if (form.isEmpty()) {
                Dict s = srcForm.entries();
                s.remove("Fields");
                s.remove("XFA");
                form = remap(Obj::dict(s), src, map, blocked).entries();
                form["Fields"] = Obj::array(roots);
            } else form["Fields"] = Obj::array(resolve(form.value("Fields")).items() + roots);
            catalog["AcroForm"] = Obj::dict(form);
            m_objects[m_root] = Obj::dict(catalog);
        }
    }
    at = std::clamp(at, 0, pageCount());
    for (int id : imported) m_pages.insert(at++, id);
    syncPageTree();
}

File File::extracting(const Indices &set) const
{
    File f;
    f.insertPages(*this, set, 0);
    return f;
}

// MARK: Forms

/// A field attribute, looked up through its parents.
Obj File::inheritedField(int id, const char *key) const
{
    for (int i = 0; i < 20 && id >= 0; ++i) {
        const Obj o = m_objects.value(id);
        if (const Obj v = resolve(o[key]); !v.isNull()) return v;
        id = o["Parent"].refId();
    }
    return {};
}

static QString textString(const QByteArray &b)
{
    if (b.startsWith("\xFE\xFF")) { QString s; for (int i = 2; i + 1 < b.size(); i += 2) s.append(QChar(uchar(b[i]) << 8 | uchar(b[i + 1]))); return s; }
    if (b.startsWith("\xEF\xBB\xBF")) return QString::fromUtf8(b.mid(3));
    return QString::fromLatin1(b);
}

static QByteArray textBytes(const QString &s)
{
    if (std::all_of(s.begin(), s.end(), [](QChar c) { return c.unicode() < 128; })) return s.toLatin1();
    QByteArray b = "\xFE\xFF";
    for (QChar c : s) { b.append(char(c.unicode() >> 8)); b.append(char(c.unicode() & 255)); }
    return b;
}

QList<FormField> File::fields(int page) const
{
    QList<FormField> out;
    for (const Obj &ref : resolve(pageDict(page).value("Annots")).items()) {
        const Obj a = resolve(ref);
        if (ref.refId() < 0 || resolve(a["Subtype"]).nameValue() != "Widget") continue;
        FormField f;
        f.widget = ref.refId();
        f.rect = rectOf(a["Rect"]);
        const QByteArray type = inheritedField(f.widget, "FT").nameValue();
        const int flags = inheritedField(f.widget, "Ff").toInt();
        const Obj v = inheritedField(f.widget, "V");
        f.readOnly = flags & 1;
        if (type == "Tx") { f.kind = FormField::Text; f.value = textString(v.bytes()); f.multiline = flags & (1 << 12); }
        else if (type == "Ch") {
            f.kind = FormField::Choice;
            f.value = textString((v.isArray() ? resolve(v.items().value(0)) : v).bytes());
            for (const Obj &o : inheritedField(f.widget, "Opt").items()) { const Obj x = resolve(o); f.choices.append(textString(resolve(x.isArray() ? x.items().value(1) : x).bytes())); }
        } else if (type == "Btn" && !(flags & (1 << 16))) {
            f.kind = flags & (1 << 15) ? FormField::Radio : FormField::Check;
            const QByteArray as = resolve(a["AS"]).nameValue();
            f.checked = !as.isEmpty() && as != "Off";
        }
        out.append(f);
    }
    return out;
}

void File::setField(const FormField &f, const QString &value)
{
    auto set = [this](int id, const char *key, const Obj &v) { Dict d = m_objects.value(id).entries(); d[key] = v; m_objects[id] = Obj::dict(d); };
    // The object holding the field type owns the value.
    int owner = f.widget;
    for (int i = 0; i < 20 && !m_objects.value(owner).entries().contains("FT") && m_objects.value(owner)["Parent"].refId() >= 0; ++i) owner = m_objects[owner]["Parent"].refId();
    const Obj widget = m_objects.value(f.widget);

    if (f.kind == FormField::Check || f.kind == FormField::Radio) {
        QByteArray on = "Yes";
        const Obj states = resolve(resolve(widget["AP"])["N"]);
        if (states.isDict()) for (const QByteArray &k : states.entries().keys()) if (k != "Off") on = k;
        const bool check = f.kind == FormField::Radio || !f.checked;
        if (!states.isDict()) {
            // No drawing for the checked state: provide one.
            const double w = f.rect.width(), h = f.rect.height();
            const Dict form{{"Type", Obj::name("XObject")}, {"Subtype", Obj::name("Form")}, {"BBox", Obj::array({Obj::integer(0), Obj::integer(0), Obj::real(w), Obj::real(h)})}};
            const QByteArray box = "0 G 0.5 0.5 " + formatNumber(w - 1) + ' ' + formatNumber(h - 1) + " re S ";
            const QByteArray tick = QByteArray("1.5 w ") + formatNumber(w * 0.2) + ' ' + formatNumber(h * 0.5) + " m " + formatNumber(w * 0.42) + ' ' + formatNumber(h * 0.25) + " l " + formatNumber(w * 0.8) + ' ' + formatNumber(h * 0.78) + " l S";
            set(f.widget, "AP", Obj::dict({{"N", Obj::dict({{on, Obj::ref(addStream(box + tick, form))}, {"Off", Obj::ref(addStream(box, form))}})}}));
        }
        if (f.kind == FormField::Radio)
            for (const Obj &k : resolve(m_objects.value(owner)["Kids"]).items()) if (k.refId() >= 0) set(k.refId(), "AS", Obj::name("Off"));
        const Obj state = Obj::name(check ? on : QByteArray("Off"));
        set(f.widget, "AS", state);
        set(owner, "V", state);
        return;
    }

    set(owner, "V", Obj::string(textBytes(value)));
    // Draw the new value: other readers show this picture instead of the raw value.
    double size = 0;
    QByteArray color = "0 g";
    Obj da = inheritedField(f.widget, "DA");
    if (da.isNull()) da = resolve(resolve(m_objects.value(m_root)["AcroForm"])["DA"]);
    Lexer l(da.bytes());
    QList<Obj> args;
    while (const auto t = l.next()) {
        if (t->type() != Obj::Keyword) { args.append(*t); continue; }
        if (t->bytes() == "Tf" && args.size() >= 2) size = args.last().number();
        if (t->bytes() == "g" || t->bytes() == "rg" || t->bytes() == "k") { color.clear(); for (const Obj &a : args) color += formatNumber(a.number()) + ' '; color += t->bytes(); }
        args.clear();
    }
    const double w = f.rect.width(), h = f.rect.height();
    if (size <= 0) size = f.multiline ? 12 : std::clamp(h * 0.65, 4.0, 12.0);
    QByteArray text;
    const QStringList lines = f.multiline ? value.split('\n') : QStringList{value};
    for (const QString &line : lines) {
        // Windows Latin: what the base fonts can show.
        QByteArray b;
        for (QChar c : line) {
            static const QString high = QStringLiteral("€\u0081‚ƒ„…†‡ˆ‰Š‹Œ\u008DŽ\u008F\u0090‘’“”•–—˜™š›œ\u009DžŸ");
            b.append(c.unicode() < 256 ? char(c.unicode()) : high.contains(c) ? char(128 + high.indexOf(c)) : '?');
        }
        write(Obj::string(b), text);
        text += " Tj T* ";
    }
    const double y = f.multiline ? h - size - 2 : (h - size) / 2 + size * 0.22;
    const QByteArray body = "/Tx BMC q 1 1 " + formatNumber(w - 2) + ' ' + formatNumber(h - 2) + " re W n BT " + color + " /Helv " + formatNumber(size) + " Tf " +
        formatNumber(size * 1.15) + " TL 2 " + formatNumber(y) + " Td " + text + "ET Q EMC";
    const Obj font = Obj::dict({{"Type", Obj::name("Font")}, {"Subtype", Obj::name("Type1")}, {"BaseFont", Obj::name("Helvetica")}, {"Encoding", Obj::name("WinAnsiEncoding")}});
    const int ap = addStream(body, {{"Type", Obj::name("XObject")}, {"Subtype", Obj::name("Form")}, {"BBox", Obj::array({Obj::integer(0), Obj::integer(0), Obj::real(w), Obj::real(h)})},
                                    {"Resources", Obj::dict({{"Font", Obj::dict({{"Helv", font}})}})}});
    set(f.widget, "AP", Obj::dict({{"N", Obj::ref(ap)}}));
}
}
