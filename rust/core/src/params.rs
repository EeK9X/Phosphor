//! The filter's numbers for one frame: where the picture sits, the original line grid, and what both shader passes get.

use crate::look::{M3, bezel_width, cable_blur, mul, pack_convergence, tube_color_matrix};
use crate::settings::{EXPERIMENTAL, Settings};

/// The signal texture has a fixed size, so another line count never makes a new one. The picture uses its first
/// `src_w` x `src_h` texels.
pub const SIGNAL_W: u32 = 1280;
pub const SIGNAL_H: u32 = 768;

/// Pass 1 (signal.frag): the game's frame to one texel per cell of the original grid. In the shader's order, 128 bytes.
#[derive(Clone, Copy, PartialEq, Default, Debug)]
#[repr(C)]
pub struct Signal {
    /// Rows of the color matrix; the fourth numbers are tube gamma, ringing and noise.
    pub rows: [[f32; 4]; 3],
    /// The picture in the frame, 0 to 1: x, y, w, h.
    pub in_rect: [f32; 4],
    pub in_size: [f32; 2],
    pub grid: [f32; 2],
    /// Brightness blur, color blur, echo distance, echo strength.
    pub cable: [f32; 4],
    /// 0 as is, 1 from sRGB, 2 HDR10, 3 scRGB.
    pub decode: i32,
    pub line_average: i32,
    pub frame: i32,
    pub black: f32,
    pub limited: i32,
    /// 1: a vertical game. Plus twice the 480i field.
    pub transpose: i32,
    pub composite: i32,
    /// Games in their own HDR: the nits of normal white.
    pub white_nits: i32,
}

/// Pass 2 (crt.frag): the signal texture to the screen. In the shader's order, 128 bytes.
#[derive(Clone, Copy, PartialEq, Default, Debug)]
#[repr(C)]
pub struct Crt {
    /// The picture on screen, in pixels: x, y, w, h.
    pub out_rect: [f32; 4],
    pub out_size: [f32; 2],
    pub grid: [f32; 2],
    pub texture: [f32; 2],
    pub scan_strength: f32,
    pub beam_min: f32,
    pub beam_max: f32,
    pub mask_strength: f32,
    pub mask_highlights: f32,
    pub blur: f32,
    pub glow: f32,
    pub brightness: f32,
    pub curve: f32,
    pub mask_type: i32,
    /// Size, + 16 blue-green-red, + 32 soft stripes.
    pub mask_size: i32,
    pub decimate_x: i32,
    /// 0 linear, 1 sRGB, more: HDR (see `hdr_output`, `game_hdr`).
    pub encode: i32,
    pub convergence: f32,
    pub bezel_size: f32,
    pub bezel_reflect: f32,
    pub bezel_glow: f32,
    pub curve_type: i32,
    pub bezel_style: i32,
    pub bezel_extended: i32,
    pub transpose: i32,
    /// One step of the screen's colors, 0 for no dither. With HDR: how far highlights go above white.
    pub dither: f32,
}

const _: () = assert!(size_of::<Signal>() == 128 && size_of::<Crt>() == 128);

#[derive(Clone, Copy, PartialEq, Default, Debug)]
pub struct Params {
    pub signal: Signal,
    pub crt: Crt,
    /// The signal pass draws this much of its texture.
    pub grid: [u32; 2],
}

