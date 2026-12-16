#include "signature.h"
#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFontDatabase>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPdfWriter>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>
#include <functional>

namespace SignatureStore {
static QDir folder() { return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Firmas"); }

QList<Item> items()
{
    QList<Item> out;
    for (const QFileInfo &i : folder().entryInfoList({"*.png", "*.pdf"}, QDir::Files, QDir::Name | QDir::Reversed)) {
        QFile f(i.filePath());
        if (f.open(QIODevice::ReadOnly)) if (const AssetPtr a = ImageAsset::fromData(f.readAll())) out.append({i.filePath(), a});
    }
    return out;
}

QString save(const ImageAsset &a)
{
    // Only this user can read them.
    const QDir d = folder();
    if (!d.mkpath(".")) return QObject::tr("No se pudo crear la carpeta %1.").arg(QDir::toNativeSeparators(d.path()));
    QFile::setPermissions(d.path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QSaveFile f(d.filePath(QString::number(QDateTime::currentMSecsSinceEpoch()) + (a.isPdf() ? ".pdf" : ".png")));
    if (!f.open(QIODevice::WriteOnly)) return f.errorString();
    f.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    if (a.isPdf()) f.write(a.pdf); else a.image.save(&f, "PNG");
    return f.commit() ? QString() : f.errorString();
}

void remove(const QString &path) { QFile::remove(path); }
}

static AssetPtr vectorAsset(QSizeF size, const std::function<void(QPainter &)> &draw)
{
    QBuffer b;
    b.open(QIODevice::WriteOnly);
    QPdfWriter w(&b);
    w.setResolution(1200);
    w.setPageSize(QPageSize(QSizeF(std::ceil(size.width()), std::ceil(size.height())), QPageSize::Point, {}, QPageSize::ExactMatch));
    w.setPageMargins({});
    QPainter p(&w);
    p.scale(1200 / 72.0, 1200 / 72.0);
    draw(p);
    p.end();
    return ImageAsset::fromData(b.data());
}

// MARK: Pad

SignaturePad::SignaturePad(QWidget *parent) : QWidget(parent)
{
    setCursor(Qt::CrossCursor);
    setAccessibleName(tr("Zona para dibujar la firma"));
}
void SignaturePad::draw(QPainter &p) const
{
    p.setRenderHint(QPainter::Antialiasing);
    for (const auto &s : strokes) p.strokePath(smoothPath(s), QPen(color, 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
}
void SignaturePad::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QColor(200, 200, 200));
    p.setBrush(Qt::white);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
    p.drawLine(24, height() - 44, width() - 24, height() - 44);
    draw(p);
}
void SignaturePad::mousePressEvent(QMouseEvent *e) { strokes.append({e->position()}); update(); }
void SignaturePad::mouseMoveEvent(QMouseEvent *e) { if (!strokes.isEmpty()) { strokes.last().append(e->position()); update(); } }
void SignaturePad::mouseReleaseEvent(QMouseEvent *) { emit changed(); }

// MARK: Dialog

QString swatchStyle(const QColor &c, bool selected, const QPalette &p)
{
    return QString("QPushButton{background:%1;border:%2px solid %3;border-radius:11px;min-width:%4px;max-width:%4px;min-height:%4px;max-height:%4px;padding:0}")
        .arg(c.name()).arg(selected ? 3 : 1).arg(selected ? p.color(QPalette::Highlight).name() : "#999").arg(selected ? 16 : 20);
}

QPixmap previewPixmap(const ImageAsset &a, QSize size, double ratio)
{
    QPixmap m(size * ratio);
    m.setDevicePixelRatio(ratio);
    m.fill(Qt::white);
    QPainter p(&m);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QSizeF s = a.size.scaled(size - QSize(12, 12), Qt::KeepAspectRatio);
    p.drawImage(QRectF(QPointF((size.width() - s.width()) / 2, (size.height() - s.height()) / 2), s), a.image);
    return m;
}

SignatureDialog::SignatureDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Firmar"));
    setAcceptDrops(true);
    setMinimumWidth(580);
    auto all = new QVBoxLayout(this);

    m_saved = new QWidget;
    auto savedBox = new QVBoxLayout(m_saved);
    savedBox->setContentsMargins({});
    savedBox->addWidget(new QLabel("<b>" + tr("Firmas guardadas") + "</b>"));
    auto scroll = new QScrollArea;
    auto inner = new QWidget;
    m_savedRow = new QHBoxLayout(inner);
    m_savedRow->setContentsMargins(0, 0, 0, 0);
    scroll->setWidget(inner);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setFixedHeight(88);
    savedBox->addWidget(scroll);
    all->addWidget(m_saved);

    m_tabs = new QTabBar;
    m_tabs->setExpanding(false);
    m_tabs->setDrawBase(false);
    for (const QString &t : {tr("Dibujar"), tr("Escribir"), tr("Desde imagen")}) m_tabs->addTab(t);
    all->addWidget(m_tabs);
    m_stack = new QStackedWidget;
    m_stack->setFixedHeight(200);
    all->addWidget(m_stack);

    m_pad = new SignaturePad;
    m_pad->color = m_color;
    m_stack->addWidget(m_pad);

    auto typing = new QWidget;
    auto tl = new QVBoxLayout(typing);
    tl->setContentsMargins({});
    auto row = new QHBoxLayout;
    m_name = new QLineEdit;
    m_name->setPlaceholderText(tr("Tu nombre"));
    m_name->setAccessibleName(tr("Tu nombre"));
    m_font = new QComboBox;
    m_font->setAccessibleName(tr("Estilo"));
    const QStringList installed = QFontDatabase::families();
    for (const char *f : {"Segoe Script", "Ink Free", "Lucida Handwriting", "Brush Script MT", "Segoe Print", "Dancing Script", "Great Vibes", "Z003", "URW Chancery L", "TeX Gyre Chorus", "Apple Chancery", "Snell Roundhand"})
        if (installed.contains(f)) m_font->addItem(f);
    for (const char *f : {"Liberation Serif", "Times New Roman", "DejaVu Serif"}) if (m_font->count() < 2 && installed.contains(f)) m_font->addItem(tr("%1 cursiva").arg(f), f);
    if (!m_font->count()) m_font->addItem(QApplication::font().family());
    row->addWidget(m_name, 1);
    row->addWidget(m_font);
    tl->addLayout(row);
    m_typed = new QLabel;
    m_typed->setAlignment(Qt::AlignCenter);
    tl->addWidget(m_typed, 1);
    m_stack->addWidget(typing);

    auto photo = new QWidget;
    auto pl = new QVBoxLayout(photo);
    pl->setContentsMargins({});
    m_photo = new QLabel;
    m_photo->setAlignment(Qt::AlignCenter);
    pl->addWidget(m_photo, 1);
    auto row2 = new QHBoxLayout;
    m_clean = new QCheckBox(tr("Quitar el fondo del papel"));
    m_clean->setChecked(true);
    auto pick = new QPushButton(tr("Elegir imagen…"));
    row2->addWidget(m_clean);
    row2->addStretch();
    row2->addWidget(pick);
    pl->addLayout(row2);
    m_stack->addWidget(photo);

    auto tools = new QHBoxLayout;
    m_inks = new QWidget;
    auto inks = new QHBoxLayout(m_inks);
    inks->setContentsMargins({});
    inks->addWidget(new QLabel(tr("Tinta")));
    const QList<std::pair<QColor, QString>> colors{{Qt::black, tr("Tinta negra")}, {QColor(13, 26, 115), tr("Tinta azul oscuro")}, {QColor(26, 77, 204), tr("Tinta azul")}};
    for (const auto &[c, name] : colors) {
        auto b = new QPushButton;
        b->setProperty("ink", c);
        b->setAccessibleName(name);
        b->setToolTip(name);
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, [this, c = c] { setColor(c); });
        m_swatches.append(b);
        inks->addWidget(b);
    }
    tools->addWidget(m_inks);
    m_clear = new QPushButton(tr("Borrar trazo"));
    tools->addWidget(m_clear);
    tools->addStretch();
    m_keep = new QCheckBox(tr("Guardar para usarla otra vez"));
    m_keep->setChecked(true);
    tools->addWidget(m_keep);
    all->addLayout(tools);

