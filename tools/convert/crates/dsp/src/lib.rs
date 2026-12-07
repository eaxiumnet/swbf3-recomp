//! Nintendo DSP-ADPCM (`.dsp`) for Star Wars Battlefront III (Wii r2.91120a).
//!
//! Layout of the game's files (measured on all 35,017 files under
//! `assets/bf/sound_wi_v6/`, see `docs/dsp.md`): the standard 0x60-byte
//! big-endian DSPADPCM header, one channel, then 8-byte frames of
//! `[predictor<<4 | scale][7 bytes = 14 signed nibbles]`.
//!
//! The encoder (`encode`) is a Rust port of `grok.c` from
//! jackoalan/gc-dspadpcm-encode (MIT, (c) 2015 Jack Andersen), which itself
//! follows BrawlLib's AudioConverter. See `LICENSES/gc-dspadpcm-encode.txt`.

pub mod grok;
pub mod resample;
pub mod wav;

use std::fmt;

/// Size of the standard header.
pub const HEADER_SIZE: usize = 0x60;
/// PCM samples per 8-byte ADPCM frame.
pub const SAMPLES_PER_FRAME: usize = 14;
/// Nibbles per frame (2 header nibbles + 14 sample nibbles).
pub const NIBBLES_PER_FRAME: u32 = 16;
pub const BYTES_PER_FRAME: usize = 8;

#[derive(Debug)]
pub enum Error {
    Short(usize),
    Format(String),
    Io(std::io::Error),
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Error::Short(n) => write!(f, "file too short ({n} bytes)"),
            Error::Format(s) => write!(f, "{s}"),
            Error::Io(e) => write!(f, "{e}"),
        }
    }
}
impl std::error::Error for Error {}
impl From<std::io::Error> for Error {
    fn from(e: std::io::Error) -> Self {
        Error::Io(e)
    }
}

/// The 0x60-byte DSPADPCM header (all fields big-endian).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Header {
    /// 0x00 number of PCM samples.
    pub num_samples: u32,
    /// 0x04 number of ADPCM nibbles, frame headers included.
    pub num_nibbles: u32,
    /// 0x08 sample rate in Hz.
    pub sample_rate: u32,
    /// 0x0C loop flag (1 = looped).
    pub loop_flag: u16,
    /// 0x0E format (0 = ADPCM).
    pub format: u16,
    /// 0x10 loop start, nibble address.
    pub loop_start: u32,
    /// 0x14 loop end, nibble address.
    pub loop_end: u32,
    /// 0x18 current address, nibble address (2 = first sample nibble).
    pub current_address: u32,
    /// 0x1C 8 coefficient pairs, signed 5.11 fixed point.
    pub coefs: [i16; 16],
    /// 0x3C gain (0 for ADPCM).
    pub gain: u16,
    /// 0x3E initial predictor/scale (= first frame's header byte).
    pub ps: u16,
    /// 0x40 initial history 1.
    pub hist1: i16,
    /// 0x42 initial history 2.
    pub hist2: i16,
    /// 0x44 loop predictor/scale.
    pub loop_ps: u16,
    /// 0x46 loop history 1.
    pub loop_hist1: i16,
    /// 0x48 loop history 2.
    pub loop_hist2: i16,
    /// 0x4A..0x60 reserved (22 bytes; zero in every SWBF3 file).
    pub pad: [u8; 22],
}

fn be16(b: &[u8], o: usize) -> u16 {
    u16::from_be_bytes([b[o], b[o + 1]])
}
fn be32(b: &[u8], o: usize) -> u32 {
    u32::from_be_bytes(b[o..o + 4].try_into().unwrap())
}

/// Nibble count for a sample count (frame headers included).
pub fn nibbles_for_samples(samples: u32) -> u32 {
    let frames = samples / SAMPLES_PER_FRAME as u32;
    let rem = samples % SAMPLES_PER_FRAME as u32;
    frames * NIBBLES_PER_FRAME + if rem > 0 { rem + 2 } else { 0 }
}

/// Nibble address of sample `s` (skips the two header nibbles of each frame).
pub fn nibble_address(sample: u32) -> u32 {
    let frame = sample / SAMPLES_PER_FRAME as u32;
    let rem = sample % SAMPLES_PER_FRAME as u32;
    frame * NIBBLES_PER_FRAME + rem + 2
}

/// Bytes of ADPCM data a nibble count needs.
pub fn data_bytes(num_nibbles: u32) -> usize {
    (num_nibbles as usize).div_ceil(2)
}

impl Header {
    pub fn parse(b: &[u8]) -> Result<Header, Error> {
        if b.len() < HEADER_SIZE {
            return Err(Error::Short(b.len()));
        }
        let mut coefs = [0i16; 16];
        for (i, c) in coefs.iter_mut().enumerate() {
            *c = be16(b, 0x1C + 2 * i) as i16;
        }
        Ok(Header {
            num_samples: be32(b, 0x00),
            num_nibbles: be32(b, 0x04),
            sample_rate: be32(b, 0x08),
            loop_flag: be16(b, 0x0C),
            format: be16(b, 0x0E),
            loop_start: be32(b, 0x10),
            loop_end: be32(b, 0x14),
            current_address: be32(b, 0x18),
            coefs,
            gain: be16(b, 0x3C),
            ps: be16(b, 0x3E),
            hist1: be16(b, 0x40) as i16,
            hist2: be16(b, 0x42) as i16,
            loop_ps: be16(b, 0x44),
            loop_hist1: be16(b, 0x46) as i16,
            loop_hist2: be16(b, 0x48) as i16,
            pad: b[0x4A..0x60].try_into().unwrap(),
        })
    }

