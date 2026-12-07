//! `lvlsnd`: extract Star Wars Battlefront (2004) / Battlefront II (2005)
//! sound banks and streams from munged `.lvl` files to named WAV files.
//!
//! Sample ids and sound property names are stored only as hashes
//! (`zero::fnv`), so names come back by hashing candidate strings and
//! matching: candidates are the printable strings of the `--dict` LVLs (the
//! side/common LVLs carry the ODF sound property names as text, e.g.
//! `FireSound = "rep_weap_inf_rifle_fire"`) plus `--names` files, and a few
//! numbered variants of each. A sample whose own id has no match takes the
//! name of the `snd_` property that plays it. A hash match is a confirmed
//! preimage of the hash (with a small collision chance that `index.tsv`
//! reports per name source).

use dsp::wav::Wav;
use std::collections::{BTreeMap, HashMap, HashSet};
use std::fmt::Write as _;
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use zero::sound::{find_banks, find_props};
use zero::{fnv, open};

const USAGE: &str = "\
lvlsnd: SWBF / SWBF II sound banks and streams to WAV

  lvlsnd list LVL...
  lvlsnd extract --out DIR [--dict PATH]... [--names FILE]... [--only NAME]... [--only-list FILE] LVL...

  LVL / PATH: a .lvl file or a folder searched for .lvl files.
  --dict    LVLs whose text strings are tried as names (side, common, core LVLs)
  --names   text files with one candidate name per line
  --only    extract only samples whose resolved name contains this text
  --only-list  extract only samples whose resolved name is a line of FILE (exact)
  Writes DIR/<lvl>/<bank>/<name>.wav and DIR/index.tsv. Read-only on the inputs.
";

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let r = match args.first().map(String::as_str) {
        Some("list") => run(&args[1..], false),
        Some("extract") => run(&args[1..], true),
        _ => {
            eprint!("{USAGE}");
            return ExitCode::from(2);
        }
    };
    match r {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("lvlsnd: {e}");
            ExitCode::FAILURE
        }
    }
}

type R<T = ()> = Result<T, Box<dyn std::error::Error>>;

fn lvls(p: &Path, out: &mut Vec<PathBuf>) {
    if p.is_dir() {
        let mut e: Vec<_> = std::fs::read_dir(p).into_iter().flatten().flatten().map(|e| e.path()).collect();
        e.sort();
        for x in e {
            lvls(&x, out);
        }
    } else if p.extension().is_some_and(|e| e.eq_ignore_ascii_case("lvl") || e.eq_ignore_ascii_case("bnk")) {
        out.push(p.to_path_buf());
    }
}

/// Printable runs of name characters (the munged ODF values, Lua strings, ...).
fn strings_of(b: &[u8], out: &mut HashSet<String>) {
    let ok = |c: u8| c.is_ascii_alphanumeric() || c == b'_' || c == b'-' || c == b'.';
    let mut i = 0;
    while i < b.len() {
        if ok(b[i]) {
            let s = i;
            while i < b.len() && ok(b[i]) {
                i += 1;
            }
            if i - s >= 3 && i - s <= 64 {
                if let Ok(t) = std::str::from_utf8(&b[s..i]) {
                    out.insert(t.to_ascii_lowercase());
                }
            }
        } else {
            i += 1;
        }
    }
}

/// Numbered and looped variants the discs use for sample names.
fn variants(base: &str, out: &mut Vec<String>) {
    out.push(base.to_owned());
    for suf in ["_lp", "_l", "_r", "_loop", "_01", "_02", "_03", "_04", "_05", "_06", "_07", "_08", "_09", "_10"] {
        out.push(format!("{base}{suf}"));
    }
    for n in 1..=12 {
        out.push(format!("{base}{n}"));
        out.push(format!("{base}_{n}"));
        out.push(format!("{base}{n:02}"));
    }
}

#[derive(Clone, Copy, PartialEq)]
enum Src {
    Dict,
    Variant,
}

fn sanitize(s: &str) -> String {
    s.chars().map(|c| if c.is_ascii_alphanumeric() || c == '_' || c == '-' || c == '.' { c } else { '_' }).collect()
}

