#pragma once
// The settings window: Games, CRT filter, Options and About. It draws what Editor holds and rebuilds the open tab after
// a change, so there is one place per screen that says how it looks.

#include <QElapsedTimer>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <optional>

#include "../../common/report.h"
#include "../editor.h"
#include "github.h"
#include "widgets.h"

class QLabel;
class QPushButton;
class QScrollArea;

namespace phosphor::linux_app {

class Window : public QWidget {
public:
    enum Tab { kGames, kFilter, kOptions, kAbout };

    // folder: Phosphor's own, with the launcher in it.
    explicit Window(const QString& folder);
    void Show(Tab tab);
    void ShowPage(int page) { page_ = page; Render(); }
    void SetTextSize(int percent);
    void SetTheme(int theme);   // 0 dark, 1 light, 2 like the system
    Editor& Edit() { return edit_; }
    void Refresh();             // looks for running games now
    void Render();

    static bool Uninstall(const QString& folder, bool keepSettings);   // true when the program is gone

protected:
    void resizeEvent(QResizeEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void changeEvent(QEvent* e) override;
    void keyReleaseEvent(QKeyEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void Later();               // after a change: says so if it could not be saved, and draws the tab again once its control is done
    void ApplyTheme();
    void Header();
    void Footer();
    void GamesTab(QVBoxLayout* page);
    void FilterTab(QVBoxLayout* page);
    void OptionsTab(QVBoxLayout* page);
    void AboutTab(QVBoxLayout* page);
    QPushButton* UpdateButton();
    void ModelCard(QVBoxLayout* card);
    void PageRows(QVBoxLayout* card);
    void AddSteps(QVBoxLayout* box);
    QWidget* FilterSwitch(const std::string& exe);
    QImage Sample(const Settings& s, int width, int height) const;

    void AddGameDialog();
    void RemoveGameDialog();
    void UninstallDialog();
    void PresetsMenu(QPushButton* from);
    bool BrowsePresets();   // true when a preset was used
    void FindNewPresets(std::function<void()> done = {});
    QString PresetsText() const;
    QPushButton* PresetsButton();
    void CustomResolution();
    void FindLines();             // "Find" beside Resolution
    void FoundLinesDialog();
    void OpenOverGame();          // the game's "Open settings" shortcut
    void SavePreset();
    void ImportPreset(const QString& path);
    void ExportPreset(Preset p);   // a copy: a preset shortcut in the game reads the list again meanwhile
    void GetPresets();
    bool StorePreset(Preset p);   // asks when the name is taken
    bool Ask(const QString& title, const QString& text, const QString& yes);
    void Tell(const QString& title, const QString& text);
    void CheckUpdates(bool atStart);
    void Saved(bool ok);          // says so when the folder can't be written

    QString Line() const;         // the launch line for Steam
    bool Wide() const;            // room for two columns
    struct CardLine { QString text; const char* role; };
    CardLine CardStatus() const;  // what the Games tab says about the running game
    void NoteSeen();
    void SaveReport();

    struct PointDecimals { PointDecimals(); } decimals_;   // before edit_, which reads the settings
    QString folder_;
    Editor edit_;
    Github github_;
    QTimer poll_;
    QScrollArea* view_ = nullptr;
    QWidget *header_ = nullptr, *footer_ = nullptr;
    Tab tab_ = kGames;
    int page_ = 0, theme_ = 0, textSize_ = 100;
    std::vector<std::pair<std::string, ReportGame>> seen_;   // the games since the window opened, by exe, the newest last
    QElapsedTimer undrawn_;       // the running game has the filter on and hasn't shown it once since then
    uint32_t undrawnPid_ = 0;
    bool late_ = false;           // the card says so
    std::string picked_;          // the game picked in the list, "" for the default settings
    bool steam_ = true;           // "Add a game": Steam or other games
    bool wide_ = true, stack_ = false, pending_ = false, told_ = false;
    int newPresets_ = 0;          // new or changed presets in the library, until they are added
    int capture_ = -1;            // the shortcut waiting for its new keys
    QString captureNote_;
    unsigned long long findFrames_ = 0;   // the game's, when last looked: they stand still in a paused game
    unsigned find_ = 0;           // "Find": the question the game has yet to answer
    std::string findFor_;         // whose Resolution it is for
    QTimer findTimer_;            // no answer: the game shows no new pictures
    bool findPaused_ = false;     // the person was told so
    bool overGame_ = false;       // came up over the game
    bool settingsDown_ = false;   // that shortcut went down in this window
    bool experimental_ = false, checkAtStart_ = true, checking_ = false, newer_ = false;
    QString version_, updateText_;   // the newer version; what the last check said when there was none
};

// The Windows key code that shortcuts are kept in, 0 when the key can't be one. By position, as the game reads them (keys.h).
unsigned WindowsKey(unsigned scanCode);

}  // namespace phosphor::linux_app
