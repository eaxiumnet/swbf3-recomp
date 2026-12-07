//! Minimal RIFF WAVE reader/writer: 16-bit PCM (8/24/32-bit PCM and 32-bit
//! float are read and converted to 16-bit).

use crate::Error;

#[derive(Clone, Debug)]
pub struct Wav {
    pub rate: u32,
    pub channels: u16,
    /// Interleaved samples.
    pub samples: Vec<i16>,
}

impl Wav {
    pub fn mono(rate: u32, samples: Vec<i16>) -> Wav {
        Wav { rate, channels: 1, samples }
    }

    /// Average the channels into one.
    pub fn to_mono(&self) -> Vec<i16> {
        let c = self.channels.max(1) as usize;
        if c == 1 {
            return self.samples.clone();
        }
        self.samples
            .chunks(c)
            .map(|f| (f.iter().map(|&s| s as i32).sum::<i32>() / c as i32) as i16)
            .collect()
    }

    pub fn parse(b: &[u8]) -> Result<Wav, Error> {
        if b.len() < 12 || &b[0..4] != b"RIFF" || &b[8..12] != b"WAVE" {
            return Err(Error::Format("not a RIFF WAVE file".into()));
        }
        let mut pos = 12;
        let mut fmt: Option<(u16, u16, u32, u16)> = None;
        while pos + 8 <= b.len() {
            let id = &b[pos..pos + 4];
            let size = u32::from_le_bytes(b[pos + 4..pos + 8].try_into().unwrap()) as usize;
            let body = &b[pos + 8..(pos + 8 + size).min(b.len())];
            if id == b"fmt " && body.len() >= 16 {
                let tag = u16::from_le_bytes([body[0], body[1]]);
                let ch = u16::from_le_bytes([body[2], body[3]]);
                let rate = u32::from_le_bytes(body[4..8].try_into().unwrap());
                let bits = u16::from_le_bytes([body[14], body[15]]);
                // WAVE_FORMAT_EXTENSIBLE: real tag in the sub-format GUID
                let tag = if tag == 0xFFFE && body.len() >= 26 {
                    u16::from_le_bytes([body[24], body[25]])
                } else {
                    tag
                };
                fmt = Some((tag, ch, rate, bits));
            } else if id == b"data" {
                let (tag, ch, rate, bits) =
                    fmt.ok_or_else(|| Error::Format("data chunk before fmt chunk".into()))?;
                let samples: Vec<i16> = match (tag, bits) {
                    (1, 16) => body.chunks_exact(2).map(|c| i16::from_le_bytes([c[0], c[1]])).collect(),
                    (1, 8) => body.iter().map(|&v| ((v as i16) - 128) << 8).collect(),
                    (1, 24) => body.chunks_exact(3).map(|c| i16::from_le_bytes([c[1], c[2]])).collect(),
                    (1, 32) => body
                        .chunks_exact(4)
                        .map(|c| (i32::from_le_bytes(c.try_into().unwrap()) >> 16) as i16)
                        .collect(),
                    (3, 32) => body
                        .chunks_exact(4)
                        .map(|c| {
                            let f = f32::from_le_bytes(c.try_into().unwrap());
                            (f * 32767.0).round().clamp(-32768.0, 32767.0) as i16
                        })
                        .collect(),
                    _ => return Err(Error::Format(format!("unsupported WAV format tag {tag}, {bits} bits"))),
                };
                return Ok(Wav { rate, channels: ch, samples });
            }
            pos += 8 + size + (size & 1);
        }
        Err(Error::Format("no data chunk".into()))
    }

    pub fn to_bytes(&self) -> Vec<u8> {
        let data_len = self.samples.len() * 2;
        let align = self.channels * 2;
        let mut w = Vec::with_capacity(44 + data_len);
        w.extend_from_slice(b"RIFF");
        w.extend_from_slice(&((36 + data_len) as u32).to_le_bytes());
        w.extend_from_slice(b"WAVEfmt ");
        w.extend_from_slice(&16u32.to_le_bytes());
        w.extend_from_slice(&1u16.to_le_bytes());
        w.extend_from_slice(&self.channels.to_le_bytes());
        w.extend_from_slice(&self.rate.to_le_bytes());
        w.extend_from_slice(&(self.rate * align as u32).to_le_bytes());
        w.extend_from_slice(&align.to_le_bytes());
        w.extend_from_slice(&16u16.to_le_bytes());
        w.extend_from_slice(b"data");
        w.extend_from_slice(&(data_len as u32).to_le_bytes());
        for s in &self.samples {
            w.extend_from_slice(&s.to_le_bytes());
        }
        w
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn round_trip() {
        let w = Wav { rate: 22050, channels: 2, samples: vec![1, -2, 300, -400] };
        let p = Wav::parse(&w.to_bytes()).unwrap();
        assert_eq!(p.rate, 22050);
        assert_eq!(p.channels, 2);
        assert_eq!(p.samples, w.samples);
        assert_eq!(p.to_mono(), vec![0, -50]);
    }
}
