#include "widgets.h"

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QStylePainter>

#include <algorithm>
#include <cmath>

namespace phosphor::linux_app {
namespace {

Palette g_colors;
int g_textSize = 100;

// The Windows app's colors (src/app/app.cpp, SetPalette).
const Palette kDark = {{30, 33, 39},    {40, 44, 52},    {56, 61, 72},   {58, 66, 82},  {238, 241, 245}, {166, 174, 187}, {122, 129, 140},
                       {118, 127, 141}, {74, 166, 255},  {36, 113, 204}, {255, 255, 255}, {71, 201, 120}, {245, 194, 66},  {245, 120, 120}};
const Palette kLight = {{243, 244, 247}, {255, 255, 255}, {220, 224, 231}, {214, 226, 245}, {24, 28, 34},  {84, 91, 103}, {128, 134, 144},
                        {128, 136, 150}, {0, 103, 201},   {0, 103, 201},   {255, 255, 255}, {22, 128, 62}, {150, 98, 0},  {190, 36, 36}};

void FocusRing(QPainter& p, const QRectF& r, double radius) {
    p.setPen(QPen(g_colors.accent, 2));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r.adjusted(1, 1, -1, -1), radius, radius);
}

}  // namespace

const Palette& Colors() { return g_colors; }
int Px(double at100) { return std::max(1, (int)std::lround(at100 * g_textSize / 100)); }

void ApplyLook(bool dark, int textSize) {
    g_colors = dark ? kDark : kLight;
    g_textSize = textSize;
    const Palette& c = g_colors;
    QFont font = QApplication::font();
    font.setPixelSize(Px(14));
    QApplication::setFont(font);
    // The parts Qt draws itself (text selection, scroll bars of file dialogs) follow the same colors.
    QPalette q;
    q.setColor(QPalette::Window, c.page);
    q.setColor(QPalette::Base, c.card);
    q.setColor(QPalette::AlternateBase, c.page);
    q.setColor(QPalette::Button, c.card);
    q.setColor(QPalette::ToolTipBase, c.card);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText}) q.setColor(role, c.text);
    q.setColor(QPalette::PlaceholderText, c.muted);
    q.setColor(QPalette::Highlight, c.fill);
    q.setColor(QPalette::HighlightedText, c.onFill);
    q.setColor(QPalette::Link, c.accent);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) q.setColor(QPalette::Disabled, role, c.disabled);
    QApplication::setPalette(q);

    QString css = R"(
