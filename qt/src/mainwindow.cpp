#include "mainwindow.h"
#include "icons.h"
#include "render.h"
#include "signature.h"
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontComboBox>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPrintDialog>
#include <QPrinter>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollBar>
#include <QSettings>
#include <QSlider>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyledItemDelegate>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

static const QString imagePatterns = "*.png *.jpg *.jpeg *.webp *.bmp *.gif *.tif *.tiff";

QString toolTitle(Tool t)
{
    switch (t) {
    case Tool::Select: return QObject::tr("Seleccionar");
    case Tool::EditText: return QObject::tr("Editar texto");
    case Tool::AddText: return QObject::tr("Añadir texto");
    case Tool::Highlight: return QObject::tr("Resaltar");
    case Tool::Draw: return QObject::tr("Dibujar");
    case Tool::Rectangle: return QObject::tr("Rectángulo");
    case Tool::Ellipse: return QObject::tr("Elipse");
    case Tool::Line: return QObject::tr("Línea");
    case Tool::Arrow: return QObject::tr("Flecha");
    case Tool::Whiteout: return QObject::tr("Corrector");
    case Tool::Redact: return QObject::tr("Censurar");
    }
    return {};
}
static QString toolIcon(Tool t)
{
    static const char *names[] = {"select", "editText", "addText", "highlight", "draw", "rectangle", "ellipse", "line", "arrow", "whiteout", "redact"};
    return names[int(t)];
}
static QString toolHint(Tool t)
{
    switch (t) {
    case Tool::Select: return QObject::tr("Haz clic en un objeto o imagen para moverlo. Doble clic en un texto para cambiarlo. Arrastra para copiar texto.");
    case Tool::EditText: return QObject::tr("Haz clic en cualquier texto del PDF para cambiarlo. Vacíalo para borrarlo.");
    case Tool::AddText: return QObject::tr("Haz clic donde quieras escribir.");
    case Tool::Highlight: return QObject::tr("Arrastra sobre el texto que quieras resaltar.");
    case Tool::Draw: return QObject::tr("Dibuja a mano alzada sobre la página.");
    case Tool::Whiteout: return QObject::tr("Arrastra para tapar una zona en blanco. El contenido sigue debajo: para eliminarlo usa Censurar.");
    case Tool::Redact: return QObject::tr("Arrastra sobre la zona: el texto y los píxeles de imagen se eliminan de verdad.");
    default: return QObject::tr("Arrastra para dibujar. Mayúsculas mantiene la proporción.");
    }
}

// MARK: Page list

class PageDelegate : public QStyledItemDelegate {
public:
    explicit PageDelegate(PageList *l) : QStyledItemDelegate(l), list(l) {}
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {150, 190}; }
    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &i) const override
    {
        p->save();
        p->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const QColor accent = o.palette.color(QPalette::Highlight);
        if (o.state & QStyle::State_Selected) {
            QColor c = accent;
            c.setAlpha(50);
            p->setPen(Qt::NoPen);
            p->setBrush(c);
            p->drawRoundedRect(QRectF(o.rect).adjusted(4, 2, -4, -2), 6, 6);
        }
        const QImage img = list->thumbnail(i.row());
        const QSizeF s = (img.isNull() ? QSizeF(3, 4) : QSizeF(img.size())).scaled(130, 156, Qt::KeepAspectRatio);
        const QRectF r(o.rect.center().x() - s.width() / 2, o.rect.top() + 8 + (156 - s.height()) / 2, s.width(), s.height());
        if (img.isNull()) p->fillRect(r, Qt::white); else p->drawImage(r, img);
        const bool current = list->isCurrent(i.row());
        p->setPen(QPen(current ? accent : QColor(150, 150, 150), current ? 2 : 1));
        p->setBrush(Qt::NoBrush);
        p->drawRect(r);
        p->setPen(o.palette.color(QPalette::Text));
        p->drawText(QRect(o.rect.left(), o.rect.bottom() - 22, o.rect.width(), 18), Qt::AlignCenter, QString::number(i.row() + 1));
        p->restore();
    }

private:
    PageList *list;
};

PageList::PageList(QWidget *parent) : QListWidget(parent)
{
    setItemDelegate(new PageDelegate(this));
    setSelectionMode(ExtendedSelection);
    setDragEnabled(true);
    setAcceptDrops(true);
    setDragDropMode(DragDrop);
    setDefaultDropAction(Qt::MoveAction);
    setVerticalScrollMode(ScrollPerPixel);
    verticalScrollBar()->setSingleStep(24);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFrameShape(NoFrame);
    setAccessibleName(tr("Páginas"));
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &PageList::renderNext);
    connect(this, &QListWidget::itemSelectionChanged, this, [this] { if (selectedItems().size() == 1) emit opened(row(selectedItems().first())); });
}

void PageList::setDocument(Document *d) { doc = d; refresh(); }

void PageList::refresh()
{
    const pdf::Indices old = [&] { pdf::Indices s; for (auto i : selectedItems()) s.insert(i->data(Qt::UserRole).toInt()); return s; }();
    QSignalBlocker block(this);
    const int scroll = verticalScrollBar()->value();
    clear();
    for (int i = 0; i < doc->pageCount(); ++i) {
        auto item = new QListWidgetItem(this);
        item->setData(Qt::UserRole, doc->pageId(i));
        item->setData(Qt::AccessibleTextRole, tr("Página %1").arg(i + 1));
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
        item->setSelected(old.contains(doc->pageId(i)));
        m_stale.insert(doc->pageId(i));
    }
    doItemsLayout();
    verticalScrollBar()->setValue(scroll);
    m_timer.start(150);
    viewport()->update();
}

QImage PageList::thumbnail(int row) const { return doc && row < doc->pageCount() ? m_images.value(doc->pageId(row)) : QImage(); }

void PageList::renderNext()
{
    if (!doc || !isVisible()) return;
    for (int i = 0; i < count() && i < doc->pageCount(); ++i) {
        if (!m_stale.contains(doc->pageId(i)) || !visualItemRect(item(i)).intersects(viewport()->rect())) continue;
        const QSizeF s = doc->geometry(i, 1).size();
        m_images[doc->pageId(i)] = doc->picture(i, 320 / std::max(s.width(), s.height()));
        m_stale.remove(doc->pageId(i));
        viewport()->update();
        m_timer.start(0);
        return;
    }
}

void PageList::paintEvent(QPaintEvent *e)
{
    QListWidget::paintEvent(e);
    if (!m_stale.isEmpty() && !m_timer.isActive()) m_timer.start(30);
    if (m_drop < 0) return;
    const QRect r = m_drop < count() ? visualItemRect(item(m_drop)) : count() ? visualItemRect(item(count() - 1)).translated(0, 190) : QRect(0, 0, width(), 1);
    QPainter p(viewport());
    p.fillRect(QRect(8, r.top() - 1, viewport()->width() - 16, 3), palette().color(QPalette::Highlight));
}

pdf::Indices PageList::target() const
{
    pdf::Indices s;
    for (auto i : selectedItems()) s.insert(row(i));
    if (s.empty() && doc) s.insert(doc->currentPage);
    return s;
}
void PageList::choose(const pdf::Indices &set)
{
    QSignalBlocker block(this);
    for (int i = 0; i < count(); ++i) item(i)->setSelected(set.count(i));
}
void PageList::showCurrent()
{
    if (doc && doc->currentPage < count()) scrollToItem(item(doc->currentPage));
    viewport()->update();
}

