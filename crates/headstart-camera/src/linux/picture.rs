// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The pictures the device takes: YUYV, two bytes a pixel, its rows tightly packed. Both sides
//! of every picture here are even.

pub fn black((w, h): (u32, u32)) -> Vec<u8> {
    [16, 128].repeat(w as usize * h as usize)
}

/// Writes an NV12 picture of size `from` over `out`, a YUYV one of size `to`: as it is where they
/// are alike, or else as large as fits with black beside it.
pub fn yuyv(nv12: &[u8], from: (usize, usize), out: &mut Vec<u8>, to: (u32, u32)) {
    let (fw, fh) = from;
    let (tw, th) = (to.0 as usize, to.1 as usize);
    out.resize(tw * th * 2, 0);
    let (luma, chroma) = nv12.split_at(fw * fh);
    if from == (tw, th) {
        for (y, row) in out.chunks_exact_mut(tw * 2).enumerate() {
            let (l, c) = (&luma[y * fw..][..fw], &chroma[y / 2 * fw..][..fw]);
            for ((o, l), c) in row.chunks_exact_mut(4).zip(l.chunks_exact(2)).zip(c.chunks_exact(2)) {
                o.copy_from_slice(&[l[0], c[0], l[1], c[1]]);
            }
        }
        return;
    }
    let (w, h) = if fw * th > fh * tw { (tw, (fh * tw / fw) & !1) } else { ((fw * th / fh) & !1, th) };
    let (left, top) = (((tw - w) / 2) & !1, (th - h) / 2);
    for (y, row) in out.chunks_exact_mut(tw * 2).enumerate() {
        if !(top..top + h).contains(&y) {
            row.chunks_exact_mut(2).for_each(|p| p.copy_from_slice(&[16, 128]));
            continue;
        }
        let from_y = (y - top) * fh / h;
        for (pair, o) in row.chunks_exact_mut(4).enumerate() {
            let x = pair * 2;
            if !(left..left + w).contains(&x) {
                o.copy_from_slice(&[16, 128, 16, 128]);
                continue;
            }
            let at = |x: usize| (x - left) * fw / w;
            let colour = from_y / 2 * fw + (at(x) & !1);
            o.copy_from_slice(&[luma[from_y * fw + at(x)], chroma[colour], luma[from_y * fw + at(x + 1)], chroma[colour + 1]]);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_picture_of_the_device_s_size_is_only_laid_out_anew() {
        let mut out = vec![9; 3];
        yuyv(&[1, 2, 3, 4, 50, 60], (2, 2), &mut out, (2, 2));
        assert_eq!(out, [1, 50, 2, 60, 3, 50, 4, 60]);
    }

    #[test]
    fn a_picture_of_another_size_fits_with_black_beside_it() {
        // 16x16 white into 32x16 and 16x32, and down to 8x8.
        let white: Vec<u8> = [vec![235; 256], vec![128; 128]].concat();
        let luma = |to: (u32, u32)| {
            let mut out = Vec::new();
            yuyv(&white, (16, 16), &mut out, to);
            assert_eq!(out.len(), to.0 as usize * to.1 as usize * 2);
            out.chunks_exact(2).map(|p| p[0]).collect::<Vec<u8>>()
        };
        let wide = luma((32, 16));
        assert_eq!(wide[..32], [[16; 8].as_slice(), &[235; 16], &[16; 8]].concat());
        let tall = luma((16, 32));
        assert!(tall[..16 * 8].iter().all(|v| *v == 16) && tall[16 * 8..16 * 24].iter().all(|v| *v == 235) && tall[16 * 24..].iter().all(|v| *v == 16));
        assert!(luma((8, 8)).iter().all(|v| *v == 235));
    }

    #[test]
    fn every_even_size_fits_every_other() {
        let mut out = Vec::new();
        for (fw, fh) in [(16, 16), (1280, 720), (640, 480), (18, 400), (400, 18)] {
            let nv12 = vec![100; fw * fh / 2 * 3];
            for to in [(16, 16), (640, 480), (1920, 1080), (22, 300), (302, 20)] {
                yuyv(&nv12, (fw, fh), &mut out, to);
            }
        }
    }
}
