#pragma once
#include "element.h"
#include <QDialog>

class QCheckBox;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTabBar;

/// Signatures saved on this computer for reuse.
namespace SignatureStore {
struct Item { QString path; AssetPtr asset; };
QList<Item> items();
/// Returns an error message, or nothing on success.
QString save(const ImageAsset &a);
void remove(const QString &path);
}

/// Captures pen strokes.
class SignaturePad : public QWidget {
    Q_OBJECT
public:
    explicit SignaturePad(QWidget *parent = nullptr);
    QList<QList<QPointF>> strokes;
    QColor color;
    void draw(QPainter &p) const;
signals:
    void changed();
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
};

/// Draw, type or photograph a signature, or pick a saved one.
class SignatureDialog : public QDialog {
    Q_OBJECT
public:
    explicit SignatureDialog(QWidget *parent = nullptr);
    AssetPtr chosen() const { return m_chosen; }
    bool load(const QString &path);
    SignaturePad *pad() const { return m_pad; }
    void setMode(int mode);
    void place();
protected:
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;
private:
    AssetPtr result() const;
    void refresh();
    void listSaved();
    void pickImage();
    void setColor(const QColor &c);

    AssetPtr m_chosen, m_picture, m_cleaned;
    QColor m_color{13, 26, 115};
    QWidget *m_saved, *m_inks;
    QHBoxLayout *m_savedRow;
    QTabBar *m_tabs;
    QStackedWidget *m_stack;
    SignaturePad *m_pad;
    QLineEdit *m_name;
    QComboBox *m_font;
    QLabel *m_typed, *m_photo, *m_error;
    QCheckBox *m_clean, *m_keep;
    QPushButton *m_clear, *m_place;
    QList<QPushButton *> m_swatches;
};

/// Style for a round color button.
QString swatchStyle(const QColor &c, bool selected, const QPalette &p);
/// An image centered on white, for previews.
QPixmap previewPixmap(const ImageAsset &a, QSize size, double ratio);