int PageList::dropRow(const QPoint &p) const
{
    for (int i = 0; i < count(); ++i) if (p.y() < visualItemRect(item(i)).center().y()) return i;
    return count();
}
void PageList::dragEnterEvent(QDragEnterEvent *e) { if (e->source() == this || e->mimeData()->hasUrls()) e->acceptProposedAction(); }
void PageList::dragMoveEvent(QDragMoveEvent *e) { m_drop = dropRow(e->position().toPoint()); viewport()->update(); e->acceptProposedAction(); }
void PageList::dropEvent(QDropEvent *e)
{
    const int at = dropRow(e->position().toPoint());
    m_drop = -1;
    viewport()->update();
    if (e->source() == this) {
        // Report a copy, so that the view does not delete the rows on its own.
        e->setDropAction(Qt::CopyAction);
        e->accept();
        const pdf::Indices set = target();
        QMetaObject::invokeMethod(this, [this, set, at] { emit moved(set, at); }, Qt::QueuedConnection);
        return;
    }
    QStringList paths;
    for (const QUrl &u : e->mimeData()->urls()) paths.append(u.toLocalFile());
    e->acceptProposedAction();
    emit filesDropped(paths, at);
}

// MARK: Window

static QToolButton *smallButton(const QString &label)
{
    auto b = new QToolButton;
    b->setAutoRaise(true);
    b->setToolTip(label);
    b->setAccessibleName(label);
    b->setFocusPolicy(Qt::TabFocus);
    b->setIconSize({18, 18});
    return b;
}

MainWindow::MainWindow()
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowIcon(appIcon());
    setAcceptDrops(true);
    setMinimumSize(860, 500);
    canvas = new Canvas;
    pages = new PageList;
    m_stack = new QStackedWidget;
    setCentralWidget(m_stack);

    buildMenus();
    buildToolbar();
    buildWelcome();
    auto editor = new QWidget;
    auto v = new QVBoxLayout(editor);
    v->setContentsMargins({});
    v->setSpacing(0);
    v->addWidget(m_options = buildOptions());
    v->addWidget(m_find = buildFind());
    m_find->hide();
    auto h = new QHBoxLayout;
    h->setSpacing(0);
    h->addWidget(m_side = buildPages());
    h->addWidget(canvas, 1);
    v->addLayout(h, 1);
    m_stack->addWidget(editor);

    m_status = new QWidget;
    auto s = new QHBoxLayout(m_status);
    s->setContentsMargins(8, 0, 4, 0);
    m_pageLabel = new QLabel;
    m_lockLabel = new QLabel(tr("Con contraseña"));
    auto out = smallButton(tr("Alejar")), in = smallButton(tr("Acercar"));
    m_icons << std::pair<QObject *, QString>(out, "minus") << std::pair<QObject *, QString>(in, "plus");
    m_zoomLabel = new QLabel;
    m_zoomLabel->setMinimumWidth(46);
    m_zoomLabel->setAlignment(Qt::AlignCenter);
    auto fit = new QToolButton;
    fit->setText(tr("Ajustar al ancho"));
    fit->setAutoRaise(true);
    s->addWidget(m_pageLabel);
    s->addSpacing(12);
    s->addWidget(m_lockLabel);
    s->addStretch();
    for (QWidget *w : std::initializer_list<QWidget *>{out, m_zoomLabel, in, fit}) s->addWidget(w);
    statusBar()->addPermanentWidget(m_status, 1);
    connect(out, &QToolButton::clicked, this, [this] { canvas->setZoom(canvas->zoom() / 1.2); });
    connect(in, &QToolButton::clicked, this, [this] { canvas->setZoom(canvas->zoom() * 1.2); });
    connect(fit, &QToolButton::clicked, canvas, &Canvas::fitWidth);

    connect(canvas, &Canvas::zoomChanged, this, [this] { m_zoomLabel->setText(QString("%1 %").arg(qRound(canvas->zoom() * 100))); });
    connect(canvas, &Canvas::pageChanged, this, [this] { refresh(); pages->showCurrent(); });
    connect(canvas, &Canvas::failed, this, &MainWindow::fail);
    connect(canvas, &Canvas::filesDropped, this, &MainWindow::insertFiles);
    connect(pages, &PageList::filesDropped, this, &MainWindow::insertFiles);
    connect(pages, &PageList::opened, this, [this](int i) { if (i != doc->currentPage) canvas->goTo(i); });
    connect(pages, &PageList::moved, this, [this](const pdf::Indices &set, int to) { canvas->finishEditing(); doc->movePages(set, to); });

    refreshIcons();
    refresh();
    const QByteArray geometry = QSettings().value("window").toByteArray();
    if (geometry.isEmpty() || !restoreGeometry(geometry)) resize(1120, 800);
}

QAction *MainWindow::act(const QString &text, const QString &icon, const QKeySequence &key, const std::function<void()> &run, bool needs)
{
    auto a = new QAction(text, this);
    a->setShortcut(key);
    connect(a, &QAction::triggered, this, run);
    if (!icon.isEmpty()) m_icons.append({a, icon});
    if (needs) m_needDocument.append(a);
    return a;
}

