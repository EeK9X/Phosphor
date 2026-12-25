//! The About tab.

use appkit::canvas::{Canvas, Font, LEFT};
use appkit::geom::rect;
use appkit::ui::{CONTROL_H, Kind, Ui};
use appkit::sys;
use appkit::update::{self, UPDATE_ROW_H};
use phosphor_core::VERSION;

use crate::Phosphor;
use crate::widgets::{FOOTER, HALF, LEFT_X, RIGHT_X, heading};

const UPDATE: u32 = 500;
const LICENSE: u32 = 505;
const SUPPORT: u32 = 506;
const SOURCE: u32 = 507;
const LOG: u32 = 508;

const CREDITS: &str = "MinHook, © 2009–2017 Tsuda Kageyu (BSD 2-Clause), with the Hacker Disassembler Engine, © 2008–2009 Vyacheslav \
    Patkov (BSD 2-Clause). windows-rs, © Microsoft (MIT or Apache 2.0). Full texts in THIRD-PARTY.txt.";
const IDEAS: &str = "Shader ideas from public CRT research: CRTSim and CRTSim-Renderer (CC0), RetroTink 4K and MiSTer mask layouts, \
    Timothy Lottes's energy redistribution and Blur Busters' CRT research. Japanese TV colors (ARIB TR-B9), inspired by Filippo \
    Tarpini's color work in Dolphin. No code was copied from GPL or other restricted sources.";

impl Phosphor {
    pub fn about_page(&mut self, ui: &mut Ui, y: f32) {
        let p = ui.colors();
        let h = FOOTER + 44.0;
        let r = rect(LEFT_X, y, HALF, h);
        ui.card(r);
        let (x, w) = (r.x + 16.0, r.w - 32.0);
        ui.text("Phosphor", rect(x, y + 14.0, w, 28.0), Font::Title, p.text, LEFT);
        let mut line = y + 48.0;
        for text in [&format!("Version {VERSION}"), "Developed by EeK9X", "License: GPL-3.0 · © 2026 EeK9X"] {
            ui.text(text, rect(x, line, w, 20.0), Font::Body, p.text, LEFT);
            line += 24.0;
        }
        let preview = "An unfinished preview of Phosphor, written anew in Rust. It runs next to your normal Phosphor and changes none \
                       of its files. The filter waits while the normal one is open.";
        line += ui.paragraph(preview, rect(x, line + 4.0, w, 90.0), Font::Body, p.warning) + 12.0;
        if ui.link(SUPPORT, x, line, "Support me on Ko-fi: ko-fi.com/eek9x", Font::Body).0 {
            sys::open("https://ko-fi.com/eek9x");
        }
        ui.tip("Opens ko-fi.com/eek9x in your browser.");
        line += 32.0;
        let b = rect(x, line, ui.button_w("View license"), CONTROL_H);
        if ui.button(LICENSE, b, "View license", Kind::Normal) {
            self.show_license();
        }
        let log = rect(b.right() + 12.0, line, ui.button_w("Open the log"), CONTROL_H);
        if ui.button(LOG, log, "Open the log", Kind::Normal) {
            let file = self.data.folders.log();
            if file.is_file() {
                sys::open_in_notepad(&file);
            } else {
                self.say("There is no log yet", "The filter writes one the first time it runs in a game.");
            }
        }
        ui.tip("What the filter did in your games, for bug reports. It stays on your PC.");
        line += 48.0;
        ui.divider(x, line, w);
        heading(ui, x, line + 12.0, w, "Credits");
        line += 40.0;
        line += ui.paragraph(CREDITS, rect(x, line, w, 120.0), Font::Small, p.text2) + 8.0;
        ui.paragraph(IDEAS, rect(x, line, w, 140.0), Font::Small, p.text2);

        let up = rect(RIGHT_X, y, HALF, UPDATE_ROW_H + 124.0);
        ui.card(up);
        update::row(ui, UPDATE, rect(up.x, up.y + 4.0, up.w, UPDATE_ROW_H), &mut self.updater);
        let text = "Phosphor contacts GitHub to look for a newer version (once a day while the box above is on, and when you press the \
                    button), and when you choose Get new presets. GitHub sees your IP address. Nothing else is sent.";
        ui.paragraph(text, rect(up.x + 16.0, up.y + UPDATE_ROW_H + 16.0, up.w - 32.0, 96.0), Font::Small, p.text2);

        let code = rect(RIGHT_X, up.bottom() + 16.0, HALF, 80.0);
        ui.card(code);
        heading(ui, code.x + 16.0, code.y + 12.0, w, "Source code");
        ui.text("Free and open source:", rect(code.x + 16.0, code.y + 42.0, 200.0, 20.0), Font::Body, p.text2, LEFT);
        let after = ui.c.text_width("Free and open source:", Font::Body) + 6.0;
        if ui.link(SOURCE, code.x + 16.0 + after, code.y + 42.0, "github.com/EeK9X/Phosphor", Font::Body).0 {
            sys::open("https://github.com/EeK9X/Phosphor/tree/rust");
        }
        ui.tip("Opens Phosphor's page on GitHub in your browser.");
    }

    fn show_license(&self) {
        let file = self.data.home.dir.join("LICENSE.txt");
        if file.is_file() {
            sys::open(&file.to_string_lossy());
        } else {
            self.say(
                "GNU GPL-3.0 · © 2026 EeK9X",
                "Free to use, change and share. Shared copies and changed versions must stay under GPL-3.0 with their source code, and \
                 keep the notice with the link to github.com/EeK9X/Phosphor.",
            );
        }
    }
}
