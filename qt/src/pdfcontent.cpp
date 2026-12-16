#include "pdffont.h"
#include <QImage>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>

namespace pdf {

QImage (*renderPdf)(const QByteArray &, QSize) = nullptr;

struct ContentOp {
    QByteArray name;
    QList<Obj> args;
    qsizetype begin = 0, end = 0;
};

static QList<ContentOp> parseContent(const QByteArray &d)
{
    Lexer l(d);
    QList<ContentOp> ops;
    QList<Obj> args;
    l.skipSpace();
    qsizetype start = l.pos;
    while (const auto t = l.next()) {
        if (t->type() != Obj::Keyword) { args.append(*t); if (args.size() > 4096) args.clear(); continue; }
        if (t->bytes() == "BI") {
            while (const auto x = l.next()) if (x->isKeyword("ID")) break;
            // Image data ends at a free-standing EI.
            qsizetype p = l.pos + 1;
            for (; p + 1 < d.size(); ++p) {
                if (d[p] != 'E' || d[p + 1] != 'I' || !isSpace(d[p - 1]) || (p + 2 < d.size() && !isSpace(d[p + 2]))) continue;
                const QByteArray after = d.mid(p + 2, 10);
                if (std::all_of(after.begin(), after.end(), [](char c) { return uchar(c) < 128 && (c >= 32 || isSpace(c)); })) break;
            }
            l.pos = std::min<qsizetype>(p + 2, d.size());
            ops.append({"BI", {}, start, l.pos});
        } else ops.append({t->bytes(), args, start, l.pos});
        args.clear();
        l.skipSpace();
        start = l.pos;
    }
    return ops;
}

QRectF Glyph::bounds() const
{
    const QPointF drop = up * 0.22, rise = up * 0.8;
    return QPolygonF({origin - drop, end - drop, origin + rise, end + rise}).boundingRect();
}

// MARK: Scanner

namespace {
QColor rgb(double r, double g, double b) { auto c = [](double v) { return std::clamp(v, 0.0, 1.0); }; return QColor::fromRgbF(float(c(r)), float(c(g)), float(c(b))); }
QColor cmyk(const QList<double> &c) { return rgb((1 - c[0]) * (1 - c[3]), (1 - c[1]) * (1 - c[3]), (1 - c[2]) * (1 - c[3])); }

struct Scanner {
    const File &file;
    QHash<QByteArray, FontPtr> fonts;
    PageContent content;

    struct State { QTransform ctm; TextState text; QColor fill = Qt::black; bool tint = false; };

    FontPtr font(const QByteArray &name, const Dict &res)
    {
        const Obj entry = file.resolve(res.value("Font")).entries().value(name);
        const Obj d = file.resolve(entry);
        if (!d.isDict()) return nullptr;
        const QByteArray key = entry.isRef() ? QByteArray::number(entry.refId()) : name + '-' + file.resolve(d["BaseFont"]).nameValue();
        if (!fonts.contains(key)) fonts[key] = std::make_shared<FontInfo>(d.entries(), file);
        return fonts[key];
    }

