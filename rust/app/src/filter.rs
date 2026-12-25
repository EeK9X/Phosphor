//! The CRT filter tab: whose settings, the CRT model with its sample picture, and six pages of values.

use appkit::canvas::{Canvas, Font, LEFT, RIGHT, WRAP};
use appkit::geom::{Rect, rect};
use appkit::ui::{CONTROL_H, Kind, Ui};
use phosphor_core::look::{Model, PHOSPHORS_NTSC_J, bezel_name};
use phosphor_core::preset::split_name;
use phosphor_core::settings::{PAGES, Settings, resolutions};

use crate::Phosphor;
use crate::data::VIDEO;
use crate::menu::{self, Line};
use crate::panels::{Browse, Panel, SaveForm};
use crate::widgets::{LEFT_X, WIDE, chevron, choice_box, heading, right_link};

const PICK: u32 = 40;
const PICK_OVER: u32 = 41;
const SWITCH: u32 = 42;
const PRESETS: u32 = 43;
const UNDO: u32 = 44;
const SHAPE: u32 = 45;
const RESET_PAGE: u32 = 46;
const RESET: u32 = 47;
const SAVE: u32 = 48;
const MODELS: u32 = 50;
const PAGE: u32 = 70;
// The Presets menu.
const SAVE_PRESET: u32 = 9100;
const IMPORT: u32 = 9101;
const PASTE: u32 = 9102;
const BROWSE: u32 = 9103;
const MORE: u32 = 9104;
const LIBRARY: u32 = 9105;
const SUGGEST: u32 = 9107;
const FIRST: u32 = 9200;
/// Every command of the Presets menu, and the first 700 presets.
pub const PRESET_COMMANDS: std::ops::Range<u32> = SAVE_PRESET..FIRST + 700;
/// Ten ids for each line of the page.
const ROWS: u32 = 100;

pub const PAGE_NAMES: [&str; 6] = ["Picture", "Screen", "Signal", "Color", "Tube", "Bezel"];

/// As the list shows them.
pub const MODEL_ORDER: [Model; 7] =
    [Model::Pvm, Model::Bvm, Model::Trinitron, Model::HomeTv, Model::Arcade, Model::Pc, Model::Custom];

/// The rows with a list to choose from.
#[derive(Clone, Copy, PartialEq)]
enum Choice {
    Resolution,
    Shape,
    Hdr,
    Cable,
    Composite,
    Phosphors,
    Bezel,
}

const SHAPES: [(&str, &str); 5] = [
    ("Fill", "The picture fills the frame"),
    ("4:3", "Black bars at the sides (most emulators)"),
    ("16:9", "Black bars above and below"),
    ("Auto", "Finds the black bars"),
    ("Stretch to 4:3", "For DOS and console games that look too wide or too narrow"),
];
const HDR: [(&str, &str); 4] = [
    ("Off", "The filter leaves games in HDR alone"),
    ("On", "SDR games shown in HDR, HDR games filtered"),
    ("On, HDR game", "Only if the Games tab asks: HDR is on in the game"),
    ("On, SDR game", "Only if the Games tab asks: HDR is off in the game"),
];
const CABLES: [(&str, &str); 5] = [
    ("RGB", "Sharpest. Arcade boards, PVMs, SCART"),
    ("Component", "YPbPr. PS2, GameCube, Xbox"),
    ("S-Video", "Sharp detail, softer color"),
    ("Composite", "Soft color, dot crawl"),
    ("RF (aerial)", "Softest, with echo and snow"),
];
const COMPOSITE: [(&str, &str); 4] = [
    ("Off", "Simple soft color (normal)"),
    ("PlayStation, Saturn, N64", "Fine dots that crawl along edges"),
    ("NES and SNES", "Rainbow stripes that slant and move"),
    ("Mega Drive / Genesis", "Steady rainbows; checkered shading blends"),
];
/// With the saved number: Japanese TVs came later, and stand between the other two.
const PHOSPHORS: [(i32, &str, &str); 4] = [
    (0, "Modern (sRGB)", "Today's screens"),
    (1, "US TVs", "Softer reds and greens (SMPTE-C)"),
    (PHOSPHORS_NTSC_J, "Japanese TVs", "Bluish 9300 K white (NTSC-J)"),
    (2, "European TVs", "PAL-region colors (EBU)"),
];
const BEZEL_HINTS: [&str; 5] = [
    "No frame",
    "Thick frame, soft bevel",
    "Studio monitor, thin and square",
    "Narrow frame",
    "Older TV, round corners",
];

impl Choice {
    fn items(self, video: bool) -> Vec<(String, String)> {
        let of = |list: &[(&str, &str)]| list.iter().map(|(a, b)| (a.to_string(), b.to_string())).collect();
        match self {
            Choice::Resolution => resolutions(video).iter().map(|r| (r.label.to_string(), r.hint.to_string())).collect(),
            Choice::Shape => of(&SHAPES),
            Choice::Hdr => of(&HDR),
            Choice::Cable => of(&CABLES),
            Choice::Composite => of(&COMPOSITE),
            Choice::Phosphors => PHOSPHORS.iter().map(|(_, a, b)| (a.to_string(), b.to_string())).collect(),
            Choice::Bezel => BEZEL_HINTS.iter().zip(0..).map(|(h, i)| (bezel_name(i).to_string(), h.to_string())).collect(),
        }
    }
    /// None: a line count from the settings file.
    fn at(self, s: &Settings, video: bool) -> Option<usize> {
        let n = match self {
            Choice::Resolution => return s.resolution(video),
            Choice::Phosphors => return PHOSPHORS.iter().position(|p| p.0 == s.phosphors),
            Choice::Shape => s.aspect,
            Choice::Hdr if s.hdr_output => 1 + s.hdr_game.clamp(0, 2),
            Choice::Hdr => 0,
            Choice::Cable => s.cable,
            Choice::Composite => s.composite,
            Choice::Bezel => s.bezel,
        };
        usize::try_from(n).ok()
    }
}

