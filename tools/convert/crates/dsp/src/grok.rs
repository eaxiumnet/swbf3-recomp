//! DSP-ADPCM coefficient search and frame encoder.
//!
//! Rust port of `grok.c` from https://github.com/jackoalan/gc-dspadpcm-encode
//! (MIT, Copyright (c) 2015 Jack Andersen; full notice in
//! `LICENSES/gc-dspadpcm-encode.txt`). grok.c credits BrawlLib's
//! AudioConverter.cs. The arithmetic is kept step for step so the output
//! matches the C tool; only the C pointer tricks (negative indices into the
//! previous history block) became explicit offsets.

type TVec = [f64; 3];

/// `pcm` holds 28 samples: [0..14) previous block, [14..28) current block.
fn inner_product_merge(out: &mut TVec, pcm: &[i16; 28]) {
    for i in 0..=2 {
        out[i] = 0.0;
        for x in 0..14 {
            out[i] -= pcm[14 + x - i] as f64 * pcm[14 + x] as f64;
        }
    }
}

fn outer_product_merge(out: &mut [TVec; 3], pcm: &[i16; 28]) {
    for x in 1..=2 {
        for y in 1..=2 {
            out[x][y] = 0.0;
            for z in 0..14 {
                out[x][y] += pcm[14 + z - x] as f64 * pcm[14 + z - y] as f64;
            }
        }
    }
}

fn analyze_ranges(mtx: &mut [TVec; 3], idx: &mut [usize; 3]) -> bool {
    let mut recips = [0f64; 3];
    for x in 1..=2 {
        let val = mtx[x][1].abs().max(mtx[x][2].abs());
        if val < f64::EPSILON {
            return true;
        }
        recips[x] = 1.0 / val;
    }
    let mut max_index = 0usize;
    for i in 1..=2 {
        for x in 1..i {
            let mut tmp = mtx[x][i];
            for y in 1..x {
                tmp -= mtx[x][y] * mtx[y][i];
            }
            mtx[x][i] = tmp;
        }
        let mut val = 0.0;
        for x in i..=2 {
            let mut tmp = mtx[x][i];
            for y in 1..i {
                tmp -= mtx[x][y] * mtx[y][i];
            }
            mtx[x][i] = tmp;
            let t = tmp.abs() * recips[x];
            if t >= val {
                val = t;
                max_index = x;
            }
        }
        if max_index != i {
            for y in 1..=2 {
                let t = mtx[max_index][y];
                mtx[max_index][y] = mtx[i][y];
                mtx[i][y] = t;
            }
            recips[max_index] = recips[i];
        }
        idx[i] = max_index;
        if mtx[i][i] == 0.0 {
            return true;
        }
        if i != 2 {
            let t = 1.0 / mtx[i][i];
            for x in i + 1..=2 {
                mtx[x][i] *= t;
            }
        }
    }
    let (mut min, mut max) = (1.0e10f64, 0.0f64);
    for i in 1..=2 {
        let t = mtx[i][i].abs();
        if t < min {
            min = t;
        }
        if t > max {
            max = t;
        }
    }
    min / max < 1.0e-10
}

fn bidirectional_filter(mtx: &[TVec; 3], idx: &[usize; 3], out: &mut TVec) {
    let mut x = 0usize;
    for i in 1..=2 {
        let index = idx[i];
        let mut tmp = out[index];
        out[index] = out[i];
        if x != 0 {
            for y in x..i {
                tmp -= out[y] * mtx[i][y];
            }
        } else if tmp != 0.0 {
            x = i;
        }
        out[i] = tmp;
    }
    for i in (1..=2).rev() {
        let mut tmp = out[i];
        for y in i + 1..=2 {
            tmp -= out[y] * mtx[i][y];
        }
        out[i] = tmp / mtx[i][i];
    }
    out[0] = 1.0;
}

fn quadratic_merge(v: &mut TVec) -> bool {
    let v2 = v[2];
    let tmp = 1.0 - v2 * v2;
    if tmp == 0.0 {
        return true;
    }
    let v0 = (v[0] - v2 * v2) / tmp;
    let v1 = (v[1] - v[1] * v2) / tmp;
    v[0] = v0;
    v[1] = v1;
    v1.abs() > 1.0
}

fn finish_record(inp: &mut TVec, out: &mut TVec) {
    for z in 1..=2 {
        if inp[z] >= 1.0 {
            inp[z] = 0.9999999999;
        } else if inp[z] <= -1.0 {
            inp[z] = -0.9999999999;
        }
    }
    out[0] = 1.0;
    out[1] = inp[2] * inp[1] + inp[1];
    out[2] = inp[2];
}

