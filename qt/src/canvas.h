#pragma once
#include "document.h"
#include <QAbstractScrollArea>
#include <QTextEdit>
#include <QTimer>

/// Borderless editor placed right over the text being changed.
class InlineEditor : public QTextEdit {
    Q_OBJECT
public:
    using QTextEdit::QTextEdit;
    bool singleLine = false;
signals:
    void accepted();
    void cancelled();
protected:
    void keyPressEvent(QKeyEvent *e) override;
    void insertFromMimeData(const QMimeData *d) override;
};

/// The pages, one below the other, and everything done on them with the mouse.
class Canvas : public QAbstractScrollArea {
    Q_OBJECT
public:
    explicit Canvas(QWidget *parent = nullptr);
    void setDocument(Document *d);
    double zoom() const { return m_zoom; }
    void setZoom(double z, QPointF anchor = {-1, -1});
    void fitWidth();
    void goTo(int page, const QRectF &rect = {});
    void finishEditing();
    void cancelEditing();
    void placeImage(const AssetPtr &a, double maxWidth = 0, int page = -1, std::optional<QPointF> at = {}, const QString &name = {});
    void copy();
    void paste();
    void removeSelection();
    QWidget *editor() const;
    /// Widget position of a page point.
    QPoint toWidget(int page, QPointF p) const;

signals:
    void zoomChanged();
    void pageChanged();
    void filesDropped(const QStringList &paths, int at);
    void failed(const QString &message);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void scrollContentsBy(int, int) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dragMoveEvent(QDragMoveEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    bool viewportEvent(QEvent *e) override;

private:
    enum Handle { None, Move, Resize, Rotate };
    struct Drag { int page; QPointF start; Handle handle = None; int hx = 0, hy = 0; std::optional<Element> element; State before; bool moved = false; };
    struct Spot { int page = -1; QPointF point, view; };
    struct Tile { QImage image; double scale = 0; };

    void layoutPages();
    void trackPage();
    QPointF offset() const;
    Spot locate(QPointF widget) const;
    Spot onPage(QPointF widget, int page) const;
    PageGeometry geometry(int page) const { return doc->geometry(page, m_zoom); }
    std::optional<pdf::TextRun> runAt(QPointF p, int page) const;
    std::optional<pdf::ImageItem> imageAt(QPointF p, int page) const;
    std::optional<Element> textBoxAt(QPointF p, int page) const;
    QList<std::pair<int, int>> handles(const Element &e) const;
    QPointF handlePoint(const Element &e, int hx, int hy, const QTransform &t) const;
    QPointF rotatePoint(const Element &e, const QTransform &t) const;
    bool pickHandle(const Element &e, QPointF view, int page, bool rotate, Drag &d) const;
    void drawFrame(QPainter &p, const Element &e, const QTransform &t, bool rotate) const;
    void press(QMouseEvent *e, bool twice);
    void pressSelect(const Spot &s, bool twice);
    Element transformed(const Element &e, const Drag &d, QPointF to, bool shift) const;
    Element draftShape(int page, QPointF a, QPointF b, bool shift) const;
    void editRun(const pdf::TextRun &r, int page, QPointF widget);
    void editElement(const Element &e, int page, bool isNew);
    void editField(const pdf::FormField &f, int page);
    void openEditor(const QString &text, const QColor &background);
    void styleEditor();
    void placeEditor();
    QColor paperColor(int page, const QRectF &r) const;
    QPointF visibleCenter(int page) const;
    void renderNext();

    Document *doc = nullptr;
    double m_zoom = 1;
    bool m_fit = true;
    QList<QRectF> m_frames;
    QSizeF m_total;
    QHash<int, Tile> m_tiles;
    QTimer m_renderTimer;
    std::optional<Drag> m_drag;
    std::optional<std::pair<int, Element>> m_draft;
    QList<QPointF> m_ink;
    std::optional<std::pair<int, QRectF>> m_hover;
    std::optional<std::pair<int, pdf::ImageItem>> m_pageImage;
    int m_textPage = -1;
    QList<QRectF> m_textRects;
    QString m_selectedText;
    InlineEditor *m_editor = nullptr;
    std::optional<std::pair<int, pdf::FormField>> m_field;
    static std::optional<Element> s_clipboard;
};
