//! Sound banks, streams and `snd_` sound properties of a munged LVL.
//!
//! Layout (openbf `analysis/re-sound-banks.md`, `re-sound-global.md`; code
//! adapted from openbf `mungefs/src/soundbank.rs` and `stream.rs`, MIT):
//!
//! ```text
//! SoundBankList (fnv "SoundBankList") -> SampleBank -> info + data
//! StreamList    (fnv "StreamList")    -> Stream     -> info + data
//! ```
//! `info` is a flat run of (u32 field hash, u32 value) pairs: a header
//! (name, format, numsamples / numchannels, size, ...), then one record per
//! sample, each opened by a marker pair whose VALUE is fnv("sample"), with
//! id, frequency, size, frame count (key 0x1D48FEEF), padding and an optional
//! alias. There is no offset field: offsets add up (size + padding) of the
//! real (non-alias) records. Sample ids and property names are hashes only.

use crate::config::{parse_tree, Node};
use crate::{chunks, fnv, Chunk};

pub struct Sample {
    pub id: u32,
    pub frequency: u32,
    pub offset: usize,
    pub size: usize,
    pub alias_of: Option<u32>,
}

/// A SampleBank (format, mono samples) or a Stream (format, channels, segments).
pub struct Bank<'a> {
    pub is_stream: bool,
    pub name: u32,
    pub format: u32,
    pub channels: u32,
    /// Streams: independent tracks stored interleaved in `interleave`-byte chunks
    /// (BF1 PC music has 2: both played, one at a time).
    pub substreams: u32,
    pub interleave: u32,
    /// Streams: block size (16 KiB). PS2 stereo streams alternate a left and a right block.
    pub block: u32,
    pub samples: Vec<Sample>,
    pub data: &'a [u8],
}

impl<'a> Bank<'a> {
    pub fn raw(&self, s: &Sample) -> Option<&'a [u8]> {
        self.data.get(s.offset..s.offset.checked_add(s.size)?)
    }

    /// The bytes of one substream of a segment (the whole segment when there is one).
    pub fn substream(&self, s: &Sample, sub: u32) -> Option<Vec<u8>> {
        let raw = self.raw(s)?;
        let (n, il) = (self.substreams as usize, self.interleave as usize);
        if n <= 1 || il == 0 {
            return Some(raw.to_vec());
        }
        let mut out = Vec::with_capacity(raw.len() / n);
        for (i, chunk) in raw.chunks(il).enumerate() {
            if i % n == sub as usize {
                out.extend_from_slice(chunk);
            }
        }
        Some(out)
    }
}

fn pairs(info: &[u8]) -> Vec<(u32, u32)> {
    info.chunks_exact(8).map(|p| (crate::le32(p, 0), crate::le32(p, 4))).collect()
}

fn parse_bank<'a>(c: &Chunk<'a>, is_stream: bool) -> Option<Bank<'a>> {
    let (mut info, mut data) = (None, &[][..]);
    for k in c.children().flatten() {
        if k.tag_u32() == fnv("info") {
            info = Some(k.payload);
        } else if k.tag_u32() == fnv("data") {
            data = k.payload;
        }
    }
    let pairs = pairs(info?);
    let h_sample = fnv("sample");
    let first = pairs.iter().position(|(_, v)| *v == h_sample).unwrap_or(pairs.len());
    let head = &pairs[..first];
    let hget = |h: u32| head.iter().find(|(k, _)| *k == h).map(|(_, v)| *v);
    let name = hget(fnv("name"))?;
    let format = hget(fnv("format")).unwrap_or(1);
    let channels = hget(fnv("numchannels")).unwrap_or(1);
    let substreams = hget(fnv("numsubstreams")).unwrap_or(1).max(1);
    let interleave = hget(0x740F_DB0C).unwrap_or(0); // key name not recovered (openbf)
    let block = hget(0x182F_D58D).unwrap_or(0x4000); // key name not recovered (openbf)

    let markers: Vec<usize> =
        pairs.iter().enumerate().filter(|(_, (_, v))| *v == h_sample).map(|(i, _)| i).collect();
    let mut samples = Vec::new();
    let mut offset = 0usize;
    for (n, &start) in markers.iter().enumerate() {
        let end = markers.get(n + 1).copied().unwrap_or(pairs.len()).min(start + 8);
        let rec = &pairs[start + 1..end];
        let get = |h: u32| rec.iter().find(|(k, _)| *k == h).map(|(_, v)| *v);
        let (Some(id), Some(frequency), Some(size)) = (get(fnv("id")), get(fnv("frequency")), get(fnv("size")))
        else {
            continue;
        };
        let padding = get(fnv("padding")).unwrap_or(0) as usize;
        let alias_of = get(fnv("alias"));
        samples.push(Sample { id, frequency, offset, size: size as usize, alias_of });
        if alias_of.is_none() {
            offset = offset.checked_add(size as usize + padding)?;
        }
    }
    // aliases share their target's bytes
    let real: std::collections::HashMap<u32, (usize, usize)> =
        samples.iter().filter(|s| s.alias_of.is_none()).map(|s| (s.id, (s.offset, s.size))).collect();
    samples.retain_mut(|s| match s.alias_of {
        None => true,
        Some(t) => match real.get(&t) {
            Some(&(o, z)) => {
                s.offset = o;
                s.size = z;
                true
            }
            None => false,
        },
    });
    Some(Bank { is_stream, name, format, channels, substreams, interleave, block, samples, data })
}

