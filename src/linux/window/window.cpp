#include "window.h"

#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyleHints>
#include <QSysInfo>
#include <QUrl>

#include <algorithm>
#include <clocale>
#include <cmath>
#include <map>
#include <memory>

#include "../../app/game_filter.h"
#include "../../app/textsize.h"
#include "../../common/sample.h"
#include "../../common/version.h"
#include "../keys.h"

namespace phosphor::linux_app {
namespace {

QString Q(const std::string& s) { return QString::fromStdString(s); }
QString Q(const wchar_t* s) { return QString::fromWCharArray(s); }

QLabel* Text(const QString& text, const char* role = "", bool wrap = true) {
    auto* l = new QLabel(text);
    l->setTextFormat(Qt::PlainText);
    l->setProperty("role", role);
    l->setWordWrap(wrap);
    return l;
}

template <typename Fn>
QPushButton* Button(const QString& text, const char* role, Fn fn) {
    auto* b = new QPushButton(text);
    b->setProperty("role", role);
    b->setObjectName(QString(role) + text);
    b->setFocusPolicy(Qt::TabFocus);
    b->setAutoDefault(false);
    b->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    QObject::connect(b, &QPushButton::clicked, b, fn);
    return b;
}

// What a control does, for the pointer and for screen readers. Rich text, so long ones wrap.
void SetTip(QWidget* w, const QString& tip) {
    if (tip.isEmpty()) return;
    w->setToolTip("<p>" + tip.toHtmlEscaped() + "</p>");
    w->setAccessibleDescription(tip);
}

QVBoxLayout* Card(QBoxLayout* into, const char* role = "card") {
    auto* f = new QFrame;
    f->setProperty("role", role);
    auto* l = new QVBoxLayout(f);
    l->setContentsMargins(Px(16), Px(12), Px(16), Px(12));
    l->setSpacing(0);
    into->addWidget(f);
    return l;
}

QFrame* Rule() {
    auto* f = new QFrame;
    f->setProperty("role", "line");
    return f;
}

// Widgets in a row that wraps when the window is narrow.
QWidget* Flow(const std::vector<QWidget*>& widgets, int gap = 12, FlowLayout::Fit fit = FlowLayout::kOwn) {
    auto* w = new QWidget;
    auto* l = new FlowLayout(Px(gap), fit);
    for (QWidget* x : widgets) l->addWidget(x);
    w->setLayout(l);
    QSizePolicy p(QSizePolicy::Expanding, QSizePolicy::Preferred);
    p.setHeightForWidth(true);
    w->setSizePolicy(p);
    return w;
}

// Buttons in a row: equally wide, and together as wide as the page.
QWidget* Buttons(const std::vector<QWidget*>& buttons) {
    if (buttons.size() < 2) return Flow(buttons);
    for (QWidget* b : buttons) b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return Flow(buttons, 8, FlowLayout::kEqual);
}

// tabs: the choices are pages or lists, not a setting.
template <typename Fn>
QWidget* Segments(const QString& name, const QStringList& labels, int current, Fn picked, FlowLayout::Fit fit = FlowLayout::kEven, bool tabs = false) {
    auto* f = new QFrame;
    f->setProperty("role", "seg");
    f->setAccessibleName(name);
    auto* l = new FlowLayout(Px(2), fit);
    l->setContentsMargins(Px(2), Px(2), Px(2), Px(2));
    auto* group = new QButtonGroup(f);
    for (int i = 0; i < labels.size(); ++i) {
        auto* b = new Segment(labels[i], tabs, false);
        b->setObjectName(name + labels[i]);
        b->setAccessibleName(name + ": " + labels[i]);
        b->setChecked(i == current);
        group->addButton(b);
        QObject::connect(b, &QPushButton::toggled, b, [=](bool on) { if (on) picked(i); });   // not for a click on the current one
        l->addWidget(b);
    }
    f->setLayout(l);
    QSizePolicy p(QSizePolicy::Expanding, QSizePolicy::Preferred);
    p.setHeightForWidth(true);
    f->setSizePolicy(p);
    return f;
}

template <typename Fn>
Switch* MakeSwitch(const QString& name, bool on, Fn changed) {
    auto* s = new Switch(on);
    s->setObjectName(name);
    s->setAccessibleName(name);
    QObject::connect(s, &QCheckBox::toggled, s, changed);
    return s;
}

// hints: a few words about each choice, at its right in the list.
template <typename Fn>
Dropdown* MakeDropdown(const QString& name, const QStringList& items, int current, Fn picked, const QStringList& hints = {}) {
    auto* d = new Dropdown;
    d->setObjectName(name);
    d->setAccessibleName(name);
    d->addItems(items);
    for (int i = 0; i < hints.size(); ++i) d->setItemData(i, hints[i], kHintRole);
    d->setCurrentIndex(current);
    QObject::connect(d, &QComboBox::currentIndexChanged, d, picked);
    return d;
}

bool g_stack = false;   // the window is too narrow for labels beside their controls

// A setting's name and its control right after it, or below it when the window is narrow. AlignNames puts the controls of
// a card in one column.
QWidget* Row(const QString& name, QWidget* control, const QString& tip = "", double pad = 4) {
    auto* w = new QWidget;
    const bool isSwitch = dynamic_cast<Switch*>(control);
    const bool stack = g_stack && !isSwitch && !qobject_cast<QPushButton*>(control);
    auto* l = new QBoxLayout(stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, w);
    l->setContentsMargins(0, Px(pad), 0, Px(pad));
    l->setSpacing(Px(stack ? 4 : 14));
    auto* t = Text(name, "", false);
    if (!stack) t->setObjectName("rowName");
    if (!tip.isEmpty()) SetTip(t, tip), SetTip(control, tip);
    if (auto* b = qobject_cast<QPushButton*>(control)) b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    l->addWidget(t);
    l->addWidget(control, isSwitch ? 0 : 1);
    if (isSwitch) l->addStretch(1);
    return w;
}

// In a list of only names and switches the switches are at the right edge, unless that is far from the names.
QWidget* SwitchRow(const QString& name, Switch* control, const QString& tip, int width) {
    QWidget* w = Row(name, control, tip);
    if (width > Px(450)) return w;
    auto* l = static_cast<QBoxLayout*>(w->layout());
    l->itemAt(0)->widget()->setObjectName("switchName");
    l->insertItem(1, l->takeAt(2));   // the stretch goes between them
    return w;
}

// On the CRT filter tab: higher rows, with a line between them.
QWidget* SetRow(const QString& name, QWidget* control, const QString& tip = "") { return Row(name, control, tip, 9); }

// In the card of the CRT models, whose rows reach further out than the rest.
QWidget* Inset(QWidget* inside) {
    auto* w = new QWidget;
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(Px(8), 0, Px(8), 0);
    l->addWidget(inside);
    return w;
}

// A list that scrolls by itself; Render() keeps its place.
std::pair<QScrollArea*, QVBoxLayout*> List() {
    struct Area : QScrollArea {
        QSize sizeHint() const override { return minimumSize(); }   // takes the room left over, however long the list is
    };
    auto* area = new Area;
    area->setObjectName("list");
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setFocusPolicy(Qt::NoFocus);
    auto* inside = new QWidget;
    inside->setObjectName("listView");
    auto* l = new QVBoxLayout(inside);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
    area->setWidget(inside);
    return {area, l};
}

// A built-in preset's name without its category, which its group shows.
QString PresetTitle(const PresetEntry& e) { return Q(e.builtIn ? SplitPresetName(e.preset.name).title : e.preset.name); }

// A slider with its value behind it.
QWidget* SliderBox(Slider* slider, QLabel* value) {
    auto* box = new QWidget;
    auto* l = new QHBoxLayout(box);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(Px(12));
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    value->setMinimumWidth(Px(52));
    l->addWidget(slider, 1);
    l->addWidget(value);
    return box;
}

// Makes the names of a card as wide as its longest. others: names on the card's other pages, so the column stays put.
void AlignNames(QWidget* card, const QStringList& others = {}) {
    const auto names = card->findChildren<QLabel*>("rowName");
    int widest = 0;
    for (const QLabel* t : names) widest = std::max(widest, t->sizeHint().width());
    if (!names.isEmpty())
        for (const QString& o : others) {
            names[0]->ensurePolished();
            widest = std::max(widest, names[0]->fontMetrics().horizontalAdvance(o));
        }
    for (QLabel* t : names) t->setFixedWidth(widest);
}

QPushButton* Link(const QString& text, const QString& url) {
    auto* b = Button(text, "link", [url] { QDesktopServices::openUrl(QUrl(url)); });
    b->setToolTip(url);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

const QString kSource = "https://github.com/EeK9X/Phosphor", kGuide = kSource + "/blob/main/docs/GUIDE.md";

// topic: what screen readers hear. section: of the guide.
QPushButton* LearnMore(const QString& topic, const QString& section) {
    auto* b = Link("Learn more", kGuide + "#" + section);
    b->setAccessibleName("Learn more about " + topic);
    return b;
}

void CopyText(QPushButton* from, const QString& text) {
    const QString name = from->text();
    if (name == "Copied") return;
    QGuiApplication::clipboard()->setText(text);
    from->setText("Copied");
    QTimer::singleShot(2000, from, [from, name] { from->setText(name); });
}

// A preset file dragged onto a window.
QString DroppedPreset(const QDropEvent* e) {
    const auto urls = e->mimeData()->urls();
    return urls.size() == 1 && urls[0].isLocalFile() && urls[0].path().endsWith(kPresetExtension) ? urls[0].toLocalFile() : QString();
}

// A dialog in the window's own look, as wide as its text needs. Returns its layout; buttons go in last, in a band of their own.
struct Dialog : QDialog {
    QVBoxLayout* box;
    QWidget* dim;
    Dialog(QWidget* parent, const QString& title) : QDialog(parent) {
        setWindowTitle(title);
        setModal(true);
        auto* all = new QVBoxLayout(this);
        all->setContentsMargins(0, 0, 0, 0);
        all->setSpacing(0);
        auto* body = new QWidget;
        box = new QVBoxLayout(body);
        box->setContentsMargins(Px(24), Px(20), Px(24), Px(20));
        box->setSpacing(Px(8));
        box->addWidget(Text(title, "heading"));
        all->addWidget(body, 1);
        // The window behind is dimmed as on Windows (30% black), so the dialog stands out.
        dim = new QWidget(parent->window());
        dim->setObjectName("dim");
        dim->setAttribute(Qt::WA_StyledBackground);
        dim->setStyleSheet("background: rgba(0, 0, 0, 77);");
        dim->resize(QGuiApplication::primaryScreen()->virtualSize());   // cut off at the window's edges, whatever its size
        dim->show();
    }
    ~Dialog() override { delete dim; }
    // left: a text before the buttons, which are equally wide.
    void Foot(const std::vector<QPushButton*>& buttons, QLabel* left = nullptr) {
        auto* foot = new QFrame;
        foot->setProperty("role", "foot");
        auto* l = new QHBoxLayout(foot);
        l->setContentsMargins(Px(24), Px(15), Px(24), Px(16));
        l->setSpacing(Px(8));
        if (left) l->addWidget(left, 1);
        else l->addStretch(1);
        int widest = Px(104);
        for (QPushButton* b : buttons) b->ensurePolished(), widest = std::max(widest, b->sizeHint().width());
        for (QPushButton* b : buttons) b->setFixedWidth(widest), l->addWidget(b);
        layout()->addWidget(foot);
    }
    // The first button is the one Enter presses.
    // deletes: the first button is red, and Enter means the last one, Cancel.
    void Buttons(const std::vector<std::pair<QString, int>>& buttons, bool deletes = false) {
        std::vector<QPushButton*> row;
        for (const auto& [text, code] : buttons) {
            auto* b = Button(text, !row.empty() ? "" : deletes ? "delete" : "main", [this, code = code] { done(code); });
            b->setDefault(deletes ? row.size() + 1 == buttons.size() : row.empty());
            row.push_back(b);
        }
        Foot(row);
    }
    // A name and a field to type in.
    QLineEdit* Field(const QString& name, const QString& text, const QString& placeholder, size_t max) {
        auto* e = new QLineEdit(text);
        e->setObjectName(name);
        e->setAccessibleName(name);
        e->setPlaceholderText(placeholder);
        e->setMaxLength((int)max);
        box->addWidget(Row(name, e, "", 0));
        return e;
    }
    int Run(int width = 440) {
        AlignNames(this);
        const QRect room = parentWidget()->screen()->availableGeometry();
        const int w = std::min(Px(width), room.width() - 40);
        setMinimumWidth(w);
        resize(w, std::min(std::max(layout()->totalHeightForWidth(w), layout()->totalSizeHint().height()), room.height() - 60));
        return exec();
    }
};

struct SliderDef {
    const char* label;
    float Settings::*field;
    float lo, hi, step;
    float neutral;   // marked with a tick, below lo for none
    enum { kPercent, kDecimal, kKelvin } format;
    bool look;       // belongs to the CRT model
    const char* tip;
};
using S = Settings;

const SliderDef kScan = {"Scanlines", &S::scanStrength, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "Darkness between lines."};
const SliderDef kMaskStrength = {"Mask strength", &S::maskStrength, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "Higher: more CRT, darker."};
const SliderDef kHighlights = {"Mask highlights", &S::maskHighlights, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "Higher keeps the pattern visible in whites."};
const SliderDef kRinging = {"Edge ringing", &S::ringing, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "Halos along sharp edges."};
const SliderDef kBlur = {"Blur", &S::blur, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "Analog-style horizontal blur."};
const SliderDef kGlow = {"Glow", &S::glow, 0, .5f, .01f, -1, SliderDef::kPercent, true,
    "Glow around bright areas."};
const SliderDef kGamma = {"CRT gamma", &S::gamma, 1.8f, 2.8f, .01f, -1, SliderDef::kDecimal, true,
    "Higher: deeper shadows. 2.20: unchanged. CRTs: about 2.4."};
const SliderDef kWhite = {"White point", &S::temperature, 5000, 9300, 100, 6500, SliderDef::kKelvin, true,
    "6500 K: standard. 9300 K: bluer, Japanese TVs."};
const SliderDef kSaturation = {"Saturation", &S::saturation, 0, 2, .01f, 1, SliderDef::kPercent, true,
    ""};
const SliderDef kBrightness = {"Brightness", &S::brightness, .5f, 1.5f, .01f, 1, SliderDef::kPercent, true,
    "Offsets darkening from scanlines and mask."};
const SliderDef kCurve = {"Screen curve", &S::curve, 0, 1, .01f, -1, SliderDef::kPercent, false,
    "0% is flat."};
const SliderDef kFringing = {"Color fringing", &S::convergence, 0, 1, .01f, -1, SliderDef::kPercent, false,
    "Color fringing toward the corners."};
const SliderDef kFocus = {"Corner softness", &S::cornerFocus, 0, 1, .01f, -1, SliderDef::kPercent, false,
    "Softer corners."};
const SliderDef kBlack = {"Black level", &S::blackLevel, 0, .1f, .005f, -1, SliderDef::kPercent, false,
    "Lifts black for very dark games."};
const SliderDef kBezelWidth = {"Bezel width", &S::bezelSize, .5f, 1.5f, .01f, 1, SliderDef::kPercent, false,
    ""};
const SliderDef kReflection = {"Reflection", &S::bezelReflect, 0, 2, .01f, 1, SliderDef::kPercent, false,
    ""};
const SliderDef kEdgeGlow = {"Edge glow", &S::bezelGlow, 0, 1, .01f, -1, SliderDef::kPercent, false,
    "Picture glow on the inner border."};

QString ValueText(const SliderDef& d, float v) {
    if (d.format == SliderDef::kDecimal) return QString::number(v, 'f', 2);
    if (d.format == SliderDef::kKelvin) return QString("%1 K").arg(std::lround(v));
    const double percent = std::round(v * 1000) / 10;
    return QString::number(percent, 'f', d.step < .01f && percent != std::floor(percent) ? 1 : 0) + "%";
}

const QStringList kPages = {"Picture", "Screen", "Signal", "Color", "Tube", "Bezel"};
const int kPhosphorOrder[] = {0, 1, 3, 2};   // list position -> saved value

struct KeyRow {
    const char* label;
    unsigned Hotkeys::*key;
};
const KeyRow kKeys[] = {{"Open settings", &Hotkeys::settings}, {"Filter on/off", &Hotkeys::toggle}, {"Hold to compare", &Hotkeys::compare},
                        {"Reload settings", &Hotkeys::reload},
                        {"Next profile", &Hotkeys::nextProfile}, {"Previous preset", &Hotkeys::presetPrev}, {"Next preset", &Hotkeys::presetNext},
                        {"Next mask", &Hotkeys::mask}, {"More lines", &Hotkeys::moreLines}, {"Fewer lines", &Hotkeys::fewerLines}};
constexpr int kAppKeys = 4;   // the first ones; the rest change the look

// Games: how the list is sorted, and what it shows. The same numbers in phosphor.ini as on Windows.
const char* const kSorts[] = {"Last played", "A to Z", "Date added"};
const char* const kShows[] = {"All games", "On", "Off"};

QString KeyText(unsigned code) { return code ? Q(HotkeyName(code)) : QString("Not set"); }

}  // namespace

unsigned WindowsKey(unsigned scanCode) {
    if (scanCode > 8)
        for (unsigned vk = 1; vk < 255; ++vk)
            if (keys::EvdevCode(vk) == scanCode - 8) return vk;   // X11 and Wayland count from 8
    return 0;
}

// ---------------------------------------------------------------- the window

// Qt takes the system's: with a decimal comma, "0.45" in the settings would read as 0.
Window::PointDecimals::PointDecimals() { std::setlocale(LC_NUMERIC, "C"); }

Window::Window(const QString& folder) : folder_(folder) {
    setObjectName("page");
    setWindowTitle("Phosphor " PHOSPHOR_VERSION_STRING);
    setAcceptDrops(true);
    textSize_ = textsize::Normalize(std::atoi(ReadIniValue("app", "text_size").c_str()));
    theme_ = std::clamp(std::atoi(ReadIniValue("app", "theme").c_str()), 0, 2);
    experimental_ = ReadIniValue("app", "update_channel") == "experimental";
    checkAtStart_ = ReadIniValue("app", "update_check") != "0";
    sort_ = std::clamp(std::atoi(ReadIniValue("app", "games_sort").c_str()), 0, 2);
    show_ = std::clamp(std::atoi(ReadIniValue("app", "games_show").c_str()), 0, 2);
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(0);
    view_ = new QScrollArea;
    view_->setObjectName("pages");
    view_->setWidgetResizable(true);
    view_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view_->setFocusPolicy(Qt::NoFocus);
    all->addWidget(view_, 1);
    setFocusPolicy(Qt::ClickFocus);   // no control starts out with the keyboard, and shortcuts can be typed here
    setMinimumSize(480, 380);
    if (const QScreen* s = QGuiApplication::primaryScreen()) {
        auto height = [](const QScreen* q) { return (int)std::lround(std::min(q->size().width(), q->size().height()) * q->devicePixelRatio()); };
        edit_.screenHeight = height(s);
        for (const QScreen* q : QGuiApplication::screens()) edit_.screens.push_back(height(q));
        if (qEnvironmentVariableIsSet("PHOSPHOR_FIRST_START")) edit_.FitDefaults();   // the launcher just made the settings
    }
    if (edit_.HasRunning() && !edit_.Running().antiCheat[0]) edit_.Select(edit_.RunningGame().exe);
    ApplyTheme();
    ResetSize();
    QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        if (theme_ == 2) ApplyTheme();
    });
    QObject::connect(&poll_, &QTimer::timeout, this, [this] { Refresh(); });
    poll_.start(500);
    findTimer_.setSingleShot(true);
    QObject::connect(&findTimer_, &QTimer::timeout, this, [this] {
        if (!find_ || findPaused_ || !isActiveWindow()) return;
        const unsigned long long frames = edit_.Running().status.frames;
        if (frames != findFrames_) {   // a slow game
            findFrames_ = frames;
            findTimer_.start(4000);
            return;
        }
        findPaused_ = true;
        Later();
        Tell("The game is paused", "It shows no new pictures while Phosphor is in front. Play for a few seconds, then come back for the answer.");
        FoundLinesDialog();   // it may have come meanwhile
    });
    QTimer::singleShot(10000, this, [this] {
        const long long now = QDateTime::currentSecsSinceEpoch(), last = std::atoll(ReadIniValue("app", "update_last").c_str());
        if (checkAtStart_ && !checking_ && CheckDue(last, now)) CheckUpdates(true);
    });
}

