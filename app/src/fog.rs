//! The picture behind the words: fog low over still ink, and a word that fog stands in. The graphics card draws it (shaders/), every picture anew.

use windows::Win32::Foundation::{GENERIC_READ, HMODULE};
use windows::Win32::Graphics::Direct3D::*;
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Dxgi::Common::*;
use windows::Win32::Graphics::Dxgi::*;
use windows::Win32::Graphics::Imaging::*;
use windows::Win32::System::Com::{CLSCTX_INPROC_SERVER, CoCreateInstance};
use windows::core::{HSTRING, Interface, Result};

macro_rules! shader {
    ($n:literal) => {
        include_bytes!(concat!(env!("OUT_DIR"), "/", $n, ".cso"))
    };
}

/// A picture as rows of blue, green, red, opacity.
pub struct Image {
    pub w: u32,
    pub h: u32,
    pub bgra: Vec<u8>,
}

/// Blur in 1/96 inch, and opacity.
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Veil(pub f32, pub f32);

/// What the picture shows at one moment.
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Look {
    /// Seconds: the fog goes on its way with them.
    pub time: f32,
    /// How high the light has risen in the word, 0 to 1: how far the work is.
    pub tide: f32,
    /// A dump is held over the window.
    pub over: f32,
    /// Something went wrong.
    pub wrong: f32,
    /// How far below its place in the sheet the word stands, 1/96 inch.
    pub down: f32,
    pub words: Veil,
    pub gone: Veil,
}

struct Target {
    tex: ID3D11Texture2D,
    rtv: Option<ID3D11RenderTargetView>,
    srv: Option<ID3D11ShaderResourceView>,
}

fn target(d: &ID3D11Device, w: u32, h: u32, format: DXGI_FORMAT, levels: u32) -> Result<Target> {
    let desc = D3D11_TEXTURE2D_DESC {
        Width: w,
        Height: h,
        MipLevels: levels,
        ArraySize: 1,
        Format: format,
        SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
        Usage: D3D11_USAGE_DEFAULT,
        BindFlags: (D3D11_BIND_RENDER_TARGET.0 | D3D11_BIND_SHADER_RESOURCE.0) as u32,
        CPUAccessFlags: 0,
        MiscFlags: if levels == 1 { 0 } else { D3D11_RESOURCE_MISC_GENERATE_MIPS.0 as u32 },
    };
    let (mut tex, mut rtv, mut srv) = (None, None, None);
    unsafe {
        d.CreateTexture2D(&desc, None, Some(&mut tex))?;
        let tex: ID3D11Texture2D = tex.unwrap();
        d.CreateRenderTargetView(&tex, None, Some(&mut rtv))?;
        d.CreateShaderResourceView(&tex, None, Some(&mut srv))?;
        Ok(Target { tex, rtv, srv })
    }
}

struct Targets {
    /// At half the size: nobody sees the difference, and an old graphics card does it in no time.
    fog: Target,
    /// The words as they were drawn; the same with smaller levels, to blur; the ones before them; the word the fog stands in.
    sheet: Target,
    words: Target,
    gone: Target,
    sign: Target,
    #[cfg(feature = "pictures")]
    out: Target,
}

pub struct Fog {
    device: ID3D11Device,
    context: ID3D11DeviceContext,
    swap: Option<IDXGISwapChain1>,
    corner: ID3D11VertexShader,
    fog: ID3D11PixelShader,
    window: ID3D11PixelShader,
    frame: ID3D11Buffer,
    once: Option<ID3D11SamplerState>,
    size: (u32, u32),
    scale: f32,
    /// The word's foot and height in its sheet, 1/96 inch.
    sign: (f32, f32),
    t: Targets,
    /// Windows draws by the processor: nothing moves by itself then.
    pub plain: bool,
}

