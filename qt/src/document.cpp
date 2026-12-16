#include "document.h"
#include "render.h"
#include <QDateTime>
#include <QPainterPath>
#include <QPdfWriter>
#include <cmath>
#include <numbers>

using pdf::Indices;

QTransform PageGeometry::toView() const
{
    const double z = zoom;
    switch (rotation) {
    case 90: return {0, z, z, 0, -crop.top() * z, -crop.left() * z};
    case 180: return {-z, 0, 0, z, crop.right() * z, -crop.top() * z};
    case 270: return {0, -z, -z, 0, crop.bottom() * z, crop.right() * z};
    default: return {z, 0, 0, -z, -crop.left() * z, crop.bottom() * z};
    }
}

class SnapshotCommand : public QUndoCommand {
public:
    SnapshotCommand(Document *d, const State &before, const QString &name, bool base, const QString &key)
        : QUndoCommand(name), doc(d), old(before), now(d->state), base(base), key(key), time(QDateTime::currentMSecsSinceEpoch()) {}
    void undo() override { doc->restore(old, base); }
    void redo() override { if (!first) doc->restore(now, base); first = false; }
    int id() const override { return key.isEmpty() ? -1 : 1; }
    bool mergeWith(const QUndoCommand *o) override
    {
        auto c = static_cast<const SnapshotCommand *>(o);
        if (c->key != key || c->time - time > 1000) return false;
        now = c->now;
        time = c->time;
        return true;
    }

private:
    Document *doc;
    State old, now;
    bool base, first = true;
    QString key;
    qint64 time;
};

Document::Document(const pdf::File &file, QObject *parent) : QObject(parent)
{
    state.file = file;
    reload();
}

void Document::reload()
{
    m_content.clear();
    m_pdf.close();
    m_buffer.close();
    m_buffer.setData(state.file.forDisplay().data());
    m_buffer.open(QIODevice::ReadOnly);
    m_pdf.load(&m_buffer);
    currentPage = std::clamp(currentPage, 0, std::max(0, pageCount() - 1));
}

const pdf::PageContent &Document::content(int page)
{
    const int id = pageId(page);
    if (!m_content.contains(id)) m_content.insert(id, state.file.content(page));
    return m_content[id];
}

QImage Document::render(int page, double scale)
{
    const QSizeF s = geometry(page, 1).size();
    scale = std::min(scale, std::sqrt(36e6 / std::max(1.0, s.width() * s.height())));
    const QSize px = (s * scale).toSize().expandedTo({1, 1});
    QImage out(px, QImage::Format_RGB32);
    out.fill(Qt::white);
    QPdfDocumentRenderOptions o;
    o.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
    QPainter p(&out);
    p.drawImage(0, 0, m_pdf.render(page, px, o));
    return out;
}

QImage Document::picture(int page, double scale)
{
    QImage img = render(page, scale);
    QPainter p(&img);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.setTransform(geometry(page, img.width() / geometry(page, 1).size().width()).toView());
    for (const Element &e : elements(page)) e.draw(p);
    return img;
}

std::optional<Element> Document::selectedElement() const
{
    if (selectedPage < 0 || selectedPage >= pageCount()) return std::nullopt;
    for (const Element &e : elements(selectedPage)) if (e.id == selected) return e;
    return std::nullopt;
}

void Document::select(int page, const QUuid &id)
{
    if (page == selectedPage && id == selected) return;
    selectedPage = page;
    selected = id;
    emit interfaceChanged();
}

void Document::setTool(Tool t)
{
    if (t == tool) return;
    emit aboutToEdit();
    tool = t;
    if (t != Tool::Select) { selectedPage = -1; selected = {}; }
    emit interfaceChanged();
}

// MARK: Changes and undo

void Document::perform(const QString &name, bool base, const std::function<void(State &)> &body, const QString &key)
{
    const State before = state;
    body(state);
    if (base) reload();
    undo.push(new SnapshotCommand(this, before, name, base, key));
    if (!selectedElement()) { selectedPage = -1; selected = {}; }
    if (base && !m_query.isEmpty()) search(m_query);
    emit changed(base);
    emit interfaceChanged();
}

