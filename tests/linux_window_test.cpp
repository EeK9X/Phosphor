// The Linux settings window, driven the way a person does, on Qt's offscreen screen (tests/linux_window_test.sh).
//   linux_window_test                 the checks
//   linux_window_test --network       asks the real GitHub for the newest version
//   linux_window_test --pictures DIR  the tabs and dialogs with made-up games, for the README and for looking at
// Every page is also checked at each text size and window width for text that is cut off or outside the window.

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QNetworkProxyFactory>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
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
        const QString text = label ? label->text() : button && !button->text().isEmpty() ? button->text() : c->accessibleName();
        const QRect r(c->mapTo(w, QPoint(0, 0)), c->size());
        const QString what = where + ": \"" + text.left(40) + "\"";
        if (r.left() < 0 || r.right() >= w->width()) Check(false, what + " is outside the window");
        if ((button || qobject_cast<QComboBox*>(c)) && (text.contains("...") || text.contains(QChar(0x2026)))) Check(false, what + " ends in an ellipsis");
        if (label && (text == "On" || text == "Off")) Check(false, what + " says what its switch shows");
        for (QWidget* p = c->parentWidget(); p && p != w; p = p->parentWidget())
            if (p->objectName() == "view" || p->objectName() == "listView") {   // their parent is the part of them in view
                const QRect in(c->mapTo(p->parentWidget(), QPoint(0, 0)), c->size());
                if (in.left() < 0 || in.right() >= p->parentWidget()->width()) Check(false, what + " is outside the page");
            }
        auto* name = dynamic_cast<ElidedLabel*>(c);
        auto* row = dynamic_cast<ModelRow*>(c);
        if (name || row) {   // these may be cut; the tooltip then has the whole text
            if ((name ? name->Cut() : row->Cut()) && c->toolTip().isEmpty()) Check(false, what + " is cut off without a tooltip");
            if (c->sizeHint().height() > c->height() + 1) Check(false, what + " is cut off below");
        } else if (label && label->wordWrap()) {
            if (label->heightForWidth(label->width()) > label->height() + 1) Check(false, what + " is cut off below");
            int widest = 0;
            const QMargins m = label->contentsMargins();
            for (const QString& word : label->text().split(QRegularExpression("[\\s\\x{200B}]")))
                widest = std::max(widest, label->fontMetrics().horizontalAdvance(word));
            if (widest + m.left() + m.right() > label->width() + 1 && !label->text().contains("/phosphor")) Check(false, what + " has a word wider than its place");
        } else if (label && !label->text().isEmpty()) {
            if (label->sizeHint().width() > label->width() + 1 || label->sizeHint().height() > label->height() + 1) Check(false, what + " is cut off");
        } else if (button && !button->text().isEmpty()) {
            if (button->sizeHint().width() > button->width() + 1 || button->sizeHint().height() > button->height() + 1) Check(false, what + " is cut off");
        }
    }
    ++g_checks;
}

// Tooltips are short sentences.
void CheckTips(QWidget* w, const QString& where) {
    for (QWidget* c : w->findChildren<QWidget*>()) {
        QString tip = c->toolTip();
        if (!c->isVisible() || tip.isEmpty() || tip.startsWith("https://")) continue;
        tip.remove("<p>").remove("</p>");
        if (tip.split(' ').size() > 20) Check(false, where + ": a tooltip has more than 20 words: " + tip);
        if (!tip.endsWith('.')) Check(false, where + ": a tooltip doesn't end with a period: " + tip);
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
        if (b->isVisible() && (role == "" || role == "main" || role == "danger" || role == "delete")) rows[{b->parentWidget(), b->y()}].push_back(b);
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
    std::map<QWidget*, int> edges;   // in a list of names and switches, the switches end in one line too
    for (auto* name : w->findChildren<QLabel*>("switchName")) {
        if (!name->isVisible()) continue;
        QWidget* row = name->parentWidget();
        auto* control = row->layout()->itemAt(2)->widget();
        const int right = row->mapTo(row->parentWidget(), QPoint(control->geometry().right(), 0)).x();
        if (edges.try_emplace(row->parentWidget(), right).first->second != right || control->geometry().right() != row->width() - 1)
            Check(false, where + ": the switch of \"" + name->text() + "\" isn't at its card's right edge");
    }
    for (const auto& [card, c] : cards)
        if (c.second < Px(8) || (c.second > Px(40) && !card->property("names").isValid())) Check(false, where + QString(": controls start %1 after the names").arg(c.second));
    ++g_checks;
}

void EveryPage(Window& w, const std::function<void(const QString&)>& fn) {
    const char* tabs[] = {"games", "filter", "shortcuts", "options"};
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
                    CheckTips(&w, where);
                });
            }
        }
    }
    w.SetTextSize(100);
    w.SetTheme(0);
    Settle();
    // At the size it opens with, nothing but the lists scrolls: all settings of a page are in view.
    EveryPage(w, [&](const QString& page) {
        const int over = w.findChild<QScrollArea*>("pages")->verticalScrollBar()->maximum();
        Check(!over, page + QString(" fits the window, %1 px too high").arg(over));
    });
}

