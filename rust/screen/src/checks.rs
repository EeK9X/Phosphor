//! What a new copy of the screen shows: the same as the one before, or a black picture.

use std::time::{Duration, Instant};

use phosphor_core::params::level8;
use phosphor_d3d::shader;
use phosphor_win::log;
use windows::Win32::Graphics::Direct3D::D3D_FEATURE_LEVEL_11_0;
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R32_UINT, DXGI_SAMPLE_DESC};
use windows::core::Result;

/// The object a Direct3D call makes.
fn made<T>(make: impl FnOnce(Option<*mut Option<T>>) -> Result<()>) -> Option<T> {
    let mut out = None;
    make(Some(&mut out)).ok()?;
    out
}

/// A picture in the screen's format, for the graphics card, or (`read`) for the CPU to read.
pub fn texture(device: &ID3D11Device, width: u32, height: u32, read: bool) -> Option<ID3D11Texture2D> {
    let desc = D3D11_TEXTURE2D_DESC {
        Width: width,
        Height: height,
        MipLevels: 1,
        ArraySize: 1,
        Format: DXGI_FORMAT_B8G8R8A8_UNORM,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        Usage: if read { D3D11_USAGE_STAGING } else { D3D11_USAGE_DEFAULT },
        BindFlags: if read { 0 } else { D3D11_BIND_SHADER_RESOURCE.0 as u32 },
        CPUAccessFlags: if read { D3D11_CPU_ACCESS_READ.0 as u32 } else { 0 },
        ..Default::default()
    };
    // SAFETY: `desc` outlives the call.
    made(|out| unsafe { device.CreateTexture2D(&desc, None, out) })
}

const COMPARE_HLSL: &str = "
Texture2D<float4> a : register(t0);
Texture2D<float4> b : register(t1);
RWBuffer<uint> differs : register(u0);
[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    a.GetDimensions(w, h);
    if (id.x < w && id.y < h && any(a.Load(int3(id.xy, 0)) != b.Load(int3(id.xy, 0)))) differs[0] = 1u;
}
";

/// Whether a new copy differs from the one before, found on the graphics card: a compute pass compares every pixel and
/// sets a flag that comes back to the CPU (a few bytes; the wait is the pass itself, well under a millisecond). Windows
/// sends a copy each time the filter's own window changes, so without this the filter would keep itself running.
pub struct ChangeCheck {
    /// The newest copy and the one before, in turn.
    pictures: [(ID3D11Texture2D, ID3D11ShaderResourceView); 2],
    flag: ID3D11Buffer,
    flag_view: Option<ID3D11UnorderedAccessView>,
    readback: ID3D11Buffer,
    shader: ID3D11ComputeShader,
    groups: [u32; 2],
    newest: usize,
    /// `newest` holds a copy.
    have: bool,
}

impl ChangeCheck {
    /// `None` (then every copy counts as new): compute shaders need feature level 11.
    pub fn new(device: &ID3D11Device, width: u32, height: u32) -> Option<ChangeCheck> {
        // SAFETY: gives a number.
        let level = unsafe { device.GetFeatureLevel() }.0;
        if level < D3D_FEATURE_LEVEL_11_0.0 {
            log!("Screen copy: Direct3D feature level {level:x}, no compute shaders for the change check.");
            return None;
        }
        let code = shader::compile("Screen copy", COMPARE_HLSL, c"cs_5_0", 0)?;
        let buffer = |usage, bind: i32, access: i32| {
            let desc = D3D11_BUFFER_DESC {
                ByteWidth: 16,
                Usage: usage,
                BindFlags: bind as u32,
                CPUAccessFlags: access as u32,
                ..Default::default()
            };
            // SAFETY: `desc` outlives the call.
            made(|out| unsafe { device.CreateBuffer(&desc, None, out) })
        };
        let picture = || {
            let texture = texture(device, width, height, false)?;
            // SAFETY: a view of the whole texture just made.
            let view = made(|out| unsafe { device.CreateShaderResourceView(&texture, None, out) })?;
            Some((texture, view))
        };
        let flag = buffer(D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS.0, 0)?;
        let mut as_numbers = D3D11_UNORDERED_ACCESS_VIEW_DESC {
            Format: DXGI_FORMAT_R32_UINT,
            ViewDimension: D3D11_UAV_DIMENSION_BUFFER,
            ..Default::default()
        };
        as_numbers.Anonymous.Buffer.NumElements = 4;
        Some(ChangeCheck {
            pictures: [picture()?, picture()?],
            // SAFETY: the view covers the 16 bytes of the buffer, and the code outlives the call.
            flag_view: Some(made(|out| unsafe { device.CreateUnorderedAccessView(&flag, Some(&as_numbers), out) })?),
            shader: made(|out| unsafe { device.CreateComputeShader(&code, None, out) })?,
            readback: buffer(D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ.0)?,
            flag,
            groups: [width.div_ceil(16), height.div_ceil(16)],
            newest: 0,
            have: false,
        })
    }