    void scan(const QByteArray &bytes, const Dict &res, const QTransform &ctm, const QList<int> &path = {})
    {
        State g;
        g.ctm = ctm;
        QList<State> stack;
        QTransform tm, tlm;
        auto matrix = [](const QList<double> &a) { return QTransform(a[0], a[1], a[2], a[3], a[4], a[5]); };
        auto moveLine = [&](double x, double y) { tlm = QTransform::fromTranslate(x, y) * tlm; tm = tlm; };
        const auto ops = parseContent(bytes);
        for (int index = 0; index < ops.size(); ++index) {
            const ContentOp &op = ops[index];
            const OpLocation loc{path, index};
            QList<double> n;
            for (const Obj &a : op.args) if (a.isNumber()) n.append(a.number());
            auto show = [&](const QList<Obj> &items) {
                const FontPtr f = g.text.font;
                if (!f) return;
                int ordinal = 0;
                const TextState &ts = g.text;
                for (const Obj &item : items) {
                    if (item.isNumber()) { tm = QTransform::fromTranslate(-item.number() / 1000 * ts.size * ts.hScale, 0) * tm; continue; }
                    if (!item.isString()) continue;
                    for (int code : f->codes(item.bytes())) {
                        const QTransform m = tm * g.ctm;
                        Glyph x;
                        x.text = f->string(code); x.code = code; x.loc = loc; x.ordinal = ordinal++;
                        x.origin = m.map(QPointF(0, ts.rise));
                        x.end = m.map(QPointF(f->width(code) * ts.size * ts.hScale, ts.rise));
                        x.up = QPointF(m.m21() * ts.size, m.m22() * ts.size);
                        x.font = f; x.state = ts; x.unit = std::hypot(m.m11(), m.m12()); x.color = g.fill;
                        f->markUsed(code);
                        content.glyphs.append(x);
                        tm = QTransform::fromTranslate(ts.advance(code, *f), 0) * tm;
                    }
                }
            };
            const QByteArray &o = op.name;
            const QByteArray firstName = op.args.isEmpty() ? QByteArray() : op.args.first().nameValue();
            if (o == "q") stack.append(g);
            else if (o == "Q") { if (!stack.isEmpty()) g = stack.takeLast(); }
            else if (o == "cm") { if (n.size() >= 6) g.ctm = matrix(n) * g.ctm; }
            else if (o == "BT") { tm = {}; tlm = {}; }
            else if (o == "Tc") g.text.charSpace = n.value(0);
            else if (o == "Tw") g.text.wordSpace = n.value(0);
            else if (o == "Tz") g.text.hScale = n.value(0, 100) / 100;
            else if (o == "TL") g.text.leading = n.value(0);
            else if (o == "Ts") g.text.rise = n.value(0);
            else if (o == "Tr") g.text.mode = int(n.value(0));
            else if (o == "Tf") { g.text.font = font(firstName, res); g.text.size = n.isEmpty() ? 0 : n.last(); }
            else if (o == "gs") {
                const Array f = file.resolve(file.resolve(file.resolve(res.value("ExtGState")).entries().value(firstName))["Font"]).items();
                if (f.size() == 2) { g.text.font = std::make_shared<FontInfo>(file.resolve(f[0]).entries(), file); g.text.size = file.resolve(f[1]).number(); }
            }
            else if (o == "Td") { if (n.size() >= 2) moveLine(n[0], n[1]); }
            else if (o == "TD") { if (n.size() >= 2) { g.text.leading = -n[1]; moveLine(n[0], n[1]); } }
            else if (o == "Tm") { if (n.size() >= 6) { tlm = matrix(n); tm = tlm; } }
            else if (o == "T*") moveLine(0, -g.text.leading);
            else if (o == "Tj") show(op.args);
            else if (o == "TJ") show(op.args.isEmpty() ? Array() : op.args.first().items());
            else if (o == "'") { moveLine(0, -g.text.leading); show(op.args); }
            else if (o == "\"") {
                if (n.size() >= 2) { g.text.wordSpace = n[0]; g.text.charSpace = n[1]; }
                moveLine(0, -g.text.leading);
                if (!op.args.isEmpty()) show({op.args.last()});
            }
            else if (o == "g") { g.fill = rgb(n.value(0), n.value(0), n.value(0)); g.tint = false; }
            else if (o == "rg") { if (n.size() >= 3) g.fill = rgb(n[0], n[1], n[2]); g.tint = false; }
            else if (o == "k") { if (n.size() >= 4) g.fill = cmyk(n); g.tint = false; }
            else if (o == "cs") {
                g.fill = Qt::black;
                const Obj space = file.resolve(file.resolve(res.value("ColorSpace")).entries().value(firstName));
                const QByteArray kind = file.resolve(space.items().value(0)).nameValue();
                g.tint = kind == "Separation" || kind == "DeviceN" || kind == "Indexed";
            }
            else if (o == "sc" || o == "scn") {
                if (g.tint) { if (n.size() == 1) g.fill = rgb(1 - n[0], 1 - n[0], 1 - n[0]); }
                else if (n.size() == 1) g.fill = rgb(n[0], n[0], n[0]);
                else if (n.size() == 3) g.fill = rgb(n[0], n[1], n[2]);
                else if (n.size() == 4) g.fill = cmyk(n);
            }
            else if (o == "BI") content.images.append({loc, g.ctm, Obj(), bytes.mid(op.begin, op.end - op.begin), g.fill});
            else if (o == "Do") {
                const Obj entry = file.resolve(res.value("XObject")).entries().value(firstName), x = file.resolve(entry);
                const QByteArray kind = file.resolve(x["Subtype"]).nameValue();
                if (kind == "Image") content.images.append({loc, g.ctm, entry, {}, g.fill});
                else if (kind == "Form" && path.size() < 8) {
                    QList<double> m;
                    for (const Obj &v : file.resolve(x["Matrix"]).items()) m.append(file.resolve(v).number());
                    const Obj r = file.resolve(x["Resources"]);
                    scan(file.decoded(x), r.isDict() ? r.entries() : res, m.size() == 6 ? matrix(m) * g.ctm : g.ctm, path + QList<int>{index});
                }
            }
        }
    }
};

QList<TextRun> buildRuns(const QList<Glyph> &all)
{
    // Work in a frame turned with the text, so rotated text groups like horizontal text.
    struct Placed { const Glyph *g; double x0, x1, y, size; int angle; };
    std::vector<std::vector<Placed>> lines;
    QHash<int, QList<int>> buckets;
    for (const Glyph &g : all) {
        const double size = std::hypot(g.up.x(), g.up.y());
        if (!(size > 0.5) || !std::isfinite(g.origin.x()) || !std::isfinite(g.origin.y()) || std::abs(g.origin.y()) > 1e7 || std::abs(g.origin.x()) > 1e7) continue;
        const double a = std::atan2(-g.up.x(), g.up.y()), c = std::cos(a), s = std::sin(a);
        const double x0 = g.origin.x() * c + g.origin.y() * s, x1 = g.end.x() * c + g.end.y() * s, y = -g.origin.x() * s + g.origin.y() * c;
        const Placed p{&g, std::min(x0, x1), std::max(x0, x1), y, size, qRound(a * 180 / std::numbers::pi)};
        const int key = int(std::floor(y / 4));
        int found = -1;
        for (int k : {key - 1, key, key + 1}) for (int i : buckets.value(k)) {
            const Placed &l = lines[size_t(i)][0];
            if (l.angle == p.angle && std::abs(l.y - p.y) < 0.2 * std::max(l.size, p.size)) found = i;
        }
        if (found >= 0) lines[size_t(found)].push_back(p);
        else { buckets[key].append(int(lines.size())); lines.push_back({p}); }
    }
    QList<TextRun> runs;
    auto blank = [](const QString &s) { return s.trimmed().isEmpty(); };
    for (auto &line : lines) {
        std::stable_sort(line.begin(), line.end(), [](const Placed &a, const Placed &b) { return a.x0 < b.x0; });
        QList<Placed> cur;
        QStringList pieces;
        auto flush = [&] {
            while (!cur.isEmpty() && blank(cur.last().g->text)) { cur.removeLast(); pieces.removeLast(); }
            while (!cur.isEmpty() && blank(cur.first().g->text)) { cur.removeFirst(); pieces.removeFirst(); }
            if (!cur.isEmpty()) {
                TextRun r;
                const Glyph &f = *cur.first().g;
                pieces[0] = f.text;
                r.rect = f.bounds();
                r.invisible = true;
                for (const Placed &p : cur) { r.glyphs.append(*p.g); r.rect = r.rect.united(p.g->bounds()); r.invisible &= p.g->state.mode == 3; }
                r.pieces = pieces; r.text = pieces.join(QString());
                r.fontName = f.font->baseName; r.fontSize = cur.first().size; r.color = f.color; r.baseline = f.origin; r.angle = cur.first().angle;
                runs.append(r);
            }
            cur.clear(); pieces.clear();
        };
        for (const Placed &p : line) {
            if (!cur.isEmpty()) {
                const Placed &l = cur.last();
                const double gap = p.x0 - l.x1, em = std::max(l.size, p.size);
                if (gap > 1.2 * em || (l.g->font != p.g->font && gap > 0.8 * em)) flush();
                else {
                    const bool spaced = gap > 0.17 * em && !l.g->text.endsWith(' ') && !p.g->text.startsWith(' ');
                    cur.append(p);
                    pieces.append(spaced ? ' ' + p.g->text : p.g->text);
                    continue;
                }
            }
            cur.append(p);
            pieces.append(p.g->text);
        }
        flush();
    }
    return runs;
}
}

QByteArray File::contentBytes(int page) const
{
    const Obj c = resolve(pageDict(page).value("Contents"));
    if (!c.isArray()) return decoded(c);
    QByteArray out;
    for (const Obj &p : c.items()) out += decoded(p) + '\n';
    return out;
}

Dict File::pageResources(int page) const { return resolve(pageDict(page).value("Resources")).entries(); }

PageContent File::content(int page) const
{
    Scanner s{*this, {}, {}};
    s.scan(contentBytes(page), pageResources(page), {});
    s.content.runs = buildRuns(s.content.glyphs);
    return s.content;
}

// MARK: Editing

/// Pending changes for one page, keyed by operator.
struct ContentEdits {
    std::map<OpLocation, QSet<int>> removed;        ///< Glyphs to drop. The space they took is kept.
    std::map<OpLocation, QList<Obj>> inserted;      ///< `TJ` items to show where the first removed glyph was.
    std::map<OpLocation, QByteArray> replaced;
    std::map<OpLocation, TextState> states;
    Dict xobjects;                                  ///< Added to the resources of every stream touched.
    void remove(const QList<Glyph> &glyphs) { for (const Glyph &g : glyphs) { removed[g.loc].insert(g.ordinal); states[g.loc] = g.state; } }
};

static QByteArray rewriteShow(const ContentOp &op, const TextState &ts, const QSet<int> &removed, QList<Obj> pending)
{
    const FontInfo &font = *ts.font;
    QByteArray out;
    if (op.name == "'") out += "T* ";
    if (op.name == "\"" && op.args.size() >= 3) out += formatNumber(op.args[0].number()) + " Tw " + formatNumber(op.args[1].number()) + " Tc T* ";
    const double em = ts.size * ts.hScale;
    Array items;
    double debt = 0;
    int ordinal = 0;
    auto settle = [&] { if (std::abs(debt) > 1e-6 && em != 0) items.append(Obj::real(-debt / em * 1000)); debt = 0; };
    const QList<Obj> source = op.name == "TJ" ? op.args.value(0).items() : op.args.isEmpty() ? QList<Obj>() : QList<Obj>{op.args.last()};
    for (const Obj &item : source) {
        if (!item.isString()) { if (item.isNumber()) { settle(); items.append(item); } continue; }
        QByteArray keep;
        for (int code : font.codes(item.bytes())) {
            if (removed.contains(ordinal++)) {
                if (!keep.isEmpty()) { items.append(Obj::string(keep)); keep.clear(); }
                if (!pending.isEmpty()) {
                    settle();
                    for (const Obj &p : pending) {
                        items.append(p);
                        if (p.isNumber()) debt += p.number() / 1000 * em;
                        else for (int c : font.codes(p.bytes())) debt -= ts.advance(c, font);
                    }
                    pending.clear();
                }
                debt += ts.advance(code, font);
            } else { settle(); keep += font.bytes(code); }
        }
        if (!keep.isEmpty()) items.append(Obj::string(keep));
    }
    settle();
    write(Obj::array(items), out);
    return out + " TJ";
}

void File::apply(const ContentEdits &e, int page)
{
    QByteArray bytes = contentBytes(page);
    Dict res = pageResources(page);
    if (!rewrite(bytes, res, {}, e)) return;
    setPageKey(page, "Contents", Obj::ref(addStream(bytes)));
    setPageKey(page, "Resources", Obj::dict(res));
}

bool File::rewrite(QByteArray &bytes, Dict &res, const QList<int> &path, const ContentEdits &e)
{
    QSet<int> direct, nested;
    auto visit = [&](const OpLocation &l) {
        if (l.path.mid(0, path.size()) != path) return;
        if (l.path.size() == path.size()) direct.insert(l.op); else nested.insert(l.path[path.size()]);
    };
    for (const auto &x : e.removed) visit(x.first);
    for (const auto &x : e.replaced) visit(x.first);
    if (direct.isEmpty() && nested.isEmpty()) return false;
    QByteArray out;
    qsizetype last = 0;
    const auto ops = parseContent(bytes);
    for (int i = 0; i < ops.size(); ++i) {
        if (!direct.contains(i) && !nested.contains(i)) continue;
        const ContentOp &op = ops[i];
        out += bytes.mid(last, op.begin - last);
        last = op.end;
        const OpLocation loc{path, i};
        if (nested.contains(i)) {
            // Edit a private copy of the form: other pages may share the original.
            Dict xobjects = resolve(res.value("XObject")).entries();
            const Obj form = resolve(xobjects.value(op.args.value(0).nameValue()));
            QByteArray data = decoded(form);
            const Obj r = resolve(form["Resources"]);
            Dict inner = r.isDict() ? r.entries() : res;
            if (!rewrite(data, inner, path + QList<int>{i}, e)) { out += bytes.mid(op.begin, op.end - op.begin); continue; }
            Dict d = form.entries();
            d["Resources"] = Obj::dict(inner);
            const int id = addStream(data, d);
            const QByteArray fresh = "Ed" + QByteArray::number(id);
            xobjects[fresh] = Obj::ref(id);
            res["XObject"] = Obj::dict(xobjects);
            out += '/' + fresh + " Do";
        } else if (const auto r = e.replaced.find(loc); r != e.replaced.end()) out += r->second;
        else if (const auto s = e.states.find(loc); s != e.states.end()) {
            const auto in = e.inserted.find(loc);
            out += rewriteShow(op, s->second, e.removed.at(loc), in == e.inserted.end() ? QList<Obj>() : in->second);
        }
    }
    out += bytes.mid(last);
    bytes = out;
    if (!e.xobjects.isEmpty()) {
        Dict x = resolve(res.value("XObject")).entries();
        x.insert(e.xobjects);
        res["XObject"] = Obj::dict(x);
    }
    return true;
}

void File::removeText(const QList<TextRun> &runs, int page)
{
    ContentEdits e;
    for (const TextRun &r : runs) e.remove(r.glyphs);
    apply(e, page);
}

bool File::replaceText(const TextRun &run, const QString &text, int page)
{
    if (run.glyphs.isEmpty() || text.isEmpty()) return false;
    const Glyph &first = run.glyphs.first();
    const FontPtr font = first.font;
    const TextState ts = first.state;
    const double em = ts.size * ts.hScale;
    if (em == 0 || first.unit <= 0) return false;
    for (const Glyph &g : run.glyphs) {
        if (g.font != font || std::abs(g.unit * g.state.size - first.unit * ts.size) > 0.01 || g.color != first.color) return false;
        // The new text goes where the leftmost glyph was drawn, so that one must come first.
        if (g.loc == first.loc && g.ordinal < first.ordinal) return false;
    }
    // What each glyph reads as and the gap before it.
    struct Item { QString text; double gap; int code; };
    const double a = run.angle * std::numbers::pi / 180;
    auto along = [&](QPointF p) { return (p.x() * std::cos(a) + p.y() * std::sin(a)) / first.unit; };
    QList<Item> items;
    double gapSum = 0;
    int gapCount = 0;
    for (int i = 0; i < run.glyphs.size(); ++i) {
        const Glyph &g = run.glyphs[i];
        double gap = 0;
        if (i > 0) { const Glyph &p = run.glyphs[i - 1]; gap = along(g.origin) - along(p.origin) - ts.advance(p.code, *font); }
        if (i > 0 && run.pieces[i].startsWith(' ') && !g.text.startsWith(' ')) {
            gapSum += gap; ++gapCount;
            items.append({" ", gap, -1});
            items.append({g.text, 0, g.code});
        } else items.append({g.text, gap, g.code});
    }
    const QString target = text.normalized(QString::NormalizationForm_C);
    if (target == run.text) return true;
    // Keep the untouched start and end exactly as they were, spacing included.
    int head = 0, tail = 0;
    qsizetype from = 0, to = target.size();
    while (head < items.size() && target.mid(from).startsWith(items[head].text)) from += items[head++].text.size();
    while (tail < items.size() - head && target.mid(from, to - from).endsWith(items[items.size() - 1 - tail].text)) to -= items[items.size() - 1 - tail++].text.size();
    QList<Item> fresh = items.mid(0, head);
    const double space = gapCount ? gapSum / gapCount : 0.28 * em;
    for (const QString &c : characters(target.mid(from, to - from))) {
        if (c == " " && (gapCount || !font->encode.contains(c))) fresh.append({c, space, -1});
        else if (font->encode.contains(c)) fresh.append({c, 0, font->encode[c]});
        else return false;
    }
    fresh += items.mid(items.size() - tail);
    QList<Obj> show;
    double gap = 0;
    for (const Item &it : fresh) {
        gap += it.gap;
        if (it.code < 0) continue;
        if (std::abs(gap) > 0.001 * std::abs(em)) show.append(Obj::real(-gap / em * 1000));
        gap = 0;
        if (!show.isEmpty() && show.last().isString()) show.last() = Obj::string(show.last().bytes() + font->bytes(it.code));
        else show.append(Obj::string(font->bytes(it.code)));
    }
    if (show.isEmpty()) return false;
    ContentEdits e;
    e.remove(run.glyphs);
    e.inserted[first.loc] = show;
    apply(e, page);
    return true;
}

void File::removeImage(const ImageItem &item, int page)
{
    ContentEdits e;
    e.replaced[item.loc] = {};
    apply(e, page);
}

static QByteArray matrixBytes(const QTransform &m)
{
    QByteArray out;
    for (double v : {m.m11(), m.m12(), m.m21(), m.m22(), m.dx(), m.dy()}) out += formatNumber(v, 9) + ' ';
    return out + "cm ";
}

QByteArray File::extractImage(const ImageItem &item) const
{
    File f;
    const QRectF r = item.rect();
    f.insertBlankPage(r.size(), 0);
    QByteArray body = "q " + formatNumber(item.color.redF()) + ' ' + formatNumber(item.color.greenF()) + ' ' + formatNumber(item.color.blueF()) + " rg "
        + matrixBytes(item.matrix * QTransform::fromTranslate(-r.left(), -r.top()));
    if (item.object.isNull()) body += item.inlineData;
    else {
        QHash<int, int> map;
        Obj o = f.remap(item.object, *this, map);
        if (!o.isRef()) o = Obj::ref(f.add(o));
        f.setPageKey(0, "Resources", Obj::dict({{"XObject", Obj::dict({{"Im", o}})}}));
        body += "/Im Do";
    }
    f.setPageKey(0, "Contents", Obj::ref(f.addStream(body + " Q")));
    return f.data();
}

void File::redact(const QRectF &rect, int page)
{
    const PageContent c = content(page);
    ContentEdits e;
    QList<Glyph> hit;
    for (const Glyph &g : c.glyphs) if (rect.contains(g.center())) hit.append(g);
    e.remove(hit);
    for (const ImageItem &item : c.images) {
        const QRectF r = item.rect();
        if (!r.intersects(rect)) continue;
        if (rect.contains(r)) { e.replaced[item.loc] = {}; continue; }
        bool ok = false;
        const QTransform inv = item.matrix.inverted(&ok);
        const int id = ok ? blackenedImage(item, rect) : 0;
        if (!id) continue;
        const QByteArray name = "Rd" + QByteArray::number(id);
        e.xobjects[name] = Obj::ref(id);
        // Undo the current matrix, so the replacement is placed in page space.
        e.replaced[item.loc] = "q " + matrixBytes(QTransform(r.width(), 0, 0, r.height(), r.left(), r.top()) * inv) + '/' + name + " Do Q";
    }
    apply(e, page);
}

int File::blackenedImage(const ImageItem &item, const QRectF &rect)
{
    const QRectF r = item.rect();
    if (!renderPdf || r.width() <= 0 || r.height() <= 0) return 0;
    const Obj o = resolve(item.object);
    const double native = std::max(resolve(o["Width"]).number() / r.width(), resolve(o["Height"]).number() / r.height());
    const double s = std::min(std::max(native, 2.0), 6000 / std::max(r.width(), r.height()));
    const QSize size(std::max(1, qRound(r.width() * s)), std::max(1, qRound(r.height() * s)));
    QImage img = renderPdf(extractImage(item), size).convertToFormat(QImage::Format_ARGB32);
    if (img.isNull()) return 0;
    {
        QPainter p(&img);
        const QRectF d = rect.translated(-r.topLeft());
        const double sx = size.width() / r.width(), sy = size.height() / r.height();
        p.fillRect(QRectF(d.left() * sx, (r.height() - d.bottom()) * sy, d.width() * sx, d.height() * sy), Qt::black);
    }
    QByteArray color, alpha;
    color.reserve(qsizetype(img.width()) * img.height() * 3);
    bool opaque = true;
    for (int y = 0; y < img.height(); ++y) {
        const QRgb *l = reinterpret_cast<const QRgb *>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            color.append(char(qRed(l[x]))); color.append(char(qGreen(l[x]))); color.append(char(qBlue(l[x])));
            alpha.append(char(qAlpha(l[x])));
            opaque &= qAlpha(l[x]) == 255;
        }
    }
    Dict d{{"Type", Obj::name("XObject")}, {"Subtype", Obj::name("Image")}, {"Width", Obj::integer(img.width())}, {"Height", Obj::integer(img.height())},
           {"BitsPerComponent", Obj::integer(8)}, {"ColorSpace", Obj::name("DeviceRGB")}};
    if (!opaque) { Dict m = d; m["ColorSpace"] = Obj::name("DeviceGray"); d["SMask"] = Obj::ref(addStream(alpha, m)); }
    return addStream(color, d);
}

