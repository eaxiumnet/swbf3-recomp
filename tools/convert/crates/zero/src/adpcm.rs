//! Sample decoders for the Zero engine's sound banks and streams.
//! `format` 1 = PS2 SPU2 ADPCM (VAG), 2 = 16-bit PCM LE, 4/5 = IMA ADPCM in
//! 36-byte blocks of 64 samples (Xbox / PC). Adapted from openbf
//! `bake/src/adpcm.rs` (MIT).

const VAG_FILTERS: [(i32, i32); 5] = [(0, 0), (60, 0), (115, -52), (98, -55), (122, -60)];

/// PS2 SPU2 ADPCM: 16-byte blocks of [filter<<4|shift][flags][14 bytes = 28 nibbles, low first].
pub fn decode_vag(adpcm: &[u8]) -> Vec<i16> {
    let mut out = Vec::with_capacity(adpcm.len() / 16 * 28);
    let (mut h1, mut h2) = (0i32, 0i32);
    for block in adpcm.chunks_exact(16) {
        let shift = (block[0] & 0x0F) as i32;
        let (f0, f1) = VAG_FILTERS[((block[0] >> 4) as usize).min(4)];
        for i in 0..28 {
            let byte = block[2 + i / 2];
            let nib = if i % 2 == 0 { byte & 0x0F } else { byte >> 4 };
            let s = (((nib as i32) << 12) as i16 as i32) >> shift;
            let pcm = (s + (h1 * f0 + h2 * f1) / 64).clamp(-32768, 32767);
            h2 = h1;
            h1 = pcm;
            out.push(pcm as i16);
        }
    }
    out
}

const IMA_STEP: [i32; 89] = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724,
    796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026,
    4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500,
    20350, 22385, 24623, 27086, 29794, 32767,
];
const IMA_INDEX: [i32; 16] = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8];

/// IMA ADPCM, mono, 36-byte blocks: [i16 predictor][u8 step index][pad][32 bytes = 63 nibbles used] -> 64 samples.
pub fn decode_ima(adpcm: &[u8]) -> Vec<i16> {
    let mut out = Vec::with_capacity(adpcm.len() / 36 * 64);
    for blk in adpcm.chunks_exact(36) {
        let mut pred = i16::from_le_bytes([blk[0], blk[1]]) as i32;
        let mut idx = blk[2].min(88) as i32;
        out.push(pred as i16);
        for i in 0..63 {
            let byte = blk[4 + i / 2];
            let nib = if i % 2 == 0 { byte & 0x0F } else { byte >> 4 };
            let step = IMA_STEP[idx as usize];
            let mut diff = step >> 3;
            if nib & 4 != 0 {
                diff += step;
            }
            if nib & 2 != 0 {
                diff += step >> 1;
            }
            if nib & 1 != 0 {
                diff += step >> 2;
            }
            pred = if nib & 8 != 0 { pred - diff } else { pred + diff }.clamp(-32768, 32767);
            idx = (idx + IMA_INDEX[nib as usize]).clamp(0, 88);
            out.push(pred as i16);
        }
    }
    out
}

/// Stereo IMA ADPCM (PC/Xbox streams): 72-byte blocks = left header, right header, then the
/// two channels' 4-byte data words taking turns (openbf `mungefs/src/stream.rs` notes).
/// Returns interleaved L/R samples, 64 frames per block.
pub fn decode_ima_stereo(adpcm: &[u8]) -> Vec<i16> {
    let mut out = Vec::with_capacity(adpcm.len() / 72 * 128);
    let mut ch = [[0u8; 36]; 2];
    for blk in adpcm.chunks_exact(72) {
        for c in 0..2 {
            ch[c][..4].copy_from_slice(&blk[c * 4..c * 4 + 4]);
            for w in 0..8 {
                let src = 8 + (w * 2 + c) * 4;
                ch[c][4 + w * 4..8 + w * 4].copy_from_slice(&blk[src..src + 4]);
            }
        }
        let (l, r) = (decode_ima(&ch[0]), decode_ima(&ch[1]));
        for i in 0..l.len() {
            out.push(l[i]);
            out.push(r[i]);
        }
    }
    out
}

/// Decode one mono sample of a bank or stream by its `format`.
pub fn decode(format: u32, raw: &[u8]) -> Option<Vec<i16>> {
    match format {
        1 => Some(decode_vag(raw)),
        2 => Some(raw.chunks_exact(2).map(|c| i16::from_le_bytes([c[0], c[1]])).collect()),
        4 | 5 => Some(decode_ima(raw)),
        _ => None,
    }
}

/// PS2 stereo stream: `block`-byte runs of SPU2 ADPCM, a left block then a right block
/// (openbf `audio/src/stream.rs`, measured on BF1 NAB.LVL). Returns interleaved L/R.
pub fn decode_vag_stereo(raw: &[u8], block: usize) -> Vec<i16> {
    let (mut l, mut r) = (Vec::new(), Vec::new());
    for (i, b) in raw.chunks(block.max(16)).enumerate() {
        if i % 2 == 0 { l.extend_from_slice(b) } else { r.extend_from_slice(b) }
    }
    let (l, r) = (decode_vag(&l), decode_vag(&r));
    let n = l.len().min(r.len());
    let mut out = Vec::with_capacity(n * 2);
    for i in 0..n {
        out.push(l[i]);
        out.push(r[i]);
    }
    out
}

/// Decode a sample or segment with `channels` interleaved channels, where supported
/// (mono: every format; stereo: IMA, and PS2 ADPCM in `block`-byte runs). Returns
/// interleaved samples.
pub fn decode_channels(format: u32, channels: u32, block: u32, raw: &[u8]) -> Option<Vec<i16>> {
    match channels {
        0 | 1 => decode(format, raw),
        2 if format == 4 || format == 5 => Some(decode_ima_stereo(raw)),
        2 if format == 1 => Some(decode_vag_stereo(raw, block as usize)),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn vag_silence_and_length() {
        let block = [0u8; 32];
        assert_eq!(decode_vag(&block), vec![0; 56]);
    }
    #[test]
    fn ima_block_length() {
        let mut b = [0u8; 36];
        b[0..2].copy_from_slice(&100i16.to_le_bytes());
        let o = decode_ima(&b);
        assert_eq!(o.len(), 64);
        assert_eq!(o[0], 100);
    }
}
