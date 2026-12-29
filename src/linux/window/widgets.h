#pragma once
// The window's look: colors, text sizes, and the controls Qt doesn't have or draws differently. Everything is sized in
// "em" steps of the text size, so the Text size slider scales it all.

#include <functional>

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QImage>
#include <QLayout>
#include <QRadioButton>
#include <QSlider>
#include <QString>
#include <QWheelEvent>
#include <QWidget>

namespace phosphor::linux_app {

struct Palette {
    QColor page, card, line, selected, text, muted, disabled, border, accent, fill, onFill, good, warn, bad;
};
const Palette& Colors();
int Px(double at100);   // a size at 100% text, in the current text size
// Sets the colors and the text size (percent) for the whole program.
void ApplyLook(bool dark, int textSize);

// Puts widgets side by side and starts a new row when they don't fit.
// kFill: each row takes the whole width. kEqual: so does it, all widgets are equally wide and no row is left half full.
class FlowLayout : public QLayout {
public:
    enum Fit { kOwn, kFill, kEqual };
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

class ModelRow : public QRadioButton {
public:
    explicit ModelRow(const QString& text) : QRadioButton(text) {}
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return QSize(Px(100), sizeHint().height()); }

protected:
    void paintEvent(QPaintEvent*) override;
    bool hitButton(const QPoint& p) const override { return rect().contains(p); }
};

class Dropdown : public QComboBox {
public:
    Dropdown();

protected:
    void paintEvent(QPaintEvent* e) override;
    void wheelEvent(QWheelEvent* e) override { e->ignore(); }
};

// The CRT model sample, each of its pixels drawn as a square.
class Picture : public QWidget {
public:
    explicit Picture(std::function<QImage(int, int)> draw);
    static constexpr int kZoom = 2;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    std::function<QImage(int, int)> draw_;
    QImage image_;
};

}  // namespace phosphor::linux_app