pub fn on_any<T>(f: impl Fn(ID3D11Device, bool) -> Result<T>) -> Result<T> {
    let on = |kind| {
        let mut d = None;
        unsafe { D3D11CreateDevice(None, kind, HMODULE::default(), D3D11_CREATE_DEVICE_BGRA_SUPPORT, None, D3D11_SDK_VERSION, Some(&mut d), None, None)? };
        let d: ID3D11Device = d.unwrap();
        // the stand-in also answers as hardware where there is none
        let soft = kind == D3D_DRIVER_TYPE_WARP || unsafe { d.cast::<IDXGIDevice>()?.GetAdapter()?.GetDesc()? }.VendorId == 0x1414;
        f(d, soft)
    };
    if cfg!(feature = "pictures") && std::env::var_os("P3R_PLAIN").is_some() {
        return on(D3D_DRIVER_TYPE_WARP);
    }
    on(D3D_DRIVER_TYPE_HARDWARE).or_else(|_| on(D3D_DRIVER_TYPE_WARP))
}

impl Fog {
    pub fn new(device: ID3D11Device, soft: bool, swap: Option<IDXGISwapChain1>, size: (u32, u32), scale: f32) -> Result<Self> {
        unsafe {
            let context = device.GetImmediateContext()?;
            let (mut corner, mut fog, mut window, mut frame, mut once) = (None, None, None, None, None);
            device.CreateVertexShader(shader!("corner"), None, Some(&mut corner))?;
            device.CreatePixelShader(shader!("fog"), None, Some(&mut fog))?;
            device.CreatePixelShader(shader!("window"), None, Some(&mut window))?;
            let desc = D3D11_BUFFER_DESC { ByteWidth: 64, Usage: D3D11_USAGE_DEFAULT, BindFlags: D3D11_BIND_CONSTANT_BUFFER.0 as u32, ..Default::default() };
            device.CreateBuffer(&desc, None, Some(&mut frame))?;
            let m = D3D11_TEXTURE_ADDRESS_CLAMP;
            let desc = D3D11_SAMPLER_DESC { Filter: D3D11_FILTER_MIN_MAG_MIP_LINEAR, AddressU: m, AddressV: m, AddressW: m, MaxLOD: f32::MAX, MaxAnisotropy: 1, ComparisonFunc: D3D11_COMPARISON_NEVER, ..Default::default() };
            device.CreateSamplerState(&desc, Some(&mut once))?;
            let t = Self::targets(&device, size)?;
            Ok(Self { corner: corner.unwrap(), fog: fog.unwrap(), window: window.unwrap(), frame: frame.unwrap(), plain: soft, sign: (0.0, 1.0), device, context, swap, once, size, scale, t })
        }
    }

    fn targets(d: &ID3D11Device, (w, h): (u32, u32)) -> Result<Targets> {
        let flat = DXGI_FORMAT_B8G8R8A8_UNORM;
        Ok(Targets {
            fog: target(d, w.div_ceil(2), h.div_ceil(2), DXGI_FORMAT_R16G16B16A16_FLOAT, 1)?,
            sheet: target(d, w, h, flat, 1)?,
            words: target(d, w, h, flat, 0)?,
            gone: target(d, w, h, flat, 0)?,
            sign: target(d, w, h, flat, 0)?,
            #[cfg(feature = "pictures")]
            out: target(d, w, h, flat, 1)?,
        })
    }

