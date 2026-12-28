// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! AMD's FSR 1: a game's eyes that are smaller than the headset asks for, made as large as that on the graphics card.

use windows::core::{s, Interface, PCSTR};
use windows::Win32::Graphics::Direct3D::Fxc::{D3DCompile, D3DCOMPILE_OPTIMIZATION_LEVEL3};
use windows::Win32::Graphics::Direct3D::ID3DBlob;
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SAMPLE_DESC};

const PASSES: &str = include_str!("fsr1/passes.hlsl");
const FFX_A: &str = include_str!("fsr1/ffx_a.h");
const FFX_FSR1: &str = include_str!("fsr1/ffx_fsr1.h");
/// How much softer than the most RCAS sharpens, in stops: each one halves it. At one stop a picture of 80% had more fine detail
/// than the game's own at 100%, in Firewatch and in RoboCop, and at two a little less.
const SOFTER: f32 = 2.0;
/// The threads of a pass's group are this many pixels wide and high.
const GROUP: u32 = 8;

type Size = (u32, u32);

pub struct Upscaler {
    easu: ID3D11ComputeShader,
    rcas: ID3D11ComputeShader,
    edge: ID3D11SamplerState,
    numbers: ID3D11Buffer,
    made: Option<Made>,
    /// The sizes the graphics card could not make them for.
    cannot: Option<(Size, Size)>,
}

/// What is drawn into, for one size of an eye and the size it is made.
struct Made {
    sizes: (Size, Size),
    eye: ID3D11Texture2D,
    eye_view: ID3D11ShaderResourceView,
    large_view: ID3D11ShaderResourceView,
    large_into: ID3D11UnorderedAccessView,
    both: ID3D11Texture2D,
    both_into: ID3D11UnorderedAccessView,
}

#[repr(C)]
struct Numbers {
    con: [[u32; 4]; 4],
    size: [u32; 2],
    at: [u32; 2],
    sharp: [u32; 4],
}

/// What FsrEasuCon in ffx_fsr1.h sets up, for a picture that fills its texture.
fn easu(from: Size, to: Size) -> [[u32; 4]; 4] {
    let ((w, h), (tw, th)) = ((from.0 as f32, from.1 as f32), (to.0 as f32, to.1 as f32));
    [
        [w / tw, h / th, 0.5 * w / tw - 0.5, 0.5 * h / th - 0.5],
        [1.0 / w, 1.0 / h, 1.0 / w, -1.0 / h],
        [-1.0 / w, 2.0 / h, 1.0 / w, 2.0 / h],
        [0.0, 4.0 / h, 0.0, 0.0],
    ]
    .map(|row| row.map(f32::to_bits))
}

fn compiled(entry: PCSTR) -> Result<ID3DBlob, String> {
    let source = format!("#define A_GPU 1\n#define A_HLSL 1\n#define FSR_EASU_F 1\n#define FSR_RCAS_F 1\n{FFX_A}\n{}", PASSES.replace("//#ffx_fsr1.h", FFX_FSR1));
    let (mut code, mut said) = (None, None);
    // SAFETY: the text and places for the answers are there for as long as the call.
    let done = unsafe { D3DCompile(source.as_ptr().cast(), source.len(), s!("fsr1"), None, None, entry, s!("cs_5_0"), D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &mut code, Some(&mut said)) };
    done.map_err(|e| {
        // SAFETY: the blob says how long it is.
        let why = said.map(|b| unsafe { String::from_utf8_lossy(std::slice::from_raw_parts(b.GetBufferPointer().cast(), b.GetBufferSize())).into_owned() });
        format!("compiling FSR 1: {e} {}", why.unwrap_or_default())
    })?;
    Ok(code.expect("compiled without an error"))
}

impl Upscaler {
    pub fn new(device: &ID3D11Device) -> Result<Upscaler, String> {
        let said = |what: &'static str| move |e: windows::core::Error| format!("{what}: {e}");
        let shader = |entry| {
            let code = compiled(entry)?;
            let mut shader = None;
            // SAFETY: the blob says how long it is, and there is a place for the answer.
            unsafe { device.CreateComputeShader(std::slice::from_raw_parts(code.GetBufferPointer().cast(), code.GetBufferSize()), None, Some(&mut shader)) }.map_err(said("CreateComputeShader"))?;
            Ok::<_, String>(shader.expect("made without an error"))
        };
        let (mut edge, mut numbers) = (None, None);
        let sampler = D3D11_SAMPLER_DESC {
            Filter: D3D11_FILTER_MIN_MAG_MIP_POINT,
            AddressU: D3D11_TEXTURE_ADDRESS_CLAMP,
            AddressV: D3D11_TEXTURE_ADDRESS_CLAMP,
            AddressW: D3D11_TEXTURE_ADDRESS_CLAMP,
            ..Default::default()
        };
        let buffer = D3D11_BUFFER_DESC { ByteWidth: size_of::<Numbers>() as u32, Usage: D3D11_USAGE_DEFAULT, BindFlags: D3D11_BIND_CONSTANT_BUFFER.0 as u32, ..Default::default() };
        // SAFETY: the descriptions are there for as long as the calls, with places for the answers.
        unsafe {
            device.CreateSamplerState(&sampler, Some(&mut edge)).map_err(said("CreateSamplerState"))?;
            device.CreateBuffer(&buffer, None, Some(&mut numbers)).map_err(said("CreateBuffer"))?;
        }
        Ok(Upscaler { easu: shader(s!("Easu"))?, rcas: shader(s!("Rcas"))?, edge: edge.expect("made without an error"), numbers: numbers.expect("made without an error"), made: None, cannot: None })
    }