enum Control {
    Switch(fn(&mut Settings) -> &mut bool),
    /// Lowest, highest and the step; a line marks the neutral value.
    Slider(fn(&mut Settings) -> &mut f32, f32, f32, f32, Unit, Option<f32>),
    Segments(&'static [&'static str], fn(&Settings) -> usize, fn(&mut Settings, usize)),
    List(Choice),
}

#[derive(Clone, Copy)]
enum Unit {
    Percent,
    /// 0.5% steps.
    Fine,
    Number,
    Kelvin,
    Nits,
}

struct Row {
    label: &'static str,
    control: Control,
    /// Part of a CRT model's look: changing it makes the model Custom.
    look: bool,
    shown: fn(&Settings, bool) -> bool,
    enabled: fn(&Settings) -> bool,
    tip: &'static str,
}

const MASK_SIZES: [i32; 4] = [2, 3, 4, 6];
const ALWAYS: fn(&Settings, bool) -> bool = |_, _| true;
const ON: fn(&Settings) -> bool = |_| true;
const GAMES_ONLY: fn(&Settings, bool) -> bool = |_, video| !video;
const MASK_ON: fn(&Settings) -> bool = |s| s.mask != 0;
const BEZEL_ON: fn(&Settings) -> bool = |s| s.bezel != 0;

const fn row(label: &'static str, control: Control, tip: &'static str) -> Row {
    Row { label, control, look: false, shown: ALWAYS, enabled: ON, tip }
}
const fn look(label: &'static str, control: Control, tip: &'static str) -> Row {
    Row { look: true, ..row(label, control, tip) }
}
const fn percent(at: fn(&mut Settings) -> &mut f32) -> Control {
    Control::Slider(at, 0.0, 1.0, 0.01, Unit::Percent, None)
}

