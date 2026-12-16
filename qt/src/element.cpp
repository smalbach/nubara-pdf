#include "element.h"
#include "render.h"
#include <QBuffer>
#include <QFontMetricsF>
#include <QImageReader>
#include <QPainterPath>
#include <QTextLayout>
#include <cmath>

AssetPtr ImageAsset::fromImage(const QImage &image)
{
    if (image.isNull()) return nullptr;
    auto a = std::make_shared<ImageAsset>();
    a->image = image;
    a->image.setDevicePixelRatio(1);
    a->size = image.size();
    return a;
}

AssetPtr ImageAsset::fromData(const QByteArray &data)
{
    if (data.startsWith("%PDF-")) {
        QBuffer b;
        b.setData(data);
        b.open(QIODevice::ReadOnly);
        QPdfDocument d;
        d.load(&b);
        if (d.pageCount() < 1) return nullptr;
        auto a = std::make_shared<ImageAsset>();
        a->pdf = data;
        a->size = d.pagePointSize(0);
        const double s = std::min(4.0, 2400 / std::max(a->size.width(), a->size.height()));
        a->image = d.render(0, (a->size * s).toSize().expandedTo({1, 1}));
        return a;
    }
    QBuffer b;
    b.setData(data);
    b.open(QIODevice::ReadOnly);
    QImageReader r(&b);
    r.setAutoTransform(true);   // Phone photos store their rotation apart.
    QImageReader::setAllocationLimit(1024);
    auto a = fromImage(r.read());
    if (a) a->photo = r.format() == "jpeg" || r.format() == "heic" || r.format() == "webp";
    return a;
}

AssetPtr removeBackground(const QImage &source)
{
    if (source.isNull()) return nullptr;
    QImage img(source.width() > 1600 || source.height() > 1600 ? source.scaled(1600, 1600, Qt::KeepAspectRatio, Qt::SmoothTransformation) : source);
    QImage flat(img.size(), QImage::Format_ARGB32);
    flat.fill(Qt::white);
    { QPainter p(&flat); p.drawImage(0, 0, img); }
    const int w = flat.width(), h = flat.height();
    std::vector<float> lum(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        const QRgb *l = reinterpret_cast<const QRgb *>(flat.constScanLine(y));
        for (int x = 0; x < w; ++x) lum[size_t(y) * w + x] = 0.299f * qRed(l[x]) + 0.587f * qGreen(l[x]) + 0.114f * qBlue(l[x]);
    }
    // Paper brightness per cell, smoothed, then interpolated.
    const int cell = std::max(8, std::max(w, h) / 24), gw = w / cell + 1, gh = h / cell + 1;
    std::vector<float> grid(size_t(gw) * gh, 0);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { float &g = grid[size_t(y / cell) * gw + x / cell]; g = std::max(g, lum[size_t(y) * w + x]); }
    for (int pass = 0; pass < 2; ++pass) {
        const auto old = grid;
        for (int y = 0; y < gh; ++y) for (int x = 0; x < gw; ++x) {
            float s = 0; int n = 0;
            for (int yy = std::max(0, y - 1); yy <= std::min(gh - 1, y + 1); ++yy) for (int xx = std::max(0, x - 1); xx <= std::min(gw - 1, x + 1); ++xx) { s += old[size_t(yy) * gw + xx]; ++n; }
            grid[size_t(y) * gw + x] = s / n;
        }
    }
    std::vector<float> dark(size_t(w) * h);
    int hist[256] = {};
    for (int y = 0; y < h; ++y) {
        const float fy = std::clamp(float(y) / cell - 0.5f, 0.f, float(gh - 1));
        const int y0 = int(fy), y1 = std::min(gh - 1, y0 + 1);
        for (int x = 0; x < w; ++x) {
            const float fx = std::clamp(float(x) / cell - 0.5f, 0.f, float(gw - 1));
            const int x0 = int(fx), x1 = std::min(gw - 1, x0 + 1);
            const float tx = fx - x0, ty = fy - y0;
            const float top = grid[size_t(y0) * gw + x0] * (1 - tx) + grid[size_t(y0) * gw + x1] * tx, bottom = grid[size_t(y1) * gw + x0] * (1 - tx) + grid[size_t(y1) * gw + x1] * tx;
            const float d = std::clamp(1 - lum[size_t(y) * w + x] / std::max(1.f, top * (1 - ty) + bottom * ty), 0.f, 1.f);
            dark[size_t(y) * w + x] = d;
            ++hist[int(d * 255)];
        }
    }
    // The darkest 0.5 % is taken as full ink.
    int count = 0, top = 255;
    while (top > 40 && count < w * h / 200) count += hist[top--];
    const float ink = std::max(top, 40) / 255.f;
    int x0 = w, x1 = -1, y0 = h, y1 = -1;
    for (int y = 0; y < h; ++y) {
        QRgb *l = reinterpret_cast<QRgb *>(flat.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const float t = std::clamp((dark[size_t(y) * w + x] / ink - 0.25f) / 0.4f, 0.f, 1.f), a = t * t * (3 - 2 * t);
            l[x] = qRgba(qRed(l[x]), qGreen(l[x]), qBlue(l[x]), int(a * 255));
            if (a > 0.4f) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
        }
    }
    if (x1 <= x0 || y1 <= y0) return nullptr;
    return ImageAsset::fromImage(flat.copy(QRect(QPoint(x0, y0), QPoint(x1, y1)).adjusted(-4, -4, 4, 4).intersected(flat.rect())));
}