void Document::restore(const State &s, bool base)
{
    state = s;
    if (base) reload();
    if (!selectedElement()) { selectedPage = -1; selected = {}; }
    if (base && !m_query.isEmpty()) search(m_query);
    emit changed(base);
    emit interfaceChanged();
}

void Document::update(int page, const Element &e)
{
    for (Element &x : state.elements[pageId(page)]) if (x.id == e.id) x = e;
}

void Document::commit(const QString &name, const State &before)
{
    undo.push(new SnapshotCommand(this, before, name, false, {}));
    emit changed(false);
    emit interfaceChanged();
}

void Document::add(const Element &e, int page, const QString &name, bool sel)
{
    perform(name, false, [&](State &s) { s.elements[s.file.pages()[page]].append(e); });
    if (sel) select(page, e.id);
}

void Document::modify(const QString &name, const std::function<void(Element &)> &body, const QString &key)
{
    if (!selectedElement()) return;
    perform(name, false, [&](State &s) { for (Element &e : s.elements[s.file.pages()[selectedPage]]) if (e.id == selected) body(e); }, key.isEmpty() ? key : key + selected.toString());
}

void Document::removeSelected()
{
    if (!selectedElement()) return;
    const QUuid id = selected;
    perform(tr("Eliminar objeto"), false, [&](State &s) { s.elements[s.file.pages()[selectedPage]].removeIf([&](const Element &e) { return e.id == id; }); });
}

void Document::duplicateSelected()
{
    auto e = selectedElement();
    if (!e) return;
    e->id = QUuid::createUuid();
    e->center += QPointF(12, -12);
    add(*e, selectedPage, tr("Duplicar objeto"));
}

void Document::arrange(bool front)
{
    const auto e = selectedElement();
    if (!e) return;
    perform(tr("Ordenar"), false, [&](State &s) {
        auto &l = s.elements[s.file.pages()[selectedPage]];
        l.removeIf([&](const Element &x) { return x.id == e->id; });
        if (front) l.append(*e); else l.prepend(*e);
    });
}

void Document::lift(const pdf::ImageItem &item, int page)
{
    const AssetPtr a = ImageAsset::fromData(state.file.extractImage(item));
    if (!a) return;
    const Element e(a, item.rect());
    perform(tr("Mover imagen"), true, [&](State &s) { s.file.removeImage(item, page); s.elements[s.file.pages()[page]].prepend(e); });
    select(page, e.id);
}

void Document::removeImage(const pdf::ImageItem &item, int page) { perform(tr("Eliminar imagen"), true, [&](State &s) { s.file.removeImage(item, page); }); }

void Document::redact(const QRectF &rect, int page)
{
    perform(tr("Censurar"), true, [&](State &s) {
        s.file.redact(rect, page);
        auto &l = s.elements[s.file.pages()[page]];
        // Objects added in this session lose what is under the mark too.
        l.removeIf([&](const Element &e) { return rect.contains(e.center); });
        l.append(Element(Figure{Figure::Rectangle, QColor(), Qt::black, 0}, rect));
    });
}

TextStyle Document::styleOf(const pdf::TextRun &r)
{
    const QFont f = pdf::matchFont(r.fontName, 100);
    return {f.family(), f.bold(), f.italic(), std::round(r.fontSize * 10) / 10, r.color, Qt::AlignLeft};
}

