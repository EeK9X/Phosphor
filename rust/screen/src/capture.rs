//! Copies the screen, filters the copy and shows it in the overlay window, on a thread of its own.

use std::os::windows::io::AsRawHandle;
use std::sync::atomic::{AtomicBool, Ordering::Relaxed};
use std::sync::{Arc, Once};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};

use phosphor_core::params::{Frame, Params};
use phosphor_core::status::Api;
use phosphor_d3d::d3d11::Pass;
use phosphor_d3d::format::Color;
use phosphor_win::game::game;
use phosphor_win::log;
use windows::Win32::Foundation::{E_FAIL, HANDLE, HWND, LPARAM, WAIT_OBJECT_0, WPARAM};
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::DirectComposition::{IDCompositionDevice, IDCompositionTarget, IDCompositionVisual};
use windows::Win32::Graphics::Dxgi::Common::{
    DXGI_ALPHA_MODE_IGNORE, DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SAMPLE_DESC,
};
use windows::Win32::Graphics::Dxgi::{
    DXGI_PRESENT, DXGI_SWAP_CHAIN_DESC1, DXGI_SWAP_EFFECT_DISCARD, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL,
    DXGI_USAGE_RENDER_TARGET_OUTPUT, IDXGIAdapter1, IDXGIDevice, IDXGIFactory2, IDXGIOutput, IDXGIOutput6, IDXGISwapChain,
    IDXGISwapChain1,
};
use windows::Win32::Graphics::Gdi::HMONITOR;
use windows::Win32::UI::WindowsAndMessaging::{
    MSG, MsgWaitForMultipleObjects, PM_NOREMOVE, PM_QS_SENDMESSAGE, PeekMessageW, PostMessageW, QS_SENDMESSAGE,
};
use windows::core::{Interface, Result, init_mta};

use crate::checks::{BlankCheck, ChangeCheck, texture};
use crate::copy::{self, ScreenCopy};
use crate::system::{self, Event};
use crate::target::{Target, class_name, front_window, process_of};
use crate::testing::{self, TestFiles};
use crate::{WM_ENDED, WM_LOOK, WM_PROTECTED, WM_SHOW};

/// Why a copy ended by itself.
#[derive(Clone, Copy, PartialEq, Debug)]
#[repr(usize)]
pub enum End {
    /// This Windows can't copy a screen.
    Unsupported = 1,
    /// It worked and then stopped: the graphics driver restarted, or the screen changed.
    Lost,
    NotStarted,
}
impl End {
    pub fn from_number(n: usize) -> End {
        [End::Unsupported, End::Lost].into_iter().find(|e| *e as usize == n).unwrap_or(End::NotStarted)
    }
}

/// The app's window and the two of this program that the thread uses. Windows takes messages and pictures for a window from
/// any thread.
#[derive(Clone, Copy)]
struct Job {
    /// Goes with every message, so one from a copy that has ended is told apart.
    id: isize,
    main: HWND,
    overlay: HWND,
    target: Target,
    is_game: bool,
}
// SAFETY: window and monitor handles are numbers that every thread may use.
unsafe impl Send for Job {}

impl Job {
    fn tell(&self, message: u32, what: usize) {
        // SAFETY: posts two numbers.
        let _ = unsafe { PostMessageW(Some(self.main), message, WPARAM(what), LPARAM(self.id)) };
    }
    fn size(&self) -> (u32, u32) {
        let r = &self.target.screen;
        ((r.right - r.left).max(1).cast_unsigned(), (r.bottom - r.top).max(1).cast_unsigned())
    }
}

/// A running copy. It ends when this is dropped, or by itself with `WM_ENDED`.
pub struct Capture {
    pub id: isize,
    pub target: Target,
    pub started: Instant,
    stop: Arc<AtomicBool>,
    wake: Arc<Event>,
    thread: Option<JoinHandle<()>>,
}

impl Capture {
    pub fn start(id: isize, main: HWND, overlay: HWND, target: Target, is_game: bool) -> Result<Capture> {
        let stop = Arc::new(AtomicBool::new(false));
        let wake = Arc::new(Event::new()?);
        let job = Job { id, main, overlay, target, is_game };
        let (stop2, wake2) = (stop.clone(), wake.clone());
        let thread = std::thread::Builder::new().spawn(move || thread(job, &stop2, &wake2)).map_err(|_| E_FAIL)?;
        Ok(Capture { id, target, started: Instant::now(), stop, wake, thread: Some(thread) })
    }
}

