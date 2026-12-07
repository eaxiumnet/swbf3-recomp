//! Readers for Pandemic's Zero engine munged files (`.lvl`, Star Wars
//! Battlefront 2004 and Battlefront II 2005; PC, PS2 and Xbox builds).
//!
//! Adapted from sprucey149/openbf's `mungefs` crate (MIT, Copyright (c) 2026
//! sprucey149; notice in `LICENSES/openbf.txt`): the ucfb chunk walker, the
//! FNV hash with the game's byte fold, the SampleBank/Stream `info` record
//! parser, the config (DATA/SCOP) tree, the entity-class PROP layout and the
//! SPU2 / IMA ADPCM decoders, with openbf's format notes
//! (`analysis/re-sound-banks.md`, `re-sound-global.md`) as the reference.
//! Trimmed to what the converters need and made independent of openbf's
//! workspace.

pub mod adpcm;
pub mod class;
pub mod config;
pub mod sound;

use std::fmt;

#[derive(Debug)]
pub enum Error {
    BadMagic,
    Truncated(usize),
    Malformed(String),
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Error::BadMagic => write!(f, "not a ucfb container"),
            Error::Truncated(o) => write!(f, "truncated chunk at offset {o}"),
            Error::Malformed(s) => write!(f, "malformed: {s}"),
        }
    }
}
impl std::error::Error for Error {}

/// FNV-1a-32 where every byte is OR'ed with 0x20 before hashing (the game's
/// fold: lower-cases letters, and turns `_` into 0x7F). Used for hashed chunk
/// tags, PROP keys, sound and sample names.
pub fn fnv(name: &str) -> u32 {
    let mut h: u32 = 0x811C_9DC5;
    for b in name.bytes() {
        h ^= (b | 0x20) as u32;
        h = h.wrapping_mul(0x0100_0193);
    }
    h
}

/// One chunk: `[4-byte tag][u32 LE size][payload][pad to 4]`.
#[derive(Clone, Copy)]
pub struct Chunk<'a> {
    pub tag: [u8; 4],
    pub payload: &'a [u8],
    /// Offset of the chunk header in the buffer the walk started on.
    pub offset: usize,
}

impl<'a> Chunk<'a> {
    pub fn tag_u32(&self) -> u32 {
        u32::from_le_bytes(self.tag)
    }
    pub fn tag_is_ascii(&self) -> bool {
        self.tag.iter().all(|&b| (0x20..0x7f).contains(&b))
    }
    pub fn children(&self) -> impl Iterator<Item = Result<Chunk<'a>, Error>> {
        chunks_at(self.payload, self.offset + 8)
    }
    pub fn child(&self, tag: &[u8; 4]) -> Option<Chunk<'a>> {
        self.children().flatten().find(|c| &c.tag == tag)
    }
    /// Payload as a NUL-terminated string.
    pub fn as_str(&self) -> Option<&'a str> {
        let end = self.payload.iter().position(|&b| b == 0).unwrap_or(self.payload.len());
        std::str::from_utf8(&self.payload[..end]).ok()
    }
    pub fn child_string(&self, tag: &[u8; 4]) -> Option<String> {
        self.child(tag).and_then(|c| c.as_str()).map(str::to_owned)
    }
}

pub fn chunks(buf: &[u8]) -> impl Iterator<Item = Result<Chunk<'_>, Error>> {
    chunks_at(buf, 0)
}

fn chunks_at(mut buf: &[u8], base: usize) -> impl Iterator<Item = Result<Chunk<'_>, Error>> {
    let mut offset = base;
    std::iter::from_fn(move || {
        if buf.len() < 8 {
            return None;
        }
        let tag: [u8; 4] = buf[0..4].try_into().unwrap();
        let size = u32::from_le_bytes(buf[4..8].try_into().unwrap()) as usize;
        let end = 8usize.checked_add(size)?;
        if end > buf.len() {
            buf = &[];
            return Some(Err(Error::Truncated(offset)));
        }
        let c = Chunk { tag, payload: &buf[8..end], offset };
        let adv = (end.div_ceil(4) * 4).min(buf.len());
        buf = &buf[adv..];
        offset += adv;
        Some(Ok(c))
    })
}

/// The payload of the outer `ucfb` chunk.
pub fn open(buf: &[u8]) -> Result<&[u8], Error> {
    if buf.len() < 8 || &buf[0..4] != b"ucfb" {
        return Err(Error::BadMagic);
    }
    let size = u32::from_le_bytes(buf[4..8].try_into().unwrap()) as usize;
    if 8 + size > buf.len() {
        return Err(Error::Truncated(0));
    }
    Ok(&buf[8..8 + size])
}

/// Content chunk tags that sit directly under `lvl_` sub-level wrappers.
pub const CONTENT_TAGS: &[&[u8; 4]] = &[
    b"entc", b"wpnc", b"ordc", b"expc", b"tex_", b"modl", b"skel", b"gmod", b"coll", b"wrld", b"tern",
    b"path", b"PATH", b"plan", b"lght", b"zaa_", b"zaf_", b"scr_", b"Locl", b"mcfg", b"prim", b"fx__",
    b"snd_", b"font", b"anim", b"bnd_", b"shdw", b"CLTH", b"comb", b"mus_",
];

/// Every content chunk of an opened LVL, with `lvl_` sub-level wrappers
/// flattened (side LVLs nest content `lvl_` -> hashed name -> content).
pub fn content_chunks(buf: &[u8]) -> Vec<Chunk<'_>> {
    let mut out = Vec::new();
    for c in chunks(buf).flatten() {
        if &c.tag == b"lvl_" {
            for sub in c.children().flatten() {
                if CONTENT_TAGS.contains(&&sub.tag) {
                    out.push(sub);
                } else {
                    out.extend(sub.children().flatten());
                }
            }
        } else {
            out.push(c);
        }
    }
    out
}

pub(crate) fn le32(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}

#[cfg(test)]
pub(crate) fn build_chunk(tag: &[u8; 4], payload: &[u8]) -> Vec<u8> {
    let mut v = Vec::new();
    v.extend(tag);
    v.extend((payload.len() as u32).to_le_bytes());
    v.extend(payload);
    while v.len() % 4 != 0 {
        v.push(0);
    }
    v
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hash_reference_values() {
        // values published in openbf analysis/re-sound-banks.md
        assert_eq!(fnv("SoundBankList"), 0x5E26_2256);
        assert_eq!(fnv("SampleBank"), 0x9A64_4D15);
        assert_eq!(fnv("StreamList"), 0x5BB9_7F21);
        assert_eq!(fnv("info"), 0x0FB4_0705);
        assert_eq!(fnv("data"), 0xD872_E2A5);
        assert_eq!(fnv("ui_load_lp"), 0xB62D_C1E9);
        assert_eq!(fnv("NAME"), fnv("name"));
    }

    #[test]
    fn walks_nested_chunks() {
        let inner = [build_chunk(b"NAME", b"abc\0"), build_chunk(b"INFO", &7u32.to_le_bytes())].concat();
        let file = build_chunk(b"ucfb", &inner);
        let p = open(&file).unwrap();
        let cs: Vec<_> = chunks(p).map(|c| c.unwrap()).collect();
        assert_eq!(cs.len(), 2);
        assert_eq!(cs[0].as_str(), Some("abc"));
        assert_eq!(le32(cs[1].payload, 0), 7);
    }
}
