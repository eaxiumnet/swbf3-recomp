//! Band-limited resampling (windowed sinc, Blackman window) for any rate
//! ratio. Slow but plenty for voice lines and effects (a few seconds each).

const HALF_TAPS: i64 = 24;

fn sinc(x: f64) -> f64 {
    if x.abs() < 1e-12 {
        1.0
    } else {
        let px = std::f64::consts::PI * x;
        px.sin() / px
    }
}

fn blackman(t: f64) -> f64 {
    // t in [-1, 1]
    let a = std::f64::consts::PI * (t + 1.0);
    0.42 - 0.5 * a.cos() + 0.08 * (2.0 * a).cos()
}

/// Resample mono PCM from `from` Hz to `to` Hz.
pub fn resample(pcm: &[i16], from: u32, to: u32) -> Vec<i16> {
    if from == to || pcm.is_empty() {
        return pcm.to_vec();
    }
    let ratio = to as f64 / from as f64;
    // cutoff below the lower Nyquist
    let cutoff = ratio.min(1.0) * 0.95;
    let out_len = ((pcm.len() as f64) * ratio).round() as usize;
    let mut out = Vec::with_capacity(out_len);
    let half = (HALF_TAPS as f64 / cutoff).ceil() as i64;
    for n in 0..out_len {
        let t = n as f64 / ratio; // position in input samples
        let center = t.floor() as i64;
        let mut acc = 0.0;
        let mut wsum = 0.0;
        for k in center - half + 1..=center + half {
            if k < 0 || k as usize >= pcm.len() {
                continue;
            }
            let d = t - k as f64;
            let w = cutoff * sinc(cutoff * d) * blackman((d / half as f64).clamp(-1.0, 1.0));
            acc += pcm[k as usize] as f64 * w;
            wsum += w;
        }
        // normalise DC gain (also fixes the edges)
        let v = if wsum.abs() > 1e-9 { acc / wsum } else { 0.0 };
        out.push(v.round().clamp(-32768.0, 32767.0) as i16);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn keeps_a_tone() {
        let src: Vec<i16> = (0..22050)
            .map(|i| ((i as f64 * 440.0 * 2.0 * std::f64::consts::PI / 22050.0).sin() * 10000.0) as i16)
            .collect();
        let out = resample(&src, 22050, 32000);
        assert_eq!(out.len(), 32000);
        let want: Vec<i16> = (0..32000)
            .map(|i| ((i as f64 * 440.0 * 2.0 * std::f64::consts::PI / 32000.0).sin() * 10000.0) as i16)
            .collect();
        let snr = crate::snr_db(&want[100..31900], &out[100..31900]);
        assert!(snr > 40.0, "snr {snr}");
    }
}