    /// Whether it was at work on the last picture.
    pub fn on(&self) -> bool {
        self.made.is_some()
    }

    /// Not for the sizes it has failed for, which is some 270 MB to ask for in vain at every picture.
    pub fn can(&self, from: Size, to: Size) -> bool {
        self.cannot != Some((from, to))
    }

    /// Lets go of what it draws into, which at the size of a sharp headset is some 270 MB.
    pub fn rest(&mut self) {
        self.made = None;
    }

    /// The picture of both eyes in `picture`, side by side and each `from` large, with each eye `to` large. It is there until the
    /// next one.
    pub fn draw(&mut self, device: &ID3D11Device, context: &ID3D11DeviceContext, picture: &ID3D11Texture2D, from: Size, to: Size) -> Result<ID3D11Texture2D, String> {
        if self.made.as_ref().is_none_or(|m| m.sizes != (from, to)) {
            // Two at once may be more than the graphics card has room for.
            self.made = None;
            self.made = Some(Made::new(device, from, to).inspect_err(|_| self.cannot = Some((from, to)))?);
        }
        let made = self.made.as_ref().expect("made just above");
        let mut numbers = Numbers { con: easu(from, to), size: [to.0, to.1], at: [0, 0], sharp: [(-SOFTER).exp2().to_bits(), 0, 0, 0] };
        let pass = |shader: &ID3D11ComputeShader, view: &ID3D11ShaderResourceView, into: &ID3D11UnorderedAccessView| {
            // SAFETY: all of this device's own. What is read is not written to meanwhile.
            unsafe {
                context.CSSetUnorderedAccessViews(0, 1, Some(&Some(into.clone())), None);
                context.CSSetShaderResources(0, Some(&[Some(view.clone())]));
                context.CSSetShader(shader, None);
                context.Dispatch(to.0.div_ceil(GROUP), to.1.div_ceil(GROUP), 1);
                context.CSSetUnorderedAccessViews(0, 1, Some(&None), None);
                context.CSSetShaderResources(0, Some(&[None]));
            }
        };
        for eye in 0..2 {
            numbers.at[0] = eye * to.0;
            let part = D3D11_BOX { left: eye * from.0, top: 0, front: 0, right: (eye + 1) * from.0, bottom: from.1, back: 1 };
            // SAFETY: an eye by itself, so that nothing of the other one is mixed in at the seam. The part is within the picture.
            unsafe {
                context.CopySubresourceRegion(&made.eye, 0, 0, 0, 0, picture, 0, Some(&part));
                context.UpdateSubresource(&self.numbers, 0, None, (&raw const numbers).cast(), 0, 0);
                context.CSSetConstantBuffers(0, Some(&[Some(self.numbers.clone())]));
                context.CSSetSamplers(0, Some(&[Some(self.edge.clone())]));
            }
            pass(&self.easu, &made.eye_view, &made.large_into);
            pass(&self.rcas, &made.large_view, &made.both_into);
        }
        Ok(made.both.clone())
    }
}

