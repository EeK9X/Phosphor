//! The filter on an OpenGL window's back buffer: a copy of it, the signal pass (the frame on the original grid, into the
//! signal texture) and the CRT pass (the signal texture over the back buffer). All of it runs in Phosphor's own context.

use std::ffi::CStr;
use std::ptr::{null, null_mut};

use phosphor_core::params::{Frame, PROBE_LINES, SIGNAL_H, SIGNAL_W, level8, probe_pos};
use phosphor_core::shaders::{CRT_GLSL, SIGNAL_GLSL};
use phosphor_core::status::Output;
use phosphor_win::game::game;
use phosphor_win::log;

use super::NAME;
use super::functions::*;

const TIMERS: usize = 4;

/// Three corners that cover the screen, made up from their numbers. The picture's top line is row 0 of our textures, as
/// in Direct3D and Vulkan, and the last row of an OpenGL window, so one of the two passes turns it over.
fn vertex_glsl(turn: bool) -> String {
    let y = if turn { "1.0 - p.y * 2.0" } else { "p.y * 2.0 - 1.0" };
    format!(
        "#version 330\nout vec2 vUv;\nvoid main() {{\n    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n    \
         vUv = p;\n    gl_Position = vec4(p.x * 2.0 - 1.0, {y}, 0.0, 1.0);\n}}\n"
    )
}

/// Why nothing was drawn.
pub enum Failed {
    /// A back buffer the filter doesn't draw in.
    Format,
    /// Something couldn't be made: worth another try later.
    SetUp(&'static str),
}

/// Phosphor's objects for one window. Textures, buffers and programs are shared with the game's context and stay until
/// `free`; the others go with Phosphor's context.
pub struct Pass {
    format: Format,
    signal_program: u32,
    crt_program: u32,
    corners: u32,
    signal: Picture,
    copy: Picture,
    /// A multisampled window's picture on the way to `copy`.
    resolved: Picture,
    signal_numbers: u32,
    crt_numbers: u32,
    probe_buffer: u32,
    /// A probe the graphics card works on.
    probe: Option<Fence>,
    /// Of `copy`.
    size: [i32; 2],
    queries: [u32; TIMERS],
    running: [bool; TIMERS],
    frame: usize,
}

#[derive(Clone, Copy)]
struct Picture {
    texture: u32,
    framebuffer: u32,
}

/// The window's pixel format.
#[derive(Clone, Copy)]
struct Format {
    bits: u32,
    samples: i32,
}

/// Names for textures or buffers that a game which numbers its own can't have in mind: such games count from 1 or from
/// a few thousand. Names are given lowest first, so many are asked for and the highest kept.
fn high_names<const N: usize>(
    make: unsafe extern "system" fn(i32, *mut u32),
    delete: unsafe extern "system" fn(i32, *const u32),
) -> [u32; N] {
    const MANY: usize = 16384;
    let mut names = vec![0; MANY];
    // SAFETY: there is room for as many names as asked for, and nothing uses the deleted ones.
    unsafe {
        make(MANY as i32, names.as_mut_ptr());
        names.sort_unstable();
        delete((MANY - N) as i32, names.as_ptr());
    }
    std::array::from_fn(|i| names[MANY - N + i])
}

impl Gl {
    fn picture(&self, texture: u32) -> Picture {
        let mut framebuffer = 0;
        // SAFETY: Phosphor's context is current, and there is room for one name.
        unsafe { (self.modern.gen_framebuffers)(1, &mut framebuffer) };
        Picture { texture, framebuffer }
    }

