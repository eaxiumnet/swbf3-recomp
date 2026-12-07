//! `dsp` command line: inspect, decode, encode and round-trip SWBF3 `.dsp` files.

use dsp::{resample::resample, wav::Wav, Dsp, EncodeOptions, Header};
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::process::ExitCode;

const USAGE: &str = "\
dsp: Nintendo DSP-ADPCM tools for SWBF3 (Wii)

  dsp info FILE.dsp...                 print the header of each file
  dsp scan DIR [--csv OUT.csv]         header statistics of every .dsp under DIR (read-only)
  dsp decode IN.dsp OUT.wav            decode to 16-bit mono WAV
  dsp encode IN.wav OUT.dsp [--like REF.dsp] [--rate HZ] [--loop 0|1] [--pad32]
                                       encode (stereo is averaged to mono; resampled to
                                       the rate of REF or --rate); --like copies REF's rate,
                                       loop flag and 32-byte padding convention
  dsp roundtrip PATH... [--limit N]    decode each original, re-encode with its own rate,
                                       loop flag and padding, and compare: header fields,
                                       file size and SNR of the re-decoded audio
  dsp find CAPTURE.wav SOUND.dsp [--top N]
                                       where SOUND plays in a recording of the game's output
                                       (WIIKIT_AUDIODUMP): best normalised correlations of the
                                       decoded sound against the capture's (L+R)/2
";

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let r = match args.first().map(String::as_str) {
        Some("info") => info(&args[1..]),
        Some("scan") => scan(&args[1..]),
        Some("decode") => decode(&args[1..]),
        Some("encode") => encode(&args[1..]),
        Some("roundtrip") => roundtrip(&args[1..]),
        Some("find") => find(&args[1..]),
        _ => {
            eprint!("{USAGE}");
            return ExitCode::from(2);
        }
    };
    match r {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("dsp: {e}");
            ExitCode::FAILURE
        }
    }
}

type R = Result<(), Box<dyn std::error::Error>>;

fn opt(args: &[String], name: &str) -> Option<String> {
    args.iter().position(|a| a == name).and_then(|i| args.get(i + 1).cloned())
}

fn positional(args: &[String], with_value: &[&str]) -> Vec<String> {
    let mut out = Vec::new();
    let mut i = 0;
    while i < args.len() {
        if with_value.contains(&args[i].as_str()) {
            i += 2;
            continue;
        }
        if !args[i].starts_with("--") {
            out.push(args[i].clone());
        }
        i += 1;
    }
    out
}

fn walk(p: &Path, out: &mut Vec<PathBuf>) {
    if p.is_dir() {
        let mut ents: Vec<_> = std::fs::read_dir(p).into_iter().flatten().flatten().map(|e| e.path()).collect();
        ents.sort();
        for e in ents {
            walk(&e, out);
        }
    } else if p.extension().is_some_and(|e| e.eq_ignore_ascii_case("dsp")) {
        out.push(p.to_path_buf());
    }
}

fn print_header(h: &Header, size: usize) {
    let data = dsp::data_bytes(h.num_nibbles);
    println!(
        "  samples {}  nibbles {}  rate {} Hz  {:.3} s\n  loop {} [{}..{}]  format {}  current {}\n  gain {}  ps 0x{:02x}  hist {} {}  loop ps 0x{:02x}  loop hist {} {}\n  coefs {:?}\n  file {} bytes = 0x60 + {} data + {} trailer",
        h.num_samples,
        h.num_nibbles,
        h.sample_rate,
        h.num_samples as f64 / h.sample_rate.max(1) as f64,
        h.loop_flag,
        h.loop_start,
        h.loop_end,
        h.format,
        h.current_address,
        h.gain,
        h.ps,
        h.hist1,
        h.hist2,
        h.loop_ps,
        h.loop_hist1,
        h.loop_hist2,
        h.coefs,
        size,
        data,
        size as i64 - 0x60 - data as i64
    );
}