void Document::replace(State &s, int page, const pdf::TextRun &run, const QString &text, const TextStyle &style, bool restyled, const QColor &paper)
{
    if (text.trimmed().isEmpty()) { s.file.removeText({run}, page); return; }
    if (!restyled && !run.invisible && !run.text.contains(QChar(0xFFFD)) && !text.contains('\n') && s.file.replaceText(run, text, page)) return;
    s.file.removeText({run}, page);
    TextBox box{text, style, true, run.invisible ? paper : QColor()};
    Element e(box, QRectF(QPointF(), box.fit(0)), run.angle);
    // Keep the baseline: move the box so that its first baseline starts where the old text did.
    e.center += run.baseline - e.toPage().map(QPointF(-e.size.width() / 2, -e.size.height() / 2 + box.ascent()));
    s.elements[s.file.pages()[page]].append(e);
}

void Document::setField(const pdf::FormField &f, const QString &value) { perform(tr("Rellenar campo"), true, [&](State &s) { s.file.setField(f, value); }); }

TextStyle Document::activeText() const
{
    if (!session) if (const auto e = selectedElement()) if (auto t = e->as<TextBox>()) return t->style;
    return textStyle;
}

void Document::setText(const std::function<void(TextStyle &)> &body)
{
    TextStyle s = activeText();
    body(s);
    s.size = std::clamp(s.size, 2.0, 400.0);
    if (s == activeText()) return;
    textStyle = s;
    if (!session) {
        if (const auto e = selectedElement(); e && e->as<TextBox>()) {
            modify(tr("Formato de texto"), [&](Element &x) { x.as<TextBox>()->style = s; x.refit(); }, "text");
            return;
        }
    }
    emit interfaceChanged();
}

// MARK: Pages

void Document::deletePages(const Indices &set)
{
    perform(tr("Eliminar páginas"), true, [&](State &s) { for (int i : set) s.elements.remove(s.file.pages()[i]); s.file.deletePages(set); });
}
void Document::movePages(const Indices &set, int to) { perform(tr("Mover páginas"), true, [&](State &s) { s.file.movePages(set, to); }); }
void Document::rotatePages(const Indices &set, int degrees) { perform(tr("Girar páginas"), true, [&](State &s) { s.file.rotatePages(set, degrees); }); }
void Document::insertBlank(int at)
{
    const QSizeF size = state.file.cropBox(std::clamp(at - 1, 0, pageCount() - 1)).size();
    perform(tr("Insertar página"), true, [&](State &s) { s.file.insertBlankPage(size, at); });
}

void Document::duplicatePages(const Indices &set)
{
    perform(tr("Duplicar páginas"), true, [&](State &s) {
        const pdf::File copy = s.file;
        int at = *set.rbegin() + 1;
        s.file.insertPages(copy, set, at);
        for (int i : set) {
            QList<Element> l = s.elements.value(copy.pages()[i]);
            for (Element &e : l) e.id = QUuid::createUuid();
            if (!l.isEmpty()) s.elements[s.file.pages()[at]] = l;
            ++at;
        }
    });
}

void Document::insertFiles(const QList<pdf::File> &files, int at)
{
    perform(tr("Insertar páginas"), true, [&](State &s) {
        for (const pdf::File &f : files) {
            Indices all;
            for (int i = 0; i < f.pageCount(); ++i) all.insert(i);
            s.file.insertPages(f, all, at);
            at += f.pageCount();
        }
    });
}

// MARK: Search

void Document::search(const QString &query)
{
    const bool same = query == m_query;
    m_query = query;
    matches.clear();
    if (!query.isEmpty()) {
        for (int p = 0; p < pageCount(); ++p) {
            for (const pdf::TextRun &r : content(p).runs) {
                for (qsizetype at = r.text.indexOf(query, 0, Qt::CaseInsensitive); at >= 0; at = r.text.indexOf(query, at + query.size(), Qt::CaseInsensitive)) {
                    QRectF box;
                    qsizetype pos = 0;
                    for (int i = 0; i < r.pieces.size(); ++i) {
                        const qsizetype next = pos + r.pieces[i].size();
                        if (next > at && pos < at + query.size()) box = box.isNull() ? r.glyphs[i].bounds() : box.united(r.glyphs[i].bounds());
                        pos = next;
                    }
                    matches.append({p, box});
                }
            }
        }
    }
    matchIndex = same ? std::clamp(matchIndex, 0, std::max(0, int(matches.size()) - 1)) : 0;
}