    /// Keeps the part `part` of `from`, and says whether it differs from the last one.
    pub fn take(&mut self, c: &ID3D11DeviceContext, from: &ID3D11Texture2D, part: &D3D11_BOX) -> bool {
        let last = self.newest;
        self.newest ^= 1;
        let [new, old] = [&self.pictures[self.newest], &self.pictures[last]];
        // SAFETY: the part is as large as the pictures, and inside `from`.
        unsafe { c.CopySubresourceRegion(&new.0, 0, 0, 0, 0, from, 0, Some(part)) };
        if !std::mem::replace(&mut self.have, true) {
            return true;
        }
        let views = [Some(new.1.clone()), Some(old.1.clone())];
        // SAFETY: all objects are this device's and outlive the calls. The buffer read holds 16 bytes.
        unsafe {
            c.ClearUnorderedAccessViewUint(self.flag_view.as_ref(), &[0; 4]);
            c.CSSetShader(&self.shader, None);
            c.CSSetShaderResources(0, Some(&views));
            c.CSSetUnorderedAccessViews(0, 1, Some(&self.flag_view), None);
            c.Dispatch(self.groups[0], self.groups[1], 1);
            c.CSSetShaderResources(0, Some(&[None, None]));
            c.CSSetUnorderedAccessViews(0, 1, Some(&None), None);
            c.CSSetShader(None, None);
            c.CopyResource(&self.readback, &self.flag);
            let mut m = D3D11_MAPPED_SUBRESOURCE::default();
            if c.Map(&self.readback, 0, D3D11_MAP_READ, 0, Some(&mut m)).is_err() {
                return true;
            }
            let differs = m.pData.cast::<u32>().read() != 0;
            c.Unmap(&self.readback, 0);
            differs
        }
    }

    pub fn newest(&self) -> Option<&ID3D11Texture2D> {
        self.have.then(|| &self.pictures[self.newest].0)
    }
}

const ROWS: u32 = 8;
const SLOTS: usize = 4;
const ASIDE_AFTER: Duration = Duration::from_millis(400);
const TELL_AFTER: Duration = Duration::from_secs(3);

/// Copy-protected video comes through a screen copy as pure black, and nothing says so. The filter never draws over a
/// picture that stays black in the middle (60 % of a few rows): it steps aside, so protected video always shows as it is,
/// and so does a black scene, which looks the same. Each new copy's rows go to one of a few small textures that the CPU
/// reads once the graphics card is done with them, never waiting.
#[derive(Default)]
pub struct BlankCheck {
    rows: Vec<ID3D11Texture2D>,
    width: u32,
    written: usize,
    read: usize,
    since: Option<Instant>,
}

impl BlankCheck {
    /// A new copy, `width` x `height`.
    pub fn push(&mut self, device: &ID3D11Device, c: &ID3D11DeviceContext, from: &ID3D11Texture2D, width: u32, height: u32) {
        if self.rows.is_empty() {
            self.width = (width * 6 / 10).max(1);
            let rows: Option<Vec<_>> = (0..SLOTS).map(|_| texture(device, self.width, ROWS, true)).collect();
            self.rows = rows.unwrap_or_default();
        }
        if self.written - self.read >= self.rows.len() {
            return; // all still in use on the graphics card
        }
        let left = (width - self.width) / 2;
        let to = &self.rows[self.written % SLOTS];
        for i in 0..ROWS {
            let y = (height / 5 + (height * 3 / 5) * i / (ROWS - 1)).min(height - 1);
            let row = D3D11_BOX { left, top: y, front: 0, right: left + self.width, bottom: y + 1, back: 1 };
            // SAFETY: the row is inside the picture and fits where it goes.
            unsafe { c.CopySubresourceRegion(to, 0, 0, i, 0, from, 0, Some(&row)) };
        }
        self.written += 1;
    }

    /// Reads what the graphics card has finished, oldest first.
    pub fn poll(&mut self, c: &ID3D11DeviceContext) {
        while self.read < self.written {
            let slot = &self.rows[self.read % SLOTS];
            let mut m = D3D11_MAPPED_SUBRESOURCE::default();
            // SAFETY: fails while the graphics card still writes. The texture is `width` x `ROWS` pixels of 4 bytes, and
            // mapped until below.
            let bright = unsafe {
                if c.Map(slot, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT.0 as u32, Some(&mut m)).is_err() {
                    return;
                }
                let bright = (0..ROWS as usize).any(|y| {
                    let row = m.pData.cast::<u8>().add(y * m.RowPitch as usize).cast::<[u8; 4]>();
                    (0..self.width as usize).step_by(2).any(|x| level8(row.add(x).read()) > 2)
                });
                c.Unmap(slot, 0);
                bright
            };
            self.read += 1;
            self.since = if bright { None } else { self.since.or_else(|| Some(Instant::now())) };
        }
    }

    pub fn aside(&self) -> bool {
        self.since.is_some_and(|t| t.elapsed() >= ASIDE_AFTER)
    }
    /// Long enough to say something.
    pub fn long(&self) -> bool {
        self.since.is_some_and(|t| t.elapsed() >= TELL_AFTER)
    }
}
