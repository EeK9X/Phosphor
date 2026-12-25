//! OpenGL games. Hooks `wglSwapBuffers`, which Windows' `SwapBuffers` goes through too. The filter runs in an OpenGL
//! context of its own that shares objects with the game's, so nothing the game has set is touched:
//! 1. A fence in the game's context marks the end of its frame, and Phosphor's context waits for it.
//! 2. The filter draws over the back buffer (`pass`).
//! 3. A second fence makes the game's context wait for that before the swap goes ahead.
//!
//! The graphics card does the waiting, not the game's thread. Phosphor's context is current only inside the hook.

mod functions;
mod pass;

use std::ffi::c_void;
use std::ptr::null_mut;
use std::sync::atomic::{AtomicU64, Ordering::Relaxed};
use std::sync::{Arc, Mutex};

use phosphor_core::status::{Api, Output};
use phosphor_win::game::{Retry, game};
use phosphor_win::{guard, log};
use windows::Win32::Foundation::{HWND, RECT};
use windows::Win32::Graphics::Gdi::{GetDC, HDC, ReleaseDC, WindowFromDC};
use windows::Win32::System::SystemInformation::GetTickCount64;
use windows::Win32::UI::WindowsAndMessaging::{GetClientRect, IsWindow};
use windows::core::BOOL;

use crate::d3d9::lock_if_free;
use crate::hook::{Hook, Inside};
use crate::{lock, others};
use functions::{CONTEXT_3_3, Context, Gl, SWAP_MAIN_PLANE, SYNC_GPU_COMMANDS_COMPLETE, TIMEOUT_IGNORED};
use pass::{Failed, Pass};

const NAME: &str = "OpenGL";

/// Phosphor in one window.
struct Target {
    window: HWND,
    /// Phosphor's context and the game's that it shares with, null: none yet.
    ours: Context,
    game: Context,
    pass: Option<Pass>,
    /// The window's format isn't filtered.
    unsupported: bool,
    failed: bool,
    retry: Retry,
}
// SAFETY: a context may be used by any thread, one at a time, which the lock around each target sees to.
unsafe impl Send for Target {}

/// By window number, which can be read while another thread draws.
static TARGETS: Mutex<Vec<(usize, Arc<Mutex<Target>>)>> = Mutex::new(Vec::new());

/// When a picture last went through here, in Windows' milliseconds; 0 is never.
static LAST_SWAP: AtomicU64 = AtomicU64::new(0);

fn now() -> u64 {
    // SAFETY: gives a number.
    unsafe { GetTickCount64() }
}

/// An OpenGL picture went through the filter in the last second. Some drivers present OpenGL through a DXGI swap chain
/// underneath, which is then left alone.
pub fn recently_presented() -> bool {
    let last = LAST_SWAP.load(Relaxed);
    last != 0 && now() - last < 1000
}

fn is_window(window: HWND) -> bool {
    // SAFETY: only asks whether this is a window.
    unsafe { IsWindow(Some(window)) }.as_bool()
}

/// Runs `run` with another context current, then puts the thread's own back. `None` if that one can't be used here.
fn within<T>(gl: &Gl, dc: HDC, context: Context, run: impl FnOnce() -> T) -> Option<T> {
    let make_current = gl.basic.make_current;
    // SAFETY: the game's context and picture go back to where they were, also after a panic.
    unsafe {
        let (own, own_dc) = ((gl.basic.current_context)(), (gl.basic.current_dc)());
        let done = make_current(dc, context).as_bool().then(|| guard(NAME, None, || Some(run()))).flatten();
        let _ = make_current(own_dc, own);
        done
    }
}

impl Target {
    fn new(window: HWND) -> Target {
        Target {
            window,
            ours: null_mut(),
            game: null_mut(),
            pass: None,
            unsupported: false,
            failed: false,
            retry: Retry::default(),
        }
    }