fn info(args: &[String]) -> R {
    for f in positional(args, &[]) {
        let b = std::fs::read(&f)?;
        let h = Header::parse(&b)?;
        println!("{f}");
        print_header(&h, b.len());
        if let Err(e) = h.check() {
            println!("  WARNING: {e}");
        }
    }
    Ok(())
}

fn scan(args: &[String]) -> R {
    let dirs = positional(args, &["--csv"]);
    let csv_path = opt(args, "--csv");
    let mut files = Vec::new();
    for d in &dirs {
        walk(Path::new(d), &mut files);
    }
    let mut csv = String::from("path,samples,nibbles,rate,seconds,loop,loop_start,loop_end,ps,loop_ps,size,trailer\n");
    let mut stats: BTreeMap<String, BTreeMap<String, usize>> = BTreeMap::new();
    let mut bump = |k: &str, v: String| *stats.entry(k.into()).or_default().entry(v).or_default() += 1;
    let mut bad = 0;
    for f in &files {
        let b = std::fs::read(f)?;
        let h = match Header::parse(&b) {
            Ok(h) => h,
            Err(e) => {
                eprintln!("{}: {e}", f.display());
                bad += 1;
                continue;
            }
        };
        let need = 0x60 + dsp::data_bytes(h.num_nibbles);
        let trailer = b.len() as i64 - need as i64;
        bump("rate", h.sample_rate.to_string());
        bump("loop_flag", h.loop_flag.to_string());
        bump("format", h.format.to_string());
        bump("current_address", h.current_address.to_string());
        bump("gain", h.gain.to_string());
        bump("loop_start", if h.loop_start == 2 { "2".into() } else { "other".into() });
        bump(
            "loop_end",
            if h.loop_end + 1 == h.num_nibbles { "nibbles-1".into() } else { "other".into() },
        );
        bump(
            "size",
            if trailer == 0 {
                "exact".into()
            } else if b.len() % 32 == 0 && trailer < 32 {
                "padded to 32".into()
            } else {
                format!("other ({trailer:+})")
            },
        );
        bump("ps == first data byte", (b.get(0x60).map(|&v| v as u16) == Some(h.ps)).to_string());
        bump("loop_ps == ps", (h.loop_ps == h.ps).to_string());
        bump("history all zero", (h.hist1 == 0 && h.hist2 == 0 && h.loop_hist1 == 0 && h.loop_hist2 == 0).to_string());
        bump("reserved 0x4A..0x60 zero", h.pad.iter().all(|&v| v == 0).to_string());
        bump("check", h.check().map(|_| "ok".to_string()).unwrap_or_else(|e| e));
        if csv_path.is_some() {
            csv.push_str(&format!(
                "{},{},{},{},{:.4},{},{},{},{},{},{},{}\n",
                f.display(),
                h.num_samples,
                h.num_nibbles,
                h.sample_rate,
                h.num_samples as f64 / h.sample_rate.max(1) as f64,
                h.loop_flag,
                h.loop_start,
                h.loop_end,
                h.ps,
                h.loop_ps,
                b.len(),
                trailer
            ));
        }
    }
    println!("{} files ({} unreadable)", files.len(), bad);
    for (k, m) in &stats {
        let parts: Vec<String> = m.iter().map(|(v, n)| format!("{v}: {n}")).collect();
        println!("  {k}: {}", parts.join(", "));
    }
    if let Some(p) = csv_path {
        std::fs::write(&p, csv)?;
        println!("wrote {p}");
    }
    Ok(())
}

fn decode(args: &[String]) -> R {
    let p = positional(args, &[]);
    let [inp, out] = p.as_slice() else {
        return Err("usage: dsp decode IN.dsp OUT.wav".into());
    };
    let d = Dsp::parse(&std::fs::read(inp)?)?;
    let pcm = d.decode();
    std::fs::write(out, Wav::mono(d.header.sample_rate, pcm).to_bytes())?;
    Ok(())
}