void MainWindow::buildMenus()
{
    auto file = menuBar()->addMenu(tr("&Archivo"));
    file->addAction(act(tr("Nuevo"), "", QKeySequence::New, [this] { newDocument(); }, false));
    file->addAction(act(tr("Abrir…"), "", QKeySequence::Open, [this] { open(); }, false));
    m_recentMenu = file->addMenu(tr("Abrir recientes"));
    connect(m_recentMenu, &QMenu::aboutToShow, this, &MainWindow::refreshRecents);
    file->addSeparator();
    file->addAction(act(tr("Guardar"), "", QKeySequence::Save, [this] { save(); }));
    file->addAction(act(tr("Guardar como…"), "", QKeySequence("Ctrl+Shift+S"), [this] { saveAs(); }));
    file->addSeparator();
    file->addAction(act(tr("Proteger con contraseña…"), "", {}, [this] { askPassword(); }));
    file->addAction(act(tr("Exportar páginas como imagen…"), "", {}, [this] { exportImages(); }));
    file->addSeparator();
    file->addAction(act(tr("Imprimir…"), "", QKeySequence::Print, [this] { print(); }));
    file->addSeparator();
    file->addAction(act(tr("Cerrar ventana"), "", QKeySequence("Ctrl+W"), [this] { close(); }, false));
    file->addAction(act(tr("Salir"), "", QKeySequence("Ctrl+Q"), [] { QApplication::closeAllWindows(); }, false));

    auto edit = menuBar()->addMenu(tr("&Edición"));
    edit->addAction(m_undo = act(tr("Deshacer"), "", QKeySequence::Undo, [this] { editCommand("undo", [this] { doc->undo.undo(); }); }));
    edit->addAction(m_redo = act(tr("Rehacer"), "", QKeySequence::Redo, [this] { editCommand("redo", [this] { doc->undo.redo(); }); }));
    m_redo->setShortcuts({QKeySequence("Ctrl+Shift+Z"), QKeySequence("Ctrl+Y")});
    edit->addSeparator();
    edit->addAction(act(tr("Cortar"), "", QKeySequence::Cut, [this] { editCommand("cut", [this] { if (doc->selectedElement()) { canvas->copy(); doc->removeSelected(); } }); }));
    edit->addAction(act(tr("Copiar"), "", QKeySequence::Copy, [this] { editCommand("copy", [this] { canvas->copy(); }); }));
    edit->addAction(act(tr("Pegar"), "", QKeySequence::Paste, [this] { editCommand("paste", [this] { canvas->paste(); }); }));
    edit->addAction(act(tr("Duplicar objeto"), "", QKeySequence("Ctrl+D"), [this] { canvas->finishEditing(); doc->duplicateSelected(); }));
    edit->addAction(act(tr("Eliminar"), "", {}, [this] { canvas->finishEditing(); canvas->removeSelection(); }));
    edit->addSeparator();
    edit->addAction(act(tr("Buscar y reemplazar…"), "", QKeySequence::Find, [this] { showFind(true); }));

    auto tools = menuBar()->addMenu(tr("&Herramientas"));
    auto group = new QActionGroup(this);
    for (int i = 0; i <= int(Tool::Redact); ++i) {
        const Tool t = Tool(i);
        QAction *a = act(toolTitle(t), toolIcon(t), i < 9 ? QKeySequence(QString("Ctrl+%1").arg(i + 1)) : QKeySequence(), [this, t] { doc->setTool(t); canvas->setFocus(); });
        a->setCheckable(true);
        a->setToolTip(toolHint(t));
        group->addAction(a);
        m_toolActions[t] = a;
        tools->addAction(a);
    }
    tools->addSeparator();
    tools->addAction(act(tr("Colocar imagen…"), "", QKeySequence("Ctrl+Shift+I"), [this] { chooseImages(); }));
    tools->addAction(act(tr("Firmar…"), "", QKeySequence("Ctrl+Shift+F"), [this] { sign(); }));

    auto pm = menuBar()->addMenu(tr("&Páginas"));
    pm->addAction(act(tr("Insertar página en blanco"), "", QKeySequence("Ctrl+Alt+N"), [this] { insertBlank(); }));
    pm->addAction(act(tr("Insertar PDF o imágenes…"), "", {}, [this] { chooseFiles(); }));
    pm->addSeparator();
    auto rotate = [this](int d) { canvas->finishEditing(); doc->rotatePages(pages->target(), d); };
    pm->addAction(act(tr("Girar a la derecha"), "", QKeySequence("Ctrl+R"), [rotate] { rotate(90); }));
    pm->addAction(act(tr("Girar a la izquierda"), "", QKeySequence("Ctrl+L"), [rotate] { rotate(-90); }));
    pm->addAction(act(tr("Duplicar"), "", {}, [this] { canvas->finishEditing(); doc->duplicatePages(pages->target()); }));
    pm->addAction(act(tr("Extraer a un PDF nuevo…"), "", {}, [this] { extractPages(); }));
    pm->addAction(act(tr("Exportar como imagen…"), "", {}, [this] { exportImages(); }));
    pm->addSeparator();
    pm->addAction(act(tr("Eliminar"), "", QKeySequence("Ctrl+Backspace"), [this] { deletePages(); }));
    pages->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(pages, &QWidget::customContextMenuRequested, this, [this, pm](const QPoint &p) { pm->exec(pages->viewport()->mapToGlobal(p)); });

    auto view = menuBar()->addMenu(tr("&Ver"));
    auto in = act(tr("Acercar"), "", QKeySequence::ZoomIn, [this] { canvas->setZoom(canvas->zoom() * 1.2); });
    in->setShortcuts({QKeySequence("Ctrl++"), QKeySequence("Ctrl+=")});
    view->addAction(in);
    view->addAction(act(tr("Alejar"), "", QKeySequence("Ctrl+-"), [this] { canvas->setZoom(canvas->zoom() / 1.2); }));
    view->addAction(act(tr("Tamaño real"), "", QKeySequence("Ctrl+0"), [this] { canvas->setZoom(1); }));
    view->addAction(act(tr("Ajustar al ancho"), "", QKeySequence("Ctrl+Alt+0"), [this] { canvas->fitWidth(); }));

    auto help = menuBar()->addMenu(tr("A&yuda"));
    help->addAction(act(tr("Acerca de Nubara PDF"), "", {}, [this] {
        QMessageBox::about(this, tr("Acerca de Nubara PDF"), tr("<h3>Nubara PDF %1</h3><p>Edita textos, firma y organiza páginas de tus PDF, sin conexión a internet.</p><p>Hecho con Qt %2 (LGPL v3) y PDFium.</p>").arg(QApplication::applicationVersion(), qVersion()));
    }, false));
}

void MainWindow::buildToolbar()
{
    m_tools = addToolBar(tr("Herramientas"));
    m_tools->setMovable(false);
    m_tools->setContextMenuPolicy(Qt::PreventContextMenu);
    m_tools->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    m_tools->setIconSize({22, 22});
    QFont f = m_tools->font();
    f.setPointSizeF(f.pointSizeF() * 0.85);
    m_tools->setFont(f);
    auto toggle = [this](const QString &t, const QString &i, const std::function<void()> &run) { QAction *a = act(t, i, {}, run); a->setCheckable(true); return a; };
    m_tools->addAction(m_sideAction = toggle(tr("Páginas"), "pages", [this] { m_side->setVisible(m_sideAction->isChecked()); }));
    m_sideAction->setChecked(true);
    m_tools->addSeparator();
    for (Tool t : {Tool::Select, Tool::EditText, Tool::AddText}) m_tools->addAction(m_toolActions[t]);
    m_tools->addSeparator();
    auto image = act(tr("Imagen"), "image", {}, [this] { chooseImages(); }), signAction = act(tr("Firmar"), "sign", {}, [this] { sign(); });
    image->setToolTip(tr("Colocar una imagen. También puedes arrastrarla o pegarla."));
    signAction->setToolTip(tr("Firmar con un trazo, tu nombre o una foto de tu firma"));
    m_tools->addAction(image);
    m_tools->addAction(signAction);
    m_tools->addSeparator();
    m_tools->addAction(m_toolActions[Tool::Highlight]);
    m_tools->addAction(m_toolActions[Tool::Draw]);
    m_shapes = new QToolButton;
    m_shapes->setText(tr("Formas"));
    m_shapes->setToolTip(tr("Rectángulo, elipse, línea o flecha"));
    m_shapes->setPopupMode(QToolButton::InstantPopup);
    m_shapes->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    m_shapes->setCheckable(true);
    m_shapes->setFont(f);
    auto menu = new QMenu(m_shapes);
    for (Tool t : {Tool::Rectangle, Tool::Ellipse, Tool::Line, Tool::Arrow}) menu->addAction(m_toolActions[t]);
    m_shapes->setMenu(menu);
    m_icons.append({m_shapes, "shapes"});
    m_tools->addWidget(m_shapes);
    m_tools->addSeparator();
    m_tools->addAction(m_toolActions[Tool::Whiteout]);
    m_tools->addAction(m_toolActions[Tool::Redact]);
    auto gap = new QWidget;
    gap->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_tools->addWidget(gap);
    m_tools->addAction(m_findAction = toggle(tr("Buscar"), "find", [this] { showFind(m_findAction->isChecked()); }));
}

