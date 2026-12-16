#pragma once
#include <QIcon>

/// Line icon drawn in the given color, so it follows light and dark themes without image files.
QIcon lineIcon(const QString &name, const QColor &color);
QIcon appIcon();