QWidget { font-size: @14px; color: $text; }
QToolTip { background: $card; color: $text; border: 1px solid $border; padding: @6px; }
#page, QDialog, QScrollArea, #view { background: $page; border: 0; }
QLabel { background: transparent; }
QLabel[role="title"] { font-size: @18px; font-weight: 600; }
QLabel[role="heading"] { font-size: @16px; font-weight: 600; }
QLabel[role="strong"] { font-weight: 600; }
QLabel[role="muted"] { color: $muted; }
QLabel[role="caption"] { font-size: @12px; color: $muted; }
QLabel[role="good"] { color: $good; }
QLabel[role="warn"] { color: $warn; }
QLabel[role="accent"] { color: $accent; }
QLabel[role="code"] { background: $page; border: 1px solid $line; border-radius: 4px; padding: @8px; }
QLabel[role="key"] { border: 1px solid $border; border-radius: 4px; padding: @2px @6px; }
QFrame[role="card"] { background: $card; border: 1px solid $line; border-radius: 8px; }
QFrame[role="note"] { background: $card; border: 0; border-left: 3px solid $warn; }
QFrame[role="line"] { background: $line; border: 0; max-height: 1px; min-height: 1px; }
QPushButton { background: transparent; border: 1px solid $border; border-radius: 6px; padding: @6px @16px; min-height: @18px; }
QPushButton:hover { background: $line; }
QPushButton:focus { border: 2px solid $accent; padding: @5px @15px; }
QPushButton:disabled { color: $disabled; border-color: $line; }
QPushButton[role="main"] { background: $fill; border-color: $fill; color: $onFill; font-weight: 600; }
QPushButton[role="main"]:focus { border-color: $text; }
QPushButton[role="danger"] { color: $bad; }
QPushButton[role="link"] { border: 0; color: $accent; padding: @3px 0; text-align: left; }
QPushButton[role="link"]:hover, QPushButton[role="link"]:focus { background: transparent; border: 0; padding: @3px 0; text-decoration: underline; }
QPushButton[role="link"]::menu-indicator { image: none; }
QPushButton[role="tab"] { border: 0; border-bottom: 3px solid transparent; border-radius: 0; color: $muted; padding: @12px @12px @9px @12px; }
QPushButton[role="tab"]:hover { color: $text; background: transparent; }
QPushButton[role="tab"]:checked { color: $text; font-weight: 600; border-bottom-color: $accent; }
QPushButton[role="tab"]:focus { background: $line; }
QFrame[role="seg"] { border: 1px solid $border; border-radius: 6px; background: transparent; }
QPushButton[role="segment"] { border: 1px solid transparent; border-radius: 4px; padding: @4px @7px; min-height: @18px; }
QPushButton[role="segment"]:checked { background: $fill; color: $onFill; font-weight: 600; }
QPushButton[role="segment"]:disabled:checked { background: $line; color: $disabled; }
QPushButton[role="segment"]:focus { border-color: $accent; }
QPushButton[role="segment"]:checked:focus { border-color: $text; }
QPushButton[role="game"] { border: 0; border-left: 4px solid transparent; border-radius: 6px; padding: 0; text-align: left; }
QPushButton[role="game"]:hover { background: $line; }
QPushButton[role="game"]:checked { background: $selected; border-left-color: $accent; }
QPushButton[role="game"]:focus { border: 2px solid $accent; }
QComboBox { background: $card; border: 1px solid $border; border-radius: 6px; padding: @6px @28px @6px @10px; min-height: @18px; }
QComboBox:focus { border-color: $accent; }
QComboBox:disabled { color: $disabled; border-color: $line; }
QComboBox::drop-down { border: 0; width: 0; }
QComboBox QAbstractItemView, QMenu { background: $card; border: 1px solid $border; outline: 0; color: $text; selection-background-color: $selected; selection-color: $text; }
QComboBox QAbstractItemView::item { min-height: @28px; padding: 0 @8px; }
QMenu { padding: @4px; }
QMenu::item { padding: @6px @20px @6px @12px; border-radius: 4px; }
QMenu::item:selected { background: $selected; }
QMenu::item:disabled { color: $disabled; }
QMenu::separator { height: 1px; background: $line; margin: @4px; }
QLineEdit, QListWidget { background: $card; border: 1px solid $border; border-radius: 6px; padding: @6px @8px; selection-background-color: $fill; }
QLineEdit:focus, QListWidget:focus { border-color: $accent; }
QListWidget { outline: 0; }
QListWidget::item { padding: @5px; border-radius: 4px; color: $text; }
QListWidget::item:selected { background: $selected; }
QListWidget::item:disabled { color: $muted; font-weight: 600; }
QScrollBar:vertical { background: transparent; width: @12px; margin: 0; }
QScrollBar::handle:vertical { background: $border; border-radius: @3px; min-height: @32px; margin: @3px; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
)";
    const std::pair<const char*, QColor> names[] = {
        {"$page", c.page},     {"$card", c.card},     {"$line", c.line},     {"$selected", c.selected}, {"$text", c.text},
        {"$muted", c.muted},   {"$disabled", c.disabled}, {"$border", c.border}, {"$accent", c.accent},     {"$fill", c.fill},
        {"$onFill", c.onFill}, {"$good", c.good},     {"$warn", c.warn},     {"$bad", c.bad}};
    for (const auto& [name, color] : names) css.replace(QLatin1String(name), color.name());
    static const QRegularExpression size("@(\\d+)px");
    for (auto m = size.match(css); m.hasMatch(); m = size.match(css))
        css.replace(m.capturedStart(), m.capturedLength(), QString::number(Px(m.captured(1).toInt())) + "px");
    qApp->setStyleSheet(css);
}

// ---------------------------------------------------------------- FlowLayout

FlowLayout::~FlowLayout() { qDeleteAll(items_); }

int FlowLayout::Widest() const {
    int w = 0;
    for (const QLayoutItem* i : items_) w = std::max(w, i->sizeHint().width());
    return w;
}

QSize FlowLayout::sizeHint() const {
    int w = 0, h = 0;
    for (const QLayoutItem* i : items_) {
        w += (fit_ == kEqual ? Widest() : i->sizeHint().width()) + (w ? gap_ : 0);
        h = std::max(h, i->sizeHint().height());
    }
    const QMargins m = contentsMargins();
    return QSize(w + m.left() + m.right(), h + m.top() + m.bottom());
}