static PAGE_ROWS: [&[Row]; 6] = [
    &[
        row("Resolution", Control::List(Choice::Resolution), ""),
        Row {
            shown: GAMES_ONLY,
            ..row(
                "Game type",
                Control::Segments(
                    &["3D", "Pixel art"],
                    |s| usize::from(s.decimate_x),
                    |s, i| {
                        s.decimate_x = i == 1;
                        s.line_average = i == 0;
                    },
                ),
                "3D smooths edges for games drawn in high detail. Pixel art draws each pixel with a smaller, crisper spot, for \
                 sprite games.",
            )
        },
        row(
            "Shape",
            Control::List(Choice::Shape),
            "Fill: the picture fills the frame. 4:3 or 16:9: the game draws that shape with black bars (most emulators), and \
             the lines follow the picture, not the bars. Auto: Phosphor finds the black bars itself (videos, games that change \
             shape). Stretch to 4:3: finds the bars too, then shows the picture as wide as an old TV or monitor did.",
        ),
        Row {
            shown: GAMES_ONLY,
            ..row(
                "Integer scaling",
                Control::Switch(|s| &mut s.even_lines),
                "Every scanline gets the same number of screen rows, so all lines look alike. The picture shrinks to the nearest \
                 whole number, with black borders. When the lines already fit exactly, nothing changes: on a 4K screen (2160 \
                 rows) that is 240p (9 rows each) and 720p (3 rows each).",
            )
        },
        look(
            "Scanlines",
            percent(|s| &mut s.scan_strength),
            "How dark the gaps between lines are. Bright areas glow wider, like a real tube.",
        ),
        row(
            "HDR (test)",
            Control::List(Choice::Hdr),
            "Shows SDR games in HDR, so the mask and scanlines no longer make the picture darker. Games running in their own HDR \
             are filtered too (experimental). DirectX 11 and 12 games and video players. While a game with this on runs, \
             Phosphor turns Windows HDR on for its screen and back off afterwards (video players: turn it on with Win+Alt+B). \
             The Games tab says what is showing.",
        ),
    ],
    &[
        look(
            "Mask",
            Control::Segments(&["Off", "Grille", "Slot", "Dot"], |s| s.mask.clamp(0, 3) as usize, |s, i| s.mask = i as i32),
            "The tube's color pattern. Grille: Sony Trinitron, PVM and BVM (stripes). Slot: arcade monitors and many TVs. Dot: \
             most home TVs (shadow mask).",
        ),
        Row {
            enabled: MASK_ON,
            ..look(
                "Mask size",
                Control::Segments(
                    &["2 px", "3 px", "4 px", "6 px"],
                    |s| MASK_SIZES.iter().position(|m| *m == s.mask_size).unwrap_or(1),
                    |s, i| s.mask_size = MASK_SIZES[i],
                ),
                "Screen pixels per red-green-blue group. Smaller is finer: 2-3 px for PVM and BVM monitors, 4 px for TVs, 6 px \
                 for big arcade and home TVs (on a 4K screen).",
            )
        },
        Row {
            enabled: MASK_ON,
            ..look(
                "Mask strength",
                percent(|s| &mut s.mask_strength),
                "How visible the color pattern is. Higher looks more like a CRT, but darker.",
            )
        },
        Row {
            enabled: MASK_ON,
            ..look(
                "Mask in highlights",
                percent(|s| &mut s.mask_highlights),
                "At 0% the pattern stays visible in bright colors but fades in near-white areas, so nothing clips. Higher keeps \
                 it in highlights too, like a real tube, fading gently near white.",
            )
        },
        Row {
            enabled: |s| s.mask == 1,
            ..look(
                "Soft stripes",
                Control::Switch(|s| &mut s.mask_soft),
                "Grille only. Where a bright color is too strong for its own stripe, its extra light fades out softly into the \
                 next stripes, so bright areas keep more of the tube's pattern. Easiest to see at 4 or 6 px. After the RetroTINK \
                 4K's Spatial Soft mask.",
            )
        },
        Row {
            shown: GAMES_ONLY,
            ..row(
                "Vertical game",
                Control::Switch(|s| &mut s.vertical_game),
                "For vertical arcade games (shoot 'em ups) shown upright on a wide screen. The scanlines run top to bottom, as on \
                 an arcade monitor turned on its side.",
            )
        },
    ],
    &[
        look(
            "Cable",
            Control::List(Choice::Cable),
            "How the console was connected. RGB is sharpest. Composite and RF blur color and soften detail like a home TV; RF \
             adds a faint echo and snow.",
        ),
        look("Edge ringing", percent(|s| &mut s.ringing), "Light and dark halos beside sharp edges, as analog video showed them."),
        look(
            "Blur",
            percent(|s| &mut s.blur),
            "Widens the beam's spot sideways, like a CRT's analog signal. At 0 the spot still rounds pixel edges.",
        ),
        look(
            "Glow",
            Control::Slider(|s| &mut s.glow, 0.0, 0.5, 0.01, Unit::Percent, None),
            "Light spreading around bright areas inside the glass. Brings back some of the brightness the mask takes away. Costs a \
             little GPU time.",
        ),
        Row {
            shown: GAMES_ONLY,
            ..row(
                "Video levels",
                Control::Segments(&["Full", "Limited"], |s| usize::from(s.video_levels == 1), |s, i| s.video_levels = i as i32),
                "Full suits almost every game. Pick Limited only if blacks look gray and whites look dull. It stretches the \
                 game's limited range (16-235) to full range.",
            )
        },
        Row {
            shown: |s, _| s.cable == 3 || s.cable == 4,
            ..row(
                "Real composite (test)",
                Control::List(Choice::Composite),
                "Mixes color into the picture the way a composite cable did, then separates it like a TV. Stripes and checkered \
                 shading turn into rainbows or blended colors. Pick the game's console.",
            )
        },
    ],
    &[
        look(
            "CRT gamma",
            Control::Slider(|s| &mut s.gamma, 1.8, 2.8, 0.01, Unit::Number, None),
            "Contrast of the tube. 2.20 keeps the game as it is. Real CRTs were about 2.40-2.50, which gives deeper shadows.",
        ),
        look(
            "White point",
            Control::Slider(|s| &mut s.temperature, 5000.0, 9300.0, 100.0, Unit::Kelvin, Some(6500.0)),
            "Color of white. 6500 K is the standard (the tick). Japanese TVs ran cooler: 9300 K, bluer.",
        ),
        look(
            "Saturation",
            Control::Slider(|s| &mut s.saturation, 0.0, 2.0, 0.01, Unit::Percent, Some(1.0)),
            "Color intensity. 100% (the tick) keeps the game's colors.",
        ),
        look(
            "Phosphors",
            Control::List(Choice::Phosphors),
            "The colors of the tube's phosphors. US TVs (SMPTE-C) look a little softer in reds and greens than a modern screen. \
             Japanese TVs (NTSC-J) add a bluish 9300 K white: picking them sets White point to 9300 K. European TVs (EBU) are \
             close to modern colors.",
        ),
        look(
            "Brightness",
            Control::Slider(|s| &mut s.brightness, 0.5, 1.5, 0.01, Unit::Percent, Some(1.0)),
            "Raise it if scanlines and the mask make the picture too dark. The tick marks 100%.",
        ),
        Row {
            shown: |s, _| s.hdr_output,
            ..row(
                "HDR game white",
                Control::Slider(|s| &mut s.hdr_white, 80.0, 480.0, 1.0, Unit::Nits, Some(203.0)),
                "Experimental. For games running in their own HDR: how bright the game shows normal white, such as menu text. Set \
                 it to the game's own paper white or UI brightness value. 203 nits (the tick) is the HDR standard. Games in SDR \
                 don't use it.",
            )
        },
    ],
    &[
        row(
            "Screen curve",
            percent(|s| &mut s.curve),
            "Curved glass: the picture bulges a little and its corners round off, as on most CRT TVs. 0% is a flat screen (the \
             default).",
        ),
        Row {
            enabled: |s| s.curve > 0.0,
            ..row(
                "Curve shape",
                Control::Segments(&["Round", "Flat top"], |s| usize::from(s.curve_type == 1), |s, i| s.curve_type = i as i32),
                "Round: bulges both ways, like most TVs. Flat top: curved side to side only, flat from top to bottom, like Sony \
                 Trinitron, PVM and BVM tubes.",
            )
        },
        row(
            "Color fringing",
            percent(|s| &mut s.convergence),
            "Red and blue drift a little apart toward the corners, as on real tubes. Costs some GPU time. 0% is perfect.",
        ),
        row(
            "Corner softness",
            percent(|s| &mut s.corner_focus),
            "The picture gets a little softer toward the corners, as on tubes with weak corner focus. 0% is equally sharp \
             everywhere.",
        ),
        row(
            "Black level",
            Control::Slider(|s| &mut s.black_level, 0.0, 0.1, 0.005, Unit::Fine, None),
            "Lifts black a little, like a tube's brightness knob. Brings out detail in very dark games. 0% keeps true black (the \
             default). CRT models don't change this.",
        ),
    ],
    &[
        row(
            "Bezel",
            Control::List(Choice::Bezel),
            "A plastic frame around the picture that reflects it on its bevel. It uses the room around the picture; Picture size \
             can shrink the picture so all of it shows. Off by default.",
        ),
        Row {
            enabled: BEZEL_ON,
            ..row(
                "Bezel color",
                Control::Segments(&["Black", "Dark gray"], |s| usize::from(s.bezel_color == 1), |s, i| s.bezel_color = i as i32),
                "Black: the plastic is black, so on an OLED screen it stays fully off away from the picture's reflection. Dark \
                 gray: the plastic catches a little room light, like a real TV.",
            )
        },
        Row {
            enabled: BEZEL_ON,
            ..row(
                "Picture size",
                Control::Segments(
                    &["Full", "Fit bezel", "Fill bars"],
                    |s| if s.bezel_extended { 2 } else { usize::from(s.bezel_fit) },
                    |s, i| {
                        s.bezel_fit = i == 1;
                        s.bezel_extended = i == 2;
                    },
                ),
                "Full: the picture keeps its size and the bezel shows where there is room (around a 4:3 game). Fit bezel: the \
                 picture shrinks so the whole bezel shows. Fill bars: the bezel reaches the screen's edges, filling the side bars \
                 of 4:3 games.",
            )
        },
        Row {
            enabled: BEZEL_ON,
            ..row(
                "Bezel width",
                Control::Slider(|s| &mut s.bezel_size, 0.5, 1.5, 0.01, Unit::Percent, Some(1.0)),
                "How wide the frame is. 100% (the tick) is the style's own width.",
            )
        },
        Row {
            enabled: BEZEL_ON,
            ..row(
                "Reflection",
                Control::Slider(|s| &mut s.bezel_reflect, 0.0, 2.0, 0.01, Unit::Percent, Some(1.0)),
                "How strongly the bezel reflects the picture. 100% (the tick) is a glossy plastic bezel; up to 200%.",
            )
        },
        Row {
            enabled: BEZEL_ON,
            ..row(
                "Edge glow",
                percent(|s| &mut s.bezel_glow),
                "Light from the picture's edge on the dark border between the picture and the bezel.",
            )
        },
    ],
];