    /// Gives the texture a size and format. False when it can't be drawn into.
    fn shape(&self, picture: Picture, format: u32, [w, h]: [i32; 2]) -> bool {
        let (basic, modern) = (&self.basic, &self.modern);
        // SAFETY: Phosphor's context is current.
        unsafe {
            (basic.bind_texture)(TEXTURE_2D, picture.texture);
            (basic.tex_image)(TEXTURE_2D, 0, format as i32, w, h, 0, RGBA, UNSIGNED_BYTE, null());
            for (what, value) in [
                (TEXTURE_MIN_FILTER, LINEAR),
                (TEXTURE_MAG_FILTER, LINEAR),
                (TEXTURE_WRAP_S, CLAMP_TO_EDGE),
                (TEXTURE_WRAP_T, CLAMP_TO_EDGE),
                (TEXTURE_MAX_LEVEL, 0),
            ] {
                (basic.tex_parameter)(TEXTURE_2D, what, value);
            }
            (modern.bind_framebuffer)(FRAMEBUFFER, picture.framebuffer);
            (modern.framebuffer_texture)(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, picture.texture, 0);
            let complete = (modern.framebuffer_status)(FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
            (modern.bind_framebuffer)(FRAMEBUFFER, 0);
            complete
        }
    }

    fn stage(&self, kind: u32, source: &str) -> Option<u32> {
        let gl = &self.modern;
        // SAFETY: Phosphor's context is current, and OpenGL reads as many bytes of the source as it is told.
        unsafe {
            let shader = (gl.create_shader)(kind);
            (gl.shader_source)(shader, 1, &source.as_ptr().cast(), &(source.len() as i32));
            (gl.compile_shader)(shader);
            let mut done = 0;
            (gl.get_shader)(shader, COMPILE_STATUS, &mut done);
            if done != 0 {
                return Some(shader);
            }
            let what = if kind == VERTEX_SHADER { "vertex" } else { "fragment" };
            log!("{NAME}: {what} shader did not compile: {}", why(gl.shader_log, shader));
            (gl.delete_shader)(shader);
        }
        None
    }

    /// One pass's program, with its numbers on binding 0 and its picture on unit 0.
    fn program(&self, turn: bool, source: &str, picture: &CStr, what: &str) -> Option<u32> {
        let gl = &self.modern;
        let vertex = self.stage(VERTEX_SHADER, &vertex_glsl(turn))?;
        let fragment = self.stage(FRAGMENT_SHADER, source);
        // SAFETY: Phosphor's context is current, and the names end in a zero.
        unsafe {
            let program = fragment.and_then(|fragment| {
                let program = (gl.create_program)();
                (gl.attach_shader)(program, vertex);
                (gl.attach_shader)(program, fragment);
                (gl.link_program)(program);
                (gl.delete_shader)(fragment);
                let mut done = 0;
                (gl.get_program)(program, LINK_STATUS, &mut done);
                if done == 0 {
                    log!("{NAME}: {what} shader did not link: {}", why(gl.program_log, program));
                    (gl.delete_program)(program);
                    return None;
                }
                Some(program)
            });
            (gl.delete_shader)(vertex);
            let program = program?;
            let block = (gl.uniform_block)(program, c"Params".as_ptr());
            if block != INVALID_INDEX {
                (gl.uniform_block_binding)(program, block, 0);
            }
            (gl.use_program)(program);
            (gl.uniform_int)((gl.uniform_location)(program, picture.as_ptr()), 0);
            (gl.use_program)(0);
            Some(program)
        }
    }

    /// `None` for formats that aren't filtered: floating point (HDR) and more than 10 bits.
    fn window_format(&self) -> Option<Format> {
        let (mut samples, mut red, mut kind) = (0, 8, 0);
        // SAFETY: Phosphor's context is current, and each call gives one number.
        unsafe {
            let ask = self.modern.framebuffer_attachment;
            (self.modern.bind_framebuffer)(FRAMEBUFFER, 0);
            (self.basic.get_integer)(SAMPLES, &mut samples);
            ask(FRAMEBUFFER, BACK_LEFT, FRAMEBUFFER_ATTACHMENT_RED_SIZE, &mut red);
            ask(FRAMEBUFFER, BACK_LEFT, FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &mut kind);
        }
        let supported = kind != FLOAT && red <= 10;
        log!(
            "{NAME} window: {red}-bit{}, {samples} samples{}.",
            if kind == FLOAT { " floating point" } else { "" },
            if supported { "" } else { " (not filtered: this version handles SDR only)" }
        );
        supported.then_some(Format { bits: if red > 8 { 10 } else { 8 }, samples })
    }
}

/// What OpenGL says about a shader or program that failed.
fn why(ask: unsafe extern "system" fn(u32, i32, *mut i32, *mut std::ffi::c_char), of: u32) -> String {
    let mut text = [0u8; 1024];
    // SAFETY: OpenGL writes at most as many bytes as it is told.
    unsafe { ask(of, text.len() as i32, null_mut(), text.as_mut_ptr().cast()) };
    CStr::from_bytes_until_nul(&text).map(|t| t.to_string_lossy().trim_end().to_string()).unwrap_or_default()
}

/// In Phosphor's context, all of it.
impl Pass {
    pub fn new(gl: &Gl) -> Result<Pass, Failed> {
        let format = gl.window_format().ok_or(Failed::Format)?;
        const SET_UP: Failed = Failed::SetUp("OpenGL: could not set up the filter");
        let signal_program = gl.program(false, SIGNAL_GLSL, c"uImage", "signal").ok_or(SET_UP)?;
        let Some(crt_program) = gl.program(true, CRT_GLSL, c"uSignal", "CRT") else {
            // SAFETY: the context is current.
            unsafe { (gl.modern.delete_program)(signal_program) };
            return Err(SET_UP);
        };
        let pictures: [u32; 3] = high_names(gl.basic.gen_textures, gl.basic.delete_textures);
        let [signal, copy, resolved] = pictures.map(|t| gl.picture(t));
        let [signal_numbers, crt_numbers, probe_buffer] = high_names(gl.modern.gen_buffers, gl.modern.delete_buffers);
        let (mut corners, mut queries) = (0, [0; TIMERS]);
        // SAFETY: the context is current, and there is room for the names.
        unsafe {
            (gl.modern.gen_vertex_arrays)(1, &mut corners);
            if let Some(timing) = &gl.timing {
                (timing.gen_queries)(TIMERS as i32, queries.as_mut_ptr());
            }
        }
        let pass = Pass {
            format,
            signal_program,
            crt_program,
            corners,
            signal,
            copy,
            resolved,
            signal_numbers,
            crt_numbers,
            probe_buffer,
            probe: None,
            size: [0; 2],
            queries,
            running: [false; TIMERS],
            frame: 0,
        };
        if !gl.shape(signal, RGBA16F, [SIGNAL_W as i32, SIGNAL_H as i32]) {
            log!("{NAME}: the signal texture can't be drawn to.");
            pass.free(gl);
            return Err(SET_UP);
        }
        Ok(pass)
    }

