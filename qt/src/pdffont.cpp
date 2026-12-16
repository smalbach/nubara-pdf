#include "pdffont.h"
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QRegularExpression>
#include <QTextBoundaryFinder>

namespace pdf {

static const QHash<QByteArray, QString> &glyphNames()
{
    static const QHash<QByteArray, QString> table = [] {
        const QString s = QStringLiteral(
            "exclam ! quotedbl \" numbersign # dollar $ percent % ampersand & quotesingle ' parenleft ( parenright ) asterisk * plus + comma , "
            "hyphen - minus − period . slash / zero 0 one 1 two 2 three 3 four 4 five 5 six 6 seven 7 eight 8 nine 9 colon : semicolon ; less < "
            "equal = greater > question ? at @ bracketleft [ backslash \\ bracketright ] asciicircum ^ underscore _ grave ` quoteleft ‘ quoteright ’ "
            "braceleft { bar | braceright } asciitilde ~ exclamdown ¡ cent ¢ sterling £ currency ¤ yen ¥ brokenbar ¦ section § dieresis ¨ copyright © "
            "ordfeminine ª guillemotleft « logicalnot ¬ registered ® macron ¯ degree ° plusminus ± twosuperior ² threesuperior ³ acute ´ mu µ "
            "paragraph ¶ periodcentered · cedilla ¸ onesuperior ¹ ordmasculine º guillemotright » onequarter ¼ onehalf ½ threequarters ¾ questiondown ¿ "
            "AE Æ ae æ OE Œ oe œ Oslash Ø oslash ø germandbls ß Eth Ð eth ð Thorn Þ thorn þ multiply × divide ÷ dotlessi ı Lslash Ł lslash ł "
            "endash – emdash — quotesinglbase ‚ quotedblleft “ quotedblright ” quotedblbase „ dagger † daggerdbl ‡ bullet • ellipsis … perthousand ‰ "
            "guilsinglleft ‹ guilsinglright › fraction ⁄ Euro € trademark ™ circumflex ˆ tilde ˜ caron ˇ breve ˘ dotaccent ˙ ring ˚ ogonek ˛ hungarumlaut ˝ "
            "fi fi fl fl ff ff ffi ffi ffl ffl");
        QHash<QByteArray, QString> m{{"space", " "}, {"nbspace", " "}, {"nonbreakingspace", " "}, {"sfthyphen", "-"}};
        const QStringList t = s.split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i + 1 < t.size(); i += 2) m.insert(t[i].toLatin1(), t[i + 1]);
        const QList<std::pair<QByteArray, char16_t>> marks{{"acute", 0x301}, {"grave", 0x300}, {"circumflex", 0x302}, {"dieresis", 0x308}, {"tilde", 0x303}, {"ring", 0x30A}, {"cedilla", 0x327}, {"caron", 0x30C}};
        for (char c = 'A'; c <= 'z'; ++c) {
            if (c > 'Z' && c < 'a') continue;
            for (const auto &[name, mark] : marks) {
                const QString composed = (QString(QChar(c)) + QChar(mark)).normalized(QString::NormalizationForm_C);
                if (composed.size() == 1) m.insert(c + name, composed);
            }
        }
        return m;
    }();
    return table;
}

static QString glyphText(const QByteArray &name)
{
    if (const auto it = glyphNames().constFind(name); it != glyphNames().constEnd()) return *it;
    if (const qsizetype dot = name.indexOf('.'); dot > 0) return glyphText(name.left(dot));
    bool ok = false;
    if (name.startsWith("uni") && name.size() >= 7) { const uint v = name.mid(3, 4).toUInt(&ok, 16); if (ok) return QString(QChar(char16_t(v))); }
    if (name.startsWith('u') && name.size() > 4) { const uint v = name.mid(1).toUInt(&ok, 16); if (ok && v > 31 && v < 0x110000) { const char32_t c = v; return QString::fromUcs4(&c, 1); } }
    return name.size() == 1 ? QString::fromLatin1(name) : QString();
}

static const char16_t winHigh[33] = u"\u20AC\u0081\u201A\u0192\u201E\u2026\u2020\u2021\u02C6\u2030\u0160\u2039\u0152\u008D\u017D\u008F\u0090\u2018\u2019\u201C\u201D\u2022\u2013\u2014\u02DC\u2122\u0161\u203A\u0153\u009D\u017E\u0178";
static const char16_t macHigh[129] =
    u"ÄÅÇÉÑÖÜáàâäãåçéèêëíìîïñóòôöõúùûü†°¢£§•¶ß®©™´¨≠ÆØ∞±≤≥¥µ∂∑∏π∫ªºΩæø"
    u"¿¡¬√ƒ≈∆«»…\u00A0ÀÃÕŒœ–—“”‘’÷◊ÿŸ⁄€‹›ﬁﬂ‡·‚„‰ÂÊÁËÈÍÎÏÌÓÔ\uF8FFÒÚÛÙıˆ˜¯˘˙˚¸˝˛ˇ";

