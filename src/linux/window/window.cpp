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

QVBoxLayout* Card(QBoxLayout* into, const char* role = "card") {
    auto* f = new QFrame;
    f->setProperty("role", role);
    auto* l = new QVBoxLayout(f);
    l->setContentsMargins(Px(16), Px(14), Px(16), Px(14));
    l->setSpacing(Px(8));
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

template <typename Fn>
QWidget* Segments(const QString& name, const QStringList& labels, int current, Fn picked) {
    auto* f = new QFrame;
    f->setProperty("role", "seg");
    f->setAccessibleName(name);
    auto* l = new FlowLayout(Px(2), FlowLayout::kFill);
    l->setContentsMargins(Px(3), Px(3), Px(3), Px(3));
    auto* group = new QButtonGroup(f);
    for (int i = 0; i < labels.size(); ++i) {
        auto* b = Button(labels[i], "segment", [] {});
        b->setObjectName(name + labels[i]);
        b->setAccessibleName(name + ": " + labels[i]);
        b->setCheckable(true);
        b->setChecked(i == current);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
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

template <typename Fn>
Dropdown* MakeDropdown(const QString& name, const QStringList& items, int current, Fn picked) {
    auto* d = new Dropdown;
    d->setObjectName(name);
    d->setAccessibleName(name);
    d->addItems(items);
    d->setCurrentIndex(current);
    QObject::connect(d, &QComboBox::currentIndexChanged, d, picked);
    return d;
}

bool g_stack = false;   // the window is too narrow for labels beside their controls

// A setting's name and its control right after it, or below it when the window is narrow. AlignNames puts the controls of
// a card in one column.
QWidget* Row(const QString& name, QWidget* control, const QString& tip = "") {
    auto* w = new QWidget;
    const bool isSwitch = dynamic_cast<Switch*>(control);
    const bool stack = g_stack && !isSwitch && !qobject_cast<QPushButton*>(control);
    auto* l = new QBoxLayout(stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, w);
    l->setContentsMargins(0, Px(5), 0, Px(5));
    l->setSpacing(Px(stack ? 4 : 14));
    auto* t = Text(name, "", false);
    if (!stack) t->setObjectName("rowName");
    if (!tip.isEmpty()) {
        const QString rich = "<p>" + tip.toHtmlEscaped() + "</p>";   // rich text, so long tips wrap
        t->setToolTip(rich);
        control->setToolTip(rich);
        control->setAccessibleDescription(tip);
    }
    if (auto* b = qobject_cast<QPushButton*>(control)) b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    l->addWidget(t);
    l->addWidget(control, isSwitch ? 0 : 1);
    if (isSwitch) l->addStretch(1);
    return w;
}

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

// A dialog in the window's own look, as wide as its text needs. Returns its layout; buttons go in last.
struct Dialog : QDialog {
    QVBoxLayout* box;
    QWidget* dim;
    Dialog(QWidget* parent, const QString& title) : QDialog(parent) {
        setWindowTitle(title);
        setModal(true);
        box = new QVBoxLayout(this);
        box->setContentsMargins(Px(20), Px(18), Px(20), Px(18));
        box->setSpacing(Px(12));
        box->addWidget(Text(title, "title"));
        // The window behind is dimmed as on Windows (30% black), so the dialog stands out.
        dim = new QWidget(parent->window());
        dim->setObjectName("dim");
        dim->setAttribute(Qt::WA_StyledBackground);
        dim->setStyleSheet("background: rgba(0, 0, 0, 77);");
        dim->resize(QGuiApplication::primaryScreen()->virtualSize());   // cut off at the window's edges, whatever its size
        dim->show();
    }
    ~Dialog() override { delete dim; }
    // The first button is the one Enter presses.
    // deletes: the first button is red, and Enter means the last one, Cancel.
    void Buttons(const std::vector<std::pair<QString, int>>& buttons, bool deletes = false) {
        std::vector<QWidget*> row;
        for (const auto& [text, code] : buttons) {
            auto* b = Button(text, !row.empty() ? "" : deletes ? "danger" : "main", [this, code = code] { done(code); });
            b->setDefault(deletes ? row.size() + 1 == buttons.size() : row.empty());
            row.push_back(b);
        }
        box->addWidget(phosphor::linux_app::Buttons(row));
    }
    int Run(int width = 460) {
        const QRect room = parentWidget()->screen()->availableGeometry();
        const int w = std::min(Px(width), room.width() - 40);
        setMinimumWidth(w);
        resize(w, std::min(std::max(box->heightForWidth(w), box->sizeHint().height()), room.height() - 60));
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
    "How dark the gaps between the lines are."};
const SliderDef kMaskStrength = {"Mask strength", &S::maskStrength, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "Higher looks more like a CRT, but darker."};
const SliderDef kHighlights = {"Mask highlights", &S::maskHighlights, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "Higher keeps the pattern in near-white areas too."};
const SliderDef kRinging = {"Edge ringing", &S::ringing, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "Light and dark halos beside sharp edges."};
const SliderDef kBlur = {"Blur", &S::blur, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "Softens the picture sideways, like an analog signal."};
const SliderDef kGlow = {"Glow", &S::glow, 0, .5f, .01f, -1, SliderDef::kPercent, true,
    "Light spreading around bright areas."};
const SliderDef kGamma = {"CRT gamma", &S::gamma, 1.8f, 2.8f, .01f, -1, SliderDef::kDecimal, true,
    "Higher gives deeper shadows. 2.20 keeps the game as it is; real CRTs were about 2.40 to 2.50."};
const SliderDef kWhite = {"White point", &S::temperature, 5000, 9300, 100, 6500, SliderDef::kKelvin, true,
    "6500 K is the standard. Japanese TVs were bluer: 9300 K."};
const SliderDef kSaturation = {"Saturation", &S::saturation, 0, 2, .01f, 1, SliderDef::kPercent, true,
    ""};
const SliderDef kBrightness = {"Brightness", &S::brightness, .5f, 1.5f, .01f, 1, SliderDef::kPercent, true,
    "Raise it if the scanlines and the mask make the picture too dark."};
const SliderDef kCurve = {"Screen curve", &S::curve, 0, 1, .01f, -1, SliderDef::kPercent, false,
    "0% is a flat screen."};
const SliderDef kFringing = {"Color fringing", &S::convergence, 0, 1, .01f, -1, SliderDef::kPercent, false,
    "Red and blue drift apart a little toward the corners."};
const SliderDef kFocus = {"Corner softness", &S::cornerFocus, 0, 1, .01f, -1, SliderDef::kPercent, false,
    "Softens the picture toward the corners."};
const SliderDef kBlack = {"Black level", &S::blackLevel, 0, .1f, .005f, -1, SliderDef::kPercent, false,
    "Lifts black a little, to see more in very dark games."};
const SliderDef kBezelWidth = {"Bezel width", &S::bezelSize, .5f, 1.5f, .01f, 1, SliderDef::kPercent, false,
    ""};
const SliderDef kReflection = {"Reflection", &S::bezelReflect, 0, 2, .01f, 1, SliderDef::kPercent, false,
    ""};
const SliderDef kEdgeGlow = {"Edge glow", &S::bezelGlow, 0, 1, .01f, -1, SliderDef::kPercent, false,
    "Light from the picture on the border inside the bezel."};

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
                        {"More lines", &Hotkeys::moreLines}, {"Fewer lines", &Hotkeys::fewerLines}, {"Next mask", &Hotkeys::mask},
                        {"Previous preset", &Hotkeys::presetPrev}, {"Next preset", &Hotkeys::presetNext}, {"Reload settings", &Hotkeys::reload}};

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
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(0);
    view_ = new QScrollArea;
    view_->setWidgetResizable(true);
    view_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view_->setFocusPolicy(Qt::NoFocus);
    all->addWidget(view_, 1);
    setFocusPolicy(Qt::ClickFocus);   // no control starts out with the keyboard, and shortcuts can be typed here
    setMinimumSize(480, 380);
    QSize room(1280, 720);
    if (const QScreen* s = QGuiApplication::primaryScreen()) {
        room = s->availableGeometry().size();
        auto height = [](const QScreen* q) { return (int)std::lround(std::min(q->size().width(), q->size().height()) * q->devicePixelRatio()); };
        edit_.screenHeight = height(s);
        for (const QScreen* q : QGuiApplication::screens()) edit_.screens.push_back(height(q));
        if (qEnvironmentVariableIsSet("PHOSPHOR_FIRST_START")) edit_.FitDefaults();   // the launcher just made the settings
    }
    resize(std::min(800, room.width() - 20), std::min(680, room.height() - 60));
    if (edit_.HasRunning() && !edit_.Running().antiCheat[0]) picked_ = edit_.RunningGame().exe;
    ApplyTheme();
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
}

void Window::Saved(bool ok) {
    if (ok || told_) return;
    told_ = true;   // once: every later change would fail the same way
    QTimer::singleShot(0, this, [this] {
        Tell("Couldn't save your changes", "Phosphor can't write to " + Q(DataDir()) + ". Changes last until you close this window.");
    });
}

bool Window::Wide() const { return width() >= Px(640); }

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
    if (!changed && late == late_) return;
    late_ = late;
    if (edit_.HasRunning() && !wasRunning && !edit_.Running().antiCheat[0]) picked_ = edit_.RunningGame().exe;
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
        picked_ = edit_.RunningGame().exe;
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
    Dialog d(this, QString("This game draws %1 lines").arg(f.lines));
    const std::string text = FoundText(edit_.Look(), f);
    if (!text.empty()) d.box->addWidget(Text(Q(text)));
    d.Buttons({{QString("Use %1 lines").arg(f.lines), 1}, {"Cancel", 0}});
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
    // The filter tab opens on the game picked in the list, with what its shortcuts did since.
    if (tab == kFilter && edit_.Selected() != picked_) edit_.Select(picked_);
    view_->verticalScrollBar()->setValue(0);
    Later();
}

void Window::Render() {
    const QWidget* focus = focusWidget();
    const QString name = focus ? focus->objectName() : QString();
    const int scroll = view_->verticalScrollBar()->value();
    wide_ = Wide();
    stack_ = g_stack = width() < Px(440);
    setUpdatesEnabled(false);
    Header();
    auto* page = new QWidget;
    page->setObjectName("view");
    auto* l = new QVBoxLayout(page);
    l->setContentsMargins(Px(24), Px(16), Px(24), Px(16));
    l->setSpacing(Px(14));
    if (tab_ == kGames) GamesTab(l);
    else if (tab_ == kFilter) FilterTab(l);
    else if (tab_ == kOptions) OptionsTab(l);
    else AboutTab(l);
    l->addStretch(1);
    if (QWidget* old = view_->takeWidget()) old->deleteLater();
    view_->setWidget(page);
    for (QFrame* card : page->findChildren<QFrame*>())
        if (card->property("role") == "card") AlignNames(card, card->property("names").toStringList());
    Footer();
    setUpdatesEnabled(true);
    page->layout()->activate();
    view_->verticalScrollBar()->setValue(scroll);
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
    const char* names[] = {"Games", "CRT filter", "Options", "About"};
    std::vector<QWidget*> tabs;
    for (int i = 0; i < 4; ++i) {
        const bool dot = i == kGames && newer_ && tab_ != kGames;
        auto* b = Button(QString(names[i]) + (dot ? " \u2022" : ""), "tab", [this, i] { Show((Tab)i); });
        b->setObjectName(names[i]);
        if (dot) b->setAccessibleName("Games, a newer version is out");
        b->setCheckable(true);
        b->setChecked(i == tab_);
        tabs.push_back(b);
    }
    auto* row = Flow(tabs, 8);
    row->layout()->setContentsMargins(Px(12), 0, Px(12), 0);
    l->addWidget(row);
    l->addWidget(Rule());
    static_cast<QVBoxLayout*>(layout())->insertWidget(0, header_);
}

void Window::Footer() {
    delete footer_;
    footer_ = nullptr;
    if (tab_ == kAbout || tab_ == kGames) return;
    footer_ = new QWidget;
    auto* l = new QVBoxLayout(footer_);
    l->setContentsMargins(Px(24), 0, Px(24), Px(12));
    l->setSpacing(Px(12));
    l->addWidget(Rule());
    if (tab_ == kOptions) {
        auto* row = new QHBoxLayout;
        row->addWidget(Text("Everything stays in Phosphor's folder.", "muted"), 1);
        row->addWidget(Button("Uninstall", "danger", [this] { UninstallDialog(); }));
        l->addLayout(row);
    } else {
        std::vector<QWidget*> hints = {Text("In a game", "muted", false)};
        for (int i = 0; i < 3; ++i) {
            if (!(edit_.Keys().*kKeys[i].key)) continue;
            auto* w = new QWidget;
            auto* h = new QHBoxLayout(w);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(Px(8));
            h->addWidget(Text(KeyText(edit_.Keys().*kKeys[i].key), "key", false));
            h->addWidget(Text(kKeys[i].label, "muted", false));
            hints.push_back(w);
        }
        l->addWidget(Flow(hints, 18));
    }
    layout()->addWidget(footer_);
}

// ---------------------------------------------------------------- Games

Window::CardLine Window::CardStatus() const {
    const StatusBlock& s = edit_.Running().status;
    if (s.output == 2) return {"Can't filter this game: it draws in HDR or an unusual format.", "warn"};
    if (s.filterOn && s.output == kOutputCantDraw) return {"The filter can't draw in this game. Use Save report below to get help.", "warn"};
    if (!edit_.FilterOn(edit_.RunningGame().exe)) return {"Filter off", "muted"};
    if (s.output == 0)
        return late_ ? CardLine{"The filter hasn't shown in this game yet. If it stays that way, use Save report below.", "warn"}
                     : CardLine{"Starting the filter\u2026", "muted"};
    return {s.gpuMs >= 0 ? QString("Filter on (%1 ms per frame)").arg(s.gpuMs, 0, 'f', 2) : QString("Filter on"), "good"};
}

// Keeps what the card says about the running game, for a report made after it closed.
void Window::NoteSeen() {
    if (!edit_.HasRunning()) return;
    const auto& block = edit_.Running();
    const StatusBlock& s = block.status;
    static const char* const kApis[] = {"No picture yet", "Vulkan", "DirectX 12", "DirectX 11", "DirectX 10", "OpenGL", "DirectX 9"};
    ReportGame g;
    g.name = edit_.RunningGame().name;
    g.exe = block.exe;
    g.running = true;
    g.card = block.antiCheat[0] ? std::string("Left alone: ") + block.antiCheat : CardStatus().text.toStdString();
    g.facts.push_back(std::string(s.api < std::size(kApis) ? kApis[s.api] : "?") + (edit_.RunningGame().windows ? ", Windows game" : ", Linux game"));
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
    box->addWidget(Segments("Add", {"Steam", "Other games and emulators"}, steam_ ? 0 : 1, [=, this](int i) {
        steam_ = i == 0;
        ways[1 - i]->hide();
        ways[i]->show();
    }));
    steps[0]->addWidget(Text("1. In Steam, right-click the game, then Properties, General."));
    steps[0]->addWidget(Text("2. Paste this under Launch Options:"));
    steps[0]->addWidget(code(Line()));
    auto* copy = Button("Copy the line", "main", [] {});
    QObject::connect(copy, &QPushButton::clicked, copy, [this, copy] {
        QGuiApplication::clipboard()->setText(Line());
        copy->setText("Copied");
        QTimer::singleShot(2000, copy, [copy] { copy->setText("Copy the line"); });
    });
    steps[0]->addWidget(copy);
    steps[0]->addWidget(Text("3. Start the game. It shows up here by itself."));
    steps[0]->addWidget(Text("The line is the same for every game.", "caption"));
    steps[1]->addWidget(Text("1. Start the game or emulator from a terminal or a launcher with Phosphor in front:"));
    steps[1]->addWidget(code("\"" + folder_ + "/phosphor\" <game>"));
    steps[1]->addWidget(Text("2. In an emulator, pick its Vulkan renderer."));
    steps[1]->addWidget(Text("For an OpenGL game, add --opengl after phosphor.", "caption"));
    for (QWidget* w : ways) box->addWidget(w);
    ways[steam_ ? 1 : 0]->hide();
}

QWidget* Window::FilterSwitch(const std::string& exe) {
    return MakeSwitch("Filter", edit_.FilterOn(exe), [this, exe](bool on) {
        edit_.SetFilter(exe, on);
        Later();
    });
}

void Window::GamesTab(QVBoxLayout* page) {
    const auto& games = edit_.Games();
    if (games.empty() && !edit_.HasRunning()) {
        auto* c = Card(page);
        c->addWidget(Text("Add your first game", "title"));
        c->addWidget(Text("Phosphor only runs in games you start with it.", "muted"));
        AddSteps(c);
        page->addWidget(Flow({UpdateButton()}));
        if (!updateText_.isEmpty()) page->addWidget(Text(updateText_, "muted"));
        return;
    }
    if (!edit_.HasRunning()) {
        Card(page)->addWidget(Text("No game is running. Start one, or pick one below to change its look.", "muted"));
    } else if (edit_.Running().antiCheat[0]) {
        auto* c = Card(page, "note");
        c->addWidget(Text(Q(edit_.RunningGame().name) + " runs without the filter", "heading"));
        c->addWidget(Text(QString("It uses %1. A filter inside the game could get you banned, so Phosphor stays out.").arg(edit_.Running().antiCheat)));
        c->addWidget(Text("You can take Phosphor's line out of its Launch Options.", "caption"));
    } else {
        const auto& g = edit_.RunningGame();
        auto* card = Card(page);
        auto* row = new QHBoxLayout;
        row->setSpacing(Px(16));
        auto* left = new QVBoxLayout;
        left->addWidget(Text(Q(g.name), "title"));
        left->addWidget(Text(Q(g.exe) + (g.windows ? " \u00b7 Windows game" : " \u00b7 Linux game"), "muted"));
        const CardLine line = CardStatus();
        left->addWidget(Text(line.text, line.role));
        row->addLayout(left, 1);
        auto* right = new QVBoxLayout;
        auto* filter = new QHBoxLayout;
        filter->setSpacing(Px(10));
        filter->addWidget(Text("Filter", "strong", false));
        filter->addWidget(FilterSwitch(g.exe));
        right->addLayout(filter);
        right->addWidget(Button("CRT settings", "", [this, exe = g.exe] { picked_ = exe; Show(kFilter); }), 0, Qt::AlignRight);
        row->addLayout(right);
        card->addLayout(row);
    }

    auto* heading = new QHBoxLayout;
    heading->addWidget(Text("Your games", "heading"), 1);
    auto* report = Button("Save report", "link", [this] { SaveReport(); });
    report->setToolTip("Game not filtered? This saves a text file to send for help. Phosphor sends nothing.");
    heading->addWidget(report);
    page->addLayout(heading);
    auto* list = Card(page);
    list->setContentsMargins(Px(6), Px(6), Px(6), Px(6));
    list->setSpacing(Px(2));
    auto* group = new QButtonGroup(list->parentWidget());
    const auto add = [&](const std::string& exe, const QString& name, const QString& about, bool running) {
        auto* b = Button("", "game", [this, exe] { picked_ = exe; Later(); });
        b->setObjectName("game" + Q(exe));
        b->setAccessibleName(name + ", " + about + (running ? ", running" : ""));
        b->setCheckable(true);
        b->setChecked(exe == picked_);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->installEventFilter(this);   // a double-click opens the settings
        auto* l = new QHBoxLayout(b);
        l->setContentsMargins(Px(12), Px(8), Px(12), Px(8));
        l->setSpacing(Px(12));
        QLabel* labels[] = {Text(name, exe.empty() ? "strong" : ""), Text(about, "muted"), Text(running ? "Running" : "", "good", false)};
        for (QLabel* t : labels) t->setAttribute(Qt::WA_TransparentForMouseEvents);
        l->addWidget(labels[0], 5);
        l->addWidget(labels[1], 6);
        l->addWidget(labels[2], 0);
        labels[2]->setMinimumWidth(Px(56));   // the same columns in every row
        // A button doesn't ask its layout for its height.
        const int column = std::max(Px(80), (width() - Px(24 * 2 + 6 * 2 + 12 * 4 + 56)) * 5 / 11 - Px(12));
        b->setFixedHeight(std::max({Px(40), labels[0]->heightForWidth(column) + Px(16), labels[1]->heightForWidth(column) + Px(16)}));
        group->addButton(b);
        list->addWidget(b);
    };
    add("", "Default settings", "For games without their own settings", false);
    for (const auto& g : games) {
        const Settings s = edit_.SettingsOf(g.exe);
        add(g.exe, Q(g.name), Q(ModelName(s.model)) + " \u00b7 " + QString::fromStdWString(ResolutionText(s, false)) + " \u00b7 filter " +
            (edit_.FilterOn(g.exe) ? "on" : "off"), edit_.IsRunning(g.exe));
    }
    std::vector<QWidget*> buttons = {Button("Add a game", "", [this] { AddGameDialog(); })};
    if (!picked_.empty()) buttons.push_back(Button("Remove", "", [this] { RemoveGameDialog(); }));
    buttons.push_back(Button("CRT settings", "", [this] { Show(kFilter); }));
    // Five equal buttons don't fit "Browse presets (44)" in one row: two groups, one under the other in a narrow window.
    QWidget* groups[] = {Buttons(buttons), Buttons({UpdateButton(), PresetsButton()})};
    const int need[] = {groups[0]->sizeHint().width(), groups[1]->sizeHint().width()};
    const bool beside = need[0] + need[1] + Px(16) <= width() - 2 * Px(24);
    auto* row = new QBoxLayout(beside ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    row->setSpacing(Px(beside ? 16 : 8));
    for (int i = 0; i < 2; ++i) row->addWidget(groups[i], beside ? need[i] : 0);
    page->addLayout(row);
    if (!updateText_.isEmpty()) page->addWidget(Text(updateText_, "muted"));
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
    d.Run();
}

void Window::RemoveGameDialog() {
    const auto& games = edit_.Games();
    const auto it = std::find_if(games.begin(), games.end(), [&](const auto& g) { return g.exe == picked_; });
    if (it == games.end()) return;
    if (!Ask("Remove " + Q(it->name) + "?",
             "This deletes its look. To stop starting it with Phosphor, take the line out of its Steam Launch Options.", "Remove"))
        return;
    const std::string exe = picked_;
    picked_.clear();
    edit_.Remove(exe);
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

void Window::ModelCard(QVBoxLayout* card) {
    const Settings& s = edit_.Look();
    const int preset = edit_.ActivePreset();
    auto* top = new QHBoxLayout;
    top->addWidget(Text("CRT model", "heading"), 1);
    auto* presets = Button("Presets \u25be", "link", [] {});
    QObject::connect(presets, &QPushButton::clicked, presets, [this, presets] { PresetsMenu(presets); });
    top->addWidget(presets);
    card->addLayout(top);
    auto* models = new QVBoxLayout;
    models->setSpacing(0);
    for (int i = 1; i <= kModelCount; ++i) {
        const int m = i % kModelCount;   // Custom comes last
        auto* r = new ModelRow(m == kModelCustom && preset >= 0 ? Q(edit_.Presets()[preset].preset.name) : Q(ModelName(m)));
        r->setObjectName(QString("model%1").arg(m));
        r->setChecked(m == s.model);
        QObject::connect(r, &QRadioButton::clicked, r, [this, m] {   // the picked one too: it fits the mask to this screen
            edit_.PickModel(m);
            Later();
        });
        models->addWidget(r);
    }
    card->addLayout(models);
    QString about = Q(ModelDescription(s.model));
    if (s.model == kModelCustom) about = "Your own values: change any mask, signal or color setting.";
    if (preset >= 0) about = Q(edit_.Presets()[preset].preset.description);
    if (about.isEmpty()) about = "Saved preset. Changing a setting switches to Custom; the preset stays as saved.";
    card->addWidget(Text(about));
    auto* picture = new Picture([this, s](int w, int h) { return Sample(s, w, h); });
    picture->setAccessibleName("Sample picture with this look");
    picture->setToolTip("<p>A made-up test picture with this look, enlarged. The screen curve and bezel aren't shown.</p>");
    card->addWidget(picture);
    if (edit_.CanUndo())
        card->addWidget(Button("Undo", "link", [this] {
            edit_.Undo();
            Later();
        }));
    card->addWidget(Row("Tube and bezel", MakeSwitch("Tube and bezel", s.modelShape, [this](bool on) {
        Settings n = edit_.Look();
        n.modelShape = on;
        ApplyModelShape(n, on ? ShapeModel(n) : (int)kModelCustom);
        edit_.Change(n, false);
        Later();
    }), "On: picking a CRT model also sets its screen curve, color fringing and bezel. Off: models leave them alone."));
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
        add(Row(d.label, SliderBox(k, value), d.tip));
    };

    switch (page_) {
    case kPagePicture: {
        int n = 0;
        const ResolutionChoice* c = ResolutionChoices(false, &n);
        QStringList items;
        for (int i = 0; i < n; ++i) items << Q(c[i].label) + (c[i].hint && *c[i].hint ? "  \u00b7  " + Q(c[i].hint) : QString());
        const int now = ResolutionIndex(s, false);
        items << "Custom" + (now < 0 ? "  \u00b7  " + QString::fromStdWString(ResolutionText(s, false)) : QString());
        auto* d = MakeDropdown("Resolution", items, now < 0 ? n : now, [=](int i) {
            if (i < n) change(false, [i](Settings& look) { ApplyResolution(look, false, i); });
        });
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
            find->setToolTip("<p>Reads from the picture how many lines the game draws.</p>");
            find->setEnabled(!find_ || findPaused_);
            l->addWidget(d, 1);
            l->addWidget(find);
        }
        add(Row("Resolution", resolution, "The lines of the game's console. For 3D games keep 240p or 480p and raise the "
                                 "emulator's resolution."));
        add(Row("Game type", Segments("Game type", {"3D", "Pixel art"}, s.decimateX ? 1 : 0, [=](int i) {
            change(false, [i](Settings& n) { n.decimateX = i == 1; n.lineAverage = i == 0; });
        }), "3D smooths edges. Pixel art keeps pixels crisp, for sprite games."));
        add(Row("Shape", MakeDropdown("Shape", {"Fill", "4:3", "16:9", "Auto", "Stretch to 4:3"}, std::clamp(s.aspect, 0, 4), [=](int i) {
            change(false, [i](Settings& n) { n.aspect = i; });
        }), "Auto finds black bars by itself. Stretch to 4:3 fixes games that look too wide or too narrow."));
        add(Row("Integer scaling", MakeSwitch("Integer scaling", s.evenLines, [=](bool on) {
            change(false, [on](Settings& n) { n.evenLines = on; });
        }), "Makes every scanline the same height. The picture may shrink a little."));
        slider(kScan);
        break;
    }
    case kPageScreen: {
        int size = 1;
        for (int i = 0; i < (int)std::size(kMaskSizes); ++i)
            if (kMaskSizes[i] == s.maskSize) size = i;
        add(Row("Mask", Segments("Mask", {"Off", "Grille", "Slot", "Dot"}, s.mask, [=](int i) { change(true, [i](Settings& n) { n.mask = i; }); }),
                "Grille: Trinitron, PVM and BVM. Slot: arcade monitors and many TVs. Dot: most home TVs."));
        // Settings that do nothing right now are hidden: without a mask, a bezel or a curve.
        if (s.mask != 0) add(Row("Mask size", Segments("Mask size", {"2 px", "3 px", "4 px", "6 px", "8 px"}, size, [=](int i) {
            change(true, [i](Settings& n) { n.maskSize = kMaskSizes[i]; });
        }), "Screen pixels per color group. Models and downloaded presets pick the size for your screen."));
        if (s.mask != 0) slider(kMaskStrength);
        if (s.mask != 0) slider(kHighlights);
        if (s.mask == 1) add(Row("Soft stripes", MakeSwitch("Soft stripes", s.maskSoft, [=](bool on) { change(true, [on](Settings& n) { n.maskSoft = on; }); }),
                "Keeps the stripes visible in bright areas. Grille only."));
        add(Row("Vertical game", MakeSwitch("Vertical game", s.verticalGame, [=](bool on) {
            change(false, [on](Settings& n) { n.verticalGame = on; });
        }), "For vertical arcade games. The scanlines run top to bottom."));
        break;
    }
    case kPageSignal:
        add(Row("Cable", MakeDropdown("Cable", {"RGB", "Component", "S-Video", "Composite", "RF (aerial)"}, std::clamp(s.cable, 0, 4), [=](int i) {
            change(true, [i](Settings& n) { n.cable = i; });
        }), "RGB is sharpest. Composite and RF are the softest, like an old home TV."));
        slider(kRinging);
        slider(kBlur);
        slider(kGlow);
        add(Row("Dither blending", MakeSwitch("Dither blending", s.ditherBlend, [=](bool on) {
            change(false, [on](Settings& n) { n.ditherBlend = on; });
        }), "Turns dotted shadows and waterfalls see-through. Pick the game's exact Resolution first."));
        if (s.cable >= 3)
            add(Row("Real composite", MakeDropdown("Real composite", {"Off", "PlayStation, Saturn, N64", "NES and SNES", "Mega Drive / Genesis"},
                                                   std::clamp(s.composite, 0, 3), [=](int i) { change(false, [i](Settings& n) { n.composite = i; }); }),
                    "Rainbows and blended dithering, as over a composite cable. Pick the game's console."));
        break;
    case kPageColor: {
        slider(kGamma);
        slider(kWhite);
        slider(kSaturation);
        const int now = (int)(std::find(std::begin(kPhosphorOrder), std::end(kPhosphorOrder), s.phosphors) - kPhosphorOrder);
        add(Row("Phosphors", MakeDropdown("Phosphors", {"Modern (sRGB)", "US TVs", "Japanese TVs", "European TVs"}, now % 4, [=](int i) {
            change(true, [i](Settings& n) { SetPhosphors(n, kPhosphorOrder[i]); });
        }), "US, Japanese and European TVs each showed colors a little differently. Japanese also sets White point to 9300 K."));
        slider(kBrightness);
        break;
    }
    case kPageTube:
        slider(kCurve);
        if (s.curve > 0) add(Row("Curve shape", Segments("Curve shape", {"Round", "Flat top"}, s.curveType == 1, [=](int i) {
            change(false, [i](Settings& n) { n.curveType = i; });
        }), "Round: most TVs. Flat top: Trinitron, PVM and BVM, curved side to side only."));
        slider(kFringing);
        slider(kFocus);
        slider(kBlack);
        add(Row("Video levels", Segments("Video levels", {"Full", "Limited"}, s.videoLevels == 1, [=](int i) {
            change(false, [i](Settings& n) { n.videoLevels = i; });
        }), "Pick Limited only if blacks look gray and whites look dull."));
        break;
    default: {
        QStringList names;
        for (int i = 0; i < 5; ++i) names << Q(BezelName(i));
        add(Row("Bezel", MakeDropdown("Bezel", names, std::clamp(s.bezel, 0, 4), [=](int i) { change(false, [i](Settings& n) { n.bezel = i; }); }),
                "A frame around the picture that reflects it."));
        if (s.bezel == 0) break;
        add(Row("Bezel color", Segments("Bezel color", {"Black", "Dark gray"}, s.bezelColor == 1, [=](int i) {
            change(false, [i](Settings& n) { n.bezelColor = i; });
        }), "Black stays fully off on an OLED screen. Dark gray catches a little light."));
        add(Row("Picture size", Segments("Picture size", {"Full", "Fit bezel", "Fill bars"}, s.bezelExtended ? 2 : s.bezelFit ? 1 : 0, [=](int i) {
            change(false, [i](Settings& n) { n.bezelFit = i == 1; n.bezelExtended = i == 2; });
        }), "Full: the bezel shows where there's room. Fit bezel: shrinks the picture. Fill bars: fills the side bars."));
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
    const auto field = [&](const char* name, const QString& label, int value) {
        d.box->addWidget(Text(label));
        auto* e = new QLineEdit(value ? QString::number(value) : QString());
        e->setObjectName(name);
        e->setAccessibleName(name);
        e->setMaxLength(4);
        d.box->addWidget(e);
        return e;
    };
    auto* lines = field("Height", QString("Height (%1 to %2 lines)").arg(kCustomLinesMin).arg(kCustomLinesMax),
                        std::clamp(s.sourceLines, kCustomLinesMin, kCustomLinesMax));
    auto* width = field("Width", QString("Width (%1 to %2)").arg(kCustomWidthMin).arg(kCustomWidthMax),
                        s.sourceWidth ? std::clamp(s.sourceWidth, kCustomWidthMin, kCustomWidthMax) : 0);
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
    QStringList names = {"Default settings"};
    std::vector<std::string> exes = {""};
    int now = 0;
    for (const auto& g : edit_.Games()) {
        if (g.exe == edit_.Selected()) now = (int)exes.size();
        names << Q(g.name) + (edit_.IsRunning(g.exe) ? " (running)" : "");
        exes.push_back(g.exe);
    }
    auto* top = new QHBoxLayout;
    top->setSpacing(Px(12));
    if (!stack_) top->addWidget(Text("Settings for", "muted", false));
    top->addWidget(MakeDropdown("Settings for", names, now, [this, exes](int i) {
        picked_ = exes[i];
        edit_.Select(picked_);
        Later();
    }), 3);
    top->addStretch(1);
    top->addWidget(Text("Filter", "", false));
    top->addWidget(FilterSwitch(edit_.Selected()));
    page->addLayout(top);

    auto* both = new QBoxLayout(wide_ ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    both->setSpacing(Px(14));
    auto* model = Card(both);
    ModelCard(model);
    model->addStretch(1);
    auto* card = Card(both);
    if (wide_) {
        both->setStretch(0, 5);
        both->setStretch(1, 9);
    }
    card->addWidget(Segments("Page", kPages, page_, [this](int i) { page_ = i; Later(); }));
    PageRows(card);
    card->parentWidget()->setProperty("names", QStringList{"Corner softness", "Mask highlights", "Real composite"});   // the longest on any page
    card->addWidget(Button("Reset " + kPages[page_], "link", [this] {
        edit_.ResetPage(page_);
        Later();
    }), 0, Qt::AlignRight);
    card->addStretch(1);
    card->addWidget(Rule());
    const bool defaults = edit_.Selected().empty();
    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(Px(12));
    bottom->addWidget(Text(defaults ? "Used by games without their own settings. Saves automatically."
                           : edit_.HasOwn() ? "Saves automatically for this game."
                                            : "Uses the default settings until you change something.", "caption"), 1);
    if (defaults || edit_.HasOwn())
        bottom->addWidget(Button(defaults ? "Factory reset" : "Use defaults", "", [this, defaults] {
            const bool yes = defaults ? Ask("Reset the default settings?", "They go back to how Phosphor came. Games with their own settings keep them.", "Reset")
                                      : Ask("Use default settings for " + Q(edit_.SelectedName()) + "?", "This game's own settings will be deleted.", "Reset");
            if (yes) edit_.UseDefaults();
            Later();
        }));
    card->addLayout(bottom);
    page->addLayout(both);
}

// ---------------------------------------------------------------- presets

void Window::PresetsMenu(QPushButton* from) {
    edit_.ReadPresets();
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto item = [&](const char* text, auto fn) { QObject::connect(menu->addAction(text), &QAction::triggered, this, fn); };
    item("Browse presets", [this] { BrowsePresets(); });
    item("Save this look", [this] { SavePreset(); });
    menu->addSeparator();
    item("Import", [this] {
        const QString path = QFileDialog::getOpenFileName(this, "Import a Phosphor preset", QDir::homePath(), "Phosphor presets (*.phosphor);;Text files (*.txt)");
        if (!path.isEmpty()) ImportPreset(path);
    });
    item("Export", [this] {
        const int active = edit_.ActivePreset();
        const std::string name = active >= 0 ? edit_.Presets()[active].preset.name : "My " + Q(ModelName(edit_.Look().model)).toStdString();
        ExportPreset(active >= 0 ? edit_.Presets()[active].preset : MakePreset(edit_.Look(), name, "", "", PHOSPHOR_VERSION_STRING));
    });
    menu->addSeparator();
    item("Get new presets", [this] { GetPresets(); });
    menu->popup(from->mapToGlobal(QPoint(0, from->height())));
}

bool Window::BrowsePresets() {
    Dialog d(this, "Presets");
    auto* list = new QListWidget;
    list->setAccessibleName("Presets");
    list->setMinimumHeight(Px(200));
    d.box->addWidget(list, 1);
    auto* about = Text("");
    d.box->addWidget(about);
    auto* pictureBox = new QVBoxLayout;
    d.box->addLayout(pictureBox);
    const auto current = [=] { return list->currentItem() ? list->currentItem()->data(Qt::UserRole).toInt() : -1; };
    const auto fill = [=, this](int select) {
        list->clear();
        for (const PresetGroup& g : edit_.Groups()) {
            auto* head = new QListWidgetItem(Q(g.name), list);
            head->setFlags(Qt::NoItemFlags);
            for (int i : g.items) {
                const Preset& p = edit_.Presets()[i].preset;
                auto* row = new QListWidgetItem("    " + Q(edit_.Presets()[i].downloaded ? SplitPresetName(p.name).title : p.name), list);
                row->setData(Qt::UserRole, i);
                if (i == select || !list->currentItem()) list->setCurrentItem(row);
            }
        }
    };
    auto* use = Button("Use", "main", [=, this, &d] {
        if (current() < 0) return;
        edit_.UsePreset(Preset(edit_.Presets()[current()].preset));
        d.accept();
    });
    auto* rename = Button("Rename", "", [=, this, &d] {
        const int i = current();
        if (i < 0) return;
        Dialog r(&d, "Rename preset");
        auto* name = new QLineEdit(Q(edit_.Presets()[i].preset.name));
        name->setMaxLength((int)kPresetNameMax);
        name->setAccessibleName("Name");
        r.box->addWidget(name);
        r.Buttons({{"Rename", 1}, {"Cancel", 0}});
        if (r.Run(360) != 1) return;
        const std::string clean = CleanPresetText(name->text().toStdString(), kPresetNameMax);
        if (clean.empty()) return;
        const int taken = edit_.FindPreset(clean);
        if (taken >= 0 && taken != i) Tell("This name is taken", "Another preset is called \"" + Q(clean) + "\".");
        else if (!edit_.Rename(i, clean)) Tell("Couldn't rename the preset", "Phosphor can't write to " + Q(PresetsDir()) + ". Check that it isn't read-only.");
        fill(edit_.FindPreset(clean));
    });
    auto* remove = Button("Delete", "", [=, this] {
        const int i = current();
        if (i < 0 || !Ask("Delete \"" + Q(edit_.Presets()[i].preset.name) + "\"?", "Games that use its look keep it.", "Delete")) return;
        edit_.Delete(i);
        fill(-1);
    });
    auto* send = Button("Export", "", [=, this] {
        if (current() >= 0) ExportPreset(edit_.Presets()[current()].preset);
    });
    d.box->addWidget(Buttons({use, rename, remove, send, Button("Close", "", [&d] { d.reject(); })}));
    QObject::connect(list, &QListWidget::currentRowChanged, list, [=, this] {
        const int i = current();
        for (QWidget* b : {(QWidget*)use, (QWidget*)remove, (QWidget*)send}) b->setEnabled(i >= 0);
        rename->setEnabled(i >= 0 && !edit_.Presets()[i].downloaded);
        while (QLayoutItem* old = pictureBox->takeAt(0)) {
            delete old->widget();
            delete old;
        }
        if (i < 0) {
            about->setText(edit_.Presets().empty() ? "No presets yet. Close this and pick Get new presets, or save a look of your own." : "");
            return;
        }
        const Preset& p = edit_.Presets()[i].preset;
        about->setText(p.description.empty() ? "A preset of CRT settings." : Q(p.description));
        Settings s = edit_.Look();
        ApplyPresetLook(s, PresetLookOn(p, edit_.screenHeight), false);
        pictureBox->addWidget(new Picture([this, s](int w, int h) { return Sample(s, w, h); }));
    });
    QObject::connect(list, &QListWidget::itemActivated, use, [use] { use->click(); });
    fill(edit_.ActivePreset());
    if (edit_.Presets().empty()) emit list->currentRowChanged(-1);
    auto* note = Text("\"Use\" puts the preset on: " + Q(edit_.SelectedName()) + ".", "caption");
    d.box->addWidget(note);
    FindNewPresets([this, note = QPointer<QLabel>(note)] {
        if (note) note->setText(note->text() + (newPresets_ ? " " + PresetsText() + " on the Games tab." : QString(" No new presets, checked just now.")));
    });
    const bool used = d.Run(520) != 0;
    Later();
    return used;
}

bool Window::StorePreset(Preset p) {
    if (edit_.FindPreset(p.name) >= 0) {
        Dialog d(this, "A preset named \"" + Q(p.name) + "\" already exists");
        d.box->addWidget(Text("Replace it, or keep both and save this one with a number after its name."));
        d.Buttons({{"Keep both", 1}, {"Replace", 2}, {"Cancel", 0}});
        const int pick = d.Run();
        if (!pick) return false;
        if (pick == 1) p.name = edit_.FreeName(p.name);
    }
    if (edit_.Store(p)) return true;
    Tell("Couldn't save the preset", "Phosphor can't write to " + Q(PresetsDir()) + ". Check that it isn't read-only.");
    return false;
}

void Window::SavePreset() {
    const int active = edit_.ActivePreset();
    Dialog d(this, "Save preset");
    d.box->addWidget(Text("Use this look on other games, or share it. Resolution and Shape aren't saved."));
    const auto field = [&](const char* label, const QString& text, size_t max) {
        d.box->addWidget(Text(label));
        auto* e = new QLineEdit(text);
        e->setAccessibleName(label);
        e->setMaxLength((int)max);
        d.box->addWidget(e);
        return e;
    };
    const QString first = active >= 0 ? Q(edit_.Presets()[active].preset.name)
                        : edit_.Look().model != kModelCustom ? "My " + Q(ModelName(edit_.Look().model)) : QString("My preset");
    auto* name = field("Name", first, kPresetNameMax);
    auto* about = field("Description (optional)", "", kPresetDescriptionMax);
    auto* author = field("Author (optional)", Q(ReadIniValue("app", "preset_author")), kPresetAuthorMax);
    d.Buttons({{"Save", 1}, {"Cancel", 0}});
    name->selectAll();
    name->setFocus();
    if (d.Run() != 1) return;
    const Preset p = MakePreset(edit_.Look(), name->text().toStdString(), author->text().toStdString(), about->text().toStdString(), PHOSPHOR_VERSION_STRING);
    if (p.name.empty()) return Tell("The preset needs a name", "Nothing was saved.");
    linux_store::SetAppValue("app", "preset_author", p.author);
    StorePreset(p);
    Later();
}

void Window::ImportPreset(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return Tell("Couldn't open the file", "Phosphor can't read " + path + ". Close other programs that use it, then try again.");
    const PresetRead r = ReadPreset(f.read(kPresetMaxBytes * 2 + 1).toStdString(), PHOSPHOR_VERSION_STRING, QFileInfo(path).completeBaseName().toStdString());
    if (!r.ok()) return Tell("This isn't a Phosphor preset", "It may be damaged. Get the file again, or choose another one.");
    if (r.needsNewer) return Tell("This preset needs a newer Phosphor", "It needs Phosphor " + Q(r.preset.minVersion) + " or newer.");
    Dialog d(this, "Import \"" + Q(r.preset.name) + "\"?");
    d.box->addWidget(Text(r.preset.description.empty() ? "A preset of CRT settings." : Q(r.preset.description)));
    Settings s = edit_.Look();
    ApplyPresetLook(s, r.preset.look, false);
    d.box->addWidget(new Picture([this, s](int w, int h) { return Sample(s, w, h); }));
    d.box->addWidget(Text("\"Add and use\" uses it on: " + Q(edit_.SelectedName()) + ".", "caption"));
    d.Buttons({{"Add and use", 1}, {"Add to presets", 2}, {"Cancel", 0}});
    const int pick = d.Run();
    if (pick && StorePreset(r.preset) && pick == 1) edit_.UsePreset(r.preset);
    Later();
}

void Window::ExportPreset(Preset p) {
    const QString path = QFileDialog::getSaveFileName(this, "Export the preset", QDir::homePath() + "/" + Q(PresetFileStem(p.name)) + kPresetExtension,
                                                      "Phosphor preset (*.phosphor)");
    if (path.isEmpty()) return;
    QFile f(path);
    const QByteArray text = QByteArray::fromStdString(WritePreset(p));
    if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size()) Tell("Couldn't save the preset", "Phosphor can't write to that folder. Choose another one.");
}

void Window::GetPresets() {
    if (checking_) return;
    checking_ = true;
    github_.CheckLibrary([this](const Github::Library& found) {
        checking_ = false;
        Later();
        if (!found.ok) return Tell("Couldn't get new presets", found.text);
        const long version = LibraryVersionToKeep(found.version, found.needsNewer);
        const std::string today = QDate::currentDate().toString(Qt::ISODate).toStdString();
        if (found.files.empty()) {
            edit_.AddDownloaded({}, version, today);
            newPresets_ = 0;
            return Tell("No new presets", "You have every preset in Phosphor's library.");
        }
        const int n = (int)found.files.size();
        if (!Ask(QString("Add %1 new preset%2?").arg(n).arg(n == 1 ? "" : "s"), "They come from Phosphor's page on GitHub and only hold CRT settings.", "Add")) return;
        if (!edit_.AddDownloaded(found.files, version, today)) return Tell("Couldn't save the presets", "Phosphor can't write to " + Q(PresetsDir()) + ". Check that it isn't read-only.");
        newPresets_ = 0;
        if (BrowsePresets()) Show(kFilter);   // the look is there
    });
}

void Window::dragEnterEvent(QDragEnterEvent* e) {
    const auto urls = e->mimeData()->urls();
    if (urls.size() == 1 && urls[0].isLocalFile() && urls[0].path().endsWith(kPresetExtension)) e->acceptProposedAction();
}
void Window::dropEvent(QDropEvent* e) {
    const QString path = e->mimeData()->urls().value(0).toLocalFile();
    QTimer::singleShot(0, this, [this, path] { ImportPreset(path); });   // the drop has to end first
}

// ---------------------------------------------------------------- Options

void Window::OptionsTab(QVBoxLayout* page) {
    auto* both = new QBoxLayout(wide_ ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    both->setSpacing(Px(14));
    QVBoxLayout* columns[2];
    for (auto*& c : columns) {
        c = new QVBoxLayout;
        c->setSpacing(Px(14));
        both->addLayout(c, 1);
    }
    auto* keys = Card(columns[0]);
    keys->addWidget(Text("In-game shortcuts", "heading"));
    keys->addWidget(Text(captureNote_.isEmpty() ? "Click a box, then press new keys, or Backspace to clear." : captureNote_,
                         captureNote_.isEmpty() ? "caption" : "warn"));
    for (int i = 0; i < (int)std::size(kKeys); ++i) {
        auto* b = Button(capture_ == i ? "Press keys" : KeyText(edit_.Keys().*kKeys[i].key), "", [this, i] {
            capture_ = i;
            captureNote_.clear();
            setFocus();
            Later();
        });
        b->setObjectName(kKeys[i].label);
        b->setAccessibleName(QString(kKeys[i].label) + ", " + b->text());
        keys->addWidget(Row(kKeys[i].label, b));
    }
    auto* look = Card(columns[1]);
    look->addWidget(Text("Appearance", "heading"));
    look->addWidget(Row("Theme", Segments("Theme", {"Dark", "Light", "Match system"}, theme_, [this](int i) {
        QTimer::singleShot(0, this, [this, i] { SetTheme(i); });
    })));
    auto* size = new Slider(textsize::kCount - 1, textsize::IndexOf(textSize_));
    size->setObjectName("Text size");
    size->setAccessibleName("Text size");
    size->setPageStep(1);
    auto* percent = Text(QString("%1%").arg(textSize_), "", false);
    look->addWidget(Row("Text size", SliderBox(size, percent)));
    QObject::connect(size, &QSlider::valueChanged, size, [=, this](int i) {
        percent->setText(QString("%1%").arg(textsize::kStops[i]));
        // On release while dragging: the slider would move away under the pointer.
        if (!size->isSliderDown()) QTimer::singleShot(0, this, [this, i] { SetTextSize(textsize::kStops[i]); });
    });
    QObject::connect(size, &QSlider::sliderReleased, size, [=, this] {
        const int i = size->value();
        QTimer::singleShot(0, this, [this, i] { SetTextSize(textsize::kStops[i]); });
    });
    auto* general = Card(columns[1]);
    general->addWidget(Text("General", "heading"));
    general->addWidget(Row("OLED pixel shift", MakeSwitch("OLED pixel shift", edit_.OledCare(), [this](bool on) {
        edit_.SetOledCare(on);
        Saved(!edit_.SaveFailed());
    }), "Moves the picture by 1 pixel a minute, so an OLED screen wears evenly."));
    auto* profiles = Card(columns[1]);
    profiles->addWidget(Text("Game profiles", "heading"));
    auto* path = Text(Q(ProfilesDir()).replace("/", QString("/") + QChar(0x200B)));   // may break after each folder
    path->setAccessibleName(Q(ProfilesDir()));
    profiles->addWidget(path);
    profiles->addWidget(Text("Each saved game gets a file here.", "caption"));
    profiles->addWidget(Button("Open folder", "", [] {
        QDir().mkpath(Q(ProfilesDir()));
        QDesktopServices::openUrl(QUrl::fromLocalFile(Q(ProfilesDir())));
    }));
    for (auto* c : columns) c->addStretch(1);
    page->addLayout(both);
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
        captureNote_ = "That key can't be a shortcut.";
        return;
    }
    unsigned code = Code(e, vk);
    if (code == 0x08 || code == 0x2E) code = 0;   // Backspace and Delete alone clear it
    Hotkeys keys = edit_.Keys();
    for (int i = 0; i < (int)std::size(kKeys); ++i)
        if (code && i != slot && keys.*kKeys[i].key == code) {
            captureNote_ = QString("Already used for ") + kKeys[i].label + ".";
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

// ---------------------------------------------------------------- About

void Window::CheckUpdates(bool atStart) {
    checking_ = true;
    if (!atStart) updateText_.clear();
    github_.CheckUpdate(experimental_, [this, atStart](const Github::Update& u) {
        checking_ = false;
        Later();
        if (u.reached) linux_store::SetAppValue("app", "update_last", std::to_string(QDateTime::currentSecsSinceEpoch()));
        if (atStart && u.reached) FindNewPresets();
        if (atStart && !u.newer) return;   // only a newer version is worth a word
        newer_ = u.newer;
        version_ = u.version;
        updateText_ = newer_ ? QString() : u.text;
    });
    Later();
}

QPushButton* Window::UpdateButton() {
    if (newer_)
        return Button("Update to " + version_, "main", [] { QDesktopServices::openUrl(QUrl("https://github.com/EeK9X/Phosphor/releases")); });
    auto* b = Button(checking_ ? "Checking" : "Check for updates", "", [this] { CheckUpdates(false); });
    b->setEnabled(!checking_);
    return b;
}

// Without being asked: only for people who added presets from the library before, and while the daily check is on.
void Window::FindNewPresets(std::function<void()> done) {
    if (!checkAtStart_ || ReadLibraryState().version <= 0) return;
    if (newPresets_) {   // found earlier and still waiting
        if (done) done();
        return;
    }
    github_.CheckLibrary([this, done](const Github::Library& found) {
        if (!found.ok) return;
        const LibraryState now = ReadLibraryState();   // the person may have added or removed some meanwhile
        if (found.version > now.version)
            newPresets_ = (int)std::count_if(found.files.begin(), found.files.end(), [&](const auto& f) {
                return std::find(now.removed.begin(), now.removed.end(), f.first) == now.removed.end();
            });
        Later();
        if (done) done();
    });
}

QString Window::PresetsText() const {
    if (newPresets_) return QString("Get %1 new preset%2").arg(newPresets_).arg(newPresets_ == 1 ? "" : "s");
    const size_t n = edit_.Presets().size();
    return n ? QString("Browse presets (%1)").arg(n) : QString("Get presets");
}

QPushButton* Window::PresetsButton() {
    return Button(PresetsText(), newPresets_ ? "main" : "", [this] {
        if (edit_.Selected() != picked_) edit_.Select(picked_);
        if (newPresets_ || edit_.Presets().empty()) return GetPresets();
        if (BrowsePresets()) Show(kFilter);   // the look is there
    });
}

void Window::AboutTab(QVBoxLayout* page) {
    auto* both = new QBoxLayout(wide_ ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    both->setSpacing(Px(14));
    auto* about = Card(both);
    about->addWidget(Text("Phosphor", "title"));
    about->addWidget(Text("Version " PHOSPHOR_VERSION_STRING " for Linux"));
    about->addWidget(Text("\u00a9 2026 EeK9X"));
    about->addWidget(Flow({Link("Source code", "https://github.com/EeK9X/Phosphor"),
                           Link("License", "https://github.com/EeK9X/Phosphor/blob/main/LICENSE.txt"),
                           Link("Guide", "https://github.com/EeK9X/Phosphor/blob/main/docs/GUIDE.md")}));
    about->addWidget(Flow({Button("Support me on Ko-fi", "", [] { QDesktopServices::openUrl(QUrl("https://ko-fi.com/eek9x")); })}));
    about->addWidget(Text("Made with Qt 6.12.1 (LGPL-3.0). Its licenses are in the window/licenses folder.", "caption"));
    about->addStretch(1);
    auto* updates = Card(both);
    updates->addWidget(Text("Updates", "heading"));
    updates->addWidget(Row("Update channel", Segments("Update channel", {"Stable", "Experimental"}, experimental_, [this](int i) {
        experimental_ = i == 1;
        newer_ = false;
        updateText_.clear();
        Saved(linux_store::SetAppValue("app", "update_channel", experimental_ ? "experimental" : ""));
        if (!checking_) CheckUpdates(false);
    })));
    updates->addWidget(Row("Check at startup", MakeSwitch("Check at startup", checkAtStart_, [this](bool on) {
        checkAtStart_ = on;
        Saved(linux_store::SetAppValue("app", "update_check", on ? "" : "0"));
    }), "Once a day, asks GitHub for a newer version and new presets, so GitHub sees your IP address. Nothing installs by itself."));
    // What a change of channel led to; the button itself is on the Games tab.
    const QString note = checking_ ? "Checking" : newer_ ? "Version " + version_ + " is on the Games tab." : updateText_;
    if (!note.isEmpty()) updates->addWidget(Text(note, "muted"));
    updates->addStretch(1);
    both->setStretch(0, 1);
    both->setStretch(1, 1);
    page->addLayout(both);
}

// ---------------------------------------------------------------- small dialogs

bool Window::Ask(const QString& title, const QString& text, const QString& yes) {
    Dialog d(this, title);
    d.box->addWidget(Text(text));
    d.Buttons({{yes, 1}, {"Cancel", 0}}, yes != "Add");
    return d.Run() == 1;
}

void Window::Tell(const QString& title, const QString& text) {
    Dialog d(this, title);
    d.box->addWidget(Text(text));
    d.Buttons({{"Close", 0}});
    d.Run();
}

}  // namespace phosphor::linux_app