    m_error = new QLabel;
    m_error->setStyleSheet("color:#d03030");
    m_error->setWordWrap(true);
    m_error->hide();
    all->addWidget(m_error);

    auto end = new QHBoxLayout;
    auto note = new QLabel(tr("Es una firma visual, no un certificado digital."));
    end->addWidget(note);
    end->addStretch();
    auto cancel = new QPushButton(tr("Cancelar"));
    m_place = new QPushButton(tr("Colocar firma"));
    m_place->setDefault(true);
    end->addWidget(cancel);
    end->addWidget(m_place);
    all->addLayout(end);

    for (QPushButton *b : {pick, m_clear, cancel}) b->setAutoDefault(false);
    connect(m_tabs, &QTabBar::currentChanged, this, [this] { refresh(); });
    connect(m_pad, &SignaturePad::changed, this, &SignatureDialog::refresh);
    connect(m_name, &QLineEdit::textChanged, this, &SignatureDialog::refresh);
    connect(m_font, &QComboBox::currentIndexChanged, this, &SignatureDialog::refresh);
    connect(m_clean, &QCheckBox::toggled, this, &SignatureDialog::refresh);
    connect(pick, &QPushButton::clicked, this, &SignatureDialog::pickImage);
    connect(m_clear, &QPushButton::clicked, this, [this] { m_pad->strokes.clear(); m_pad->update(); refresh(); });
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_place, &QPushButton::clicked, this, &SignatureDialog::place);
    listSaved();
    setColor(m_color);
}

void SignatureDialog::setMode(int mode) { m_tabs->setCurrentIndex(mode); }