void MainWindow::buildWelcome()
{
    auto w = new QWidget;
    auto v = new QVBoxLayout(w);
    v->setAlignment(Qt::AlignCenter);
    v->setSpacing(12);
    auto icon = new QLabel;
    icon->setPixmap(appIcon().pixmap(96, 96));
    icon->setAlignment(Qt::AlignCenter);
    auto title = new QLabel(tr("Arrastra un PDF aquí"));
    QFont f = title->font();
    f.setPointSizeF(f.pointSizeF() * 1.7);
    f.setBold(true);
    title->setFont(f);
    title->setAlignment(Qt::AlignCenter);
    auto row = new QHBoxLayout;
    auto openButton = new QPushButton(tr("Abrir…")), blank = new QPushButton(tr("Documento en blanco"));
    openButton->setDefault(true);
    for (QPushButton *b : {openButton, blank}) { b->setMinimumHeight(34); b->setMinimumWidth(150); row->addWidget(b); }
    connect(openButton, &QPushButton::clicked, this, &MainWindow::open);
    connect(blank, &QPushButton::clicked, this, &MainWindow::newDocument);
    m_recentBox = new QWidget;
    new QVBoxLayout(m_recentBox);
    v->addWidget(icon);
    v->addWidget(title);
    v->addLayout(row);
    v->addSpacing(12);
    v->addWidget(m_recentBox);
    m_stack->addWidget(w);
    refreshRecents();
}

static QStringList recentFiles()
{
    QStringList l = QSettings().value("recent").toStringList();
    l.removeIf([](const QString &p) { return !QFile::exists(p); });
    return l;
}

void MainWindow::refreshRecents()
{
    const QStringList l = recentFiles();
    m_recentMenu->clear();
    for (const QString &p : l) m_recentMenu->addAction(QFileInfo(p).fileName(), this, [this, p] { openPath(p, this); })->setToolTip(p);
    m_recentMenu->addSeparator();
    m_recentMenu->addAction(tr("Vaciar menú"), this, [] { QSettings().remove("recent"); })->setEnabled(!l.isEmpty());
    auto v = static_cast<QVBoxLayout *>(m_recentBox->layout());
    while (QLayoutItem *i = v->takeAt(0)) { if (i->widget()) i->widget()->deleteLater(); delete i; }
    if (l.isEmpty()) return;
    v->addWidget(new QLabel("<b>" + tr("Recientes") + "</b>"));
    for (const QString &p : l.mid(0, 5)) {
        auto b = new QPushButton(QFileInfo(p).fileName());
        b->setFlat(true);
        b->setStyleSheet("text-align:left;padding:4px");
        b->setToolTip(QDir::toNativeSeparators(p));
        connect(b, &QPushButton::clicked, this, [this, p] { openPath(p, this); }, Qt::QueuedConnection);
        v->addWidget(b);
    }
}

