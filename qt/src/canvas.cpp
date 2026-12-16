#include "canvas.h"
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFileInfo>
#include <QFile>
#include <QFontMetricsF>
#include <QMenu>
#include <QMimeData>
#include <QPainterPath>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextDocument>
#include <cmath>
#include <numbers>

std::optional<Element> Canvas::s_clipboard;
static constexpr double Gap = 18;

static Element frameOf(const pdf::ImageItem &i) { return Element(Figure{Figure::Rectangle, QColor(), QColor(), 0}, i.rect()); }

void InlineEditor::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Escape) { emit cancelled(); return; }
    const bool enter = e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter;
    if (enter && (singleLine || e->modifiers() & Qt::ControlModifier)) { emit accepted(); return; }
    QTextEdit::keyPressEvent(e);
}
void InlineEditor::insertFromMimeData(const QMimeData *d)
{
    QString t = d->text();
    insertPlainText(singleLine ? t.replace('\n', ' ') : t);
}

Canvas::Canvas(QWidget *parent) : QAbstractScrollArea(parent)
{
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    setAcceptDrops(true);
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_AcceptTouchEvents);
    setAccessibleName(tr("Páginas del PDF"));
    m_renderTimer.setSingleShot(true);
    connect(&m_renderTimer, &QTimer::timeout, this, &Canvas::renderNext);
}

QWidget *Canvas::editor() const { return m_editor; }

void Canvas::setDocument(Document *d)
{
    doc = d;
    connect(d, &Document::aboutToEdit, this, &Canvas::finishEditing);
    connect(d, &Document::changed, this, [this](bool base) {
        m_drag.reset(); m_draft.reset();
        if (base) {
            m_pageImage.reset(); m_hover.reset(); m_textPage = -1;
            for (Tile &t : m_tiles) t.scale = 0;   // Keep the old picture until the new one is ready.
            layoutPages();
        }
        viewport()->update();
    });
    connect(d, &Document::interfaceChanged, this, [this] {
        if (doc->tool != Tool::Select) { m_pageImage.reset(); m_textPage = -1; }
        styleEditor();
        viewport()->update();
    });
    fitWidth();
}

// MARK: Layout

QPointF Canvas::offset() const { return QPointF(horizontalScrollBar()->value(), verticalScrollBar()->value()); }

void Canvas::layoutPages()
{
    if (!doc) return;
    QList<QSizeF> sizes;
    double widest = 0;
    for (int i = 0; i < doc->pageCount(); ++i) { sizes.append(geometry(i).size()); widest = std::max(widest, sizes.last().width()); }
    const QSize v = viewport()->size();
    const double width = std::max<double>(v.width(), widest + Gap * 2);
    double y = Gap;
    m_frames.clear();
    for (const QSizeF &s : sizes) { m_frames.append(QRectF(std::round((width - s.width()) / 2), std::round(y), std::round(s.width()), std::round(s.height()))); y += s.height() + Gap; }
    m_total = {width, y};
    horizontalScrollBar()->setRange(0, std::max(0, int(width) - v.width()));
    horizontalScrollBar()->setPageStep(v.width());
    verticalScrollBar()->setRange(0, std::max(0, int(y) - v.height()));
    verticalScrollBar()->setPageStep(v.height());
    verticalScrollBar()->setSingleStep(40);
    horizontalScrollBar()->setSingleStep(40);
    trackPage();
    placeEditor();
    viewport()->update();
}

void Canvas::trackPage()
{
    const double y = verticalScrollBar()->value() + viewport()->height() * 0.4;
    int best = 0;
    double dist = 1e12;
    for (int i = 0; i < m_frames.size(); ++i) {
        const double d = m_frames[i].top() > y ? m_frames[i].top() - y : std::max(0.0, y - m_frames[i].bottom());
        if (d < dist) { dist = d; best = i; }
    }
    if (doc && best != doc->currentPage) { doc->currentPage = best; emit pageChanged(); }
}

void Canvas::resizeEvent(QResizeEvent *) { if (m_fit) fitWidth(); else layoutPages(); }
void Canvas::scrollContentsBy(int, int) { trackPage(); placeEditor(); viewport()->update(); }

void Canvas::setZoom(double z, QPointF anchor)
{
    if (!doc || m_frames.isEmpty()) return;
    m_fit = false;
    if (anchor.x() < 0) anchor = QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0);
    const QPointF c = anchor + offset();
    int page = 0;
    for (int i = 0; i < m_frames.size(); ++i) if (m_frames[i].top() <= c.y()) page = i;
    const QPointF rel = (c - m_frames[page].topLeft()) / m_zoom;
    m_zoom = std::clamp(z, 0.15, 5.0);
    layoutPages();
    const QPointF to = m_frames[page].topLeft() + rel * m_zoom - anchor;
    horizontalScrollBar()->setValue(qRound(to.x()));
    verticalScrollBar()->setValue(qRound(to.y()));
    styleEditor();
    emit zoomChanged();
}

void Canvas::fitWidth()
{
    if (!doc) return;
    double widest = 1;
    for (int i = 0; i < doc->pageCount(); ++i) widest = std::max(widest, doc->geometry(i, 1).size().width());
    const int bar = verticalScrollBar()->isVisible() ? 0 : verticalScrollBar()->sizeHint().width();
    const double z = std::clamp((viewport()->width() - bar - Gap * 2) / widest, 0.15, 2.0);
    if (m_frames.isEmpty()) { m_zoom = z; layoutPages(); emit zoomChanged(); } else {
        // Keep what is at the top of the view, and the very top when nothing was scrolled.
        const bool top = verticalScrollBar()->value() <= 0;
        setZoom(z, {viewport()->width() / 2.0, 0});
        if (top) verticalScrollBar()->setValue(0);
    }
    m_fit = true;
}

