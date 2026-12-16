#pragma once
#include <QBuffer>
#include <QImage>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>

/// First page of a small PDF on a transparent background.
inline QImage renderFirstPage(const QByteArray &pdf, QSize size)
{
    QBuffer b;
    b.setData(pdf);
    b.open(QIODevice::ReadOnly);
    QPdfDocument d;
    d.load(&b);
    if (d.pageCount() < 1)
        return {};
    return d.render(0, size);
}