QHash<int, QString> parseCMap(const QByteArray &data)
{
    QHash<int, QString> out;
    Lexer l(data);
    QList<Obj> stack;
    auto code = [](const QByteArray &b) { int v = 0; for (char c : b.left(4)) v = v << 8 | uchar(c); return v; };
    auto text = [](const QByteArray &b) {
        if (b.size() == 1) return QString::fromLatin1(b);
        QString s;
        for (int i = 0; i + 1 < b.size(); i += 2) s.append(QChar(uchar(b[i]) << 8 | uchar(b[i + 1])));
        return s;
    };
    while (const auto t = l.next()) {
        if (t->type() != Obj::Keyword) { stack.append(*t); continue; }
        if (t->bytes() == "endbfchar") {
            for (int i = 0; i + 1 < stack.size(); i += 2) if (stack[i].isString() && stack[i + 1].isString()) out[code(stack[i].bytes())] = text(stack[i + 1].bytes());
        } else if (t->bytes() == "endbfrange") {
            for (int i = 0; i + 2 < stack.size(); i += 3) {
                if (!stack[i].isString() || !stack[i + 1].isString()) continue;
                const int lo = code(stack[i].bytes()), hi = code(stack[i + 1].bytes());
                if (hi < lo || hi - lo >= 65536) continue;
                if (stack[i + 2].isArray()) {
                    const Array &a = stack[i + 2].items();
                    for (int n = 0; n < a.size() && lo + n <= hi; ++n) if (a[n].isString()) out[lo + n] = text(a[n].bytes());
                } else if (QByteArray s = stack[i + 2].bytes(); !s.isEmpty()) {
                    for (int c = lo; c <= hi; ++c) {
                        out[c] = text(s);
                        for (qsizetype j = s.size() - 1; j >= 0; --j) { s[j] = char(uchar(s[j]) + 1); if (s[j]) break; }
                    }
                }
            }
        }
        stack.clear();
    }
    return out;
}

FontInfo::FontInfo(const Dict &d, const File &f)
{
    const QByteArray subtype = f.resolve(d.value("Subtype")).nameValue();
    composite = subtype == "Type0";
    const Dict descendant = f.resolve(f.resolve(d.value("DescendantFonts")).items().value(0)).entries();
    const Dict desc = f.resolve((descendant.isEmpty() ? d : descendant).value("FontDescriptor")).entries();
    baseName = f.resolve(d.value("BaseFont")).nameValue();
    if (baseName.isEmpty()) baseName = "Helvetica";
    const bool tagged = baseName.indexOf('+') == 6, subset = tagged || subtype == "Type3";
    if (tagged) baseName = baseName.mid(7);
    const bool embedded = subtype == "Type3" || desc.contains("FontFile") || desc.contains("FontFile2") || desc.contains("FontFile3");
    if (subtype == "Type3") if (const Array m = f.resolve(d.value("FontMatrix")).items(); m.size() == 6) m_scale = f.resolve(m[0]).number();

    if (composite) {
        m_defaultWidth = f.resolve(descendant.value("DW")).number(1000);
        const Array w = f.resolve(descendant.value("W")).items();
        for (int i = 0; i + 1 < w.size();) {
            const int a = f.resolve(w[i]).toInt();
            const Obj second = f.resolve(w[i + 1]);
            if (second.isArray()) {
                for (int k = 0; k < second.items().size(); ++k) m_widths[a + k] = f.resolve(second.items()[k]).number();
                i += 2;
            } else if (i + 2 < w.size()) {
                const int b = second.toInt();
                const double v = f.resolve(w[i + 2]).number();
                if (b - a < 65536) for (int c = a; c <= b; ++c) m_widths[c] = v;
                i += 3;
            } else break;
        }
    } else {
        const Obj enc = f.resolve(d.value("Encoding"));
        const int flags = f.resolve(desc.value("Flags")).toInt();
        QByteArray base = enc.nameValue();
        if (base.isEmpty()) base = f.resolve(enc["BaseEncoding"]).nameValue();
        const bool standard = base.isEmpty() && subtype != "TrueType" && !(flags & 4) && embedded;
        for (int c = 32; c < 256; ++c) {
            if (c == 127 || (standard && c >= 128)) continue;
            const char16_t u = c < 128 ? char16_t(c) : base == "MacRomanEncoding" ? macHigh[c - 128] : c < 160 ? winHigh[c - 128] : char16_t(c);
            m_text[c] = QString(QChar(u));
        }
        int code = 0;
        for (const Obj &r : f.resolve(enc["Differences"]).items()) {
            const Obj x = f.resolve(r);
            if (x.isNumber()) code = x.toInt();
            else if (const QString s = glyphText(x.nameValue()); s.isEmpty()) m_text.remove(code++);
            else m_text[code++] = s;
        }
        m_defaultWidth = f.resolve(desc.value("MissingWidth")).number();
        const int first = f.resolve(d.value("FirstChar")).toInt();
        if (const Obj ws = f.resolve(d.value("Widths")); ws.isArray()) {
            for (int k = 0; k < ws.items().size(); ++k) m_widths[first + k] = f.resolve(ws.items()[k]).number();
        } else {
            // The 14 standard fonts may leave the widths out.
            const QFontMetricsF fm(matchFont(baseName, 1000));
            for (auto it = m_text.begin(); it != m_text.end(); ++it) m_widths[it.key()] = fm.horizontalAdvance(it.value());
        }
    }

    QSet<int> usable;
    if (const QByteArray cmap = f.decoded(d.value("ToUnicode")); !cmap.isEmpty()) {
        const auto m = parseCMap(cmap);
        for (auto it = m.begin(); it != m.end(); ++it) if (!it->isEmpty() && *it != QString(QChar(0))) m_text[it.key()] = *it;
        // A map covering nearly everything says nothing about which glyphs exist.
        if (m.size() < 5000) for (auto it = m.begin(); it != m.end(); ++it) usable.insert(it.key());
    }
    // Some producers map the space glyph to a tab or a no-break space.
    for (QString &t : m_text) if (t == "\t" || t == QString(QChar(0xA0))) t = " ";
    if (!composite && (!subset || !embedded)) for (auto it = m_text.begin(); it != m_text.end(); ++it) usable.insert(it.key());
    QList<int> order(usable.begin(), usable.end());
    std::sort(order.begin(), order.end(), std::greater<int>());
    for (int c : order) if (m_text.contains(c) && (composite || m_widths.value(c) > 0)) encode[m_text[c]] = c;
}