impl Drop for Capture {
    fn drop(&mut self) {
        self.stop.store(true, Relaxed);
        self.wake.set();
        let Some(thread) = self.thread.take() else { return };
        // The thread may send the overlay window a message while it lets go of it, so those are answered meanwhile.
        let handle = [HANDLE(thread.as_raw_handle())];
        let mut msg = MSG::default();
        // SAFETY: the handle is open until `join`, and `msg` outlives the calls. No posted message is taken.
        unsafe {
            while MsgWaitForMultipleObjects(Some(&handle), false, u32::MAX, QS_SENDMESSAGE).0 == WAIT_OBJECT_0.0 + 1 {
                let _ = PeekMessageW(&mut msg, None, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
            }
        }
        let _ = thread.join();
    }
}

fn thread(job: Job, stop: &AtomicBool, wake: &Arc<Event>) {
    // For the rest of the program, not for this thread: the `windows` crate keeps the makers of Windows' objects between
    // copies, and they are gone once the last thread that uses COM ends.
    static COM: Once = Once::new();
    COM.call_once(|| {
        let _ = init_mta(); // without it the copy itself fails, and says so
    });
    let end = run(&job, stop, wake);
    game().set_shortcut_process(0);
    if let Err(end) = end {
        job.tell(WM_ENDED, end as usize);
    }
}

/// The graphics card and output that show a monitor.
fn find_output(monitor: HMONITOR) -> Option<(IDXGIAdapter1, IDXGIOutput)> {
    let factory = system::dxgi_factory().ok()?;
    // SAFETY: each call gives an object or fails, which ends the list.
    (0..).map_while(|i| unsafe { factory.EnumAdapters1(i) }.ok()).find_map(|adapter| {
        let output = (0..)
            .map_while(|i| unsafe { adapter.EnumOutputs(i) }.ok())
            .find(|o| unsafe { o.GetDesc() }.is_ok_and(|d| d.Monitor == monitor))?;
        Some((adapter, output))
    })
}

fn is_hdr(output: &IDXGIOutput) -> bool {
    // SAFETY: gives a structure.
    let desc = output.cast::<IDXGIOutput6>().and_then(|o| unsafe { o.GetDesc1() });
    desc.is_ok_and(|d| d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020)
}

/// The overlay's picture. The parts of DirectComposition keep it on the window for as long as they live.
struct Shown {
    swap: IDXGISwapChain1,
    _composition: Option<(IDCompositionVisual, IDCompositionTarget, IDCompositionDevice)>,
}

fn show_in(overlay: HWND, device: &ID3D11Device, width: u32, height: u32) -> Result<Shown> {
    let dxgi: IDXGIDevice = device.cast()?;
    // SAFETY: a device has an adapter, which has a factory.
    let factory: IDXGIFactory2 = unsafe { dxgi.GetAdapter()?.GetParent()? };
    let mut desc = DXGI_SWAP_CHAIN_DESC1 {
        Width: width,
        Height: height,
        Format: DXGI_FORMAT_B8G8R8A8_UNORM,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        BufferUsage: DXGI_USAGE_RENDER_TARGET_OUTPUT,
        BufferCount: 2,
        SwapEffect: DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL,
        AlphaMode: DXGI_ALPHA_MODE_IGNORE,
        ..Default::default()
    };
    // Through DirectComposition, so the window can let clicks through and stay out of screen copies.
    // SAFETY: everything the calls point to outlives them, and the window outlives this thread.
    let composed = || unsafe {
        let swap = factory.CreateSwapChainForComposition(device, &desc, None)?;
        let composition = system::composition(&dxgi)?;
        let target = composition.CreateTargetForHwnd(overlay, true)?;
        let visual = composition.CreateVisual()?;
        visual.SetContent(&swap)?;
        target.SetRoot(&visual)?;
        composition.Commit()?;
        Result::Ok(Shown { swap, _composition: Some((visual, target, composition)) })
    };
    composed().or_else(|_| {
        // No DirectComposition (Wine): a plain window swap chain.
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        desc.BufferCount = 1;
        // SAFETY: as above.
        let swap = unsafe { factory.CreateSwapChainForHwnd(device, overlay, &desc, None, None) }?;
        Ok(Shown { swap, _composition: None })
    })
}

/// The look the pass draws with. The frame counter, which only moves the noise, is left out.
fn look(width: u32, height: u32) -> Params {
    let mut p = game().params(Frame { width, height, decode_srgb: true, encode_srgb: true, bits: 8 });
    p.signal.frame = 0;
    p
}

fn run(job: &Job, stop: &AtomicBool, wake: &Arc<Event>) -> std::result::Result<(), End> {
    let (width, height) = job.size();
    let failed = |what: &'static str| {
        move |e: windows::core::Error| {
            log!("Screen copy: {what} (0x{:08x}).", e.code().0);
            End::NotStarted
        }
    };
    let card = testing::card();
    if card.is_none() {
        copy::supported().map_err(|e| {
            log!("Screen copy: Windows can't copy this screen (0x{:08x}; Windows 10 1903 or later needed).", e.code().0);
            End::Unsupported
        })?;
    }
    let output = find_output(job.target.monitor);
    if output.as_ref().is_some_and(|(_, o)| is_hdr(o)) {
        log!("Screen copy: Windows HDR is on for this screen (the app's picture comes as SDR).");
    }
    let (device, context) =
        system::d3d11_device(output.as_ref().map(|(adapter, _)| adapter)).map_err(failed("no Direct3D 11 device"))?;
    let copy = match card {
        Some(_) => None,
        None => Some(ScreenCopy::start(&device, job.target.monitor, wake).map_err(failed("Windows can't copy this screen now"))?),
    };
    // The test card goes through the change check only when it holds still.
    let change = if card.is_none_or(|c| c.still) { ChangeCheck::new(&device, width, height) } else { None };
    let shown = show_in(job.overlay, &device, width, height).map_err(failed("no swap chain"))?;
    let pass = device.cast().ok().and_then(|d| Pass::new(&d)).ok_or(End::NotStarted)?;
    let swap = shown.swap.cast::<IDXGISwapChain>().map_err(failed("no swap chain"))?;