QWidget *MainWindow::buildOptions()
{
    auto bar = new QWidget;
    bar->setFixedHeight(40);
    auto h = new QHBoxLayout(bar);
    h->setContentsMargins(10, 2, 10, 2);
    h->setSpacing(10);
    auto group = [&] { auto w = new QWidget; auto l = new QHBoxLayout(w); l->setContentsMargins({}); l->setSpacing(6); h->addWidget(w); return w; };
    auto colorButton = [](const QString &label) { auto b = new QPushButton; b->setToolTip(label); b->setAccessibleName(label); return b; };
    auto iconButton = [this](const QString &label, const QString &icon, const std::function<void()> &run) {
        auto b = smallButton(label);
        m_icons.append({b, icon});
        connect(b, &QToolButton::clicked, this, run);
        return b;
    };
    /// Text typed on the page stays active after touching a control here.
    auto back = [this] { if (canvas->editor()) canvas->editor()->setFocus(); };

    m_textGroup = group();
    m_family = new QFontComboBox;
    m_family->setAccessibleName(tr("Fuente"));
    m_family->setMaximumWidth(190);
    m_size = new QDoubleSpinBox;
    m_size->setRange(2, 400);
    m_size->setDecimals(1);
    m_size->setAccessibleName(tr("Tamaño"));
    m_size->setKeyboardTracking(false);
    connect(m_family, &QFontComboBox::currentFontChanged, this, [this](const QFont &f) { if (!m_refreshing) doc->setText([&](TextStyle &s) { s.family = f.family(); }); });
    connect(m_family, &QComboBox::activated, this, back);
    connect(m_size, &QDoubleSpinBox::valueChanged, this, [this](double v) { if (!m_refreshing) doc->setText([&](TextStyle &s) { s.size = v; }); });
    connect(m_size, &QDoubleSpinBox::editingFinished, this, back);
    m_bold = iconButton(tr("Negrita"), "bold", [this] { doc->setText([](TextStyle &s) { s.bold = !s.bold; }); });
    m_italic = iconButton(tr("Cursiva"), "italic", [this] { doc->setText([](TextStyle &s) { s.italic = !s.italic; }); });
    m_textColor = colorButton(tr("Color del texto"));
    connect(m_textColor, &QPushButton::clicked, this, [this, back] { pickColor(doc->activeText().color, [this](QColor c) { doc->setText([&](TextStyle &s) { s.color = c; }); }); back(); });
    for (QWidget *w : std::initializer_list<QWidget *>{m_family, m_size, m_bold, m_italic, m_textColor}) m_textGroup->layout()->addWidget(w);
    m_alignGroup = group();
    m_left = iconButton(tr("Alinear a la izquierda"), "left", [this] { doc->setText([](TextStyle &s) { s.align = Qt::AlignLeft; }); });
    m_center = iconButton(tr("Centrar"), "center", [this] { doc->setText([](TextStyle &s) { s.align = Qt::AlignHCenter; }); });
    m_right = iconButton(tr("Alinear a la derecha"), "right", [this] { doc->setText([](TextStyle &s) { s.align = Qt::AlignRight; }); });
    for (QToolButton *b : {m_left, m_center, m_right}) m_alignGroup->layout()->addWidget(b);
    for (QToolButton *b : {m_bold, m_italic, m_left, m_center, m_right}) b->setCheckable(true);

    m_markGroup = group();
    const QList<std::pair<QColor, QString>> marks{{QColor(255, 235, 59), tr("Amarillo")}, {QColor(140, 242, 128), tr("Verde")}, {QColor(128, 217, 255), tr("Azul")}, {QColor(255, 166, 204), tr("Rosa")}, {QColor(255, 191, 102), tr("Naranja")}};
    for (const auto &[c, name] : marks) {
        auto b = colorButton(name);
        b->setProperty("ink", c);
        connect(b, &QPushButton::clicked, this, [this, c = c] {
            doc->marker = c;
            doc->modify(tr("Color"), [&](Element &e) { if (auto h = e.as<Highlight>()) h->color = c; }, "highlight");
            refresh();
        });
        m_markers.append(b);
        m_markGroup->layout()->addWidget(b);
    }

    m_shapeGroup = group();
    auto stroke = [this](QColor c) {
        doc->stroke = c;
        doc->modify(tr("Color"), [&](Element &e) { if (auto s = e.as<Figure>()) { s->stroke = c; if (s->width == 0) s->width = 1; } if (auto i = e.as<Ink>()) i->color = c; }, "stroke");
        refresh();
    };
    auto fill = [this](QColor c) {
        doc->fill = c;
        doc->modify(tr("Relleno"), [&](Element &e) { if (auto s = e.as<Figure>()) s->fill = c; }, "fill");
        refresh();
    };
    m_strokeColor = colorButton(tr("Color del trazo"));
    connect(m_strokeColor, &QPushButton::clicked, this, [this, stroke] { pickColor(m_strokeColor->property("ink").value<QColor>(), stroke); });
    m_fillGroup = new QWidget;
    auto fl = new QHBoxLayout(m_fillGroup);
    fl->setContentsMargins({});
    m_fill = new QCheckBox(tr("Relleno"));
    m_fillColor = colorButton(tr("Color del relleno"));
    connect(m_fill, &QCheckBox::toggled, this, [this, fill](bool on) { if (!m_refreshing) fill(on ? QColor(255, 255, 204) : QColor()); });
    connect(m_fillColor, &QPushButton::clicked, this, [this, fill] { pickColor(m_fillColor->property("ink").value<QColor>(), fill); });
    fl->addWidget(m_fill);
    fl->addWidget(m_fillColor);
    m_width = new QSlider(Qt::Horizontal);
    m_width->setRange(1, 40);
    m_width->setFixedWidth(110);
    m_width->setAccessibleName(tr("Grosor"));
    connect(m_width, &QSlider::valueChanged, this, [this](int v) {
        if (m_refreshing) return;
        doc->lineWidth = v / 2.0;
        doc->modify(tr("Grosor"), [&](Element &e) { if (auto s = e.as<Figure>()) s->width = v / 2.0; if (auto i = e.as<Ink>()) i->width = v / 2.0; }, "width");
    });
    for (QWidget *w : std::initializer_list<QWidget *>{new QLabel(tr("Trazo")), m_strokeColor, m_fillGroup, new QLabel(tr("Grosor")), m_width}) m_shapeGroup->layout()->addWidget(w);

    m_wand = new QPushButton(tr("Quitar fondo"));
    m_wand->setToolTip(tr("Vuelve transparente el papel de una firma o sello"));
    m_icons.append({m_wand, "wand"});
    connect(m_wand, &QPushButton::clicked, this, [this] {
        const auto e = doc->selectedElement();
        const AssetPtr *a = e ? e->as<AssetPtr>() : nullptr;
        if (!a) return;
        const AssetPtr b = removeBackground((*a)->image);
        if (!b) { fail(tr("No se encontró un trazo que conservar en la imagen.")); return; }
        doc->modify(tr("Quitar fondo"), [&](Element &x) { x.kind = b; x.size.setHeight(x.size.width() * b->size.height() / b->size.width()); });
    });
    h->addWidget(m_wand);

    m_elementGroup = group();
    m_opacity = new QSlider(Qt::Horizontal);
    m_opacity->setRange(10, 100);
    m_opacity->setFixedWidth(90);
    m_opacity->setAccessibleName(tr("Opacidad"));
    connect(m_opacity, &QSlider::valueChanged, this, [this](int v) { if (!m_refreshing) doc->modify(tr("Opacidad"), [&](Element &e) { e.opacity = v / 100.0; }, "opacity"); });
    for (QWidget *w : std::initializer_list<QWidget *>{new QLabel(tr("Opacidad")), m_opacity,
             iconButton(tr("Traer al frente"), "front", [this] { doc->arrange(true); }), iconButton(tr("Enviar atrás"), "back", [this] { doc->arrange(false); }),
             iconButton(tr("Duplicar"), "duplicate", [this] { doc->duplicateSelected(); }), iconButton(tr("Eliminar"), "trash", [this] { doc->removeSelected(); })})
        m_elementGroup->layout()->addWidget(w);

    m_hint = new QLabel;
    m_hint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    h->addWidget(m_hint, 1);
    return bar;
}

QWidget *MainWindow::buildFind()
{
    auto bar = new QWidget;
    auto h = new QHBoxLayout(bar);
    h->setContentsMargins(10, 4, 10, 4);
    findText = new QLineEdit;
    findText->setPlaceholderText(tr("Buscar en el documento"));
    findText->setAccessibleName(tr("Buscar en el documento"));
    findText->setMaximumWidth(220);
    m_prev = new QPushButton;
    m_prev->setAccessibleName(tr("Anterior"));
    m_prev->setToolTip(tr("Anterior"));
    m_next = new QPushButton;
    m_next->setAccessibleName(tr("Siguiente"));
    m_next->setToolTip(tr("Siguiente"));
    m_icons << std::pair<QObject *, QString>(m_prev, "up") << std::pair<QObject *, QString>(m_next, "down");
    findStatus = new QLabel;
    findStatus->setMinimumWidth(90);
    replaceText = new QLineEdit;
    replaceText->setPlaceholderText(tr("Reemplazar por"));
    replaceText->setAccessibleName(tr("Reemplazar por"));
    replaceText->setMaximumWidth(200);
    m_replace = new QPushButton(tr("Reemplazar todo"));
    auto done = new QPushButton(tr("Cerrar"));
    for (QWidget *w : std::initializer_list<QWidget *>{findText, m_prev, m_next, findStatus, replaceText, m_replace}) h->addWidget(w);
    h->addStretch();
    h->addWidget(done);
    connect(findText, &QLineEdit::textChanged, this, &MainWindow::search);
    connect(findText, &QLineEdit::returnPressed, this, [this] { step(1); });
    connect(m_prev, &QPushButton::clicked, this, [this] { step(-1); });
    connect(m_next, &QPushButton::clicked, this, [this] { step(1); });
    connect(m_replace, &QPushButton::clicked, this, &MainWindow::replaceAll);
    connect(done, &QPushButton::clicked, this, [this] { showFind(false); });
    auto esc = new QAction(bar);
    esc->setShortcut(Qt::Key_Escape);
    esc->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    bar->addAction(esc);
    connect(esc, &QAction::triggered, this, [this] { showFind(false); });
    return bar;
}

