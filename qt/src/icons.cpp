#include "icons.h"
#include <QHash>
#include <QPainter>
#include <QPainterPath>

/// Paths on a 24 x 24 grid: M/L/C/Z as in SVG, E cx cy rx ry (ellipse), R x y w h r (round rectangle), F (fill what follows).
static const QHash<QString, QString> &shapes()
{
    static const QHash<QString, QString> t{
        {"pages", "R 3 4 18 16 2 M 9 4 L 9 20 M 5.5 8 L 6.8 8 M 5.5 11 L 6.8 11"},
        {"select", "M 6 3.5 L 6 18.5 L 10 14.8 L 12.6 20.5 L 15 19.4 L 12.4 13.8 L 17.5 13.3 Z"},
        {"editText", "M 4 18 L 8.5 6 L 13 18 M 5.6 14 L 11.4 14 M 18 4 L 18 20 M 16 4 L 20 4 M 16 20 L 20 20"},
        {"addText", "M 5 7.5 L 5 5 L 19 5 L 19 7.5 M 12 5 L 12 19 M 9.5 19 L 14.5 19"},
        {"image", "R 3 5 18 14 2 E 8.5 10 1.7 1.7 M 4 18 L 10 13 L 13 15.5 L 16.5 11.5 L 21 16"},
        {"sign", "M 3 16 C 6 15 11 6 8.5 4.5 C 6 3.5 6.5 15 8 16.5 C 9.5 17.5 10.5 12 12 12 C 13.5 12 12 16.5 14 16.5 C 16 16.5 16 13 17.5 13 C 19 13 18.5 16 21 15.5 M 3 20.5 L 21 20.5"},
        {"highlight", "M 9 14 L 16 4 L 20.5 7.2 L 13.5 17 L 9.5 17.5 Z M 9 14 L 7.5 18.5 M 4 21 L 14 21"},
        {"draw", "M 4 20 L 5.2 15.5 L 16 4.7 L 19.3 8 L 8.5 18.8 Z M 13.5 7.2 L 16.8 10.5"},
        {"shapes", "R 3 3.5 12 12 1.5 E 15 15 6 6"},
        {"rectangle", "R 3 5 18 14 1"}, {"ellipse", "E 12 12 9 7"}, {"line", "M 4 20 L 20 4"}, {"arrow", "M 4 20 L 20 4 M 12 4 L 20 4 L 20 12"},
        {"whiteout", "M 8.5 19.5 L 3.5 14.5 L 13.5 4.5 L 20 11 L 11.5 19.5 Z M 8.5 9.5 L 15 16 M 8.5 19.5 L 20 19.5"},
        {"redact", "F R 3 7 18 10 1"},
        {"find", "E 10.5 10.5 6.5 6.5 M 15.5 15.5 L 21 21"},
        {"bold", "M 7 4.5 L 7 19.5 L 13.5 19.5 C 19 19.5 19 11.8 13.5 11.8 L 7 11.8 M 7 4.5 L 12.5 4.5 C 17.3 4.5 17.3 11.8 12.5 11.8 M 8 4.5 L 8 19.5"},
        {"italic", "M 14.5 4.5 L 9.5 19.5 M 11 4.5 L 18 4.5 M 6 19.5 L 13 19.5"},
        {"left", "M 4 6 L 20 6 M 4 10 L 14 10 M 4 14 L 20 14 M 4 18 L 12 18"},
        {"center", "M 4 6 L 20 6 M 7 10 L 17 10 M 4 14 L 20 14 M 8 18 L 16 18"},
        {"right", "M 4 6 L 20 6 M 10 10 L 20 10 M 4 14 L 20 14 M 12 18 L 20 18"},
        {"front", "F R 8 8 13 13 1.5 M 3 13 L 3 3 L 13 3"}, {"back", "R 8 8 13 13 1.5 F R 3 3 10 10 1.5"},
        {"duplicate", "R 8 8 13 13 2 M 4.5 16 L 3 16 L 3 3 L 16 3 L 16 4.5 M 14.5 11.5 L 14.5 17.5 M 11.5 14.5 L 17.5 14.5"},
        {"trash", "M 4 6.5 L 20 6.5 M 9 6.5 L 9 4 L 15 4 L 15 6.5 M 6 6.5 L 7 20.5 L 17 20.5 L 18 6.5 M 10 10 L 10.3 17 M 14 10 L 13.7 17"},
        {"wand", "M 4 20 L 14 10 M 17 3 L 17 8 M 14.5 5.5 L 19.5 5.5 M 20 11 L 20 14 M 18.5 12.5 L 21.5 12.5 M 9 4 L 9 7 M 7.5 5.5 L 10.5 5.5"},
        {"plus", "M 12 5 L 12 19 M 5 12 L 19 12"}, {"minus", "M 5 12 L 19 12"},
        {"up", "M 5 15 L 12 8 L 19 15"}, {"down", "M 5 9 L 12 16 L 19 9"},
        {"rotate", "M 19.5 12 C 19.5 22 4.5 22 4.5 12 C 4.5 3 15 2 18.5 8 M 19 3.5 L 19 8.5 L 14 8.5"},
        {"extract", "M 8 10 L 5 10 L 5 21 L 19 21 L 19 10 L 16 10 M 12 15 L 12 3 M 8 7 L 12 3 L 16 7"},
        {"lock", "R 5 10.5 14 10 2 M 8 10.5 L 8 7.5 C 8 2.5 16 2.5 16 7.5 L 16 10.5"}};
    return t;
}