fn matrix_filter(src: &TVec, dst: &mut TVec) {
    let mut mtx = [[0f64; 3]; 3];
    mtx[2][0] = 1.0;
    for i in 1..=2 {
        mtx[2][i] = -src[i];
    }
    for i in (1..=2).rev() {
        let val = 1.0 - mtx[i][i] * mtx[i][i];
        for y in 1..=i {
            mtx[i - 1][y] = (mtx[i][i] * mtx[i][y] + mtx[i][y]) / val;
        }
    }
    dst[0] = 1.0;
    for i in 1..=2 {
        dst[i] = 0.0;
        for y in 1..=i {
            dst[i] += mtx[i][y] * dst[i - y];
        }
    }
}

fn merge_finish_record(src: &TVec, dst: &mut TVec) {
    let mut tmp = [0f64; 3];
    let mut val = src[0];
    dst[0] = 1.0;
    for i in 1..=2 {
        let mut v2 = 0.0;
        for y in 1..i {
            v2 += dst[y] * src[i - y];
        }
        dst[i] = if val > 0.0 { -(v2 + src[i]) / val } else { 0.0 };
        tmp[i] = dst[i];
        for y in 1..i {
            dst[y] += dst[i] * dst[i - y];
        }
        val *= 1.0 - dst[i] * dst[i];
    }
    finish_record(&mut tmp, dst);
}

fn contrast_vectors(s1: &TVec, s2: &TVec) -> f64 {
    let val = (s2[2] * s2[1] + -s2[1]) / (1.0 - s2[2] * s2[2]);
    let val1 = s1[0] * s1[0] + s1[1] * s1[1] + s1[2] * s1[2];
    let val2 = s1[0] * s1[1] + s1[1] * s1[2];
    let val3 = s1[0] * s1[2];
    val1 + 2.0 * val * val2 + 2.0 * (-s2[1] * val + -s2[2]) * val3
}

fn filter_records(best: &mut [TVec; 8], exp: usize, records: &[TVec]) {
    let mut buffer_list = [[0f64; 3]; 8];
    let mut buffer1 = [0i32; 8];
    let mut buffer2 = [0f64; 3];
    for _ in 0..2 {
        for y in 0..exp {
            buffer1[y] = 0;
            buffer_list[y] = [0.0; 3];
        }
        for rec in records {
            let mut index = 0;
            let mut value = 1.0e30;
            for (i, b) in best.iter().enumerate().take(exp) {
                let t = contrast_vectors(b, rec);
                if t < value {
                    value = t;
                    index = i;
                }
            }
            buffer1[index] += 1;
            matrix_filter(rec, &mut buffer2);
            for i in 0..=2 {
                buffer_list[index][i] += buffer2[i];
            }
        }
        for i in 0..exp {
            if buffer1[i] > 0 {
                for y in 0..=2 {
                    buffer_list[i][y] /= buffer1[i] as f64;
                }
            }
        }
        for i in 0..exp {
            let src = buffer_list[i];
            merge_finish_record(&src, &mut best[i]);
        }
    }
}

fn round_clamp(d: f64) -> i16 {
    // C: (short)lround(d) after the 16-bit range check
    if d > 0.0 {
        if d > 32767.0 {
            32767
        } else {
            d.round() as i16
        }
    } else if d < -32768.0 {
        -32768
    } else {
        d.round() as i16
    }
}

/// Find the 8 predictor coefficient pairs for a mono PCM signal.
pub fn correlate_coefs(source: &[i16]) -> [i16; 16] {
    let samples = source.len();
    let mut block = vec![0i16; 0x3800];
    let mut hist = [0i16; 28];
    let mut vec1: TVec = [0.0; 3];
    let mut vec2: TVec;
    let mut mtx = [[0f64; 3]; 3];
    let mut idx = [0usize; 3];
    let mut records: Vec<TVec> = Vec::with_capacity(samples.div_ceil(14) * 2);
    let mut best = [[0f64; 3]; 8];

    let mut pos = 0usize;
    let mut x = samples;
    while x > 0 {
        let frame_samples;
        if x > 0x3800 {
            frame_samples = 0x3800;
            x -= 0x3800;
        } else {
            frame_samples = x;
            let mut z = 0;
            while z < 14 && z + frame_samples < 0x3800 {
                block[frame_samples + z] = 0;
                z += 1;
            }
            x = 0;
        }
        block[..frame_samples].copy_from_slice(&source[pos..pos + frame_samples]);
        pos += frame_samples;

        let mut i = 0;
        while i < frame_samples {
            hist.copy_within(14..28, 0);
            for z in 0..14 {
                // grok.c reads up to 13 samples past the frame end here: the
                // zeroed tail of the block buffer (or stale data at 0x3800).
                hist[14 + z] = block.get(i).copied().unwrap_or(0);
                i += 1;
            }
            inner_product_merge(&mut vec1, &hist);
            if vec1[0].abs() > 10.0 {
                outer_product_merge(&mut mtx, &hist);
                if !analyze_ranges(&mut mtx, &mut idx) {
                    bidirectional_filter(&mtx, &idx, &mut vec1);
                    if !quadratic_merge(&mut vec1) {
                        let mut rec = [0f64; 3];
                        finish_record(&mut vec1, &mut rec);
                        records.push(rec);
                    }
                }
            }
        }
    }

    vec1 = [1.0, 0.0, 0.0];
    for rec in &records {
        matrix_filter(rec, &mut best[0]);
        for y in 1..=2 {
            vec1[y] += best[0][y];
        }
    }
    for y in 1..=2 {
        vec1[y] /= records.len() as f64; // NaN on silence, as in grok.c; handled below
    }
    let v = vec1;
    merge_finish_record(&v, &mut best[0]);

    let mut exp = 1usize;
    let mut w = 0;
    while w < 3 {
        vec2 = [0.0, -1.0, 0.0];
        for i in 0..exp {
            for y in 0..=2 {
                best[exp + i][y] = 0.01 * vec2[y] + best[i][y];
            }
        }
        w += 1;
        exp = 1 << w;
        filter_records(&mut best, exp, &records);
    }

    let mut out = [0i16; 16];
    for z in 0..8 {
        let a = -best[z][1] * 2048.0;
        let b = -best[z][2] * 2048.0;
        out[z * 2] = if a.is_nan() { 0 } else { round_clamp(a) };
        out[z * 2 + 1] = if b.is_nan() { 0 } else { round_clamp(b) };
    }
    out
}