void Window::ApplyTheme() {
    const bool light = theme_ == 1 || (theme_ == 2 && QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Light);
    ApplyLook(!light, textSize_);
    Render();
}

void Window::SetTheme(int theme) {
    theme_ = theme;
    Saved(linux_store::SetAppValue("app", "theme", std::to_string(theme)));
    ApplyTheme();
}

void Window::SetTextSize(int percent) {
    textSize_ = textsize::Normalize(percent);
    Saved(linux_store::SetAppValue("app", "text_size", std::to_string(textSize_)));
    ApplyTheme();
    if (!isMaximized() && !isFullScreen()) ResetSize();
}

// As large as the pages need at this text size.
void Window::ResetSize() {
    const QSize room = screen()->availableGeometry().size();
    resize(std::min(Px(720), room.width() - 20), std::min(Px(604), room.height() - 60));
}

void Window::Saved(bool ok) {
    if (ok || told_) return;
    told_ = true;   // once: every later change would fail the same way
    QTimer::singleShot(0, this, [this] {
        Tell("Couldn't save your changes", "Phosphor can't write to " + Q(DataDir()) + ". Changes last until you close this window.");
    });
}

bool Window::Wide() const { return width() >= Px(700); }

void Window::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    if (Wide() != wide_ || (width() < Px(440)) != stack_) Later();
}

void Window::Refresh() {
    const bool wasRunning = edit_.HasRunning();
    NoteSeen();   // before the poll, which forgets a game that has ended
    const bool changed = edit_.Poll();
    NoteSeen();
    const StatusBlock& s = edit_.Running().status;
    if (edit_.HasRunning() && edit_.Running().status.pid != undrawnPid_) {   // another game: its own 5 seconds
        undrawnPid_ = edit_.Running().status.pid;
        undrawn_.invalidate();
    }
    if (!edit_.HasRunning() || edit_.Running().antiCheat[0] || !s.filterOn || s.output != 0) undrawn_.invalidate();
    else if (!undrawn_.isValid()) undrawn_.start();
    const bool late = undrawn_.isValid() && NothingDrawn(true, 0, (uint64_t)undrawn_.elapsed());
    if (!changed && late == late_) {   // only the time it takes, in the tooltip
        if (auto* line = findChild<QLabel*>("status")) SetTip(line, CardStatus().tip);
        return;
    }
    late_ = late;
    if (edit_.HasRunning() && !wasRunning && !edit_.Running().antiCheat[0]) edit_.Select(edit_.RunningGame().exe);
    if (find_ && !edit_.HasRunning()) find_ = 0;
    if (edit_.TakeOpenSettings()) OpenOverGame();
    FoundLinesDialog();
    Later();
}

// The window comes up on the filter tab with that game; an open dialog comes up as it is.
void Window::OpenOverGame() {
    overGame_ = true;
    QWidget* front = QApplication::activeModalWidget();
    if (!front) {
        edit_.Select(edit_.RunningGame().exe);
        Show(kFilter);
        front = this;
    }
    setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    front->raise();
    front->activateWindow();
}

// Back from the game: the answer waited until now.
void Window::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() != QEvent::ActivationChange || !find_ || !isActiveWindow()) return;
    if (!findPaused_) findTimer_.start(4000);   // it stops while the window isn't in front
    QTimer::singleShot(0, this, [this] { FoundLinesDialog(); });
}

void Window::FindLines() {
    find_ = edit_.AskLines();
    if (!find_) return;
    findFor_ = edit_.Selected();
    findPaused_ = false;
    findFrames_ = edit_.Running().status.frames;
    findTimer_.start(4000);
    Later();
}

void Window::FoundLinesDialog() {
    FoundLines f;
    if (!find_ || !isActiveWindow() || !edit_.Found(find_, f) || QApplication::activeModalWidget()) return;
    find_ = 0;
    findTimer_.stop();
    Later();
    if (edit_.Selected() != findFor_) return;
    if (!f.lines)
        return Tell("Couldn't tell the resolution",
                    "The game may smooth its picture. Try again in a busier scene, or pick the console's resolution from the list.");
    Dialog d(this, "This game draws " + Q(FoundSize(f)));
    const std::string text = FoundText(edit_.Look(), f);
    if (!text.empty()) d.box->addWidget(Text(Q(text)));
    d.Buttons({{"Use " + Q(FoundSize(f)), 1}, {"Cancel", 0}});
    if (d.Run() != 1 || edit_.Selected() != findFor_) return;
    Settings n = edit_.Look();
    UseFound(n, f);
    edit_.Change(n, false);
    Later();
}

void Window::Later() {
    Saved(!edit_.SaveFailed());
    if (pending_) return;
    pending_ = true;
    QTimer::singleShot(0, this, [this] {
        pending_ = false;
        // Not while a slider or a list is in the person's hand: that would take it away.
        if (QApplication::mouseButtons() != Qt::NoButton || QApplication::activePopupWidget()) {
            QTimer::singleShot(100, this, [this] { Later(); });
            return;
        }
        Render();
    });
}

void Window::Show(Tab tab) {
    tab_ = tab;
    capture_ = -1;
    captureNote_.clear();
    looks_ = -1;
    openGroup_.reset();
    reveal_ = true;
    view_->verticalScrollBar()->setValue(0);
    Later();
}