void TestFirstStart(Window& w) {
    Check(w.Edit().Look().maskStrength == 0.45f, "decimals are read the same in every language");
    Check(Shows(&w, "Add your first game"), "the first start explains how to add a game");
    Check(Shows(&w, "/opt/Phosphor/phosphor\" %command%"), "the line for Steam names Phosphor's folder");
    Press(&w, "mainCopy the line");
    Check(QGuiApplication::clipboard()->text() == "\"/opt/Phosphor/phosphor\" %command%", "Copy the line copies it");
    Press(&w, "AddOther games");
    Check(Shows(&w, "pick its Vulkan renderer") && !Shows(&w, "In Steam, right-click"), "the steps for other games replace those for Steam");
    Press(&w, "AddSteam");
}

// Every row of the game list, from the top.
QStringList Rows(QWidget* w) {
    std::map<int, QString> rows;
    for (auto* b : w->findChildren<QAbstractButton*>())
        if (b->isVisible() && b->objectName().startsWith("game") && b->parentWidget()->objectName() == "listView") rows[b->y()] = b->objectName().mid(4);
    QStringList names;
    for (const auto& [y, name] : rows) names << name;
    return names;
}

// A choice in the menu that the button opens.
void Pick(QWidget* in, const QString& button, const QString& choice) {
    Press(in, button);
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    Check(menu != nullptr, button + " opens a menu");
    if (!menu) return;
    for (QAction* a : menu->actions())
        if (a->text() == choice && a->isEnabled()) a->trigger();
    menu->close();
    Settle(150);
}

void TestGames(Window& w) {
    Game game("Game.exe");
    w.Refresh();
    Settle();
    auto* status = Find<QLabel>(&w, "status");
    Check(status && status->text() == "Running \u00b7 Vulkan" && status->toolTip().contains("0.18 ms"), "a started game shows up, with its cost in the tooltip");
    Press(&w, "FilterGame.exe");
    Check(!w.Edit().FilterOn("Game.exe") && !Find<QAbstractButton>(&w, "FilterGame.exe")->isChecked(), "the Filter switch turns it off for this game");
    Press(&w, "FilterGame.exe");
    Check(w.Edit().FilterOn("Game.exe"), "and on again");
    Check(Rows(&w).isEmpty() && Shows(&w, "Other games (0)"), "the running game is above the list, not in it too");
    Press(&w, "CRT settings");
    Check(w.Edit().Selected() == "Game.exe", "CRT settings opens the game's own look");
    w.Show(Window::kGames);
    Settle();
    Check(!Find<QAbstractButton>(&w, "Remove")->isEnabled(), "a running game can't be removed: it would come right back");
    game.End();
    Game cheat("Online.exe", "EasyAntiCheat");
    w.Refresh();
    Settle();
    status = Find<QLabel>(&w, "status");
    Check(status && status->text().contains("this game has anti-cheat") && status->toolTip().contains("EasyAntiCheat"), "a game with anti-cheat says why it has no filter");
    bool filter = false;
    for (auto* s : w.findChildren<QCheckBox*>()) filter |= s->isVisible() && s->objectName() == "FilterOnline.exe";
    Check(!filter, "and has no switch for it");
    cheat.End();
    w.Refresh();
    Settle();
    Check(Shows(&w, "No game running") && Rows(&w).contains("Game.exe"), "an ended game stays in the list without running");

    Game undrawn("Undrawn.exe");
    w.Refresh();
    Settle();
    Check(Shows(&w, "Starting the filter") && !Shows(&w, "Running"), "a game that shows no filter yet isn't called filtered");
    Settle(5500);
    w.Refresh();
    Settle();
    Check(Shows(&w, "The filter hasn't shown yet") && Find<QAbstractButton>(&w, "Save report"), "after five seconds the card says so and offers a report");
    undrawn.End();
    w.Refresh();
    Settle();
    if (FILE* log = std::fopen((DataDir() + "/phosphor.log").c_str(), "a")) {
        std::fputs("made up: /media/somebody/Private/x.dll\n", log);
        std::fclose(log);
    }
    w.Show(Window::kOptions);
    Settle();
    Press(&w, "Save report");
    QFile report(QString::fromStdString(DataDir() + "/" + kReportFile));
    const QString text = report.open(QIODevice::ReadOnly) ? QString::fromUtf8(report.readAll()) : QString();
    Check(text.contains("(Undrawn.exe), closed\n  Games tab: The filter hasn't shown"), "Save report has a closed game and what the card said");
    Check(text.contains("made up: x.dll") && !text.contains("Private"), "and the log, without folder names");
}

