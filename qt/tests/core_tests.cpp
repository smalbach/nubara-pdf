#include "pdffont.h"
#include "render.h"
#include <QDir>
#include <QGuiApplication>
#include <QPainter>
#include <QPdfSelection>
#include <QPdfWriter>
#include <cstdio>
#include <functional>

using namespace pdf;

#ifdef Q_OS_WIN
static const char *const Sans = "Arial", *const Serif = "Times New Roman", *const SerifTag = "Times";
#else
static const char *const Sans = "Liberation Sans", *const Serif = "Liberation Serif", *const SerifTag = "Serif";
#endif

static int failures = 0;
#define CHECK(x) do { if (!(x)) { ++failures; std::printf("FAIL %s:%d  %s\n", __func__, __LINE__, #x); } } while (0)

/// Pages of 400 x 300 pt. Coordinates in `draw` have the origin at the top left.
static QByteArray makePdf(int pages, const std::function<void(int, QPainter &)> &draw)
{
    QBuffer b;
    b.open(QIODevice::WriteOnly);
    QPdfWriter w(&b);
    w.setResolution(72);
    w.setPageSize(QPageSize(QSizeF(400, 300), QPageSize::Point, {}, QPageSize::ExactMatch));
    w.setPageMargins({});
    QPainter p(&w);
    for (int i = 0; i < pages; ++i) { if (i) w.newPage(); draw(i, p); }
    p.end();
    return b.data();
}

static void text(QPainter &p, double x, double yFromBottom, const QString &s, const char *family = Sans, int size = 14)
{
    QFont f(family);
    f.setPixelSize(size);
    p.setFont(f);
    p.drawText(QPointF(x, 300 - yFromBottom), s);
}

struct Doc {
    QBuffer buffer;
    QPdfDocument doc;
    QPdfDocument::Error error;
    explicit Doc(const QByteArray &d, const QString &pw = {}) { buffer.setData(d); buffer.open(QIODevice::ReadOnly); if (!pw.isEmpty()) doc.setPassword(pw); doc.load(&buffer); error = doc.error(); }
    QString text(int page = 0) { return doc.getAllText(page).text(); }
};
// Qt itself writes spaces as tabs in the source documents.
static QString str(const File &f, int page = 0) { return Doc(f.data()).text(page).replace('\t', ' '); }
static QColor pixel(const File &f, double x, double yFromBottom)
{
    QImage img(400, 300, QImage::Format_RGB32);
    img.fill(Qt::white);
    QPainter p(&img);
    p.drawImage(0, 0, renderFirstPage(f.data(), {400, 300}));
    p.end();
    return img.pixelColor(int(x), 300 - int(yFromBottom));
}
static QImage red() { QImage i(50, 50, QImage::Format_RGB32); i.fill(Qt::red); return i; }
static TextRun find(const File &f, const QString &prefix)
{
    for (const TextRun &r : f.content(0).runs) if (r.text.startsWith(prefix)) return r;
    ++failures;
    std::printf("FAIL no run '%s' in: %s\n", qPrintable(prefix), [&] { QString s; for (const TextRun &r : f.content(0).runs) s += '[' + r.text + ']'; return s.toUtf8(); }().constData());
    return {};
}

static void runs()
{
    File f(makePdf(1, [](int, QPainter &p) { p.setPen(Qt::red); text(p, 50, 200, "Factura número 123", Serif, 18); text(p, 300, 200, "Total"); }));
    const TextRun r = find(f, "Factura");
    CHECK(r.text == "Factura número 123");
    CHECK(std::abs(r.fontSize - 18) < 0.1 && r.fontName.contains(SerifTag) && r.color == QColor(Qt::red));
    CHECK(std::abs(r.baseline.x() - 50) < 1 && std::abs(r.baseline.y() - 200) < 0.6);
    CHECK(find(f, "Total").text == "Total");
}