impl Made {
    fn new(device: &ID3D11Device, from: Size, to: Size) -> Result<Made, String> {
        if to.0 * 2 > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || to.1 > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION {
            return Err(format!("both eyes in one picture are over the {D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION} pixels Direct3D 11 has room for"));
        }
        let said = |what: &'static str| move |e: windows::core::Error| format!("{what}: {e}");
        let texture = |size: Size, bind: D3D11_BIND_FLAG| {
            let desc = D3D11_TEXTURE2D_DESC {
                Width: size.0,
                Height: size.1,
                MipLevels: 1,
                ArraySize: 1,
                Format: DXGI_FORMAT_R8G8B8A8_UNORM,
                SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
                Usage: D3D11_USAGE_DEFAULT,
                BindFlags: bind.0 as u32,
                ..Default::default()
            };
            let mut texture = None;
            // SAFETY: the description is there for as long as the call, with a place for the answer.
            unsafe { device.CreateTexture2D(&desc, None, Some(&mut texture)) }.map_err(said("CreateTexture2D"))?;
            Ok::<ID3D11Texture2D, String>(texture.expect("made without an error"))
        };
        let read = |texture: &ID3D11Texture2D| {
            let mut view = None;
            // SAFETY: as above.
            unsafe { device.CreateShaderResourceView(&texture.cast::<ID3D11Resource>().expect("a texture is one"), None, Some(&mut view)) }.map_err(said("CreateShaderResourceView"))?;
            Ok::<ID3D11ShaderResourceView, String>(view.expect("made without an error"))
        };
        let write = |texture: &ID3D11Texture2D| {
            let mut view = None;
            // SAFETY: as above.
            unsafe { device.CreateUnorderedAccessView(&texture.cast::<ID3D11Resource>().expect("a texture is one"), None, Some(&mut view)) }.map_err(said("CreateUnorderedAccessView"))?;
            Ok::<ID3D11UnorderedAccessView, String>(view.expect("made without an error"))
        };
        let eye = texture(from, D3D11_BIND_SHADER_RESOURCE)?;
        let large = texture(to, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS)?;
        let both = texture((to.0 * 2, to.1), D3D11_BIND_UNORDERED_ACCESS)?;
        Ok(Made { sizes: (from, to), eye_view: read(&eye)?, eye, large_view: read(&large)?, large_into: write(&large)?, both_into: write(&both)?, both })
    }
}

#[cfg(test)]
mod tests {
    use openxr::sys::platform::LUID as XrLuid;
    use windows::Win32::Graphics::Direct3D::D3D_FEATURE_LEVEL_11_0;
    use windows::Win32::Graphics::Dxgi::{CreateDXGIFactory1, IDXGIAdapter1, IDXGIFactory4};

    use super::super::gpu::Gpu;
    use super::*;

    fn on(adapter: impl FnOnce(&IDXGIFactory4) -> IDXGIAdapter1) -> Gpu {
        let luid = unsafe { adapter(&CreateDXGIFactory1().unwrap()).GetDesc1().unwrap().AdapterLuid };
        Gpu::on(XrLuid { LowPart: luid.LowPart, HighPart: luid.HighPart }, D3D_FEATURE_LEVEL_11_0.0).unwrap()
    }

    fn warp() -> Gpu {
        on(|f| unsafe { f.EnumWarpAdapter() }.unwrap())
    }