const RESOLUTION_TIP: &str = "Match the game's console or computer. The list shows which systems use each one; VGA's 200 lines \
    are drawn twice, as on a VGA monitor. 3D games: raise the emulator's internal resolution and keep this at 240p or 480p. \
    480i (test): each frame draws every other line, the way an older TV showed these consoles. Fine lines shimmer and flicker; \
    pick 480p if that bothers you.";
const VIDEO_RESOLUTION_TIP: &str = "Lines of the TV the video is shown on. 240p and 480p: US and Japanese TVs (NTSC). 288p and \
    576p: European TVs (PAL). 480p suits most videos.";

fn value_text(v: f32, unit: Unit) -> String {
    match unit {
        Unit::Percent => format!("{:.0}%", v * 100.0),
        Unit::Fine if (v * 200.0).round() as i32 % 2 != 0 => format!("{:.1}%", v * 100.0),
        Unit::Fine => format!("{:.0}%", v * 100.0),
        Unit::Number => format!("{v:.2}"),
        Unit::Kelvin => format!("{v:.0} K"),
        Unit::Nits => format!("{v:.0} nits"),
    }
}

fn rows(page: usize, s: &Settings, video: bool) -> impl Iterator<Item = (u32, &'static Row)> + use<> {
    let s = *s;
    PAGE_ROWS[page].iter().enumerate().map(|(i, r)| (ROWS + 10 * i as u32, r)).filter(move |(_, r)| (r.shown)(&s, video))
}

impl Phosphor {
    pub fn filter_page(&mut self, ui: &mut Ui, y: f32) {
        self.context_bar(ui, y);
        self.model_card(ui, rect(LEFT_X, y + 46.0, 280.0, 516.0));
        self.settings_card(ui, rect(LEFT_X + 292.0, y + 46.0, 500.0, 516.0));
    }

