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
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyleHints>
#include <QUrl>

#include <algorithm>
#include <clocale>
#include <cmath>

#include "../../app/textsize.h"
#include "../../common/sample.h"
#include "../../common/version.h"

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
QWidget* Flow(const std::vector<QWidget*>& widgets, int gap = 12) {
    auto* w = new QWidget;
    auto* l = new FlowLayout(Px(gap));
    for (QWidget* x : widgets) l->addWidget(x);
    w->setLayout(l);
    QSizePolicy p(QSizePolicy::Expanding, QSizePolicy::Preferred);
    p.setHeightForWidth(true);
    w->setSizePolicy(p);
    return w;
}

template <typename Fn>
QWidget* Segments(const QString& name, const QStringList& labels, int current, Fn picked, bool enabled = true) {
    auto* f = new QFrame;
    f->setProperty("role", "seg");
    f->setAccessibleName(name);
    auto* l = new FlowLayout(Px(2), true);
    l->setContentsMargins(Px(3), Px(3), Px(3), Px(3));
    auto* group = new QButtonGroup(f);
    for (int i = 0; i < labels.size(); ++i) {
        auto* b = Button(labels[i], "segment", [=] { picked(i); });
        b->setObjectName(name + labels[i]);
        b->setAccessibleName(name + ": " + labels[i]);
        b->setCheckable(true);
        b->setChecked(i == current);
        b->setEnabled(enabled);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        group->addButton(b);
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
    QObject::connect(d, &QComboBox::activated, d, picked);
    return d;
}

bool g_stack = false;   // the window is too narrow for labels beside their controls

// A label on the left and its control on the right, or below when the window is narrow.
QWidget* Row(const QString& label, QWidget* control, const QString& tip = "", bool enabled = true) {
    auto* w = new QWidget;
    const bool compact = dynamic_cast<Switch*>(control) || qobject_cast<QPushButton*>(control);
    const bool stack = g_stack && !compact;
    auto* l = new QBoxLayout(stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, w);
    l->setContentsMargins(0, Px(5), 0, Px(5));
    l->setSpacing(Px(stack ? 4 : 12));
    auto* t = Text(label);
    t->setEnabled(enabled);
    t->setMinimumWidth(Px(96));
    control->setEnabled(enabled);
    if (!tip.isEmpty()) {
        const QString rich = "<p>" + tip.toHtmlEscaped() + "</p>";   // rich text, so long tips wrap
        t->setToolTip(rich);
        control->setToolTip(rich);
        control->setAccessibleDescription(tip);
    }
    l->addWidget(t, 2);
    l->addWidget(control, compact ? 0 : 5);
    return w;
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
    Dialog(QWidget* parent, const QString& title) : QDialog(parent) {
        setWindowTitle(title);
        setModal(true);
        box = new QVBoxLayout(this);
        box->setContentsMargins(Px(20), Px(18), Px(20), Px(18));
        box->setSpacing(Px(12));
        box->addWidget(Text(title, "title"));
    }
    // The first button is the one Enter presses.
    void Buttons(const std::vector<std::pair<QString, int>>& buttons) {
        std::vector<QWidget*> row;
        for (const auto& [text, code] : buttons) {
            auto* b = Button(text, row.empty() ? "main" : "", [this, code = code] { done(code); });
            b->setDefault(row.empty());
            row.push_back(b);
        }
        box->addWidget(Flow(row));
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
    "How dark the gaps between lines are. Bright areas glow wider, like a real tube."};
const SliderDef kMaskStrength = {"Mask strength", &S::maskStrength, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "How visible the color pattern is. Higher looks more like a CRT, but darker."};
const SliderDef kHighlights = {"Mask in highlights", &S::maskHighlights, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "At 0% the pattern fades in near-white areas, so nothing clips. Higher keeps it there too, like a real tube."};
const SliderDef kRinging = {"Edge ringing", &S::ringing, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "Light and dark halos beside sharp edges, as analog video showed them."};
const SliderDef kBlur = {"Blur", &S::blur, 0, 1, .01f, -1, SliderDef::kPercent, true,
    "Widens the beam's spot sideways, like a CRT's analog signal. At 0 the spot still rounds pixel edges."};
const SliderDef kGlow = {"Glow", &S::glow, 0, .5f, .01f, -1, SliderDef::kPercent, true,
    "Light spreading around bright areas inside the glass. Costs a little GPU time."};
const SliderDef kGamma = {"CRT gamma", &S::gamma, 1.8f, 2.8f, .01f, -1, SliderDef::kDecimal, true,
    "Contrast of the tube. 2.20 keeps the game as it is. Real CRTs were about 2.40 to 2.50, which gives deeper shadows."};
const SliderDef kWhite = {"White point", &S::temperature, 5000, 9300, 100, 6500, SliderDef::kKelvin, true,
    "Color of white. 6500 K is the standard (the tick). Japanese TVs ran cooler: 9300 K, bluer."};
const SliderDef kSaturation = {"Saturation", &S::saturation, 0, 2, .01f, 1, SliderDef::kPercent, true,
    "Color intensity. 100% (the tick) keeps the game's colors."};
const SliderDef kBrightness = {"Brightness", &S::brightness, .5f, 1.5f, .01f, 1, SliderDef::kPercent, true,
    "Raise it if scanlines and the mask make the picture too dark. The tick marks 100%."};
const SliderDef kCurve = {"Screen curve", &S::curve, 0, 1, .01f, -1, SliderDef::kPercent, false,
    "Curved glass: the picture bulges a little and its corners round off, as on most CRT TVs. 0% is a flat screen."};
const SliderDef kFringing = {"Color fringing", &S::convergence, 0, 1, .01f, -1, SliderDef::kPercent, false,
    "Red and blue drift a little apart toward the corners, as on real tubes. Costs some GPU time. 0% is perfect."};
const SliderDef kBlack = {"Black level", &S::blackLevel, 0, .1f, .005f, -1, SliderDef::kPercent, false,
    "Lifts black a little, like a tube's brightness knob. Brings out detail in very dark games. 0% keeps true black."};
const SliderDef kBezelWidth = {"Bezel width", &S::bezelSize, .5f, 1.5f, .01f, 1, SliderDef::kPercent, false,
    "How wide the frame is. 100% (the tick) is the style's own width."};
const SliderDef kReflection = {"Reflection", &S::bezelReflect, 0, 2, .01f, 1, SliderDef::kPercent, false,
    "How strongly the bezel reflects the picture. 100% (the tick) is a glossy plastic bezel."};
const SliderDef kEdgeGlow = {"Edge glow", &S::bezelGlow, 0, 1, .01f, -1, SliderDef::kPercent, false,
    "Light from the picture's edge on the dark border between the picture and the bezel."};

QString ValueText(const SliderDef& d, float v) {
    if (d.format == SliderDef::kDecimal) return QString::number(v, 'f', 2);
    if (d.format == SliderDef::kKelvin) return QString("%1 K").arg(std::lround(v));
    const double percent = std::round(v * 1000) / 10;
    return QString::number(percent, 'f', d.step < .01f && percent != std::floor(percent) ? 1 : 0) + "%";
}

const QStringList kPages = {"Picture", "Screen", "Signal", "Color", "Tube", "Bezel"};
const int kMaskSizes[] = {2, 3, 4, 6};
const int kPhosphorOrder[] = {0, 1, 3, 2};   // list position -> saved value

struct KeyRow {
    const char* label;
    unsigned Hotkeys::*key;
};
const KeyRow kKeys[] = {{"Filter on/off", &Hotkeys::toggle}, {"Next mask", &Hotkeys::mask}, {"Reload settings", &Hotkeys::reload},
                        {"Previous preset", &Hotkeys::presetPrev}, {"Next preset", &Hotkeys::presetNext}};

}  // namespace

unsigned WindowsKey(int key, bool keypad) {
    if (keypad && key >= Qt::Key_0 && key <= Qt::Key_9) return 0x60 + (key - Qt::Key_0);
    if ((key >= Qt::Key_0 && key <= Qt::Key_9) || (key >= Qt::Key_A && key <= Qt::Key_Z)) return (unsigned)key;   // the same codes
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24) return 0x70 + (key - Qt::Key_F1);
    static const struct { int qt; unsigned vk; } keys[] = {
        {Qt::Key_Backspace, 0x08}, {Qt::Key_Tab, 0x09}, {Qt::Key_Return, 0x0D}, {Qt::Key_Enter, 0x0D}, {Qt::Key_Pause, 0x13},
        {Qt::Key_Space, 0x20}, {Qt::Key_PageUp, 0x21}, {Qt::Key_PageDown, 0x22}, {Qt::Key_End, 0x23}, {Qt::Key_Home, 0x24},
        {Qt::Key_Left, 0x25}, {Qt::Key_Up, 0x26}, {Qt::Key_Right, 0x27}, {Qt::Key_Down, 0x28}, {Qt::Key_Print, 0x2C},
        {Qt::Key_Insert, 0x2D}, {Qt::Key_Delete, 0x2E}, {Qt::Key_ScrollLock, 0x91}, {Qt::Key_Semicolon, 0xBA},
        {Qt::Key_Equal, 0xBB}, {Qt::Key_Comma, 0xBC}, {Qt::Key_Minus, 0xBD}, {Qt::Key_Period, 0xBE}, {Qt::Key_Slash, 0xBF},
        {Qt::Key_QuoteLeft, 0xC0}, {Qt::Key_BracketLeft, 0xDB}, {Qt::Key_Backslash, 0xDC}, {Qt::Key_BracketRight, 0xDD},
        {Qt::Key_Apostrophe, 0xDE}};
    if (keypad) {
        if (key == Qt::Key_Asterisk) return 0x6A;
        if (key == Qt::Key_Plus) return 0x6B;
        if (key == Qt::Key_Minus) return 0x6D;
        if (key == Qt::Key_Slash) return 0x6F;
    }
    for (const auto& k : keys)
        if (k.qt == key) return k.vk;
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
    if (const QScreen* s = QGuiApplication::primaryScreen()) room = s->availableGeometry().size();
    resize(std::min(800, room.width() - 20), std::min(680, room.height() - 60));
    if (edit_.HasRunning() && !edit_.Running().antiCheat[0]) picked_ = edit_.RunningGame().exe;
    ApplyTheme();
    QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        if (theme_ == 2) ApplyTheme();
    });
    QObject::connect(&poll_, &QTimer::timeout, this, [this] { Refresh(); });
    poll_.start(500);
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
    if (isMinimized()) return;
    const bool wasRunning = edit_.HasRunning();
    if (!edit_.Poll()) return;
    if (edit_.HasRunning() && !wasRunning && !edit_.Running().antiCheat[0]) picked_ = edit_.RunningGame().exe;
    Later();
}

