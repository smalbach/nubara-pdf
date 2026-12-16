#pragma once
#include "canvas.h"
#include <QListWidget>
#include <QMainWindow>

class QCheckBox;
class QDoubleSpinBox;
class QFontComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QStackedWidget;
class QToolBar;
class QToolButton;

/// Thumbnails of the pages. Drag to reorder; files can be dropped between pages.
class PageList : public QListWidget {
    Q_OBJECT
public:
    explicit PageList(QWidget *parent = nullptr);
    void setDocument(Document *d);
    /// Selected pages, or the current one.
    pdf::Indices target() const;
    void choose(const pdf::Indices &set);
    void refresh();
    void showCurrent();
    QImage thumbnail(int row) const;
    bool isCurrent(int row) const { return doc && doc->currentPage == row; }
signals:
    void moved(const pdf::Indices &set, int to);
    void filesDropped(const QStringList &paths, int at);
    void opened(int page);
protected:
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dragMoveEvent(QDragMoveEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    void paintEvent(QPaintEvent *e) override;
private:
    int dropRow(const QPoint &p) const;
    void renderNext();
    Document *doc = nullptr;
    QHash<int, QImage> m_images;
    QSet<int> m_stale;
    QTimer m_timer;
    int m_drop = -1;
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    /// Opens a file in an empty window or a new one. `password` skips the question.
    static MainWindow *openPath(const QString &path, MainWindow *from = nullptr);
    void setDocument(Document *d);
    bool writeTo(const QString &path);
    void setPassword(const QString &password);
    void insertFiles(const QStringList &paths, int at);
    void showFind(bool on);
    void replaceAll();

    Document *doc = nullptr;
    Canvas *canvas;
    PageList *pages;
    QLineEdit *findText, *replaceText;
    QLabel *findStatus;

protected:
    void closeEvent(QCloseEvent *e) override;
    void changeEvent(QEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;

private:
    void buildWelcome();
    void buildMenus();
    void buildToolbar();
    QWidget *buildOptions();
    QWidget *buildFind();
    QWidget *buildPages();
    QAction *act(const QString &text, const QString &icon, const QKeySequence &key, const std::function<void()> &run, bool needsDocument = true);
    void refreshIcons();
    void refresh();
    void refreshTitle();
    void refreshRecents();
    void newDocument();
    void open();
    bool save();
    bool saveAs();
    bool confirmClose();
    void print();
    void askPassword();
    void chooseImages();
    void sign();
    void chooseFiles();
    void insertBlank();
    void extractPages();
    void exportImages();
    void deletePages();
    void editCommand(const char *slot, const std::function<void()> &otherwise);
    void step(int d);
    void search();
    void fail(const QString &message);
    QString startFolder() const;
    void pickColor(const QColor &now, const std::function<void(QColor)> &set);

    QStackedWidget *m_stack;
    QToolBar *m_tools;
    QWidget *m_options, *m_find, *m_side, *m_textGroup, *m_alignGroup, *m_markGroup, *m_shapeGroup, *m_fillGroup, *m_elementGroup, *m_status, *m_recentBox;
    QMenu *m_recentMenu;
    QToolButton *m_shapes;
    QHash<Tool, QAction *> m_toolActions;
    QList<QAction *> m_needDocument;
    QList<std::pair<QObject *, QString>> m_icons;
    QAction *m_sideAction, *m_findAction, *m_undo, *m_redo;
    QFontComboBox *m_family;
    QDoubleSpinBox *m_size;
    QToolButton *m_bold, *m_italic, *m_left, *m_center, *m_right;
    QPushButton *m_textColor, *m_strokeColor, *m_fillColor, *m_wand;
    QCheckBox *m_fill;
    QSlider *m_width, *m_opacity;
    QList<QPushButton *> m_markers;
    QLabel *m_hint = nullptr, *m_pageLabel, *m_zoomLabel, *m_lockLabel;
    QPushButton *m_prev, *m_next, *m_replace;
    bool m_passwordChanged = false;
    bool m_refreshing = false;
};

QString toolTitle(Tool t);