impl Signal {
    /// The bytes a shader reads, as 32-bit numbers.
    pub fn words(&self) -> [u32; 32] {
        words(
            self.rows
                .as_flattened()
                .iter()
                .chain(&self.in_rect)
                .chain(&self.in_size)
                .chain(&self.grid)
                .chain(&self.cable)
                .map(|f| f.to_bits())
                .chain([self.decode, self.line_average, self.frame].map(i32::cast_unsigned))
                .chain([self.black.to_bits()])
                .chain([self.limited, self.transpose, self.composite, self.white_nits].map(i32::cast_unsigned)),
        )
    }
}
impl Crt {
    pub fn words(&self) -> [u32; 32] {
        words(
            self.out_rect
                .iter()
                .chain(&self.out_size)
                .chain(&self.grid)
                .chain(&self.texture)
                .copied()
                .chain([
                    self.scan_strength,
                    self.beam_min,
                    self.beam_max,
                    self.mask_strength,
                    self.mask_highlights,
                    self.blur,
                    self.glow,
                    self.brightness,
                    self.curve,
                ])
                .map(f32::to_bits)
                .chain([self.mask_type, self.mask_size, self.decimate_x, self.encode].map(i32::cast_unsigned))
                .chain([self.convergence, self.bezel_size, self.bezel_reflect, self.bezel_glow].map(f32::to_bits))
                .chain([self.curve_type, self.bezel_style, self.bezel_extended, self.transpose].map(i32::cast_unsigned))
                .chain([self.dither.to_bits()]),
        )
    }
}
fn words(from: impl Iterator<Item = u32>) -> [u32; 32] {
    let mut out = [0; 32];
    for (to, w) in out.iter_mut().zip(from) {
        *to = w;
    }
    out
}

/// The frame both passes are for.
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Frame {
    pub width: u32,
    pub height: u32,
    /// The shader turns sRGB into light when it reads, and back when it writes (formats that hold sRGB values).
    pub decode_srgb: bool,
    pub encode_srgb: bool,
    /// Bits per color of the screen's picture, 8 or 10.
    pub bits: u32,
}

/// What a running game has besides its settings.
#[derive(Clone, Copy, PartialEq, Default, Debug)]
pub struct Live<'a> {
    /// Frames shown so far.
    pub frame: u64,
    /// The mask picked with the shortcut.
    pub mask: Option<i32>,
    /// Minutes since the start while OLED pixel shift is on.
    pub oled_minutes: Option<u64>,
    /// The black bars found. `None`: they can't be looked for here.
    pub bars: Option<&'a BarFinder>,
    /// 480i: which lines this frame shows, 1 or 2, and how many pairs were shown; 0 is every line.
    pub field: i32,
    pub field_pairs: u32,
}

