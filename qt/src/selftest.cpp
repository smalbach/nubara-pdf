// `editorpdf --selftest in.pdf image.png folder` drives the real window with synthetic events. Used by the automatic builds.
#include "mainwindow.h"
#include "render.h"
#include "signature.h"
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QPdfSelection>
#include <QElapsedTimer>
#include <QSettings>
#include <QMessageBox>
#include <QStandardPaths>
#include <QTimer>
#include <cstdio>
#include <cstdlib>

static int failures = 0;
static void check(bool ok, const QString &what)
{
    failures += !ok;
    std::printf("%s %s\n", ok ? "OK   " : "FAIL ", what.toUtf8().constData());
    std::fflush(stdout);
}
static void wait(int ms = 250)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

int selfTest(const QStringList &a)
{
    if (a.size() < 5) return 2;
    // Never touch the settings or signatures of the person running it.
    QApplication::setApplicationName("EditorPDF-selftest");
    QSettings().clear();
    QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).removeRecursively();
    const QString pdf = a[2], image = a[3];
    const QDir out(a[4]);
    out.mkpath(".");
    // An unexpected dialog would wait for an answer forever.
    QTimer::singleShot(180000, qApp, [] {
        auto box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        check(false, "tiempo agotado" + (box ? ": " + box->text() : QString()));
        std::_Exit(1);
    });

    auto empty = new MainWindow;
    empty->show();
    wait();
    empty->grab().save(out.filePath("0-inicio.png"));
    MainWindow *w = MainWindow::openPath(pdf, empty);
    if (!w) { check(false, "abrir"); return 1; }
    w->resize(1180, 900);
    wait(800);
    Document *m = w->doc;
    Canvas *c = w->canvas;
    auto shot = [&](const QString &n) { wait(500); w->grab().save(out.filePath(n + ".png")); };
    auto send = [&](QEvent::Type t, QPointF p, Qt::MouseButton b, Qt::MouseButtons bs) {
        QWidget *v = c->viewport();
        QMouseEvent e(t, p, v->mapToGlobal(p), b, bs, Qt::NoModifier);
        QApplication::sendEvent(v, &e);
    };
    auto click = [&](QPointF p, int page = 0, bool twice = false) {
        const QPointF q = c->toWidget(page, p);
        send(QEvent::MouseButtonPress, q, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, q, Qt::LeftButton, Qt::NoButton);
        if (twice) { send(QEvent::MouseButtonDblClick, q, Qt::LeftButton, Qt::LeftButton); send(QEvent::MouseButtonRelease, q, Qt::LeftButton, Qt::NoButton); }
    };
    auto drag = [&](QPointF p, QPointF q, int page = 0) {
        send(QEvent::MouseButtonPress, c->toWidget(page, p), Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 5; ++i) send(QEvent::MouseMove, c->toWidget(page, p + (q - p) * i / 5), Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, c->toWidget(page, q), Qt::LeftButton, Qt::NoButton);
    };
    struct Saved { QBuffer b; QPdfDocument d; };
    auto reopen = [&](const QByteArray &data) { auto s = std::make_shared<Saved>(); s->b.setData(data); s->b.open(QIODevice::ReadOnly); s->d.load(&s->b); return s; };
    auto text = [&](int page = 0) { return reopen(m->output())->d.getAllText(page).text(); };
    auto editor = [&] { return qobject_cast<InlineEditor *>(c->editor()); };
    auto type = [&](const QString &s) { if (editor()) { editor()->selectAll(); editor()->insertPlainText(s); } };
    auto key = [&](QWidget *t, int k, Qt::KeyboardModifiers mod = Qt::NoModifier) { QKeyEvent e(QEvent::KeyPress, k, mod, k == Qt::Key_Return ? "\r" : ""); if (t) QApplication::sendEvent(t, &e); };

    shot("1-abierto");
    m->setTool(Tool::EditText);
    click({120, 644});
    check(editor() && editor()->toPlainText() == "Importe total: 1.250,00 EUR", "clic abre editor: " + (editor() ? editor()->toPlainText() : "nada"));
    shot("2-editando");
    type("Importe total: 2.500,00 EUR");
    key(editor(), Qt::Key_Return);
    check(!editor(), "editor cerrado");
    check(text().contains("2.500,00") && !text().contains("1.250,00"), "texto cambiado");
    check(m->elements(0).isEmpty(), "con la fuente original");
    click({100, 664});
    type("Cliente: Ñandú & Wagner GmbH");
    click({500, 200});
    check(text().contains("Ñandú & Wagner") && !text().contains("Andina"), "texto con letras que la fuente no trae");

    m->setTool(Tool::AddText);
    click({330, 340});
    type("Texto nuevo\nsegunda línea");
    m->setText([](TextStyle &s) { s.bold = true; s.color = QColor(204, 0, 0); s.size = 16; });
    shot("3-texto-nuevo");
    m->setTool(Tool::Select);
    check(text().contains("segunda línea"), "texto añadido");

    m->setTool(Tool::Highlight);
    drag({70, 575}, {400, 560});
    m->setTool(Tool::Arrow);
    drag({450, 480}, {300, 400});
    QFile f(image);
    check(f.open(QIODevice::ReadOnly), "imagen");
    const AssetPtr photo = ImageAsset::fromData(f.readAll());
    c->placeImage(removeBackground(photo->image), 0, 0, QPointF(160, 340));
    check((*m->selectedElement()->as<AssetPtr>())->size.width() < photo->size.width(), "fondo de firma recortado");
    const QPointF before = m->selectedElement()->center;
    drag(before, before + QPointF(20, -10));
    check(std::abs(m->selectedElement()->center.x() - before.x() - 20) < 1.5, "firma movida");
    const Element e = *m->selectedElement();
    drag(e.center + QPointF(e.size.width() / 2, e.size.height() / 2), e.center);
    check(m->selectedElement()->size.width() < e.size.width() * 0.6, "firma reducida");
    shot("4-firma");
    c->copy();
    c->paste();
    check(m->selectedElement() && m->selected != e.id, "copiar y pegar");
    key(c, Qt::Key_Delete);

    click({90, 760});
    drag({90, 760}, {480, 700});
    check(m->content(0).images.isEmpty() && m->selectedElement(), "imagen original movida");
    m->setTool(Tool::Redact);
    drag({55, 615}, {280, 632});
    check(!text().contains("12 de enero"), "censura elimina el texto");
    m->setTool(Tool::Select);
    shot("5-movida-censura");

    w->pages->choose({0});
    m->rotatePages(w->pages->target(), 90);
    shot("6-girada");
    m->setTool(Tool::AddText);
    click({350, 250});
    type("Derecho");
    m->setTool(Tool::Select);
    shot("7-girada-texto");
    m->movePages({0}, 3);
    check(m->elements(2).size() > 3, "objetos siguen a su página");
    m->deletePages({0});
    check(m->pageCount() == 3, "página eliminada");
    m->insertBlank(1);
    w->insertFiles({pdf, image}, 1);
    check(m->pageCount() == 9, QString("páginas insertadas: %1").arg(m->pageCount()));
    w->showFind(true);
    w->findText->setText("proveedor");
    check(m->matches.size() == 56, QString("búsqueda: %1").arg(m->matches.size()));
    w->replaceText->setText("prestador");
    w->replaceAll();
    check(m->matches.isEmpty(), "reemplazar todo: " + w->findStatus->text());
    shot("8-buscar");
    w->showFind(false);

    const QString saved = out.filePath("salida.pdf");
    check(w->writeTo(saved) && !w->isWindowModified(), "guardar");
    QFile s(saved);
    check(s.open(QIODevice::ReadOnly), "leer lo guardado");
    const QByteArray bytes = s.readAll();
    s.close(); // Windows does not replace a file that is open.
    const auto again = reopen(bytes);
    check(again->d.pageCount() == 9, "guardado reabre");
    Document check2{pdf::File(bytes)};
    for (int i = 0; i < again->d.pageCount(); ++i) if (again->d.getAllText(i).text().contains("segunda")) check2.render(i, 1.5).save(out.filePath("9-guardada.png"));
    w->setPassword("x");
    check(reopen(m->output())->d.error() == QPdfDocument::Error::IncorrectPassword && w->isWindowModified(), "contraseña aplicada");
    w->setPassword({});

    m->undo.undo();
    m->search("proveedor");
    check(m->matches.size() == 56 && m->pageCount() == 9, "deshacer solo el último cambio");
    m->undo.redo();
    int n = 0;
    while (m->undo.canUndo() && n < 200) { m->undo.undo(); ++n; }
    bool clean = true;
    for (int i = 0; i < m->pageCount(); ++i) clean &= m->elements(i).isEmpty();
    check(m->pageCount() == 4 && text().contains("1.250,00") && n >= 12 && clean, QString("deshacer todo (%1)").arg(n));
    while (m->undo.canRedo()) m->undo.redo();
    check(m->pageCount() == 9, "rehacer todo");

    SignatureDialog d(w);
    d.show();
    d.pad()->strokes = {{{60, 120}, {100, 40}, {120, 130}, {160, 60}, {200, 110}, {300, 90}}};
    emit d.pad()->changed();
    wait();
    d.grab().save(out.filePath("10-firmar.png"));
    d.load(image);
    wait();
    d.grab().save(out.filePath("11-firmar-foto.png"));
    d.place();
    check(d.chosen() && SignatureStore::items().size() == 1, "firma guardada");
    c->placeImage(d.chosen(), 170);
    check(m->selectedElement() && std::abs(m->selectedElement()->size.width() - 170) < 1, "firma colocada");
    QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).removeRecursively();
    // Saving leaves nothing to ask about when closing.
    check(w->writeTo(saved), "guardar encima");
    w->close();
    std::printf(failures ? "%d failures\n" : "self-test passed\n", failures);
    return failures ? 1 : 0;
}