void Window::Later() {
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
    Footer();
    setUpdatesEnabled(true);
    page->layout()->activate();
    view_->verticalScrollBar()->setValue(scroll);
    if (!name.isEmpty())
        for (QWidget* w : findChildren<QWidget*>(name))
            if (w->isEnabled() && w != focus) { w->setFocus(Qt::OtherFocusReason); break; }
    if (!focusWidget()) setFocus();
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
        const bool dot = i == kAbout && newer_;
        auto* b = Button(QString(names[i]) + (dot ? " \u2022" : ""), "tab", [this, i] { Show((Tab)i); });
        b->setObjectName(names[i]);
        if (dot) b->setAccessibleName("About, a newer version is out");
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
    if (tab_ == kAbout) return;
    footer_ = new QWidget;
    auto* l = new QVBoxLayout(footer_);
    l->setContentsMargins(Px(24), 0, Px(24), Px(12));
    l->setSpacing(Px(12));
    l->addWidget(Rule());
    if (tab_ == kOptions) {
        auto* row = new QHBoxLayout;
        row->addWidget(Text("Everything stays in Phosphor's folder.", "muted"), 1);
        row->addWidget(Button("Uninstall...", "danger", [this] { UninstallDialog(); }));
        l->addLayout(row);
    } else {
        std::vector<QWidget*> hints = {Text("In game", "muted", false)};
        for (int i = 0; i < 3; ++i) {
            auto* w = new QWidget;
            auto* h = new QHBoxLayout(w);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(Px(8));
            h->addWidget(Text(Q(HotkeyName(edit_.Keys().*kKeys[i].key)), "key", false));
            h->addWidget(Text(kKeys[i].label, "muted", false));
            hints.push_back(w);
        }
        l->addWidget(Flow(hints, 18));
    }
    layout()->addWidget(footer_);
}

