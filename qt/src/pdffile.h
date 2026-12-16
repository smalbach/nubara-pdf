#pragma once
#include "pdfobject.h"
#include <QColor>
#include <QHash>
#include <QPolygonF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QTransform>
#include <set>
#include <stdexcept>

namespace pdf {

struct Error : std::runtime_error {
    enum Kind { Unreadable, Locked, OwnerLocked };
    explicit Error(Kind k) : std::runtime_error("pdf"), kind(k) {}
    Kind kind;
};

class FontInfo;
using FontPtr = std::shared_ptr<FontInfo>;
/// Page indices in order.
using Indices = std::set<int>;

/// Where an operator lives: the chain of `Do` operators leading to its stream, then its index there.
struct OpLocation {
    QList<int> path;
    int op = 0;
    bool operator<(const OpLocation &o) const { return path != o.path ? path < o.path : op < o.op; }
    bool operator==(const OpLocation &o) const { return op == o.op && path == o.path; }
};

struct TextState {
    double charSpace = 0, wordSpace = 0, hScale = 1, leading = 0, size = 0, rise = 0;
    int mode = 0;
    FontPtr font;
    double advance(int code, const FontInfo &f) const;
};

struct Glyph {
    QString text;
    int code = 0;
    OpLocation loc;
    int ordinal = 0;      ///< Position among the glyphs shown by the operator.
    QPointF origin, end;  ///< Baseline start and end in page space.
    QPointF up;
    FontPtr font;
    TextState state;
    double unit = 1;      ///< Page-space length of one unit of unscaled text space.
    QColor color;
    QPointF center() const { return (origin + end) / 2 + up * 0.3; }
    QRectF bounds() const;
};

/// Text on one baseline.
struct TextRun {
    QList<Glyph> glyphs;
    QStringList pieces;   ///< Text of each glyph, with a leading space where the gap reads as one.
    QString text;
    QRectF rect;
    QByteArray fontName;
    double fontSize = 0;
    QColor color;
    QPointF baseline;
    double angle = 0;     ///< Counter-clockwise degrees.
    bool invisible = false; ///< Drawn invisibly over a scan (OCR).
};

/// An image painted on the page.
struct ImageItem {
    OpLocation loc;
    QTransform matrix;
    Obj object;
    QByteArray inlineData;
    QColor color;
    QRectF rect() const { return matrix.mapRect(QRectF(0, 0, 1, 1)); }
};

struct PageContent {
    QList<TextRun> runs;
    QList<ImageItem> images;
    QList<Glyph> glyphs;
};

struct ContentEdits;

struct FormField {
    enum Kind { Text, Check, Radio, Choice, Other } kind = Other;
    int widget = 0;       ///< Object id of the widget annotation.
    QRectF rect;
    QString value;
    QStringList choices;
    bool multiline = false, readOnly = false, checked = false;
};

/// A whole PDF as an object table. Copies share their data, so an old copy is a cheap undo snapshot.
/// Rectangles use page space: origin at the bottom left, y upwards.
class File {
public:
    File();
    explicit File(const QByteArray &data, const QByteArray &password = {});

    int pageCount() const { return int(m_pages.size()); }
    /// Object ids of the pages. They stay the same while a page is edited or moved.
    const QList<int> &pages() const { return m_pages; }
    QRectF mediaBox(int page) const;
    QRectF cropBox(int page) const;
    int rotation(int page) const;
    bool hasDigitalSignature() const;

    /// Writes only what is still reachable, so removed text and pages are really gone.
    QByteArray data(const QByteArray &password = {}) const;

    // Pages
    void deletePages(const Indices &set);
    void movePages(const Indices &set, int destination);
    void rotatePages(const Indices &set, int degrees);
    void insertBlankPage(QSizeF size, int at);
    void insertPages(const File &src, const Indices &set, int at);
    File extracting(const Indices &set) const;

    // Content
    PageContent content(int page) const;
    void removeText(const QList<TextRun> &runs, int page);
    /// Changes a run in place with its own embedded font. Returns false, leaving the page alone, when that is not possible.
    bool replaceText(const TextRun &run, const QString &text, int page);
    void removeImage(const ImageItem &item, int page);
    /// A one-page PDF holding only that image, at full quality.
    QByteArray extractImage(const ImageItem &item) const;
    /// Deletes the text under `rect` and blacks out the pixels of any image it touches.
    void redact(const QRectF &rect, int page);
    /// Draws the first page of another PDF on top of a page. `place` maps its media box corner space to page space.
    void stamp(const QByteArray &overlay, const QTransform &place, int page);
    /// Paints translucent marker rectangles, given in page space.
    void stampHighlight(const QList<QPolygonF> &shapes, const QColor &color, double opacity, int page);

    // Forms
    QList<FormField> fields(int page) const;
    void setField(const FormField &field, const QString &value);
    /// A copy with form fields painted into the pages, because QtPdf does not draw them.
    File forDisplay() const;

    Obj resolve(const Obj &o) const;
    QByteArray decoded(const Obj &o, bool *ok = nullptr) const;
    QByteArray contentBytes(int page) const;
    Dict pageResources(int page) const;

    // Used by the importer and the editors.
    Obj remap(const Obj &o, const File &src, QHash<int, int> &map, const QSet<int> &blocked = {});
    int addStream(const QByteArray &bytes, Dict dict = {});
    int add(const Obj &o);
    void setPageKey(int page, const char *key, const Obj &value);

private:
    struct Security;
    struct Entry { qint64 offset = -1; int container = 0, index = 0; };
    void parse(const QByteArray &d, const QByteArray &password);
    void loadObjects(const QByteArray &d, const QHash<int, Entry> &entries, const Dict &trailer, const QByteArray &password);
    static Dict readXref(const QByteArray &d, qint64 pos, qint64 base, QHash<int, Entry> &e, QSet<int> &freed);
    static Dict recover(const QByteArray &d, QHash<int, Entry> &e);
    static std::optional<Obj> readObject(const QByteArray &d, qint64 pos, int expecting, const QHash<int, Entry> &e, int *gen = nullptr);
    void collectPages(const Obj &node, Dict inherited, QSet<int> &visited);
    void syncPageTree();
    QRectF rectOf(const Obj &o) const;
    Dict pageDict(int page) const { return m_objects.value(m_pages[page]).entries(); }
    int importObject(int id, const File &src, QHash<int, int> &map, const QSet<int> &blocked);
    void apply(const ContentEdits &e, int page);
    bool rewrite(QByteArray &bytes, Dict &resources, const QList<int> &path, const ContentEdits &e);
    void addXObjects(const Dict &x, int page);
    void appendContent(const QByteArray &tail, int page);
    int blackenedImage(const ImageItem &item, const QRectF &rect);
    Obj inheritedField(int id, const char *key) const;

    QHash<int, Obj> m_objects;
    int m_root = 0, m_info = -1, m_next = 1;
    QList<int> m_pages;
};

/// Draws the first page of a small PDF on a transparent image. Supplied by the application (it needs a renderer).
extern QImage (*renderPdf)(const QByteArray &pdf, QSize size);
}