    /// Deletes what the game's context would keep.
    pub fn free(mut self, gl: &Gl) {
        self.drop_probe(gl);
        let textures = [self.signal, self.copy, self.resolved].map(|p| p.texture);
        let buffers = [self.signal_numbers, self.crt_numbers, self.probe_buffer];
        // SAFETY: the context is current, and nothing uses these any more.
        unsafe {
            (gl.basic.delete_textures)(textures.len() as i32, textures.as_ptr());
            (gl.modern.delete_buffers)(buffers.len() as i32, buffers.as_ptr());
            (gl.modern.delete_program)(self.signal_program);
            (gl.modern.delete_program)(self.crt_program);
        }
    }

    fn drop_probe(&mut self, gl: &Gl) {
        if let Some(fence) = self.probe.take() {
            // SAFETY: ours, used no more.
            unsafe { (gl.modern.delete_fence)(fence) };
        }
    }

    /// Draws the filter over the window. Gives what it cost a few frames ago, when known.
    pub fn draw(&mut self, gl: &Gl, size: [i32; 2]) -> Result<Option<f64>, Failed> {
        let [w, h] = size;
        if size != self.size {
            self.drop_probe(gl);
            self.size = [0; 2];
            let format = if self.format.bits > 8 { RGB10_A2 } else { RGBA8 };
            if !gl.shape(self.copy, format, size) || self.format.samples > 0 && !gl.shape(self.resolved, format, size) {
                return Err(Failed::SetUp("OpenGL: could not make the frame copy"));
            }
            self.size = size;
            log!("{NAME} window {w}x{h} ready.");
        }

        self.frame += 1;
        let slot = self.frame % TIMERS;
        let cost = self.cost(gl, slot);
        // One that isn't done keeps its place, and this frame isn't measured.
        let timing = gl.timing.as_ref().filter(|_| !self.running[slot]);
        let (basic, modern) = (&gl.basic, &gl.modern);
        // SAFETY: the context is current and has all of these objects.
        unsafe {
            if let Some(timing) = timing {
                (timing.begin_query)(TIME_ELAPSED, self.queries[slot]);
            }
            (modern.bind_framebuffer)(READ_FRAMEBUFFER, 0);
            (basic.read_buffer)(BACK);
            if self.format.samples > 0 {
                (modern.bind_framebuffer)(DRAW_FRAMEBUFFER, self.resolved.framebuffer);
                (modern.blit_framebuffer)(0, 0, w, h, 0, 0, w, h, COLOR_BUFFER_BIT, NEAREST);
                (modern.bind_framebuffer)(READ_FRAMEBUFFER, self.resolved.framebuffer);
            }
            // Turned over: row 0 is the top of the picture from here on.
            (modern.bind_framebuffer)(DRAW_FRAMEBUFFER, self.copy.framebuffer);
            (modern.blit_framebuffer)(0, 0, w, h, 0, h, w, 0, COLOR_BUFFER_BIT, NEAREST);
        }
        if game().wants_probe() {
            self.run_probe(gl);
        }

        let [width, height] = size.map(i32::cast_unsigned);
        let params = game().params(Frame { width, height, decode_srgb: true, encode_srgb: true, bits: self.format.bits });
        let step = |program, from: Picture, numbers, words: [u32; 32], [w, h]: [i32; 2]| {
            // SAFETY: as above. The numbers are copied during the call.
            unsafe {
                (basic.viewport)(0, 0, w, h);
                (modern.use_program)(program);
                (basic.bind_texture)(TEXTURE_2D, from.texture);
                (modern.bind_buffer)(UNIFORM_BUFFER, numbers);
                (modern.buffer_data)(UNIFORM_BUFFER, size_of_val(&words) as isize, words.as_ptr().cast(), STREAM_DRAW);
                (modern.bind_buffer_base)(UNIFORM_BUFFER, 0, numbers);
                (basic.draw_arrays)(TRIANGLES, 0, 3);
            }
        };
        // SAFETY: as above.
        unsafe {
            (modern.active_texture)(TEXTURE0);
            (modern.bind_vertex_array)(self.corners);
            (modern.bind_framebuffer)(FRAMEBUFFER, self.signal.framebuffer);
            let grid = params.grid.map(u32::cast_signed);
            step(self.signal_program, self.copy, self.signal_numbers, params.signal.words(), grid);
            (modern.bind_framebuffer)(FRAMEBUFFER, 0);
            (basic.draw_buffer)(BACK);
            step(self.crt_program, self.signal, self.crt_numbers, params.crt.words(), size);
            if let Some(timing) = timing {
                (timing.end_query)(TIME_ELAPSED);
                self.running[slot] = true;
            }
        }
        game().set_output(Output::Filtered);
        Ok(cost)
    }