    let from = if card.is_some() { "test card" } else { "screen copy" };
    let of = copy.as_ref().map_or(Default::default(), |c| c.size);
    let skips = if change.is_some() { "unchanged pictures skipped" } else { "every picture filtered: no compute shaders" };
    let class = class_name(job.target.window);
    log!("Screen copy started: {width}x{height}, {from} (window class {class}, copy {}x{}; {skips}).", of.Width, of.Height);
    // The app has the keyboard, never this program.
    game().set_shortcut_process(process_of(job.target.window));
    Loop {
        job,
        width,
        height,
        device,
        context,
        copy,
        change,
        blank: BlankCheck::default(),
        card: None,
        swap,
        pass,
        files: TestFiles::new(),
        drawn: 0,
        copied: 0,
        unchanged: 0,
        looks: 0,
        pending: false,
        last_look: Params::default(),
        aside: false,
        told: false,
        visible: false,
        asked: false,
        started: Instant::now(),
        summary: false,
        _shown: shown,
    }
    .run(stop, wake)
}

/// One copy at work. The fields go in this order: what uses the device before the device.
struct Loop<'a> {
    job: &'a Job,
    width: u32,
    height: u32,
    copy: Option<ScreenCopy>,
    change: Option<ChangeCheck>,
    blank: BlankCheck,
    /// The test card (tests).
    card: Option<ID3D11Texture2D>,
    pass: Pass,
    swap: IDXGISwapChain,
    _shown: Shown,
    context: ID3D11DeviceContext,
    device: ID3D11Device,
    files: TestFiles,
    drawn: u64,
    copied: u64,
    unchanged: u64,
    looks: u64,
    /// The back buffer holds a copy that isn't drawn yet: the filter was off, or aside, when it came.
    pending: bool,
    /// Of the last drawn picture.
    last_look: Params,
    aside: bool,
    /// The notice about a black picture was shown.
    told: bool,
    visible: bool,
    /// The main thread was asked to look at the window in front.
    asked: bool,
    started: Instant,
    /// One line in the log after 10 s: is the copy keeping up?
    summary: bool,
}