    /// A picture of both eyes, each `size`, with what `of` says of each pixel.
    fn picture(gpu: &Gpu, size: Size, of: impl Fn(u32, u32) -> [u8; 4]) -> ID3D11Texture2D {
        let bytes: Vec<u8> = (0..size.1).flat_map(|y| (0..size.0 * 2).map(move |x| (x, y))).flat_map(|(x, y)| of(x, y)).collect();
        let desc = D3D11_TEXTURE2D_DESC { Width: size.0 * 2, Height: size.1, MipLevels: 1, ArraySize: 1, Format: DXGI_FORMAT_R8G8B8A8_UNORM, SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 }, ..Default::default() };
        let data = D3D11_SUBRESOURCE_DATA { pSysMem: bytes.as_ptr().cast(), SysMemPitch: size.0 * 8, SysMemSlicePitch: 0 };
        let mut texture = None;
        unsafe { gpu.device.CreateTexture2D(&desc, Some(&data), Some(&mut texture)) }.unwrap();
        texture.unwrap()
    }

    fn pixels(gpu: &Gpu, texture: &ID3D11Texture2D) -> (u32, Vec<[u8; 4]>) {
        unsafe {
            let mut desc = D3D11_TEXTURE2D_DESC::default();
            texture.GetDesc(&mut desc);
            (desc.Usage, desc.BindFlags, desc.CPUAccessFlags) = (D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ.0 as u32);
            let mut read = None;
            gpu.device.CreateTexture2D(&desc, None, Some(&mut read)).unwrap();
            let read: ID3D11Texture2D = read.unwrap();
            gpu.context.CopyResource(&read, texture);
            let mut at = D3D11_MAPPED_SUBRESOURCE::default();
            gpu.context.Map(&read, 0, D3D11_MAP_READ, 0, Some(&mut at)).unwrap();
            let row = |y: u32| std::slice::from_raw_parts(at.pData.cast::<u8>().add((y * at.RowPitch) as usize).cast::<[u8; 4]>(), desc.Width as usize);
            (desc.Width, (0..desc.Height).flat_map(|y| row(y).to_vec()).collect())
        }
    }

    #[test]
    fn each_eye_is_made_larger_by_itself_with_its_colours_and_edges_as_they_were() {
        let gpu = warp();
        let (red, blue) = ([200, 10, 20, 255], [10, 20, 200, 255]);
        let from = picture(&gpu, (50, 40), |x, _| if x < 50 { red } else { blue });
        let mut upscaler = Upscaler::new(&gpu.device).unwrap();
        // Again at another size, as when Automatic changes it.
        for to in [(63, 50), (100, 80)] {
            let (wide, large) = pixels(&gpu, &upscaler.draw(&gpu.device, &gpu.context, &from, (50, 40), to).unwrap());
            assert_eq!((wide, large.len()), (to.0 * 2, (to.0 * 2 * to.1) as usize));
            for (i, pixel) in large.iter().enumerate() {
                let want = if i as u32 % wide < to.0 { red } else { blue };
                assert!(pixel.iter().zip(want).all(|(a, b)| a.abs_diff(b) <= 1), "{pixel:?} at {}, {}", i as u32 % wide, i as u32 / wide);
            }
        }
    }

    #[test]
    fn what_is_in_an_eye_stays_where_it_was() {
        let gpu = warp();
        // A white square on grey, a quarter in from the left and the top.
        let from = picture(&gpu, (80, 80), |x, y| if (20..40).contains(&(x % 80)) && (20..40).contains(&y) { [255; 4] } else { [90, 90, 90, 255] });
        let (wide, large) = pixels(&gpu, &Upscaler::new(&gpu.device).unwrap().draw(&gpu.device, &gpu.context, &from, (80, 80), (100, 100)).unwrap());
        for eye in 0..2 {
            let bright: Vec<(u32, u32)> = (0..100).flat_map(|y| (0..100).map(move |x| (x, y))).filter(|(x, y)| large[(y * wide + eye * 100 + x) as usize][0] > 172).collect();
            let (x, y): (Vec<u32>, Vec<u32>) = bright.into_iter().unzip();
            assert_eq!([x.iter().min(), x.iter().max(), y.iter().min(), y.iter().max()].map(|v| *v.unwrap()), [25, 49, 25, 49]);
        }
    }

    /// What the passes take on this PC's own card, by the card's clock. Not with anything else on it.
    #[test]
    #[ignore = "needs the graphics card to itself"]
    fn how_long_it_takes_on_this_card() {
        let gpu = on(|f| unsafe { f.EnumAdapters1(0) }.unwrap());
        let query = |kind| {
            let mut q = None;
            unsafe { gpu.device.CreateQuery(&D3D11_QUERY_DESC { Query: kind, MiscFlags: 0 }, Some(&mut q)) }.unwrap();
            q.unwrap()
        };
        let mut upscaler = Upscaler::new(&gpu.device).unwrap();
        for to in [(2064u32, 2208u32), (4128, 4416)] {
            for percent in [80, 60] {
                let from = (to.0 * percent / 100 / 8 * 8, to.1 * percent / 100 / 8 * 8);
                let small = picture(&gpu, from, |x, y| [(x * 7) as u8, (y * 5) as u8, (x ^ y) as u8, 255]);
                let mut took = Vec::new();
                for _ in 0..200 {
                    let (whole, start, end): (ID3D11Query, ID3D11Query, ID3D11Query) = (query(D3D11_QUERY_TIMESTAMP_DISJOINT), query(D3D11_QUERY_TIMESTAMP), query(D3D11_QUERY_TIMESTAMP));
                    unsafe {
                        gpu.context.Begin(&whole);
                        gpu.context.End(&start);
                        upscaler.draw(&gpu.device, &gpu.context, &small, from, to).unwrap();
                        gpu.context.End(&end);
                        gpu.context.End(&whole);
                        fn answer<T: Default>(gpu: &Gpu, q: &ID3D11Query) -> T {
                            let mut a = T::default();
                            while unsafe { gpu.context.GetData(q, Some((&raw mut a).cast()), size_of::<T>() as u32, 0) }.is_err() || unsafe { gpu.context.GetData(q, None, 0, 0) }.is_err() {}
                            a
                        }
                        // GetData answers S_FALSE as a success, so the end is waited for before anything is read.
                        gpu.context.Flush();
                        std::thread::sleep(std::time::Duration::from_millis(8));
                        let clock: D3D11_QUERY_DATA_TIMESTAMP_DISJOINT = answer(&gpu, &whole);
                        let (a, b): (u64, u64) = (answer(&gpu, &start), answer(&gpu, &end));
                        if !clock.Disjoint.as_bool() && clock.Frequency > 0 && b > a && a > 0 {
                            took.push((b - a) as f64 * 1000.0 / clock.Frequency as f64);
                        }
                    }
                }
                took.sort_by(f64::total_cmp);
                println!("{}x{} to {}x{}: median {:.3} ms, 95th {:.3} ms, of {}", from.0, from.1, to.0, to.1, took[took.len() / 2], took[took.len() * 95 / 100], took.len());
            }
        }
    }
}