static void paintShape(QPainter &p, const QString &code, const QColor &color)
{
    QPainterPath stroke, fill;
    bool filled = false;
    const QStringList t = code.split(' ', Qt::SkipEmptyParts);
    for (int i = 0; i < t.size();) {
        const QChar c = t[i++][0];
        auto n = [&] { return i < t.size() ? t[i++].toDouble() : 0; };
        auto point = [&] { const double x = n(), y = n(); return QPointF(x, y); };
        QPainterPath &path = filled ? fill : stroke;
        if (c == 'F') { filled = true; continue; }
        if (c == 'M') { filled = false; stroke.moveTo(point()); }
        else if (c == 'L') path.lineTo(point());
        else if (c == 'C') { const QPointF a = point(), b = point(), d = point(); path.cubicTo(a, b, d); }
        else if (c == 'Z') path.closeSubpath();
        else if (c == 'E') { const QPointF m = point(), r = point(); path.addEllipse(m, r.x(), r.y()); }
        else if (c == 'R') { const QPointF o = point(), s = point(); const double r = n(); path.addRoundedRect(QRectF(o, QSizeF(s.x(), s.y())), r, r); }
    }
    p.setRenderHint(QPainter::Antialiasing);
    p.fillPath(fill, color);
    p.strokePath(stroke, QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
}

QIcon lineIcon(const QString &name, const QColor &color)
{
    QIcon icon;
    for (int size : {16, 20, 24, 32, 40, 48, 72}) {
        for (QIcon::Mode mode : {QIcon::Normal, QIcon::Disabled}) {
            QPixmap m(size, size);
            m.fill(Qt::transparent);
            QPainter p(&m);
            p.scale(size / 24.0, size / 24.0);
            QColor c = color;
            if (mode == QIcon::Disabled) c.setAlphaF(0.35f);
            paintShape(p, shapes().value(name), c);
            p.end();
            icon.addPixmap(m, mode);
        }
    }
    return icon;
}

QIcon appIcon()
{
    QIcon icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
        QPixmap m(size, size);
        m.fill(Qt::transparent);
        QPainter p(&m);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(size / 256.0, size / 256.0);
        QLinearGradient g(0, 0, 0, 256);
        g.setColorAt(0, QColor(70, 130, 245));
        g.setColorAt(1, QColor(35, 80, 200));
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawRoundedRect(QRectF(8, 8, 240, 240), 52, 52);
        p.setBrush(Qt::white);
        p.drawRoundedRect(QRectF(66, 44, 124, 168), 10, 10);
        p.setBrush(QColor(195, 205, 222));
        for (int y : {72, 96, 120}) p.drawRoundedRect(QRectF(86, y, y == 120 ? 52 : 84, 10), 5, 5);
        QPainterPath s;
        s.moveTo(84, 182);
        s.cubicTo(110, 120, 118, 150, 106, 178);
        s.cubicTo(124, 150, 132, 160, 130, 178);
        s.cubicTo(144, 166, 156, 170, 172, 172);
        p.strokePath(s, QPen(QColor(25, 60, 170), 9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.end();
        icon.addPixmap(m);
    }
    return icon;
}