// MARK: Adding content

void File::addXObjects(const Dict &x, int page)
{
    Dict res = pageResources(page), all = resolve(res.value("XObject")).entries();
    all.insert(x);
    res["XObject"] = Obj::dict(all);
    setPageKey(page, "Resources", Obj::dict(res));
}

void File::appendContent(const QByteArray &tail, int page)
{
    // Isolate the original content so its graphics state cannot leak into what follows.
    const QByteArray body = contentBytes(page);
    int depth = 0;
    for (const ContentOp &op : parseContent(body)) { if (op.name == "q") ++depth; else if (op.name == "Q") depth = std::max(0, depth - 1); }
    setPageKey(page, "Contents", Obj::ref(addStream("q\n" + body + '\n' + QByteArray("Q ").repeated(depth + 1) + tail + '\n')));
}

void File::stamp(const QByteArray &overlay, const QTransform &place, int page)
{
    File src(overlay);
    // Qt writes the space glyph as a tab, which breaks searching and copying in other programs.
    for (Obj &o : src.m_objects) {
        if (!o.isDict() || !o.entries().contains("ToUnicode")) continue;
        auto chars = parseCMap(src.decoded(o["ToUnicode"]));
        if (!std::any_of(chars.begin(), chars.end(), [](const QString &s) { return s == "\t"; })) continue;
        const int digits = src.resolve(o["Subtype"]).nameValue() == "Type0" ? 4 : 2;
        QByteArray body;
        for (auto it = chars.begin(); it != chars.end(); ++it) {
            body += "1 beginbfchar\n<" + QByteArray::number(it.key(), 16).rightJustified(digits, '0') + "> <";
            for (QChar c : *it == "\t" ? QStringLiteral(" ") : *it) body += QByteArray::number(c.unicode(), 16).rightJustified(4, '0');
            body += ">\nendbfchar\n";
        }
        const QByteArray top = digits == 4 ? "<0000> <FFFF>" : "<00> <FF>";
        src.m_objects[o["ToUnicode"].refId()] = Obj::stream({{"Filter", Obj::name("FlateDecode")}}, filters::deflate(
            "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n"
            "1 begincodespacerange\n" + top + "\nendcodespacerange\n" + body + "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n"));
    }
    QHash<int, int> map;
    const Obj res = remap(Obj::dict(src.pageResources(0)), src, map);
    const QRectF b = src.mediaBox(0);
    const int form = addStream(src.contentBytes(0), {{"Type", Obj::name("XObject")}, {"Subtype", Obj::name("Form")}, {"Resources", res},
        {"BBox", Obj::array({Obj::real(b.left()), Obj::real(b.top()), Obj::real(b.right()), Obj::real(b.bottom())})}});
    const QByteArray name = "Ov" + QByteArray::number(form);
    addXObjects({{name, Obj::ref(form)}}, page);
    appendContent("q " + matrixBytes(place) + '/' + name + " Do Q", page);
}