QWidget *MainWindow::buildPages()
{
    auto w = new QWidget;
    w->setFixedWidth(190);
    auto v = new QVBoxLayout(w);
    v->setContentsMargins({});
    v->setSpacing(0);
    v->addWidget(pages, 1);
    auto h = new QHBoxLayout;
    h->setContentsMargins(6, 4, 6, 4);
    auto button = [&](const QString &label, const QString &icon, const std::function<void()> &run) {
        auto b = smallButton(label);
        m_icons.append({b, icon});
        if (run) connect(b, &QToolButton::clicked, this, run);
        return b;
    };
    auto add = button(tr("Insertar páginas"), "plus", nullptr);
    auto menu = new QMenu(add);
    menu->addAction(tr("Página en blanco"), this, &MainWindow::insertBlank);
    menu->addAction(tr("PDF o imágenes…"), this, &MainWindow::chooseFiles);
    add->setMenu(menu);
    add->setPopupMode(QToolButton::InstantPopup);
    add->setStyleSheet("QToolButton::menu-indicator{image:none}");
    h->addWidget(add);
    h->addWidget(button(tr("Girar página"), "rotate", [this] { canvas->finishEditing(); doc->rotatePages(pages->target(), 90); }));
    h->addWidget(button(tr("Duplicar página"), "duplicate", [this] { canvas->finishEditing(); doc->duplicatePages(pages->target()); }));
    h->addWidget(button(tr("Extraer a un PDF nuevo"), "extract", [this] { extractPages(); }));
    h->addStretch();
    h->addWidget(button(tr("Eliminar página"), "trash", [this] { deletePages(); }));
    v->addLayout(h);
    auto del = new QAction(pages);
    del->setShortcut(QKeySequence::Delete);
    del->setShortcutContext(Qt::WidgetShortcut);
    pages->addAction(del);
    connect(del, &QAction::triggered, this, &MainWindow::deletePages);
    return w;
}

// MARK: State of the controls

void MainWindow::refreshIcons()
{
    const QColor c = palette().color(QPalette::WindowText);
    for (const auto &[o, name] : m_icons) {
        const QIcon i = lineIcon(name, c);
        if (auto a = qobject_cast<QAction *>(o)) a->setIcon(i);
        else if (auto b = qobject_cast<QAbstractButton *>(o)) b->setIcon(i);
    }
    QPalette soft = palette();
    QColor text = c;
    text.setAlpha(175);
    soft.setColor(QPalette::WindowText, text);
    m_hint->setPalette(soft);
}

void MainWindow::changeEvent(QEvent *e)
{
    QMainWindow::changeEvent(e);
    if (e->type() == QEvent::PaletteChange && m_hint) refreshIcons();
}

void MainWindow::refresh()
{
    for (QAction *a : m_needDocument) a->setEnabled(doc != nullptr);
    m_shapes->setEnabled(doc != nullptr);
    m_stack->setCurrentIndex(doc ? 1 : 0);
    m_tools->setVisible(doc != nullptr);
    m_status->setVisible(doc != nullptr);
    if (!doc) return;
    m_refreshing = true;
    const Tool t = doc->tool;
    m_toolActions[t]->setChecked(true);
    m_shapes->setChecked(t >= Tool::Rectangle && t <= Tool::Arrow);
    const bool typing = doc->session.has_value();
    const auto e = typing ? std::nullopt : doc->selectedElement();
    const Figure *shape = e ? e->as<Figure>() : nullptr;
    const Ink *ink = e ? e->as<Ink>() : nullptr;
    const Highlight *mark = e ? e->as<Highlight>() : nullptr;
    const bool isText = typing || (e && e->as<TextBox>()) || (!e && t == Tool::AddText);
    const bool isMark = mark || (!e && !isText && t == Tool::Highlight);
    const bool isShape = !isText && (shape || ink || (!e && t >= Tool::Draw && t <= Tool::Arrow));
    const bool canFill = shape ? !e->isLine() : !e && (t == Tool::Rectangle || t == Tool::Ellipse);
    m_textGroup->setVisible(isText);
    m_alignGroup->setVisible(isText && !(typing && doc->session->run));
    m_markGroup->setVisible(isMark);
    m_shapeGroup->setVisible(isShape);
    m_fillGroup->setVisible(canFill);
    m_wand->setVisible(e && e->as<AssetPtr>());
    m_elementGroup->setVisible(e.has_value());
    const TextStyle s = doc->activeText();
    if (m_family->currentFont().family() != s.family) m_family->setCurrentFont(QFont(s.family));
    if (!m_size->hasFocus() || m_size->value() != s.size) m_size->setValue(s.size);
    m_bold->setChecked(s.bold);
    m_italic->setChecked(s.italic);
    m_left->setChecked(s.align & Qt::AlignLeft);
    m_center->setChecked(s.align & Qt::AlignHCenter);
    m_right->setChecked(s.align & Qt::AlignRight);
    m_textColor->setStyleSheet(swatchStyle(s.color, false, palette()));
    const QColor stroke = shape && shape->stroke.isValid() ? shape->stroke : ink ? ink->color : shape ? QColor(Qt::black) : doc->stroke, fill = shape ? shape->fill : doc->fill;
    m_strokeColor->setProperty("ink", stroke);
    m_strokeColor->setStyleSheet(swatchStyle(stroke, false, palette()));
    m_fill->setChecked(fill.isValid());
    m_fillColor->setVisible(fill.isValid());
    m_fillColor->setProperty("ink", fill);
    if (fill.isValid()) m_fillColor->setStyleSheet(swatchStyle(fill, false, palette()));
    m_width->setValue(qRound((shape ? shape->width : ink ? ink->width : doc->lineWidth) * 2));
    for (QPushButton *b : m_markers) { const QColor c = b->property("ink").value<QColor>(); b->setStyleSheet(swatchStyle(c, c == (mark ? mark->color : doc->marker), palette())); }
    if (e) m_opacity->setValue(qRound(e->opacity * 100));
    m_hint->setText(typing ? (doc->session->run ? tr("Intro para aplicar, Esc para cancelar") : tr("Haz clic fuera para terminar, Esc para cancelar")) : e ? QString() : toolHint(t));
    m_pageLabel->setText(tr("Página %1 de %2").arg(doc->currentPage + 1).arg(doc->pageCount()));
    m_lockLabel->setVisible(!doc->password.isEmpty());
    m_undo->setEnabled(typing || doc->undo.canUndo());
    m_redo->setEnabled(typing || doc->undo.canRedo());
    m_undo->setText(doc->undo.canUndo() ? tr("Deshacer %1").arg(doc->undo.undoText().toLower()) : tr("Deshacer"));
    m_redo->setText(doc->undo.canRedo() ? tr("Rehacer %1").arg(doc->undo.redoText().toLower()) : tr("Rehacer"));
    const bool any = !doc->matches.isEmpty();
    for (QPushButton *b : {m_prev, m_next, m_replace}) b->setEnabled(any);
    m_refreshing = false;
    refreshTitle();
}

void MainWindow::refreshTitle()
{
    setWindowTitle(doc ? (doc->path.isEmpty() ? tr("Sin título") : QFileInfo(doc->path).fileName()) + "[*] — Nubara PDF" : "Nubara PDF");
    setWindowModified(doc && (m_passwordChanged || !doc->undo.isClean()));
}

void MainWindow::setDocument(Document *d)
{
    doc = d;
    d->setParent(this);
    m_passwordChanged = false;
    const QString family = pdf::matchFont("Helvetica", 12).family();
    doc->textStyle.family = family;
    canvas->setDocument(d);
    pages->setDocument(d);
    connect(d, &Document::changed, this, [this](bool) { pages->refresh(); refresh(); });
    connect(d, &Document::interfaceChanged, this, &MainWindow::refresh);
    connect(&d->undo, &QUndoStack::cleanChanged, this, &MainWindow::refreshTitle);
    refresh();
    canvas->setFocus();
}

void MainWindow::fail(const QString &message) { QMessageBox::warning(this, tr("Nubara PDF"), message); }

