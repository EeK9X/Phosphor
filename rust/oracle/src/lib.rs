//! Calls into the C++ version, with the same types as `phosphor_core`. Tests only.

use std::ffi::{c_char, c_void};

use phosphor_core::settings::{FIELD_COUNT, FIELDS, Settings};

pub type Bits = [u32; FIELD_COUNT];

pub fn bits(s: &Settings) -> Bits {
    std::array::from_fn(|i| FIELDS[i].bits(s))
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct Str(*const u8, usize);
impl Str {
    pub fn new(s: &(impl AsRef<[u8]> + ?Sized)) -> Str {
        Str(s.as_ref().as_ptr(), s.as_ref().len())
    }
}
pub type Out = extern "C" fn(*mut c_void, *const c_char, usize);

extern "C" fn collect(ctx: *mut c_void, text: *const c_char, len: usize) {
    // SAFETY: `text` below passes its own Vec, and the C++ side a string of `len` bytes.
    unsafe { (*ctx.cast::<Vec<u8>>()).extend_from_slice(std::slice::from_raw_parts(text.cast(), len)) };
}

/// Runs a call that gives text.
pub fn text(call: impl FnOnce(Out, *mut c_void)) -> String {
    let mut out: Vec<u8> = Vec::new();
    call(collect, (&raw mut out).cast());
    String::from_utf8_lossy(&out).into_owned()
}

unsafe extern "C" {
    pub fn o_config(path: Str);
    pub fn o_values(s: *const u32, out: Out, ctx: *mut c_void);
    pub fn o_apply(s: *mut u32, key: Str, value: Str);
    pub fn o_load(s: *mut u32, exe: Str);
    pub fn o_factory(s: *mut u32, video: bool);
    pub fn o_model(s: *mut u32, model: i32, shape_only: bool);
    pub fn o_shape_model(s: *const u32) -> i32;
    pub fn o_copy_page(to: *mut u32, page: i32, from: *const u32);
    pub fn o_reset_page(to: *mut u32, page: i32, base: *const u32);
    pub fn o_same(a: *const u32, b: *const u32) -> i32;
    pub fn o_forget();
    pub fn o_model_resolution(s: *mut u32, model: i32);
    pub fn o_set_phosphors(s: *mut u32, v: i32);
    pub fn o_resolution(s: *const u32, video: bool, out: Out, ctx: *mut c_void);
    pub fn o_names(out: Out, ctx: *mut c_void);
    pub fn o_hotkeys(out: *mut u32);
    pub fn o_parse_hotkey(t: Str) -> u32;
    pub fn o_hotkey_name(code: u32, out: Out, ctx: *mut c_void);
    pub fn o_ini_value(section: Str, key: Str, out: Out, ctx: *mut c_void);
    pub fn o_without_remote(text: Str, out: Out, ctx: *mut c_void);
    pub fn o_preset_read(bytes: Str, fallback: Str, look: *mut u32, out: Out, ctx: *mut c_void);
    pub fn o_preset_text(bytes: Str, out: Out, ctx: *mut c_void);
    pub fn o_preset_make(s: *const u32, name: Str, author: Str, about: Str, out: Out, ctx: *mut c_void);
    pub fn o_preset_use(s: *mut u32, bytes: Str, shape: bool) -> i32;
    pub fn o_preset_names(name: Str, n: i32, out: Out, ctx: *mut c_void);
    pub fn o_compare_versions(a: Str, b: Str) -> i32;
    pub fn o_library(bytes: Str, state: Str, have: Str, out: Out, ctx: *mut c_void);
    pub fn o_library_state(text: Str, out: Out, ctx: *mut c_void);
    pub fn o_suggest_parse(bytes: Str) -> i32;
    pub fn o_suggest_match(path: Str, core: Str, legacy: bool, out: Out, ctx: *mut c_void);
    pub fn o_suggest_names(a: Str, out: Out, ctx: *mut c_void);
    pub fn o_mpv(s: *const u32, out: Out, ctx: *mut c_void);
    pub fn o_sample(s: *const u32, w: i32, h: i32, per_line: f64, columns: f64, pixels: *mut u32);
    pub fn o_probe(w: u32, h: u32, cols: *const u8, rows: *const u8);
    #[allow(clippy::too_many_arguments)]
    pub fn o_params(s: *const u32, w: u32, h: u32, flags: i32, field: i32, hdr: i32, white: f32, peak: f32, out: *mut u32);
    pub fn o_bars(fresh: bool, w: u32, h: u32, cols: *const u8, rows: *const u8, out: *mut u32);
    pub fn o_field(fresh: bool, since: f64) -> i32;
    pub fn o_levels(a: u32, b: u32) -> i32;
    pub fn o_program(path: Str, modules: Str, nearby: Str, windows: Str, own: Str, out: Out, ctx: *mut c_void);
    pub fn o_name_list(list: Str, exe: Str, present: bool, out: Out, ctx: *mut c_void);
    pub fn o_score(flags: i32) -> i32;
    pub fn o_follow(shown: i32, now: i32) -> bool;
}

/// Random numbers with a fixed start, so a failure comes back on the next run.
pub struct Rng(u64);
impl Rng {
    pub fn new(seed: u64) -> Rng {
        Rng(seed.wrapping_mul(0x9E37_79B9_7F4A_7C15) | 1)
    }
    pub fn number(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0.wrapping_mul(0x2545_F491_4F6C_DD1D)
    }
    pub fn below(&mut self, n: usize) -> usize {
        (self.number() >> 33) as usize % n.max(1)
    }
    pub fn pick<'a, T: ?Sized>(&mut self, from: &[&'a T]) -> &'a T {
        from[self.below(from.len())]
    }
    pub fn unit(&mut self) -> f32 {
        self.below(1 << 24) as f32 / (1 << 24) as f32
    }
}