impl Params {
    pub fn new(st: &Settings, frame: Frame, live: Live) -> Params {
        // A vertical game: everything is worked out on the frame turned over (x and y swapped), where the lines run
        // across as usual. Both shaders turn their positions back.
        let tate = st.vertical_game;
        let turn = |a: [f64; 2]| if tate { [a[1], a[0]] } else { a };
        let [w, h] = turn([frame.width, frame.height].map(|n| f64::from(n.max(1))));

        // Where the picture sits in the frame, 0 to 1.
        let ([mut ix, mut iy], [mut iw, mut ih]) = ([0.0, 0.0], [1.0, 1.0]);
        if finds_bars(st) {
            let r = live.bars.map_or([0.0, 0.0, 1.0, 1.0], |b| b.rect(frame.width, frame.height));
            [ix, iy] = turn([r[0], r[1]]);
            [iw, ih] = turn([r[2], r[3]]);
        } else if st.aspect == 1 || st.aspect == 2 {
            let shape = if st.aspect == 1 { 4.0 / 3.0 } else { 16.0 / 9.0 };
            if w / h > shape + 1e-3 {
                iw = h * shape / w;
                ix = (1.0 - iw) * 0.5;
            } else if w / h < shape - 1e-3 {
                ih = w / shape / h;
                iy = (1.0 - ih) * 0.5;
            }
        }
        let (pic_w, pic_h) = (iw * w, ih * h);

        // The original grid.
        let all_lines = f64::from(st.source_lines.clamp(16, SIGNAL_H as i32));
        let src_w = if st.source_width > 0 { f64::from(st.source_width) } else { (all_lines * pic_w / pic_h + 0.5).floor() };
        let src_w = src_w.clamp(16.0, f64::from(SIGNAL_W));
        let field = if st.interlaced && all_lines >= 400.0 { live.field } else { 0 };
        let src_h = if field != 0 { (all_lines / 2.0).floor() } else { all_lines };

        // Where it is drawn.
        let (mut ox, mut oy, mut ow, mut oh) = (ix * w, iy * h, pic_w, pic_h);
        // Stretched to 4:3: the height stays, and the lines with it, unless the wider picture wouldn't fit. Only from
        // square up to 384 x 224: a taller one is a vertical game, a wider one a widescreen game or bars not found yet.
        let shape = pic_w / pic_h;
        if st.aspect == STRETCH && live.bars.is_some() && (1.0..1.74).contains(&shape) {
            let nw = (pic_h * 4.0 / 3.0).min(w);
            let nh = nw * 3.0 / 4.0;
            ox += (ow - nw) * 0.5;
            oy += (oh - nh) * 0.5;
            (ow, oh) = (nw, nh);
        }
        // With "Fit bezel" the picture shrinks around its center until the whole frame fits. Otherwise the frame shows
        // only where there is room.
        let bezel = st.bezel.clamp(0, 4);
        let bezel_k = bezel_width(st);
        if bezel != 0 && st.bezel_fit {
            let f = (w / (ow + 2.0 * bezel_k * oh)).min(h / (oh * (1.0 + 2.0 * bezel_k))).min(1.0);
            let (cx, cy) = (ox + ow * 0.5, oy + oh * 0.5);
            ow *= f;
            oh *= f;
            ox = cx - ow * 0.5;
            oy = cy - oh * 0.5;
        }
        if st.even_lines {
            let k = (oh / all_lines).floor();
            if k >= 1.0 && k * all_lines < oh {
                let nh = k * all_lines;
                let nw = (ow * nh / oh + 0.5).floor();
                ox = (ox + (ow - nw) * 0.5).floor();
                oy = (oy + (oh - nh) * 0.5).floor();
                (ow, oh) = (nw, nh);
            }
        }
        if let Some(minutes) = live.oled_minutes {
            let [dx, dy] = oled_shift(minutes);
            ox += dx;
            oy += dy;
        }

        let m = tube_color_matrix(st);
        let mut rows: [[f32; 4]; 3] = std::array::from_fn(|r| [m[r][0] as f32, m[r][1] as f32, m[r][2] as f32, 0.0]);
        rows[0][3] = st.gamma.clamp(1.8, 2.8);
        rows[1][3] = st.ringing.clamp(0.0, 1.0);
        let cable = st.cable.clamp(0, 4);
        let blur = cable_blur(cable, src_w).map(|b| b as f32);
        let mut echo = [0.0, 0.0];
        if cable == 4 {
            // RF: a faint echo to the right and a little snow.
            echo = [(0.015 * src_w + 0.5).floor().max(2.0) as f32, 0.12];
            rows[2][3] = 0.03;
        }
        let transpose = i32::from(tate) | field << 1;
        let grid = [src_w as f32, src_h as f32];
        // The composite signal's timing moves on once per pair of 480i fields, or each line would always look the same.
        let number = if field != 0 { u64::from(live.field_pairs) } else { live.frame };
        let mask_size = if matches!(st.mask_size, 2 | 3 | 4 | 6) { st.mask_size } else { 3 };
        Params {
            grid: [src_w as u32, src_h as u32],
            signal: Signal {
                rows,
                in_rect: [ix, iy, iw, ih].map(|v| v as f32),
                in_size: [w as f32, h as f32],
                grid,
                cable: [blur[0], blur[1], echo[0], echo[1]],
                decode: frame.decode_srgb.into(),
                line_average: st.line_average.into(),
                frame: (number & 0x7FFF_FFFF) as i32,
                black: st.black_level.clamp(0.0, 0.1),
                limited: i32::from(st.video_levels == 1),
                transpose,
                composite: if cable >= 3 { st.composite.clamp(0, 3) } else { 0 },
                white_nits: 0,
            },
            crt: Crt {
                out_rect: [ox, oy, ow, oh].map(|v| v as f32),
                out_size: [w as f32, h as f32],
                grid,
                texture: [SIGNAL_W as f32, SIGNAL_H as f32],
                scan_strength: st.scan_strength,
                beam_min: st.beam_min,
                beam_max: st.beam_max.max(st.beam_min),
                mask_strength: st.mask_strength,
                mask_highlights: st.mask_highlights,
                blur: st.blur,
                glow: st.glow.clamp(0.0, 0.5),
                brightness: st.brightness,
                curve: st.curve.clamp(0.0, 1.0),
                mask_type: live.mask.unwrap_or(st.mask).clamp(0, 3),
                mask_size: mask_size | i32::from(st.mask_bgr) << 4 | i32::from(st.mask_soft) << 5,
                decimate_x: st.decimate_x.into(),
                encode: frame.encode_srgb.into(),
                convergence: pack_convergence(st.convergence, st.corner_focus),
                bezel_size: (bezel_k * oh) as f32,
                bezel_reflect: st.bezel_reflect.clamp(0.0, 2.0),
                bezel_glow: st.bezel_glow.clamp(0.0, 1.0),
                curve_type: i32::from(st.curve_type == 1),
                bezel_style: if bezel != 0 && st.bezel_color == 1 { bezel | 16 } else { bezel },
                bezel_extended: i32::from(bezel != 0 && st.bezel_extended),
                transpose,
                dither: if frame.bits >= 10 { 1.0 / 1023.0 } else { 1.0 / 255.0 },
            },
        }
    }