// Sorting, showing and removing.
void TestList() {
    linux_store::SaveGames({{"beta.exe", "Beta", true, 100, 900}, {"alpha.exe", "Alpha", true, 300, 200}, {"gamma", "Gamma", false, 200, 0}});
    Window list("/opt/Phosphor");   // reads the list
    list.show();
    Settle();
    Check(Rows(&list) == QStringList({"beta.exe", "alpha.exe", "gamma"}), "the last played game is first: " + Rows(&list).join(", "));
    Pick(&list, "Sort", "A to Z");
    Check(Rows(&list) == QStringList({"alpha.exe", "beta.exe", "gamma"}), "A to Z: " + Rows(&list).join(", "));
    Pick(&list, "Sort", "Date added");
    Check(Rows(&list) == QStringList({"alpha.exe", "gamma", "beta.exe"}), "the last added first: " + Rows(&list).join(", "));
    Press(&list, "Filterbeta.exe");
    Check(!LoadSettings("beta.exe").enabledAtStart && Rows(&list).size() == 3, "a game's switch works from the list");
    Pick(&list, "Sort", "Off");
    Check(Rows(&list) == QStringList({"beta.exe"}), "only the games with the filter off");
    Check(ReadIniValue("app", "games_sort") == "2" && ReadIniValue("app", "games_show") == "2", "both choices are saved");
    Press(&list, "Filterbeta.exe");
    Check(Rows(&list).isEmpty() && Shows(&list, "No games match"), "a list without matches says so");
    Pick(&list, "Sort", "All games");
    Pick(&list, "Sort", "Last played");

    Press(&list, "gamealpha.exe");
    Check(list.Edit().Selected() == "alpha.exe", "a click selects a game");
    list.Edit().UseProfile(1);
    list.Edit().SaveProfile(1);
    list.Render();
    Settle();
    QString text;
    OnDialog([&](QDialog* d) {
        for (const QLabel* l : d->findChildren<QLabel*>()) text += l->text() + "\n";
        CheckFit(d, "Remove");
        Check(Find<QPushButton>(d, "Cancel")->isDefault(), "Enter doesn't remove a game");
        Press(d, "deleteRemove");
    });
    Press(&list, "Remove");
    Settle(100);
    Check(text.contains("Remove Alpha?") && text.contains("its saved profile") && text.contains("Launch Options"), "Remove says what goes: " + text);
    Check(Rows(&list) == QStringList({"beta.exe", "gamma"}) && !linux_store::HasProfile("alpha.exe"), "Remove takes the game and its profile away");
    Press(&list, "game");
    Check(!Find<QAbstractButton>(&list, "Remove")->isEnabled(), "the default settings can't be removed");

    // A long list scrolls by itself and stays where it is after a click.
    std::vector<linux_store::ListedGame> many;
    for (int i = 0; i < 40; ++i) many.push_back({"g" + std::to_string(i), "Game " + std::to_string(i), false, 100 + i, 0});
    linux_store::SaveGames(many);
    Window all("/opt/Phosphor");
    all.show();
    Settle();
    Check(!all.findChild<QScrollArea*>("pages")->verticalScrollBar()->maximum(), "with 40 games the page still fits");
    auto* bar = all.findChild<QScrollArea*>("list")->verticalScrollBar();
    Check(bar->maximum() > Px(800), "and the list scrolls");
    bar->setValue(bar->maximum());
    const int at = bar->value();
    Press(&all, "gameg0");
    bar = all.findChild<QScrollArea*>("list")->verticalScrollBar();
    Check(bar->value() == at && all.Edit().Selected() == "g0", QString("the list stays where it was: %1, %2").arg(at).arg(bar->value()));
}