    /// Milliseconds, once the graphics card is done.
    fn cost(&mut self, gl: &Gl, slot: usize) -> Option<f64> {
        let timing = gl.timing.as_ref().filter(|_| self.running[slot])?;
        let (query, mut done, mut nanoseconds) = (self.queries[slot], 0, 0);
        // SAFETY: the context is current, and each call gives one number.
        unsafe {
            (timing.query_int)(query, QUERY_RESULT_AVAILABLE, &mut done);
            if done == 0 {
                return None;
            }
            (timing.query_long)(query, QUERY_RESULT, &mut nanoseconds);
        }
        self.running[slot] = false;
        // Some drivers report nonsense for the first one.
        (nanoseconds < 1_000_000_000).then_some(nanoseconds as f64 / 1e6)
    }

    /// The Auto picture shape: reads the last probe if the graphics card is done with it, otherwise copies columns and
    /// rows of this frame into a buffer.
    fn run_probe(&mut self, gl: &Gl) {
        let (basic, modern) = (&gl.basic, &gl.modern);
        let [w, h] = self.size;
        let (across, down) = (w as usize, h as usize);
        let (column, row) = (down * 4, across * 4);
        let bytes = (column + row) * PROBE_LINES;
        // SAFETY: the context is current, the buffer has `bytes` bytes, and the mapping is used only while it lasts.
        unsafe {
            if let Some(fence) = self.probe {
                if !matches!((modern.ask_fence)(fence, 0, 0), FENCE_ALREADY_SIGNALED | FENCE_CONDITION_SATISFIED) {
                    return; // it is looked at again next time
                }
                self.drop_probe(gl);
                (modern.bind_buffer)(PIXEL_PACK_BUFFER, self.probe_buffer);
                let data = (modern.map_buffer)(PIXEL_PACK_BUFFER, 0, bytes as isize, MAP_READ_BIT);
                if !data.is_null() {
                    let pixels = std::slice::from_raw_parts(data, bytes).as_chunks().0;
                    let levels: Vec<u8> = pixels.iter().map(|px| level8(*px)).collect();
                    (modern.unmap_buffer)(PIXEL_PACK_BUFFER);
                    let (cols, rows) = levels.split_at(down * PROBE_LINES);
                    game().feed_probe(w as u32, h as u32, cols, rows);
                }
            } else {
                (modern.bind_framebuffer)(READ_FRAMEBUFFER, self.copy.framebuffer);
                (modern.bind_buffer)(PIXEL_PACK_BUFFER, self.probe_buffer);
                (modern.buffer_data)(PIXEL_PACK_BUFFER, bytes as isize, null(), STREAM_READ);
                (basic.pixel_store)(PACK_ALIGNMENT, 4);
                for i in 0..PROBE_LINES {
                    let [x, y] = [w, h].map(|n| probe_pos(i, n as u32) as i32);
                    // Places in the buffer, not addresses.
                    let to = |place: usize| std::ptr::without_provenance_mut(place);
                    (basic.read_pixels)(x, 0, 1, h, RGBA, UNSIGNED_BYTE, to(i * column));
                    (basic.read_pixels)(0, y, w, 1, RGBA, UNSIGNED_BYTE, to(PROBE_LINES * column + i * row));
                }
                let fence = (modern.fence)(SYNC_GPU_COMMANDS_COMPLETE, 0);
                self.probe = Some(fence).filter(|f| !f.is_null());
                game().probe_started(NAME);
            }
            (modern.bind_buffer)(PIXEL_PACK_BUFFER, 0);
        }
    }
}