/// A chunk worth descending into when looking for sound content: `lvl_`
/// wrappers and hashed sub-level name wrappers. Leaf payloads (bank data,
/// ASCII content chunks) are never walked as chunk lists.
fn is_wrapper(c: &Chunk<'_>, first_in_lvl: bool) -> bool {
    if &c.tag == b"lvl_" {
        return true;
    }
    if c.tag_is_ascii() && !first_in_lvl {
        return false;
    }
    let leaves = ["data", "info", "StreamList", "Stream", "SampleBank", "SoundBankList"].map(fnv);
    !leaves.contains(&c.tag_u32())
}

fn walk<'a>(c: &Chunk<'a>, first_in_lvl: bool, depth: usize, visit: &mut dyn FnMut(&Chunk<'a>) -> bool) {
    if visit(c) || depth >= 3 || !is_wrapper(c, first_in_lvl) {
        return;
    }
    let lvl = &c.tag == b"lvl_";
    for (n, k) in c.children().flatten().enumerate() {
        walk(&k, lvl && n == 0, depth + 1, visit);
    }
}

/// Every SampleBank and Stream in an opened LVL payload.
pub fn find_banks(inner: &[u8]) -> Vec<Bank<'_>> {
    let (h_bl, h_b, h_sl, h_s) = (fnv("SoundBankList"), fnv("SampleBank"), fnv("StreamList"), fnv("Stream"));
    let mut out = Vec::new();
    for top in chunks(inner).flatten() {
        walk(&top, false, 0, &mut |c| {
            let t = c.tag_u32();
            if t == h_b || t == h_s {
                out.extend(parse_bank(c, t == h_s));
                true
            } else if t == h_bl || t == h_sl {
                for k in c.children().flatten() {
                    let kt = k.tag_u32();
                    if kt == h_b || kt == h_s {
                        out.extend(parse_bank(&k, kt == h_s));
                    }
                }
                true
            } else {
                false
            }
        });
    }
    out
}

/// One `snd_` definition, reduced to what names a sample: its name hash and
/// the sample / segment ids it plays.
pub struct SoundProp {
    pub name: u32,
    pub samples: Vec<u32>,
    pub segments: Vec<u32>,
}

fn props_of(c: &Chunk<'_>, out: &mut Vec<SoundProp>) {
    let Ok(tree) = parse_tree(c) else { return };
    let (h_name, h_sample, h_segment, h_segmentlist) = (fnv("name"), fnv("sample"), fnv("segment"), fnv("segmentlist"));
    let h_samplelist = 0x4143_ACAF; // name not recovered (openbf)
    fn ids<'n>(n: &'n Node, list: u32, item: u32) -> impl Iterator<Item = u32> + 'n {
        n.find_all(list).flat_map(move |l| l.find_all(item).filter_map(|s| s.values.first().copied()))
    }
    for node in &tree {
        let Some(name) = node.find_all(h_name).next().and_then(|n| n.values.first().copied()) else { continue };
        out.push(SoundProp {
            name,
            samples: ids(node, h_samplelist, h_sample).collect(),
            segments: ids(node, h_segmentlist, h_segment).collect(),
        });
    }
}

/// Every `snd_` property in an opened LVL payload (any wrapper depth).
pub fn find_props(inner: &[u8]) -> Vec<SoundProp> {
    let mut out = Vec::new();
    for top in chunks(inner).flatten() {
        walk(&top, false, 0, &mut |c| {
            if &c.tag == b"snd_" {
                props_of(c, &mut out);
                true
            } else {
                false
            }
        });
    }
    out
}