QSize FlowLayout::minimumSize() const {
    QSize s;
    for (const QLayoutItem* i : items_) s = s.expandedTo(i->minimumSize());
    const QMargins m = contentsMargins();
    return s + QSize(m.left() + m.right(), m.top() + m.bottom());
}

void FlowLayout::setGeometry(const QRect& r) {
    QLayout::setGeometry(r);
    Place(r, true);
}

int FlowLayout::Place(const QRect& outer, bool move) const {
    const QMargins m = contentsMargins();
    const QRect r = outer.marginsRemoved(m);
    int y = r.y();
    const int all = (int)items_.size(), widest = Widest();
    int columns = std::max(1, all);
    while (columns > 1 && (all % columns || columns * (widest + gap_) - gap_ > r.width())) --columns;
    for (int i = 0; i < items_.size();) {
        int width = 0, height = 0, end = i;
        for (; end < items_.size(); ++end) {
            QSize s = items_[end]->sizeHint();
            if (fit_ == kEqual) {
                if (end == i + columns) break;
                s.setWidth(std::min(widest, (r.width() - gap_ * (columns - 1)) / columns));
            }
            if (end > i && width + gap_ + s.width() > r.width()) break;
            width += s.width() + (end > i ? gap_ : 0);
            height = std::max(height, s.height());
        }
        const int extra = fit_ != kOwn ? std::max(0, r.width() - width) : 0, n = end - i;
        int x = r.x();
        for (int k = 0; k < n; ++k) {
            QSize s = items_[i + k]->sizeHint();
            if (fit_ == kEqual) s.setWidth((width - gap_ * (n - 1)) / n);
            const int w = std::min(r.width(), s.width() + extra * (k + 1) / n - extra * k / n);
            if (move) items_[i + k]->setGeometry(QRect(x, y + (fit_ != kOwn ? 0 : (height - s.height()) / 2), w, fit_ != kOwn ? height : s.height()));
            x += w + gap_;
        }
        y += height + (end < items_.size() ? gap_ : 0);
        i = end;
    }
    return y - r.y() + m.top() + m.bottom();
}

// ---------------------------------------------------------------- Switch

