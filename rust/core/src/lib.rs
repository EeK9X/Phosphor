//! What Phosphor knows without Windows: settings, CRT looks, presets, the preset library, the filter's numbers and how
//! the app and the games it filters talk. Everything here runs the same on any system, so tests can compare it with
//! the C++ version on the same inputs (`rust/oracle`).
#![forbid(unsafe_code)]

pub mod anticheat;
pub mod card;
pub mod control;
pub mod edit;
pub mod game_filter;
pub mod games;
pub mod hotkeys;
pub mod ini;
pub mod library;
pub mod look;
pub mod mpv;
pub mod params;
pub mod preset;
pub mod profiles;
pub mod program;
pub mod sample;
pub mod settings;
pub mod shaders;
pub mod status;
pub mod suggest;
pub mod text;

/// The version of the C++ app this was made from, then the preview's own number.
pub const VERSION: &str = "0.46.0-rust.1";
/// Presets compare this with their `min_version`.
pub const BASE_VERSION: &str = "0.46.0";