/// Encode one frame. `pcm[0..2]` are the two previous output samples (yn1 is
/// pcm[1]), `pcm[2..16]` the input; on return `pcm[2..16]` holds the decoded
/// samples, so the caller moves pcm[14..16] to pcm[0..2] for the next frame.
pub fn encode_frame(pcm: &mut [i16; 16], sample_count: usize, coefs: &[i16; 16]) -> [u8; 8] {
    let mut in_samples = [[0i32; 16]; 8];
    let mut out_samples = [[0i32; 14]; 8];
    let mut scale = [0i32; 8];
    let mut dist_accum = [0f64; 8];

    for i in 0..8 {
        let (c0, c1) = (coefs[i * 2] as i32, coefs[i * 2 + 1] as i32);
        in_samples[i][0] = pcm[0] as i32;
        in_samples[i][1] = pcm[1] as i32;
        let mut distance: i32 = 0;
        for s in 0..sample_count {
            let v1 = (pcm[s] as i32 * c1 + pcm[s + 1] as i32 * c0) / 2048;
            in_samples[i][s + 2] = v1;
            let v2 = pcm[s + 2] as i32 - v1;
            let v3 = v2.clamp(-32768, 32767);
            if v3.abs() > distance.abs() {
                distance = v3;
            }
        }
        scale[i] = 0;
        while scale[i] <= 12 && (distance > 7 || distance < -8) {
            scale[i] += 1;
            distance /= 2;
        }
        scale[i] = if scale[i] <= 1 { -1 } else { scale[i] - 2 };

        loop {
            scale[i] += 1;
            dist_accum[i] = 0.0;
            let mut index: i32 = 0;
            for s in 0..sample_count {
                let v1 = in_samples[i][s] * c1 + in_samples[i][s + 1] * c0;
                let v2 = ((pcm[s + 2] as i32) << 11).wrapping_sub(v1) / 2048;
                let div = (1i32 << scale[i]) as f64;
                let mut v3 = if v2 > 0 {
                    (v2 as f64 / div + 0.4999999f32 as f64) as i32
                } else {
                    (v2 as f64 / div - 0.4999999f32 as f64) as i32
                };
                if v3 < -8 {
                    let over = -8 - v3;
                    if index < over {
                        index = over;
                    }
                    v3 = -8;
                } else if v3 > 7 {
                    let over = v3 - 7;
                    if index < over {
                        index = over;
                    }
                    v3 = 7;
                }
                out_samples[i][s] = v3;
                let e = (v1 + ((v3 * (1 << scale[i])) << 11) + 1024) >> 11;
                let e = e.clamp(-32768, 32767);
                in_samples[i][s + 2] = e;
                let d = pcm[s + 2] as i32 - e;
                dist_accum[i] += d as f64 * d as f64;
            }
            let mut xx = index + 8;
            while xx > 256 {
                scale[i] += 1;
                if scale[i] >= 12 {
                    scale[i] = 11;
                }
                xx >>= 1;
            }
            if !(scale[i] < 12 && index > 1) {
                break;
            }
        }
    }

    let mut best = 0;
    let mut min = f64::MAX;
    for (i, d) in dist_accum.iter().enumerate() {
        if *d < min {
            min = *d;
            best = i;
        }
    }
    for s in 0..sample_count {
        pcm[s + 2] = in_samples[best][s + 2] as i16;
    }
    let mut out = [0u8; 8];
    out[0] = ((best as i32) << 4 | (scale[best] & 0xF)) as u8;
    for s in sample_count..14 {
        out_samples[best][s] = 0;
    }
    for y in 0..7 {
        out[y + 1] = ((out_samples[best][y * 2] << 4) | (out_samples[best][y * 2 + 1] & 0xF)) as u8;
    }
    out
}