// Profiles of a game: use, add, save, undo, Autosave, and changes that wait while the window is closed.
void TestProfiles(Window& w) {
    const auto status = [&](Window& in, const char* text) {
        const bool there = Shows(&in, text);
        if (!there) std::printf("no \"%s\"\n", text);
        return there;
    };
    const auto strength = [&](Window& in, float v) {
        Settings s = in.Edit().Look();
        s.scanStrength = v;
        in.Edit().Change(s, false);
        in.Render();
        Settle();
    };
    w.Edit().Select("Game.exe");
    w.Show(Window::kFilter);
    Settle();
    const QString id = "profileGame.exe";
    Check(Find<QAbstractButton>(&w, id + "Default")->isChecked() && Find<QAbstractButton>(&w, id + "Add"), "a game starts on Default, with Add beside it");
    Check(!Find<QAbstractButton>(&w, "Undo changes")->isEnabled() && !Shows(&w, "Not saved yet") && Find<QAbstractButton>(&w, "Save")->text() == "Save profile 1",
          "without changes there is nothing to undo, and Default can become profile 1");
    strength(w, 0.31f);
    Check(status(w, "Not saved yet") && Find<QAbstractButton>(&w, "Save")->text() == "Save profile 1", "a change waits for Save profile 1");
    {
        Window again("/opt/Phosphor");   // as after closing Phosphor
        again.Edit().Select("Game.exe");
        again.Show(Window::kFilter);
        again.show();
        Settle();
        Check(again.Edit().Look().scanStrength == 0.31f && status(again, "Not saved yet"), "unsaved changes are still there after closing Phosphor");
    }
    Press(&w, "Undo changes");
    Check(w.Edit().Look().scanStrength != 0.31f && !Shows(&w, "Not saved yet"), "Undo changes goes back to what was saved");
    strength(w, 0.31f);
    Press(&w, "Save");
    Check(status(w, "Saved") && w.Edit().Book().active == 1 && LoadSettings("Game.exe").scanStrength == 0.31f, "Save profile 1 saves it");
    Check(!Find<QAbstractButton>(&w, "Save")->isEnabled(), "and then there is nothing to save");
    Press(&w, id + "Add");
    Check(w.Edit().Book().active == 2 && w.Edit().Look().scanStrength == 0.31f, "Add starts profile 2 from the look in use");
    strength(w, 0.62f);
    Press(&w, "Save");
    Press(&w, id + "1");
    Check(w.Edit().Look().scanStrength == 0.31f, "a click on 1 uses profile 1");
    strength(w, 0.4f);
    Press(&w, id + "2");
    auto* one = Find<QAbstractButton>(&w, id + "1");
    Check(w.Edit().Look().scanStrength == 0.62f && one && one->accessibleName().contains("not saved yet"), "and its changes wait, marked, while 2 is in use");
    Press(&w, id + "1");
    Check(w.Edit().Look().scanStrength == 0.4f && status(w, "Not saved yet"), "they come back with it");
    Press(&w, "Undo changes");
    w.Show(Window::kGames);
    Settle();
    Press(&w, id + "2");
    Check(w.Edit().Book().active == 2, "the game's row switches profiles too");

    // Three profiles saved and a changed Default: which one goes?
    w.Edit().UseProfile(3);
    w.Edit().SaveProfile(3);
    w.Edit().UseProfile(0);
    w.Show(Window::kFilter);
    Settle();
    strength(w, 0.77f);
    OnDialog([](QDialog* d) {
        Check(Shows(d, "All three are in use."), "with three profiles saved, Save asks which to replace");
        CheckFit(d, "Replace which profile?");
        Press(d, "Profile 2");
    });
    Press(&w, "Save");
    Settle(100);
    Check(w.Edit().Book().active == 2 && w.Edit().Book().saved[2].scanStrength == 0.77f && w.Edit().Book().saved[1].scanStrength == 0.31f, "and replaces only that one");

    w.Show(Window::kOptions);
    Settle();
    Check(!Find<QCheckBox>(&w, "Autosave")->isChecked(), "Autosave is off at first");
    Press(&w, "Autosave");
    Check(w.Edit().Autosave(), "the switch turns it on");
    w.Show(Window::kFilter);
    Settle();
    strength(w, 0.15f);
    Check(!w.Edit().Book().Changed() && w.Edit().Book().saved[2].scanStrength == 0.15f, "with Autosave a change to a saved profile saves itself");
    bool save = false;
    for (auto* b : w.findChildren<QPushButton*>("Save")) save |= b->isVisible();
    Check(!save && Find<QAbstractButton>(&w, "Undo changes")->isEnabled(), "there is no Save then, and Undo still works");
    Press(&w, "Undo changes");
    Check(w.Edit().Look().scanStrength == 0.77f, "back to before the changes");
    w.Edit().SetAutosave(false);
    w.Edit().Remove("Game.exe");
    w.Edit().Select("");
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
    Settle(20);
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
    w.ResetSize();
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
    Check(w.Edit().Look().mask == 2 && w.Edit().Look().model == kModelCustom, "changing the mask makes the look Manual");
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
        Check(ReadIniValue("default", "mask_strength").rfind("1", 0) == 0, "and the change is kept in the file");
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
    Check(list && list->currentText() == "Custom" && dynamic_cast<Dropdown*>(list)->shown.contains("512"), "the list shows it as Custom");
    custom([](QDialog* d) { d->reject(); });
    Check(!w.findChild<QWidget*>("dim"), "and bright again when it closes");
    Check(w.Edit().Look().sourceLines == 448, "Cancel keeps it");
    if (auto* again = Find<QComboBox>(&w, "Resolution")) again->setCurrentIndex(2);
    Settle(200);
    Check(w.Edit().Look().sourceLines == 240 && w.Edit().Look().sourceWidth == 0, "picking a choice takes its size");
    w.ShowPage(1);
    Settle();
    Press(&w, "Reset Screen");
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
    OnDialog([](QDialog* d) { Press(d, "deleteReset"); });
    Press(&w, "Reset to defaults");
    Settle(100);
    Settings came = FactorySettings();
    came.maskSize = FitMask(came.maskSize, w.Edit().screenHeight);
    Check(SameLook(w.Edit().Look(), came), "Reset to defaults goes back to how Phosphor came, with the mask sized for this screen");
}

