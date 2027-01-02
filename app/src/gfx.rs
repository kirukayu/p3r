//! The words and the panes of glass: Direct2D on a sheet of their own, text by DirectWrite with the program's own font, held in memory.
//! Every length is in units of 1/96 inch; the target scales them to the screen.

use std::cell::RefCell;
use std::collections::HashMap;

use crate::fog::{self, Fog};
use windows::Win32::Foundation::HWND;
use windows::Win32::Graphics::Direct2D::Common::*;
use windows::Win32::Graphics::Direct2D::*;
use windows::Win32::Graphics::Direct3D11::ID3D11Device;
use windows::Win32::Graphics::DirectWrite::*;
use windows::Win32::Graphics::Dxgi::Common::*;
use windows::Win32::Graphics::Dxgi::*;
use windows::core::{Interface, Result, w};
use windows_numerics::{Matrix3x2, Vector2};

static FONTS: [&[u8]; 5] = [
    include_bytes!("../../fonts/Text.ttf"),
    include_bytes!("../../fonts/Strong.ttf"),
    include_bytes!("../../fonts/Count.ttf"),
    include_bytes!("../../fonts/Thin.ttf"),
    include_bytes!("../../fonts/Fog.ttf"),
];

/// The colours of all words, from ink over steel and ice to frost, and how light each is.
const TONES: [(f32, [f32; 3]); 5] = [(0.0, [0.016, 0.027, 0.043]), (0.45, [0.369, 0.522, 0.639]), (0.6, [0.498, 0.592, 0.659]), (0.75, [0.561, 0.714, 0.788]), (1.0, [0.863, 0.910, 0.933])];

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
pub enum Face {
    Text,
    Strong,
    /// Figures of one width: counters that do not tremble.
    Count,
    /// What the window says, large and light.
    Thin,
    /// The word the fog stands in.
    Fog,
}

#[derive(Clone, Copy, PartialEq)]
pub enum Align {
    Left,
    Middle,
    Right,
}

struct Line {
    layout: IDWriteTextLayout,
    width: f32,
    base: f32,
}

/// What lasts as long as the program: factories and fonts.
pub struct Kit {
    d2d: ID2D1Factory1,
    write: IDWriteFactory5,
    fonts: IDWriteFontCollection1,
    formats: RefCell<HashMap<(Face, u32), IDWriteTextFormat>>,
    lines: RefCell<HashMap<(String, Face, u32), Line>>,
}

