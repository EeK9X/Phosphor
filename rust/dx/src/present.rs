//! What happens at every present of a Direct3D 10, 11 or 12 game: Phosphor's note of the swap chain, the settings, HDR
//! output, and the filter.

use std::collections::BTreeMap;
use std::sync::atomic::{AtomicBool, AtomicI32, Ordering::*};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use phosphor_core::status::{Api, Hdr, Output};
use phosphor_d3d::d3d11;
use phosphor_d3d::format::Color;
use phosphor_d3d::hdr::{Kind, Pixels, SPACE_SDR, Screen, kind};
use phosphor_win::game::{HdrSettings, Retry, game};
use phosphor_win::log;
use windows::Win32::Foundation::{LPARAM, RECT, WPARAM};
use windows::Win32::Graphics::Direct3D12::{ID3D12CommandQueue, ID3D12Device};
use windows::Win32::Graphics::Dxgi::Common::{
    DXGI_COLOR_SPACE_TYPE, DXGI_FORMAT, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT,
};
use windows::Win32::Graphics::Dxgi::{
    DXGI_PRESENT, DXGI_PRESENT_DO_NOT_SEQUENCE, DXGI_PRESENT_TEST, DXGI_SWAP_CHAIN_DESC, IDXGISwapChain,
};
use windows::Win32::UI::WindowsAndMessaging::{GetClientRect, IsIconic, PostMessageW, SIZE_RESTORED, WM_SIZE};
use windows::core::{GUID, IUnknown, Interface};

use crate::d3d12::{self, Failed};
use crate::hook::Inside;
use crate::{attached, d3d10, hdr, lock, opengl, others, screen};

/// Ties a `Chain` to its swap chain.
const KEY: GUID = GUID::from_u128(0x6b1c0f4e_5a57_4d0b_9b1e_50484f535048);
/// How often to look again whether a 10-bit or float picture is HDR: Windows HDR may go on or off.
const LOOK_AGAIN: u32 = 240;
/// Requests to a game to make its swap chain anew. A few, because Windows HDR may still be switching on.
const NUDGES: u32 = 3;
const NUDGE_EVERY: Duration = Duration::from_secs(4);
/// No color space is known.
const UNKNOWN: i32 = -1;

/// The filter for a swap chain's API.
enum Pass {
    D3D12(Box<d3d12::Pass>),
    D3D11(Box<d3d11::Pass>),
    D3D10(Box<d3d10::Pass>),
}

/// What Phosphor keeps for a swap chain, as long as that lives.
struct Chain {
    /// The game's color space. `UNKNOWN` for a swap chain made before Phosphor came, until the game sets one.
    space: AtomicI32,
    /// `None`: a device Phosphor doesn't know, left alone.
    state: Option<Mutex<State>>,
}

struct State {
    pass: Pass,
    /// Direct3D 12's set-up failed: frames pass through until `retry` is ready.
    failed: bool,
    retry: Retry,
    color: Color,
    clues: Option<Clues>,
    /// Frames since `clues` were looked at.
    age: u32,
    nudges: u32,
    next_nudge: Option<Instant>,
}

/// What `color` was decided from.
#[derive(Clone, Copy, PartialEq)]
struct Clues {
    format: DXGI_FORMAT,
    hdr_on: bool,
    space: i32,
    answer: i32,
}

/// By the swap chain's address.
static CHAINS: Mutex<BTreeMap<usize, Arc<Chain>>> = Mutex::new(BTreeMap::new());

