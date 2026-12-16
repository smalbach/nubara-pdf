#pragma once
#include "element.h"
#include "pdffont.h"
#include <QBuffer>
#include <QPdfDocument>
#include <QUndoStack>

enum class Tool { Select, EditText, AddText, Highlight, Draw, Rectangle, Ellipse, Line, Arrow, Whiteout, Redact };

struct State {
    pdf::File file;
    /// Added objects by page object id, so they follow their page when it moves.
    QHash<int, QList<Element>> elements;
};

/// What is being typed right now.
struct TextSession {
    int page = 0;
    std::optional<pdf::TextRun> run;   ///< Text of the PDF, or…
    std::optional<Element> element;    ///< …an added text box.
    TextStyle original;
    bool isNew = false;
};

struct Match { int page; QRectF rect; };

/// Maps unrotated page space (y up) to a view showing the crop box, turned and zoomed (y down).
struct PageGeometry {
    QRectF crop;
    int rotation;
    double zoom;
    QSizeF size() const { return rotation % 180 == 0 ? crop.size() * zoom : crop.size().transposed() * zoom; }
    QTransform toView() const;
};

/// The open file with its edits: everything the window shows and changes.
class Document : public QObject {
    Q_OBJECT
public:
    explicit Document(const pdf::File &file, QObject *parent = nullptr);

    State state;
    QUndoStack undo;
    QString password;          ///< The saved file will need it, if any.
    QString path;

    // Tool and styles
    Tool tool = Tool::Select;
    TextStyle textStyle;
    QColor stroke{216, 26, 26}, fill, marker{255, 235, 59};
    double lineWidth = 2;
    int currentPage = 0;
    int selectedPage = -1;
    QUuid selected;
    std::optional<TextSession> session;
    QList<Match> matches;
    int matchIndex = 0;

    int pageCount() const { return state.file.pageCount(); }
    int pageId(int page) const { return state.file.pages()[page]; }
    QList<Element> elements(int page) const { return state.elements.value(pageId(page)); }
    const pdf::PageContent &content(int page);
    PageGeometry geometry(int page, double zoom) const { return {state.file.cropBox(page), state.file.rotation(page), zoom}; }
    std::optional<Element> selectedElement() const;
    void select(int page, const QUuid &id);
    void clearSelection() { select(-1, {}); }
    void setTool(Tool t);
    QImage render(int page, double scale);
    /// Page with the added objects on it.
    QImage picture(int page, double scale);

    /// Runs an edit and records it for undo. Repeated edits with the same key join into one step.
    void perform(const QString &name, bool base, const std::function<void(State &)> &body, const QString &key = {});
    /// Live change while dragging; `commit` records the whole gesture.
    void update(int page, const Element &e);
    void commit(const QString &name, const State &before);

    void add(const Element &e, int page, const QString &name, bool select = true);
    void modify(const QString &name, const std::function<void(Element &)> &body, const QString &key = {});
    void removeSelected();
    void duplicateSelected();
    void arrange(bool front);
    void lift(const pdf::ImageItem &item, int page);
    void removeImage(const pdf::ImageItem &item, int page);
    void redact(const QRectF &rect, int page);
    static TextStyle styleOf(const pdf::TextRun &run);
    static void replace(State &st, int page, const pdf::TextRun &run, const QString &text, const TextStyle &style, bool restyled, const QColor &paper);
    void setField(const pdf::FormField &f, const QString &value);

    TextStyle activeText() const;
    void setText(const std::function<void(TextStyle &)> &body);

    void deletePages(const pdf::Indices &set);
    void movePages(const pdf::Indices &set, int to);
    void rotatePages(const pdf::Indices &set, int degrees);
    void duplicatePages(const pdf::Indices &set);
    void insertBlank(int at);
    void insertFiles(const QList<pdf::File> &files, int at);

    void search(const QString &query);
    /// Number of lines changed.
    int replaceAll(const QString &query, const QString &with);

    /// The file with every added object written into its page.
    pdf::File baked() const;
    QByteArray output() const { return baked().data(password.toUtf8()); }

signals:
    void aboutToEdit();               ///< Finish any text being typed.
    void changed(bool base);          ///< `base`: the pages themselves changed, not only the objects on them.
    void interfaceChanged();          ///< Selection, tool or style.

private:
    friend class SnapshotCommand;
    void restore(const State &s, bool base);
    void reload();
    QHash<int, pdf::PageContent> m_content;
    QBuffer m_buffer;
    QPdfDocument m_pdf;
    QString m_query;
};

/// An A4 page with the image fitted inside.
pdf::File pageFromImage(const ImageAsset &a);
