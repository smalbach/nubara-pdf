#pragma once
#include <QColor>
#include <QFont>
#include <QImage>
#include <QPainter>
#include <QUuid>
#include <memory>
#include <variant>

/// Picture or one-page PDF placed on a page. Shared between undo snapshots.
class ImageAsset {
public:
    static std::shared_ptr<ImageAsset> fromData(const QByteArray &data);
    static std::shared_ptr<ImageAsset> fromImage(const QImage &image);
    bool isPdf() const { return !pdf.isEmpty(); }
    QByteArray pdf;
    QImage image;   ///< For a PDF, a preview.
    QSizeF size;
    bool photo = false;
};
using AssetPtr = std::shared_ptr<ImageAsset>;

/// Turns paper transparent and keeps the ink. Tolerates uneven light, as in a phone photo of a signature.
AssetPtr removeBackground(const QImage &source);

struct TextStyle {
    QString family = "Helvetica";
    bool bold = false, italic = false;
    double size = 14;
    QColor color = Qt::black;
    Qt::Alignment align = Qt::AlignLeft;
    bool operator==(const TextStyle &) const = default;
    /// Always 100 px: callers scale, so sizes can be fractional and layout does not depend on the zoom.
    QFont font() const;
};

struct TextBox {
    QString text;
    TextStyle style;
    bool autoWidth = true;   ///< Grows with the text until the user sets a width.
    QColor background;       ///< Invalid for none.
    double ascent() const;
    double lineHeight() const;
    QSizeF fit(double width) const;
    void draw(QPainter &p, const QRectF &r) const;

private:
    QList<std::pair<QString, double>> lines(double width) const;
};

struct Figure {
    enum Kind { Rectangle, Ellipse, Line, Arrow } kind = Rectangle;
    QColor stroke, fill;     ///< Invalid for none.
    double width = 2;
    QPointF from{0, 0}, to{1, 1};  ///< Line ends inside the unit box.
};
struct Ink { QList<QPointF> points; QColor color; double width = 2; };   ///< Points inside the unit box.
struct Highlight { QList<QRectF> rects; QColor color; };                 ///< Rectangles inside the unit box.

/// An object added on top of a page. Local coordinates are centered, with y downwards;
/// `center` is in page space, where y grows upwards.
struct Element {
    QUuid id = QUuid::createUuid();
    std::variant<TextBox, AssetPtr, Figure, Ink, Highlight> kind;
    QPointF center;
    QSizeF size;
    double angle = 0;        ///< Counter-clockwise degrees.
    double opacity = 1;

    Element() = default;
    template <class K> Element(K k, const QRectF &pageRect, double a = 0) : kind(std::move(k)), center(pageRect.center()), size(pageRect.size()), angle(a) {}

    template <class K> const K *as() const { return std::get_if<K>(&kind); }
    template <class K> K *as() { return std::get_if<K>(&kind); }
    QRectF local() const { return QRectF(-size.width() / 2, -size.height() / 2, size.width(), size.height()); }
    QTransform toPage() const { return QTransform(1, 0, 0, -1, 0, 0) * QTransform().rotate(angle) * QTransform::fromTranslate(center.x(), center.y()); }
    bool isLine() const { const Figure *s = as<Figure>(); return s && s->kind >= Figure::Line; }
    bool hit(QPointF page, double slop) const;
    /// Recomputes a text box after a change, keeping its top edge and aligned side in place.
    void refit();
    /// Expects a painter whose coordinates are page space.
    void draw(QPainter &p) const;
};

QPainterPath smoothPath(const QList<QPointF> &pts);