Switch::Switch(bool on) {
    setChecked(on);
    setFocusPolicy(Qt::TabFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

QSize Switch::sizeHint() const { return {Px(44) + Px(8) + fontMetrics().horizontalAdvance("Off"), Px(28)}; }

void Switch::paintEvent(QPaintEvent*) {
    const Palette& c = Colors();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF track(1, (height() - Px(24)) / 2.0 + 1, Px(44) - 2, Px(24) - 2);
    const bool on = isChecked();
    p.setPen(QPen(!isEnabled() ? c.line : on ? c.fill : c.border, 1));
    p.setBrush(!on ? QBrush(Qt::NoBrush) : QBrush(isEnabled() ? c.fill : c.line));
    p.drawRoundedRect(track, track.height() / 2, track.height() / 2);
    const double r = Px(16) / 2.0, cx = on ? track.right() - Px(4) - r : track.left() + Px(4) + r;
    p.setPen(Qt::NoPen);
    p.setBrush(!isEnabled() ? c.disabled : on ? c.onFill : c.muted);
    p.drawEllipse(QPointF(cx, track.center().y()), r, r);
    if (hasFocus()) FocusRing(p, track.adjusted(-1, -1, 1, 1), track.height() / 2);
    p.setPen(isEnabled() ? c.muted : c.disabled);
    p.drawText(QRect(Px(52), 0, width() - Px(52), height()), Qt::AlignVCenter | Qt::AlignLeft, on ? "On" : "Off");
}

// ---------------------------------------------------------------- Slider

Slider::Slider(int steps, int value, int tick) : QSlider(Qt::Horizontal), tick_(tick) {
    setRange(0, steps);
    setValue(value);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize Slider::sizeHint() const { return {Px(160), Px(28)}; }
QSize Slider::minimumSizeHint() const { return {Px(80), Px(28)}; }

double Slider::X(int value) const {
    const double r = Px(20) / 2.0 + 1;
    return r + (width() - 2 * r) * value / std::max(1, maximum());
}
int Slider::At(double x) const {
    const double r = Px(20) / 2.0 + 1;
    return std::clamp((int)std::lround((x - r) / std::max(1.0, width() - 2 * r) * maximum()), 0, maximum());
}

void Slider::paintEvent(QPaintEvent*) {
    const Palette& c = Colors();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double cy = height() / 2.0, x = X(sliderPosition()), t = Px(4) / 2.0;
    const QColor accent = isEnabled() ? c.accent : c.disabled;
    p.setPen(Qt::NoPen);
    p.setBrush(c.border);
    p.drawRoundedRect(QRectF(0, cy - t, width(), 2 * t), t, t);
    p.setBrush(accent);
    p.drawRoundedRect(QRectF(0, cy - t, x, 2 * t), t, t);
    if (tick_ >= 0) {
        p.setPen(QPen(c.muted, 1.5));
        p.drawLine(QPointF(X(tick_), cy - Px(10)), QPointF(X(tick_), cy + Px(10)));
    }
    p.setPen(QPen(hasFocus() ? c.accent : c.border, hasFocus() ? 2 : 1));
    p.setBrush(c.card);
    p.drawEllipse(QPointF(x, cy), Px(20) / 2.0, Px(20) / 2.0);
    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawEllipse(QPointF(x, cy), Px(12) / 2.0, Px(12) / 2.0);
}

void Slider::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    setSliderDown(true);
    setValue(At(e->position().x()));
}
void Slider::mouseMoveEvent(QMouseEvent* e) {
    if (isSliderDown()) setValue(At(e->position().x()));
}
void Slider::mouseReleaseEvent(QMouseEvent*) { setSliderDown(false); }

// ---------------------------------------------------------------- ModelRow, Dropdown, Picture

QSize ModelRow::sizeHint() const {
    QFont bold = font();
    bold.setWeight(QFont::DemiBold);
    return {Px(40) + QFontMetrics(bold).horizontalAdvance(text()), Px(30)};
}

void ModelRow::paintEvent(QPaintEvent*) {
    const Palette& c = Colors();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool on = isChecked();
    if (on || underMouse()) {
        p.setPen(Qt::NoPen);
        p.setBrush(on ? c.selected : c.line);
        p.drawRoundedRect(rect(), 6, 6);
    }
    const QPointF center(Px(16), height() / 2.0);
    p.setPen(QPen(on ? c.accent : c.border, 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(center, Px(16) / 2.0, Px(16) / 2.0);
    if (on) {
        p.setPen(Qt::NoPen);
        p.setBrush(c.accent);
        p.drawEllipse(center, Px(8) / 2.0, Px(8) / 2.0);
    }
    if (hasFocus()) FocusRing(p, rect(), 6);
    QFont f = font();
    if (on) f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(c.text);
    const QRect r = rect().adjusted(Px(32), 0, -Px(6), 0);
    p.drawText(r, Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(f).elidedText(text(), Qt::ElideRight, r.width()));
}

Dropdown::Dropdown() {
    setFocusPolicy(Qt::StrongFocus);
    setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    setMinimumContentsLength(8);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void Dropdown::paintEvent(QPaintEvent*) {
    QStyleOptionComboBox o;
    initStyleOption(&o);
    o.currentText = fontMetrics().elidedText(currentIndex() < 0 ? placeholderText() : currentText(), Qt::ElideRight, width() - Px(42));
    QStylePainter p(this);
    p.drawComplexControl(QStyle::CC_ComboBox, o);
    p.drawControl(QStyle::CE_ComboBoxLabel, o);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(isEnabled() ? Colors().muted : Colors().disabled, Px(2) * 0.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    const double x = width() - Px(16), y = height() / 2.0, w = Px(4);
    p.drawPolyline(QPolygonF({{x - w, y - w / 2}, {x, y + w / 2}, {x + w, y - w / 2}}));
}

Picture::Picture(std::function<QImage(int, int)> draw) : draw_(std::move(draw)) {
    setFixedHeight(Px(84));
    setMinimumWidth(Px(120));
}

void Picture::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const double dpr = devicePixelRatioF();
    const int w = std::max(8, (int)((width() - 2) * dpr) / kZoom), h = std::max(8, (int)((height() - 2) * dpr) / kZoom);
    if (image_.width() != w || image_.height() != h) image_ = draw_(w, h);
    p.fillRect(rect(), Colors().border);
    p.drawImage(QRectF(1, 1, w * kZoom / dpr, h * kZoom / dpr), image_);
}

}  // namespace phosphor::linux_app