    pub fn resize(&mut self, size: (u32, u32), scale: f32) -> Result<()> {
        (self.size, self.scale) = (size, scale);
        self.t = Self::targets(&self.device, size)?;
        if let Some(s) = &self.swap {
            unsafe { s.ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG(0))? };
        }
        Ok(())
    }

    /// Where the words are drawn.
    pub fn sheet(&self) -> Result<IDXGISurface> {
        self.t.sheet.tex.cast()
    }

    /// The words that stand there now are on their way out.
    pub fn let_go(&self) {
        self.levels(&self.t.sheet, &self.t.gone);
    }

    /// What lies on the sheet now is the word the fog stands in: its foot is at `foot`, it is `tall` high.
    pub fn take_sign(&mut self, foot: f32, tall: f32) {
        self.levels(&self.t.sheet, &self.t.sign);
        self.sign = (foot, tall);
    }

    fn levels(&self, from: &Target, to: &Target) {
        unsafe {
            self.context.CopySubresourceRegion(&to.tex, 0, 0, 0, 0, &from.tex, 0, None);
            self.context.GenerateMips(to.srv.as_ref().unwrap());
        }
    }

    fn pass(&self, shader: &ID3D11PixelShader, to: &Option<ID3D11RenderTargetView>, (w, h): (u32, u32), from: &[Option<ID3D11ShaderResourceView>]) {
        let c = &self.context;
        unsafe {
            c.PSSetShaderResources(0, Some(&[None, None, None, None]));
            c.RSSetViewports(Some(&[D3D11_VIEWPORT { TopLeftX: 0.0, TopLeftY: 0.0, Width: w as f32, Height: h as f32, MinDepth: 0.0, MaxDepth: 1.0 }]));
            c.OMSetRenderTargets(Some(&[to.clone()]), None);
            c.PSSetShader(shader, None);
            c.PSSetShaderResources(0, Some(from));
            c.Draw(3, 0);
        }
    }

    pub fn draw(&mut self, l: &Look) -> Result<()> {
        let ((w, h), k) = (self.size, self.scale);
        let v: [f32; 16] = [
            w as f32, h as f32, 1.0 / w as f32, 1.0 / h as f32, //
            l.time, l.tide, l.over, l.wrong, //
            l.down * k, self.sign.0 * k, self.sign.1 * k, k, //
            l.words.0 * k, l.gone.0 * k, l.words.1, l.gone.1,
        ];
        let c = self.context.clone();
        let back = match &self.swap {
            Some(s) => unsafe {
                let b: ID3D11Texture2D = s.GetBuffer(0)?;
                let mut v = None;
                self.device.CreateRenderTargetView(&b, None, Some(&mut v))?;
                v
            },
            #[cfg(feature = "pictures")]
            None => self.t.out.rtv.clone(),
            #[cfg(not(feature = "pictures"))]
            None => None,
        };
        unsafe {
            c.UpdateSubresource(&self.frame, 0, None, v.as_ptr().cast(), 0, 0);
            c.IASetInputLayout(None);
            c.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c.RSSetState(None);
            c.OMSetBlendState(None, None, u32::MAX);
            c.OMSetDepthStencilState(None, 0);
            c.VSSetShader(&self.corner, None);
            c.PSSetSamplers(0, Some(&[self.once.clone()]));
            c.PSSetConstantBuffers(0, Some(&[Some(self.frame.clone())]));
            self.pass(&self.fog, &self.t.fog.rtv, (w.div_ceil(2), h.div_ceil(2)), &[]);
            let words = if l.words.0 * k >= 0.35 {
                self.levels(&self.t.sheet, &self.t.words);
                &self.t.words
            } else {
                &self.t.sheet
            };
            self.pass(&self.window, &back, (w, h), &[self.t.fog.srv.clone(), self.t.sign.srv.clone(), words.srv.clone(), self.t.gone.srv.clone()]);
            c.PSSetShaderResources(0, Some(&[None, None, None, None]));
            c.OMSetRenderTargets(None, None);
        }
        Ok(())
    }

    pub fn present(&self, wait: u32) -> Result<()> {
        match &self.swap {
            Some(s) => unsafe { s.Present(wait, DXGI_PRESENT(0)).ok() },
            None => Ok(()),
        }
    }

    /// The picture in memory as rows of blue, green, red, nothing.
    #[cfg(feature = "pictures")]
    pub fn pixels(&self) -> Result<Vec<u8>> {
        self.rows(&self.t.out, 4)
    }

    #[cfg(feature = "pictures")]
    fn rows(&self, from: &Target, bytes: usize) -> Result<Vec<u8>> {
        unsafe {
            let mut desc = D3D11_TEXTURE2D_DESC::default();
            from.tex.GetDesc(&mut desc);
            (desc.Usage, desc.BindFlags, desc.CPUAccessFlags) = (D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ.0 as u32);
            (desc.MipLevels, desc.MiscFlags) = (1, 0);
            let mut t = None;
            self.device.CreateTexture2D(&desc, None, Some(&mut t))?;
            let t: ID3D11Texture2D = t.unwrap();
            self.context.CopySubresourceRegion(&t, 0, 0, 0, 0, &from.tex, 0, None);
            let mut m = D3D11_MAPPED_SUBRESOURCE::default();
            self.context.Map(&t, 0, D3D11_MAP_READ, 0, Some(&mut m))?;
            let row = self.size.0 as usize * bytes;
            let mut out = Vec::with_capacity(row * self.size.1 as usize);
            for y in 0..self.size.1 as usize {
                out.extend_from_slice(std::slice::from_raw_parts((m.pData as *const u8).add(y * m.RowPitch as usize), row));
            }
            Ok(out)
        }
    }
}