fn encode(args: &[String]) -> R {
    let p = positional(args, &["--like", "--rate", "--loop"]);
    let [inp, out] = p.as_slice() else {
        return Err("usage: dsp encode IN.wav OUT.dsp [--like REF.dsp] [--rate HZ] [--loop 0|1] [--pad32]".into());
    };
    let w = Wav::parse(&std::fs::read(inp)?)?;
    let mut o = EncodeOptions { sample_rate: w.rate, loop_flag: 0, pad32: false };
    if let Some(r) = opt(args, "--like") {
        let b = std::fs::read(&r)?;
        let h = Header::parse(&b)?;
        o.sample_rate = h.sample_rate;
        o.loop_flag = h.loop_flag;
        o.pad32 = b.len() != 0x60 + dsp::data_bytes(h.num_nibbles);
    }
    if let Some(r) = opt(args, "--rate") {
        o.sample_rate = r.parse()?;
    }
    if let Some(l) = opt(args, "--loop") {
        o.loop_flag = l.parse()?;
    }
    if args.iter().any(|a| a == "--pad32") {
        o.pad32 = true;
    }
    let mono = resample(&w.to_mono(), w.rate, o.sample_rate);
    let d = dsp::encode(&mono, &o);
    std::fs::write(out, d.to_bytes())?;
    println!(
        "{out}: {} samples at {} Hz ({:.3} s), loop flag {}, {} bytes",
        d.header.num_samples,
        d.header.sample_rate,
        d.header.num_samples as f64 / d.header.sample_rate as f64,
        d.header.loop_flag,
        d.to_bytes().len()
    );
    Ok(())
}

/// The header fields a re-encode must reproduce exactly. Coefficients, ps and
/// loop ps depend on the encoder's coefficient search and are not compared.
fn same_fields(a: &Header, b: &Header) -> Vec<&'static str> {
    let mut diff = Vec::new();
    macro_rules! cmp {
        ($($f:ident),*) => {$( if a.$f != b.$f { diff.push(stringify!($f)); } )*};
    }
    cmp!(num_samples, num_nibbles, sample_rate, loop_flag, format, loop_start, loop_end, current_address, gain, hist1, hist2, loop_hist1, loop_hist2, pad);
    diff
}

fn roundtrip(args: &[String]) -> R {
    let limit: usize = opt(args, "--limit").map(|v| v.parse()).transpose()?.unwrap_or(usize::MAX);
    let mut files = Vec::new();
    for p in positional(args, &["--limit"]) {
        walk(Path::new(&p), &mut files);
    }
    files.truncate(limit);
    let (mut ok, mut worst, mut sum) = (0usize, f64::INFINITY, 0f64);
    let mut n = 0usize;
    for f in &files {
        let b = std::fs::read(f)?;
        let orig = Dsp::parse(&b)?;
        let pcm = orig.decode();
        let o = EncodeOptions {
            sample_rate: orig.header.sample_rate,
            loop_flag: orig.header.loop_flag,
            pad32: !orig.trailer.is_empty(),
        };
        let re = dsp::encode(&pcm, &o);
        let bytes = re.to_bytes();
        let diff = same_fields(&orig.header, &re.header);
        let snr = dsp::snr_db(&pcm, &re.decode());
        let size_ok = bytes.len() == b.len();
        // all-silent clips give no signal power: report them as such
        let silent = pcm.iter().all(|&s| s == 0);
        let lps_note = if orig.header.loop_ps != orig.header.ps { " (original loop_ps != ps)" } else { "" };
        println!(
            "{}: {} samples {} Hz  header {}  size {}  SNR {}{}",
            f.display(),
            orig.header.num_samples,
            orig.header.sample_rate,
            if diff.is_empty() { "same".to_string() } else { format!("DIFF {diff:?}") },
            if size_ok { "same".to_string() } else { format!("DIFF {} vs {}", bytes.len(), b.len()) },
            if silent { "n/a (silent)".to_string() } else { format!("{snr:.1} dB") },
            lps_note
        );
        if diff.is_empty() && size_ok {
            ok += 1;
        }
        if !silent && snr.is_finite() {
            worst = worst.min(snr);
            sum += snr;
            n += 1;
        }
    }
    println!(
        "{} files: {} with identical header fields and size; SNR mean {:.1} dB, worst {:.1} dB over {} non-silent files",
        files.len(),
        ok,
        if n > 0 { sum / n as f64 } else { 0.0 },
        worst,
        n
    );
    Ok(())
}