void TestShortcuts(Window& w) {
    w.Show(Window::kShortcuts);
    Settle();
    Check(!Find<QAbstractButton>(&w, "Reset shortcuts")->isEnabled(), "there is nothing to reset at first");
    Press(&w, "Next mask");
    Check(Shows(&w, "Backspace clears, Esc cancels") && Find<QPushButton>(&w, "Next mask")->text() == "Press keys", "a click waits for new keys");
    Check(false == Shows(&w, "Already used"), "no warning before a key is pressed");
    Key(&w, Qt::Key_F10, Qt::ControlModifier, KEY_F10);
    Check(Shows(&w, "Already used for Filter on/off"), "a shortcut that's taken is refused");
    Press(&w, "Next mask");
    Key(&w, Qt::Key_VolumeUp, Qt::ControlModifier, KEY_VOLUMEUP);
    Check(Shows(&w, "That key can't be a shortcut"), "a key that games can't check is refused");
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
    Check(Shows(&w, "Already used for Hold to compare"), "the last shortcut in the list is there, and none can share keys");
    for (auto [key, code] : {std::pair{Qt::Key_Backspace, KEY_BACKSPACE}, std::pair{Qt::Key_Delete, KEY_DELETE}}) {
        Press(&w, "Next preset");
        Key(&w, key, Qt::NoModifier, code);
        Check(!w.Edit().Keys().presetNext && ReadIniValue("hotkeys", "preset_next") == "none" && Find<QPushButton>(&w, "Next preset")->text() == "Not set", "Backspace and Delete clear a shortcut");
        Press(&w, "Next preset");
        Key(&w, key, Qt::ControlModifier, code);
        Check(w.Edit().Keys().presetNext != 0, "with Ctrl they are keys like any other");
    }
    Press(&w, "Reset shortcuts");
    Check(HotkeyValues(w.Edit().Keys()) == HotkeyValues(Hotkeys{}) && ReadIniValue("hotkeys", "preset_next") != "none", "Reset shortcuts brings back the ones Phosphor came with");
}