// ---------------------------------------------------------------- Games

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
        Saved(!edit_.SaveFailed());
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
        const StatusBlock& s = edit_.Running().status;
        const bool on = edit_.FilterOn(g.exe);
        auto* card = Card(page);
        auto* row = new QHBoxLayout;
        row->setSpacing(Px(16));
        auto* left = new QVBoxLayout;
        left->addWidget(Text(Q(g.name), "title"));
        left->addWidget(Text(Q(g.exe) + (g.windows ? " \u00b7 Windows game" : " \u00b7 Linux game"), "muted"));
        if (s.output == 2) left->addWidget(Text("Can't filter this game: it draws in HDR or an unusual format.", "warn"));
        else if (!on) left->addWidget(Text("Filter off", "muted"));
        else left->addWidget(Text(s.gpuMs >= 0 ? QString("Filter on (%1 ms per frame)").arg(s.gpuMs, 0, 'f', 2) : QString("Filter on"), "good"));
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

    page->addWidget(Text("Your games", "heading"));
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
    std::vector<QWidget*> buttons = {Button("Add a game...", "main", [this] { AddGameDialog(); })};
    if (!picked_.empty()) buttons.push_back(Button("Remove", "", [this] { RemoveGameDialog(); }));
    buttons.push_back(Button("Edit CRT settings", "", [this] { Show(kFilter); }));
    page->addWidget(Flow(buttons));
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
             "This deletes its look. The game keeps starting with Phosphor until you take the line out of its Launch Options in Steam.", "Remove"))
        return;
    const std::string exe = picked_;
    picked_.clear();
    edit_.Remove(exe);
    Saved(!edit_.SaveFailed());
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
    v.gameColumns = s.sourceWidth > 0 ? s.sourceWidth : lines * (s.aspect == 1 ? 4.0 / 3 : s.aspect == 2 ? 16.0 / 9 : (double)px.width() / px.height());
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
        QObject::connect(r, &QRadioButton::clicked, r, [this, m] {
            edit_.PickModel(m);
            Saved(!edit_.SaveFailed());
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
    card->addWidget(Row("Use the model's tube and bezel", MakeSwitch("Use the model's tube and bezel", s.modelShape, [this](bool on) {
        Settings n = edit_.Look();
        n.modelShape = on;
        ApplyModelShape(n, on ? ShapeModel(n) : (int)kModelCustom);
        edit_.Change(n, false);
        Saved(!edit_.SaveFailed());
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
        Saved(!edit_.SaveFailed());
        Later();
    };
    const auto slider = [&](const SliderDef& d, bool enabled = true) {
        const int steps = (int)std::lround((d.hi - d.lo) / d.step);
        const auto at = [&](float v) { return (int)std::lround((v - d.lo) / d.step); };
        auto* box = new QWidget;
        auto* l = new QHBoxLayout(box);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(Px(12));
        auto* k = new Slider(steps, at(s.*d.field), d.neutral >= d.lo ? at(d.neutral) : -1);
        k->setObjectName(d.label);
        k->setAccessibleName(d.label);
        k->setPageStep(std::max(1, steps / 10));
        auto* value = Text(ValueText(d, s.*d.field), "", false);
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        value->setMinimumWidth(Px(52));
        l->addWidget(k, 1);
        l->addWidget(value);
        const auto apply = [this, &d, value](int step, bool save) {
            Settings n = edit_.Look();
            n.*d.field = std::min(d.hi, d.lo + step * d.step);
            value->setText(ValueText(d, n.*d.field));
            edit_.Change(n, d.look, save);
            Saved(!edit_.SaveFailed());
        };
        QObject::connect(k, &QSlider::valueChanged, k, [=, this](int step) {
            apply(step, !k->isSliderDown());
            if (!k->isSliderDown()) Later();
        });
        QObject::connect(k, &QSlider::sliderReleased, k, [=, this] {
            apply(k->value(), true);
            Later();
        });
        add(Row(d.label, box, d.tip, enabled));
    };

    switch (page_) {
    case kPagePicture: {
        int n = 0;
        const ResolutionChoice* c = ResolutionChoices(false, &n);
        QStringList items;
        for (int i = 0; i < n; ++i) items << Q(c[i].label) + (c[i].hint && *c[i].hint ? "  \u00b7  " + Q(c[i].hint) : QString());
        const int now = ResolutionIndex(s, false);
        auto* d = MakeDropdown("Resolution", items, now, [=](int i) { change(false, [i](Settings& n) { ApplyResolution(n, false, i); }); });
        if (now < 0) d->setPlaceholderText(QString::fromStdWString(ResolutionText(s, false)));
        add(Row("Resolution", d, "Match the game's console or computer. 3D games: raise the emulator's internal resolution and keep this at 240p "
                                 "or 480p. Phosphor redraws the picture with this many lines."));
        add(Row("Game type", Segments("Game type", {"3D", "Pixel art"}, s.decimateX ? 1 : 0, [=](int i) {
            change(false, [i](Settings& n) { n.decimateX = i == 1; n.lineAverage = i == 0; });
        }), "3D smooths edges for games drawn in high detail. Pixel art draws each pixel with a smaller, crisper spot, for sprite games."));
        add(Row("Shape", Segments("Shape", {"Fill", "4:3", "16:9", "Auto"}, std::clamp(s.aspect, 0, 3), [=](int i) {
            change(false, [i](Settings& n) { n.aspect = i; });
        }), "Fill: the picture fills the frame. 4:3 or 16:9: the game draws that shape with black bars, and the lines follow the picture. "
            "Auto: Phosphor finds the black bars itself."));
        add(Row("Integer scaling", MakeSwitch("Integer scaling", s.evenLines, [=](bool on) {
            change(false, [on](Settings& n) { n.evenLines = on; });
        }), "Every scanline gets the same number of screen rows, so all lines look alike. The picture shrinks to the nearest whole number."));
        slider(kScan);
        break;
    }
    case kPageScreen: {
        int size = 1;
        for (int i = 0; i < 4; ++i)
            if (kMaskSizes[i] == s.maskSize) size = i;
        add(Row("Mask", Segments("Mask", {"Off", "Grille", "Slot", "Dot"}, s.mask, [=](int i) { change(true, [i](Settings& n) { n.mask = i; }); }),
                "The tube's color pattern. Grille: Sony Trinitron, PVM and BVM. Slot: arcade monitors and many TVs. Dot: most home TVs."));
        add(Row("Mask size", Segments("Mask size", {"2 px", "3 px", "4 px", "6 px"}, size, [=](int i) {
            change(true, [i](Settings& n) { n.maskSize = kMaskSizes[i]; });
        }, s.mask != 0), "Screen pixels per red-green-blue group. On a 4K screen: 2 to 3 px for PVM and BVM monitors, 4 px for TVs, 6 px for "
                         "big arcade and home TVs.", s.mask != 0));
        slider(kMaskStrength, s.mask != 0);
        slider(kHighlights, s.mask != 0);
        add(Row("Soft stripes", MakeSwitch("Soft stripes", s.maskSoft, [=](bool on) { change(true, [on](Settings& n) { n.maskSoft = on; }); }),
                "Grille only. In bright areas the extra light fades out softly into the next stripes, so they keep more of the tube's pattern.",
                s.mask == 1));
        add(Row("Vertical game", MakeSwitch("Vertical game", s.verticalGame, [=](bool on) {
            change(false, [on](Settings& n) { n.verticalGame = on; });
        }), "For vertical arcade games shown upright on a wide screen. The scanlines run top to bottom."));
        break;
    }
    case kPageSignal:
        add(Row("Cable", MakeDropdown("Cable", {"RGB", "Component", "S-Video", "Composite", "RF (aerial)"}, std::clamp(s.cable, 0, 4), [=](int i) {
            change(true, [i](Settings& n) { n.cable = i; });
        }), "How the console was connected. RGB is sharpest. Composite and RF blur color and soften detail like a home TV."));
        slider(kRinging);
        slider(kBlur);
        slider(kGlow);
        add(Row("Video levels", Segments("Video levels", {"Full", "Limited"}, s.videoLevels == 1, [=](int i) {
            change(false, [i](Settings& n) { n.videoLevels = i; });
        }), "Full suits almost every game. Pick Limited only if blacks look gray and whites look dull."));
        if (s.cable >= 3)
            add(Row("Real composite", MakeDropdown("Real composite", {"Off", "PlayStation, Saturn, N64", "NES and SNES", "Mega Drive / Genesis"},
                                                   std::clamp(s.composite, 0, 3), [=](int i) { change(false, [i](Settings& n) { n.composite = i; }); }),
                    "Mixes color into the picture the way a composite cable did, then separates it like a TV. Pick the game's console."));
        break;
    case kPageColor: {
        slider(kGamma);
        slider(kWhite);
        slider(kSaturation);
        const int now = (int)(std::find(std::begin(kPhosphorOrder), std::end(kPhosphorOrder), s.phosphors) - kPhosphorOrder);
        add(Row("Phosphors", MakeDropdown("Phosphors", {"Modern (sRGB)", "US TVs", "Japanese TVs", "European TVs"}, now % 4, [=](int i) {
            change(true, [i](Settings& n) { SetPhosphors(n, kPhosphorOrder[i]); });
        }), "The colors of the tube's phosphors. US TVs look a little softer in reds and greens. Japanese TVs add a bluish 9300 K white. "
            "European TVs are close to modern colors."));
        slider(kBrightness);
        break;
    }
    case kPageTube:
        slider(kCurve);
        add(Row("Curve shape", Segments("Curve shape", {"Round", "Flat top"}, s.curveType == 1, [=](int i) {
            change(false, [i](Settings& n) { n.curveType = i; });
        }, s.curve > 0), "Round: bulges both ways, like most TVs. Flat top: curved side to side only, like Sony Trinitron tubes.", s.curve > 0));
        slider(kFringing);
        slider(kBlack);
        break;
    default: {
        const bool on = s.bezel != 0;
        QStringList names;
        for (int i = 0; i < 5; ++i) names << Q(BezelName(i));
        add(Row("Bezel", MakeDropdown("Bezel", names, std::clamp(s.bezel, 0, 4), [=](int i) { change(false, [i](Settings& n) { n.bezel = i; }); }),
                "A plastic frame around the picture that reflects it."));
        add(Row("Bezel color", Segments("Bezel color", {"Black", "Dark gray"}, s.bezelColor == 1, [=](int i) {
            change(false, [i](Settings& n) { n.bezelColor = i; });
        }, on), "Black stays fully off on an OLED screen away from the reflection. Dark gray catches a little room light.", on));
        add(Row("Picture size", Segments("Picture size", {"Full", "Fit bezel", "Fill bars"}, s.bezelExtended ? 2 : s.bezelFit ? 1 : 0, [=](int i) {
            change(false, [i](Settings& n) { n.bezelFit = i == 1; n.bezelExtended = i == 2; });
        }, on), "Full: the picture keeps its size. Fit bezel: it shrinks so the whole bezel shows. Fill bars: the bezel fills the side bars of 4:3 games.", on));
        slider(kBezelWidth, on);
        slider(kReflection, on);
        slider(kEdgeGlow, on);
    }
    }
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
    card->addWidget(Button("Reset " + kPages[page_], "link", [this] {
        edit_.ResetPage(page_);
        Saved(!edit_.SaveFailed());
        Later();
    }), 0, Qt::AlignRight);
    card->addStretch(1);
    card->addWidget(Rule());
    const bool defaults = edit_.Selected().empty();
    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(Px(12));
    bottom->addWidget(Text(defaults ? "Used by games without their own settings. Changes save automatically."
                           : edit_.HasOwn() ? "Saved for this game. Changes save automatically and show in the running game."
                                            : "Uses the default settings until you change something.", "caption"), 1);
    if (defaults || edit_.HasOwn())
        bottom->addWidget(Button(defaults ? "Factory reset..." : "Use defaults...", "", [this, defaults] {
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
    item("Browse presets...", [this] { BrowsePresets(); });
    item("Save this look...", [this] { SavePreset(); });
    menu->addSeparator();
    item("Import...", [this] {
        const QString path = QFileDialog::getOpenFileName(this, "Import a Phosphor preset", QDir::homePath(), "Phosphor presets (*.phosphor);;Text files (*.txt)");
        if (!path.isEmpty()) ImportPreset(path);
    });
    item("Export...", [this] {
        const int active = edit_.ActivePreset();
        const std::string name = active >= 0 ? edit_.Presets()[active].preset.name : "My " + Q(ModelName(edit_.Look().model)).toStdString();
        ExportPreset(active >= 0 ? edit_.Presets()[active].preset : MakePreset(edit_.Look(), name, "", "", PHOSPHOR_VERSION_STRING));
    });
    menu->addSeparator();
    item("Get new presets", [this] { GetPresets(); });
    menu->popup(from->mapToGlobal(QPoint(0, from->height())));
}

void Window::BrowsePresets() {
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
        edit_.UsePreset(edit_.Presets()[current()].preset);
        Saved(!edit_.SaveFailed());
        d.accept();
    });
    auto* rename = Button("Rename...", "", [=, this, &d] {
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
        else if (!edit_.Rename(i, clean)) Tell("Couldn't rename the preset", "Phosphor can't write to " + Q(PresetsDir()) + ".");
        fill(edit_.FindPreset(clean));
    });
    auto* remove = Button("Delete...", "", [=, this] {
        const int i = current();
        if (i < 0 || !Ask("Delete \"" + Q(edit_.Presets()[i].preset.name) + "\"?", "Games that use its look keep it.", "Delete")) return;
        edit_.Delete(i);
        fill(-1);
    });
    auto* send = Button("Export...", "", [=, this] {
        if (current() >= 0) ExportPreset(edit_.Presets()[current()].preset);
    });
    d.box->addWidget(Flow({use, rename, remove, send, Button("Close", "", [&d] { d.reject(); })}));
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
        ApplyPresetLook(s, p.look, false);
        pictureBox->addWidget(new Picture([this, s](int w, int h) { return Sample(s, w, h); }));
    });
    QObject::connect(list, &QListWidget::itemActivated, use, [use] { use->click(); });
    fill(edit_.ActivePreset());
    if (edit_.Presets().empty()) emit list->currentRowChanged(-1);
    d.Run(520);
    Later();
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
    Tell("Couldn't save the preset", "Phosphor can't write to " + Q(PresetsDir()) + ".");
    return false;
}

void Window::SavePreset() {
    const int active = edit_.ActivePreset();
    Dialog d(this, "Save preset");
    d.box->addWidget(Text("Saves this look so you can use it on other games or share it. Resolution and Shape stay with each game."));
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
    if (!f.open(QIODevice::ReadOnly)) return Tell("Couldn't open the file", "Phosphor can't read " + path + ".");
    const PresetRead r = ReadPreset(f.read(kPresetMaxBytes * 2 + 1).toStdString(), PHOSPHOR_VERSION_STRING, QFileInfo(path).completeBaseName().toStdString());
    if (!r.ok()) return Tell("This isn't a Phosphor preset", "The file isn't a Phosphor preset, or it's damaged.");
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

void Window::ExportPreset(const Preset& p) {
    const QString path = QFileDialog::getSaveFileName(this, "Export the preset", QDir::homePath() + "/" + Q(PresetFileStem(p.name)) + kPresetExtension,
                                                      "Phosphor preset (*.phosphor)");
    if (path.isEmpty()) return;
    QFile f(path);
    const QByteArray text = QByteArray::fromStdString(WritePreset(p));
    if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size()) Tell("Couldn't save the preset", "Phosphor can't write to that folder.");
}

void Window::GetPresets() {
    if (checking_) return;
    checking_ = true;
    github_.CheckLibrary([this](const Github::Library& found) {
        checking_ = false;
        if (!found.ok) return Tell("Couldn't get new presets", found.text);
        const std::string today = QDate::currentDate().toString(Qt::ISODate).toStdString();
        if (found.files.empty()) {
            edit_.AddDownloaded({}, found.version, today);
            return Tell("No new presets", "You have every preset in Phosphor's library.");
        }
        const int n = (int)found.files.size();
        if (!Ask(QString("Add %1 new preset%2?").arg(n).arg(n == 1 ? "" : "s"), "They come from Phosphor's page on GitHub and only hold CRT settings.", "Add")) return;
        if (!edit_.AddDownloaded(found.files, found.version, today)) return Tell("Couldn't save the presets", "Phosphor can't write to " + Q(PresetsDir()) + ".");
        BrowsePresets();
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
    keys->addWidget(Text(captureNote_.isEmpty() ? "Click a box, then press the new keys. The preset shortcuts need this window open." : captureNote_,
                         captureNote_.isEmpty() ? "caption" : "warn"));
    for (int i = 0; i < 5; ++i) {
        auto* b = Button(capture_ == i ? "Press keys..." : Q(HotkeyName(edit_.Keys().*kKeys[i].key)), "", [this, i] {
            capture_ = i;
            captureNote_.clear();
            setFocus();
            Later();
        });
        b->setObjectName(kKeys[i].label);
        b->setAccessibleName(QString(kKeys[i].label) + ", " + b->text());
        b->setMinimumWidth(Px(128));
        keys->addWidget(Row(kKeys[i].label, b));
    }
    auto* look = Card(columns[1]);
    look->addWidget(Text("Appearance", "heading"));
    look->addWidget(Text("Theme"));
    look->addWidget(Segments("Theme", {"Dark", "Light", "Match system"}, theme_, [this](int i) {
        QTimer::singleShot(0, this, [this, i] { SetTheme(i); });
    }));
    auto* sizeText = new QHBoxLayout;
    sizeText->addWidget(Text("Text size", "", false));
    auto* percent = Text(QString("%1%").arg(textSize_), "strong", false);
    sizeText->addWidget(percent);
    sizeText->addStretch(1);
    look->addLayout(sizeText);
    auto* size = new Slider(textsize::kCount - 1, textsize::IndexOf(textSize_));
    size->setObjectName("Text size");
    size->setAccessibleName("Text size");
    size->setPageStep(1);
    look->addWidget(size);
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
    }), "Moves the picture by 1 pixel a minute (2 at most) so an OLED screen wears evenly. You won't see it."));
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

void Window::keyPressEvent(QKeyEvent* e) {
    if (capture_ < 0) return QWidget::keyPressEvent(e);
    const int key = e->key();
    if (key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Shift || key == Qt::Key_Meta || key == Qt::Key_AltGr) return;
    const int slot = capture_;
    capture_ = -1;
    Later();
    if (key == Qt::Key_Escape) return;
    const unsigned vk = WindowsKey(key, e->modifiers() & Qt::KeypadModifier);
    if (!vk) {
        captureNote_ = "That key can't be a shortcut.";
        return;
    }
    const unsigned code = vk | (e->modifiers() & Qt::ControlModifier ? kModCtrl << 16 : 0) | (e->modifiers() & Qt::AltModifier ? kModAlt << 16 : 0) |
                          (e->modifiers() & Qt::ShiftModifier ? kModShift << 16 : 0);
    Hotkeys keys = edit_.Keys();
    for (int i = 0; i < 5; ++i)
        if (i != slot && keys.*kKeys[i].key == code) {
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
    d.box->addWidget(Row("Keep my settings and presets", MakeSwitch("Keep my settings and presets", true, [&keep, about](bool on) {
        keep = on;
        about->setText(on ? "Deletes the program and leaves the Data folder." : "Deletes the program and the Data folder with your settings and presets.");
    })));
    d.box->addWidget(about);
    d.Buttons({{"Uninstall", 1}, {"Cancel", 0}});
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
    if (!atStart) updateText_ = "Looking for a newer Phosphor...";
    github_.CheckUpdate(experimental_, [this, atStart](const Github::Update& u) {
        checking_ = false;
        if (u.ok) linux_store::SetAppValue("app", "update_last", std::to_string(QDateTime::currentSecsSinceEpoch()));
        if (atStart && !u.newer) return;   // only a newer version is worth a word
        newer_ = u.newer;
        updateText_ = u.text;
        Later();
    });
    Later();
}

void Window::AboutTab(QVBoxLayout* page) {
    auto* both = new QBoxLayout(wide_ ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    both->setSpacing(Px(14));
    auto* about = Card(both);
    about->addWidget(Text("Phosphor", "title"));
    about->addWidget(Text("Version " PHOSPHOR_VERSION_STRING " for Linux"));
    about->addWidget(Text("Developed by EeK9X"));
    about->addWidget(Text("License: GPL-3.0"));
    about->addWidget(Link("Support me on Ko-fi", "https://ko-fi.com/eek9x"));
    about->addWidget(Link("Source code on GitHub", "https://github.com/EeK9X/Phosphor"));
    about->addWidget(Text("Phosphor runs without root and installs nothing on your system. The window is made with Qt 6.12.1 (LGPL-3.0); its "
                          "licenses are in the window/licenses folder.", "caption"));
    about->addStretch(1);
    auto* updates = Card(both);
    updates->addWidget(Text("Updates", "heading"));
    if (newer_) updates->addWidget(Text(updateText_, "accent"));
    updates->addWidget(Text("Phosphor asks GitHub for a newer version when this window opens, at most once a day. It never installs by itself.", "muted"));
    updates->addWidget(Text("Update channel"));
    updates->addWidget(Segments("Update channel", {"Stable", "Experimental"}, experimental_, [this](int i) {
        experimental_ = i == 1;
        newer_ = false;
        updateText_.clear();
        Saved(linux_store::SetAppValue("app", "update_channel", experimental_ ? "experimental" : ""));
        Later();
    }));
    if (newer_) {
        updates->addWidget(Button("Open the download page", "main", [] { QDesktopServices::openUrl(QUrl("https://github.com/EeK9X/Phosphor/releases")); }));
    } else {
        auto* check = Button("Check for updates", "main", [this] { CheckUpdates(false); });
        check->setEnabled(!checking_);
        updates->addWidget(check);
        updates->addWidget(Text(updateText_.isEmpty() ? "Not checked yet." : updateText_, "muted"));
    }
    updates->addWidget(Row("Check at startup", MakeSwitch("Check at startup", checkAtStart_, [this](bool on) {
        checkAtStart_ = on;
        Saved(linux_store::SetAppValue("app", "update_check", on ? "" : "0"));
    }), "Off: Phosphor never looks by itself. It contacts GitHub, so GitHub sees your IP address."));
    updates->addStretch(1);
    both->setStretch(0, 1);
    both->setStretch(1, 1);
    page->addLayout(both);
}

// ---------------------------------------------------------------- small dialogs

bool Window::Ask(const QString& title, const QString& text, const QString& yes) {
    Dialog d(this, title);
    d.box->addWidget(Text(text));
    d.Buttons({{yes, 1}, {"Cancel", 0}});
    return d.Run() == 1;
}

void Window::Tell(const QString& title, const QString& text) {
    Dialog d(this, title);
    d.box->addWidget(Text(text));
    d.Buttons({{"Close", 0}});
    d.Run();
}

}  // namespace phosphor::linux_app