    /// Whether the filter is on where these settings are used: the shortcut in a game counts.
    fn shown_on(&self) -> bool {
        self.live_status().map_or(self.editor.now.enabled, |s| s.filter_on)
    }
    fn shown_mask(&self) -> usize {
        let live = self.live_status().map(|s| s.mask).filter(|m| (0..=3).contains(m));
        live.unwrap_or(self.editor.now.mask) as usize
    }

    fn context_bar(&mut self, ui: &mut Ui, y: f32) {
        let p = ui.colors();
        ui.text("Settings for", rect(LEFT_X, y, 92.0, CONTROL_H), Font::Body, p.text2, LEFT);
        let r = rect(LEFT_X + 92.0, y, 320.0, CONTROL_H);
        let runs = self.selected_runs();
        let name = self.selected_name();
        if choice_box(ui, PICK, r, &if runs { format!("{name}  (running)") } else { name }) {
            self.pick_target(ui, r);
        }
        ui.tip(if self.data.choices.videos {
            "Pick which settings to change: the default settings, the video players' look, or a game's own."
        } else {
            "Pick which settings to change: the default settings, or a game's own."
        });
        let b = rect(r.right() + 12.0, y, ui.button_w("Pick over the game"), CONTROL_H);
        if ui.button(PICK_OVER, b, "Pick over the game", if runs { Kind::Primary } else { Kind::Normal }) {
            self.open_picker();
        }
        ui.tip(
            "Phosphor becomes a small panel on the game's screen. Try presets and CRT models live in the game, then keep one or \
             undo.",
        );
        let on = self.shown_on();
        let r = rect(LEFT_X + WIDE - 164.0, y - 4.0, 180.0, 40.0);
        if ui.toggle_row(SWITCH, r, "Filter", "", on, None) {
            self.editor.now.enabled = !on;
            self.changed(false);
        }
        ui.tip(if self.editor.is_video() {
            "Turns the CRT effect on or off in every video player on the Videos tab."
        } else {
            "Turns the CRT effect on or off for this game. In game: the filter on/off shortcut."
        });
    }

    fn pick_target(&mut self, ui: &mut Ui, r: Rect) {
        const VIDEO_LOOK: u32 = 9000;
        let rows = self.rows();
        let selected = self.selected_row(&rows);
        let running = self.engine.current.as_ref().map(|c| c.program.path.clone());
        let mut lines = Vec::new();
        for (i, row) in rows.iter().enumerate() {
            let runs = running.as_ref().is_some_and(|p| !row.path.is_empty() && row.path.eq_ignore_ascii_case(p));
            lines.push(Line::hint(1 + i as u32, &row.name, if runs { "Running" } else { "" }, selected == Some(i)));
            if i == 0 && self.data.choices.videos {
                lines.push(Line::check(VIDEO_LOOK, "Video players", self.editor.is_video()));
            }
            if i == 0 && rows.len() > 1 {
                lines.push(Line::Rule);
            }
        }
        match self.menu(ui, r, false, &lines) {
            Some(VIDEO_LOOK) => self.select(VIDEO, ""),
            Some(i) => {
                if let Some(row) = rows.get(i as usize - 1) {
                    self.select_row(row);
                }
            }
            None => {}
        }
    }

    /// A menu under a control of the page.
    fn menu(&self, ui: &Ui, r: Rect, right: bool, lines: &[Line]) -> Option<u32> {
        let on_screen = r.moved(0.0, self.page_offset(ui));
        menu::show(self.host, Canvas::scale(&ui.c), on_screen, right, lines)
    }

    // ---- the model card ----