impl Kit {
    pub fn new() -> Result<Self> {
        unsafe {
            let d2d: ID2D1Factory1 = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, None)?;
            let write: IDWriteFactory5 = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED)?;
            let loader = write.CreateInMemoryFontFileLoader()?;
            write.RegisterFontFileLoader(&loader)?;
            let set = write.CreateFontSetBuilder()?;
            for f in FONTS {
                let file = loader.CreateInMemoryFontFileReference(&write, f.as_ptr().cast(), f.len() as u32, None)?;
                set.AddFontFile(&file)?;
            }
            let fonts = write.CreateFontCollectionFromFontSet(&set.CreateFontSet()?)?;
            Ok(Self { d2d, write, fonts, formats: Default::default(), lines: Default::default() })
        }
    }

    fn format(&self, face: Face, size: f32) -> Result<IDWriteTextFormat> {
        let key = (face, (size * 100.0) as u32);
        if let Some(f) = self.formats.borrow().get(&key) {
            return Ok(f.clone());
        }
        let family = match face {
            Face::Text => w!("0x1A Text"),
            Face::Strong => w!("0x1A Strong"),
            Face::Count => w!("0x1A Count"),
            Face::Thin => w!("0x1A Thin"),
            Face::Fog => w!("0x1A Fog"),
        };
        let f = unsafe {
            let f = self.write.CreateTextFormat(family, &self.fonts, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, w!("en-us"))?;
            f.SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP)?;
            f
        };
        self.formats.borrow_mut().insert(key, f.clone());
        Ok(f)
    }

    /// The line laid out; made once and kept.
    fn with<T>(&self, s: &str, face: Face, size: f32, f: impl FnOnce(&Line) -> T) -> Result<T> {
        let key = (s.to_string(), face, (size * 100.0) as u32);
        if !self.lines.borrow().contains_key(&key) {
            if self.lines.borrow().len() > 600 {
                self.lines.borrow_mut().clear();
            }
            let wide: Vec<u16> = s.encode_utf16().collect();
            let line = unsafe {
                let layout = self.write.CreateTextLayout(&wide, &self.format(face, size)?, 4000.0, 400.0)?;
                let mut m = DWRITE_TEXT_METRICS::default();
                layout.GetMetrics(&mut m)?;
                let mut lm = [DWRITE_LINE_METRICS::default(); 4];
                let mut n = 0;
                layout.GetLineMetrics(Some(&mut lm), &mut n)?;
                Line { layout, width: m.widthIncludingTrailingWhitespace, base: lm[0].baseline }
            };
            self.lines.borrow_mut().insert(key.clone(), line);
        }
        Ok(f(&self.lines.borrow()[&key]))
    }

    pub fn width(&self, s: &str, face: Face, size: f32) -> f32 {
        self.with(s, face, size, |l| l.width).unwrap_or(0.0)
    }

    /// A name as far as there is room for it.
    pub fn cut(&self, s: &str, face: Face, size: f32, room: f32) -> String {
        if self.width(s, face, size) <= room {
            return s.to_string();
        }
        let c: Vec<char> = s.chars().collect();
        // (a line laid out is kept: halving asks for few of them)
        let fits = |n: usize| c[..n].iter().collect::<String>().trim_end().to_string() + "…";
        let (mut low, mut high) = (0, c.len());
        while low + 1 < high {
            let mid = (low + high) / 2;
            if self.width(&fits(mid), face, size) <= room { low = mid } else { high = mid }
        }
        fits(low)
    }

    /// The text shortened in its middle until it fits: a path keeps its drive and its last folder.
    pub fn shorten(&self, s: &str, face: Face, size: f32, room: f32) -> String {
        if self.width(s, face, size) <= room {
            return s.to_string();
        }
        let c: Vec<char> = s.chars().collect();
        let mut keep = c.len();
        while keep > 6 {
            keep -= 1;
            let head = keep * 2 / 5;
            let t: String = c[..head].iter().chain(['…'].iter()).chain(c[c.len() - (keep - head)..].iter()).collect();
            if self.width(&t, face, size) <= room {
                return t;
            }
        }
        s.to_string()
    }
}

/// The sheet the words are drawn on, over the fog.
pub struct Surface {
    dc: ID2D1DeviceContext,
    brush: ID2D1SolidColorBrush,
    /// Pictures the graphics card has, by whose they are.
    faces: RefCell<HashMap<u32, ID2D1BitmapBrush1>>,
    pub fog: Fog,
    pub scale: f32,
}

fn pixels((w, h): (f32, f32), scale: f32) -> (u32, u32) {
    ((w * scale).round() as u32, (h * scale).round() as u32)
}