void TestOptions(Window& w) {
    w.Show(Window::kOptions);
    Settle();
    if (auto* s = Find<QSlider>(&w, "Text size")) s->setValue(3);
    Settle();
    Check(ReadIniValue("app", "text_size") == "125" && Shows(&w, "125%"), "the text size slider changes the text and is saved");
    w.SetTextSize(100);
    Press(&w, "ThemeLight");
    Check(ReadIniValue("app", "theme") == "1", "the theme is saved");
    w.SetTheme(0);
    Settle();
    w.resize(900, 500);
    Press(&w, "Reset size");
    Check(w.width() == Px(720), "Reset size goes back to the size it opens with");
    Press(&w, "OLED pixel shift");
    Check(!w.Edit().OledCare(), "the OLED switch turns off");
    Press(&w, "OLED pixel shift");
    OnDialog([](QDialog* d) { Check(Shows(d, "Qt 6.12.1") && Find<QAbstractButton>(d, "linkThird-party licenses"), "Credits names Qt and its license"); });
    Press(&w, "Credits");
    Settle(100);
}

// Last of the window's tests: with a dialog closed, nothing has the keyboard on the offscreen screen.
void TestPresets(Window& w) {
    w.Edit().Select("");
    w.Show(Window::kFilter);
    Settle();
    Press(&w, "ShowPresets");
    const auto groups = w.Edit().Groups();
    size_t count = 0;
    for (const PresetGroup& g : groups) count += g.items.size();
    Check(count > 30 && count == w.Edit().Presets().size(), "the presets that come with Phosphor are there without a download");
    const PresetGroup& last = groups.back();
    Press(&w, "group" + QString::fromStdString(last.name));
    const PresetEntry entry = w.Edit().Presets()[last.items[0]];
    Press(&w, "preset" + QString::fromStdString(entry.path));
    Check(w.Edit().ActivePreset() == last.items[0], "a click in the list puts a preset on");
    auto* row = Find<QAbstractButton>(&w, "preset" + QString::fromStdString(entry.path));
    Check(row && row->isChecked(), "and the list stays open with it picked");
    w.Show(Window::kGames);
    Settle();
    w.Show(Window::kFilter);
    Settle();
    row = Find<QAbstractButton>(&w, "preset" + QString::fromStdString(entry.path));
    Check(row && !row->visibleRegion().isEmpty() && row->visibleRegion().boundingRect().height() == row->height(), "coming back shows the preset in use in its list");
    Press(&w, "ShowCRT models");
    Press(&w, "model1");

    // "Browse all": add the look in use under a name, find it, rename it, delete it.
    const auto names = [](QDialog* d) {
        QStringList all;
        auto* list = Find<QListWidget>(d, "Presets");
        for (int i = 0; list && i < list->count(); ++i) all << list->item(i)->text();
        return all;
    };
    const auto browse = [&](const std::function<void(QDialog*)>& fn) {
        w.Show(Window::kFilter);
        Settle();
        Press(&w, "ShowPresets");
        OnDialog(fn);
        Press(&w, "Browse all");
        Settle(100);
    };
    Settings s = w.Edit().Look();
    s.scanStrength = 0.2f;
    w.Edit().Change(s, false);
    browse([&](QDialog* d) {
        CheckFit(d, "Browse presets");
        CheckTips(d, "Browse presets");
        Check(names(d).size() == (int)count, "Browse presets lists them all");
        OnDialog([](QDialog* add) {
            CheckFit(add, "Add current look");
            auto* name = Find<QLineEdit>(add, "Name");
            auto* ok = Find<QAbstractButton>(add, "mainAdd");
            if (!name || !ok) return;
            name->setText(" ");
            Check(!ok->isEnabled(), "a preset needs a name");
            name->setText("Test look");
            ok->click();
        });
        Press(d, "Add current look");
        Settle(100);
        auto* list = Find<QListWidget>(d, "Presets");
        Check(list && list->currentItem() && list->currentItem()->text() == "Test look" && Shows(d, "In use \u00b7 Custom"), "Add current look keeps the look as a preset and picks it");
        Check(!Find<QAbstractButton>(d, "mainUse")->isEnabled(), "the preset in use can't be used again");
        Press(d, "Copy as text");
        Check(QGuiApplication::clipboard()->text().contains("Test look"), "Copy as text copies it");
        OnDialog([](QDialog* rename) {
            CheckFit(rename, "Rename preset");
            if (auto* name = Find<QLineEdit>(rename, "Name")) name->setText("Renamed look");
            Press(rename, "mainRename");
        });
        Press(d, "Rename");
        Settle(100);
        Check(names(d).contains("Renamed look") && !names(d).contains("Test look"), "Rename changes its name");
        if (auto* search = Find<QLineEdit>(d, "Search presets")) search->setText("renamed");
        Settle();
        Check(names(d) == QStringList({"Renamed look"}), "the search finds it: " + names(d).join(", "));
        if (auto* search = Find<QLineEdit>(d, "Search presets")) search->setText("nothing like it");
        Settle();
        Check(names(d).isEmpty() && Shows(d, "No presets match") && !Find<QAbstractButton>(d, "mainUse")->isEnabled(), "and says when there is none");
        Find<QLineEdit>(d, "Search presets")->clear();
        Settle();
        // The text copied before, as if a friend had sent it
        OnDialog([](QDialog* add) {
            CheckFit(add, "Add a preset");
            Check(Shows(add, "Add Test look?"), "Paste text asks before it adds");
            Press(add, "Add");
        });
        Press(d, "Paste text");
        Settle(100);
        Check(names(d).contains("Test look"), "the pasted preset is there");
        OnDialog([](QDialog* ask) {
            Check(Find<QPushButton>(ask, "Cancel")->isDefault(), "Enter doesn't delete a preset");
            Press(ask, "deleteDelete preset");
        });
        Press(d, "deleteDelete preset");
        Settle(100);
        Check(!names(d).contains("Test look") && names(d).contains("Renamed look"), "Delete preset deletes only that one");
        QGuiApplication::clipboard()->setText("not a preset");
        OnDialog([](QDialog* no) { Check(Shows(no, "The clipboard doesn't have a Phosphor preset"), "other text is refused"); });
        Press(d, "Paste text");
        Settle(100);
    });
    w.Edit().PickModel(2);
    browse([&](QDialog* d) {
        auto* list = Find<QListWidget>(d, "Presets");
        for (int i = 0; list && i < list->count(); ++i)
            if (list->item(i)->text() == "Renamed look") list->setCurrentRow(i);
        Settle();
        Press(d, "mainUse");
    });
    Check(w.Edit().Look().scanStrength == 0.2f, "Use puts a preset on the selected game");
}