    fn model_card(&mut self, ui: &mut Ui, r: Rect) {
        const ROW_H: f32 = 30.0;
        let p = ui.colors();
        ui.card(r);
        let (x, w) = (r.x + 16.0, r.w - 32.0);
        heading(ui, x, r.y + 12.0, 130.0, "CRT model");
        let (open, left) = right_link(ui, PRESETS, r.right() - 32.0, r.y + 14.0, "Presets", Font::Body);
        ui.tip(
            "Save the settings shown here as a preset, use one on this game, or import and share presets as small .phosphor \
             files. You can also drop a .phosphor file on this window.",
        );
        chevron(ui, r.right() - 22.0, r.y + 25.0, true, p.accent_hi);
        if open {
            self.presets_menu(ui, rect(left, r.y + 14.0, r.right() - 16.0 - left, 20.0));
        }

        let now = self.editor.now;
        let preset = self.active_preset();
        let active = preset.and_then(|i| self.presets().get(i)).map(|s| (s.preset.name.clone(), s.preset.description.clone()));
        let label = |m: Model| match &active {
            Some((name, _)) if m == Model::Custom => name.clone(),
            _ => m.name().to_string(),
        };
        let mut shown = self.editor.model();
        let mut picked = None;
        let mut y = r.y + 44.0;
        for (id, m) in (MODELS..).zip(MODEL_ORDER) {
            if m == Model::Custom {
                ui.divider(x, y + 4.5, w);
                y += 10.0;
            }
            let b = rect(r.x + 8.0, y, r.w - 16.0, ROW_H);
            y += ROW_H;
            if ui.click(id, b) {
                picked = Some(m);
            }
            if !ui.painting() {
                continue;
            }
            let selected = now.model == m.index();
            if ui.hovered(id) {
                shown = m;
            }
            if selected {
                ui.c.fill_round(b, 6.0, p.accent_dim);
            } else if ui.hovered(id) {
                ui.c.fill_round(b, 6.0, p.surface2);
            }
            let (cx, cy) = (b.x + 16.0, b.y + b.h / 2.0);
            if selected {
                ui.c.fill_circle(cx, cy, 7.0, p.accent);
                ui.c.fill_circle(cx, cy, 2.5, p.on_accent);
            } else {
                ui.c.stroke_circle(cx, cy, 7.0, p.control, 1.5);
            }
            let font = if selected { Font::Bold } else { Font::Body };
            ui.text_cut(&label(m), rect(b.x + 32.0, b.y, b.w - 40.0, b.h), font, p.text, LEFT);
            ui.ring(id, b, 6.0);
        }
        ui.divider(x, y + 5.0, w);

        let y = y + 12.0;
        let is_shown = shown == self.editor.model();
        let undo = self.editor.undo().map(|u| Model::from_index(u.model).name());
        let mut free = w;
        if let Some(before) = undo.filter(|_| is_shown) {
            let (hit, left) = right_link(ui, UNDO, x + w, y, "Undo", Font::Body);
            ui.tip(&format!("Goes back to {before} and the values you had before."));
            free = left - 8.0 - x;
            if hit {
                self.undo_pick();
            }
        } else if !is_shown {
            ui.text("Not selected", rect(x, y, w, 20.0), Font::Small, p.text2, RIGHT);
            free = w - 78.0;
        }
        let name = label(shown);
        ui.text_cut(&name, rect(x, y, free, 20.0), Font::Bold, p.text, LEFT);
        let about = match &active {
            Some((_, about)) if shown == Model::Custom && !about.is_empty() => about.as_str(),
            Some(_) if shown == Model::Custom => {
                "Saved preset. Changing a setting switches to Custom; the preset stays as saved."
            }
            _ if shown == Model::Custom => "Your own values: change any mask, signal or color setting.",
            _ => shown.about(),
        };
        ui.text(about, rect(x, y + 22.0, w, 66.0), Font::Small, p.text, WRAP);

        let sample = rect(x, r.bottom() - 60.0 - 88.0, w, 88.0);
        if ui.painting() {
            let look = self.editor.with_model(shown);
            self.samples.draw(ui, sample, &look, 76.0, self.editor.dirty);
        }
        let on = now.model_shape;
        if ui.toggle_row(SHAPE, rect(r.x + 4.0, r.bottom() - 50.0, r.w - 8.0, 44.0), "Tube and bezel too", "", on, None) {
            self.use_model_shape(!on);
        }
        ui.tip(
            "A model always sets the mask, signal and color; resolution and shape stay as they are. On: picking a CRT model also \
             sets its screen curve, misconvergence and bezel. Off: models leave them alone, so they stay off unless you set them \
             on the Tube and Bezel pages.",
        );
        if let Some(m) = picked {
            self.pick_model(m);
        }
    }

    // ---- the settings card ----

    fn settings_card(&mut self, ui: &mut Ui, r: Rect) {
        const ROW_H: f32 = 60.0;
        let p = ui.colors();
        ui.card(r);
        let (x, right) = (r.x + 16.0, r.right() - 16.0);
        if let Some(i) = ui.segmented(PAGE, rect(x, r.y + 12.0, right - x, CONTROL_H), &PAGE_NAMES, self.page) {
            self.page = i;
        }
        let video = self.editor.is_video();
        let mut y = r.y + 52.0;
        for (n, (id, row)) in rows(self.page, &self.editor.now, video).enumerate() {
            if n > 0 {
                ui.divider(x, y, right - x);
            }
            self.setting(ui, id, row, rect(x, y, right - x, ROW_H));
            y += ROW_H;
        }
        let y = r.y + 52.0 + 6.0 * ROW_H;
        let name = format!("Reset {}", PAGE_NAMES[self.page]);
        let (hit, _) = right_link(ui, RESET_PAGE, right, y + 8.0, &name, Font::Small);
        ui.tip(if self.editor.is_shared() {
            "Puts this page's settings back to how Phosphor came. Undo on the CRT model card brings them back."
        } else {
            "Puts this page's settings back to the default settings. Undo on the CRT model card brings them back."
        });
        if hit {
            self.reset_page(PAGES[self.page]);
        }

        let y = y + 36.0;
        ui.divider(x, y, right - x);
        let e = &self.editor;
        let unsaved = !e.is_shared() && !e.saved && (e.unsaved(&e.section) || e.dirty);
        let (note, ink) = match () {
            () if video => ("Used by every video player on the Videos tab. Saves automatically.", p.text2),
            () if e.is_defaults() => ("Used by games without their own settings. Saves automatically.", p.text2),
            () if e.saved => ("Saved for this game. Changes save automatically.", p.text2),
            () if unsaved => ("Not saved yet.", p.warning),
            () => ("Using the default settings.", p.text2),
        };
        let (label, tip) = match () {
            () if video => ("Factory reset…", "Puts the video look back to how Phosphor came."),
            () if e.is_defaults() => (
                "Factory reset…",
                "Puts the default settings back to how Phosphor came. Games with their own settings keep them.",
            ),
            () if e.saved => ("Use defaults…", "Deletes this game's own settings, so it uses the default settings again."),
            () => ("Discard", "Drops the unsaved changes for this game."),
        };
        let by = y + 16.0;
        let mut left = right;
        let can_save = !e.is_shared() && !e.saved;
        let can_reset = !can_save || unsaved;
        if can_save {
            let w = ui.button_w("Save for this game");
            left -= w;
            if ui.button(SAVE, rect(left, by, w, CONTROL_H), "Save for this game", Kind::Primary) {
                self.save_for_game();
            }
            ui.tip("Keeps these settings for this game only. Later changes save by themselves.");
            left -= 10.0;
        }
        let w = ui.button_w(label);
        left -= w;
        if ui.enabled(can_reset, |ui| ui.button(RESET, rect(left, by, w, CONTROL_H), label, Kind::Normal)) {
            self.reset();
        }
        ui.tip(tip);
        ui.text(note, rect(x, by - 4.0, left - 12.0 - x, 44.0), Font::Small, ink, WRAP);
    }