/// A picture out of memory, so large that it fills `size`, what hangs over cut off on both sides.
pub fn filled(b: &[u8], (tw, th): (u32, u32)) -> Result<Image> {
    unsafe {
        let f: IWICImagingFactory = CoCreateInstance(&CLSID_WICImagingFactory, None, CLSCTX_INPROC_SERVER)?;
        let s = f.CreateStream()?;
        s.InitializeFromMemory(b)?;
        let d = f.CreateDecoderFromStream(&s, std::ptr::null(), WICDecodeMetadataCacheOnDemand)?;
        let from = d.GetFrame(0)?;
        let (mut w, mut h) = (0, 0);
        from.GetSize(&mut w, &mut h)?;
        if w == 0 || h == 0 || w > 8192 || h > 8192 {
            return Err(windows::core::Error::empty());
        }
        let c = f.CreateFormatConverter()?;
        c.Initialize(&from, &GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, None, 0.0, WICBitmapPaletteTypeCustom)?;
        let k = (tw as f32 / w as f32).max(th as f32 / h as f32);
        let (sw, sh) = (((w as f32 * k).round() as u32).max(tw), ((h as f32 * k).round() as u32).max(th));
        let small = f.CreateBitmapScaler()?;
        small.Initialize(&c, sw, sh, WICBitmapInterpolationModeFant)?;
        let cut = f.CreateBitmapClipper()?;
        cut.Initialize(&small, &WICRect { X: ((sw - tw) / 2) as i32, Y: ((sh - th) / 2) as i32, Width: tw as i32, Height: th as i32 })?;
        let mut bgra = vec![0u8; tw as usize * th as usize * 4];
        cut.CopyPixels(std::ptr::null(), tw * 4, &mut bgra)?;
        Ok(Image { w: tw, h: th, bgra })
    }
}

/// The middle of a picture, square, at most `side` pixels wide, on black; whatever kind of picture Windows can read.
pub fn square(file: &std::path::Path, side: u32) -> Result<Image> {
    unsafe {
        let f: IWICImagingFactory = CoCreateInstance(&CLSID_WICImagingFactory, None, CLSCTX_INPROC_SERVER)?;
        let d = f.CreateDecoderFromFilename(&HSTRING::from(file), None, GENERIC_READ, WICDecodeMetadataCacheOnDemand)?;
        let from = d.GetFrame(0)?;
        let (mut w, mut h) = (0, 0);
        from.GetSize(&mut w, &mut h)?;
        let s = w.min(h);
        let cut = f.CreateBitmapClipper()?;
        cut.Initialize(&from, &WICRect { X: ((w - s) / 2) as i32, Y: ((h - s) / 2) as i32, Width: s as i32, Height: s as i32 })?;
        let c = f.CreateFormatConverter()?;
        c.Initialize(&cut, &GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, None, 0.0, WICBitmapPaletteTypeCustom)?;
        let side = side.min(s);
        let small = f.CreateBitmapScaler()?;
        small.Initialize(&c, side, side, WICBitmapInterpolationModeFant)?;
        let mut bgra = vec![0u8; side as usize * side as usize * 4];
        small.CopyPixels(std::ptr::null(), side * 4, &mut bgra)?;
        bgra.chunks_exact_mut(4).for_each(|p| p[3] = 255);
        Ok(Image { w: side, h: side, bgra })
    }
}