    /// HDR output for a normal game: the second pass writes light into a 16-bit float picture. Normal white comes from
    /// Windows' SDR brightness, the room above it from the screen's peak.
    pub fn hdr_output(&mut self, paper_nits: f32, peak_nits: f32) {
        let paper = if paper_nits > 0.0 { paper_nits } else { 203.0 }.clamp(80.0, 480.0);
        self.crt.encode = 2 + paper.round() as i32;
        self.crt.dither = headroom(peak_nits, paper);
    }

    /// A game in its own HDR: both passes read and write its format, HDR10 or scRGB, with the game's normal white at 1.
    pub fn game_hdr(&mut self, hdr10: bool, white_nits: f32, peak_nits: f32) {
        const TO_709: M3 = [[1.660491, -0.587641, -0.072850], [-0.124550, 1.132900, -0.008349], [-0.018151, -0.100579, 1.118730]];
        const TO_2020: M3 = [[0.627404, 0.329283, 0.043313], [0.069097, 0.919540, 0.011362], [0.016391, 0.088013, 0.895595]];
        let white = white_nits.clamp(80.0, 480.0);
        let nits = white.round() as i32;
        self.signal.decode = if hdr10 { 2 } else { 3 };
        self.signal.white_nits = nits;
        self.signal.limited = 0; // HDR formats are full range
        self.crt.encode = 2 + nits + if hdr10 { 2048 } else { 1024 };
        // All of the screen's range: the game's highlights are real ones.
        self.crt.dither = (peak_nits / white).max(1.0);
        // The tube's matrix is for Rec.709 light and the picture is Rec.2020: there and back around it.
        let tube: M3 = self.signal.rows.map(|r| [r[0], r[1], r[2]].map(f64::from));
        let m = mul(&TO_2020, &mul(&tube, &TO_709));
        for (row, m) in self.signal.rows.iter_mut().zip(m) {
            for (to, v) in row.iter_mut().zip(m) {
                *to = v as f32;
            }
        }
    }
}

/// How far highlights may go above normal white, 1 to 8 times.
pub fn headroom(peak_nits: f32, paper_nits: f32) -> f32 {
    if paper_nits > 0.0 && peak_nits > 0.0 { (peak_nits / paper_nits).clamp(1.0, 8.0) } else { 1.0 }
}