void Canvas::goTo(int page, const QRectF &rect)
{
    if (page < 0 || page >= m_frames.size()) return;
    if (rect.isNull()) verticalScrollBar()->setValue(int(m_frames[page].top() - Gap));
    else {
        const QRectF r = geometry(page).toView().mapRect(rect).translated(m_frames[page].topLeft());
        if (!QRectF(offset(), viewport()->size()).contains(r)) {
            verticalScrollBar()->setValue(int(r.center().y() - viewport()->height() / 2.0));
            horizontalScrollBar()->setValue(int(r.center().x() - viewport()->width() / 2.0));
        }
    }
    viewport()->update();
}

Canvas::Spot Canvas::onPage(QPointF w, int page) const
{
    const QPointF v = w + offset() - m_frames[page].topLeft();
    return {page, geometry(page).toView().inverted().map(v), v};
}
Canvas::Spot Canvas::locate(QPointF w) const
{
    for (int i = 0; i < m_frames.size(); ++i) if (m_frames[i].contains(w + offset())) return onPage(w, i);
    return {};
}
QPoint Canvas::toWidget(int page, QPointF p) const { return (geometry(page).toView().map(p) + m_frames[page].topLeft() - offset()).toPoint(); }

QPointF Canvas::visibleCenter(int page) const
{
    QRectF r = m_frames[page].intersected(QRectF(offset(), viewport()->size()));
    if (r.height() < 40) r = m_frames[page];
    return geometry(page).toView().inverted().map(r.center() - m_frames[page].topLeft());
}

// MARK: Painting

void Canvas::renderNext()
{
    if (!doc) return;
    const double want = m_zoom * devicePixelRatioF();
    const QRectF view(offset(), viewport()->size()), around = view.adjusted(0, -view.height() * 0.5, 0, view.height() * 0.5);
    int next = -1;
    for (int i = 0; i < m_frames.size(); ++i) {
        if (!m_frames[i].intersects(around)) { if (!m_frames[i].intersects(view.adjusted(0, -3 * view.height(), 0, 3 * view.height()))) m_tiles.remove(i); continue; }
        if (m_tiles.value(i).scale == want) continue;
        // What is on screen goes first.
        if (next < 0 || (m_frames[i].intersects(view) && !m_frames[next].intersects(view))) next = i;
    }
    if (next < 0) return;
    m_tiles[next] = {doc->render(next, want), want};
    viewport()->update();
    m_renderTimer.start(0);
}