fn run(args: &[String], extract: bool) -> R {
    let mut inputs = Vec::new();
    let (mut dicts, mut names, mut only) = (Vec::new(), Vec::new(), Vec::new());
    let mut exact: HashSet<String> = HashSet::new();
    let mut out_dir = None;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--out" => out_dir = args.get(i + 1).cloned(),
            "--dict" => dicts.push(args.get(i + 1).cloned().unwrap_or_default()),
            "--names" => names.push(args.get(i + 1).cloned().unwrap_or_default()),
            "--only" => only.push(args.get(i + 1).cloned().unwrap_or_default().to_ascii_lowercase()),
            "--only-list" => {
                let f = args.get(i + 1).cloned().unwrap_or_default();
                let txt = std::fs::read_to_string(&f).map_err(|e| format!("{f}: {e}"))?;
                exact.extend(txt.lines().map(|l| l.trim().to_ascii_lowercase()).filter(|l| !l.is_empty()));
            }
            a => {
                lvls(Path::new(a), &mut inputs);
                i += 1;
                continue;
            }
        }
        i += 2;
    }
    if inputs.is_empty() {
        return Err("no .lvl inputs".into());
    }

    // candidate names
    let mut words = HashSet::new();
    let mut dict_files = Vec::new();
    for d in &dicts {
        lvls(Path::new(d), &mut dict_files);
    }
    for f in &dict_files {
        strings_of(&std::fs::read(f)?, &mut words);
    }
    for n in &names {
        for l in std::fs::read_to_string(n)?.lines() {
            let l = l.trim();
            if !l.is_empty() && !l.starts_with('#') {
                words.insert(l.to_ascii_lowercase());
            }
        }
    }
    let mut dict: HashMap<u32, (String, Src)> = HashMap::new();
    let mut v = Vec::new();
    for w in &words {
        dict.entry(fnv(w)).or_insert((w.clone(), Src::Dict));
        v.clear();
        variants(w, &mut v);
        for x in &v[1..] {
            dict.entry(fnv(x)).or_insert((x.clone(), Src::Variant));
        }
    }
    eprintln!("{} candidate strings from {} dictionary files, {} hashes", words.len(), dict_files.len(), dict.len());

    // property names (from every input and dictionary LVL's snd_ scripts)
    let mut prop_of_sample: HashMap<u32, (String, usize, usize)> = HashMap::new();
    let mut all = inputs.clone();
    all.extend(dict_files.iter().cloned());
    all.sort();
    all.dedup();

    let out_dir = out_dir.map(PathBuf::from);
    let mut index = String::from("lvl\tbank\tkind\tid\tname\tname_source\tformat\tchannels\trate\tseconds\tfile\n");
    let mut totals: BTreeMap<&str, usize> = BTreeMap::new();
    for pass in 0..2 {
        for f in &all {
            let is_input = inputs.contains(f);
            if pass == 1 && !is_input {
                continue;
            }
            let buf = std::fs::read(f)?;
            let Ok(inner) = open(&buf) else {
                eprintln!("{}: not a ucfb file, skipped", f.display());
                continue;
            };
            if pass == 0 {
                for p in find_props(inner) {
                    let Some((pname, _)) = dict.get(&p.name) else { continue };
                    let ids: Vec<u32> = p.samples.iter().chain(p.segments.iter()).copied().collect();
                    for (k, id) in ids.iter().enumerate() {
                        prop_of_sample.entry(*id).or_insert((pname.clone(), k, ids.len()));
                    }
                }
                continue;
            }
            let stem = f.file_stem().unwrap().to_string_lossy().to_ascii_lowercase();
            let banks = find_banks(inner);
            println!("{}: {} banks/streams", f.display(), banks.len());
            for b in &banks {
                let bname = dict.get(&b.name).map(|n| n.0.clone()).unwrap_or_else(|| format!("{:08x}", b.name));
                let kind = if b.is_stream { "stream" } else { "bank" };
                println!(
                    "  {kind} {bname}: format {} channels {} entries {} ({} bytes)",
                    b.format,
                    b.channels,
                    b.samples.len(),
                    b.data.len()
                );
                if b.data.is_empty() {
                    // BF1 PC map banks list samples that live in Sound/common.bnk
                    println!("    (no sample data here: references to another bank, e.g. common.bnk)");
                    continue;
                }
                let mut used: HashSet<String> = HashSet::new();
                for s in &b.samples {
                    let (name, src) = if let Some((n, src)) = dict.get(&s.id) {
                        (n.clone(), if *src == Src::Dict { "id" } else { "id-variant" })
                    } else if let Some((p, k, n)) = prop_of_sample.get(&s.id) {
                        (if *n > 1 { format!("{p}__{k}") } else { p.clone() }, "property")
                    } else {
                        (format!("{:08x}", s.id), "hash")
                    };
                    *totals.entry(src).or_default() += 1;
                    if (!only.is_empty() || !exact.is_empty())
                        && !only.iter().any(|o| name.contains(o.as_str()))
                        && !exact.contains(&name)
                    {
                        continue;
                    }
                    let mut file = sanitize(&name);
                    if !used.insert(file.clone()) {
                        file = format!("{file}__{:08x}", s.id);
                        used.insert(file.clone());
                    }
                    // one WAV per substream (BF1 PC music streams hold two tracks)
                    for sub in 0..b.substreams {
                        let Some(raw) = b.substream(s, sub) else { continue };
                        let pcm = zero::adpcm::decode_channels(b.format, b.channels, b.block, &raw);
                        let nch = b.channels.max(1) as u16;
                        let secs =
                            pcm.as_ref().map(|p| p.len() as f64 / nch as f64 / s.frequency.max(1) as f64).unwrap_or(0.0);
                        let sfx = if b.substreams > 1 { format!("__sub{sub}") } else { String::new() };
                        let rel = format!("{stem}/{}/{file}{sfx}.wav", sanitize(&bname));
                        let written = match (&out_dir, &pcm, extract) {
                            (Some(o), Some(p), true) => {
                                let path = o.join(&rel);
                                std::fs::create_dir_all(path.parent().unwrap())?;
                                let w = Wav { rate: s.frequency, channels: nch, samples: p.clone() };
                                std::fs::write(&path, w.to_bytes())?;
                                rel.clone()
                            }
                            (_, None, _) => format!("(not decoded: format {} channels {})", b.format, b.channels),
                            _ => String::new(),
                        };
                        let _ = writeln!(
                            index,
                            "{stem}\t{bname}\t{kind}\t{:08x}\t{name}{sfx}\t{src}\t{}\t{}\t{}\t{secs:.3}\t{written}",
                            s.id, b.format, b.channels, s.frequency
                        );
                    }
                }
            }
        }
    }
    let t: Vec<String> = totals.iter().map(|(k, v)| format!("{k}: {v}")).collect();
    println!("names by source: {}", t.join(", "));
    if let (Some(o), true) = (&out_dir, extract) {
        std::fs::create_dir_all(o)?;
        std::fs::write(o.join("index.tsv"), index)?;
        println!("wrote {}", o.join("index.tsv").display());
    }
    Ok(())
}