/// OLED pixel shift: one whole pixel a minute along a 4 x 4 path, -2 to +1 each way, so the dark gaps and the mask's
/// colors don't always land on the same pixels.
fn oled_shift(minutes: u64) -> [f64; 2] {
    let step = (minutes % 16) as i32;
    let (row, col) = (step / 4, step % 4);
    let col = if row % 2 == 1 { 3 - col } else { col };
    [f64::from(col - 2), f64::from(row - 2)]
}

/// Picture shapes that look for black bars.
pub const AUTO: i32 = 3;
pub const STRETCH: i32 = 4;
pub fn finds_bars(s: &Settings) -> bool {
    s.aspect == AUTO || s.aspect == STRETCH
}

/// Every 4th frame while the shape is Auto, a pass copies this many one-pixel columns and rows of the frame to memory,
/// read a few frames later without waiting for the graphics card.
pub const PROBE_LINES: usize = 8;

/// Where column (or row) `i` is in a frame this wide (or high): spread evenly, away from the edges.
pub fn probe_pos(i: usize, n: u32) -> u32 {
    ((2 * i as u64 + 1) * u64::from(n) / (2 * PROBE_LINES as u64)) as u32
}

/// Brightness of one pixel, 0 to 255: the brightest of its three colors.
pub fn level8(px: [u8; 4]) -> u8 {
    px[0].max(px[1]).max(px[2])
}
pub fn level10(px: u32) -> u8 {
    ((px & 1023).max(px >> 10 & 1023).max(px >> 20 & 1023) >> 2) as u8
}
/// Linear 16-bit float light. The square root stands in for the gamma curve.
pub fn level_float(half: [u16; 4]) -> u8 {
    let light = |h: u16| {
        let e = i32::from(h >> 10 & 31);
        // Negative, or too small to see.
        if h & 0x8000 != 0 || e == 0 { 0.0 } else { (1.0 + f32::from(h & 1023) / 1024.0) * 2f32.powi(e - 15) }
    };
    let m = light(half[0]).max(light(half[1])).max(light(half[2]));
    if m >= 1.0 { 255 } else { (255.0 * m.sqrt()) as u8 }
}

/// Finds black bars around the picture (a 4:3 video in a wide player). Bars count as equal on both sides, by the
/// narrower one, so a dark scene never crops the picture. A new size must repeat before it is used.
#[derive(Clone, Copy, PartialEq, Eq, Default, Debug)]
pub struct BarFinder {
    width: u32,
    height: u32,
    across: Axis,
    down: Axis,
}

#[derive(Clone, Copy, PartialEq, Eq, Default, Debug)]
struct Axis {
    /// In use.
    bar: u32,
    /// What the last probes saw, and how many in a row.
    candidate: u32,
    count: u32,
}

impl Axis {
    fn feed(&mut self, lines: &[u8], n: u32) {
        let Some(Seen { bar, both }) = see_bar(lines, n) else {
            return;
        };
        let alike = |a: u32, b: u32| a.abs_diff(b) <= 2;
        if alike(bar, self.bar) {
            self.count = 0;
            return;
        }
        let grows = bar < self.bar;
        // A smaller bar counts only when there is picture on both sides: subtitles or a player's buttons in one bar
        // don't make the picture larger.
        if grows && both + 2 >= self.bar {
            return;
        }
        if self.count > 0 && alike(bar, self.candidate) {
            self.count += 1;
        } else {
            (self.candidate, self.count) = (bar, 1);
        }
        // The picture grows after 2 probes. It shrinks after 6 for the first bars, then 45 (about 3 seconds), so a dark
        // scene never shrinks a picture that has been found.
        let enough = if grows {
            2
        } else if self.bar == 0 {
            6
        } else {
            45
        };
        if self.count >= enough {
            (self.bar, self.count) = (self.candidate, 0);
        }
    }
}

struct Seen {
    bar: u32,
    /// How far the picture reaches into both bars.
    both: u32,
}