    fn setting(&mut self, ui: &mut Ui, id: u32, row: &'static Row, r: Rect) {
        let p = ui.colors();
        let video = self.editor.is_video();
        let mut now = self.editor.now;
        let on = (row.enabled)(&now);
        let control = rect(r.x + 164.0, r.y + 14.0, r.w - 164.0, CONTROL_H);
        ui.enabled(on, |ui| {
            let ink = if on { p.text } else { p.text3 };
            if !matches!(row.control, Control::Switch(_)) {
                ui.text(row.label, rect(r.x, r.y, 160.0, r.h), Font::Body, ink, LEFT);
            }
            match &row.control {
                Control::Switch(at) => {
                    let value = *at(&mut now);
                    // The whole line can be clicked, with the switch where the other controls start.
                    let line = rect(r.x - 12.0, r.y + 8.0, r.w + 24.0, 44.0);
                    let hit = ui.toggle_row(id, line, "", "", value, Some(148.0));
                    ui.text(row.label, rect(r.x, r.y, 160.0, r.h), Font::Body, ink, LEFT);
                    if hit {
                        self.set(row.look, false, |s| *at(s) = !value);
                    }
                }
                Control::Slider(at, lo, hi, step, unit, neutral) => {
                    let value = *at(&mut now);
                    if let Some(v) = neutral {
                        // As the slider places its circle.
                        let x = control.x + 10.0 + (control.w - 76.0) * (v - lo) / (hi - lo);
                        let y = control.y + control.h / 2.0;
                        ui.c.line((x, y - 12.0), (x, y + 12.0), p.control, 1.5);
                    }
                    if let Some(v) = ui.slider(id, control, (*lo, *hi), *step, value, &value_text(value, *unit)) {
                        // To the thousandth, as the file keeps it.
                        let v = ((f64::from(v) * 1000.0).round() / 1000.0) as f32;
                        self.set(row.look, true, |s| *at(s) = v);
                    }
                }
                Control::Segments(labels, get, put) => {
                    let mask = row.label == "Mask";
                    let at = if mask { self.shown_mask() } else { get(&now) };
                    if let Some(i) = ui.segmented(id, control, labels, at) {
                        let before = self.editor.now;
                        self.set(row.look, false, |s| put(s, i));
                        if self.editor.now == before {
                            // The shortcut in the game showed another mask: the settings had this one all along.
                            self.push_live();
                        }
                    }
                }
                Control::List(which) => {
                    let items = which.items(video);
                    let text = match which.at(&now, video) {
                        Some(i) => items.get(i).map(|t| t.0.clone()).unwrap_or_default(),
                        None => now.resolution_text(video),
                    };
                    if choice_box(ui, id, control, &text) {
                        let at = which.at(&now, video);
                        let mut lines: Vec<Line> = Vec::new();
                        for (i, (text, hint)) in items.iter().enumerate() {
                            let pc = |i: usize| *which == Choice::Resolution && resolutions(video)[i].pc;
                            if i > 0 && pc(i) && !pc(i - 1) {
                                lines.push(Line::Rule);
                            }
                            lines.push(Line::hint(1 + i as u32, text, hint, at == Some(i)));
                        }
                        if let Some(i) = self.menu(ui, control, true, &lines) {
                            self.choose(*which, i as usize - 1);
                        }
                    }
                }
            }
        });
        match row.control {
            Control::List(Choice::Resolution) if video => ui.tip(VIDEO_RESOLUTION_TIP),
            Control::List(Choice::Resolution) => ui.tip(RESOLUTION_TIP),
            _ => ui.tip(row.tip),
        }
    }

    fn choose(&mut self, which: Choice, i: usize) {
        let video = self.editor.is_video();
        if which.at(&self.editor.now, video) == Some(i) {
            return;
        }
        match which {
            Choice::Resolution => self.change(|s| s.set_resolution(&resolutions(video)[i])),
            Choice::Shape => self.change(|s| s.aspect = i as i32),
            Choice::Hdr => self.change(|s| {
                s.hdr_output = i > 0;
                s.hdr_game = i.saturating_sub(1) as i32;
            }),
            Choice::Composite => self.change(|s| s.composite = i as i32),
            Choice::Bezel => self.change(|s| s.bezel = i as i32),
            Choice::Cable => self.set(true, false, |s| s.cable = i as i32),
            Choice::Phosphors => self.pick_phosphors(PHOSPHORS[i].0),
        }
    }