void Window::Render() {
    const QWidget* focus = focusWidget();
    const QString name = focus ? focus->objectName() : QString();
    const int scroll = view_->verticalScrollBar()->value();
    if (auto* list = view_->findChild<QScrollArea*>("list")) listScroll_ = list->verticalScrollBar()->value();
    wide_ = Wide();
    stack_ = g_stack = width() < Px(440);
    setUpdatesEnabled(false);
    Header();
    shown_ = nullptr;
    auto* page = new QWidget;
    page->setObjectName("view");
    auto* l = new QVBoxLayout(page);
    l->setContentsMargins(Px(24), Px(16), Px(24), Px(tab_ == kFilter ? 12 : 16));
    l->setSpacing(Px(12));
    if (tab_ == kGames) GamesTab(l);
    else if (tab_ == kFilter) FilterTab(l);
    else if (tab_ == kShortcuts) ShortcutsTab(l);
    else OptionsTab(l);
    Footer();
    if (QWidget* old = view_->takeWidget()) old->deleteLater();
    view_->setWidget(page);
    for (QFrame* card : page->findChildren<QFrame*>())
        if (card->property("role") == "card") AlignNames(card, card->property("names").toStringList());
    setUpdatesEnabled(true);
    header_->show();   // Qt does it later; the layout leaves no room for hidden ones
    if (footer_) footer_->show();
    layout()->activate();
    page->layout()->activate();
    view_->verticalScrollBar()->setValue(scroll);
    if (auto* list = page->findChild<QScrollArea*>("list")) {
        if (!reveal_) list->verticalScrollBar()->setValue(listScroll_);
        else if (shown_) list->ensureWidgetVisible(shown_, 0, openGroup_ ? list->height() : Px(8));
    }
    reveal_ = false;
    if (!name.isEmpty())
        for (QWidget* w : findChildren<QWidget*>(name))
            if (w->isEnabled() && w != focus) { w->setFocus(Qt::OtherFocusReason); break; }
    if (!focusWidget()) setFocus();
    if (auto* dim = findChild<QWidget*>("dim", Qt::FindDirectChildrenOnly)) dim->raise();   // a dialog is open
}

void Window::Header() {
    delete header_;
    header_ = new QWidget;
    auto* l = new QVBoxLayout(header_);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
    const char* names[] = {"Games", "CRT filter", "Shortcuts", "Options"};
    std::vector<QWidget*> tabs;
    for (int i = 0; i < 4; ++i) {
        const bool dot = i == kGames && newer_ && tab_ != kGames;
        auto* b = Button(QString(names[i]) + (dot ? " \u2022" : ""), "tab", [this, i] { Show((Tab)i); });
        b->setObjectName(names[i]);
        if (dot) b->setAccessibleName("Games, a newer version is out");
        b->setCheckable(true);
        b->setChecked(i == tab_);
        b->setMinimumWidth(std::max(b->sizeHint().width() + BoldRoom(b), wide_ ? Px(84) : 0));
        tabs.push_back(b);
    }
    auto* row = Flow(tabs, 8);
    row->layout()->setContentsMargins(Px(wide_ ? 28 : 12), 0, Px(12), 0);
    l->addWidget(row);
    l->addWidget(Rule());
    static_cast<QVBoxLayout*>(layout())->insertWidget(0, header_);
}

// The box that saves, always in view.
void Window::Footer() {
    delete footer_;
    footer_ = nullptr;
    if (tab_ != kFilter) return;
    footer_ = new QWidget;
    auto* page = new QVBoxLayout(footer_);
    page->setContentsMargins(Px(24), 0, Px(24), Px(16));
    auto* card = Card(page);
    card->setContentsMargins(Px(16), Px(7), Px(16), Px(7));
    card->setSpacing(Px(8));
    const Profiles& book = edit_.Book();
    const SaveBar bar = edit_.Bar();
    auto* left = new QHBoxLayout;
    left->setSpacing(Px(14));
    if (book.shared) {
        left->addWidget(Button("Reset to defaults", "", [this] {
            if (!Ask("Reset the default settings?", "Games set to Default go back to Phosphor's original look. Profiles and presets stay as they are.", "Reset")) return;
            edit_.ResetDefaults();
            Later();
        }));
    } else {
        if (!stack_) left->addWidget(Text("Profile", "", false));
        left->addWidget(ProfileButtons(edit_.Selected(), book, true));
    }
    left->addStretch(1);
    auto* undo = Button("Undo changes", "", [this] {
        edit_.Undo();
        Later();
    });
    SetTip(undo, "Back to what you last saved.");
    undo->setEnabled(bar.canUndo);
    std::vector<QWidget*> buttons = {undo};
    if (bar.showSave) {
        buttons.push_back(Button(QString::fromStdWString(bar.save), bar.waiting ? "main" : "", [this] { SaveLook(); }));
        buttons.back()->setObjectName("Save");
        buttons.back()->setEnabled(bar.canSave);
    }
    QWidget* both = Buttons(buttons);
    auto* status = Text(Q(bar.status), bar.waiting ? "" : "muted", false);
    if (wide_) {
        const int room = width() - Px(2 * (24 + 16) + 28 + 16) - left->sizeHint().width() - status->sizeHint().width(), need = both->sizeHint().width();
        both->setFixedWidth(std::max(Px(240), need > room ? 0 : need));   // or one above the other
        left->addWidget(status);
        left->addWidget(both);
        card->addLayout(left);
    } else {
        card->addLayout(left);
        if (!status->text().isEmpty()) left->addWidget(status);
        else delete status;
        card->addWidget(both);
    }
    layout()->addWidget(footer_);
}

// ---------------------------------------------------------------- Games

namespace {
const char* ApiName(uint32_t api) {
    static const char* const names[] = {"", "Vulkan", "DirectX 12", "DirectX 11", "DirectX 10", "OpenGL", "DirectX 9"};
    return api < std::size(names) ? names[api] : "";
}
}  // namespace

Window::CardLine Window::CardStatus() const {
    if (!edit_.HasRunning()) return {"Start a game and it shows up here", "muted", "The game has to start with Phosphor. Add a game shows how."};
    const auto& g = edit_.RunningGame();
    const StatusBlock& s = edit_.Running().status;
    if (edit_.Running().antiCheat[0])
        return {"The filter stays out: this game has anti-cheat", "bad",
                QString("%1 found. It can treat a filter as cheating. You can clear the game's Launch Options.").arg(edit_.Running().antiCheat)};
    const bool on = edit_.FilterOn(g.exe);
    if (s.output == 2)
        return {"Phosphor can't filter this picture format", "warn", "The game draws in HDR or an unusual format. Turn off HDR in the game.", true};
    if (on && s.output == kOutputCantDraw) return {"The filter can't draw in this game", "bad", "Save a report to get help.", true};
    if (on && s.output == 0) {
        if (late_) return {"The filter hasn't shown yet", "", "If it stays that way, save a report to get help.", true};
        return {"Starting the filter", "", Q(g.exe) + "."};
    }
    QString tip = Q(g.exe) + (g.windows ? ", a Windows game." : ", a Linux game.");
    if (on && s.gpuMs >= 0) tip += QString(" The filter takes %1 ms per frame.").arg(s.gpuMs, 0, 'f', 2);
    const QString api = ApiName(s.api);
    return {api.isEmpty() ? QString("Running") : "Running \u00b7 " + api, "", tip};
}

// Keeps what the card says about the running game, for a report made after it closed.
void Window::NoteSeen() {
    if (!edit_.HasRunning()) return;
    const auto& block = edit_.Running();
    const StatusBlock& s = block.status;
    ReportGame g;
    g.name = edit_.RunningGame().name;
    g.exe = block.exe;
    g.running = true;
    g.card = block.antiCheat[0] ? std::string("Left alone: ") + block.antiCheat : CardStatus().text.toStdString();
    g.facts.push_back(std::string(*ApiName(s.api) ? ApiName(s.api) : "No picture yet") + (edit_.RunningGame().windows ? ", Windows game" : ", Linux game"));
    g.facts.push_back("Pictures: " + std::to_string(s.frames) + ", output " + std::to_string(s.output) + ", drawing " +
                      std::to_string(s.enabled) + ", lines " + std::to_string(s.sourceLines));
    std::erase_if(seen_, [&](const auto& o) { return o.first == g.exe; });
    if (seen_.size() >= 10) seen_.erase(seen_.begin());
    seen_.emplace_back(g.exe, g);
}

// "Save report" (report.h): one file in the data folder, which then opens.
void Window::SaveReport() {
    NoteSeen();
    const auto read = [](const std::string& path) {
        QFile f(Q(path));
        return f.open(QIODevice::ReadOnly) ? f.readAll().toStdString() : std::string();
    };
    ReportInfo r;
    r.made = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm").toStdString();
    r.version = PHOSPHOR_VERSION_STRING " Linux preview";
    r.system = (QSysInfo::prettyProductName() + ", kernel " + QSysInfo::kernelVersion() + ", " + QGuiApplication::platformName() + ", " +
                qEnvironmentVariable("XDG_CURRENT_DESKTOP", "unknown desktop")).toStdString();
    const QDir drm("/sys/class/drm");
    for (const QString& card : drm.entryList({"card?", "card??"})) {
        const QString device = drm.filePath(card + "/device/");
        const std::string vendor = read((device + "vendor").toStdString()), id = read((device + "device").toStdString());
        if (!vendor.empty())
            r.cards.push_back((Q(vendor).trimmed() + ":" + Q(id).trimmed() + ", driver " +
                               QFileInfo(QFileInfo(device + "driver").symLinkTarget()).fileName()).toStdString());
    }
    for (const QScreen* s : QGuiApplication::screens()) {
        const QSize px = s->size() * s->devicePixelRatio();
        r.screens.push_back(QString("%1 x %2, %3 Hz, %4%").arg(px.width()).arg(px.height()).arg(s->refreshRate(), 0, 'f', 0)
                                .arg(s->devicePixelRatio() * 100, 0, 'f', 0).toStdString());
    }
    r.hide = {qEnvironmentVariable("USER").toStdString(), QDir::home().dirName().toStdString(), QSysInfo::machineHostName().toStdString()};
    for (auto it = seen_.rbegin(); it != seen_.rend(); ++it) {
        ReportGame g = it->second;
        g.running = edit_.IsRunning(it->first);
        g.settings = IniSection(read(ProfilePath(it->first)), "profile");
        r.games.push_back(g);
    }
    const std::string ini = read(SettingsPath());
    r.defaults = IniSection(ini, "default");
    r.shortcuts = IniSection(ini, "hotkeys");
    r.log = read(DataDir() + "/phosphor.log");

    QSaveFile file(Q(DataDir() + "/" + kReportFile));
    const std::string text = ReportText(r);
    if (!file.open(QIODevice::WriteOnly) || file.write(text.data(), (qint64)text.size()) != (qint64)text.size() || !file.commit())
        return Tell("Couldn't save the report", "Phosphor can't write to its Data folder.");
    QDesktopServices::openUrl(QUrl::fromLocalFile(Q(DataDir())));
}

QString Window::Line() const { return "\"" + folder_ + "/phosphor\" %command%"; }

void Window::AddSteps(QVBoxLayout* box) {
    const auto code = [](const QString& text) {
        auto* c = Text(text, "code");
        c->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        c->setFocusPolicy(Qt::TabFocus);
        return c;
    };
    QWidget* ways[2];
    QVBoxLayout* steps[2];
    for (int i = 0; i < 2; ++i) {
        ways[i] = new QWidget;
        steps[i] = new QVBoxLayout(ways[i]);
        steps[i]->setContentsMargins(0, 0, 0, 0);
        steps[i]->setSpacing(Px(10));
    }
    box->addWidget(Segments("Add", {"Steam", "Other games"}, steam_ ? 0 : 1, [=, this](int i) {
        steam_ = i == 0;
        ways[1 - i]->hide();
        ways[i]->show();
    }));
    steps[0]->addWidget(Text("1. In Steam, right-click the game, then Properties, General."));
    steps[0]->addWidget(Text("2. Paste this under Launch Options:"));
    steps[0]->addWidget(code(Line()));
    auto* copy = Button("Copy the line", "main", [] {});
    QObject::connect(copy, &QPushButton::clicked, copy, [this, copy] { CopyText(copy, Line()); });
    steps[0]->addWidget(copy);
    steps[0]->addWidget(Text("3. Start the game. It shows up here by itself."));
    steps[0]->addWidget(Text("The line is the same for every game.", "caption"));
    steps[1]->addWidget(Text("1. Start the game or emulator from a terminal or launcher like this:"));
    steps[1]->addWidget(code("\"" + folder_ + "/phosphor\" <game>"));
    steps[1]->addWidget(Text("2. In an emulator, pick its Vulkan renderer."));
    steps[1]->addWidget(Text("For an OpenGL game, add --opengl after phosphor.", "caption"));
    box->addSpacing(Px(12));
    for (QWidget* w : ways) box->addWidget(w);
    ways[steam_ ? 1 : 0]->hide();
}

QWidget* Window::FilterSwitch(const std::string& exe, const QString& name, bool on) {
    auto* s = MakeSwitch("Filter for " + name, on, [this, exe](bool now) {
        edit_.SetFilter(exe, now);
        Later();
    });
    s->setObjectName("Filter" + Q(exe));
    SetTip(s, "Turns the filter on or off." + (edit_.Keys().toggle ? " In the game: " + KeyText(edit_.Keys().toggle) + "." : QString()));
    return s;
}

