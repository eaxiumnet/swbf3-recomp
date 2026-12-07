//! Munged ODF classes: `entc` (entity), `wpnc` (weapon), `ordc` (ordnance),
//! `expc` (explosion). All four share one layout (openbf
//! `mungefs/src/entity.rs`, `bake/src/classes.rs`, MIT): `BASE` (parent class
//! name), `TYPE` (this class's name), then `PROP` chunks of
//! `[u32 fnv(key)][NUL-terminated value]`. Keys are hashes; the value text is
//! the ODF's own.

use crate::{content_chunks, Chunk};

pub const CLASS_TAGS: [&[u8; 4]; 4] = [b"entc", b"wpnc", b"ordc", b"expc"];

#[derive(Debug, Clone)]
pub struct Class {
    /// `entc`, `wpnc`, `ordc` or `expc`.
    pub kind: String,
    pub name: String,
    pub base: String,
    /// (key hash, value) in file order; keys may repeat.
    pub props: Vec<(u32, String)>,
}

pub fn parse(c: &Chunk<'_>) -> Option<Class> {
    let name = c.child_string(b"TYPE")?;
    let base = c.child_string(b"BASE").unwrap_or_default();
    let mut props = Vec::new();
    for k in c.children().flatten().filter(|k| &k.tag == b"PROP") {
        let p = k.payload;
        if p.len() < 5 {
            continue;
        }
        let key = crate::le32(p, 0);
        let end = p[4..].iter().position(|&b| b == 0).map(|e| e + 4).unwrap_or(p.len());
        props.push((key, String::from_utf8_lossy(&p[4..end]).into_owned()));
    }
    Some(Class { kind: String::from_utf8_lossy(&c.tag).into_owned(), name, base, props })
}

/// Every class in an opened LVL payload.
pub fn find_classes(inner: &[u8]) -> Vec<Class> {
    content_chunks(inner)
        .iter()
        .filter(|c| CLASS_TAGS.contains(&&c.tag))
        .filter_map(parse)
        .collect()
}