// A made-up GitHub answers the update check.
void TestUpdateButton(Window& w) {
    QByteArray answer;
    QTcpServer server;
    Check(server.listen(QHostAddress::LocalHost), "the stand-in for GitHub starts");
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        QTcpSocket* s = server.nextPendingConnection();
        QObject::connect(s, &QTcpSocket::readyRead, s, [&, s] {
            s->readAll();
            s->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + QByteArray::number(answer.size()) + "\r\n\r\n" + answer);
            s->disconnectFromHost();
        });
    });
    const QString before = Github::testServer;
    Github::testServer = QString("http://127.0.0.1:%1/").arg(server.serverPort());
    w.Show(Window::kGames);
    Settle();
    const auto button = [&] { return Find<QPushButton>(&w, "Update")->text(); };
    Check(button() == "Check for updates", "the Games tab has the update button");
    answer = "{\"version\":\"0.1.0\"}";
    Press(&w, "Update");
    Settle(300);
    Check(button() == "Up to date", "it says when there is nothing newer: " + button());
    answer = "{\"version\":\"99.0.0\"}";
    Press(&w, "Update");
    Settle(300);
    Check(button() == "Update to 99.0.0" && Find<QPushButton>(&w, "Update")->property("role") == "main", "a newer version turns it blue: " + button());
    w.Show(Window::kShortcuts);
    Settle();
    Check(Find<QPushButton>(&w, "Games")->accessibleName().contains("a newer version is out"), "and marks the Games tab");
    answer = "broken";
    w.Show(Window::kOptions);
    Settle();
    QString text;
    OnDialog([&](QDialog* d) { Check(Shows(d, "Couldn't check for updates"), "a failed check says so"); });
    QTimer::singleShot(0, &w, [&] { Press(&w, "ChannelExperimental"); });
    Settle(500);
    Check(ReadIniValue("app", "update_channel") == "experimental", "the channel is saved");
    Github::testServer = before;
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
    const long long now = QDateTime::currentSecsSinceEpoch();
    linux_store::SaveGames({{"castle.exe", "Castle of Midnight", true, now - 900, now - 900}, {"racer.exe", "Turbo Racer 2", true, now - 800, now - 800},
                            {"puzzle", "Puzzle Garden", false, now - 700, now - 700}, {"retroarch", "RetroArch", false, now - 600, now - 600}});
    {
        Editor e;
        for (const auto& [exe, models] : {std::pair<const char*, std::vector<int>>{"racer.exe", {2, 5}}, {"castle.exe", {3}}, {"Game.exe", {1, 4}}})
            for (int n = 0; n < (int)models.size(); ++n) {
                e.Select(exe);
                e.UseProfile(n + 1);
                e.PickModel(models[n]);
                e.SaveProfile(n + 1);
            }
    }
    Game game("Game.exe");
    Window w("/opt/Phosphor");
    w.show();
    w.Refresh();
    Settle(50);
    for (int theme : {0, 1}) {
        w.SetTheme(theme);
        EveryPage(w, [&](const QString& page) { w.grab().save(folder + "/" + page + (theme ? "-light" : "") + ".png"); });
    }
    w.SetTheme(0);
    const auto dialog = [&](const QString& name, Window::Tab tab, const char* button) {
        w.Show(tab);
        Settle();
        if (tab == Window::kFilter) Press(&w, "ShowPresets");
        OnDialog([&](QDialog* d) { d->grab().save(folder + "/dialog-" + name + ".png"); });
        Press(&w, button);
        Settle(80);
    };
    for (int size : {100, 150}) {
        w.SetTextSize(size);
        const QString end = size == 100 ? "" : "-150";
        if (size != 100) EveryPage(w, [&](const QString& page) { w.grab().save(folder + "/" + page + end + ".png"); });
        dialog("add" + end, Window::kGames, "Add a game");
        dialog("browse" + end, Window::kFilter, "Browse all");
        w.grab().save(folder + "/filter-presets" + end + ".png");
        dialog("credits" + end, Window::kOptions, "Credits");
        dialog("uninstall" + end, Window::kOptions, "dangerUninstall");
    }
    w.SetTextSize(100);
    w.resize(480, 640);
    Settle();
    EveryPage(w, [&](const QString& page) { w.grab().save(folder + "/" + page + "-narrow.png"); });
    game.End();
    return 0;
}

int Network() {
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    Github github;
    bool waiting = true;
    github.CheckUpdate(true, [&](const Github::Update& u) {
        std::printf("update: %s\n", qPrintable(u.text));
        Check(u.ok || u.text.contains("is published yet"), "the update check gets an answer");
        waiting = false;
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
    Github::testServer = "http://127.0.0.1:1/";   // no test asks GitHub itself, or its answer could come during another test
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
        TestProfiles(w);
        TestShortcuts(w);
        TestOptions(w);
        TestPresets(w);
        TestUpdateButton(w);
        TestInGame(w);
        TestList();
        Game game("Game.exe");
        w.Refresh();
        Settle();
        TestFit(w);
        game.End();
    }
    std::printf("%d of %d checks failed\n", g_failed, g_checks);
    return g_failed ? 1 : 0;
}