// The preset or CRT model a look is, and its resolution.
QString Window::LookName(const Settings& s) const {
    const int preset = edit_.PresetOf(s);
    return preset >= 0 ? PresetTitle(edit_.Presets()[preset]) : Q(ModelName(s.model));
}
QString Window::LookText(const Settings& s) const { return LookName(s) + " \u00b7 " + QString::fromStdWString(ResolutionText(s, false)); }

// all: also Default and the next unused profile, "Add". Else the saved ones.
QWidget* Window::ProfileButtons(const std::string& exe, const Profiles& p, bool all) {
    auto* f = new QFrame;
    f->setProperty("role", "seg");
    f->setAccessibleName("Profile");
    f->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto* l = new QHBoxLayout(f);
    l->setContentsMargins(Px(2), Px(2), Px(2), Px(2));
    l->setSpacing(Px(all ? 2 : 0));
    auto* group = new QButtonGroup(f);
    for (int n = all ? 0 : 1; n <= kProfiles; ++n) {
        const bool unused = !p.has[n] && n != p.active;
        if (unused && (!all || n != p.FreeSlot())) continue;
        const QString name = !n ? QString("Default") : unused ? QString("Add") : QString::number(n);
        auto* b = new Segment(name, false, all && p.parked[n] && n != p.active);
        b->setObjectName("profile" + Q(exe) + name);
        b->setAccessibleName("Profile: " + name + (p.parked[n] && n != p.active ? ", not saved yet" : ""));
        b->setMinimumWidth(Px(!all ? 32 : n ? 46 : 64));
        b->setChecked(n == p.active);
        SetTip(b, !n ? QString("Uses the default settings. Saved profiles are kept.")
                  : !p.has[n] ? QString("Starts profile %1 from the look you see.").arg(n)
                              : QString("Profile %1: %2.").arg(n).arg(LookText(n == p.active ? p.live : p.saved[n]).replace(" \u00b7 ", ", ")));
        group->addButton(b);
        QObject::connect(b, &QPushButton::toggled, b, [this, exe, n](bool on) {
            if (!on) return;
            edit_.Select(exe);
            edit_.UseProfile(n);
            looks_ = -1;
            Later();
        });
        l->addWidget(b);
    }
    return f;
}

// The running game, or how one shows up.
QWidget* Window::NowRow() {
    const bool running = edit_.HasRunning(), filtered = running && !edit_.Running().antiCheat[0];
    const std::string exe = running ? edit_.RunningGame().exe : std::string();
    const CardLine line = CardStatus();
    QWidget* w = filtered ? GameButton(exe, Q(edit_.RunningGame().name) + ", running", 71) : new QWidget;
    auto* all = new QBoxLayout(wide_ ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom, w);
    all->setContentsMargins(Px(16), Px(8), Px(15), Px(10));
    all->setSpacing(Px(wide_ ? 12 : 4));
    auto* left = new QVBoxLayout;
    left->setSpacing(0);
    auto* top = new QHBoxLayout;
    top->setSpacing(Px(14));
    auto* name = new ElidedLabel(running ? Q(edit_.RunningGame().name) : QString("No game running"), "heading");
    name->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    top->addWidget(name);
    if (filtered) top->addWidget(FilterSwitch(exe, Q(edit_.RunningGame().name), edit_.FilterOn(exe)));
    top->addStretch(1);
    left->addLayout(top);
    auto* status = Text(line.text, line.role);
    status->setObjectName("status");
    SetTip(status, line.tip);
    status->ensurePolished();
    status->setMaximumWidth(status->fontMetrics().horizontalAdvance(line.text) + 2);
    auto* under = new QHBoxLayout;
    under->setSpacing(Px(12));
    under->addWidget(status, 1);
    if (line.report) under->addWidget(LearnMore("filter problems", "if-the-filter-doesnt-start"));
    under->addStretch(0);
    left->addLayout(under);
    all->addLayout(left, 1);
    if (line.report) {
        auto* report = Button("Save report", "", [this] { SaveReport(); });
        report->setMinimumWidth(Px(132));
        SetTip(report, "Saves a text file for help and opens its folder. Sends nothing.");
        all->addWidget(report);
    } else if (filtered)
        if (const Profiles p = edit_.BookOf(exe); p.Count() > 1) all->addWidget(ProfileButtons(exe, p, false));
    return w;
}

// A game's row: a click selects it, a double-click opens its look.
QWidget* Window::GameButton(const std::string& exe, const QString& name, int height) {
    auto* b = new RowButton(Px(height));
    b->setObjectName("game" + Q(exe));
    b->setAccessibleName(name);
    b->setChecked(edit_.IsSelected(exe));
    if (b->isChecked()) shown_ = b;
    b->installEventFilter(this);
    QObject::connect(b, &QAbstractButton::clicked, b, [this, exe] {
        edit_.Select(exe);
        Later();
    });
    return b;
}

QWidget* Window::GameRow(const linux_store::ListedGame& g) {
    const Profiles p = edit_.BookOf(g.exe);
    const QString name = Q(g.name), look = p.active || p.Changed() ? LookText(p.live) : QString("Default");
    QWidget* w = GameButton(g.exe, name + ", " + look, wide_ ? 44 : 76);
    auto* l = new QGridLayout(w);
    l->setContentsMargins(Px(16), Px(wide_ ? 0 : 6), Px(15), Px(wide_ ? 0 : 6));
    l->setHorizontalSpacing(Px(12));
    l->setVerticalSpacing(0);
    auto *title = new ElidedLabel(name), *about = new ElidedLabel(look, "muted");
    for (ElidedLabel* t : {title, about}) t->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto* profiles = new QWidget;
    auto* box = new QHBoxLayout(profiles);
    box->setContentsMargins(0, 0, 0, 0);
    if (p.Count() > 1) box->addWidget(ProfileButtons(g.exe, p, false));
    box->addStretch(1);
    l->addWidget(title, 0, 0);
    l->addWidget(FilterSwitch(g.exe, name, p.live.enabledAtStart), 0, 1);
    l->addWidget(about, wide_ ? 0 : 1, wide_ ? 2 : 0);
    l->addWidget(profiles, wide_ ? 0 : 1, wide_ ? 3 : 1);
    l->setColumnStretch(0, 1);
    if (wide_) l->setColumnStretch(2, 1);
    profiles->setFixedWidth(Px(102));   // the same columns in every row
    return w;
}

QPushButton* Window::SortButton() {
    QString text = QString(stack_ ? "" : "Sort by: ") + kSorts[sort_];
    if (show_) text += QString(" \u00b7 Show: ") + kShows[show_];
    auto* b = new ArrowButton(text, ArrowButton::kList);
    b->setObjectName("Sort");
    b->setAccessibleName("Sort by: " + QString(kSorts[sort_]) + ", show: " + kShows[show_]);
    SetTip(b, "Sorts and filters the list.");
    QObject::connect(b, &QPushButton::clicked, b, [this, b] {
        auto* menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        const auto add = [&](const char* const (&names)[3], int& value, const char* key) {
            for (int i = 0; i < 3; ++i) {
                QAction* a = menu->addAction(names[i]);
                a->setCheckable(true);
                a->setChecked(i == value);
                QObject::connect(a, &QAction::triggered, this, [this, i, &value, key] {
                    value = i;
                    reveal_ = true;
                    Saved(linux_store::SetAppValue("app", key, std::to_string(i)));
                    Later();
                });
            }
        };
        add(kSorts, sort_, "games_sort");
        menu->addSeparator();
        menu->addAction("Show")->setEnabled(false);
        add(kShows, show_, "games_show");
        menu->setMinimumWidth(b->width());
        menu->popup(b->mapToGlobal(QPoint(0, b->height() + Px(2))));
    });
    return b;
}

// The list: sorted and filtered as the person chose, without the running game, which is above it.
std::vector<linux_store::ListedGame> Window::ListedGames() const {
    auto games = edit_.Games();
    std::erase_if(games, [&](const auto& g) { return edit_.IsRunning(g.exe) || (show_ && edit_.FilterOn(g.exe) != (show_ == 1)); });
    std::stable_sort(games.begin(), games.end(), [&](const auto& a, const auto& b) {
        if (sort_ == 0 && a.played != b.played) return a.played > b.played;
        if (sort_ != 1 && a.added != b.added) return a.added > b.added;
        return QString::compare(Q(a.name), Q(b.name), Qt::CaseInsensitive) < 0;
    });
    return games;
}