impl Pass {
    /// `queue`: the Direct3D 12 queue the swap chain was made with, if that is known.
    fn new(swap: &IDXGISwapChain, queue: Option<&ID3D12CommandQueue>) -> Option<Pass> {
        // SAFETY: each gives an object, or fails.
        unsafe {
            let device = swap.GetDevice::<ID3D12Device>().ok();
            if let Some(device) = device.or_else(|| d3d12::device_of(queue?)) {
                return d3d12::Pass::new(device, queue.cloned()).map(|p| Pass::D3D12(Box::new(p)));
            }
            let device: IUnknown = swap.GetDevice().ok()?;
            // Some runtimes hand out the queue rather than the device: the exact one, better than guessing.
            if let Ok(queue) = device.cast::<ID3D12CommandQueue>() {
                return d3d12::Pass::new(d3d12::device_of(&queue)?, Some(queue)).map(|p| Pass::D3D12(Box::new(p)));
            }
            // A Direct3D 10 device may also answer as Direct3D 11 (both run on the same driver), so 11 comes first, except
            // in tests, which run the Direct3D 10 pass under Wine that way.
            let ten = || d3d10::Pass::new(&device).map(|p| Pass::D3D10(Box::new(p)));
            let ten_first = std::env::var_os("PHOSPHOR_TEST_D3D10_FIRST").and_then(|_| ten());
            ten_first.or_else(|| d3d11::Pass::new(&device).map(|p| Pass::D3D11(Box::new(p)))).or_else(ten)
        }
    }

    fn api(&self) -> Api {
        match self {
            Pass::D3D12(_) => Api::D3D12,
            Pass::D3D11(_) => Api::D3D11,
            Pass::D3D10(_) => Api::D3D10,
        }
    }

    /// Start over at the next frame.
    fn reset(&mut self) {
        match self {
            Pass::D3D12(p) => p.reset(),
            Pass::D3D11(p) => p.reset(),
            Pass::D3D10(p) => p.reset(),
        }
    }
}

/// Phosphor's note of a swap chain, made on first sight. `fresh`: it was made after Phosphor loaded, so its color space is
/// the usual one until the game sets another.
fn chain(swap: &IDXGISwapChain, queue: Option<&ID3D12CommandQueue>, fresh: bool) -> Option<Arc<Chain>> {
    let address = swap.as_raw() as usize;
    let known = lock(&CHAINS).get(&address).cloned();
    if let Some(known) = known {
        if let (Some(queue), Some(state)) = (queue, &known.state)
            && let Pass::D3D12(pass) = &mut lock(state).pass
        {
            pass.set_queue(queue);
        }
        return Some(known);
    }
    let state = Pass::new(swap, queue).map(|pass| {
        Mutex::new(State {
            pass,
            failed: false,
            retry: Retry::default(),
            color: Color::default(),
            clues: None,
            age: 0,
            nudges: 0,
            next_nudge: None,
        })
    });
    let chain = Arc::new(Chain { space: AtomicI32::new(if fresh { SPACE_SDR } else { UNKNOWN }), state });
    lock(&CHAINS).insert(address, chain.clone());
    let attached = Arc::downgrade(&chain);
    let gone = move || {
        let mut chains = lock(&CHAINS);
        let same = chains.get(&address).is_some_and(|c| std::ptr::eq(Arc::as_ptr(c), attached.as_ptr()));
        let last = if same { chains.remove(&address) } else { None };
        drop(chains);
        drop(last); // waits for the GPU, so not with the list locked
    };
    if let Err(e) = attached::when_gone(swap, &KEY, gone) {
        static LOGGED: AtomicBool = AtomicBool::new(false);
        if !LOGGED.swap(true, Relaxed) {
            log!("Could not attach to a swap chain (0x{:08x}); it is left alone.", e.code().0);
        }
        return None;
    }
    Some(chain)
}

/// Waits until the graphics card is done with what Phosphor drew on this Direct3D 12 swap chain.
pub fn settle(swap: usize) {
    let chain = lock(&CHAINS).get(&swap).cloned();
    if let Some(state) = chain.as_ref().and_then(|c| c.state.as_ref())
        && let Pass::D3D12(pass) = &lock(state).pass
    {
        pass.wait_idle();
    }
}

/// The game set its swap chain's color space. The next present takes it from there.
pub fn color_space(swap: &IDXGISwapChain, space: DXGI_COLOR_SPACE_TYPE) {
    if let Some(chain) = chain(swap, None, false) {
        chain.space.store(space.0, Relaxed);
    }
}