impl Loop<'_> {
    fn run(mut self, stop: &AtomicBool, wake: &Event) -> std::result::Result<(), End> {
        while !stop.load(Relaxed) {
            // Until Windows has a new picture, or 50 ms for the shortcuts, the app's changes and the black check.
            wake.wait(if testing::card().is_some() { 16 } else { 50 });
            if stop.load(Relaxed) {
                break;
            }
            let now = front_window() == Some(self.job.target.window);
            if !now && !self.asked {
                self.job.tell(WM_LOOK, 0); // also when Windows doesn't say that another window came to the front
            }
            self.asked = !now;
            if let Err(e) = self.step() {
                // SAFETY: gives an error number.
                let why = unsafe { self.device.GetDeviceRemovedReason() };
                let code = why.err().unwrap_or(e).code().0;
                log!("Screen copy: the copy stopped (0x{code:08x}); it starts again by itself.");
                return Err(End::Lost);
            }
        }
        Ok(())
    }

    fn back_buffer(&self) -> Result<ID3D11Texture2D> {
        // SAFETY: the swap chain has a first buffer.
        unsafe { self.swap.GetBuffer(0) }
    }

    /// Puts a new picture of the whole screen into the back buffer, unless it is the same as the one before (the overlay
    /// changed, or a paused video): then there is nothing to do.
    fn take(&mut self, from: &ID3D11Texture2D) -> Result<bool> {
        let all = D3D11_BOX { left: 0, top: 0, front: 0, right: self.width, bottom: self.height, back: 1 };
        if self.change.as_mut().is_some_and(|c| !c.take(&self.context, from, &all)) {
            self.unchanged += 1;
            return Ok(false);
        }
        let back = self.back_buffer()?;
        // SAFETY: both hold at least `width` x `height` pixels of the same format.
        unsafe { self.context.CopySubresourceRegion(&back, 0, 0, 0, 0, from, 0, Some(&all)) };
        self.blank.push(&self.device, &self.context, &back, self.width, self.height);
        Ok(true)
    }

    fn take_card(&mut self, card: &testing::TestCard) -> Result<bool> {
        if testing::loses_copy(self.copied) {
            return Err(E_FAIL.into());
        }
        if self.card.is_none() {
            self.card = texture(&self.device, self.width, self.height, false);
        }
        let to = self.card.clone().ok_or(E_FAIL)?;
        card.draw(&self.context, &to, self.width, self.height, self.copied);
        self.take(&to)
    }

    fn take_copy(&mut self) -> Result<bool> {
        let Some(picture) = self.copy.as_mut().map(ScreenCopy::next).transpose()?.flatten() else { return Ok(false) };
        let mut desc = D3D11_TEXTURE2D_DESC::default();
        // SAFETY: Direct3D fills it in.
        unsafe { picture.texture.GetDesc(&mut desc) };
        let size = picture.size;
        // Only whole pictures of the screen: another size means that its resolution changed, and the copy starts anew.
        let fits = (size.Width.cast_unsigned(), size.Height.cast_unsigned()) == (self.width, self.height)
            && desc.Width >= self.width
            && desc.Height >= self.height
            && desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
        if !fits {
            log!(
                "Screen copy: a picture of the screen doesn't fit (content {}x{}, texture {}x{}, format {}).",
                size.Width,
                size.Height,
                desc.Width,
                desc.Height,
                desc.Format.0
            );
            return Err(E_FAIL.into());
        }
        self.take(&picture.texture)
    }

    fn step(&mut self) -> Result<()> {
        // SAFETY: fails when the graphics driver restarted. Without new pictures nothing else would say so.
        unsafe { self.device.GetDeviceRemovedReason()? };
        let fresh = match testing::card() {
            Some(card) => self.take_card(card)?,
            None => self.take_copy()?,
        };
        self.blank.poll(&self.context);
        game().before_frame(Api::D3D11); // shortcuts work on a still picture too
        if fresh {
            self.copied += 1;
            self.pending = true;
        }
        self.watch_black();
        let on = game().enabled() && !self.aside;
        let look = look(self.width, self.height);
        // A new look (the app, a shortcut) over a still picture: the newest copy is drawn again with it.
        if self.drawn > 0
            && !self.pending
            && on
            && look != self.last_look
            && let Some(newest) = self.change.as_ref().and_then(ChangeCheck::newest)
        {
            // SAFETY: both are `width` x `height` pixels of the same format.
            unsafe { self.context.CopyResource(&self.back_buffer()?, newest) };
            self.pending = true;
        }
        // The newest copy is drawn when it comes, or when the filter comes back on (Ctrl+F10, the end of a black picture)
        // over a picture that hasn't changed since: the overlay never shows an older one.
        if self.pending && on {
            self.last_look = look;
            self.pass.draw(&self.swap, &Color::default(), None);
            self.drawn += 1;
            self.files.after_draw(&self.device, &self.context, &self.back_buffer()?, self.drawn);
            // SAFETY: shows the back buffer.
            unsafe { self.swap.Present(0, DXGI_PRESENT(0)) }.ok()?;
            self.pending = false;
        } else if fresh {
            game().after_frame(false, None);
        }
        self.looks += 1;
        self.files.stats(self.drawn, self.copied, self.aside, self.looks);
        self.sum_up();
        // The overlay shows once it holds a filtered picture, and hides while the filter is off or aside.
        let visible = on && self.drawn > 0;
        if visible != self.visible {
            self.visible = visible;
            self.job.tell(WM_SHOW, visible.into());
        }
        Ok(())
    }

    fn watch_black(&mut self) {
        let aside = self.blank.aside();
        if aside != self.aside {
            self.aside = aside;
            if aside {
                log!(
                    "Screen copy: the picture is black in the copy (copy-protected video or a black scene); the filter steps \
                     aside."
                );
            } else {
                log!("Screen copy: the picture is back; the filter is on it again.");
            }
        }
        // An old game's black screen is just that.
        if !self.told && !self.job.is_game && self.blank.long() {
            self.told = true;
            self.job.tell(WM_PROTECTED, 0);
        }
    }

    fn sum_up(&mut self) {
        if self.summary || self.started.elapsed() < Duration::from_secs(10) {
            return;
        }
        self.summary = true;
        log!(
            "Screen copy: {} new pictures in the first 10 s, {} filtered ({} frames from Windows, {} the same as the one \
             before).",
            self.copied,
            self.drawn,
            self.copy.as_ref().map_or(0, |c| c.frames),
            self.unchanged
        );
    }
}