void Window::GamesTab(QVBoxLayout* page) {
    const auto& all = edit_.Games();
    if (all.empty() && !edit_.HasRunning()) {
        auto* c = Card(page);
        c->setSpacing(Px(10));
        c->addWidget(Text("Add your first game", "heading"));
        c->addWidget(Text("Phosphor only runs in games you start with it.", "muted"));
        AddSteps(c);
        page->addStretch(1);
        page->addWidget(UpdateButton());
        return;
    }
    auto* card = Card(page);
    card->setContentsMargins(1, 1, 1, Px(11));
    page->setStretch(0, 1);
    card->addWidget(NowRow());
    card->addWidget(Rule());

    auto* head = new QBoxLayout(stack_ ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    head->setContentsMargins(Px(16), Px(6), Px(11), Px(6));
    head->setSpacing(Px(4));
    const size_t others = all.size() - std::count_if(all.begin(), all.end(), [&](const auto& g) { return edit_.IsRunning(g.exe); });
    head->addWidget(Text(QString(edit_.HasRunning() ? "Other games (%1)" : "Your games (%1)").arg(others), "heading", false), 1);
    auto* sort = SortButton();
    if (!stack_) sort->setFixedWidth(Px(272));
    head->addWidget(sort);
    card->addLayout(head);

    auto* defaults = GameButton("", "Default settings", 44);
    SetTip(defaults, "Used by games set to Default.");
    auto* l = new QHBoxLayout(defaults);
    l->setContentsMargins(Px(16), 0, Px(16), 0);
    l->addWidget(Text("Default settings", "", false));
    card->addWidget(defaults);
    card->addWidget(Rule());

    auto [area, list] = List();
    area->setMinimumHeight(Px(132));
    const auto games = ListedGames();
    for (const auto& g : games) list->addWidget(GameRow(g));
    if (games.empty()) {
        auto* none = Text(others ? "No games match" : "No other games yet", "muted");
        none->setContentsMargins(Px(16), Px(12), Px(16), 0);
        list->addWidget(none);
    }
    list->addStretch(1);
    card->addWidget(area, 1);
    card->addWidget(Rule());

    auto* add = Button("Add a game", "", [this] { AddGameDialog(); });
    SetTip(add, "Shows how to start a game with Phosphor.");
    const bool running = edit_.IsRunning(edit_.Selected());
    auto* remove = Button("Remove", "", [this] { RemoveGameDialog(); });
    remove->setEnabled(!edit_.Selected().empty() && !running);
    if (running) SetTip(remove, "Close the game first.");
    auto* look = Button("CRT settings", "", [this] { Show(kFilter); });
    SetTip(look, "Opens the selected game's look. Or double-click the game.");
    QWidget* row = Buttons({add, remove, look});
    row->layout()->setContentsMargins(Px(11), Px(11), Px(11), 0);
    card->addWidget(row);
    page->addSpacing(Px(4));
    page->addWidget(UpdateButton());
}

bool Window::eventFilter(QObject* o, QEvent* e) {
    if (e->type() == QEvent::MouseButtonDblClick && o->property("role") == "game") Show(kFilter);
    return QWidget::eventFilter(o, e);
}

void Window::AddGameDialog() {
    Dialog d(this, "Add a game");
    AddSteps(d.box);
    d.box->addStretch(1);
    d.Buttons({{"Close", 0}});
    d.Run(480);
}

void Window::RemoveGameDialog() {
    const int saved = edit_.Book().Count();
    const bool unsaved = !edit_.Book().Nothing();
    if (!Ask("Remove " + Q(edit_.SelectedName()) + "?",
             (!saved ? QString(unsaved ? "This deletes its unsaved changes. " : "") : saved == 1 ? QString("This deletes its saved profile. ") : QString("This deletes its %1 saved profiles. ").arg(saved)) +
                 "To stop filtering it, also take Phosphor's line out of its Launch Options.", "Remove"))
        return;
    edit_.Remove(std::string(edit_.Selected()));
    Later();
}

// ---------------------------------------------------------------- CRT filter

QImage Window::Sample(const Settings& s, int width, int height) const {
    QSize px(3840, 2160);
    if (const QScreen* at = screen()) px = at->size() * at->devicePixelRatio();
    const double lines = std::clamp(s.sourceLines, 16, 2160);
    SampleView v;
    v.width = width;
    v.height = height;
    v.pixelsPerLine = px.height() / lines;
    if (s.evenLines) v.pixelsPerLine = std::max(1.0, std::floor(v.pixelsPerLine));
    v.gameColumns = s.sourceWidth > 0 ? s.sourceWidth : lines * (s.aspect == 1 || s.aspect == 4 ? 4.0 / 3 : s.aspect == 2 ? 16.0 / 9 : (double)px.width() / px.height());
    std::vector<uint32_t> out;
    RenderSample(s, v, out);
    return QImage((const uchar*)out.data(), width, height, width * 4, QImage::Format_RGB32).copy();
}

bool Window::PresetsShown() const { return looks_ >= 0 ? looks_ == 1 : edit_.ActivePreset() >= 0; }

void Window::PresetList(QVBoxLayout* box) {
    const int active = edit_.ActivePreset();
    const auto groups = edit_.Groups();
    QString open = openGroup_.value_or("");
    if (!openGroup_) {
        for (const PresetGroup& g : groups)
            if (std::find(g.items.begin(), g.items.end(), active) != g.items.end()) open = Q(g.name);
        if (open.isEmpty() && !groups.empty()) open = Q(groups.front().name);
    }
    auto [area, list] = List();
    area->setMinimumHeight(Px(192));
    for (const PresetGroup& g : groups) {
        const QString name = Q(g.name);
        auto* head = new ArrowButton(name, ArrowButton::kGroup, name == open, QString::number(g.items.size()));
        head->setObjectName("group" + name);
        head->setAccessibleName(QString("%1, %2 presets, %3").arg(name).arg(g.items.size()).arg(name == open ? "open" : "closed"));
        QObject::connect(head, &QPushButton::clicked, head, [this, name, open] {
            openGroup_ = name == open ? QString() : name;
            reveal_ = true;
            Later();
        });
        list->addWidget(head);
        if (openGroup_ && name == open) shown_ = head;
        if (name != open) continue;
        for (int i : g.items) {
            const PresetEntry& e = edit_.Presets()[i];
            auto* r = new ModelRow(PresetTitle(e));
            r->setObjectName("preset" + Q(e.path));
            r->setChecked(i == active);
            SetTip(r, PresetTitle(e).size() > 24 ? PresetTitle(e) + ". " + Q(e.preset.description) : Q(e.preset.description));
            QObject::connect(r, &QRadioButton::clicked, r, [this, p = e.preset] {
                edit_.UsePreset(p);
                looks_ = 1;
                Later();
            });
            list->addWidget(r);
            if (i == active && !openGroup_) shown_ = r;
        }
    }
    list->addStretch(1);
    box->addWidget(area, 1);
    auto* browse = Button("Browse all", "", [this] { BrowsePresets(); });
    browse->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    SetTip(browse, "All presets with pictures. Add, import or share your own there.");
    box->addSpacing(Px(8));
    box->addWidget(Inset(browse));
}

void Window::ModelCard(QVBoxLayout* card) {
    const Settings& s = edit_.Look();
    const int preset = edit_.ActivePreset();
    const bool presets = PresetsShown();
    card->setContentsMargins(Px(7), Px(9), Px(7), Px(3));
    card->addWidget(Inset(Segments("Show", {"CRT models", "Presets"}, presets, [this](int i) {
        looks_ = i;
        openGroup_.reset();
        reveal_ = true;
        Later();
    }, FlowLayout::kEven, true)));
    card->addSpacing(Px(6));
    if (presets) PresetList(card);
    else {
        for (int i = 1; i <= kModelCount; ++i) {
            const int m = i % kModelCount;   // Manual comes last
            auto* r = new ModelRow(Q(ModelName(m)));
            r->setObjectName(QString("model%1").arg(m));
            r->setChecked(m == s.model && preset < 0);
            SetTip(r, Q(ModelDescription(m)));
            QObject::connect(r, &QRadioButton::clicked, r, [this, m] {   // the picked one too: it fits the mask to this screen
                edit_.PickModel(m);
                looks_ = 0;
                Later();
            });
            card->addWidget(r);
        }
        card->addStretch(1);
        card->addSpacing(Px(8));
    }
    auto* picture = new Picture([this, s](int w, int h) { return Sample(s, w, h); }, true);
    if (presets != (preset >= 0)) picture->name = LookName(s);   // the list shown doesn't have it
    picture->setAccessibleName("Sample picture with this look");
    SetTip(picture, "Sample: actual size left, 4x right.");
    card->addSpacing(Px(8));
    card->addWidget(Inset(picture));
    card->addSpacing(Px(4));
    card->addWidget(Inset(SwitchRow("Tube and bezel", MakeSwitch("Tube and bezel", s.modelShape, [this](bool on) {
        Settings n = edit_.Look();
        n.modelShape = on;
        ApplyModelShape(n, on ? ShapeModel(n) : (int)kModelCustom);
        edit_.Change(n, false);
        Later();
    }), "Uses the model's curve and bezel.", wide_ ? 0 : width() - Px(48))));
}

void Window::PageRows(QVBoxLayout* card) {
    const Settings s = edit_.Look();
    bool first = true;
    const auto add = [&](QWidget* row) {
        if (!first) card->addWidget(Rule());
        first = false;
        card->addWidget(row);
    };
    // Changes one value and saves. look: it belongs to the CRT model.
    const auto change = [this](bool look, auto set) {
        Settings n = edit_.Look();
        set(n);
        edit_.Change(n, look);
        Later();
    };
    const auto slider = [&](const SliderDef& d) {
        const int steps = (int)std::lround((d.hi - d.lo) / d.step);
        const auto at = [&](float v) { return (int)std::lround((v - d.lo) / d.step); };
        auto* k = new Slider(steps, at(s.*d.field), d.neutral >= d.lo ? at(d.neutral) : -1);
        k->setObjectName(d.label);
        k->setAccessibleName(d.label);
        k->setPageStep(std::max(1, steps / 10));
        auto* value = Text(ValueText(d, s.*d.field), "", false);
        const auto apply = [this, &d, value, k](int step, bool save) {
            k->setProperty("moved", true);
            Settings n = edit_.Look();
            n.*d.field = std::min(d.hi, d.lo + step * d.step);
            value->setText(ValueText(d, n.*d.field));
            edit_.Change(n, d.look, save);
        };
        QObject::connect(k, &QSlider::valueChanged, k, [=, this](int step) {
            apply(step, !k->isSliderDown());
            if (!k->isSliderDown()) Later();
        });
        QObject::connect(k, &QSlider::sliderReleased, k, [=, this] {
            if (k->property("moved").toBool()) apply(k->value(), true);   // a drag saves once, at its end
            Later();
        });
        add(SetRow(d.label, SliderBox(k, value), d.tip));
    };

    const auto hinted = [&](const char* name, const char* label, const std::vector<std::pair<QString, QString>>& choices, int now, auto picked, const char* tip) {
        QStringList names, hints;
        for (const auto& [n, hint] : choices) names << n, hints << hint;
        add(SetRow(label, MakeDropdown(name, names, now, picked, hints), tip));
    };

    switch (page_) {
    case kPagePicture: {
        int n = 0;
        const ResolutionChoice* c = ResolutionChoices(false, &n);
        QStringList items, hints;
        for (int i = 0; i < n; ++i) items << Q(c[i].label), hints << (c[i].hint ? Q(c[i].hint) : QString());
        const int now = ResolutionIndex(s, false);
        const QString own = now < 0 ? QString::fromStdWString(ResolutionText(s, false)) : QString();
        items << "Custom";
        hints << (now < 0 ? own : QString("Type a height and width"));
        auto* d = MakeDropdown("Resolution", items, now < 0 ? n : now, [=](int i) {
            if (i < n) change(false, [i](Settings& look) { ApplyResolution(look, false, i); });
        }, hints);
        d->shown = own;
        QObject::connect(d, &QComboBox::activated, d, [this, n](int i) {   // also when Custom is picked already
            if (i == n) QTimer::singleShot(0, this, [this] { CustomResolution(); });
        });
        QWidget* resolution = d;
        if (edit_.CanFind()) {
            resolution = new QWidget;
            auto* l = new QHBoxLayout(resolution);
            l->setContentsMargins(0, 0, 0, 0);
            l->setSpacing(Px(8));
            auto* find = Button(find_ ? "Looking" : "Find", "", [this] { FindLines(); });
            find->setObjectName("Find");
            find->setFixedWidth(Px(76));
            SetTip(find, "Detects the game's resolution.");
            find->setEnabled(!find_ || findPaused_);
            l->addWidget(d, 1);
            l->addWidget(find);
        }
        add(SetRow("Resolution", resolution, "The console's line count. 3D: upscale in the emulator."));
        add(SetRow("Game type", Segments("Game type", {"3D", "Pixel art"}, s.decimateX ? 1 : 0, [=](int i) {
            change(false, [i](Settings& n) { n.decimateX = i == 1; n.lineAverage = i == 0; });
        }), "3D smooths edges; Pixel art stays crisp."));
        hinted("Shape", "Shape", {{"Fill", "The picture fills the frame"}, {"4:3", "Black bars at the sides (most emulators)"}, {"16:9", "Black bars above and below"},
                                  {"Auto", "Finds the black bars"}, {"Stretch to 4:3", "For DOS and console games that look too wide or too narrow"}},
               std::clamp(s.aspect, 0, 4), [=](int i) { change(false, [i](Settings& n) { n.aspect = i; }); }, "Auto skips black bars. 4:3 fixes stretched games.");
        add(SetRow("Integer scaling", MakeSwitch("Integer scaling", s.evenLines, [=](bool on) {
            change(false, [on](Settings& n) { n.evenLines = on; });
        }), "Equal scanlines; the picture may shrink slightly."));
        slider(kScan);
        break;
    }
    case kPageScreen: {
        int size = 1;
        for (int i = 0; i < (int)std::size(kMaskSizes); ++i)
            if (kMaskSizes[i] == s.maskSize) size = i;
        add(SetRow("Mask", Segments("Mask", {"Off", "Grille", "Slot", "Dot"}, s.mask, [=](int i) { change(true, [i](Settings& n) { n.mask = i; }); }),
                "The tube's color pattern. Grille: Trinitron, PVM. Slot: arcade. Dot: home TVs."));
        // Settings that do nothing right now are hidden: without a mask, a bezel or a curve.
        if (s.mask != 0) add(SetRow("Mask size", Segments("Mask size", {"2 px", "3 px", "4 px", "6 px", "8 px"}, size, [=](int i) {
            change(true, [i](Settings& n) { n.maskSize = kMaskSizes[i]; });
        }), "Pixels per color group. Models and presets pick it for you."));
        if (s.mask != 0) slider(kMaskStrength);
        if (s.mask != 0) slider(kHighlights);
        if (s.mask == 1) add(SetRow("Soft stripes", MakeSwitch("Soft stripes", s.maskSoft, [=](bool on) { change(true, [on](Settings& n) { n.maskSoft = on; }); }),
                "Keeps stripes visible in brights. Grille only."));
        add(SetRow("Vertical game", MakeSwitch("Vertical game", s.verticalGame, [=](bool on) {
            change(false, [on](Settings& n) { n.verticalGame = on; });
        }), "Vertical scanlines, for vertical arcade games."));
        break;
    }
    case kPageSignal:
        hinted("Cable", "Cable", {{"RGB", "Sharpest. Arcade boards, PVMs, SCART"}, {"Component", "YPbPr. PS2, GameCube, Xbox"}, {"S-Video", "Sharp detail, softer color"},
                                  {"Composite", "Soft color, dot crawl"}, {"RF (aerial)", "Softest, with echo and snow"}},
               std::clamp(s.cable, 0, 4), [=](int i) { change(true, [i](Settings& n) { n.cable = i; }); }, "RGB is sharpest; Composite and RF softest.");
        slider(kRinging);
        slider(kBlur);
        slider(kGlow);
        {
            QWidget* dither = SetRow("Dither blending", MakeSwitch("Dither blending", s.ditherBlend, [=](bool on) {
                change(false, [on](Settings& n) { n.ditherBlend = on; });
            }), "Makes dithering look see-through. Set the exact Resolution first.");
            auto* more = LearnMore("dither blending", "dither-blending");
            if (!stack_) static_cast<QBoxLayout*>(dither->layout())->insertWidget(2, more);
            add(dither);
            if (stack_) card->addWidget(more);
        }
        if (s.cable >= 3)
            hinted("Real composite", "Real composite", {{"Off", "Plain soft color, the usual"}, {"PlayStation, Saturn, N64", "Fine dots that crawl along edges"},
                                                        {"NES and SNES", "Rainbow stripes that slant and move"}, {"Mega Drive / Genesis", "Steady rainbows; checkered shading blends"}},
                   std::clamp(s.composite, 0, 3), [=](int i) { change(false, [i](Settings& n) { n.composite = i; }); },
                   "Composite-cable rainbows and blending. Pick the console.");
        break;
    case kPageColor: {
        slider(kGamma);
        slider(kWhite);
        slider(kSaturation);
        const int now = (int)(std::find(std::begin(kPhosphorOrder), std::end(kPhosphorOrder), s.phosphors) - kPhosphorOrder);
        hinted("Phosphors", "Phosphors", {{"Modern (sRGB)", "Today's screens"}, {"US TVs", "Softer reds and greens (SMPTE-C)"}, {"Japanese TVs", "Bluish 9300 K white (NTSC-J)"},
                                          {"European TVs", "PAL-region colors (EBU)"}},
               now % 4, [=](int i) { change(true, [i](Settings& n) { SetPhosphors(n, kPhosphorOrder[i]); }); }, "Regional TV colors. Japanese also sets 9300 K.");
        slider(kBrightness);
        break;
    }
    case kPageTube:
        slider(kCurve);
        if (s.curve > 0) add(SetRow("Curve shape", Segments("Curve shape", {"Round", "Flat top"}, s.curveType == 1, [=](int i) {
            change(false, [i](Settings& n) { n.curveType = i; });
        }), "Round: most TVs. Flat top: Trinitron, PVM, BVM."));
        slider(kFringing);
        slider(kFocus);
        slider(kBlack);
        add(SetRow("Video levels", Segments("Video levels", {"Full", "Limited"}, s.videoLevels == 1, [=](int i) {
            change(false, [i](Settings& n) { n.videoLevels = i; });
        }), "Limited only if blacks look gray."));
        break;
    default: {
        static const char* const hints[] = {"No frame", "Thick frame, soft bevel", "Studio monitor, thin and square", "Narrow frame", "Older TV, round corners"};
        std::vector<std::pair<QString, QString>> bezels;
        for (int i = 0; i < 5; ++i) bezels.push_back({Q(BezelName(i)), hints[i]});
        hinted("Bezel", "Style", bezels, std::clamp(s.bezel, 0, 4), [=](int i) { change(false, [i](Settings& n) { n.bezel = i; }); },
               "A reflective frame around the picture.");
        if (s.bezel == 0) break;
        add(SetRow("Bezel color", Segments("Bezel color", {"Black", "Dark gray"}, s.bezelColor == 1, [=](int i) {
            change(false, [i](Settings& n) { n.bezelColor = i; });
        }), "Black: pixels off on OLED. Dark gray: faint light."));
        add(SetRow("Picture size", Segments("Picture size", {"Full", "Fit bezel", "Fill bars"}, s.bezelExtended ? 2 : s.bezelFit ? 1 : 0, [=](int i) {
            change(false, [i](Settings& n) { n.bezelFit = i == 1; n.bezelExtended = i == 2; });
        }), "Full: bezel if there's room. Fit bezel: smaller picture. Fill bars: bezel over the side bars."));
        slider(kBezelWidth);
        slider(kReflection);
        slider(kEdgeGlow);
    }
    }
}

void Window::CustomResolution() {
    Dialog d(this, "Custom resolution");
    d.box->addWidget(Text("The size the game draws in, before your screen or emulator enlarges it."));
    const Settings s = edit_.Look();
    auto* lines = d.Field("Height", QString::number(std::clamp(s.sourceLines, kCustomLinesMin, kCustomLinesMax)),
                          QString("%1 to %2 lines").arg(kCustomLinesMin).arg(kCustomLinesMax), 4);
    auto* width = d.Field("Width", s.sourceWidth ? QString::number(std::clamp(s.sourceWidth, kCustomWidthMin, kCustomWidthMax)) : QString(),
                          QString("%1 to %2").arg(kCustomWidthMin).arg(kCustomWidthMax), 4);
    d.box->addWidget(Text("Without a width, it follows the picture's shape.", "caption"));
    d.Buttons({{"Use", 1}, {"Cancel", 0}});
    auto* use = d.findChild<QPushButton*>("mainUse");
    const auto check = [=] {
        Settings typed;
        use->setEnabled(ApplyCustomResolution(typed, lines->text().toStdString(), width->text().toStdString()));
    };
    QObject::connect(lines, &QLineEdit::textChanged, use, check);
    QObject::connect(width, &QLineEdit::textChanged, use, check);
    lines->selectAll();
    lines->setFocus();
    if (d.Run() == 1) {
        Settings n = edit_.Look();
        if (ApplyCustomResolution(n, lines->text().toStdString(), width->text().toStdString())) edit_.Change(n, false);
    }
    Later();   // after Cancel the list shows what was picked before
}

void Window::FilterTab(QVBoxLayout* page) {
    auto games = edit_.Games();
    std::stable_sort(games.begin(), games.end(), [](const auto& a, const auto& b) { return QString::compare(Q(a.name), Q(b.name), Qt::CaseInsensitive) < 0; });
    QStringList names = {"Default settings"};
    std::vector<std::string> exes = {""};
    int now = 0;
    for (const auto& g : games) {
        if (edit_.IsSelected(g.exe)) now = (int)exes.size();
        names << Q(g.name) + (edit_.IsRunning(g.exe) ? " (running)" : "");
        exes.push_back(g.exe);
    }
    auto* top = new QHBoxLayout;
    top->setSpacing(Px(14));
    if (!stack_) top->addWidget(Text("Settings for", "muted", false));
    auto* pick = MakeDropdown("Settings for", names, now, [this, exes](int i) {
        edit_.Select(exes[i]);
        looks_ = -1;
        reveal_ = true;
        Later();
    });
    pick->setMaximumWidth(Px(284));
    top->addWidget(pick, 1);
    if (now) top->addWidget(FilterSwitch(edit_.Selected(), Q(edit_.SelectedName()), edit_.FilterOn(edit_.Selected())));
    top->addStretch(wide_ ? 1 : 0);
    page->addLayout(top);

    auto* both = new QBoxLayout(wide_ ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    both->setSpacing(Px(12));
    ModelCard(Card(both));
    auto* card = Card(both);
    if (wide_) {
        both->setStretch(0, 240);
        both->setStretch(1, 420);
        for (int i = 0; i < 2; ++i) both->itemAt(i)->widget()->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }
    card->setContentsMargins(Px(15), Px(9), Px(15), Px(9));
    card->addWidget(Segments("Page", kPages, page_, [this](int i) { ShowPage(i); }, FlowLayout::kEven, true));
    card->addSpacing(Px(13));
    PageRows(card);
    card->parentWidget()->setProperty("names", QStringList{"Corner softness", "Mask highlights", "Real composite"});   // the longest on any page
    card->addStretch(1);
    auto* reset = Button("Reset " + kPages[page_], "", [this] {
        edit_.ResetPage(page_);
        Later();
    });
    reset->setMinimumWidth(Px(132));
    SetTip(reset, "Only this page's settings.");
    card->addSpacing(Px(8));
    card->addWidget(reset, 0, Qt::AlignRight);
    page->addLayout(both, 1);
}

// All three profiles are in use: which one to write over. 0: none.
int Window::ProfileToReplace() {
    Dialog d(this, "Replace which profile?");
    d.box->addWidget(Text("All three are in use.", "muted"));
    for (int n = 1; n <= kProfiles; ++n) {
        auto* b = new RowButton(Px(44));
        b->setObjectName(QString("Profile %1").arg(n));
        b->setAccessibleName(QString("Profile %1, ").arg(n) + LookText(edit_.Book().saved[n]));
        auto* l = new QHBoxLayout(b);
        l->setContentsMargins(Px(12), 0, Px(12), 0);
        l->setSpacing(Px(24));
        l->addWidget(Text(QString("Profile %1").arg(n), "", false));
        l->addWidget(Text(LookText(edit_.Book().saved[n]), "muted", false), 1);
        QObject::connect(b, &QAbstractButton::clicked, b, [&d, n] { d.done(n); });
        d.box->addWidget(b);
    }
    d.Buttons({{"Cancel", 0}}, true);
    return d.Run();
}

void Window::SaveLook() {
    const int profile = edit_.Book().shared ? 1 : edit_.Book().SaveSlot();
    if (const int to = profile ? profile : ProfileToReplace()) edit_.SaveProfile(to);
    Later();
}

// ---------------------------------------------------------------- presets

void Window::BrowsePresets() {
    struct Browser : Dialog {
        using Dialog::Dialog;
        std::function<void(const QString&)> dropped;
        void dragEnterEvent(QDragEnterEvent* e) override { if (!DroppedPreset(e).isEmpty()) e->acceptProposedAction(); }
        void dropEvent(QDropEvent* e) override {
            QTimer::singleShot(0, this, [this, path = DroppedPreset(e)] { dropped(path); });   // the drop has to end first
        }
    };
    edit_.ReadPresets();
    Browser d(this, "Browse presets");
    d.setAcceptDrops(true);
    d.box->setContentsMargins(Px(16), Px(16), Px(16), Px(16));
    auto* top = new QHBoxLayout;
    top->setSpacing(Px(8));
    auto* search = new QLineEdit;
    search->setPlaceholderText("Search");
    search->setAccessibleName("Search presets");
    top->addWidget(search, 1);
    d.box->addLayout(top);

    auto* groups = new QListWidget;
    groups->setProperty("role", "groups");
    groups->setAccessibleName("Groups");
    groups->setFixedWidth(Px(116));
    DrawHints(groups);
    auto* list = new QListWidget;
    list->setAccessibleName("Presets");
    const bool pictures = screen()->availableGeometry().width() > Px(688);   // else the names need the room
    list->setIconSize({Px(56), Px(32)});
    for (QListWidget* l : {groups, list}) l->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff), l->setTextElideMode(Qt::ElideRight);
    auto* none = Text("No presets match", "muted", false);
    auto* side = new QWidget;
    side->setFixedWidth(Px(208));
    auto* about = new QVBoxLayout(side);
    about->setContentsMargins(0, 0, 0, 0);
    about->setSpacing(Px(4));
    auto* middle = new QHBoxLayout;
    middle->setSpacing(Px(12));
    middle->addWidget(groups);
    middle->addWidget(list, 1);
    middle->addWidget(side);
    d.box->addLayout(middle, 1);
    auto* over = new QVBoxLayout(list);
    over->setContentsMargins(Px(14), Px(14), Px(14), Px(14));
    over->addWidget(none, 0, Qt::AlignTop);

    const auto current = [=] { return list->currentItem() ? list->currentItem()->data(Qt::UserRole).toInt() : -1; };
    const auto sample = [this](const Preset& p) {
        Settings s = edit_.Look();
        ApplyPresetLook(s, PresetLookOn(p, edit_.screenHeight), false);
        return s;
    };
    const auto byline = [this](int i) {
        const PresetEntry& e = edit_.Presets()[i];
        return e.builtIn ? Q(SplitPresetName(e.preset.name).category) : "Custom" + (e.preset.author.empty() ? QString() : " \u00b7 by " + Q(e.preset.author));
    };
    auto icons = std::make_shared<std::map<std::string, QIcon>>();   // drawn once, when first shown
    const auto show = [=, this](const std::string& select) {   // the presets of the group picked that have the text typed
        const QString group = groups->currentRow() > 0 ? groups->currentItem()->text() : QString(), text = search->text().trimmed();
        const double dpr = devicePixelRatioF();
        {
            const QSignalBlocker quiet(list);
            list->clear();
            for (const PresetGroup& g : edit_.Groups()) {
                if (!group.isEmpty() && Q(g.name) != group) continue;
                for (int i : g.items) {
                    const PresetEntry& e = edit_.Presets()[i];
                    const QString title = PresetTitle(e);
                    if (!(title + " " + Q(g.name)).contains(text, Qt::CaseInsensitive)) continue;
                    QIcon& icon = (*icons)[e.path];
                    if (pictures && icon.isNull()) {
                        QPixmap p = QPixmap::fromImage(Sample(sample(e.preset), (int)(Px(56) * dpr), (int)(Px(32) * dpr)));
                        p.setDevicePixelRatio(dpr);
                        icon.addPixmap(p);
                        icon.addPixmap(p, QIcon::Selected);
                    }
                    auto* row = new QListWidgetItem(icon, title, list);
                    row->setData(Qt::UserRole, i);
                    row->setSizeHint({0, Px(48)});
                    if (title.size() > 28 || !pictures) row->setToolTip("<p>" + title.toHtmlEscaped() + ".</p>");
                    if (e.path == select) list->setCurrentItem(row);
                }
            }
            if (!list->currentItem()) list->setCurrentRow(0);
        }
        none->setVisible(!list->count());
        if (list->currentItem()) list->scrollToItem(list->currentItem());
        emit list->currentRowChanged(list->currentRow());
    };
    const auto fill = [=, this](const std::string& select) {   // after the presets changed: the groups too
        const QString was = groups->currentItem() ? groups->currentItem()->text() : QString("All");
        {
            const QSignalBlocker quiet(groups);
            groups->clear();
            const auto add = [&](const QString& name, size_t n) {
                auto* row = new QListWidgetItem(name, groups);
                row->setData(kHintRole, QString::number(n));
                row->setSizeHint({0, Px(32)});
                if (name == was || groups->count() == 1) groups->setCurrentItem(row);
            };
            add("All", edit_.Presets().size());
            for (const PresetGroup& g : edit_.Groups()) add(Q(g.name), g.items.size());
        }
        show(select);
    };
    const auto pathOf = [this](const std::string& name) { const int i = edit_.FindPreset(name); return i < 0 ? std::string() : edit_.Presets()[i].path; };
    const auto add = [=, &d](const Added& a) {
        if (a.used) return d.accept();
        if (!a.name.empty()) fill(pathOf(a.name));
    };
    d.dropped = [=, this, &d](const QString& path) { add(ImportFile(&d, path)); };
    const auto button = [&](const char* text, int width, const char* tip, auto fn) {
        auto* b = Button(text, "", fn);
        b->setFixedWidth(Px(width));
        SetTip(b, tip);
        top->addWidget(b);
    };
    button("Add current look", 136, "Keeps the look in use under Custom, for any game.", [=, this, &d] { add(AddLook(&d)); });
    button("Import file", 96, "Adds a .phosphor file. Or drop one on this window.", [=, this, &d] {
        const QString path = QFileDialog::getOpenFileName(&d, "Import a Phosphor preset", QDir::homePath(), "Phosphor presets (*.phosphor);;Text files (*.txt)");
        if (!path.isEmpty()) add(ImportFile(&d, path));
    });
    button("Paste text", 96, "Adds a preset that someone sent you as text.", [=, this, &d] {
        add(ImportPreset(&d, QGuiApplication::clipboard()->text().left(kPresetMaxBytes + 1).toStdString(), "", true));
    });

    auto* use = Button("Use", "main", [=, this, &d] {
        if (current() < 0) return;
        edit_.UsePreset(Preset(edit_.Presets()[current()].preset));
        d.accept();
    });
    use->setDefault(true);
    QObject::connect(list, &QListWidget::currentRowChanged, side, [=, this, &d] {
        while (QLayoutItem* old = about->takeAt(0)) {
            if (QWidget* w = old->widget()) w->hide(), w->deleteLater();
            delete old;
        }
        const int i = current();
        use->setEnabled(i >= 0 && i != edit_.ActivePreset());
        if (i < 0) return;
        const PresetEntry& e = edit_.Presets()[i];
        auto* picture = new Picture([this, s = sample(e.preset)](int w, int h) { return Sample(s, w, h); }, false);
        picture->setFixedHeight(Px(115));
        picture->setAccessibleName("Sample of " + PresetTitle(e));
        about->addWidget(picture);
        about->addSpacing(Px(6));
        about->addWidget(Text(PresetTitle(e), "strong"));
        about->addWidget(Text((i == edit_.ActivePreset() ? "In use \u00b7 " : "") + byline(i), "muted"));
        about->addWidget(Text(Q(e.preset.description)));
        about->addStretch(1);
        auto* send = Button("Export file", "", [=, this, &d] { ExportPreset(&d, edit_.Presets()[i].preset); });
        SetTip(send, "Saves a small file you can share.");
        auto* copy = Button("Copy as text", "", [] {});
        QObject::connect(copy, &QPushButton::clicked, copy, [=, this] { CopyText(copy, Q(WritePreset(edit_.Presets()[i].preset))); });
        SetTip(copy, "For pasting in a chat or forum.");
        about->addWidget(Buttons({send, copy}));
        if (e.builtIn) return;
        about->addSpacing(Px(4));
        about->addWidget(Buttons({Button("Rename", "", [=, this, &d] {
            const std::string name = RenamePreset(&d, i);
            if (!name.empty()) fill(pathOf(name));
        }), Button("Delete preset", "delete", [=, this, &d] {
            if (!Ask("Delete " + Q(edit_.Presets()[i].preset.name) + "?", "This can't be undone. Export it first to keep a copy.", "Delete preset", &d)) return;
            if (!edit_.Delete(i)) Tell("Couldn't delete the preset", "Phosphor can't write to its presets folder. Check that it isn't read-only.", &d);
            fill("");
        })}));
    });
    QObject::connect(list, &QListWidget::itemActivated, use, [use] { use->click(); });
    const int active = edit_.ActivePreset();
    QObject::connect(groups, &QListWidget::currentRowChanged, list, [=, this] { show(current() >= 0 ? edit_.Presets()[current()].path : std::string()); });
    QObject::connect(search, &QLineEdit::textChanged, list, [=, this] { show(current() >= 0 ? edit_.Presets()[current()].path : std::string()); });
    fill(active >= 0 ? edit_.Presets()[active].path : std::string());
    d.Foot({use, Button("Close", "", [&d] { d.reject(); })},
           new ElidedLabel("For " + (edit_.Selected().empty() ? QString("your default settings") : Q(edit_.SelectedName())), "muted"));
    d.layout()->itemAt(1)->widget()->layout()->setContentsMargins(Px(16), Px(13), Px(16), Px(14));
    d.setMinimumHeight(std::min(Px(520), d.screen()->availableGeometry().height() - 60));
    d.Run(688);
    openGroup_.reset();
    reveal_ = true;
    Later();
}

bool Window::StorePreset(QWidget* over, Preset& p) {
    if (edit_.FindPreset(p.name) >= 0) {
        Dialog d(over, "A preset named \"" + Q(p.name) + "\" already exists");
        d.box->addWidget(Text("Replace it, or keep both and save this one with a number after its name."));
        d.Buttons({{"Keep both", 1}, {"Replace", 2}, {"Cancel", 0}});
        const int pick = d.Run();
        if (!pick) return false;
        if (pick == 1) p.name = edit_.FreeName(p.name);
    }
    if (edit_.Store(p)) return true;
    Tell("Couldn't save the preset", "Phosphor can't write to its presets folder. Check that it isn't read-only.", over);
    return false;
}

// Enter and the button wait for a name.
void Window::NeedsName(QLineEdit* name, QPushButton* button) {
    const auto check = [=] { button->setEnabled(!CleanPresetText(name->text().toStdString(), kPresetNameMax).empty()); };
    QObject::connect(name, &QLineEdit::textChanged, button, check);
    check();
    name->selectAll();
    name->setFocus();
}

// "Add current look"
Window::Added Window::AddLook(QWidget* over) {
    Dialog d(over, "Add current look");
    auto* name = d.Field("Name", "My " + LookName(edit_.Look()), "", kPresetNameMax);
    auto* about = d.Field("Description", "", "Optional", kPresetDescriptionMax);
    auto* author = d.Field("Author", Q(ReadIniValue("app", "preset_author")), "Optional", kPresetAuthorMax);
    d.Buttons({{"Add", 1}, {"Cancel", 0}});
    NeedsName(name, d.findChild<QPushButton*>("mainAdd"));
    if (d.Run() != 1) return {};
    Preset p = MakePreset(edit_.Look(), name->text().toStdString(), author->text().toStdString(), about->text().toStdString(), PHOSPHOR_VERSION_STRING);
    linux_store::SetAppValue("app", "preset_author", p.author);
    if (!StorePreset(over, p)) return {};
    edit_.UsePreset(p);
    return {p.name, false};
}

// The preset's new name, or nothing.
std::string Window::RenamePreset(QWidget* over, int index) {
    const std::string was = edit_.Presets()[index].preset.name;
    Dialog d(over, "Rename preset");
    auto* name = d.Field("Name", Q(was), "", kPresetNameMax);
    d.Buttons({{"Rename", 1}, {"Cancel", 0}});
    NeedsName(name, d.findChild<QPushButton*>("mainRename"));
    if (d.Run() != 1) return {};
    const std::string clean = CleanPresetText(name->text().toStdString(), kPresetNameMax);
    const int taken = edit_.FindPreset(clean);
    if (clean == was) return {};
    if (taken >= 0 && taken != index) Tell("This name is taken", "Another preset is called \"" + Q(clean) + "\".", over);
    else if (!edit_.Rename(index, clean)) Tell("Couldn't rename the preset", "Phosphor can't write to its presets folder. Check that it isn't read-only.", over);
    else return clean;
    return {};
}

Window::Added Window::ImportFile(QWidget* over, const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        Tell("Couldn't open the file", "Phosphor can't read this file. Close other programs that use it, then try again.", over);
        return {};
    }
    return ImportPreset(over, f.read(kPresetMaxBytes * 2 + 1).toStdString(), QFileInfo(path).completeBaseName(), false);
}