// MARK: Text

QFont TextStyle::font() const
{
    QFont f(family);
    f.setPixelSize(100);
    f.setBold(bold);
    f.setItalic(italic);
    f.setHintingPreference(QFont::PreferNoHinting);
    return f;
}

double TextBox::ascent() const { return QFontMetricsF(style.font()).ascent() * style.size / 100; }
double TextBox::lineHeight() const { const QFontMetricsF m(style.font()); return (m.ascent() + m.descent() + m.leading()) * style.size / 100; }

QList<std::pair<QString, double>> TextBox::lines(double width) const
{
    const QFont f = style.font();
    const QFontMetricsF m(f);
    const double k = style.size / 100;
    QList<std::pair<QString, double>> out;
    for (const QString &paragraph : text.split('\n')) {
        if (autoWidth || paragraph.isEmpty()) { out.append({paragraph, m.horizontalAdvance(paragraph) * k}); continue; }
        QTextLayout layout(paragraph, f);
        QTextOption o;
        o.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(o);
        layout.beginLayout();
        for (QTextLine l = layout.createLine(); l.isValid(); l = layout.createLine()) {
            l.setLineWidth(width / k + 1);
            QString part = paragraph.mid(l.textStart(), l.textLength());
            while (part.endsWith(' ')) part.chop(1);
            out.append({part, m.horizontalAdvance(part) * k});
        }
        layout.endLayout();
    }
    return out;
}

QSizeF TextBox::fit(double width) const
{
    const auto l = lines(width);
    double w = 4;
    for (const auto &x : l) w = std::max(w, x.second);
    return {autoWidth ? w : width, double(l.size()) * lineHeight()};
}

void TextBox::draw(QPainter &p, const QRectF &r) const
{
    if (background.isValid()) p.fillRect(r.adjusted(-1.5, 0, 1.5, 0), background);
    const double k = style.size / 100;
    double y = r.top() + ascent();
    p.setPen(style.color);
    p.setFont(style.font());
    for (const auto &[line, w] : lines(r.width())) {
        const double x = style.align & Qt::AlignHCenter ? r.center().x() - w / 2 : style.align & Qt::AlignRight ? r.right() - w : r.left();
        p.save();
        p.translate(x, y);
        p.scale(k, k);
        p.drawText(QPointF(0, 0), line);
        p.restore();
        y += lineHeight();
    }
}

// MARK: Element