    /// Makes Phosphor's context next to the game's. The two share objects, so that they can exchange fences.
    fn make_context(&mut self, gl: &Gl, dc: HDC, game: Context) -> bool {
        // SAFETY: `game` is current, and the list of attributes ends in a zero.
        unsafe {
            if let Some(create) = gl.create_context {
                self.ours = create(dc, game, CONTEXT_3_3.as_ptr());
            }
            if self.ours.is_null() {
                self.ours = (gl.basic.create_context)(dc);
                if !self.ours.is_null() && !(gl.basic.share_lists)(game, self.ours).as_bool() {
                    let _ = (gl.basic.delete_context)(self.ours);
                    self.ours = null_mut();
                }
            }
        }
        self.game = game;
        !self.ours.is_null()
    }

    /// Frees all of it. The next swap starts over.
    fn clear(&mut self, gl: &Gl, dc: HDC) {
        if self.ours.is_null() {
            return;
        }
        if let Some(pass) = self.pass.take() {
            within(gl, dc, self.ours, || {
                pass.free(gl);
                // SAFETY: a context is current.
                unsafe { (gl.basic.flush)() };
            });
        }
        // SAFETY: ours, and current nowhere.
        let _ = unsafe { (gl.basic.delete_context)(self.ours) };
        *self = Target::new(self.window);
    }

    /// The same without the window's drawing context at hand.
    fn clear_anywhere(&mut self, gl: &Gl) {
        // SAFETY: gives a drawing context or null, which then makes no context current; it goes back.
        unsafe {
            let window = Some(self.window).filter(|w| is_window(*w));
            let dc = window.map_or_else(HDC::default, |w| GetDC(Some(w)));
            self.clear(gl, dc);
            if !dc.is_invalid() {
                ReleaseDC(window, dc);
            }
        }
    }

    /// Draws the filter. `None` when nothing was drawn, otherwise what it cost a few frames ago, when known.
    fn draw(&mut self, gl: &Gl, dc: HDC, game_context: Context, size: [i32; 2]) -> Option<Option<f64>> {
        if self.game != game_context {
            self.clear(gl, dc); // emulators make a new context when they reset
        }
        if self.failed {
            self.failed = !self.retry.ready();
        }
        if self.failed {
            return None;
        }
        if self.unsupported {
            game().set_output(Output::NotSupported);
            return None;
        }
        if self.ours.is_null() && !self.make_context(gl, dc, game_context) {
            self.failed = true;
            self.retry.failed("OpenGL: could not make a context next to the game's");
            return None;
        }
        // SAFETY: the game's context is current. Each fence is made in one context and waited for in the other.
        let (drawn, ours_done) = unsafe {
            let game_done = (gl.modern.fence)(SYNC_GPU_COMMANDS_COMPLETE, 0);
            (gl.basic.flush)();
            let drawn = within(gl, dc, self.ours, || {
                (gl.modern.wait_fence)(game_done, 0, TIMEOUT_IGNORED);
                let pass = match self.pass.take() {
                    Some(pass) => Ok(pass),
                    None => Pass::new(gl),
                };
                let drawn = pass.and_then(|pass| self.pass.insert(pass).draw(gl, size));
                let fence = drawn.is_ok().then(|| (gl.modern.fence)(SYNC_GPU_COMMANDS_COMPLETE, 0));
                (gl.basic.flush)();
                (drawn, fence)
            });
            (gl.modern.delete_fence)(game_done);
            drawn.unwrap_or((Err(Failed::SetUp("OpenGL: could not draw in the filter's context")), None))
        };
        if let Some(fence) = ours_done {
            // SAFETY: the game's context is current again.
            unsafe {
                (gl.modern.wait_fence)(fence, 0, TIMEOUT_IGNORED);
                (gl.modern.delete_fence)(fence);
            }
        }
        match drawn {
            Ok(cost) => {
                self.retry = Retry::default(); // it works: a later failure gets all its tries
                Some(cost)
            }
            Err(Failed::Format) => {
                self.unsupported = true;
                game().set_output(Output::NotSupported);
                None
            }
            Err(Failed::SetUp(what)) => {
                self.failed = true;
                self.retry.failed(what);
                None
            }
        }
    }
}