QList<int> FontInfo::codes(const QByteArray &s) const
{
    QList<int> out;
    if (!composite) for (char c : s) out.append(uchar(c));
    else for (int i = 0; i + 1 < s.size(); i += 2) out.append(uchar(s[i]) << 8 | uchar(s[i + 1]));
    return out;
}

double TextState::advance(int code, const FontInfo &f) const { return (f.width(code) * size + charSpace + (code == 32 && !f.composite ? wordSpace : 0)) * hScale; }

QStringList characters(const QString &s)
{
    QStringList out;
    QTextBoundaryFinder b(QTextBoundaryFinder::Grapheme, s);
    for (qsizetype a = 0, e = b.toNextBoundary(); e >= 0; a = e, e = b.toNextBoundary()) if (e > a) out.append(s.mid(a, e - a));
    return out;
}

QFont matchFont(const QByteArray &raw, double size)
{
    const QString name = QString::fromLatin1(raw), n = name.toLower();
    const QStringList installed = QFontDatabase::families();
    auto has = [&](const QString &f) { return installed.contains(f, Qt::CaseInsensitive); };
    static const QRegularExpression sep("[-,]");
    QString stem = name.section(sep, 0, 0);
    for (const char *tail : {"PSMT", "PS", "MT"}) if (stem.endsWith(tail)) { stem.chop(qsizetype(strlen(tail))); break; }
    QString spaced;
    for (QChar c : stem) { if (c.isUpper() && !spaced.isEmpty() && spaced.back().isLower()) spaced += ' '; spaced += c; }
    QStringList wanted{stem, spaced};
    auto any = [&](std::initializer_list<const char *> list) { for (const char *k : list) if (n.contains(QLatin1String(k))) return true; return false; };
    if (any({"courier", "mono", "consol", "cmtt"})) wanted << "Courier New" << "Liberation Mono" << "DejaVu Sans Mono";
    else if (any({"times", "serif", "roman", "georgia", "garamond", "cambria", "minion", "palatino", "book", "cmr", "cmbx", "cmti", "nimbusrom"}) && !n.contains("sans")) wanted << "Times New Roman" << "Liberation Serif" << "Nimbus Roman" << "DejaVu Serif";
    else if (any({"calibri", "carlito"})) wanted << "Carlito" << "Segoe UI";
    wanted << "Helvetica" << "Arial" << "Liberation Sans" << "Nimbus Sans" << "DejaVu Sans";
    QFont f;
    for (const QString &w : wanted) if (has(w)) { f.setFamily(w); break; }
    f.setBold(any({"bold", "black", "heavy", "cmbx"}));
    f.setItalic(any({"italic", "oblique", "cmti"}));
    f.setPixelSize(std::max(1, qRound(size)));
    f.setHintingPreference(QFont::PreferNoHinting);
    f.setKerning(false);
    return f;
}
}