    pub fn to_bytes(&self) -> [u8; HEADER_SIZE] {
        let mut o = [0u8; HEADER_SIZE];
        o[0x00..0x04].copy_from_slice(&self.num_samples.to_be_bytes());
        o[0x04..0x08].copy_from_slice(&self.num_nibbles.to_be_bytes());
        o[0x08..0x0C].copy_from_slice(&self.sample_rate.to_be_bytes());
        o[0x0C..0x0E].copy_from_slice(&self.loop_flag.to_be_bytes());
        o[0x0E..0x10].copy_from_slice(&self.format.to_be_bytes());
        o[0x10..0x14].copy_from_slice(&self.loop_start.to_be_bytes());
        o[0x14..0x18].copy_from_slice(&self.loop_end.to_be_bytes());
        o[0x18..0x1C].copy_from_slice(&self.current_address.to_be_bytes());
        for (i, c) in self.coefs.iter().enumerate() {
            o[0x1C + 2 * i..0x1E + 2 * i].copy_from_slice(&c.to_be_bytes());
        }
        o[0x3C..0x3E].copy_from_slice(&self.gain.to_be_bytes());
        o[0x3E..0x40].copy_from_slice(&self.ps.to_be_bytes());
        o[0x40..0x42].copy_from_slice(&self.hist1.to_be_bytes());
        o[0x42..0x44].copy_from_slice(&self.hist2.to_be_bytes());
        o[0x44..0x46].copy_from_slice(&self.loop_ps.to_be_bytes());
        o[0x46..0x48].copy_from_slice(&self.loop_hist1.to_be_bytes());
        o[0x48..0x4A].copy_from_slice(&self.loop_hist2.to_be_bytes());
        o[0x4A..0x60].copy_from_slice(&self.pad);
        o
    }

    /// Fields every SWBF3 file agrees on; returns the first rule broken.
    pub fn check(&self) -> Result<(), String> {
        if self.format != 0 {
            return Err(format!("format {} (not ADPCM)", self.format));
        }
        if self.num_nibbles != nibbles_for_samples(self.num_samples) {
            return Err(format!(
                "nibbles {} != {} for {} samples",
                self.num_nibbles,
                nibbles_for_samples(self.num_samples),
                self.num_samples
            ));
        }
        if self.current_address != 2 {
            return Err(format!("current address {}", self.current_address));
        }
        Ok(())
    }
}

/// A whole `.dsp` file: header + ADPCM bytes (+ trailing padding kept as is).
#[derive(Clone, Debug)]
pub struct Dsp {
    pub header: Header,
    pub data: Vec<u8>,
    /// Bytes after the ADPCM data (zero padding to 32 bytes in about 3/4 of
    /// the game's files).
    pub trailer: Vec<u8>,
}

impl Dsp {
    pub fn parse(b: &[u8]) -> Result<Dsp, Error> {
        let header = Header::parse(b)?;
        let need = data_bytes(header.num_nibbles);
        if b.len() < HEADER_SIZE + need {
            return Err(Error::Format(format!(
                "data truncated: {} bytes, header says {}",
                b.len() - HEADER_SIZE,
                need
            )));
        }
        Ok(Dsp {
            header,
            data: b[HEADER_SIZE..HEADER_SIZE + need].to_vec(),
            trailer: b[HEADER_SIZE + need..].to_vec(),
        })
    }

    pub fn to_bytes(&self) -> Vec<u8> {
        let mut v = Vec::with_capacity(HEADER_SIZE + self.data.len() + self.trailer.len());
        v.extend_from_slice(&self.header.to_bytes());
        v.extend_from_slice(&self.data);
        v.extend_from_slice(&self.trailer);
        v
    }

    /// Decode to 16-bit PCM (mono).
    pub fn decode(&self) -> Vec<i16> {
        decode(
            &self.data,
            &self.header.coefs,
            self.header.num_samples as usize,
            self.header.hist1,
            self.header.hist2,
        )
    }
}

/// Standard DSP-ADPCM decode.
pub fn decode(data: &[u8], coefs: &[i16; 16], samples: usize, hist1: i16, hist2: i16) -> Vec<i16> {
    let mut out = Vec::with_capacity(samples);
    let (mut h1, mut h2) = (hist1 as i32, hist2 as i32);
    for frame in data.chunks(BYTES_PER_FRAME) {
        if out.len() >= samples {
            break;
        }
        let ps = frame[0];
        let scale = 1i32 << (ps & 0xF);
        let pred = ((ps >> 4) & 7) as usize;
        let (c1, c2) = (coefs[pred * 2] as i32, coefs[pred * 2 + 1] as i32);
        for &b in &frame[1..] {
            for nib in [b >> 4, b & 0xF] {
                if out.len() >= samples {
                    break;
                }
                let v = if nib >= 8 { nib as i32 - 16 } else { nib as i32 };
                let s = ((v * scale) << 11) + 1024 + c1 * h1 + c2 * h2;
                let s = (s >> 11).clamp(-32768, 32767);
                h2 = h1;
                h1 = s;
                out.push(s as i16);
            }
        }
    }
    out
}