fn target(gl: &Gl, window: HWND) -> Arc<Mutex<Target>> {
    let mut targets = lock(&TARGETS);
    if let Some((_, known)) = targets.iter().find(|t| t.0 == window.0 as usize) {
        return known.clone();
    }
    // A new window is the time to free what closed ones left.
    let closed: Vec<_> = targets.extract_if(.., |t| !is_window(HWND(t.0 as *mut c_void))).collect();
    let new = Arc::new(Mutex::new(Target::new(window)));
    targets.push((window.0 as usize, new.clone()));
    drop(targets);
    for (_, target) in closed {
        lock(&target).clear_anywhere(gl);
    }
    new
}

fn on_swap(dc: HDC) {
    if others::stand_aside() {
        return;
    }
    LAST_SWAP.store(now(), Relaxed);
    let Some(basic) = functions::basic() else { return };
    let mut area = RECT::default();
    // SAFETY: `area` outlives the call; the others only ask.
    let (context, window) = unsafe {
        let window = WindowFromDC(dc);
        if window.is_invalid() || GetClientRect(window, &mut area).is_err() {
            return;
        }
        ((basic.current_context)(), window)
    };
    // Without a context of the game's there is nothing to share with.
    if context.is_null() || area.right <= 0 || area.bottom <= 0 {
        return;
    }
    game().before_frame(Api::OpenGl);
    let drawn = game().enabled().then(|| functions::all(context)).flatten().and_then(|gl| {
        // Our own calls are not the game's.
        let _inside = Inside::enter();
        lock(&target(gl, window)).draw(gl, dc, context, [area.right, area.bottom])
    });
    game().after_frame(drawn.is_some(), drawn.flatten());
}

/// The game is about to delete a context: what shares with it goes too. Windows may give the next one the same number.
fn on_delete(context: Context) {
    // Not before the filter has drawn: the functions may not be known.
    let Some(gl) = functions::known() else { return };
    let _inside = Inside::enter();
    let Some(targets) = lock_if_free(&TARGETS).map(|t| t.clone()) else { return };
    for (_, target) in targets {
        if let Some(mut target) = lock_if_free(&target)
            && target.game == context
        {
            target.clear_anywhere(gl);
        }
    }
}

static SWAP: Hook<1> = Hook::new("wglSwapBuffers");
static SWAP_LAYER: Hook<1> = Hook::new("wglSwapLayerBuffers");
static DELETE: Hook<1> = Hook::new("wglDeleteContext");

type Swap = unsafe extern "system" fn(HDC) -> BOOL;
type SwapLayer = unsafe extern "system" fn(HDC, u32) -> BOOL;
type Delete = unsafe extern "system" fn(Context) -> BOOL;

unsafe extern "system" fn swap(dc: HDC) -> BOOL {
    if !Inside::now() {
        guard(NAME, (), || on_swap(dc));
    }
    let _inside = Inside::enter();
    // SAFETY: the game's own call, with its own arguments.
    unsafe { SWAP.original::<Swap>(0)(dc) }
}

unsafe extern "system" fn swap_layer(dc: HDC, planes: u32) -> BOOL {
    if !Inside::now() && planes & SWAP_MAIN_PLANE != 0 {
        guard(NAME, (), || on_swap(dc));
    }
    let _inside = Inside::enter();
    // SAFETY: the game's own call, with its own arguments.
    unsafe { SWAP_LAYER.original::<SwapLayer>(0)(dc, planes) }
}

unsafe extern "system" fn delete(context: Context) -> BOOL {
    if !Inside::now() && !context.is_null() {
        guard(NAME, (), || on_delete(context));
    }
    // SAFETY: the game's own call, with its own arguments.
    unsafe { DELETE.original::<Delete>(0)(context) }
}

/// Hooks how OpenGL presents, once opengl32.dll is in the game.
pub fn install() -> bool {
    let Some(basic) = functions::basic() else {
        log!("{NAME}: opengl32.dll is missing functions; the filter stays off.");
        return false;
    };
    // SAFETY: each function is the one its hook is for, and the detours have its type.
    unsafe {
        let hooked = SWAP.add(basic.swap_buffers as _, [swap as Swap as *const c_void]);
        if hooked {
            SWAP_LAYER.add(basic.swap_layer_buffers as _, [swap_layer as SwapLayer as _]);
            DELETE.add(basic.delete_context as _, [delete as Delete as _]);
        }
        hooked
    }
}