// Shows what a preset file or pasted text holds and adds it.
Window::Added Window::ImportPreset(QWidget* over, const std::string& bytes, const QString& fallbackName, bool pasted) {
    const PresetRead r = ReadPreset(bytes, PHOSPHOR_VERSION_STRING, fallbackName.toStdString());
    const auto refuse = [&](const QString& title, const QString& text) {
        Tell(title, text, over);
        return Added{};
    };
    if (!r.ok() && pasted) return refuse("The clipboard doesn't have a Phosphor preset", "Copy the whole preset text, from its first line to its last, then try again.");
    if (!r.ok()) return refuse("This isn't a Phosphor preset", "It may be damaged. Get the file again, or choose another one.");
    if (r.needsNewer) return refuse("This preset needs a newer Phosphor", "It needs Phosphor " + Q(r.preset.minVersion) + " or newer.");
    Preset p = r.preset;
    Dialog d(over, "Add " + Q(p.name) + "?");
    auto* row = new QHBoxLayout;
    row->setSpacing(Px(16));
    Settings s = edit_.Look();
    ApplyPresetLook(s, p.look, false);
    auto* picture = new Picture([this, s](int w, int h) { return Sample(s, w, h); }, false);
    picture->setFixedSize(Px(208), Px(115));
    row->addWidget(picture, 0, Qt::AlignTop);
    auto* about = new QVBoxLayout;
    about->setSpacing(Px(4));
    about->addWidget(Text(p.description.empty() ? "A preset of CRT settings." : Q(p.description)));
    if (!p.author.empty()) about->addWidget(Text("By " + Q(p.author), "muted"));
    if (r.newerFormat) about->addWidget(Text("Made with a newer Phosphor, so some settings are skipped.", "muted"));
    about->addStretch(1);
    row->addLayout(about, 1);
    d.box->addLayout(row);
    d.Buttons({{"Add and use", 1}, {"Add", 2}, {"Cancel", 0}});
    const int pick = d.Run();
    if (!pick) return {};
    // An identical one is already there: nothing to add.
    const int same = edit_.FindPreset(p.name);
    const Preset* old = same >= 0 ? &edit_.Presets()[same].preset : nullptr;
    const bool there = old && old->name == p.name && old->description == p.description && old->author == p.author && PresetLookEquals(old->look, p.look, true);
    if (!there && !StorePreset(over, p)) return {};
    if (pick == 1) edit_.UsePreset(p);
    return {p.name, pick == 1};
}