void Canvas::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    const QColor window = palette().color(QPalette::Window);
    p.fillRect(viewport()->rect(), window.lightness() < 128 ? window.darker(130) : window.darker(112));
    if (!doc) return;
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
    const QColor accent = palette().color(QPalette::Highlight);
    bool missing = false;
    for (int i = 0; i < m_frames.size(); ++i) {
        const QRectF f = m_frames[i].translated(-offset());
        if (!f.intersects(viewport()->rect())) continue;
        p.fillRect(f.translated(0, 2).adjusted(-1, -1, 1, 1), QColor(0, 0, 0, 50));
        p.fillRect(f, Qt::white);
        const Tile &t = m_tiles.value(i);
        if (!t.image.isNull()) p.drawImage(f, t.image);
        missing |= t.scale != m_zoom * devicePixelRatioF();

        const QTransform view = geometry(i).toView() * QTransform::fromTranslate(f.x(), f.y());
        p.save();
        p.setClipRect(f);
        p.save();
        p.setTransform(view, true);
        for (const Element &e : doc->elements(i)) if (!(doc->session && doc->session->element && doc->session->element->id == e.id)) e.draw(p);
        if (m_draft && m_draft->first == i) m_draft->second.draw(p);
        if (!m_ink.isEmpty() && m_drag && m_drag->page == i) p.strokePath(smoothPath(m_ink), QPen(doc->stroke, doc->lineWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.restore();

        for (int k = 0; k < doc->matches.size(); ++k)
            if (doc->matches[k].page == i) p.fillRect(view.mapRect(doc->matches[k].rect), k == doc->matchIndex ? QColor(255, 140, 0, 120) : QColor(255, 225, 0, 110));
        if (m_textPage == i) { QColor c = accent; c.setAlpha(90); for (const QRectF &r : m_textRects) p.fillRect(view.mapRect(r), c); }
        p.restore();
        if (m_hover && m_hover->first == i && !m_editor) {
            const QRectF r = view.mapRect(m_hover->second).adjusted(-2, -1, 2, 1);
            QColor c = accent;
            c.setAlpha(28);
            p.setPen(QPen(accent, 1, Qt::DashLine));
            p.setBrush(c);
            p.drawRect(r);
        }
        if (m_pageImage && m_pageImage->first == i) drawFrame(p, frameOf(m_pageImage->second), view, false);
        if (doc->selectedPage == i && !doc->session) if (const auto e = doc->selectedElement()) drawFrame(p, *e, view, true);
    }
    if (missing && !m_renderTimer.isActive()) m_renderTimer.start(0);
}

QList<std::pair<int, int>> Canvas::handles(const Element &e) const
{
    QList<std::pair<int, int>> h{{-1, -1}, {1, -1}, {-1, 1}, {1, 1}, {-1, 0}, {1, 0}};
    if (!e.as<TextBox>()) h << std::pair(0, -1) << std::pair(0, 1);
    return h;
}
QPointF Canvas::handlePoint(const Element &e, int hx, int hy, const QTransform &t) const { return t.map(e.toPage().map(QPointF(hx * e.size.width() / 2, hy * e.size.height() / 2))); }
QPointF Canvas::rotatePoint(const Element &e, const QTransform &t) const { return t.map(e.toPage().map(QPointF(0, -e.size.height() / 2 - 22 / m_zoom))); }

void Canvas::drawFrame(QPainter &p, const Element &e, const QTransform &t, bool rotate) const
{
    const QColor accent = palette().color(QPalette::Highlight);
    p.setPen(QPen(accent, 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawPolygon(QPolygonF({handlePoint(e, -1, -1, t), handlePoint(e, 1, -1, t), handlePoint(e, 1, 1, t), handlePoint(e, -1, 1, t)}));
    if (rotate) p.drawLine(handlePoint(e, 0, -1, t), rotatePoint(e, t));
    p.setBrush(Qt::white);
    for (const auto &[x, y] : handles(e)) p.drawEllipse(handlePoint(e, x, y, t), 4, 4);
    if (rotate) p.drawEllipse(rotatePoint(e, t), 5, 5);
}

QColor Canvas::paperColor(int page, const QRectF &r) const
{
    // Lightest color just around an area: the paper behind a scanned word.
    const QImage img = m_tiles.value(page).image;
    if (img.isNull()) return Qt::white;
    const QRectF v = geometry(page).toView().mapRect(r);
    const double k = img.width() / m_frames[page].width();
    QColor best;
    for (QPointF q : {QPointF(v.left() - 2, v.top() - 1), QPointF(v.right() + 2, v.top() - 1), QPointF(v.left() - 2, v.bottom() + 1), QPointF(v.right() + 2, v.bottom() + 1), QPointF(v.center().x(), v.top() - 1)}) {
        const QPoint px = (q * k).toPoint();
        if (!img.valid(px)) continue;
        const QColor c = img.pixelColor(px);
        if (!best.isValid() || c.lightness() > best.lightness()) best = c;
    }
    return best.isValid() ? best : QColor(Qt::white);
}

// MARK: What is under the mouse

std::optional<pdf::TextRun> Canvas::runAt(QPointF p, int page) const
{
    std::optional<pdf::TextRun> best;
    for (const pdf::TextRun &r : doc->content(page).runs)
        if (r.rect.adjusted(-2, -1, 2, 1).contains(p) && (!best || r.rect.width() * r.rect.height() < best->rect.width() * best->rect.height())) best = r;
    return best;
}
std::optional<pdf::ImageItem> Canvas::imageAt(QPointF p, int page) const
{
    const QRectF box = doc->state.file.cropBox(page);
    const auto &l = doc->content(page).images;
    for (auto it = l.rbegin(); it != l.rend(); ++it) {
        const QRectF r = it->rect(), v = r.intersected(box);
        // Full-page scans and backgrounds would only get in the way.
        if (r.contains(p) && v.width() * v.height() < box.width() * box.height() * 0.85) return *it;
    }
    return std::nullopt;
}
std::optional<Element> Canvas::textBoxAt(QPointF p, int page) const
{
    const auto l = doc->elements(page);
    for (auto it = l.rbegin(); it != l.rend(); ++it) if (it->as<TextBox>() && it->hit(p, 2)) return *it;
    return std::nullopt;
}
bool Canvas::pickHandle(const Element &e, QPointF v, int page, bool rotate, Drag &d) const
{
    const QTransform t = geometry(page).toView();
    auto around = [&](QPointF a, double r) { return std::hypot(a.x() - v.x(), a.y() - v.y()) < r; };
    if (rotate && around(rotatePoint(e, t), 9)) { d.handle = Rotate; return true; }
    for (const auto &[x, y] : handles(e)) if (around(handlePoint(e, x, y, t), 8)) { d.handle = Resize; d.hx = x; d.hy = y; return true; }
    return false;
}

// MARK: Mouse

void Canvas::mousePressEvent(QMouseEvent *e) { press(e, false); }
void Canvas::mouseDoubleClickEvent(QMouseEvent *e) { press(e, true); }

void Canvas::press(QMouseEvent *e, bool twice)
{
    if (!doc || e->button() != Qt::LeftButton) return;
    finishEditing();
    setFocus();
    m_textPage = -1;
    m_hover.reset();
    const Spot s = locate(e->position());
    if (s.page < 0) { m_pageImage.reset(); doc->clearSelection(); viewport()->update(); return; }
    m_drag = Drag{s.page, s.point, None, 0, 0, {}, doc->state, false};
    switch (doc->tool) {
    case Tool::Select: pressSelect(s, twice); break;
    case Tool::EditText:
        m_drag.reset();
        if (const auto t = textBoxAt(s.point, s.page)) editElement(*t, s.page, false);
        else if (const auto r = runAt(s.point, s.page)) editRun(*r, s.page, e->position());
        break;
    case Tool::AddText: {
        m_drag.reset();
        if (const auto t = textBoxAt(s.point, s.page)) { editElement(*t, s.page, false); break; }
        const TextBox box{{}, doc->textStyle, true, {}};
        Element el(box, QRectF(QPointF(), QSizeF(4, box.lineHeight())), doc->state.file.rotation(s.page));
        el.center = QPointF();
        el.center = s.point - el.toPage().map(QPointF(-2, 0));
        editElement(el, s.page, true);
        break;
    }
    case Tool::Draw: m_ink = {s.point}; break;
    default: break;
    }
    viewport()->update();
}

void Canvas::pressSelect(const Spot &s, bool twice)
{
    // Handles of the current selection win over anything below them.
    if (doc->selectedPage == s.page) if (const auto e = doc->selectedElement(); e && pickHandle(*e, s.view, s.page, true, *m_drag)) { m_drag->element = e; return; }
    if (m_pageImage && m_pageImage->first == s.page && pickHandle(frameOf(m_pageImage->second), s.view, s.page, false, *m_drag)) return;
    const auto l = doc->elements(s.page);
    for (auto it = l.rbegin(); it != l.rend(); ++it) {
        if (!it->hit(s.point, 4 / m_zoom)) continue;
        m_pageImage.reset();
        doc->select(s.page, it->id);
        if (twice && it->as<TextBox>()) { m_drag.reset(); editElement(*it, s.page, false); return; }
        m_drag->handle = Move;
        m_drag->element = *it;
        return;
    }
    doc->clearSelection();
    for (const pdf::FormField &f : doc->state.file.fields(s.page))
        if (!f.readOnly && f.kind != pdf::FormField::Other && f.rect.contains(s.point)) { m_drag.reset(); m_pageImage.reset(); editField(f, s.page); return; }
    const auto r = runAt(s.point, s.page);
    if (twice && r) { m_drag.reset(); m_pageImage.reset(); editRun(*r, s.page, toWidget(s.page, s.point)); return; }
    if (!r) if (const auto i = imageAt(s.point, s.page)) { m_pageImage = {s.page, *i}; m_drag->handle = Move; return; }
    m_pageImage.reset();
}

void Canvas::mouseMoveEvent(QMouseEvent *e)
{
    if (!doc) return;
    if (!m_drag) {
        const auto old = m_hover;
        m_hover.reset();
        Qt::CursorShape c = Qt::ArrowCursor;
        const Spot s = locate(e->position());
        if (s.page >= 0 && !m_editor) {
            if (doc->tool == Tool::EditText) {
                if (textBoxAt(s.point, s.page)) c = Qt::IBeamCursor;
                else if (const auto r = runAt(s.point, s.page)) { m_hover = {s.page, r->rect}; c = Qt::IBeamCursor; }
            } else if (doc->tool == Tool::AddText) c = Qt::IBeamCursor;
            else if (doc->tool == Tool::Select) {
                Drag d{};
                const auto sel = doc->selectedPage == s.page ? doc->selectedElement() : std::nullopt;
                const auto l = doc->elements(s.page);
                if (sel && pickHandle(*sel, s.view, s.page, true, d)) c = d.handle == Rotate ? Qt::PointingHandCursor : Qt::SizeAllCursor;
                else if (std::any_of(l.begin(), l.end(), [&](const Element &x) { return x.hit(s.point, 4 / m_zoom); })) c = Qt::OpenHandCursor;
                else if (runAt(s.point, s.page)) c = Qt::IBeamCursor;
                else if (const auto i = imageAt(s.point, s.page)) { m_hover = {s.page, i->rect()}; c = Qt::OpenHandCursor; }
            } else c = Qt::CrossCursor;
        }
        viewport()->setCursor(c);
        if (old != m_hover) viewport()->update();
        return;
    }
    Drag &d = *m_drag;
    const QPointF p = onPage(e->position(), d.page).point;
    const bool shift = e->modifiers() & Qt::ShiftModifier;
    if (!d.moved && std::hypot(p.x() - d.start.x(), p.y() - d.start.y()) * m_zoom < 3) return;
    d.moved = true;
    switch (doc->tool) {
    case Tool::Select:
        if (!d.element && d.handle != None && m_pageImage) {
            // The first move takes the image out of the page and makes it an object.
            const Drag keep = d;
            const auto i = *m_pageImage;
            doc->lift(i.second, i.first);
            m_drag = keep;
            m_drag->before = doc->state;
            m_drag->element = doc->selectedElement();
        }
        if (m_drag->element) doc->update(m_drag->page, transformed(*m_drag->element, *m_drag, p, shift));
        else if (m_drag->handle == None) {
            // Select text for copying, line by line from top to bottom.
            m_textPage = d.page;
            m_textRects.clear();
            QStringList lines;
            QPointF a = d.start, b = p;
            if (b.y() > a.y()) std::swap(a, b);
            QList<pdf::TextRun> runs = doc->content(d.page).runs;
            std::stable_sort(runs.begin(), runs.end(), [](const auto &x, const auto &y) { return std::abs(x.baseline.y() - y.baseline.y()) > 2 ? x.baseline.y() > y.baseline.y() : x.baseline.x() < y.baseline.x(); });
            for (const pdf::TextRun &r : runs) {
                if (r.rect.top() > a.y() || r.rect.bottom() < b.y()) continue;
                const bool first = r.rect.bottom() >= a.y(), last = r.rect.top() <= b.y();
                double from = first ? a.x() : -1e9, to = last ? b.x() : 1e9;
                if (first && last && from > to) std::swap(from, to);
                QString t;
                QRectF box;
                for (int i = 0; i < r.glyphs.size(); ++i) {
                    const double x = r.glyphs[i].center().x();
                    if (x < from || x > to) continue;
                    t += r.pieces[i];
                    box = box.isNull() ? r.glyphs[i].bounds() : box.united(r.glyphs[i].bounds());
                }
                if (!t.isEmpty()) { lines.append(t.trimmed()); m_textRects.append(box); }
            }
            m_selectedText = lines.join('\n');
        }
        break;
    case Tool::Draw: m_ink.append(p); break;
    case Tool::EditText: case Tool::AddText: break;
    default: m_draft = {d.page, draftShape(d.page, d.start, p, shift)};
    }
    viewport()->update();
}

Element Canvas::transformed(const Element &e, const Drag &d, QPointF to, bool shift) const
{
    Element r = e;
    if (d.handle == Move) { r.center += to - d.start; return r; }
    if (d.handle == Rotate) {
        const double raw = std::atan2(to.y() - e.center.y(), to.x() - e.center.x()) * 180 / std::numbers::pi - 90, quarter = std::round(raw / 90) * 90;
        r.angle = shift ? std::round(raw / 15) * 15 : std::abs(raw - quarter) < 2.5 ? quarter : raw;
        return r;
    }
    const QPointF q = e.toPage().inverted().map(to);
    const double w0 = e.size.width(), h0 = e.size.height();
    double w = d.hx ? std::max(6.0, d.hx * q.x() + w0 / 2) : w0, h = d.hy ? std::max(6.0, d.hy * q.y() + h0 / 2) : h0;
    double dy = d.hy * (h - h0) / 2;
    if (TextBox *t = r.as<TextBox>()) {
        if (!d.hy) { t->autoWidth = false; h = t->fit(w).height(); dy = (h - h0) / 2; }
        else {
            const double s = std::max(w / w0, h / h0);
            t->style.size = std::clamp(t->style.size * s, 2.0, 400.0);
            const QSizeF f = t->fit(w0 * s);
            w = f.width(); h = f.height();
            dy = d.hy * (h - h0) / 2;
        }
    } else if (d.hx && d.hy && (shift != (e.as<AssetPtr>() || e.as<Ink>()))) {
        const double s = std::max(w / w0, h / h0);
        w = w0 * s; h = h0 * s;
        dy = d.hy * (h - h0) / 2;
    }
    r.center = e.toPage().map(QPointF(d.hx * (w - w0) / 2, dy));
    r.size = {w, h};
    return r;
}

Element Canvas::draftShape(int page, QPointF a, QPointF b, bool shift) const
{
    const Tool tool = doc->tool;
    const bool line = tool == Tool::Line || tool == Tool::Arrow;
    const double dx = b.x() - a.x(), dy = b.y() - a.y();
    if (shift && line) {
        const double s = std::numbers::pi / 4, an = std::round(std::atan2(dy, dx) / s) * s, l = std::hypot(dx, dy);
        b = a + QPointF(std::cos(an) * l, std::sin(an) * l);
    } else if (shift) { const double m = std::max(std::abs(dx), std::abs(dy)); b = a + QPointF(dx < 0 ? -m : m, dy < 0 ? -m : m); }
    const QRectF r(QPointF(std::min(a.x(), b.x()), std::min(a.y(), b.y())), QSizeF(std::max(1.0, std::abs(b.x() - a.x())), std::max(1.0, std::abs(b.y() - a.y()))));
    if (tool == Tool::Highlight) {
        // Snap to the lines of text touched; on scans use the rectangle itself.
        QList<QRectF> hits;
        QRectF all;
        for (const pdf::TextRun &t : doc->content(page).runs) {
            if (t.angle != 0 || !t.rect.intersects(r)) continue;
            const double x0 = std::max(t.rect.left(), r.left()), x1 = std::min(t.rect.right(), r.right());
            hits.append(QRectF(x0, t.rect.top(), x1 - x0, t.rect.height()));
            all = all.isNull() ? hits.last() : all.united(hits.last());
        }
        if (hits.isEmpty()) return Element(Highlight{{QRectF(0, 0, 1, 1)}, doc->marker}, r);
        for (QRectF &h : hits) h = QRectF((h.left() - all.left()) / all.width(), (all.bottom() - h.bottom()) / all.height(), h.width() / all.width(), h.height() / all.height());
        return Element(Highlight{hits, doc->marker}, all);
    }
    Figure s{Figure::Rectangle, doc->stroke, doc->fill, doc->lineWidth};
    if (tool == Tool::Whiteout || tool == Tool::Redact) s = {Figure::Rectangle, QColor(), tool == Tool::Redact ? Qt::black : Qt::white, 0};
    else if (tool == Tool::Ellipse) s.kind = Figure::Ellipse;
    else if (line) {
        s.kind = tool == Tool::Line ? Figure::Line : Figure::Arrow;
        s.fill = QColor();
        s.from = QPointF(a.x() <= b.x() ? 0 : 1, a.y() <= b.y() ? 1 : 0);
        s.to = QPointF(1, 1) - s.from;
    }
    return Element(s, r);
}

void Canvas::mouseReleaseEvent(QMouseEvent *e)
{
    if (!doc || !m_drag || e->button() != Qt::LeftButton) return;
    const Drag d = *m_drag;
    const auto draft = m_draft;
    const auto ink = m_ink;
    m_drag.reset();
    m_draft.reset();
    m_ink.clear();
    viewport()->update();
    if (doc->tool == Tool::Draw) {
        QRectF r(ink.first(), QSizeF());
        for (QPointF q : ink) r = QRectF(QPointF(std::min(r.left(), q.x()), std::min(r.top(), q.y())), QPointF(std::max(r.right(), q.x()), std::max(r.bottom(), q.y())));
        r.setSize(r.size().expandedTo({1, 1}));
        QList<QPointF> unit;
        for (QPointF q : ink) unit.append(QPointF((q.x() - r.left()) / r.width(), (r.bottom() - q.y()) / r.height()));
        if (unit.size() == 1) unit.append(unit.first());
        doc->add(Element(Ink{unit, doc->stroke, doc->lineWidth}, r), d.page, tr("Dibujar"), false);
        return;
    }
    if (draft) {
        const Tool t = doc->tool;
        if (t == Tool::Redact) { doc->redact(QRectF(draft->second.center - QPointF(draft->second.size.width() / 2, draft->second.size.height() / 2), draft->second.size), d.page); return; }
        const bool shape = t != Tool::Highlight && t != Tool::Whiteout;
        if (shape) doc->setTool(Tool::Select);
        doc->add(draft->second, d.page, t == Tool::Highlight ? tr("Resaltar") : t == Tool::Whiteout ? tr("Corrector") : tr("Añadir forma"), shape);
        return;
    }
    if (d.moved && d.element) doc->commit(d.handle == Move ? tr("Mover") : d.handle == Rotate ? tr("Girar") : tr("Cambiar tamaño"), d.before);
}

void Canvas::wheelEvent(QWheelEvent *e)
{
    if (e->modifiers() & Qt::ControlModifier) setZoom(m_zoom * std::pow(1.0015, e->angleDelta().y()), e->position());
    else QAbstractScrollArea::wheelEvent(e);
}

bool Canvas::viewportEvent(QEvent *e)
{
    if (e->type() == QEvent::NativeGesture) {
        auto g = static_cast<QNativeGestureEvent *>(e);
        if (g->gestureType() == Qt::ZoomNativeGesture) { setZoom(m_zoom * (1 + g->value()), g->position()); return true; }
    }
    if (e->type() == QEvent::Leave && m_hover) { m_hover.reset(); viewport()->update(); }
    return QAbstractScrollArea::viewportEvent(e);
}

// MARK: Keyboard, clipboard, drops

void Canvas::removeSelection()
{
    if (m_pageImage) { const auto i = *m_pageImage; m_pageImage.reset(); doc->removeImage(i.second, i.first); }
    else doc->removeSelected();
}

void Canvas::keyPressEvent(QKeyEvent *e)
{
    if (!doc) return;
    const double step = e->modifiers() & Qt::ShiftModifier ? 10 : 1;
    QPointF d;
    switch (e->key()) {
    case Qt::Key_Delete: case Qt::Key_Backspace: removeSelection(); return;
    case Qt::Key_Escape: m_pageImage.reset(); m_textPage = -1; doc->clearSelection(); doc->setTool(Tool::Select); viewport()->update(); return;
    case Qt::Key_Left: d = {-step, 0}; break;
    case Qt::Key_Right: d = {step, 0}; break;
    case Qt::Key_Up: d = {0, step}; break;
    case Qt::Key_Down: d = {0, -step}; break;
    default: break;
    }
    if (!d.isNull() && doc->selectedElement()) {
        d = QTransform().rotate(doc->state.file.rotation(doc->selectedPage)).map(d);
        doc->modify(tr("Mover"), [&](Element &x) { x.center += d; }, "nudge");
        return;
    }
    QAbstractScrollArea::keyPressEvent(e);
}

void Canvas::copy()
{
    s_clipboard.reset();
    if (const auto e = doc->selectedElement()) {
        auto m = new QMimeData;
        if (auto t = e->as<TextBox>()) m->setText(t->text);
        if (auto a = e->as<AssetPtr>()) m->setImageData((*a)->image);
        m->setData("application/x-editorpdf-element", e->id.toByteArray());
        s_clipboard = e;
        QApplication::clipboard()->setMimeData(m);
    } else if (m_textPage >= 0 && !m_selectedText.isEmpty()) QApplication::clipboard()->setText(m_selectedText);
}

void Canvas::paste()
{
    const QMimeData *m = QApplication::clipboard()->mimeData();
    const int page = doc->currentPage;
    if (!m) return;
    if (s_clipboard && m->data("application/x-editorpdf-element") == s_clipboard->id.toByteArray()) {
        Element e = *s_clipboard;
        e.id = QUuid::createUuid();
        e.center += QPointF(14, -14);
        if (!doc->state.file.cropBox(page).adjusted(20, 20, -20, -20).contains(e.center)) e.center = visibleCenter(page);
        doc->setTool(Tool::Select);
        doc->add(e, page, tr("Pegar"));
    } else if (m->hasUrls()) {
        for (const QUrl &u : m->urls()) { QFile f(u.toLocalFile()); if (f.open(QIODevice::ReadOnly)) placeImage(ImageAsset::fromData(f.readAll())); }
    } else if (m->hasImage()) placeImage(ImageAsset::fromImage(qvariant_cast<QImage>(m->imageData())), 0, -1, {}, tr("Pegar imagen"));
    else if (!m->text().isEmpty()) {
        TextBox box{m->text().replace("\r\n", "\n"), doc->textStyle, true, {}};
        const double w = doc->state.file.cropBox(page).width();
        if (box.fit(0).width() > w * 0.8) box.autoWidth = false;
        const QSizeF s = box.fit(w * 0.7);
        doc->setTool(Tool::Select);
        doc->add(Element(box, QRectF(visibleCenter(page) - QPointF(s.width() / 2, s.height() / 2), s), doc->state.file.rotation(page)), page, tr("Pegar texto"));
    }
}

void Canvas::placeImage(const AssetPtr &a, double maxWidth, int page, std::optional<QPointF> at, const QString &name)
{
    if (!a) { emit failed(tr("No se pudo abrir esa imagen.")); return; }
    finishEditing();
    if (page < 0) page = doc->currentPage;
    const QRectF box = doc->state.file.cropBox(page);
    // Pixels are shown at 72 dpi at most, and never larger than half the page.
    const double limit = maxWidth > 0 ? maxWidth : std::min(box.width(), box.height()) * 0.5;
    const double s = std::min({limit / a->size.width(), box.height() * 0.6 / a->size.height(), maxWidth > 0 ? 1e9 : 1.0});
    const QSizeF size = a->size * s;
    const QPointF c = at.value_or(visibleCenter(page));
    doc->setTool(Tool::Select);
    doc->add(Element(a, QRectF(c - QPointF(size.width() / 2, size.height() / 2), size), doc->state.file.rotation(page)), page, name.isEmpty() ? tr("Añadir imagen") : name);
    setFocus();
}

void Canvas::dragEnterEvent(QDragEnterEvent *e) { if (doc && (e->mimeData()->hasUrls() || e->mimeData()->hasImage())) e->acceptProposedAction(); }
void Canvas::dragMoveEvent(QDragMoveEvent *e) { e->acceptProposedAction(); }
void Canvas::dropEvent(QDropEvent *e)
{
    const Spot s = locate(e->position());
    const int page = s.page < 0 ? doc->currentPage : s.page;
    const std::optional<QPointF> at = s.page < 0 ? std::nullopt : std::optional(s.point);
    QStringList pdfs;
    if (e->mimeData()->hasUrls()) {
        for (const QUrl &u : e->mimeData()->urls()) {
            if (u.toLocalFile().endsWith(".pdf", Qt::CaseInsensitive)) { pdfs.append(u.toLocalFile()); continue; }
            QFile f(u.toLocalFile());
            if (f.open(QIODevice::ReadOnly)) placeImage(ImageAsset::fromData(f.readAll()), 0, page, at);
        }
    } else if (e->mimeData()->hasImage()) placeImage(ImageAsset::fromImage(qvariant_cast<QImage>(e->mimeData()->imageData())), 0, page, at);
    if (!pdfs.isEmpty()) emit filesDropped(pdfs, page + 1);
    e->acceptProposedAction();
}

void Canvas::contextMenuEvent(QContextMenuEvent *e)
{
    if (!doc) return;
    finishEditing();
    if (const Spot s = locate(e->pos()); s.page >= 0) {
        const auto l = doc->elements(s.page);
        const auto it = std::find_if(l.rbegin(), l.rend(), [&](const Element &x) { return x.hit(s.point, 4); });
        if (it != l.rend()) { m_pageImage.reset(); doc->select(s.page, it->id); }
        else if (const auto i = imageAt(s.point, s.page); i && !runAt(s.point, s.page)) { doc->clearSelection(); m_pageImage = {s.page, *i}; }
        viewport()->update();
    }
    QMenu m;
    const auto sel = doc->selectedElement();
    if (sel || m_textPage >= 0) m.addAction(tr("Copiar"), this, &Canvas::copy);
    m.addAction(tr("Pegar"), this, &Canvas::paste);
    if (sel) {
        m.addAction(tr("Duplicar"), doc, &Document::duplicateSelected);
        m.addSeparator();
        m.addAction(tr("Traer al frente"), this, [this] { doc->arrange(true); });
        m.addAction(tr("Enviar atrás"), this, [this] { doc->arrange(false); });
    }
    if (sel || m_pageImage) { m.addSeparator(); m.addAction(tr("Eliminar"), this, &Canvas::removeSelection); }
    m.exec(e->globalPos());
}

// MARK: Text editing

void Canvas::editRun(const pdf::TextRun &r, int page, QPointF at)
{
    const TextStyle s = Document::styleOf(r);
    doc->clearSelection();
    doc->textStyle = s;
    doc->session = TextSession{page, r, {}, s, false};
    openEditor(r.text, paperColor(page, r.rect));
    m_editor->setTextCursor(m_editor->cursorForPosition(m_editor->viewport()->mapFrom(viewport(), at.toPoint())));
}

void Canvas::editElement(const Element &e, int page, bool isNew)
{
    const TextBox *t = e.as<TextBox>();
    doc->clearSelection();
    doc->textStyle = t->style;
    doc->session = TextSession{page, {}, e, t->style, isNew};
    openEditor(t->text, t->background);
    if (!isNew) m_editor->selectAll();
}

void Canvas::openEditor(const QString &text, const QColor &background)
{
    m_editor = new InlineEditor(viewport());
    m_editor->setAcceptRichText(false);
    m_editor->setFrameShape(QFrame::NoFrame);
    m_editor->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_editor->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_editor->setLineWrapMode(QTextEdit::NoWrap);
    m_editor->document()->setDocumentMargin(0);
    m_editor->setAccessibleName(tr("Editor de texto"));
    m_editor->singleLine = doc->session && doc->session->run;
    m_editor->setPlainText(text);
    const QColor accent = palette().color(QPalette::Highlight);
    m_editor->setStyleSheet(QString("QTextEdit{background:%1;outline:none;border:1px solid %2;padding:0;margin:0}").arg(background.isValid() ? background.name() : "transparent", accent.name()));
    connect(m_editor, &InlineEditor::accepted, this, [this] { finishEditing(); setFocus(); });
    connect(m_editor, &InlineEditor::cancelled, this, [this] { cancelEditing(); setFocus(); });
    connect(m_editor, &QTextEdit::textChanged, this, &Canvas::placeEditor);
    styleEditor();
    m_editor->show();
    m_editor->setFocus();
    emit doc->interfaceChanged();
}

void Canvas::styleEditor()
{
    if (!m_editor || m_field || !doc->session) return;
    const TextStyle &s = doc->textStyle;
    QFont f = s.font();
    f.setPixelSize(std::max(1, qRound(s.size * m_zoom)));
    QSignalBlocker block(m_editor);
    QTextCursor c(m_editor->document());
    c.select(QTextCursor::Document);
    QTextCharFormat cf;
    cf.setFont(f);
    cf.setForeground(s.color);
    c.mergeCharFormat(cf);
    QTextBlockFormat bf;
    bf.setAlignment(s.align);
    c.mergeBlockFormat(bf);
    m_editor->setFont(f);
    m_editor->setCurrentCharFormat(cf);
    QPalette p = m_editor->palette();
    p.setColor(QPalette::Text, s.color);
    m_editor->setPalette(p);
    placeEditor();
}

void Canvas::placeEditor()
{
    if (!m_editor || m_field || !doc->session) return;
    const TextSession &s = *doc->session;
    const QFontMetricsF fm(m_editor->font());
    const QTransform t = geometry(s.page).toView() * QTransform::fromTranslate(m_frames[s.page].x() - offset().x(), m_frames[s.page].y() - offset().y());
    double w = 0;
    QPointF origin;
    if (s.element && !s.element->as<TextBox>()->autoWidth) {
        w = s.element->size.width() * m_zoom;
        m_editor->setLineWrapMode(QTextEdit::WidgetWidth);
    } else for (QTextBlock b = m_editor->document()->begin(); b.isValid(); b = b.next()) w = std::max(w, std::ceil(fm.horizontalAdvance(b.text())) + 3);
    if (s.run) {
        origin = t.map(s.run->baseline) - QPointF(0, fm.ascent());
        w = std::max(w, t.mapRect(s.run->rect).width() + 3);
    } else {
        const Element &e = *s.element;
        origin = t.map(e.toPage().map(QPointF(-e.size.width() / 2, -e.size.height() / 2)));
        const double grow = w - e.size.width() * m_zoom;
        if (doc->textStyle.align & Qt::AlignHCenter) origin.rx() -= grow / 2;
        if (doc->textStyle.align & Qt::AlignRight) origin.rx() -= grow;
    }
    const int bw = std::max(8, int(w)) + 2;
    m_editor->resize(bw, m_editor->height());
    const int h = int(std::ceil(std::max(m_editor->document()->size().height(), fm.height()))) + 2;
    m_editor->setGeometry(qRound(origin.x()) - 1, qRound(origin.y()) - 1, bw, h);
}

void Canvas::cancelEditing()
{
    if (!m_editor) return;
    m_editor->hide();
    m_editor->deleteLater();
    m_editor = nullptr;
    m_field.reset();
    doc->session.reset();
    emit doc->interfaceChanged();
}

void Canvas::finishEditing()
{
    if (!m_editor) return;
    const QString text = m_editor->toPlainText();
    if (m_field) {
        const auto f = *m_field;
        cancelEditing();
        if (text != f.second.value) doc->setField(f.second, text);
        return;
    }
    const TextSession s = *doc->session;
    const TextStyle style = doc->textStyle;
    cancelEditing();
    if (s.run) {
        const bool restyled = !(style == s.original);
        if (!restyled && text == s.run->text) return;
        const QColor paper = paperColor(s.page, s.run->rect);
        doc->perform(tr("Editar texto"), true, [&](State &st) { Document::replace(st, s.page, *s.run, text, style, restyled, paper); });
        return;
    }
    Element e = *s.element;
    TextBox &t = *e.as<TextBox>();
    if (text.trimmed().isEmpty()) {
        if (!s.isNew) { doc->select(s.page, e.id); doc->removeSelected(); }
        return;
    }
    if (!s.isNew && t.text == text && t.style == style) return;
    t.text = text;
    t.style = style;
    e.refit();
    if (s.isNew) doc->add(e, s.page, tr("Añadir texto"), false);
    else { doc->select(s.page, e.id); doc->modify(tr("Editar texto"), [&](Element &x) { x = e; }); }
}

void Canvas::editField(const pdf::FormField &f, int page)
{
    if (f.kind == pdf::FormField::Check || f.kind == pdf::FormField::Radio) { doc->setField(f, {}); return; }
    const QRect r(toWidget(page, f.rect.bottomLeft()), toWidget(page, f.rect.topRight()));
    if (f.kind == pdf::FormField::Choice) {
        QMenu m;
        for (const QString &c : f.choices) { QAction *a = m.addAction(c); a->setCheckable(true); a->setChecked(c == f.value); }
        if (const QAction *a = m.exec(viewport()->mapToGlobal(r.normalized().bottomLeft()))) doc->setField(f, a->text());
        return;
    }
    m_field = {page, f};
    openEditor(f.value, QColor(235, 244, 255));
    m_editor->singleLine = !f.multiline;
    if (f.multiline) m_editor->setLineWrapMode(QTextEdit::WidgetWidth);
    QFont font;
    font.setPixelSize(std::max(6, int(f.multiline ? 12 * m_zoom : std::min(r.normalized().height() * 0.65, 14 * m_zoom))));
    m_editor->setFont(font);
    QPalette p = m_editor->palette();
    p.setColor(QPalette::Text, Qt::black);
    m_editor->setPalette(p);
    m_editor->setGeometry(r.normalized());
}