impl Surface {
    fn over(kit: &Kit, d3d: ID3D11Device, soft: bool, swap: Option<IDXGISwapChain1>, size: (f32, f32), scale: f32) -> Result<Self> {
        unsafe {
            let dc = kit.d2d.CreateDevice(&d3d.cast::<IDXGIDevice>()?)?.CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE)?;
            dc.SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            let brush = dc.CreateSolidColorBrush(&D2D1_COLOR_F::default(), None)?;
            let fog = Fog::new(d3d, soft, swap, pixels(size, scale), scale)?;
            let s = Self { dc, brush, faces: Default::default(), fog, scale };
            s.take_sheet()?;
            Ok(s)
        }
    }

    pub fn window(kit: &Kit, hwnd: HWND, size: (f32, f32), scale: f32) -> Result<Self> {
        fog::on_any(|d3d, soft| Self::over(kit, d3d.clone(), soft, Some(Self::swap(&d3d, hwnd, pixels(size, scale))?), size, scale))
    }

    fn swap(d3d: &ID3D11Device, hwnd: HWND, (w, h): (u32, u32)) -> Result<IDXGISwapChain1> {
        unsafe {
            let dxgi: IDXGIDevice1 = d3d.cast()?;
            let _ = dxgi.SetMaximumFrameLatency(1);
            let factory: IDXGIFactory2 = dxgi.GetAdapter()?.GetParent()?;
            let desc = DXGI_SWAP_CHAIN_DESC1 {
                Width: w,
                Height: h,
                Format: DXGI_FORMAT_B8G8R8A8_UNORM,
                SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
                BufferUsage: DXGI_USAGE_RENDER_TARGET_OUTPUT,
                BufferCount: 2,
                Scaling: DXGI_SCALING_NONE,
                SwapEffect: DXGI_SWAP_EFFECT_FLIP_DISCARD,
                ..Default::default()
            };
            let swap = factory.CreateSwapChainForHwnd(d3d, hwnd, &desc, None, None)?;
            let _ = factory.MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
            Ok(swap)
        }
    }

    #[cfg(feature = "pictures")]
    pub fn memory(kit: &Kit, size: (f32, f32), scale: f32) -> Result<Self> {
        fog::on_any(|d3d, soft| Self::over(kit, d3d, soft, None, size, scale))
    }

    fn take_sheet(&self) -> Result<()> {
        let props = D2D1_BITMAP_PROPERTIES1 {
            pixelFormat: D2D1_PIXEL_FORMAT { format: DXGI_FORMAT_B8G8R8A8_UNORM, alphaMode: D2D1_ALPHA_MODE_PREMULTIPLIED },
            dpiX: 96.0 * self.scale,
            dpiY: 96.0 * self.scale,
            bitmapOptions: D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            ..Default::default()
        };
        unsafe {
            self.dc.SetDpi(96.0 * self.scale, 96.0 * self.scale);
            let b = self.dc.CreateBitmapFromDxgiSurface(&self.fog.sheet()?, Some(&props))?;
            self.dc.SetTarget(&b);
        }
        Ok(())
    }

    pub fn resize(&mut self, size: (f32, f32), scale: f32) -> Result<()> {
        self.scale = scale;
        unsafe { self.dc.SetTarget(None) };
        self.fog.resize(pixels(size, scale), scale)?;
        self.take_sheet()
    }

    pub fn begin(&self) {
        unsafe {
            self.dc.BeginDraw();
            self.dc.Clear(None);
        }
    }

    pub fn end(&self) -> Result<()> {
        unsafe { self.dc.EndDraw(None, None) }
    }

    fn ink(&self, a: f32) -> &ID2D1SolidColorBrush {
        unsafe { self.brush.SetColor(&D2D1_COLOR_F { r: 0.561, g: 0.714, b: 0.788, a }) };
        &self.brush
    }

    fn tone(&self, light: f32) -> &ID2D1SolidColorBrush {
        let i = TONES.iter().rposition(|t| t.0 <= light).unwrap_or(0).min(TONES.len() - 2);
        let ((a, from), (b, to)) = (TONES[i], TONES[i + 1]);
        let k = ((light - a) / (b - a)).clamp(0.0, 1.0);
        let c = |n: usize| from[n] + (to[n] - from[n]) * k;
        unsafe { self.brush.SetColor(&D2D1_COLOR_F { r: c(0), g: c(1), b: c(2), a: 1.0 }) };
        &self.brush
    }

    /// The word the fog is to stand in, drawn once for each size of the window: `tall` high, its foot at `foot`.
    pub fn sign(&mut self, kit: &Kit, word: &str, middle: f32, foot: f32, tall: f32) -> Result<()> {
        self.begin();
        // (a capital of this type is eight tenths of its size)
        self.text(kit, word, middle, foot, Face::Fog, tall / 0.8, Align::Middle, 1.0);
        self.end()?;
        self.fog.take_sign(foot, tall);
        Ok(())
    }

    /// To the nearest whole pixel of the screen.
    pub fn snap(&self, v: f32) -> f32 {
        (v * self.scale).round() / self.scale
    }

    fn round(r: Rect, by: f32, radius: f32) -> D2D1_ROUNDED_RECT {
        let rect = D2D_RECT_F { left: r.x + by, top: r.y + by, right: r.x + r.w - by, bottom: r.y + r.h - by };
        D2D1_ROUNDED_RECT { rect, radiusX: radius - by, radiusY: radius - by }
    }

    pub fn fill(&self, r: Rect, radius: f32, a: f32) {
        unsafe { self.dc.FillRoundedRectangle(&Self::round(r, 0.0, radius), self.ink(a)) };
    }

    /// A picture in its place, its corners round: `a` how much of it is there, `near` how much nearer than it is, and from `lit` of its height on down only
    /// a third of the light.
    pub fn face(&self, id: u32, image: &fog::Image, r: Rect, radius: f32, a: f32, near: f32) {
        let brush = match self.faces.borrow().get(&id) {
            Some(b) => b.clone(),
            None => {
                let made = (|| unsafe {
                    let props = D2D1_BITMAP_PROPERTIES1 { pixelFormat: D2D1_PIXEL_FORMAT { format: DXGI_FORMAT_B8G8R8A8_UNORM, alphaMode: D2D1_ALPHA_MODE_PREMULTIPLIED }, dpiX: 96.0, dpiY: 96.0, ..Default::default() };
                    let size = D2D_SIZE_U { width: image.w, height: image.h };
                    let b = self.dc.CreateBitmap(size, Some(image.bgra.as_ptr().cast()), image.w * 4, &props)?;
                    let how = D2D1_BITMAP_BRUSH_PROPERTIES1 { extendModeX: D2D1_EXTEND_MODE_CLAMP, extendModeY: D2D1_EXTEND_MODE_CLAMP, interpolationMode: D2D1_INTERPOLATION_MODE_LINEAR };
                    self.dc.CreateBitmapBrush(&b, Some(&how), None)
                })();
                let Ok(b) = made else { return };
                b
            }
        };
        self.faces.borrow_mut().entry(id).or_insert_with(|| brush.clone());
        let k = r.w / image.w as f32 * near;
        let (x, y) = (r.x - (near - 1.0) * r.w / 2.0, r.y - (near - 1.0) * r.h / 2.0);
        unsafe {
            brush.SetTransform(&Matrix3x2 { m11: k, m12: 0.0, m21: 0.0, m22: k, m31: x, m32: y });
            brush.SetOpacity(a);
            self.dc.FillRoundedRectangle(&Self::round(r, 0.0, radius), &brush);
        }
    }

    /// Those that are not wanted any more.
    pub fn keep_faces(&self, wanted: impl Fn(u32) -> bool) {
        self.faces.borrow_mut().retain(|id, _| wanted(*id));
    }

    /// From here on until `out` only what lies in it is drawn.
    pub fn within(&self, r: Rect) {
        unsafe { self.dc.PushAxisAlignedClip(&D2D_RECT_F { left: r.x, top: r.y, right: r.x + r.w, bottom: r.y + r.h }, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE) };
    }

    pub fn out(&self) {
        unsafe { self.dc.PopAxisAlignedClip() };
    }

    /// From here on until `clear` what is drawn fades away towards `top`, over `soft`.
    pub fn fading(&self, top: f32, soft: f32) -> Result<()> {
        unsafe {
            let c = |a: f32| D2D1_COLOR_F { r: 0.0, g: 0.0, b: 0.0, a };
            let stops = [D2D1_GRADIENT_STOP { position: 0.0, color: c(0.0) }, D2D1_GRADIENT_STOP { position: 1.0, color: c(1.0) }];
            let rt: &ID2D1RenderTarget = &self.dc;
            let all = rt.CreateGradientStopCollection(&stops, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP)?;
            let line = D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES { startPoint: Vector2 { x: 0.0, y: top }, endPoint: Vector2 { x: 0.0, y: top + soft } };
            let brush = self.dc.CreateLinearGradientBrush(&line, None, &all)?;
            let mut p = D2D1_LAYER_PARAMETERS1 {
                contentBounds: D2D_RECT_F { left: 0.0, top, right: 4000.0, bottom: 4000.0 },
                maskAntialiasMode: D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                maskTransform: Matrix3x2::identity(),
                opacity: 1.0,
                opacityBrush: std::mem::ManuallyDrop::new(Some(brush.cast()?)),
                ..Default::default()
            };
            self.dc.PushLayer(&p, None);
            std::mem::ManuallyDrop::drop(&mut p.opacityBrush);
        }
        Ok(())
    }

    pub fn clear(&self) {
        unsafe { self.dc.PopLayer() };
    }

    /// Where the keyboard is.
    pub fn ring(&self, r: Rect, radius: f32) {
        let r = r.grow(3.0);
        unsafe { self.dc.DrawRoundedRectangle(&Self::round(r, 0.75, radius + 3.0), self.ink(0.85), 1.5, None) };
    }

    pub fn hairline(&self, x0: f32, x1: f32, y: f32, a: f32) {
        self.fill(Rect { x: x0, y: self.snap(y), w: x1 - x0, h: 1.0 / self.scale }, 0.0, a);
    }

    /// Text with its foot at y, as light as `a`; returns its width.
    pub fn text(&self, kit: &Kit, s: &str, x: f32, y: f32, face: Face, size: f32, align: Align, a: f32) -> f32 {
        if s.is_empty() || a <= 0.0 {
            return 0.0;
        }
        kit.with(s, face, size, |l| {
            let x = match align {
                Align::Left => x,
                Align::Middle => x - l.width / 2.0,
                Align::Right => x - l.width,
            };
            let at = Vector2 { x: self.snap(x), y: self.snap(y) - l.base };
            unsafe { self.dc.DrawTextLayout(at, &l.layout, self.tone(a), D2D1_DRAW_TEXT_OPTIONS_NONE) };
            l.width
        })
        .unwrap_or(0.0)
    }

    /// A paragraph from y down, its lines in the middle, of at most `w`; returns its height. Nothing is drawn at opacity 0: only measured.
    pub fn para(&self, kit: &Kit, s: &str, x: f32, y: f32, w: f32, size: f32, a: f32) -> f32 {
        self.lines(kit, s, x, y, w, Face::Text, size, 1.5, DWRITE_TEXT_ALIGNMENT_CENTER, a)
    }

    /// The same, from the left; `step`: from one line to the next, in letters' heights.
    pub fn story(&self, kit: &Kit, s: &str, x: f32, y: f32, w: f32, face: Face, size: f32, step: f32, a: f32) -> f32 {
        self.lines(kit, s, x, y, w, face, size, step, DWRITE_TEXT_ALIGNMENT_LEADING, a)
    }

    #[allow(clippy::too_many_arguments)]
    fn lines(&self, kit: &Kit, s: &str, x: f32, y: f32, w: f32, face: Face, size: f32, step: f32, side: DWRITE_TEXT_ALIGNMENT, a: f32) -> f32 {
        let wide: Vec<u16> = s.encode_utf16().collect();
        let made = (|| unsafe {
            let l = kit.write.CreateTextLayout(&wide, &kit.format(face, size)?, w, 20000.0)?;
            // (a word longer than the line, an address, is broken)
            l.SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK)?;
            l.SetTextAlignment(side)?;
            l.SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, size * step, size * (step * 0.5 + 0.38))?;
            let mut m = DWRITE_TEXT_METRICS::default();
            l.GetMetrics(&mut m)?;
            if a > 0.0 {
                self.dc.DrawTextLayout(Vector2 { x: self.snap(x), y: self.snap(y) }, &l, self.tone(a), D2D1_DRAW_TEXT_OPTIONS_NONE);
            }
            Result::Ok(m.height)
        })();
        made.unwrap_or(0.0)
    }

    pub fn circle(&self, x: f32, y: f32, radius: f32, width: f32, a: f32) {
        let e = D2D1_ELLIPSE { point: Vector2 { x, y }, radiusX: radius, radiusY: radius };
        unsafe { self.dc.DrawEllipse(&e, self.tone(a), width, None) };
    }

    /// Dark enough for words over a picture.
    pub fn under(&self, r: Rect, radius: f32) {
        unsafe {
            self.brush.SetColor(&D2D1_COLOR_F { r: 0.016, g: 0.027, b: 0.043, a: 0.86 });
            self.dc.FillRoundedRectangle(&Self::round(r, 0.0, radius), &self.brush);
        }
    }

    /// A line through points, round at its ends: the few signs the window has.
    pub fn stroke(&self, points: &[(f32, f32)], width: f32, a: f32) {
        for p in points.windows(2) {
            let (from, to) = (Vector2 { x: p[0].0, y: p[0].1 }, Vector2 { x: p[1].0, y: p[1].1 });
            unsafe { self.dc.DrawLine(from, to, self.tone(a), width, None) };
        }
    }
}

#[derive(Clone, Copy, Default)]
pub struct Rect {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
}

impl Rect {
    pub fn has(&self, x: f32, y: f32) -> bool {
        x >= self.x && x < self.x + self.w && y >= self.y && y < self.y + self.h
    }

    pub fn grow(&self, by: f32) -> Rect {
        Rect { x: self.x - by, y: self.y - by, w: self.w + 2.0 * by, h: self.h + 2.0 * by }
    }
}