void Window::ExportPreset(QWidget* over, Preset p) {
    const QString path = QFileDialog::getSaveFileName(over, "Export the preset", QDir::homePath() + "/" + Q(PresetFileStem(p.name)) + kPresetExtension,
                                                      "Phosphor preset (*.phosphor)");
    if (path.isEmpty()) return;
    QFile f(path);
    const QByteArray text = QByteArray::fromStdString(WritePreset(p));
    if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size()) Tell("Couldn't save the preset", "Phosphor can't write to that folder. Choose another one.", over);
}

void Window::dragEnterEvent(QDragEnterEvent* e) {
    if (!DroppedPreset(e).isEmpty()) e->acceptProposedAction();
}
void Window::dropEvent(QDropEvent* e) {
    QTimer::singleShot(0, this, [this, path = DroppedPreset(e)] {   // the drop has to end first
        if (ImportFile(this, path).used) Show(kFilter);   // the look is there
        else Later();
    });
}

// ---------------------------------------------------------------- Shortcuts and Options

void Window::ShortcutsTab(QVBoxLayout* page) {
    auto* both = new QBoxLayout(wide_ ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    both->setSpacing(Px(16));
    for (int part : {0, 1}) {
        auto* card = Card(both);
        both->itemAt(part)->widget()->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        both->setStretch(part, 1);
        card->addWidget(Text(part ? "Look" : "Phosphor", "heading"));
        card->addSpacing(Px(8));
        for (int i = part ? kAppKeys : 0; i < (part ? (int)std::size(kKeys) : kAppKeys); ++i) {
            auto* b = Button(capture_ == i ? "Press keys" : KeyText(edit_.Keys().*kKeys[i].key), "key", [this, i] {
                capture_ = i;
                captureNote_.clear();
                setFocus();
                Later();
            });
            b->setProperty("waiting", capture_ == i);
            b->setObjectName(kKeys[i].label);
            b->setAccessibleName(QString(kKeys[i].label) + ", " + b->text());
            card->addWidget(Row(kKeys[i].label, b, "Click, then press new keys.", 5));
        }
        card->parentWidget()->setProperty("names", QStringList{"Hold to compare", "Previous preset"});
        card->addStretch(1);
    }
    page->addLayout(both);
    page->addStretch(1);
    auto* row = new QHBoxLayout;
    row->setSpacing(Px(12));
    row->addWidget(Text(!captureNote_.isEmpty() ? captureNote_ : capture_ >= 0 ? QString("Press new keys. Backspace clears, Esc cancels.") : QString(),
                        captureNote_.isEmpty() ? "muted" : "warn"), 1);
    auto* reset = Button("Reset shortcuts", "", [this] {
        captureNote_.clear();
        edit_.SetKeys(Hotkeys{});
        Later();
    });
    reset->setMinimumWidth(Px(144));
    reset->setEnabled(HotkeyValues(edit_.Keys()) != HotkeyValues(Hotkeys{}));
    row->addWidget(reset);
    page->addLayout(row);
}

void Window::OptionsTab(QVBoxLayout* page) {
    auto* both = new QBoxLayout(wide_ ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    both->setSpacing(Px(wide_ ? 16 : 12));
    QVBoxLayout* columns[2];
    for (auto*& c : columns) {
        auto* w = new QWidget;
        w->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        c = new QVBoxLayout(w);
        c->setContentsMargins(0, 0, 0, 0);
        c->setSpacing(Px(12));
        both->addWidget(w, 1);
    }
    const auto group = [&](int column, const char* title) {
        auto* c = Card(columns[column]);
        c->addWidget(Text(title, "heading"));
        c->addSpacing(Px(8));
        return c;
    };
    const int width = (wide_ ? (this->width() - Px(48 + 16)) / 2 : this->width() - Px(48));
    auto* general = group(0, "General");
    general->addWidget(SwitchRow("OLED pixel shift", MakeSwitch("OLED pixel shift", edit_.OledCare(), [this](bool on) {
        edit_.SetOledCare(on);
        Saved(!edit_.SaveFailed());
    }), "Shifts pixels against OLED burn-in. Some screens already do.", width));
    general->addWidget(SwitchRow("Autosave", MakeSwitch("Autosave", edit_.Autosave(), [this](bool on) {
        edit_.SetAutosave(on);
        Saved(!edit_.SaveFailed());
    }), "Changes to saved profiles and the default settings save by themselves.", width));

    auto* look = group(0, "Appearance");
    look->addWidget(Row("Theme", Segments("Theme", {"Dark", "Light", "Match system"}, theme_, [this](int i) {
        QTimer::singleShot(0, this, [this, i] { SetTheme(i); });
    }, FlowLayout::kFill)));
    auto* size = new Slider(textsize::kCount - 1, textsize::IndexOf(textSize_));
    size->setObjectName("Text size");
    size->setAccessibleName("Text size");
    size->setPageStep(1);
    auto* percent = Text(QString("%1%").arg(textSize_), "", false);
    look->addWidget(Row("Text size", SliderBox(size, percent), "Also changes the window's opening size."));
    QObject::connect(size, &QSlider::valueChanged, size, [=, this](int i) {
        percent->setText(QString("%1%").arg(textsize::kStops[i]));
        // On release while dragging: the slider would move away under the pointer.
        if (!size->isSliderDown()) QTimer::singleShot(0, this, [this, i] { SetTextSize(textsize::kStops[i]); });
    });
    QObject::connect(size, &QSlider::sliderReleased, size, [=, this] {
        const int i = size->value();
        QTimer::singleShot(0, this, [this, i] { SetTextSize(textsize::kStops[i]); });
    });
    look->addWidget(Row("Window", Button("Reset size", "", [this] {
        showNormal();
        ResetSize();
    })));

    auto* updates = group(1, "Updates");
    auto* channel = Segments("Channel", {"Stable", "Experimental"}, experimental_, [this](int i) {
        experimental_ = i == 1;
        newer_ = false;
        updateText_.clear();
        Saved(linux_store::SetAppValue("app", "update_channel", experimental_ ? "experimental" : ""));
        if (!checking_) CheckUpdates(false);
    }, FlowLayout::kFill);
    updates->addWidget(Row("Channel", channel, "Experimental: early features that may break."));
    updates->addWidget(Row("Check at startup", MakeSwitch("Check at startup", checkAtStart_, [this](bool on) {
        checkAtStart_ = on;
        Saved(linux_store::SetAppValue("app", "update_check", on ? "" : "0"));
    }), "Checks GitHub daily for updates. GitHub sees your IP address. Installs nothing."));
    // What a change of channel led to; the button itself is on the Games tab.
    if (!updateText_.isEmpty()) updates->addWidget(Text(updateText_, "muted"));

    auto* profiles = group(1, "Game profiles");
    auto* open = Button("Open folder", "", [] {
        QDir().mkpath(Q(ProfilesDir()));
        QDesktopServices::openUrl(QUrl::fromLocalFile(Q(ProfilesDir())));
    });
    SetTip(open, "Each game with its own look has a file here.");
    open->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    profiles->addWidget(open);
    AboutCard(group(1, "About"));
    general->addStretch(1);   // both columns end at the same height
    columns[0]->setStretch(0, 1);
    columns[1]->addStretch(1);
    page->addLayout(both);
    page->addStretch(1);
    auto* uninstall = Button("Uninstall", "danger", [this] { UninstallDialog(); });
    uninstall->setMinimumWidth(Px(112));
    page->addWidget(uninstall, 0, Qt::AlignRight);
}

// Back when the key comes up: a game that sees it still down would open the window again.
void Window::keyReleaseEvent(QKeyEvent* e) {
    if (!settingsDown_ || e->isAutoRepeat() || WindowsKey(e->nativeScanCode()) != (edit_.Keys().settings & 0xFFFF)) return QWidget::keyReleaseEvent(e);
    settingsDown_ = false;
    if (!overGame_) return;
    // No program may put another one's window in front here; minimizing gives the screen back to the game.
    overGame_ = false;
    showMinimized();
}

namespace {
unsigned Code(const QKeyEvent* e, unsigned vk) {
    return vk | (e->modifiers() & Qt::ControlModifier ? kModCtrl << 16 : 0) | (e->modifiers() & Qt::AltModifier ? kModAlt << 16 : 0) |
           (e->modifiers() & Qt::ShiftModifier ? kModShift << 16 : 0);
}
}  // namespace

void Window::keyPressEvent(QKeyEvent* e) {
    if (capture_ < 0) {
        const unsigned vk = WindowsKey(e->nativeScanCode());
        if (!vk || Code(e, vk) != edit_.Keys().settings) return QWidget::keyPressEvent(e);
        if (!e->isAutoRepeat()) settingsDown_ = true;   // repeats belong to the press that opened the window
        return;
    }
    const int key = e->key();
    if (key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Shift || key == Qt::Key_Meta || key == Qt::Key_AltGr) return;
    const int slot = capture_;
    capture_ = -1;
    Later();
    if (key == Qt::Key_Escape) return;
    const unsigned vk = WindowsKey(e->nativeScanCode());
    if (!vk) {
        captureNote_ = "That key can't be a shortcut";
        return;
    }
    unsigned code = Code(e, vk);
    if (code == 0x08 || code == 0x2E) code = 0;   // Backspace and Delete alone clear it
    Hotkeys keys = edit_.Keys();
    for (int i = 0; i < (int)std::size(kKeys); ++i)
        if (code && i != slot && keys.*kKeys[i].key == code) {
            captureNote_ = QString("Already used for ") + kKeys[i].label;
            return;
        }
    keys.*kKeys[slot].key = code;
    edit_.SetKeys(keys);
    Saved(!edit_.SaveFailed());
}

bool Window::Uninstall(const QString& folder, bool keepSettings) {
    // Only the files the download brought (build.sh lists them), so nothing else goes, wherever it was unpacked.
    const QDir dir(folder);
    QFile list(dir.filePath("window/files.txt"));
    if (!list.open(QIODevice::ReadOnly)) return false;
    const QStringList files = QString::fromUtf8(list.readAll()).split('\n', Qt::SkipEmptyParts);
    list.close();
    bool ok = files.contains("phosphor");
    for (const QString& f : files) {
        if (!ok) break;
        if (QDir::isAbsolutePath(f) || f.split('/').contains("..")) continue;
        const QFileInfo file(dir.filePath(f));
        if ((file.exists() || file.isSymLink()) && !QFile::remove(file.filePath())) ok = false;
        // Then the folders this left empty, from the inside out
        for (QString up = f; ok && up.contains('/');) {
            up.truncate(up.lastIndexOf('/'));
            if (!dir.rmdir(up)) break;
        }
    }
    if (ok && !keepSettings) ok = QDir(dir.filePath("Data")).removeRecursively();
    QDir().rmdir(folder);   // only when it's empty
    return ok;
}

void Window::UninstallDialog() {
    Dialog d(this, "Uninstall Phosphor?");
    QStringList games;
    for (const auto& g : edit_.Games()) games << Q(g.name);
    if (!games.isEmpty()) {
        auto* note = Card(d.box, "note");
        note->setSpacing(Px(4));
        note->addWidget(Text("Clear the Launch Options first", "strong"));
        note->addWidget(Text("Games won't start while Phosphor's line is still there: " + games.join(", ") + "."));
    }
    bool keep = true;
    auto* about = Text("Deletes the program and leaves the Data folder.", "caption");
    d.box->addWidget(Row("Keep my settings", MakeSwitch("Keep my settings", true, [&keep, about](bool on) {
        keep = on;
        about->setText(on ? "Deletes the program and leaves the Data folder." : "Deletes the program and the Data folder with your settings and presets.");
    })));
    d.box->addWidget(about);
    d.Buttons({{"Uninstall", 1}, {"Cancel", 0}}, true);
    if (d.Run() != 1) return;
    poll_.stop();
    if (Uninstall(folder_, keep)) {
        close();
        QApplication::quit();
        return;
    }
    Tell("Couldn't remove everything", "Some files are still in " + folder_ + ". Delete that folder yourself.");
}

// ---------------------------------------------------------------- updates (the button on the Games tab) and About

void Window::CheckUpdates(bool atStart) {
    checking_ = true;
    if (!atStart) updateText_ = "Checking";
    github_.CheckUpdate(experimental_, [this, atStart](const Github::Update& u) {
        checking_ = false;
        Later();
        if (u.reached) linux_store::SetAppValue("app", "update_last", std::to_string(QDateTime::currentSecsSinceEpoch()));
        if (atStart && !u.newer) return;   // only a newer version is worth a word
        newer_ = u.newer;
        version_ = u.version;
        updateText_ = u.ok ? u.text : QString();
        if (!u.ok) Tell("Couldn't check for updates", u.text);
    });
    Later();
}

QPushButton* Window::UpdateButton() {
    auto* b = Button(newer_ ? "Update to " + version_ : checking_ ? QString("Checking") : updateText_.isEmpty() ? QString("Check for updates") : QString("Up to date"),
                     newer_ ? "main" : "", [this] {
        if (newer_) QDesktopServices::openUrl(QUrl(kSource + "/releases"));
        else CheckUpdates(false);
    });
    b->setObjectName("Update");
    b->setEnabled(newer_ || !checking_);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    SetTip(b, newer_ ? "Opens the download page. Nothing installs by itself." : "New versions bring new presets too.");
    return b;
}

void Window::AboutCard(QVBoxLayout* card) {
    auto* name = new QLabel("Phosphor " PHOSPHOR_VERSION_STRING "  <span style=\"color:" + Colors().muted.name() + "\">\u00a9 2026 EeK9X</span>");
    name->setTextFormat(Qt::RichText);
    SetTip(name, "Portable: everything stays in Phosphor's folder.");
    card->addWidget(name);
    card->addSpacing(Px(4));
    card->addWidget(Flow({Link("Guide", kGuide), Link("Source code", kSource), Link("License", kSource + "/blob/main/LICENSE.txt")}, 24));
    card->addSpacing(Px(4));
    auto* report = Button("Save report", "", [this] { SaveReport(); });
    SetTip(report, "Game not filtered? Saves a text file and opens its folder. Sends nothing.");
    auto* support = Button("Support me on Ko-fi", "", [] { QDesktopServices::openUrl(QUrl("https://ko-fi.com/eek9x")); });
    for (QPushButton* b : {report, support}) {
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        card->addWidget(b);
        card->addSpacing(Px(8));
    }
    card->addWidget(Rule());
    auto* credits = new ArrowButton("Credits", ArrowButton::kDialog);
    credits->setObjectName("Credits");
    QObject::connect(credits, &QPushButton::clicked, credits, [this] {
        Dialog d(this, "Credits");
        d.box->addWidget(Text("Qt 6.12.1 by The Qt Company and others (LGPL-3.0)"));
        d.box->addWidget(Flow({Button("Third-party licenses", "link", [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(folder_ + "/window/licenses")); })}));
        d.Buttons({{"Close", 0}});
        d.Run();
    });
    card->addSpacing(Px(4));
    card->addWidget(credits);
    card->setContentsMargins(Px(16), Px(12), Px(16), Px(4));
}

// ---------------------------------------------------------------- small dialogs

// yes deletes something: the button says what, in red, and Enter cancels.
bool Window::Ask(const QString& title, const QString& text, const QString& yes, QWidget* over) {
    Dialog d(over ? over : this, title);
    d.box->addWidget(Text(text));
    d.Buttons({{yes, 1}, {"Cancel", 0}}, true);
    return d.Run() == 1;
}

void Window::Tell(const QString& title, const QString& text, QWidget* over) {
    Dialog d(over ? over : this, title);
    d.box->addWidget(Text(text));
    d.Buttons({{"Close", 0}});
    d.Run();
}

}  // namespace phosphor::linux_app