/// The game made a swap chain. In Direct3D 12 `device` is the queue it presents on.
pub fn new_swap_chain(device: &IUnknown, swap: &IDXGISwapChain) {
    if others::stand_aside() {
        return;
    }
    let queue = device.cast::<ID3D12CommandQueue>().ok();
    let Some(chain) = chain(swap, queue.as_ref(), true) else { return };
    let Some(api) = chain.state.as_ref().map(|s| lock(s).pass.api()) else { return };
    if api != Api::D3D10 && game().hdr().on && hdr::install(swap, api == Api::D3D12) {
        hdr::on_new_swap_chain(swap);
    }
}

/// Before every present of the game's.
pub fn on_present(swap: &IDXGISwapChain, flags: DXGI_PRESENT) {
    if flags.0 & (DXGI_PRESENT_TEST.0 | DXGI_PRESENT_DO_NOT_SEQUENCE.0) != 0 || opengl::recently_presented() {
        return;
    }
    let aside = others::stand_aside();
    if aside && !hdr::converted(swap) {
        return;
    }
    let _inside = Inside::enter();
    let Some(chain) = chain(swap, None, false) else { return };
    let Some(state) = &chain.state else { return };
    lock(state).present(swap, &chain.space, aside);
}

impl State {
    fn present(&mut self, swap: &IDXGISwapChain, space: &AtomicI32, aside: bool) {
        let game = game();
        let api = self.pass.api();
        game.before_frame(api);
        if self.failed && self.retry.ready() {
            self.failed = false;
            self.pass.reset();
        }
        let can_hdr = api != Api::D3D10;
        let settings = game.hdr();
        if can_hdr && settings.on {
            hdr::install(swap, api == Api::D3D12);
        }
        let converted = can_hdr && hdr::converted(swap);
        // SAFETY: gives a structure.
        let desc = unsafe { swap.GetDesc() }.ok();
        if let Some(desc) = &desc {
            self.look_at_colors(desc, space, settings, can_hdr);
        }
        let hdr = match (settings.on, converted, self.color.kind) {
            (false, ..) => Hdr::Off,
            (_, true, _) => Hdr::Active,
            _ if !can_hdr => Hdr::Unsupported,
            (.., Kind::Hdr10 | Kind::ScRgb) => Hdr::Game,
            (.., Kind::Ask) => Hdr::Ask,
            _ if desc.as_ref().is_some_and(hdr::can_convert) => Hdr::Waiting,
            _ => Hdr::NotThisGame,
        };
        game.set_hdr(hdr);
        if !settings.on {
            self.nudges = 0;
        }
        if let (Hdr::Waiting, Some(desc)) = (hdr, &desc) {
            self.nudge(desc);
        }
        self.draw(swap, converted, !aside && game.enabled());
    }

    /// Decides what the game's picture holds when something that depends on changed. The pass starts over when the answer
    /// is another one.
    fn look_at_colors(&mut self, desc: &DXGI_SWAP_CHAIN_DESC, space: &AtomicI32, settings: HdrSettings, can_hdr: bool) {
        self.color.white = settings.white;
        let format = desc.BufferDesc.Format;
        let pixels = match format {
            DXGI_FORMAT_R10G10B10A2_UNORM => Pixels::TenBit,
            DXGI_FORMAT_R16G16B16A16_FLOAT => Pixels::Float,
            _ => Pixels::EightBit,
        };
        // An 8-bit picture is SDR: from here on the color space is known, because a game that turns its HDR on sets another
        // one. Not a 10-bit one while Windows HDR is off: the game may have set HDR10 before Phosphor came.
        if pixels == Pixels::EightBit {
            let _ = space.compare_exchange(UNKNOWN, SPACE_SDR, Relaxed, Relaxed);
        }
        let space = space.load(Relaxed);
        let clues = Some(Clues { format, hdr_on: settings.on, space, answer: settings.answer });
        self.age += 1;
        if self.clues == clues && (pixels == Pixels::EightBit || self.age < LOOK_AGAIN) {
            return;
        }
        (self.clues, self.age) = (clues, 0);
        let (screen, on_hdr) =
            if pixels == Pixels::EightBit { (Screen::default(), false) } else { screen::hdr_now(desc.OutputWindow) };
        self.color.peak = screen.peak;
        let kind = kind(pixels, Some(space).filter(|s| *s != UNKNOWN), on_hdr, settings.answer);
        let filter = settings.on && can_hdr;
        if (kind, filter) == (self.color.kind, self.color.filter_hdr) {
            return;
        }
        match kind {
            Kind::Hdr10 | Kind::ScRgb => log!(
                "The game runs in its own HDR ({}); {} (display peak {:.0} nits).",
                if kind == Kind::Hdr10 { "HDR10" } else { "scRGB" },
                if filter { "filtered" } else { "not filtered" },
                screen.peak
            ),
            Kind::Ask => log!(
                "A 10-bit picture on an HDR screen: HDR10 or SDR can't be told apart; not filtered until the user says which."
            ),
            _ => {}
        }
        (self.color.kind, self.color.filter_hdr) = (kind, filter);
        self.pass.reset();
    }