    /// Arrow keys on a list of choices or on the CRT models. False: the control isn't one of them.
    pub fn step_focused(&mut self, ui: &mut Ui, next: bool) -> bool {
        let id = ui.focus();
        let video = self.editor.is_video();
        let to = |at: Option<usize>, count: usize| match (at, next) {
            (None, _) => 0,
            (Some(i), true) => (i + 1).min(count - 1),
            (Some(i), false) => i.saturating_sub(1),
        };
        if (MODELS..MODELS + 7).contains(&id) {
            let i = to(Some((id - MODELS) as usize), 7);
            ui.show_focus(MODELS + i as u32);
            self.pick_model(MODEL_ORDER[i]);
            return true;
        }
        let row = rows(self.page, &self.editor.now, video).find(|(i, _)| *i == id).map(|(_, r)| r);
        let Some(Row { control: Control::List(which), .. }) = row else { return false };
        self.choose(*which, to(which.at(&self.editor.now, video), which.items(video).len()));
        true
    }

    // ---- the Presets menu ----

    fn presets_menu(&mut self, ui: &Ui, at: Rect) {
        const YOURS: usize = 10;
        self.commit();
        self.presets_changed();
        let active = self.active_preset();
        let groups = self.preset_groups();
        let mut lines = vec![Line::Note(format!("Use on: {}", self.selected_name()))];
        if groups.is_empty() {
            lines.push(Line::Note("No presets yet".into()));
        }
        let list = self.presets();
        let mut downloaded = false;
        for g in &groups {
            let item = |i: &usize, name: &str| Line::check(FIRST + *i as u32, name, active == Some(*i));
            if g.yours {
                lines.extend(g.items.iter().take(YOURS).map(|i| item(i, &list[*i].preset.name)));
                if g.items.len() > YOURS {
                    lines.push(Line::item(MORE, "More of your presets…"));
                }
                continue;
            }
            if !downloaded {
                downloaded = true;
                if lines.len() > 1 {
                    lines.push(Line::Rule);
                }
                lines.push(Line::Note("Downloaded".into()));
            }
            lines.push(Line::Sub {
                text: g.name.clone(),
                hint: g.items.len().to_string(),
                on: active.is_some_and(|a| g.items.contains(&a)),
                lines: g.items.iter().map(|i| item(i, split_name(&list[*i].preset.name).1)).collect(),
            });
        }
        lines.push(Line::Rule);
        if !groups.is_empty() {
            lines.extend([Line::item(BROWSE, "Browse presets…"), Line::Rule]);
        }
        lines.extend([
            Line::item(SAVE_PRESET, "Save these settings as a preset…"),
            Line::item(IMPORT, "Import preset from file…"),
            Line::item(PASTE, "Paste preset from clipboard…"),
            Line::Rule,
            Line::item(LIBRARY, "Get new presets…"),
            Line::check(SUGGEST, "Suggest presets for emulators", self.data.choices.suggest),
        ]);
        if let Some(id) = self.menu(ui, at, true, &lines) {
            self.preset_command(id);
        }
    }

    pub fn preset_command(&mut self, id: u32) {
        match id {
            SAVE_PRESET => {
                let form = SaveForm::new(self);
                self.open(Panel::Save(form));
            }
            IMPORT => {
                let owner = self.host.main_window();
                if let Some(f) =
                    appkit::sys::pick_file(owner, "Import a Phosphor preset", "Phosphor presets", "*.phosphor;*.txt")
                {
                    self.import_preset_file(&f);
                }
            }
            PASTE => {
                let text = crate::files::clipboard(self.host.main_window(), phosphor_core::preset::MAX_BYTES);
                self.import_preset(text.as_bytes(), None);
            }
            BROWSE | MORE => {
                let browse = Browse::new(self, id == MORE);
                self.open(Panel::Browse(browse));
            }
            LIBRARY => self.get_new_presets(),
            SUGGEST => self.switch_suggestions(),
            FIRST.. => self.use_preset_at((id - FIRST) as usize),
            _ => {}
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_page_has_at_most_six_lines_and_keeps_factory_values() {
        for (page, rows) in PAGE_ROWS.iter().enumerate() {
            assert!((1..=6).contains(&rows.len()), "{page}");
            for r in rows.iter() {
                let factory = Settings::factory();
                if let Control::Slider(at, lo, hi, ..) = &r.control {
                    let v = *at(&mut { factory });
                    assert!((*lo..=*hi).contains(&v), "{} is {v}", r.label);
                }
                // Choosing what is chosen already changes nothing.
                if let Control::Segments(_, get, put) = &r.control {
                    let mut s = factory;
                    put(&mut s, get(&factory));
                    assert!(s == factory, "{}", r.label);
                }
            }
        }
    }

    #[test]
    fn values_read_well() {
        assert_eq!(value_text(0.3, Unit::Percent), "30%");
        assert_eq!(value_text(0.005, Unit::Fine), "0.5%");
        assert_eq!(value_text(0.01, Unit::Fine), "1%");
        assert_eq!(value_text(6500.0, Unit::Kelvin), "6500 K");
    }
}