/// The bar along one axis from `PROBE_LINES` lines of `n` levels. `None` when it can't be told.
fn see_bar(lines: &[u8], n: u32) -> Option<Seen> {
    const DARK: u8 = 24; // video black is 0; compression noise stays below this
    if n < 16 {
        return None;
    }
    let lit = |v: &u8| *v > DARK;
    let (bar, both) = lines
        .chunks_exact(n as usize)
        .take(PROBE_LINES)
        .filter_map(|line| {
            let a = line.iter().position(lit)? as u32; // all dark: says nothing
            let b = line.iter().rev().position(lit)? as u32;
            Some((a.min(b), a.max(b)))
        })
        .reduce(|a, b| (a.0.min(b.0), a.1.min(b.1)))?;
    if u64::from(bar) * 100 < u64::from(n) {
        return Some(Seen { bar: 0, both }); // under 1 %: no bars
    }
    // A picture under a quarter of the frame isn't believable.
    ((u64::from(n) - 2 * u64::from(bar)) * 4 >= u64::from(n)).then_some(Seen { bar, both })
}

impl BarFinder {
    /// One probe of a frame. `cols` has `PROBE_LINES` columns of `h` levels, `rows` as many rows of `w` levels.
    pub fn feed(&mut self, w: u32, h: u32, cols: &[u8], rows: &[u8]) {
        if (w, h) != (self.width, self.height) {
            *self = BarFinder { width: w, height: h, ..BarFinder::default() };
        }
        self.down.feed(cols, h);
        self.across.feed(rows, w);
    }

    /// The bars in use: left and right, above and below.
    pub fn bars(&self) -> [u32; 2] {
        [self.across.bar, self.down.bar]
    }

    /// The picture in the frame, 0 to 1: x, y, w, h. All of it until bars are found, and for a frame of another size.
    pub fn rect(&self, w: u32, h: u32) -> [f64; 4] {
        if (w, h) != (self.width, self.height) || w == 0 || h == 0 {
            return [0.0, 0.0, 1.0, 1.0];
        }
        let x = f64::from(self.across.bar) / f64::from(w);
        let y = f64::from(self.down.bar) / f64::from(h);
        [x, y, 1.0 - 2.0 * x, 1.0 - 2.0 * y]
    }
}

/// 480i: which field each frame shows. A TV drew every other line, then the lines between, 60 fields a second. A game
/// faster than that keeps a field for as many frames as it takes, and below about 40 frames a second every line shows
/// at once, because the switching would flicker badly.
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct FieldClock {
    /// Smoothed frame time.
    seconds: f64,
    running: bool,
    fields: u32,
    held: i32,
}

impl Default for FieldClock {
    fn default() -> Self {
        FieldClock { seconds: 1.0 / 30.0, running: false, fields: 0, held: 0 }
    }
}

impl FieldClock {
    /// Once per frame, with the seconds since the last one: 1, 2, 1, 2..., or 0 for every line.
    pub fn next(&mut self, since: f64) -> i32 {
        self.seconds += (since.clamp(0.0, 0.1) - self.seconds) / 16.0; // one long frame doesn't stop it
        self.running = self.seconds < if self.running { 1.0 / 38.0 } else { 1.0 / 45.0 };
        self.held += 1;
        if self.held >= (1.0 / 60.0 / self.seconds.max(1e-4)).round().max(1.0) as i32 {
            self.held = 0;
            self.fields = self.fields.wrapping_add(1);
        }
        // Once in 3600 fields one shows twice, so an LCD never sees the same bright and dark swap for long.
        if self.running && EXPERIMENTAL { 1 + (self.fields.wrapping_add(self.fields / 3601) & 1) as i32 } else { 0 }
    }
    pub fn pairs(&self) -> u32 {
        self.fields / 2
    }
}

/// How far a field's lines sit from the grid's own place, in line heights.
pub fn field_shift(transpose: i32) -> f32 {
    match transpose >> 1 {
        0 => 0.0,
        field => 0.5 * field as f32 - 0.75,
    }
}