/// Normalised cross-correlation of `s` against every offset of `x`.
fn ncc(x: &[f32], s: &[f32], step: usize) -> Vec<(usize, f32)> {
    let m = s.len();
    if x.len() < m || m == 0 {
        return Vec::new();
    }
    let ms = s.iter().sum::<f32>() / m as f32;
    let s0: Vec<f32> = s.iter().map(|v| v - ms).collect();
    let ns = s0.iter().map(|v| v * v).sum::<f32>().sqrt();
    // running sums of x and x^2 for the window norm
    let mut c1 = vec![0f64; x.len() + 1];
    let mut c2 = vec![0f64; x.len() + 1];
    for (i, v) in x.iter().enumerate() {
        c1[i + 1] = c1[i] + *v as f64;
        c2[i + 1] = c2[i] + (*v as f64) * (*v as f64);
    }
    (0..=x.len() - m)
        .step_by(step)
        .map(|o| {
            let w = &x[o..o + m];
            let dot: f32 = w.iter().zip(&s0).map(|(a, b)| a * b).sum();
            let sum = c1[o + m] - c1[o];
            let var = (c2[o + m] - c2[o]) - sum * sum / m as f64;
            let nx = var.max(0.0).sqrt() as f32;
            (o, if nx > 1e-3 && ns > 1e-3 { dot / (nx * ns) } else { 0.0 })
        })
        .collect()
}

fn find(args: &[String]) -> R {
    let p = positional(args, &["--top"]);
    let [cap, snd] = p.as_slice() else {
        return Err("usage: dsp find CAPTURE.wav SOUND.dsp [--top N]".into());
    };
    let top: usize = opt(args, "--top").map(|v| v.parse()).transpose()?.unwrap_or(5);
    let w = Wav::parse(&std::fs::read(cap)?)?;
    let d = Dsp::parse(&std::fs::read(snd)?)?;
    let src = resample(&d.decode(), d.header.sample_rate, w.rate);
    let x: Vec<f32> = w.to_mono().iter().map(|&v| v as f32).collect();
    let s: Vec<f32> = src.iter().map(|&v| v as f32).collect();
    // coarse pass at 1/8 rate, then refine each peak at full rate
    let dec = |v: &[f32]| v.chunks(8).map(|c| c.iter().sum::<f32>() / c.len() as f32).collect::<Vec<f32>>();
    let coarse = ncc(&dec(&x), &dec(&s), 1);
    let mut peaks: Vec<(usize, f32)> = Vec::new();
    let mut sorted = coarse.clone();
    sorted.sort_by(|a, b| b.1.total_cmp(&a.1));
    let min_gap = s.len() / 8;
    for (o, c) in sorted {
        if peaks.len() >= top {
            break;
        }
        if peaks.iter().all(|(q, _)| q.abs_diff(o) > min_gap) {
            peaks.push((o, c));
        }
    }
    println!("{snd} ({:.3} s) in {cap} ({:.1} s at {} Hz):", s.len() as f64 / w.rate as f64, x.len() as f64 / w.rate as f64, w.rate);
    for (o, _) in peaks {
        let lo = (o * 8).saturating_sub(64);
        let hi = (o * 8 + 64 + s.len()).min(x.len());
        let best = ncc(&x[lo..hi], &s, 1).into_iter().max_by(|a, b| a.1.total_cmp(&b.1));
        if let Some((off, c)) = best {
            println!("  at {:8.3} s  correlation {:.3}", (lo + off) as f64 / w.rate as f64, c);
        }
    }
    Ok(())
}