int Document::replaceAll(const QString &query, const QString &with)
{
    int count = 0;
    if (query.isEmpty() || matches.isEmpty()) return 0;
    perform(tr("Reemplazar todo"), true, [&](State &s) {
        for (int p = 0; p < s.file.pageCount(); ++p) {
            // Each replacement changes the operators, so look the page up again after every one.
            auto hits = [&] { QList<pdf::TextRun> l; for (const auto &r : s.file.content(p).runs) if (r.text.contains(query, Qt::CaseInsensitive)) l.append(r); return l; };
            int done = 0;
            for (auto l = hits(); done < l.size();) {
                const pdf::TextRun r = l[done];
                QString t = r.text;
                replace(s, p, r, t.replace(query, with, Qt::CaseInsensitive), styleOf(r), false, Qt::white);
                ++count;
                const auto after = hits();
                // A line that still matches, because the new text contains the old one, must not be visited twice.
                if (after.size() >= l.size()) ++done;
                l = after;
            }
        }
    });
    return count;
}

// MARK: Output

pdf::File pageFromImage(const ImageAsset &a)
{
    const QSizeF page = a.size.width() > a.size.height() ? QSizeF(842, 595) : QSizeF(595, 842);
    pdf::File f;
    f.insertBlankPage(page, 0);
    State s{f, {}};
    const QSizeF fit = a.size.scaled(page, Qt::KeepAspectRatio);
    s.elements[f.pages()[0]] = {Element(std::make_shared<ImageAsset>(a), QRectF(QPointF((page.width() - fit.width()) / 2, (page.height() - fit.height()) / 2), fit))};
    Document d(f);
    d.state = s;
    return d.baked();
}

pdf::File Document::baked() const
{
    pdf::File f = state.file;
    for (int page = 0; page < f.pageCount(); ++page) {
        const QRectF box = f.mediaBox(page);
        QList<Element> group;
        auto flush = [&] {
            if (group.isEmpty()) return;
            const QSizeF size(std::ceil(box.width()), std::ceil(box.height()));
            QBuffer b;
            b.open(QIODevice::WriteOnly);
            {
                QPdfWriter w(&b);
                w.setResolution(1200);
                w.setPageSize(QPageSize(size, QPageSize::Point, {}, QPageSize::ExactMatch));
                w.setPageMargins({});
                QPainter p(&w);
                const double k = 1200 / 72.0;
                p.setTransform(QTransform(k, 0, 0, -k, -box.left() * k, (size.height() + box.top()) * k));
                for (const Element &e : group) e.draw(p);
            }
            f.stamp(b.data(), QTransform::fromTranslate(box.left(), box.top()), page);
            group.clear();
        };
        for (const Element &e : state.elements.value(f.pages()[page])) {
            const QRectF r = e.local();
            if (const Highlight *h = e.as<Highlight>()) {
                flush();
                QList<QPolygonF> shapes;
                for (const QRectF &u : h->rects) {
                    const QRectF l(r.left() + u.left() * r.width(), r.top() + u.top() * r.height(), u.width() * r.width(), u.height() * r.height());
                    shapes.append(e.toPage().map(QPolygonF({l.topLeft(), l.topRight(), l.bottomRight(), l.bottomLeft()})));
                }
                f.stampHighlight(shapes, h->color, e.opacity, page);
            } else if (const AssetPtr *a = e.as<AssetPtr>(); a && (*a)->isPdf() && e.opacity >= 1) {
                // Images taken from the PDF go back untouched, at full quality.
                flush();
                const QSizeF s = (*a)->size;
                f.stamp((*a)->pdf, QTransform(r.width() / s.width(), 0, 0, -r.height() / s.height(), r.left(), r.bottom()) * e.toPage(), page);
            } else group.append(e);
        }
        flush();
    }
    return f;
}