QPainterPath smoothPath(const QList<QPointF> &p)
{
    QPainterPath path;
    if (p.isEmpty()) return path;
    path.moveTo(p.first());
    if (p.size() < 3) { path.lineTo(p.last() == p.first() ? p.last() + QPointF(0.01, 0) : p.last()); return path; }
    for (int i = 1; i + 1 < p.size(); ++i) path.quadTo(p[i], (p[i] + p[i + 1]) / 2);
    path.lineTo(p.last());
    return path;
}

static QPointF unitPoint(const QRectF &r, QPointF u) { return {r.left() + u.x() * r.width(), r.top() + u.y() * r.height()}; }

bool Element::hit(QPointF page, double slop) const
{
    const QPointF q = toPage().inverted().map(page);
    if (!local().adjusted(-slop, -slop, slop, slop).contains(q)) return false;
    const Figure *s = as<Figure>();
    if (!s || !isLine()) return true;
    const QPointF a = unitPoint(local(), s->from), d = unitPoint(local(), s->to) - a;
    const double len2 = QPointF::dotProduct(d, d), t = len2 == 0 ? 0 : std::clamp(QPointF::dotProduct(q - a, d) / len2, 0.0, 1.0);
    const QPointF off = q - a - d * t;
    return std::hypot(off.x(), off.y()) < slop + s->width;
}

void Element::refit()
{
    const TextBox *t = as<TextBox>();
    if (!t) return;
    const QSizeF fresh = t->fit(size.width());
    const double grow = (fresh.width() - size.width()) / 2;
    const double dx = t->style.align & Qt::AlignHCenter ? 0 : t->style.align & Qt::AlignRight ? -grow : grow;
    center = toPage().map(QPointF(dx, (fresh.height() - size.height()) / 2));
    size = fresh;
}

void Element::draw(QPainter &p) const
{
    p.save();
    p.setTransform(toPage(), true);
    p.setOpacity(opacity);
    const QRectF r = local();
    if (auto t = as<TextBox>()) t->draw(p, r);
    else if (auto a = as<AssetPtr>()) {
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setRenderHint(QPainter::LosslessImageRendering, !(*a)->photo);
        p.drawImage(r, (*a)->image);
    } else if (auto h = as<Highlight>()) {
        p.setCompositionMode(QPainter::CompositionMode_Multiply);
        for (const QRectF &u : h->rects) p.fillRect(QRectF(unitPoint(r, u.topLeft()), unitPoint(r, u.bottomRight())), h->color);
    } else if (auto i = as<Ink>()) {
        QList<QPointF> pts;
        for (QPointF u : i->points) pts.append(unitPoint(r, u));
        p.strokePath(smoothPath(pts), QPen(i->color, i->width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    } else if (auto s = as<Figure>()) {
        p.setPen(s->stroke.isValid() && s->width > 0 ? QPen(s->stroke, s->width, Qt::SolidLine, Qt::RoundCap, isLine() ? Qt::RoundJoin : Qt::MiterJoin) : QPen(Qt::NoPen));
        p.setBrush(s->fill.isValid() ? QBrush(s->fill) : QBrush(Qt::NoBrush));
        if (s->kind == Figure::Rectangle) p.drawRect(r);
        else if (s->kind == Figure::Ellipse) p.drawEllipse(r);
        else {
            const QPointF a = unitPoint(r, s->from), tip = unitPoint(r, s->to);
            const double dir = std::atan2(tip.y() - a.y(), tip.x() - a.x()), head = std::max(8.0, s->width * 4);
            auto back = [&](double turn, double len) { return tip - QPointF(std::cos(dir + turn), std::sin(dir + turn)) * len; };
            p.drawLine(a, s->kind == Figure::Arrow ? back(0, head * 0.8) : tip);
            if (s->kind == Figure::Arrow) {
                p.setPen(Qt::NoPen);
                p.setBrush(s->stroke.isValid() ? s->stroke : QColor(Qt::black));
                p.drawPolygon(QPolygonF({tip, back(0.42, head), back(-0.42, head)}));
            }
        }
    }
    p.restore();
}