static void edit()
{
    File f(makePdf(1, [](int, QPainter &p) { text(p, 50, 200, "Total 1200 pesos"); text(p, 50, 100, "3456789 Secreto"); }));
    const TextRun r = find(f, "Total");
    CHECK(f.replaceText(r, "Total 98700 pesos", 0));
    CHECK(str(f).contains("Total 98700 pesos") && str(f).contains("3456789") && !str(f).contains("1200"));
    const TextRun after = find(f, "Total");
    CHECK(std::abs(after.baseline.x() - r.baseline.x()) < 0.01 && after.fontName == r.fontName);
    const QByteArray before = f.data();
    CHECK(!f.replaceText(after, "Ñandú", 0));
    CHECK(f.data() == before);
    f.removeText({find(f, "3456789")}, 0);
    CHECK(!str(f).contains("Secreto") && str(f).contains("pesos"));
}

static void pages()
{
    File f(makePdf(5, [](int i, QPainter &p) { text(p, 50, 200, QString("Page %1").arg(i)); }));
    auto order = [&] { Doc d(f.data()); QString s; for (int i = 0; i < d.doc.pageCount(); ++i) s += d.text(i).trimmed().right(1) + ' '; return s.trimmed(); };
    f.deletePages({1});
    CHECK(order() == "0 2 3 4");
    f.movePages({0}, 3);
    CHECK(order() == "2 3 0 4");
    f.movePages({2, 3}, 0);
    CHECK(order() == "0 4 2 3");
    const File copy = f;
    f.insertPages(copy, {1}, 2);
    CHECK(order() == "0 4 4 2 3");
    f.insertBlankPage({200, 200}, 0);
    CHECK(f.pageCount() == 6);
    f.rotatePages({1}, 90);
    f.rotatePages({1}, 180);
    CHECK(File(f.data()).rotation(1) == 270);
    CHECK(f.extracting({1, 5}).pageCount() == 2 && f.extracting({1}).data().size() < f.data().size());
}

static void stamps()
{
    File f(makePdf(1, [](int, QPainter &p) { p.scale(0.5, 0.5); text(p, 100, 100, "Base"); }));
    f.stamp(makePdf(1, [](int, QPainter &p) { text(p, 50, 100, "Encima de todo"); }), {}, 0);
    CHECK(Doc(f.data()).text().contains("Encima de todo"));
    f.stampHighlight({QPolygonF(QRectF(200, 100, 50, 20))}, Qt::yellow, 1, 0);
    f = File(f.data());
    CHECK(pixel(f, 220, 110) == QColor(Qt::yellow));
    const TextRun over = find(f, "Encima");
    CHECK(std::abs(over.baseline.x() - 50) < 0.6 && std::abs(over.baseline.y() - 100) < 0.6);
    f.removeText({over}, 0);
    CHECK(!str(f).contains("Encima") && str(f).contains("Base"));
}

static void images()
{
    const QByteArray src = makePdf(1, [](int, QPainter &p) { p.drawImage(QRectF(100, 160, 80, 40), red()); text(p, 105, 110, "Clave"); text(p, 105, 200, "Visible"); });
    File f(src);
    const PageContent c = f.content(0);
    CHECK(c.images.size() == 1);
    if (c.images.isEmpty()) return;
    CHECK(std::abs(c.images[0].rect().left() - 100) < 0.6 && std::abs(c.images[0].rect().width() - 80) < 0.6);
    const QImage lifted = renderFirstPage(f.extractImage(c.images[0]), {80, 40});
    CHECK(lifted.pixelColor(40, 20).red() > 200 && lifted.pixelColor(40, 20).green() < 60);
    f.removeImage(c.images[0], 0);
    CHECK(pixel(f, 150, 125) == QColor(Qt::white));
    for (bool nested : {false, true}) {
        File r(src);
        if (nested) { r = File(makePdf(1, [](int, QPainter &) {})); r.stamp(src, {}, 0); }
        r.redact(QRectF(90, 95, 50, 60), 0);
        CHECK(!str(r).contains("Clave") && str(r).contains("Visible"));
        CHECK(pixel(r, 120, 120) == QColor(Qt::black));
        CHECK(pixel(r, 165, 120).red() > 200);
    }
}