void File::stampHighlight(const QList<QPolygonF> &shapes, const QColor &color, double opacity, int page)
{
    Dict res = pageResources(page), gs = resolve(res.value("ExtGState")).entries();
    const QByteArray name = "Hl" + QByteArray::number(m_next);
    gs[name] = Obj::ref(add(Obj::dict({{"Type", Obj::name("ExtGState")}, {"BM", Obj::name("Multiply")}, {"ca", Obj::real(opacity)}})));
    res["ExtGState"] = Obj::dict(gs);
    setPageKey(page, "Resources", Obj::dict(res));
    QByteArray body = "q /" + name + " gs " + formatNumber(color.redF()) + ' ' + formatNumber(color.greenF()) + ' ' + formatNumber(color.blueF()) + " rg ";
    for (const QPolygonF &s : shapes) {
        for (int i = 0; i < s.size(); ++i) body += formatNumber(s[i].x()) + ' ' + formatNumber(s[i].y()) + (i ? " l " : " m ");
        body += "h ";
    }
    appendContent(body + "f Q", page);
}

File File::forDisplay() const
{
    File f = *this;
    for (int page = 0; page < pageCount(); ++page) {
        const Array annots = resolve(pageDict(page).value("Annots")).items();
        Array rest;
        Dict forms;
        QByteArray body;
        for (const Obj &ref : annots) {
            const Obj a = resolve(ref);
            if (resolve(a["Subtype"]).nameValue() != "Widget") { rest.append(ref); continue; }
            if (resolve(a["F"]).toInt() & 2) continue;
            Obj ap = resolve(a["AP"])["N"];
            if (resolve(ap).isDict()) ap = resolve(ap).entries().value(resolve(a["AS"]).nameValue());
            const Obj form = resolve(ap);
            const QRectF to = rectOf(a["Rect"]), box = rectOf(form["BBox"]);
            if (!form.isStream() || box.width() <= 0 || box.height() <= 0) continue;
            QTransform m;
            const Array v = resolve(form["Matrix"]).items();
            if (v.size() == 6) m = QTransform(v[0].number(), v[1].number(), v[2].number(), v[3].number(), v[4].number(), v[5].number());
            const QRectF b = m.mapRect(box);
            const QTransform place(to.width() / b.width(), 0, 0, to.height() / b.height(), to.left() - b.left() * to.width() / b.width(), to.top() - b.top() * to.height() / b.height());
            if (!ap.isRef()) ap = Obj::ref(f.add(ap));
            const QByteArray name = "Wg" + QByteArray::number(ap.refId());
            forms[name] = ap;
            body += "q " + matrixBytes(place) + '/' + name + " Do Q ";
        }
        if (rest.size() == annots.size()) continue;
        f.setPageKey(page, "Annots", Obj::array(rest));
        if (forms.isEmpty()) continue;
        f.addXObjects(forms, page);
        f.appendContent(body, page);
    }
    return f;
}
}
