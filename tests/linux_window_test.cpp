// The Linux settings window, driven the way a person does, on Qt's offscreen screen (tests/linux_window_test.sh).
//   linux_window_test                 the checks
//   linux_window_test --network       asks the real GitHub for the newest version and the preset library
//   linux_window_test --pictures DIR  one picture per tab with made-up games, for the README and for looking at
// Every page is also checked at each text size and window width for text that is cut off or outside the window.

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QNetworkProxyFactory>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTcpServer>
#include <QTcpSocket>

#include <linux/input-event-codes.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <map>

#include "../src/common/edit.h"
#include "../src/common/version.h"
#include "../src/linux/link.h"
#include "../src/linux/window/window.h"

using namespace phosphor;
using namespace phosphor::linux_app;

namespace {

int g_failed = 0, g_checks = 0;
void Check(bool ok, const QString& what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAIL: %s\n", qPrintable(what));
}

void Settle(int ms = 0) {
    QElapsedTimer t;
    t.start();
    do {
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    } while (t.elapsed() < ms);
    for (int i = 0; i < 4; ++i) QApplication::processEvents();
}

// A program with a filter in it.
struct Game {
    int stop[2];
    pid_t pid;
    explicit Game(const char* exe, const char* antiCheat = "") {
        int ready[2];
        if (pipe(stop) || pipe(ready)) std::exit(2);
        pid = fork();
        if (!pid) {
            close(stop[1]);
            linux_link::GameBlock* b = linux_link::OpenGame(exe, std::string("/games/") + exe, antiCheat);
            if (b) {
                InitStatus(&b->status, kApiVulkan);
                if (!std::strcmp(exe, "Undrawn.exe")) WriteStatus(&b->status, false, -1.0f, 240, 1, true, 1, 0);
                else
                WriteStatus(&b->status, true, 0.18f, 240, 7, true, 1, 1);
            }
            char c = 1;
            if (write(ready[1], &c, 1) != 1) _exit(1);
            while (read(stop[0], &c, 1) > 0) {
                if (c == 'o') b->openSettings++;                                                                     // the shortcut
                if (c == 'f') WriteFound(&b->status, linux_link::OpenControl()->findId, 217, 360, true);              // answers Find
                if (c == '0') WriteFound(&b->status, linux_link::OpenControl()->findId, 0, 0, false);
            }
            _exit(0);
        }
        close(stop[0]);
        char c;
        if (read(ready[0], &c, 1) != 1) std::exit(2);
        close(ready[0]);
        close(ready[1]);
    }
    void Tell(char what) {
        if (write(stop[1], &what, 1) != 1) std::exit(2);
        usleep(100000);
    }
    void End() {
        close(stop[1]);
        waitpid(pid, nullptr, 0);
    }
};

template <typename T>
T* Find(QWidget* in, const QString& name) {
    for (T* w : in->findChildren<T*>())
        if (w->isVisible() && (w->objectName() == name || w->accessibleName() == name)) return w;
    Check(false, "there is no \"" + name + "\"");
    return nullptr;
}

void Press(QWidget* in, const QString& name) {
    if (auto* b = Find<QAbstractButton>(in, name)) b->click();
    Settle();
}

bool Shows(QWidget* in, const QString& text) {
    for (const QLabel* l : in->findChildren<QLabel*>())
        if (l->isVisible() && l->text().contains(text)) return true;
    return false;
}

// code: the key's number in linux/input-event-codes.h
void Key(QWidget* to, int key, Qt::KeyboardModifiers mods = Qt::NoModifier, unsigned code = 0) {
    QKeyEvent e(QEvent::KeyPress, key, mods, code + 8, 0, 0);
    QApplication::sendEvent(to, &e);
    Settle();
}

void Click(QWidget* on, double x) {
    const QPointF at(x, on->height() / 2.0);
    QMouseEvent down(QEvent::MouseButtonPress, at, on->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(on, &down);
    QMouseEvent up(QEvent::MouseButtonRelease, at, on->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(on, &up);
    Settle();
}

// Runs fn on the dialog that the next step opens.
void OnDialog(std::function<void(QDialog*)> fn) {
    QTimer::singleShot(50, qApp, [fn] {
        auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        Check(d != nullptr, "a dialog opens");
        if (!d) return;
        fn(d);
        if (d->isVisible()) d->reject();
    });
}

// Text that doesn't fit its place, or a control outside the window.
void CheckFit(QWidget* w, const QString& where) {
    for (QWidget* c : w->findChildren<QWidget*>()) {
        if (!c->isVisible() || c->window() != w) continue;
        auto* label = qobject_cast<QLabel*>(c);
        auto* button = qobject_cast<QAbstractButton*>(c);
        if (!label && !button && !qobject_cast<QComboBox*>(c) && !dynamic_cast<QSlider*>(c)) continue;
        const QString text = label ? label->text() : button ? button->text() : c->accessibleName();
        const QRect r(c->mapTo(w, QPoint(0, 0)), c->size());
        const QString what = where + ": \"" + text.left(40) + "\"";
        if (r.left() < 0 || r.right() >= w->width()) Check(false, what + " is outside the window");
        for (QWidget* p = c->parentWidget(); p && p != w; p = p->parentWidget())
            if (p->objectName() == "view") {
                const QRect in(c->mapTo(p, QPoint(0, 0)), c->size());
                if (in.left() < 0 || in.right() >= p->width()) Check(false, what + " is outside the page");
            }
        if (label && label->wordWrap()) {
            if (label->heightForWidth(label->width()) > label->height() + 1) Check(false, what + " is cut off below");
            int widest = 0;
            const QMargins m = label->contentsMargins();
            for (const QString& word : label->text().split(QRegularExpression("[\\s\\x{200B}]")))
                widest = std::max(widest, label->fontMetrics().horizontalAdvance(word));
            if (widest + m.left() + m.right() > label->width() + 1 && !label->text().contains("/phosphor")) Check(false, what + " has a word wider than its place");
        } else if (label && !label->text().isEmpty()) {
            if (label->sizeHint().width() > label->width() + 1 || label->sizeHint().height() > label->height() + 1) Check(false, what + " is cut off");
        } else if (button && !button->text().isEmpty() && !dynamic_cast<ModelRow*>(button)) {
            if (button->sizeHint().width() > button->width() + 1 || button->sizeHint().height() > button->height() + 1) Check(false, what + " is cut off");
        }
    }
    ++g_checks;
}

// Buttons side by side are equally wide, and the controls of a card start in one column right after its longest name.
void CheckColumns(QWidget* w, const QString& where) {
    for (auto* s : w->findChildren<QCheckBox*>())   // no On or Off beside a switch; QCheckBox tells screen readers
        if (dynamic_cast<Switch*>(s) && s->isVisible() && s->width() != Px(44)) Check(false, where + ": \"" + s->accessibleName() + "\" is wider than its switch");
    std::map<std::pair<QWidget*, int>, std::vector<QAbstractButton*>> rows;
    for (auto* b : w->findChildren<QPushButton*>()) {
        const QString role = b->property("role").toString();
        if (b->isVisible() && (role == "" || role == "main" || role == "danger")) rows[{b->parentWidget(), b->y()}].push_back(b);
    }
    for (const auto& [at, row] : rows)
        for (const auto* b : row)
            if (std::abs(b->width() - row[0]->width()) > 1) Check(false, where + ": \"" + b->text() + "\" isn't as wide as the button beside it");
    std::map<QWidget*, std::pair<int, int>> cards;   // where a card's controls start, and the least room after a name
    for (auto* name : w->findChildren<QLabel*>("rowName")) {
        if (!name->isVisible()) continue;
        QWidget* card = name->parentWidget()->parentWidget();
        auto* control = name->parentWidget()->layout()->itemAt(1)->widget();
        const int left = control->mapTo(card, QPoint(0, 0)).x();
        const int room = left - name->mapTo(card, QPoint(0, 0)).x() - name->fontMetrics().horizontalAdvance(name->text());
        const auto it = cards.try_emplace(card, left, room).first;
        if (it->second.first != left) Check(false, where + ": the control of \"" + name->text() + "\" isn't in its card's column");
        it->second.second = std::min(it->second.second, room);
    }
    for (const auto& [card, c] : cards)
        if (c.second < Px(8) || (c.second > Px(40) && !card->property("names").isValid())) Check(false, where + QString(": controls start %1 after the names").arg(c.second));
    ++g_checks;
}

void EveryPage(Window& w, const std::function<void(const QString&)>& fn) {
    const char* tabs[] = {"games", "filter", "options", "about"};
    for (int t = 0; t < 4; ++t) {
        w.Show((Window::Tab)t);
        for (int p = 0; p < (t == Window::kFilter ? 6 : 1); ++p) {
            if (t == Window::kFilter) w.ShowPage(p);
            Settle();
            fn(QString(tabs[t]) + (t == Window::kFilter ? QString("-%1").arg(p) : QString()));
        }
    }
}

void TestFit(Window& w) {
    for (int theme : {0, 1}) {
        w.SetTheme(theme);
        for (int size : {70, 85, 100, 125, 150}) {
            w.SetTextSize(size);
            for (int width : {480, 640, 800, 1280}) {
                w.resize(width, 640);
                Settle();
                EveryPage(w, [&](const QString& page) {
                    const QString where = QString("%1 at %2%, %3 wide").arg(page).arg(size).arg(width);
                    CheckFit(&w, where);
                    CheckColumns(&w, where);
                });
            }
        }
    }
    w.SetTextSize(100);
    w.SetTheme(0);
    w.resize(800, 680);
    Settle();
}

void TestFirstStart(Window& w) {
    Check(w.Edit().Look().maskStrength == 0.45f, "decimals are read the same in every language");
    Check(Shows(&w, "Add your first game"), "the first start explains how to add a game");
    Check(Shows(&w, "/opt/Phosphor/phosphor\" %command%"), "the line for Steam names Phosphor's folder");
    Press(&w, "mainCopy the line");
    Check(QGuiApplication::clipboard()->text() == "\"/opt/Phosphor/phosphor\" %command%", "Copy the line copies it");
    Press(&w, "AddOther games and emulators");
    Check(Shows(&w, "pick its Vulkan renderer") && !Shows(&w, "In Steam, right-click"), "the steps for other games replace those for Steam");
    Press(&w, "AddSteam");
}

void TestGames(Window& w) {
    Game game("Game.exe");
    w.Refresh();
    Settle();
    Check(Shows(&w, "Filter on (0.18 ms per frame)"), "a started game shows up with its cost");
    if (auto* s = Find<QAbstractButton>(&w, "Filter")) s->click();
    Settle();
    Check(Shows(&w, "Filter off") && !w.Edit().FilterOn("Game.exe"), "the Filter switch turns it off for this game");
    Press(&w, "Filter");
    Check(w.Edit().FilterOn("Game.exe"), "and on again");
    Press(&w, "CRT settings");
    Check(w.Edit().Selected() == "Game.exe", "CRT settings opens the game's own look");
    game.End();
    Game cheat("Online.exe", "EasyAntiCheat");
    w.Show(Window::kGames);
    w.Refresh();
    Settle();
    Check(Shows(&w, "Online runs without the filter") && Shows(&w, "It uses EasyAntiCheat"), "a game with anti-cheat says why it has no filter");
    cheat.End();
    w.Refresh();
    Settle();
    Check(Shows(&w, "No game is running"), "an ended game stays in the list without running");

    Game undrawn("Undrawn.exe");
    w.Refresh();
    Settle();
    Check(Shows(&w, "Starting the filter") && !Shows(&w, "Filter on"), "a game that shows no filter yet isn't called filtered");
    Settle(5500);
    w.Refresh();
    Settle();
    Check(Shows(&w, "The filter hasn't shown in this game yet"), "after five seconds the card says so");
    undrawn.End();
    w.Refresh();
    Settle();
    if (FILE* log = std::fopen((DataDir() + "/phosphor.log").c_str(), "a")) {
        std::fputs("made up: /media/somebody/Private/x.dll\n", log);
        std::fclose(log);
    }
    Press(&w, "linkSave report");
    QFile report(QString::fromStdString(DataDir() + "/" + kReportFile));
    const QString text = report.open(QIODevice::ReadOnly) ? QString::fromUtf8(report.readAll()) : QString();
    Check(text.contains("(Undrawn.exe), closed\n  Games tab: The filter hasn't shown"), "Save report has a closed game and what the card said");
    Check(text.contains("made up: x.dll") && !text.contains("Private"), "and the log, without folder names");
}

void Release(QWidget* to, int key, unsigned code) {
    QKeyEvent e(QEvent::KeyRelease, key, Qt::ControlModifier, code + 8, 0, 0);
    QApplication::sendEvent(to, &e);
    Settle();
}

// The Open settings shortcut and Find, with a running game.
void TestInGame(Window& w) {
    w.Show(Window::kGames);
    w.ShowPage(kPagePicture);
    Game game("Game.exe");
    w.Refresh();
    Settle();
    w.showMinimized();
    Settle();
    game.Tell('o');
    w.Refresh();
    Settle();
    Check(!w.isMinimized() && w.Edit().Selected() == "Game.exe" && Shows(&w, "Resolution"), "Open settings brings the window up on the game's settings");
    Key(&w, Qt::Key_F5, Qt::ControlModifier, KEY_F5);
    Check(!w.isMinimized(), "pressing it again waits for the key to come up");
    Release(&w, Qt::Key_F5, KEY_F5);
    Check(w.isMinimized(), "and then leaves the screen to the game");
    w.showNormal();
    Settle();

    for (int size : {70, 100, 150}) {
        w.SetTextSize(size);
        for (int width : {480, 640, 800}) {
            w.resize(width, 640);
            Settle();
            const QString where = QString("Find at %1%, %2 wide").arg(size).arg(width);
            CheckFit(&w, where);
            CheckColumns(&w, where);
        }
    }
    w.SetTextSize(100);
    w.resize(800, 680);
    Settle();

    Settings s = w.Edit().Look();
    s.aspect = 0;
    w.Edit().Change(s, false);
    w.activateWindow();
    Settle();
    Press(&w, "Find");
    Check(!Find<QPushButton>(&w, "Find")->isEnabled(), "Find waits for the game");
    QString text;
    game.Tell('f');
    OnDialog([&](QDialog* d) {
        for (const QLabel* l : d->findChildren<QLabel*>()) text += l->text() + "\n";
        Press(d, "mainUse 217 lines");
    });
    w.Refresh();
    Settle();
    Check(text.contains("This game draws 217 lines") && text.contains("about 360 lines") && text.contains("Shape changes to Auto"), "Find says what it found: " + text);
    Check(w.Edit().Look().sourceLines == 217 && w.Edit().Look().aspect == 3 && LoadSettings("Game.exe").sourceLines == 217, "Use saves the lines, and the Shape that finds the bars");
    w.activateWindow();
    Settle();
    Press(&w, "Find");
    game.Tell('0');
    OnDialog([&](QDialog* d) { Check(Shows(d, "Couldn't tell the resolution"), "Find says when it can't tell"); });
    w.Refresh();
    Settle();
    Check(w.Edit().Look().sourceLines == 217, "and changes nothing then");
    game.End();
    w.Refresh();
    Settle();
    bool find = false;
    for (auto* b : w.findChildren<QPushButton*>("Find")) find |= b->isVisible();
    Check(!find, "without the game there is no Find");
}

void TestFilter(Window& w) {
    w.Show(Window::kGames);
    Settle();
    Press(&w, "game");
    w.Show(Window::kFilter);
    w.ShowPage(kPageScreen);
    Settle();
    Press(&w, "model1");
    Check(w.Edit().Look().model == 1, "a click on a CRT model picks it");
    const int screen = w.Edit().screenHeight;
    w.Edit().screenHeight = 1440;
    Press(&w, "model3");
    const int fitted = w.Edit().Look().maskSize;
    w.Edit().screenHeight = 2160;
    Press(&w, "model3");
    Check(w.Edit().Look().model == 3 && w.Edit().Look().maskSize > fitted, "a click on the picked CRT model fits its mask to the screen");
    w.Edit().screenHeight = screen;
    Press(&w, "model1");
    Press(&w, "MaskGrille");
    if (auto* s = Find<QSlider>(&w, "Mask strength")) Click(s, 10.5 + (s->width() - 21) * s->value() / 100.0);
    Check(w.Edit().Look().model == 1, "a click on what is already picked changes nothing");
    Press(&w, "MaskSlot");
    Check(w.Edit().Look().mask == 2 && w.Edit().Look().model == kModelCustom, "changing the mask makes the look Custom");
    Press(&w, "MaskOff");
    bool shown = false;
    for (auto* s : w.findChildren<QSlider*>()) shown = shown || (s->isVisible() && s->objectName() == "Mask strength");
    Check(!shown, "Mask strength is hidden without a mask");
    Press(&w, "MaskGrille");
    if (auto* s = Find<QSlider>(&w, "Mask strength")) {
        s->setFocus();
        const float before = w.Edit().Look().maskStrength;
        Key(s, Qt::Key_Left);
        Check(w.Edit().Look().maskStrength < before, "the arrow keys move a slider");
        auto* again = Find<QSlider>(&w, "Mask strength");
        Check(again && again->hasFocus(), "a slider keeps the keyboard after a change");
        // The mouse: press at the far right.
        Click(again, again->width() - 2);
        Check(w.Edit().Look().maskStrength == 1.0f, "a click on a slider's line moves it there");
        Check(ReadIniValue("default", "mask_strength").rfind("1", 0) == 0, "and the change is saved");
    }
    // Resolution > Custom: a size outside the limits can't be used, a good one is saved.
    w.ShowPage(0);
    Settle();
    const auto custom = [&](const std::function<void(QDialog*)>& fn) {
        if (auto* list = Find<QComboBox>(&w, "Resolution")) {
            OnDialog(fn);
            list->setCurrentIndex(list->count() - 1);
            emit list->activated(list->count() - 1);
            Settle(200);
        }
    };
    custom([&](QDialog* d) {
        CheckFit(d, "Custom resolution");
        auto* dim = d->parentWidget()->window()->findChild<QWidget*>("dim");
        Check(dim && dim->isVisible() && dim->rect().contains(d->parentWidget()->window()->rect()), "the window behind a dialog is dimmed");
        w.ShowPage(1);
        w.ShowPage(0);
        Settle(200);
        Check(dim && w.children().last() == dim, "also after the window is drawn again");
        auto* height = Find<QLineEdit>(d, "Height");
        auto* width = Find<QLineEdit>(d, "Width");
        auto* use = Find<QAbstractButton>(d, "mainUse");
        if (!height || !width || !use) return;
        height->setText("900");
        Check(!use->isEnabled(), "900 lines can't be used");
        height->setText("448");
        width->setText("512");
        Check(use->isEnabled(), "448 lines of 512 can");
        use->click();
    });
    Check(w.Edit().Look().sourceLines == 448 && w.Edit().Look().sourceWidth == 512, "a custom resolution is used");
    Check(ReadIniValue("default", "source_width") == "512", "and saved");
    auto* list = Find<QComboBox>(&w, "Resolution");
    Check(list && list->currentText().startsWith("Custom") && list->currentText().contains("512"), "the list shows it as Custom");
    custom([](QDialog* d) { d->reject(); });
    Check(!w.findChild<QWidget*>("dim"), "and bright again when it closes");
    Check(w.Edit().Look().sourceLines == 448, "Cancel keeps it");
    if (auto* again = Find<QComboBox>(&w, "Resolution")) again->setCurrentIndex(2);
    Settle(200);
    Check(w.Edit().Look().sourceLines == 240 && w.Edit().Look().sourceWidth == 0, "picking a choice takes its size");
    w.ShowPage(1);
    Settle();
    Press(&w, "linkReset Screen");
    Settings standard;
    Check(w.Edit().Look().verticalGame == standard.verticalGame, "Reset Screen runs");
    w.ShowPage(kPagePicture);
    Settle();
    if (auto* c = Find<QComboBox>(&w, "Shape")) c->setCurrentIndex(4);
    Settle();
    Check(w.Edit().Look().aspect == 4, "Stretch to 4:3 can be picked");
    w.ShowPage(kPageSignal);
    Settle();
    bool composite = false;
    for (auto* c : w.findChildren<QComboBox*>("Real composite")) composite |= c->isVisible();
    if (auto* c = Find<QComboBox>(&w, "Cable")) {
        c->setCurrentIndex(3);
    }
    Settle();
    Check(!composite && Find<QComboBox>(&w, "Real composite"), "Real composite shows up with a composite cable only");
    OnDialog([](QDialog* d) { Press(d, "dangerReset"); });
    Press(&w, "Factory reset");
    Settle(100);
    Settings came = FactorySettings();
    came.maskSize = FitMask(came.maskSize, w.Edit().screenHeight);
    Check(SameLook(w.Edit().Look(), came), "Factory reset goes back to how Phosphor came, with the mask sized for this screen");
}

void TestOptions(Window& w) {
    w.Show(Window::kOptions);
    Settle();
    Press(&w, "Next mask");
    Check(false == Shows(&w, "Already used"), "no warning before a key is pressed");
    Key(&w, Qt::Key_F10, Qt::ControlModifier, KEY_F10);
    Check(Shows(&w, "Already used for Filter on/off."), "a shortcut that's taken is refused");
    Press(&w, "Next mask");
    Key(&w, Qt::Key_VolumeUp, Qt::ControlModifier, KEY_VOLUMEUP);
    Check(Shows(&w, "That key can't be a shortcut."), "a key that games can't check is refused");
    Press(&w, "Next mask");
    Key(&w, Qt::Key_Exclam, Qt::ControlModifier | Qt::ShiftModifier, KEY_1);   // Shift+1 types "!"
    Check(HotkeyName(w.Edit().Keys().mask) == "Ctrl+Shift+1", "Shift and a digit is taken: " + QString::fromStdString(HotkeyName(w.Edit().Keys().mask)));
    Press(&w, "Next mask");
    Key(&w, Qt::Key_M, Qt::ControlModifier | Qt::AltModifier, KEY_M);
    Check(HotkeyName(w.Edit().Keys().mask) == "Ctrl+Alt+M", "a new shortcut is taken: " + QString::fromStdString(HotkeyName(w.Edit().Keys().mask)));
    Press(&w, "Hold to compare");
    Key(&w, Qt::Key_F6, Qt::ControlModifier | Qt::AltModifier, KEY_F6);
    Check(HotkeyName(w.Edit().Keys().compare) == "Ctrl+Alt+F6", "the hold to compare shortcut can be changed");
    Press(&w, "Reload settings");
    Key(&w, Qt::Key_F6, Qt::ControlModifier | Qt::AltModifier, KEY_F6);
    Check(Shows(&w, "Already used for Hold to compare."), "the last shortcut in the list is there, and none can share keys");
    for (auto [key, code] : {std::pair{Qt::Key_Backspace, KEY_BACKSPACE}, std::pair{Qt::Key_Delete, KEY_DELETE}}) {
        Press(&w, "Next preset");
        Key(&w, key, Qt::NoModifier, code);
        Check(!w.Edit().Keys().presetNext && ReadIniValue("hotkeys", "preset_next") == "none" && Shows(&w, "In-game shortcuts"), "Backspace and Delete clear a shortcut");
        Press(&w, "Next preset");
        Key(&w, key, Qt::ControlModifier, code);
        Check(w.Edit().Keys().presetNext != 0, "with Ctrl they are keys like any other");
    }
    if (auto* s = Find<QSlider>(&w, "Text size")) s->setValue(3);
    Settle();
    Check(ReadIniValue("app", "text_size") == "125" && Shows(&w, "125%"), "the text size slider changes the text and is saved");
    w.SetTextSize(100);
    Press(&w, "ThemeLight");
    Check(ReadIniValue("app", "theme") == "1", "the theme is saved");
    w.SetTheme(0);
    Settle();
}

// Last of the window's tests: with a dialog closed, nothing has the keyboard on the offscreen screen.
void TestPresets(Window& w) {
    w.Show(Window::kGames);
    Settle();
    Check(Find<QAbstractButton>(&w, "Get presets") && !Shows(&w, "Hold to compare"), "Games offers presets while there are none, and leaves the shortcuts to CRT filter");
    Preset p = MakePreset(w.Edit().Look(), "Test look", "", "", PHOSPHOR_VERSION_STRING);
    p.look.scanStrength = 0.2f;
    w.Edit().Store(p);
    w.Render();
    Settle();
    OnDialog([](QDialog* d) {
        Check(Shows(d, "\"Use\" puts the preset on: ") && !Shows(d, "No new presets"), "without presets from the library, the list doesn't ask GitHub");
        Press(d, "mainUse");
    });
    Press(&w, "Browse presets (1)");
    Settle(100);
    Check(Shows(&w, "Hold to compare") && Shows(&w, "In a game"), "Use goes to the CRT filter tab, which has the shortcuts");
    Check(w.Edit().Look().scanStrength == 0.2f, "and puts the look on the selected game");
}

// GitHub's place is taken by a made-up library: version 2 of it, after version 1 was added earlier.
void TestNewPresets(Window& w) {
    Preset look = MakePreset(FactorySettings(), "Library look", "", "", PHOSPHOR_VERSION_STRING);
    look.look.scanStrength = 0.4f;
    Preset later = MakePreset(FactorySettings(), "Later look", "", "", PHOSPHOR_VERSION_STRING);
    later.minVersion = "99.0.0";
    const QByteArray a = QByteArray::fromStdString(WritePreset(look)), b = QByteArray::fromStdString(WritePreset(later));
    const auto sha = [](const QByteArray& x) { return QCryptographicHash::hash(x, QCryptographicHash::Sha256).toHex(); };
    const QByteArray index = "[library]\nformat=1\nversion=2\n[presets]\nlook.phosphor=" + sha(a) + "\nlater.phosphor=" + sha(b) + "\n";
    int asked = 0;
    QTcpServer server;
    Check(server.listen(QHostAddress::LocalHost), "the stand-in for GitHub starts");
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        QTcpSocket* s = server.nextPendingConnection();
        QObject::connect(s, &QTcpSocket::readyRead, s, [&, s] {
            const QByteArray path = s->readAll().split(' ').value(1);
            ++asked;
            const QByteArray body = path.endsWith("library.txt") ? index : path.endsWith("look.phosphor") ? a : b;
            s->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            s->disconnectFromHost();
        });
    });
    Github::testServer = QString("http://127.0.0.1:%1/").arg(server.serverPort());
    w.Edit().AddDownloaded({}, 1, "2026-12-01");
    const QString toggle = "Check at startup";
    const auto open = [&](bool news) {
        w.Show(Window::kGames);
        Settle();
        OnDialog([news](QDialog* d) {
            Settle(400);
            Check(Shows(d, "Get 1 new preset on the Games tab.") == news, news ? "the open list says there is a new preset" : "and doesn't with the daily check off");
            d->reject();
        });
        Press(&w, "Browse presets (1)");
        Settle(100);
    };
    w.Show(Window::kAbout);
    Settle();
    Press(&w, toggle);
    open(false);
    Check(asked == 0, "with the daily check off, opening the list doesn't ask GitHub");
    w.Show(Window::kAbout);
    Settle();
    Press(&w, toggle);
    open(true);
    Check(asked == 3 && Find<QAbstractButton>(&w, "mainGet 1 new preset"), "the button counts the preset this version can use");

    // The CRT filter tab still has a game selected; the Games tab has the default settings.
    w.Edit().Select("other.exe");
    int step = 0;
    std::function<void(QDialog*)> next = [&](QDialog* d) {
        if (step++ == 0) {
            OnDialog(next);
            Press(d, "mainAdd");
        } else Press(d, "mainUse");
    };
    OnDialog(next);
    Press(&w, "mainGet 1 new preset");
    Settle(600);
    Check(step == 2 && w.Edit().Selected().empty(), "after Add, the list opens for the game selected on the Games tab");
    Check(ReadLibraryState().version == 1, "a preset that needs a newer Phosphor is looked for again after an update");
    w.Show(Window::kGames);
    Settle();
    Check(Find<QAbstractButton>(&w, "Browse presets (2)"), "once added, the button is plain again");
    Github::testServer.clear();
}

void TestUninstall() {
    // Unpacked into a folder that has other things in lib and share
    const QString folder = QString::fromStdString(DataDir()) + "/../fake";
    const auto make = [&](const char* f, const char* text = "") {
        const QString path = folder + "/" + f;
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        Check(file.open(QIODevice::WriteOnly) && file.write(text) >= 0, "a test file is made");
    };
    for (const char* f : {"phosphor", "lib/libphosphor_layer64.so", "share/a/b.json", "Data/phosphor.ini", "lib/mine.so", "../outside.txt"}) make(f);
    Check(!Window::Uninstall(folder, false) && QFile::exists(folder + "/phosphor"), "without the list of its files nothing is deleted");
    make("window/files.txt", "phosphor\nlib/libphosphor_layer64.so\nshare/a/b.json\n../outside.txt\nwindow/files.txt\n");
    Check(Window::Uninstall(folder, true), "Uninstall works");
    Check(QDir(folder).entryList(QDir::NoDotAndDotDot | QDir::AllEntries) == QStringList({"Data", "lib"}), "it leaves the settings, and folders with other files");
    Check(QFile::exists(folder + "/lib/mine.so") && QFile::exists(folder + "/../outside.txt"), "and files that aren't Phosphor's");
}

void TestUpdates() {
    Check(ReadLatest("{\"version\":\"0.42.1\"}", "0.42.0").newer, "a newer version is seen");
    Check(!ReadLatest("{\"version\":\"0.42.0\"}", "0.42.0").newer, "the same version isn't newer");
    Check(!ReadLatest("{\"version\":\"0.9.9\"}", "0.42.0").newer, "an older one isn't either");
    for (const char* bad : {"", "[]", "{}", "{\"version\":\"<b>1.0\"}", "{\"version\":5}"}) Check(!ReadLatest(bad, "0.42.0").ok, QString("unreadable: ") + bad);
    Check(CheckDue(0, 1000) && !CheckDue(1000, 1000 + 86399) && CheckDue(1000, 1000 + 86400) && CheckDue(5000, 1000), "the start-up check is at most once a day");
}

int Pictures(const QString& folder) {
    QDir().mkpath(folder);
    Game game("Game.exe");
    Window w("/opt/Phosphor");
    w.resize(800, 680);
    w.show();
    w.Refresh();
    Settle(50);
    for (int theme : {0, 1}) {
        w.SetTheme(theme);
        EveryPage(w, [&](const QString& page) { w.grab().save(folder + "/" + page + (theme ? "-light" : "") + ".png"); });
    }
    w.SetTheme(0);
    w.SetTextSize(150);
    EveryPage(w, [&](const QString& page) { w.grab().save(folder + "/" + page + "-150.png"); });
    w.SetTextSize(100);
    w.resize(480, 640);
    Settle();
    EveryPage(w, [&](const QString& page) { w.grab().save(folder + "/" + page + "-narrow.png"); });
    w.resize(800, 680);
    const auto dialog = [&](const char* name, Window::Tab tab, const char* button) {
        w.Show(tab);
        Settle();
        OnDialog([&](QDialog* d) { d->grab().save(folder + "/dialog-" + name + ".png"); });
        Press(&w, button);
        Settle(80);
    };
    dialog("add", Window::kGames, "Add a game");
    dialog("uninstall", Window::kOptions, "dangerUninstall");
    game.End();
    return 0;
}

int Network() {
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    Github github;
    int waiting = 2;
    github.CheckUpdate(true, [&](const Github::Update& u) {
        std::printf("update: %s\n", qPrintable(u.text));
        Check(u.ok || u.text.contains("is published yet"), "the update check gets an answer");
        --waiting;
    });
    github.CheckLibrary([&](const Github::Library& l) {
        std::printf("library: %zu presets %s\n", l.files.size(), qPrintable(l.text));
        Check(l.ok && l.files.size() > 10, "the preset library arrives and matches its checksums");
        --waiting;
    });
    for (int i = 0; i < 600 && waiting; ++i) Settle(100);
    Check(!waiting, "GitHub answers within a minute");
    return g_failed ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setStyle("Fusion");
    if (argc == 3) qputenv("PHOSPHOR_CONFIG", QDir::tempPath().toUtf8() + "/Phosphor/Data/phosphor.ini");   // a short path in the pictures
    QFile ini(QString::fromStdString(SettingsPath()));   // the launcher makes it
    if (!QDir().mkpath(QFileInfo(ini).path()) || !ini.open(QIODevice::WriteOnly) || ini.write(DefaultSettingsText()) < 0) return 2;
    ini.close();
    if (argc == 2 && !std::strcmp(argv[1], "--network")) return Network();
    if (argc == 3 && !std::strcmp(argv[1], "--pictures")) return Pictures(argv[2]);
    TestUpdates();
    TestUninstall();
    {
        Window w("/opt/Phosphor");
        w.show();
        Settle();
        CheckFit(&w, "first start");
        TestFirstStart(w);
        TestGames(w);
        TestFilter(w);
        TestOptions(w);
        TestPresets(w);
        TestNewPresets(w);
        TestInGame(w);
        Game game("Game.exe");
        w.Refresh();
        Settle();
        TestFit(w);
        game.End();
    }
    std::printf("%d of %d checks failed\n", g_failed, g_checks);
    return g_failed ? 1 : 0;
}
