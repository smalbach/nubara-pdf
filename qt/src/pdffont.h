#pragma once
#include "pdffile.h"
#include <QFont>

namespace pdf {

/// What the editor needs to know about a PDF font: code widths and the code <-> text mapping.
class FontInfo {
public:
    FontInfo(const Dict &d, const File &file);
    /// Advance in text space for a size of 1.
    double width(int code) const { return m_widths.value(code, m_defaultWidth) * m_scale; }
    QString string(int code) const { return m_text.value(code, QString(QChar(0xFFFD))); }
    QList<int> codes(const QByteArray &s) const;
    QByteArray bytes(int code) const { return composite ? QByteArray(1, char(code >> 8)) + char(code) : QByteArray(1, char(code)); }
    /// A code seen on the page certainly has a glyph.
    void markUsed(int code) { const auto it = m_text.constFind(code); if (it != m_text.constEnd() && !encode.contains(*it)) encode.insert(*it, code); }

    QByteArray baseName;
    bool composite = false;
    /// Codes that can be safely written with this font (subset fonts lack most glyphs).
    QHash<QString, int> encode;

private:
    QHash<int, double> m_widths;
    QHash<int, QString> m_text;
    double m_defaultWidth = 0, m_scale = 0.001;
};

/// The closest installed font for a PDF font name, with a pixel size of 1 unit per point.
QFont matchFont(const QByteArray &pdfName, double size);
/// Reads a ToUnicode map.
QHash<int, QString> parseCMap(const QByteArray &data);
/// Splits by user-visible characters.
QStringList characters(const QString &s);
}
