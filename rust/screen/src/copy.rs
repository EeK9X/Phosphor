//! A copy of a screen by Windows.Graphics.Capture. Each new picture comes with an event, whether or not the mouse moves.
//! The filter's own window isn't in it (it asks to stay out of screen copies). It copies the screen and not the app's
//! window: Edge and Chrome send a window copy no new pictures while a video plays.

use std::sync::Arc;
use std::sync::Once;
use std::sync::atomic::{AtomicBool, Ordering::Relaxed};
use std::time::Duration;

use phosphor_win::log;
use windows::Foundation::TypedEventHandler;
use windows::Graphics::Capture::{
    Direct3D11CaptureFrame, Direct3D11CaptureFramePool, GraphicsCaptureAccess, GraphicsCaptureAccessKind, GraphicsCaptureItem,
    GraphicsCaptureSession,
};
use windows::Graphics::DirectX::DirectXPixelFormat;
use windows::Graphics::SizeInt32;
use windows::Security::Authorization::AppCapabilityAccess::AppCapabilityAccessStatus;
use windows::Win32::Foundation::{E_FAIL, E_NOTIMPL};
use windows::Win32::Graphics::Direct3D11::{ID3D11Device, ID3D11Texture2D};
use windows::Win32::Graphics::Gdi::HMONITOR;
use windows::Win32::System::WinRT::Direct3D11::IDirect3DDxgiInterfaceAccess;
use windows::Win32::System::WinRT::Graphics::Capture::IGraphicsCaptureItemInterop;
use windows::core::{Interface, Result, factory};

use crate::system::{self, Event};

pub struct ScreenCopy {
    item: GraphicsCaptureItem,
    pool: Direct3D11CaptureFramePool,
    session: GraphicsCaptureSession,
    arrived: i64,
    closed: i64,
    /// Windows ended the copy: the screen is gone.
    ended: Arc<AtomicBool>,
    pub size: SizeInt32,
    /// Pictures Windows handed over; the log compares them with those used.
    pub frames: u64,
}

/// Windows shows a yellow frame around a copied screen unless the program asked once to go without it (Windows 11).
fn ask_for_no_border() {
    static ONCE: Once = Once::new();
    ONCE.call_once(|| {
        let Ok(asked) = GraphicsCaptureAccess::RequestAccessAsync(GraphicsCaptureAccessKind::Borderless) else { return };
        // `GetResults` fails until there is an answer.
        let answer = (0..200).find_map(|_| {
            asked.GetResults().ok().or_else(|| {
                std::thread::sleep(Duration::from_millis(10));
                None
            })
        });
        let answer = match answer {
            Some(AppCapabilityAccessStatus::DeniedBySystem) => "denied by Windows",
            Some(AppCapabilityAccessStatus::NotDeclaredByApp) => "not declared",
            Some(AppCapabilityAccessStatus::DeniedByUser) => "denied by the user",
            Some(AppCapabilityAccessStatus::UserPromptRequired) => "needs a prompt",
            Some(AppCapabilityAccessStatus::Allowed) => "allowed",
            _ => "no answer",
        };
        log!("Screen copy: asked Windows for no capture frame: {answer}.");
    });
}

/// Whether this Windows can copy a screen at all (Windows 10 1903 and later).
pub fn supported() -> Result<()> {
    if GraphicsCaptureSession::IsSupported()? { Ok(()) } else { Err(E_NOTIMPL.into()) }
}

impl ScreenCopy {
    /// Sets `wake` for each new picture.
    pub fn start(device: &ID3D11Device, monitor: HMONITOR, wake: &Arc<Event>) -> Result<ScreenCopy> {
        // SAFETY: gives an item for the screen, or fails when it is gone.
        let item: GraphicsCaptureItem =
            unsafe { factory::<GraphicsCaptureItem, IGraphicsCaptureItemInterop>()?.CreateForMonitor(monitor)? };
        let size = item.Size()?;
        let device = system::capture_device(&device.cast()?)?;
        let format = DirectXPixelFormat::B8G8R8A8UIntNormalized;
        let pool = Direct3D11CaptureFramePool::CreateFreeThreaded(&device, format, 2, size)?;
        let session = pool.CreateCaptureSession(&item)?;
        // Closed from here on, whatever fails below.
        let ended = Arc::new(AtomicBool::new(false));
        let mut copy = ScreenCopy { item, pool, session, arrived: 0, closed: 0, ended, size, frames: 0 };
        // Windows may call these on its own threads while the copy is being closed: they share the event.
        let event = wake.clone();
        copy.arrived = copy.pool.FrameArrived(&TypedEventHandler::new(move |_, _| {
            event.set();
            Ok(())
        }))?;
        let (event, ended) = (wake.clone(), copy.ended.clone());
        copy.closed = copy.item.Closed(&TypedEventHandler::new(move |_, _| {
            ended.store(true, Relaxed);
            event.set();
            Ok(())
        }))?;
        let session = &copy.session;
        let _ = session.SetIsCursorCaptureEnabled(false); // the real pointer is drawn on top anyway
        if session.IsBorderRequired().is_ok() {
            ask_for_no_border();
            let _ = session.SetIsBorderRequired(false);
        }
        // Windows 11 24H2 can hold back pictures that come close together, and with its default it was seen to pass on only
        // about 50 a second (github.com/robmikh/Win32CaptureSample/issues/82). 1 ms lets every one through.
        if session.MinUpdateInterval().is_ok() {
            let set = session.SetMinUpdateInterval(Duration::from_millis(1).try_into().unwrap_or_default());
            log!("Screen copy: asked Windows for every frame (0x{:08x}).", set.err().map_or(0, |e| e.code().0));
        }
        session.StartCapture()?;
        Ok(copy)
    }

    /// The newest picture, `None` when there is no new one; older ones still waiting are skipped.
    pub fn next(&mut self) -> Result<Option<Picture>> {
        if self.ended.load(Relaxed) {
            return Err(E_FAIL.into());
        }
        let mut newest = None;
        loop {
            match self.pool.TryGetNextFrame() {
                Ok(frame) => {
                    self.frames += 1;
                    newest = Some(Frame(frame)); // the one before goes back to Windows
                }
                Err(e) if e.code().is_ok() => break, // no more
                Err(e) => return Err(e),
            }
        }
        let Some(frame) = newest else { return Ok(None) };
        let size = frame.0.ContentSize()?;
        // SAFETY: the texture belongs to the frame, which `Picture` keeps.
        let texture = unsafe { frame.0.Surface()?.cast::<IDirect3DDxgiInterfaceAccess>()?.GetInterface()? };
        Ok(Some(Picture { texture, size, _frame: frame }))
    }
}

impl Drop for ScreenCopy {
    fn drop(&mut self) {
        // Closed, not only let go of: the copy ends now. Nothing to do about a failure.
        let _ = self.session.Close();
        let _ = self.pool.RemoveFrameArrived(self.arrived);
        let _ = self.item.RemoveClosed(self.closed);
        let _ = self.pool.Close();
    }
}

struct Frame(Direct3D11CaptureFrame);
impl Drop for Frame {
    fn drop(&mut self) {
        let _ = self.0.Close(); // back to Windows, which has only two
    }
}

/// One picture of the screen, on the graphics card. Windows draws no other into it while it is held.
pub struct Picture {
    pub texture: ID3D11Texture2D,
    pub size: SizeInt32,
    _frame: Frame,
}