void SignatureDialog::listSaved()
{
    while (QLayoutItem *i = m_savedRow->takeAt(0)) { delete i->widget(); delete i; }
    const auto list = SignatureStore::items();
    for (const auto &item : list) {
        auto b = new QToolButton;
        b->setIcon(previewPixmap(*item.asset, {140, 64}, devicePixelRatioF()));
        b->setIconSize({140, 64});
        b->setToolTip(tr("Colocar esta firma en la página"));
        b->setAccessibleName(tr("Colocar firma guardada"));
        connect(b, &QToolButton::clicked, this, [this, a = item.asset] { m_chosen = a; accept(); });
        auto x = new QToolButton(b);
        x->setText("✕");
        x->setToolTip(tr("Borrar firma guardada"));
        x->setAccessibleName(tr("Borrar firma guardada"));
        x->setGeometry(128, 3, 20, 20);
        connect(x, &QToolButton::clicked, this, [this, path = item.path] { SignatureStore::remove(path); QMetaObject::invokeMethod(this, &SignatureDialog::listSaved, Qt::QueuedConnection); });
        m_savedRow->addWidget(b);
    }
    m_savedRow->addStretch();
    m_saved->setVisible(!list.isEmpty());
}

void SignatureDialog::setColor(const QColor &c)
{
    m_color = c;
    m_pad->color = c;
    m_pad->update();
    for (QPushButton *b : m_swatches) { const QColor ink = b->property("ink").value<QColor>(); b->setStyleSheet(swatchStyle(ink, ink == c, palette())); }
    refresh();
}

AssetPtr SignatureDialog::result() const
{
    const int mode = m_tabs->currentIndex();
    if (mode == 2) return m_clean->isChecked() ? m_cleaned : m_picture;
    if (mode == 0) {
        QRectF r;
        bool any = false;
        for (const auto &s : m_pad->strokes) for (QPointF q : s) {
            if (!any) r = QRectF(q, QSizeF());
            any = true;
            r = QRectF(QPointF(std::min(r.left(), q.x()), std::min(r.top(), q.y())), QPointF(std::max(r.right(), q.x()), std::max(r.bottom(), q.y())));
        }
        if (!any) return nullptr;
        return vectorAsset(r.size() + QSizeF(8, 8), [&](QPainter &p) { p.translate(QPointF(4, 4) - r.topLeft()); m_pad->draw(p); });
    }
    const QString name = m_name->text().trimmed();
    if (name.isEmpty()) return nullptr;
    TextStyle style;
    const QString plain = m_font->currentData().toString();
    style.family = plain.isEmpty() ? m_font->currentText() : plain;
    style.italic = !plain.isEmpty();
    style.size = 48;
    style.color = m_color;
    const TextBox box{name, style, true, {}};
    const QSizeF s = box.fit(0);
    // Script fonts draw outside their own box.
    return vectorAsset(s + QSizeF(36, 20), [&](QPainter &p) { box.draw(p, QRectF(QPointF(14, 10), s)); });
}

void SignatureDialog::refresh()
{
    const int mode = m_tabs->currentIndex();
    m_stack->setCurrentIndex(mode);
    m_inks->setVisible(mode < 2);
    m_clear->setVisible(mode == 0);
    m_clear->setEnabled(!m_pad->strokes.isEmpty());
    m_clean->setVisible(m_picture != nullptr);
    const AssetPtr r = result();
    m_place->setEnabled(r != nullptr);
    const QSize area(520, 150);
    if (mode == 1) { if (r) m_typed->setPixmap(previewPixmap(*r, area, devicePixelRatioF())); else m_typed->setText(tr("Escribe tu nombre para ver la firma")); }
    if (mode == 2) {
        if (r) m_photo->setPixmap(previewPixmap(*r, area, devicePixelRatioF()));
        else m_photo->setText(m_picture ? tr("No se encontró ningún trazo en la imagen.") : tr("Elige o arrastra una foto de tu firma.\nEl papel se vuelve transparente."));
    }
}

void SignatureDialog::pickImage()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Elige una foto de tu firma"), QStandardPaths::writableLocation(QStandardPaths::PicturesLocation), tr("Imágenes") + " (*.png *.jpg *.jpeg *.webp *.bmp *.gif *.tif *.tiff)");
    if (!path.isEmpty()) load(path);
}

bool SignatureDialog::load(const QString &path)
{
    QFile f(path);
    const AssetPtr a = f.open(QIODevice::ReadOnly) ? ImageAsset::fromData(f.readAll()) : nullptr;
    m_error->setVisible(!a);
    if (!a) { m_error->setText(tr("No se pudo abrir esa imagen.")); return false; }
    m_picture = a;
    m_cleaned = removeBackground(a->image);
    setMode(2);
    refresh();
    return true;
}

void SignatureDialog::dragEnterEvent(QDragEnterEvent *e) { if (e->mimeData()->hasUrls()) e->acceptProposedAction(); }
void SignatureDialog::dropEvent(QDropEvent *e) { if (!e->mimeData()->urls().isEmpty()) load(e->mimeData()->urls().first().toLocalFile()); }

void SignatureDialog::place()
{
    const AssetPtr r = result();
    if (!r) return;
    if (m_keep->isChecked()) {
        if (const QString error = SignatureStore::save(*r); !error.isEmpty()) { m_error->setText(tr("No se pudo guardar la firma: %1").arg(error)); m_error->show(); return; }
    }
    m_chosen = r;
    accept();
}
