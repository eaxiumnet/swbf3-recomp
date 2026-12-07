//! Munged config trees: a flat run of `DATA` records, each optionally
//! followed by a `SCOP` chunk that holds its children. Used by `snd_` sound
//! property scripts. Layout per openbf `mungefs/src/config.rs` (MIT):
//! DATA payload = `[u32 hash][u8 argc][argc x u32 slot][u32 blob len][blob]`,
//! a slot that equals `4*argc + offset` into the blob is a string argument.

use crate::{Chunk, Error};

#[derive(Debug, Clone)]
pub struct Node {
    pub hash: u32,
    pub values: Vec<u32>,
    pub strings: Vec<Option<String>>,
    pub children: Vec<Node>,
}

impl Node {
    pub fn f32(&self, i: usize) -> Option<f32> {
        if self.strings.get(i).is_some_and(Option::is_some) {
            return None;
        }
        self.values.get(i).map(|v| f32::from_bits(*v))
    }
    pub fn find_all(&self, hash: u32) -> impl Iterator<Item = &Node> {
        self.children.iter().filter(move |c| c.hash == hash)
    }
}

fn parse_data(p: &[u8]) -> Option<Node> {
    if p.len() < 5 {
        return None;
    }
    let hash = crate::le32(p, 0);
    let argc = p[4] as usize;
    let mut values = Vec::with_capacity(argc);
    let mut off = 5;
    for _ in 0..argc {
        if off + 4 > p.len() {
            break;
        }
        values.push(crate::le32(p, off));
        off += 4;
    }
    let mut blob: &[u8] = &[];
    if off + 4 <= p.len() {
        let len = crate::le32(p, off) as usize;
        if len > 0 && off + 4 + len <= p.len() {
            blob = &p[off + 4..off + 4 + len];
        }
    }
    let base = 4 * values.len() as u32;
    let strings = values
        .iter()
        .map(|&v| {
            let at = v.checked_sub(base)? as usize;
            let rest = blob.get(at..)?;
            let end = rest.iter().position(|&b| b == 0).unwrap_or(rest.len());
            std::str::from_utf8(&rest[..end]).ok().map(str::to_owned)
        })
        .collect();
    Some(Node { hash, values, strings, children: Vec::new() })
}

pub fn parse_tree(container: &Chunk<'_>) -> Result<Vec<Node>, Error> {
    parse_at(container, 0)
}

fn parse_at(container: &Chunk<'_>, depth: usize) -> Result<Vec<Node>, Error> {
    if depth > 64 {
        return Err(Error::Malformed("SCOP nesting deeper than 64".into()));
    }
    let mut out: Vec<Node> = Vec::new();
    for c in container.children() {
        let c = c?;
        match &c.tag {
            b"DATA" => out.extend(parse_data(c.payload)),
            b"SCOP" => {
                let kids = parse_at(&c, depth + 1)?;
                match out.last_mut() {
                    Some(last) => last.children = kids,
                    None => out.extend(kids),
                }
            }
            _ => {}
        }
    }
    Ok(out)
}