void MainWindow::pickColor(const QColor &now, const std::function<void(QColor)> &set)
{
    const QColor c = QColorDialog::getColor(now, this, tr("Elegir color"));
    if (c.isValid()) set(c);
}

// MARK: Files

MainWindow *MainWindow::openPath(const QString &given, MainWindow *from)
{
    const QString path = QFileInfo(given).absoluteFilePath();
    for (QWidget *w : QApplication::topLevelWidgets())
        if (auto m = qobject_cast<MainWindow *>(w); m && m->doc && m->doc->path == path) { m->raise(); m->activateWindow(); return m; }
    QWidget *owner = from;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { QMessageBox::warning(owner, "Nubara PDF", tr("No se pudo abrir “%1”. %2").arg(QFileInfo(path).fileName(), f.errorString())); return nullptr; }
    const QByteArray bytes = f.readAll();
    QString password;
    std::optional<pdf::File> file;
    for (bool first = true; !file; first = false) {
        try { file = pdf::File(bytes, password.toUtf8()); }
        catch (const pdf::Error &e) {
            if (e.kind == pdf::Error::Unreadable) { QMessageBox::warning(owner, "Nubara PDF", tr("“%1” no es un PDF válido o está dañado.").arg(QFileInfo(path).fileName())); return nullptr; }
            // Respect files whose author forbids changes until the owner password is given.
            QString message = e.kind == pdf::Error::OwnerLocked ? tr("El autor no permite modificar este PDF. Escribe la contraseña de propietario para editarlo.") : tr("Este PDF está protegido. Escribe la contraseña para abrirlo.");
            if (!first && e.kind == pdf::Error::Locked) message = tr("Contraseña incorrecta.") + "\n" + message;
            bool ok = false;
            password = QInputDialog::getText(owner, tr("PDF protegido"), message, QLineEdit::Password, {}, &ok);
            if (!ok) return nullptr;
        }
    }
    auto d = new Document(*file);
    d->password = password;
    d->path = path;
    MainWindow *w = from && !from->doc ? from : new MainWindow;
    w->setDocument(d);
    w->show();
    QStringList recent = recentFiles();
    recent.removeAll(path);
    recent.prepend(path);
    QSettings().setValue("recent", recent.mid(0, 10));
    if (file->hasDigitalSignature())
        QMessageBox::information(w, tr("Este PDF tiene una firma digital"), tr("Este PDF tiene una firma digital. Si lo cambias y guardas, esa firma dejará de ser válida. Guarda una copia con otro nombre si quieres conservar el original."));
    return w;
}

QString MainWindow::startFolder() const { return doc && !doc->path.isEmpty() ? QFileInfo(doc->path).path() : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation); }

void MainWindow::newDocument()
{
    pdf::File f;
    f.insertBlankPage({595, 842}, 0);
    MainWindow *w = doc ? new MainWindow : this;
    w->setDocument(new Document(f));
    w->show();
}

void MainWindow::open()
{
    for (const QString &p : QFileDialog::getOpenFileNames(this, tr("Abrir PDF"), startFolder(), tr("Documentos PDF") + " (*.pdf)")) openPath(p, this);
}

bool MainWindow::writeTo(const QString &path)
{
    canvas->finishEditing();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QByteArray data = doc->output();
    QSaveFile f(path);
    f.setDirectWriteFallback(true);
    const bool ok = f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit();
    QApplication::restoreOverrideCursor();
    if (!ok) { fail(tr("No se pudo guardar el archivo. %1").arg(f.errorString())); return false; }
    doc->path = path;
    doc->undo.setClean();
    m_passwordChanged = false;
    refreshTitle();
    return true;
}

bool MainWindow::save() { return doc->path.isEmpty() ? saveAs() : writeTo(doc->path); }

bool MainWindow::saveAs()
{
    canvas->finishEditing();
    QString p = QFileDialog::getSaveFileName(this, tr("Guardar como"), doc->path.isEmpty() ? startFolder() + "/" + tr("Sin título") + ".pdf" : doc->path, tr("Documentos PDF") + " (*.pdf)");
    if (p.isEmpty()) return false;
    if (QFileInfo(p).suffix().isEmpty()) {
        p += ".pdf";
        if (QFile::exists(p) && QMessageBox::question(this, "Nubara PDF", tr("“%1” ya existe. ¿Quieres reemplazarlo?").arg(QFileInfo(p).fileName())) != QMessageBox::Yes) return false;
    }
    return writeTo(p);
}

bool MainWindow::confirmClose()
{
    if (!doc) return true;
    canvas->finishEditing();
    if (!isWindowModified()) return true;
    QMessageBox b(QMessageBox::Question, "Nubara PDF", tr("¿Guardar los cambios antes de cerrar?"), QMessageBox::NoButton, this);
    b.setInformativeText(tr("Si no los guardas, se perderán."));
    auto yes = b.addButton(tr("Guardar"), QMessageBox::AcceptRole), no = b.addButton(tr("No guardar"), QMessageBox::DestructiveRole);
    b.setEscapeButton(b.addButton(tr("Cancelar"), QMessageBox::RejectRole));
    b.setDefaultButton(yes);
    b.exec();
    return b.clickedButton() == no || (b.clickedButton() == yes && save());
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (!confirmClose()) { e->ignore(); return; }
    QSettings().setValue("window", saveGeometry());
    e->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent *e) { if (e->mimeData()->hasUrls()) e->acceptProposedAction(); }
void MainWindow::dropEvent(QDropEvent *e)
{
    e->acceptProposedAction();
    for (const QUrl &u : e->mimeData()->urls()) if (!u.toLocalFile().isEmpty()) openPath(u.toLocalFile(), this);
}

void MainWindow::print()
{
    canvas->finishEditing();
    QPrinter printer(QPrinter::HighResolution);
    printer.setDocName(doc->path.isEmpty() ? tr("Sin título") : QFileInfo(doc->path).completeBaseName());
    QPrintDialog dialog(&printer, this);
    dialog.setMinMax(1, doc->pageCount());
    dialog.setOption(QAbstractPrintDialog::PrintPageRange);
    if (dialog.exec() != QDialog::Accepted) return;
    const int from = printer.fromPage() ? printer.fromPage() - 1 : 0, to = printer.toPage() ? std::min(printer.toPage(), doc->pageCount()) : doc->pageCount();
    Document flat(doc->baked());
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QPainter p;
    for (int i = from; i < to; ++i) {
        const QSizeF size = flat.geometry(i, 1).size();
        printer.setPageOrientation(size.width() > size.height() ? QPageLayout::Landscape : QPageLayout::Portrait);
        if (i == from) { if (!p.begin(&printer)) { QApplication::restoreOverrideCursor(); fail(tr("No se pudo imprimir.")); return; } } else printer.newPage();
        const QRectF area = printer.pageRect(QPrinter::DevicePixel);
        const QSizeF fit = size.scaled(area.size(), Qt::KeepAspectRatio);
        const QImage img = flat.render(i, std::min(fit.width(), size.width() * 300 / 72 * std::max(1.0, fit.width() / size.width() * 72 / printer.resolution())) / size.width());
        p.drawImage(QRectF(QPointF((area.width() - fit.width()) / 2, (area.height() - fit.height()) / 2), fit), img);
    }
    p.end();
    QApplication::restoreOverrideCursor();
}