/// How to build the header of a new file.
#[derive(Clone, Debug)]
pub struct EncodeOptions {
    pub sample_rate: u32,
    /// Loop flag to write. SWBF3 sets it on 34,979 of 35,017 files, one-shot
    /// voice lines included, so copy it from the file you replace.
    pub loop_flag: u16,
    /// Pad the file to a multiple of 32 bytes (26,514 of the game's files are).
    pub pad32: bool,
}

/// Encode mono PCM to a SWBF3-style `.dsp`.
pub fn encode(pcm: &[i16], opt: &EncodeOptions) -> Dsp {
    let coefs = grok::correlate_coefs(pcm);
    let n = pcm.len() as u32;
    let frames = pcm.len().div_ceil(SAMPLES_PER_FRAME);
    let mut data = Vec::with_capacity(frames * BYTES_PER_FRAME);
    let mut conv = [0i16; 16];
    for f in 0..frames {
        let start = f * SAMPLES_PER_FRAME;
        let count = (pcm.len() - start).min(SAMPLES_PER_FRAME);
        conv[2..].fill(0);
        conv[2..2 + count].copy_from_slice(&pcm[start..start + count]);
        let block = grok::encode_frame(&mut conv, SAMPLES_PER_FRAME, &coefs);
        conv[0] = conv[14];
        conv[1] = conv[15];
        data.extend_from_slice(&block);
    }
    let num_nibbles = nibbles_for_samples(n);
    data.truncate(data_bytes(num_nibbles));
    let ps = data.first().copied().unwrap_or(0) as u16;
    let header = Header {
        num_samples: n,
        num_nibbles,
        sample_rate: opt.sample_rate,
        loop_flag: opt.loop_flag,
        format: 0,
        loop_start: 2,
        loop_end: num_nibbles.saturating_sub(1),
        current_address: 2,
        coefs,
        gain: 0,
        ps,
        hist1: 0,
        hist2: 0,
        // SWBF3 convention: loop ps = ps on looped files, 0 on the 38 that
        // are not (all 35,017 files follow it).
        loop_ps: if opt.loop_flag != 0 { ps } else { 0 },
        loop_hist1: 0,
        loop_hist2: 0,
        pad: [0; 22],
    };
    let mut trailer = Vec::new();
    if opt.pad32 {
        let len = HEADER_SIZE + data.len();
        trailer.resize(len.div_ceil(32) * 32 - len, 0);
    }
    Dsp {
        header,
        data,
        trailer,
    }
}

/// Signal-to-noise ratio of `test` against `reference`, in dB.
pub fn snr_db(reference: &[i16], test: &[i16]) -> f64 {
    let n = reference.len().min(test.len());
    let (mut sig, mut err) = (0f64, 0f64);
    for i in 0..n {
        let r = reference[i] as f64;
        let d = r - test[i] as f64;
        sig += r * r;
        err += d * d;
    }
    if err == 0.0 {
        f64::INFINITY
    } else {
        10.0 * (sig / err).log10()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tone(n: usize, rate: f64, hz: f64) -> Vec<i16> {
        (0..n)
            .map(|i| ((i as f64 * hz * 2.0 * std::f64::consts::PI / rate).sin() * 12000.0) as i16)
            .collect()
    }

    #[test]
    fn nibble_math() {
        assert_eq!(nibbles_for_samples(14), 16);
        assert_eq!(nibbles_for_samples(15), 19);
        assert_eq!(nibbles_for_samples(0), 0);
        assert_eq!(nibble_address(0), 2);
        assert_eq!(nibble_address(14), 18);
        // loop end = last nibble = nibbles - 1
        assert_eq!(nibble_address(14), nibbles_for_samples(15) - 1);
    }

    #[test]
    fn header_round_trip() {
        let d = encode(&tone(1000, 32000.0, 440.0), &EncodeOptions { sample_rate: 32000, loop_flag: 1, pad32: true });
        let b = d.to_bytes();
        assert_eq!(b.len() % 32, 0);
        let p = Dsp::parse(&b).unwrap();
        assert_eq!(p.header, d.header);
        assert_eq!(p.to_bytes(), b);
        p.header.check().unwrap();
    }

    #[test]
    fn encode_decode_snr() {
        let pcm = tone(32000, 32000.0, 440.0);
        let d = encode(&pcm, &EncodeOptions { sample_rate: 32000, loop_flag: 0, pad32: false });
        let back = d.decode();
        assert_eq!(back.len(), pcm.len());
        let snr = snr_db(&pcm, &back);
        assert!(snr > 30.0, "snr {snr}");
    }
}
