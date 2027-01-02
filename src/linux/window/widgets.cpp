#include "widgets.h"

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QStyledItemDelegate>
#include <QStylePainter>

#include <algorithm>
#include <cmath>

#include "../../common/sample.h"

namespace phosphor::linux_app {
namespace {

Palette g_colors;
int g_textSize = 100;

// The Windows app's colors (src/app/app.cpp, SetPalette).
const Palette kDark = {{30, 33, 39},    {40, 44, 52},    {56, 61, 72},   {58, 66, 82},  {238, 241, 245}, {166, 174, 187}, {122, 129, 140},
                       {118, 127, 141}, {74, 166, 255},  {36, 113, 204}, {255, 255, 255}, {245, 194, 66},  {245, 120, 120}};
const Palette kLight = {{243, 244, 247}, {255, 255, 255}, {220, 224, 231}, {214, 226, 245}, {24, 28, 34},  {84, 91, 103}, {128, 134, 144},
                        {128, 136, 150}, {0, 103, 201},   {0, 103, 201},   {255, 255, 255}, {150, 98, 0},  {190, 36, 36}};

void FocusRing(QPainter& p, const QRectF& r, double radius) {
    p.setPen(QPen(g_colors.accent, 2));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r.adjusted(1, 1, -1, -1), radius, radius);
}

// Down for a list or an open group, else to the right.
void Chevron(QPainter& p, double x, double y, bool down, const QColor& color) {
    const double a = Px(4);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, Px(2) * 0.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    if (down) p.drawPolyline(QPolygonF({{x - a, y - a / 2}, {x, y + a / 2}, {x + a, y - a / 2}}));
    else p.drawPolyline(QPolygonF({{x - a / 2, y - a}, {x + a / 2, y}, {x - a / 2, y + a}}));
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
#page, QScrollArea, #view { background: $page; border: 0; }
QDialog, #list, #listView { background: $card; border: 0; }
QLabel { background: transparent; }
QLabel[role="heading"] { font-size: @16px; font-weight: 600; }
QLabel[role="strong"] { font-weight: 600; }
QLabel[role="muted"] { color: $muted; }
QLabel[role="caption"] { font-size: @12px; color: $muted; }
QLabel[role="warn"] { color: $warn; }
QLabel[role="bad"] { color: $bad; }
QLabel[role="code"] { background: $page; border: 1px solid $line; border-radius: 4px; padding: @8px; }
QFrame[role="card"] { background: $card; border: 1px solid $line; border-radius: 8px; }
QFrame[role="note"] { background: $card; border: 0; border-left: 3px solid $warn; }
QFrame[role="foot"] { background: $page; border: 0; border-top: 1px solid $line; }
QFrame[role="line"] { background: $line; border: 0; max-height: 1px; min-height: 1px; }
QPushButton { background: transparent; border: 1px solid $border; border-radius: 6px; padding: @6px @8px; min-height: @18px; }
QPushButton:hover { background: $line; }
QPushButton:focus { border: 2px solid $accent; padding: @5px @7px; }
QPushButton:disabled { color: $disabled; border-color: $line; }
QPushButton[role="main"] { background: $fill; border-color: $fill; color: $onFill; font-weight: 600; }
QPushButton[role="main"]:focus { border-color: $text; }
QPushButton[role="danger"], QPushButton[role="delete"] { color: $bad; }
QPushButton[role="delete"] { border-color: $bad; }
QPushButton[role="key"] { background: $page; font-weight: 600; }
QPushButton[role="key"]:hover { background: $line; }
QPushButton[role="key"][waiting="true"] { background: $selected; border-color: $accent; font-weight: 400; }
QPushButton[role="link"] { border: 0; color: $accent; padding: @3px 0; text-align: left; }
QPushButton[role="link"]:hover, QPushButton[role="link"]:focus { background: transparent; border: 0; padding: @3px 0; text-decoration: underline; }
QPushButton[role="tab"] { border: 0; border-bottom: 3px solid transparent; border-radius: 0; color: $muted; padding: @12px @12px @9px @12px; }
QPushButton[role="tab"]:hover { color: $text; background: transparent; }
QPushButton[role="tab"]:checked { color: $text; font-weight: 600; border-bottom-color: $accent; }
QPushButton[role="tab"]:focus { background: $line; }
QFrame[role="seg"] { border: 1px solid $border; border-radius: 6px; background: transparent; }
QPushButton[role="segment"] { border: 1px solid transparent; border-radius: 4px; padding: @4px @5px; min-height: @18px; }
QPushButton[role="segment"]:checked { background: $fill; color: $onFill; font-weight: 600; }
QPushButton[role="segment"]:disabled:checked { background: $line; color: $disabled; }
QPushButton[role="page"] { border: 1px solid transparent; border-radius: 4px; padding: @4px @5px; min-height: @18px; }
QPushButton[role="page"]:checked { background: $selected; font-weight: 600; }
QPushButton[role="page"]:focus { border-color: $accent; }
QPushButton[role="segment"]:focus { border-color: $accent; }
QPushButton[role="segment"]:checked:focus { border-color: $text; }
QPushButton[role="arrow"] { border: 1px solid transparent; }
QPushButton[role="arrow"]:focus { border: 2px solid $accent; }
QComboBox { background: $card; border: 1px solid $border; border-radius: 6px; padding: @6px @28px @6px @10px; min-height: @18px; }
QComboBox:focus { border-color: $accent; }
QComboBox:disabled { color: $disabled; border-color: $line; }
QComboBox::drop-down { border: 0; width: 0; }
QComboBox QAbstractItemView, QMenu { background: $card; border: 1px solid $border; outline: 0; color: $text; selection-background-color: $selected; selection-color: $text; }
QComboBox QAbstractItemView::item { min-height: @28px; padding: 0 @8px; }
QMenu { padding: @4px; }
QMenu::item { padding: @6px @20px @6px @28px; border-radius: 4px; }
QMenu::indicator { width: @8px; height: @8px; left: @10px; border-radius: @4px; }
QMenu::indicator:checked { background: $accent; }
QMenu::item:selected { background: $selected; }
QMenu::item:disabled { color: $disabled; }
QMenu::separator { height: 1px; background: $line; margin: @4px; }
QLineEdit, QListWidget { background: $page; border: 1px solid $border; border-radius: 6px; padding: @6px @8px; selection-background-color: $fill; }
QLineEdit:focus, QListWidget:focus { border-color: $accent; }
QListWidget { outline: 0; padding: @4px; border-color: $line; }
QListWidget[role="groups"] { background: transparent; border-color: transparent; padding: 0; }
QListWidget[role="groups"]:focus { border-color: $accent; }
QListWidget::item { padding: 0 @8px; border-radius: 6px; color: $text; }
QListWidget::item:hover { background: $line; }
QListWidget::item:selected { background: $selected; font-weight: 600; }
QScrollBar:vertical { background: transparent; width: @12px; margin: 0; }
QScrollBar::handle:vertical { background: $border; border-radius: @3px; min-height: @32px; margin: @3px; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
)";
    const std::pair<const char*, QColor> names[] = {
        {"$page", c.page},     {"$card", c.card},     {"$line", c.line},     {"$selected", c.selected}, {"$text", c.text},
        {"$muted", c.muted},   {"$disabled", c.disabled}, {"$border", c.border}, {"$accent", c.accent},     {"$fill", c.fill},
        {"$onFill", c.onFill}, {"$warn", c.warn},     {"$bad", c.bad}};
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
        w += (fit_ == kEqual || fit_ == kEven ? Widest() : i->sizeHint().width()) + (w ? gap_ : 0);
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
    int own = gap_ * (all - 1);
    for (const QLayoutItem* i : items_) own += i->sizeHint().width();
    const bool equal = fit_ == kEqual || (fit_ == kEven && (columns == all || own > r.width()));
    for (int i = 0; i < items_.size();) {
        int width = 0, height = 0, end = i;
        for (; end < items_.size(); ++end) {
            QSize s = items_[end]->sizeHint();
            if (equal) {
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
            if (equal) s.setWidth((width - gap_ * (n - 1)) / n);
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

QSize Switch::sizeHint() const { return {Px(44), Px(32)}; }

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
}

// ---------------------------------------------------------------- Slider

Slider::Slider(int steps, int value, int tick) : QSlider(Qt::Horizontal), tick_(tick) {
    setRange(0, steps);
    setValue(value);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize Slider::sizeHint() const { return {Px(160), Px(32)}; }
QSize Slider::minimumSizeHint() const { return {Px(80), Px(32)}; }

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
    return {Px(40) + QFontMetrics(bold).horizontalAdvance(text()), Px(32)};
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
    DrawHints(view());
}

void Dropdown::paintEvent(QPaintEvent*) {
    QStyleOptionComboBox o;
    initStyleOption(&o);
    o.currentText = fontMetrics().elidedText(shown.isEmpty() ? currentText() : shown, Qt::ElideRight, width() - Px(42));
    QStylePainter p(this);
    p.drawComplexControl(QStyle::CC_ComboBox, o);
    p.drawControl(QStyle::CE_ComboBoxLabel, o);
    Chevron(p, width() - Px(16), height() / 2.0, true, isEnabled() ? Colors().text : Colors().disabled);
}

// Wide enough for the hints.
void Dropdown::showPopup() {
    int widest = 0;
    for (int i = 0; i < count(); ++i) {
        const QString hint = itemData(i, kHintRole).toString();
        widest = std::max(widest, fontMetrics().horizontalAdvance(itemText(i)) + (hint.isEmpty() ? 0 : Px(24) + fontMetrics().horizontalAdvance(hint)));
    }
    view()->setMinimumWidth(widest + Px(40));
    QComboBox::showPopup();
}

void DrawHints(QAbstractItemView* list) {
    struct Hints : QStyledItemDelegate {
        using QStyledItemDelegate::QStyledItemDelegate;
        void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override {
            QStyledItemDelegate::paint(p, o, i);
            p->setPen(Colors().muted);
            p->setFont(QApplication::font());
            p->drawText(o.rect.adjusted(0, 0, -Px(10), 0), Qt::AlignRight | Qt::AlignVCenter, i.data(kHintRole).toString());
        }
    };
    list->setItemDelegate(new Hints(list));
}

// ---------------------------------------------------------------- ElidedLabel, RowButton, Segment, ArrowButton

ElidedLabel::ElidedLabel(const QString& text, const char* role) : QLabel(text) {
    setTextFormat(Qt::PlainText);
    setProperty("role", role);
}

void ElidedLabel::paintEvent(QPaintEvent*) {
    QStylePainter p(this);
    p.setFont(font());
    p.setPen(palette().color(QPalette::WindowText));
    p.drawText(rect(), alignment(), fontMetrics().elidedText(text(), Qt::ElideRight, width()));
}

RowButton::RowButton(int height) {
    setProperty("role", "game");
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::TabFocus);
    setCheckable(true);
    setMinimumHeight(height);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void RowButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(Px(4), Px(3), -Px(4), -Px(3));
    QPainterPath shape;
    shape.addRoundedRect(r, 6, 6);
    if (isChecked() || underMouse()) p.fillPath(shape, isChecked() ? Colors().selected : Colors().line);
    if (isChecked()) {
        p.setClipPath(shape);
        p.fillRect(QRectF(r.left(), r.top(), 4, r.height()), Colors().accent);
        p.setClipping(false);
    }
    if (!hasFocus()) return;
    p.setPen(QPen(Colors().accent, 2));
    p.drawRoundedRect(r.adjusted(1, 1, -1, -1), 6, 6);
}

Segment::Segment(const QString& text, bool page, bool dot) : QPushButton(text), page_(page), dot_(dot) {
    setProperty("role", page ? "page" : "segment");
    setFocusPolicy(Qt::TabFocus);
    setCheckable(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

int BoldRoom(const QPushButton* b) {
    b->ensurePolished();
    QFont bold = b->font();
    bold.setWeight(QFont::DemiBold);
    return std::max(0, QFontMetrics(bold).horizontalAdvance(b->text()) - b->fontMetrics().horizontalAdvance(b->text()));
}

QSize Segment::sizeHint() const { return QPushButton::sizeHint() + QSize(BoldRoom(this), 0); }

void Segment::paintEvent(QPaintEvent* e) {
    QPushButton::paintEvent(e);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(Colors().accent);
    const double line = Px(3);
    if (page_ && isChecked()) p.drawRoundedRect(QRectF(Px(8), height() - line, width() - 2 * Px(8), line), line / 2, line / 2);
    if (dot_) p.drawEllipse(QPointF((width() + fontMetrics().horizontalAdvance(text())) / 2.0 + Px(6), height() / 2.0), Px(4) / 2.0 + 0.5, Px(4) / 2.0 + 0.5);
}

ArrowButton::ArrowButton(const QString& text, Kind kind, bool open, const QString& count) : QPushButton(text), kind_(kind), open_(open), count_(count) {
    setProperty("role", kind == kList ? "" : "arrow");
    setFocusPolicy(Qt::TabFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize ArrowButton::sizeHint() const {
    return {fontMetrics().horizontalAdvance(text()) + fontMetrics().horizontalAdvance(count_) + Px(44), Px(32)};
}

void ArrowButton::paintEvent(QPaintEvent*) {
    QStyleOptionButton o;
    initStyleOption(&o);
    o.text.clear();
    QStylePainter p(this);
    p.drawControl(QStyle::CE_PushButton, o);
    const Palette& c = Colors();
    p.setPen(c.text);
    p.drawText(rect().adjusted(kind_ == kList ? Px(12) : kind_ == kGroup ? Px(32) : 0, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text());
    if (!count_.isEmpty()) {
        p.setPen(c.muted);
        p.drawText(rect().adjusted(0, 0, -Px(8), 0), Qt::AlignRight | Qt::AlignVCenter, count_);
    }
    Chevron(p, kind_ == kGroup ? Px(16) : kind_ == kList ? width() - Px(16) : width() - Px(6), height() / 2.0, kind_ == kList || open_, kind_ == kList ? c.text : c.muted);
}

// ---------------------------------------------------------------- Picture

Picture::Picture(std::function<QImage(int, int)> draw, bool inset) : draw_(std::move(draw)), inset_(inset) {
    setFixedHeight(Px(58));
    setMinimumWidth(Px(160));
}

void Picture::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const double dpr = devicePixelRatioF(), insetW = inset_ ? Px(64) : 0;
    const QRectF all(1, 1, width() - 2 - (inset_ ? insetW + Px(6) + 2 : 0), height() - 2);
    const int w = std::max(8, (int)(all.width() * dpr)), h = std::max(8, (int)(all.height() * dpr));
    if (image_.width() != w || image_.height() != h) image_ = draw_(w, h);
    p.fillRect(all.adjusted(-1, -1, 1, 1), Colors().border);
    p.drawImage(all, image_);
    QFont small = font();
    small.setPixelSize(Px(12));
    p.setFont(small);
    if (inset_) {
        const auto* bits = (const uint32_t*)image_.constBits();
        const SampleInset in = MakeSampleInset(std::vector<uint32_t>(bits, bits + (size_t)w * h), w, h, (int)(insetW * dpr));
        const QRectF part(width() - 1 - insetW, 1, insetW, height() - 2);
        p.fillRect(part.adjusted(-1, -1, 1, 1), Colors().border);
        p.drawImage(part, QImage((const uchar*)in.px.data(), in.width, h, in.width * 4, QImage::Format_RGB32));
        const QRectF mark(1 + in.x / dpr, 1 + in.y / dpr, in.w / dpr, in.h / dpr);   // the enlarged part
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::black, 3));
        p.drawRect(mark);
        p.setPen(QPen(Qt::white, 1));
        p.drawRect(mark);
        const QRectF label(part.right() - Px(22), part.bottom() - Px(16), Px(22), Px(16));
        p.fillRect(label, QColor(20, 22, 26));
        p.setPen(QColor(235, 238, 242));
        p.drawText(label, Qt::AlignCenter, "4\u00d7");
    }
    if (name.isEmpty()) return;
    const QRectF strip(all.left(), all.bottom() - Px(20), all.width(), Px(20));
    p.fillRect(strip, QColor(20, 22, 26));   // on the picture, so the same in both themes
    p.setPen(QColor(235, 238, 242));
    p.drawText(strip.adjusted(Px(6), 0, -Px(4), 0), Qt::AlignVCenter, p.fontMetrics().elidedText(name, Qt::ElideRight, (int)strip.width() - Px(10)));
}

}  // namespace phosphor::linux_app