void MainWindow::setPassword(const QString &password)
{
    if (password == doc->password) return;
    doc->password = password;
    m_passwordChanged = true;
    refresh();
}

void MainWindow::askPassword()
{
    QDialog d(this);
    d.setWindowTitle(tr("Proteger con contraseña"));
    auto v = new QVBoxLayout(&d);
    auto info = new QLabel(tr("Se pedirá al abrir el archivo guardado. Déjala vacía para guardar sin contraseña. Si la olvidas, no se puede recuperar."));
    info->setWordWrap(true);
    auto one = new QLineEdit, two = new QLineEdit;
    one->setPlaceholderText(tr("Contraseña nueva"));
    two->setPlaceholderText(tr("Repite la contraseña"));
    auto error = new QLabel(tr("Las contraseñas no coinciden."));
    error->setStyleSheet("color:#d03030");
    error->hide();
    auto box = new QDialogButtonBox;
    auto ok = box->addButton(tr("Aplicar"), QDialogButtonBox::AcceptRole);
    box->addButton(tr("Cancelar"), QDialogButtonBox::RejectRole);
    ok->setDefault(true);
    for (QLineEdit *l : {one, two}) l->setEchoMode(QLineEdit::Password);
    for (QWidget *w : std::initializer_list<QWidget *>{info, one, two, error, box}) v->addWidget(w);
    connect(box, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    connect(box, &QDialogButtonBox::accepted, &d, [&] { if (one->text() == two->text()) d.accept(); else error->show(); });
    if (d.exec() == QDialog::Accepted) setPassword(one->text());
}

// MARK: Content and pages

void MainWindow::chooseImages()
{
    for (const QString &p : QFileDialog::getOpenFileNames(this, tr("Elige una o varias imágenes para colocarlas en la página"), {}, tr("Imágenes") + " (" + imagePatterns + ")")) {
        QFile f(p);
        canvas->placeImage(f.open(QIODevice::ReadOnly) ? ImageAsset::fromData(f.readAll()) : nullptr);
    }
}

void MainWindow::sign()
{
    canvas->finishEditing();
    SignatureDialog d(this);
    if (d.exec() == QDialog::Accepted && d.chosen()) canvas->placeImage(d.chosen(), 170, -1, {}, tr("Firmar"));
}

void MainWindow::insertBlank()
{
    canvas->finishEditing();
    const int at = *pages->target().rbegin() + 1;
    doc->insertBlank(at);
    canvas->goTo(at);
}

void MainWindow::chooseFiles()
{
    insertFiles(QFileDialog::getOpenFileNames(this, tr("Elige los PDF o imágenes que quieras insertar como páginas"), startFolder(), tr("PDF e imágenes") + " (*.pdf " + imagePatterns + ")"), *pages->target().rbegin() + 1);
}

void MainWindow::insertFiles(const QStringList &paths, int at)
{
    canvas->finishEditing();
    QList<pdf::File> parts;
    for (const QString &path : paths) {
        const QString name = QFileInfo(path).fileName();
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) { fail(tr("No se pudo abrir “%1”. %2").arg(name, f.errorString())); continue; }
        const QByteArray d = f.readAll();
        if (d.left(1024).contains("%PDF-")) {
            try { parts.append(pdf::File(d)); }
            catch (const pdf::Error &e) { fail(e.kind == pdf::Error::Unreadable ? tr("No se pudo insertar “%1”: está dañado.").arg(name) : tr("No se pudo insertar “%1”: está protegido con contraseña.").arg(name)); }
        } else if (const AssetPtr a = ImageAsset::fromData(d)) parts.append(pageFromImage(*a));
        else fail(tr("“%1” no es un PDF ni una imagen.").arg(name));
    }
    if (parts.isEmpty()) return;
    doc->insertFiles(parts, at);
    canvas->goTo(at);
}

void MainWindow::extractPages()
{
    canvas->finishEditing();
    QString p = QFileDialog::getSaveFileName(this, tr("Extraer páginas"), startFolder() + "/" + tr("Páginas extraídas") + ".pdf", tr("Documentos PDF") + " (*.pdf)");
    if (p.isEmpty()) return;
    QSaveFile f(p);
    f.setDirectWriteFallback(true);
    const QByteArray d = doc->baked().extracting(pages->target()).data();
    if (!f.open(QIODevice::WriteOnly) || f.write(d) != d.size() || !f.commit()) fail(tr("No se pudo guardar el archivo. %1").arg(f.errorString()));
}

void MainWindow::exportImages()
{
    canvas->finishEditing();
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Carpeta donde guardar cada página seleccionada como PNG"), startFolder());
    if (folder.isEmpty()) return;
    Document flat(doc->baked());
    for (int i : pages->target()) {
        QString path = folder + "/" + tr("Página %1").arg(i + 1) + ".png";
        for (int n = 2; QFile::exists(path); ++n) path = folder + "/" + tr("Página %1").arg(i + 1) + QString(" (%1).png").arg(n);
        if (!flat.render(i, 200 / 72.0).save(path)) { fail(tr("No se pudo guardar “%1”.").arg(QDir::toNativeSeparators(path))); return; }
    }
}

void MainWindow::deletePages()
{
    canvas->finishEditing();
    const pdf::Indices set = pages->target();
    if (int(set.size()) >= doc->pageCount()) { fail(tr("Un PDF necesita al menos una página. No se pueden eliminar todas.")); return; }
    doc->deletePages(set);
}

void MainWindow::editCommand(const char *slot, const std::function<void()> &otherwise)
{
    QWidget *f = QApplication::focusWidget();
    if (qobject_cast<QTextEdit *>(f) || qobject_cast<QLineEdit *>(f)) QMetaObject::invokeMethod(f, slot);
    else { canvas->finishEditing(); otherwise(); }
}

// MARK: Find

void MainWindow::showFind(bool on)
{
    canvas->finishEditing();
    m_find->setVisible(on);
    m_findAction->setChecked(on);
    if (on) { findText->setFocus(); findText->selectAll(); search(); }
    else { doc->search({}); canvas->viewport()->update(); refresh(); canvas->setFocus(); }
}

void MainWindow::search()
{
    doc->search(findText->text());
    step(0);
    if (doc->matches.isEmpty()) { findStatus->setText(findText->text().isEmpty() ? QString() : tr("Sin resultados")); canvas->viewport()->update(); }
    refresh();
}

void MainWindow::step(int d)
{
    const int n = int(doc->matches.size());
    if (!n) return;
    doc->matchIndex = (doc->matchIndex + d + n) % n;
    findStatus->setText(tr("%1 de %2").arg(doc->matchIndex + 1).arg(n));
    canvas->goTo(doc->matches[doc->matchIndex].page, doc->matches[doc->matchIndex].rect);
}

void MainWindow::replaceAll()
{
    canvas->finishEditing();
    const int n = doc->replaceAll(findText->text(), replaceText->text());
    findStatus->setText(n == 0 ? tr("Sin coincidencias.") : n == 1 ? tr("Reemplazado en 1 línea.") : tr("Reemplazado en %1 líneas.").arg(n));
}
