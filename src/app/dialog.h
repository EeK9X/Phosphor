#pragma once
// Phosphor's own message and question dialogs. They follow the app theme (dark by default), keep a padded title, and
// lay out short text as a heading, a sentence or two, an optional list and a small note, with buttons in a footer.
// They replace Windows' MessageBox and TaskDialog, which are always light.
//
// Keyboard: Enter presses the focused button (the default one at first), Esc and the close box give cancelId,
// Tab / arrows move focus, Ctrl+C copies the text. Tests: WM_COMMAND with an id presses it; WM_COPY copies the text;
// text boxes are Edit child windows (WM_SETTEXT fills them), in the order of `fields`.

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace phosphor {

struct DialogPalette {
    bool dark = true;
    COLORREF page, surface, hover, text, muted, border, divider, accent, accentFill, onAccent, ok, warn, bad, selected;
};
// Called by the app whenever its theme changes. Until then dialogs are dark.
void SetDialogPalette(const DialogPalette& p);
const DialogPalette& DialogColors();   // the colors in use (Browse presets and the Filter Overlay draw with them)

enum class DlgIcon { None, Info, Success, Warning, Error };
enum DlgStyle { kDlgNormal = 0, kDlgPrimary = 1, kDlgDanger = 2 };

struct DlgButton {
    int id;
    std::wstring label;
    int style = kDlgNormal;
    bool left = false;         // at the footer's left edge, apart from the others
};
// A large clickable row: a title and a one-line explanation (like a command link).
struct DlgChoice {
    int id;
    std::wstring title, detail;
    bool recommended = false;
    bool danger = false;   // deletes something: red title and border
};
struct DlgLink {
    int id;
    std::wstring label;
};

// A line of the scrolling list (0.58): a small heading, a check box, or a group that opens and closes.
struct DlgRow {
    enum Type { Heading, Check, Group } type = Heading;
    int id = 0;
    std::wstring label;
    bool on = false;           // Check: checked. Group: open
    bool inner = false;        // belongs to the group above
    std::wstring count;        // Group: at the right
};

// A one-line text box (0.20): a label left of it, an optional muted hint shown while it is empty.
struct DlgField {
    int id;
    std::wstring label, hint;
    std::wstring value;         // shown at first; holds what was typed when the dialog closes (or onButton runs)
    int maxChars = 40;
};

struct DlgSpec {
    std::wstring heading;                 // short, ends without a full stop unless it's a question
    std::wstring text;                    // one or two short sentences; "\n\n" starts a new paragraph
    std::wstring listTitle;               // above the list, e.g. "What's new"
    std::vector<std::wstring> items;      // bullets (or numbered steps)
    bool numbered = false;
    std::vector<DlgField> fields;         // text boxes, under the text (the first one gets the focus)
    // A picture left of the text (0.20): render fills `out` (w x h screen pixels, top-down rows, 0x00RRGGBB) when the
    // dialog is laid out at its scale. imageW x imageH in DIPs.
    std::function<void(int w, int h, std::vector<unsigned>& out)> renderImage;
    float imageW = 0, imageH = 0;
    std::vector<DlgRow> rows;             // the scrolling list, under the heading
    std::function<void(int id, DlgSpec& spec)> onRow;   // a check box or group was clicked: change `rows`
    std::wstring headingTip;              // tooltip of the heading
    std::vector<DlgChoice> choices;
    std::wstring note;                    // small, muted, under everything else
    std::vector<DlgLink> links;           // under the note
    std::vector<DlgButton> buttons;       // in the footer, left to right
    int defaultId = 0;                    // focused at first; 0: the first button
    int cancelId = IDCANCEL;              // Esc and the close box
    DlgIcon icon = DlgIcon::None;
    // A link was clicked. Change the spec and return false to stay open (it is laid out again), or return true to
    // close the dialog with the link's id.
    std::function<bool(HWND dialog, int linkId, DlgSpec& spec)> onLink;
    // A button or choice (not cancelId) was pressed (0.20). Return false to stay open, for example after setting
    // `error` because a text box is empty; the dialog is laid out again.
    std::function<bool(HWND dialog, int id, DlgSpec& spec)> onButton;
    std::wstring error;                   // red, above the footer
};

// Shows the dialog modally over owner (or centered on the screen under the mouse) and returns the pressed id.
int ShowDialog(HWND owner, DlgSpec& spec);

// One-button message.
void ShowMessage(HWND owner, DlgIcon icon, const std::wstring& heading, const std::wstring& text,
                 const std::wstring& note = {});

// Shared with the preset windows (picker.cpp) and the main window.
void ApplyFrame(HWND hwnd);   // title bar and border in the dialogs' colors
// The window behind an open dialog is dimmed, so the dialog stands out: its page (last step of WM_PAINT) and single colors.
void DimBehindDialog(HWND hwnd, HDC dc, const RECT& r);
COLORREF BehindDialog(HWND hwnd, COLORREF c);
void CenterOver(HWND hwnd, const RECT& around, const RECT& work, int w, int h);   // kept inside work
bool CopyToClipboard(HWND owner, const std::wstring& text);

}  // namespace phosphor
