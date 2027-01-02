#pragma once
// The window's look: colors, text sizes, and the controls Qt doesn't have or draws differently. Everything is sized in
// "em" steps of the text size, so the Text size slider scales it all.

#include <functional>

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QImage>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QString>
#include <QWheelEvent>
#include <QWidget>

namespace phosphor::linux_app {

struct Palette {
    QColor page, card, line, selected, text, muted, disabled, border, accent, fill, onFill, warn, bad;
};
const Palette& Colors();
int Px(double at100);   // a size at 100% text, in the current text size
// Sets the colors and the text size (percent) for the whole program.
void ApplyLook(bool dark, int textSize);

// Puts widgets side by side and starts a new row when they don't fit.
// kFill: each row takes the whole width. kEqual: so does it, all widgets are equally wide and no row is left half full.
// kEven: the same when one row holds them all equally wide, else kFill.
class FlowLayout : public QLayout {
public:
    enum Fit { kOwn, kFill, kEqual, kEven };
    explicit FlowLayout(int gap, Fit fit = kOwn) : gap_(gap), fit_(fit) { setContentsMargins(0, 0, 0, 0); }
    ~FlowLayout() override;
    void addItem(QLayoutItem* item) override { items_.append(item); }
    int count() const override { return (int)items_.size(); }
    QLayoutItem* itemAt(int i) const override { return items_.value(i); }
    QLayoutItem* takeAt(int i) override { return i >= 0 && i < items_.size() ? items_.takeAt(i) : nullptr; }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return Place(QRect(0, 0, width, 0), false); }
    QSize sizeHint() const override;
    QSize minimumSize() const override;
    void setGeometry(const QRect& r) override;

private:
    int Place(const QRect& r, bool move) const;
    int Widest() const;
    QList<QLayoutItem*> items_;
    int gap_;
    Fit fit_;
};

class Switch : public QCheckBox {
public:
    explicit Switch(bool on);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override;
    bool hitButton(const QPoint& p) const override { return rect().contains(p); }
};

// A plain line with a round handle. tick: a mark at the neutral value, -1 for none.
class Slider : public QSlider {
public:
    Slider(int steps, int value, int tick = -1);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override { e->ignore(); }   // scrolling the page must not change a setting

private:
    int At(double x) const;
    double X(int value) const;
    int tick_;
};

// A CRT model or preset. A name that doesn't fit ends in an ellipsis; the tooltip has it whole.
class ModelRow : public QRadioButton {
public:
    explicit ModelRow(const QString& text) : QRadioButton(text) {}
    bool Cut() const { return sizeHint().width() > width(); }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return QSize(Px(100), sizeHint().height()); }

protected:
    void paintEvent(QPaintEvent*) override;
    bool hitButton(const QPoint& p) const override { return rect().contains(p); }
};

// One line of text that ends in an ellipsis when it doesn't fit; the tooltip then has it whole.
class ElidedLabel : public QLabel {
public:
    explicit ElidedLabel(const QString& text, const char* role = "");
    bool Cut() const { return sizeHint().width() > width(); }
    QSize minimumSizeHint() const override { return {Px(24), sizeHint().height()}; }

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override { setToolTip(Cut() ? "<p>" + text().toHtmlEscaped() + ".</p>" : QString()); }
};

// A row of a list with its own layout: a click picks it, the controls on it stay their own.
class RowButton : public QAbstractButton {
public:
    explicit RowButton(int height);   // or more, when its text needs it

protected:
    void paintEvent(QPaintEvent*) override;
};

// What a button's text needs more once it is picked and bold, which Qt leaves out of its size.
int BoldRoom(const QPushButton* b);

// One choice of several side by side. page: it opens a page or a list, so it's gray with a blue line, not solid blue.
// dot: a profile with unsaved changes.
class Segment : public QPushButton {
public:
    Segment(const QString& text, bool page, bool dot);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent* e) override;

private:
    bool page_, dot_;
};

// A button with an arrow: opens a list under it, a group in a list (with what it holds), or a dialog.
class ArrowButton : public QPushButton {
public:
    enum Kind { kList, kGroup, kDialog };
    ArrowButton(const QString& text, Kind kind, bool open = false, const QString& count = "");
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    Kind kind_;
    bool open_;
    QString count_;
};

constexpr int kHintRole = Qt::UserRole + 1;   // a list item's few words at its right end
void DrawHints(QAbstractItemView* list);

class Dropdown : public QComboBox {
public:
    Dropdown();
    QString shown;   // in place of the picked item's name

    void showPopup() override;

protected:
    void paintEvent(QPaintEvent* e) override;
    void wheelEvent(QWheelEvent* e) override { e->ignore(); }
};

// The sample picture of a look, in the screen's own pixels. inset: with its middle enlarged beside it.
class Picture : public QWidget {
public:
    Picture(std::function<QImage(int, int)> draw, bool inset);
    QString name;   // shown on it

protected:
    void paintEvent(QPaintEvent*) override;

private:
    std::function<QImage(int, int)> draw_;
    QImage image_;
    bool inset_;
};

}  // namespace phosphor::linux_app