    /// Most games resize their swap chain when Windows says that the window's size changed. The same size is enough for HDR
    /// output to start, without Alt+Enter.
    fn nudge(&mut self, desc: &DXGI_SWAP_CHAIN_DESC) {
        let now = Instant::now();
        if self.nudges >= NUDGES || self.next_nudge.is_some_and(|at| now < at) {
            return;
        }
        self.nudges += 1;
        self.next_nudge = Some(now + NUDGE_EVERY);
        let window = desc.OutputWindow;
        let mut r = RECT::default();
        // SAFETY: Windows checks the window; the message only has numbers in it.
        unsafe {
            // Never while minimized.
            if IsIconic(window).as_bool() || GetClientRect(window, &mut r).is_err() || r.right <= 0 || r.bottom <= 0 {
                return;
            }
            let size = (r.bottom & 0xffff) << 16 | (r.right & 0xffff);
            let _ = PostMessageW(Some(window), WM_SIZE, WPARAM(SIZE_RESTORED as usize), LPARAM(size as isize));
        }
        log!("HDR output: asked the game to resize its swap chain ({}).", self.nudges);
    }

    /// Filters the frame, or with `on` false passes it through, and reports it. A converted swap chain shows only what
    /// Phosphor draws into it.
    fn draw(&mut self, swap: &IDXGISwapChain, converted: bool, on: bool) {
        let game = game();
        let State { pass, color, .. } = self;
        let drawn = match pass {
            Pass::D3D10(pass) if on => return pass.draw(swap, color),
            Pass::D3D11(pass) if on => {
                let to = if converted { hdr::target11(swap) } else { None };
                return pass.draw(swap, color, to.as_ref());
            }
            Pass::D3D10(_) => Ok(None),
            Pass::D3D11(pass) => {
                if let Some(to) = converted.then(|| hdr::target11(swap)).flatten() {
                    pass.pass_through(&to);
                }
                Ok(None)
            }
            Pass::D3D12(pass) => draw12(pass, swap, color, converted, on && !self.failed),
        };
        match drawn {
            Ok(Some(gpu_ms)) => {
                game.set_output(Output::Filtered);
                return game.after_frame(true, gpu_ms);
            }
            // Said once until the next try, though a converted swap chain's picture is still drawn meanwhile.
            Err(Failed::SetUp(what)) if !self.failed => {
                self.failed = true;
                self.retry.failed(what);
            }
            Ok(None) | Err(_) => {}
        }
        game.after_frame(false, None);
    }
}

/// `Some`: the frame was filtered, with what an earlier one cost.
fn draw12(
    pass: &mut d3d12::Pass,
    swap: &IDXGISwapChain,
    color: &Color,
    converted: bool,
    on: bool,
) -> Result<Option<Option<f64>>, Failed> {
    if !(on || converted) || !pass.ready()? {
        return Ok(None);
    }
    let index = d3d12::back_buffer(swap).ok_or(Failed::Frame)?;
    let to = if converted { hdr::target12(swap, index) } else { None };
    let filtered = if on { pass.filter(swap, index, color, to.as_ref()).map(Some) } else { Ok(None) };
    // Never leave an HDR swap chain's picture empty.
    if let (Ok(None) | Err(_), Some(to)) = (&filtered, &to) {
        let copied = pass.pass_through(swap, index, color, to);
        if filtered.is_ok() {
            return copied.map(|()| None);
        }
    }
    filtered
}