static void passwords()
{
    File f(makePdf(1, [](int, QPainter &p) { text(p, 50, 100, "Hola"); }));
    const QByteArray locked = f.data("clave ñ");
    CHECK(!locked.contains("Hola"));
    CHECK(Doc(locked).error == QPdfDocument::Error::IncorrectPassword);
    CHECK(Doc(locked, "clave ñ").text().contains("Hola"));
    bool refused = false;
    try { File x(locked); } catch (const Error &e) { refused = e.kind == Error::Locked; }
    CHECK(refused);
    CHECK(str(File(locked, "clave ñ")).contains("Hola"));
}

static void damaged()
{
    QByteArray d = makePdf(2, [](int, QPainter &p) { text(p, 50, 100, "Hola"); });
    d.replace("startxref", "startxxxx");
    const File f(d);
    CHECK(f.pageCount() == 2 && str(f, 1).contains("Hola"));
    bool refused = false;
    try { File x("nada"); } catch (const Error &e) { refused = e.kind == Error::Unreadable; }
    CHECK(refused);
}

static void forms()
{
    File f(makePdf(1, [](int, QPainter &) {}));
    auto annot = [&](const char *type, const char *name, double y, double w) {
        return f.add(Obj::dict({{"Type", Obj::name("Annot")}, {"Subtype", Obj::name("Widget")}, {"FT", Obj::name(type)}, {"T", Obj::string(name)}, {"F", Obj::integer(4)},
                                {"Rect", Obj::array({Obj::integer(50), Obj::real(y), Obj::real(50 + w), Obj::real(y + 20)})}}));
    };
    f.setPageKey(0, "Annots", Obj::array({Obj::ref(annot("Tx", "nombre", 200, 150)), Obj::ref(annot("Btn", "acepto", 150, 20))}));
    f = File(f.data());
    CHECK(f.fields(0).size() == 2);
    f.setField(f.fields(0)[0], "Ana Pérez €");
    f.setField(f.fields(0)[1], {});
    f = File(f.data());
    CHECK(f.fields(0)[0].value == "Ana Pérez €" && f.fields(0)[1].checked);
    int ink = 0;
    const QImage img = renderFirstPage(f.forDisplay().data(), {400, 300}).convertToFormat(QImage::Format_ARGB32);
    for (int y = 82; y < 98; ++y) for (int x = 52; x < 120; ++x) ink += qAlpha(img.pixel(x, y)) > 128 && qGray(img.pixel(x, y)) < 128;
    CHECK(ink > 100);
}

/// Every PDF in a folder must keep its text after saving, with one word edited per sampled page.
static void corpus(const QString &dir)
{
    for (const QFileInfo &fi : QDir(dir).entryInfoList({"*.pdf"}, QDir::Files)) {
        QFile file(fi.filePath());
        if (!file.open(QIODevice::ReadOnly)) continue;
        const QByteArray d = file.readAll();
        Doc before(d);
        if (before.doc.pageCount() < 1) { std::printf("%s: skipped\n", qPrintable(fi.fileName())); continue; }
        try {
            File f(d);
            Doc after(f.data());
            CHECK(after.doc.pageCount() == before.doc.pageCount());
            int edited = 0, tried = 0;
            for (int p = 0; p < f.pageCount(); p += std::max(1, f.pageCount() / 8)) {
                if (after.text(p) != before.text(p)) { ++failures; std::printf("FAIL %s p%d text differs\n", qPrintable(fi.fileName()), p); }
                for (const TextRun &r : f.content(p).runs) {
                    if (r.text.size() <= 8 || !r.text.contains('e')) continue;
                    ++tried;
                    QString t = r.text;
                    if (f.replaceText(r, t.replace('e', "ee"), p)) ++edited;
                    break;
                }
            }
            CHECK(Doc(f.data()).doc.pageCount() == f.pageCount());
            std::printf("%s: %d pages, edited %d/%d\n", qPrintable(fi.fileName()), f.pageCount(), edited, tried);
        } catch (const Error &) { ++failures; std::printf("FAIL %s: cannot open\n", qPrintable(fi.fileName())); }
    }
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    renderPdf = renderFirstPage;
    runs(); edit(); pages(); stamps(); images(); passwords(); damaged(); forms();
    if (argc > 1) corpus(QString::fromLocal8Bit(argv[1]));
    std::printf(failures ? "%d failures\n" : "all core tests passed\n", failures);
    return failures ? 1 : 0;
}
