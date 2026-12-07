//! `odf`: Star Wars Battlefront (2004) / Battlefront II (2005) ODF classes
//! (munged `entc`/`wpnc`/`ordc`/`expc` in side and map LVLs) to normalized
//! JSON, and a mapping of BF unit weapons onto SWBF3 `gunInfo` fields.
//!
//! PROP keys are stored as hashes (`zero::fnv`); `keys.txt` (built in) and
//! `--keys` files name them. A key with no name stays `#xxxxxxxx`.

use serde_json::{json, Map, Value};
use std::collections::{BTreeMap, HashMap};
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use zero::class::{find_classes, Class};
use zero::{fnv, open};

const BUILTIN_KEYS: &str = include_str!("../keys.txt");

const USAGE: &str = "\
odf: SWBF / SWBF II ODF classes to JSON, and to SWBF3 gunInfo fields

  odf dump LVL|DIR... [--keys FILE]... [-o OUT.json]
        every class: lvl, kind (entc/wpnc/ordc/expc), name, base, props (in file order)
  odf unit NAME LVL|DIR... [--keys FILE]... [-o OUT.json]
        one soldier class with its BASE chain resolved, its weapons (WeaponName*)
        and each weapon's ordnance resolved and normalized (units in the JSON)
  odf map MAPPING.json LVL|DIR... [--keys FILE]... [-o EDITS.tsv]
        apply a mapping (BF unit -> SWBF3 gunInfo) and write the SWBF3 field edits
  odf keys CANDIDATES.txt LVL|DIR...
        which candidate names match the PROP key hashes of the LVLs (to grow keys.txt)
";

type R<T = ()> = Result<T, Box<dyn std::error::Error>>;

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let r = match args.first().map(String::as_str) {
        Some("dump") => dump(&args[1..]),
        Some("unit") => unit_cmd(&args[1..]),
        Some("map") => map_cmd(&args[1..]),
        Some("keys") => keys_cmd(&args[1..]),
        _ => {
            eprint!("{USAGE}");
            return ExitCode::from(2);
        }
    };
    match r {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("odf: {e}");
            ExitCode::FAILURE
        }
    }
}

struct Args {
    pos: Vec<String>,
    keys: Vec<String>,
    out: Option<String>,
}

fn parse_args(a: &[String]) -> Args {
    let (mut pos, mut keys, mut out) = (Vec::new(), Vec::new(), None);
    let mut i = 0;
    while i < a.len() {
        match a[i].as_str() {
            "--keys" => {
                keys.extend(a.get(i + 1).cloned());
                i += 2;
            }
            "-o" => {
                out = a.get(i + 1).cloned();
                i += 2;
            }
            x => {
                pos.push(x.to_string());
                i += 1;
            }
        }
    }
    Args { pos, keys, out }
}

fn lvls(p: &Path, out: &mut Vec<PathBuf>) {
    if p.is_dir() {
        let mut e: Vec<_> = std::fs::read_dir(p).into_iter().flatten().flatten().map(|e| e.path()).collect();
        e.sort();
        for x in e {
            lvls(&x, out);
        }
    } else if p.extension().is_some_and(|e| e.eq_ignore_ascii_case("lvl")) {
        out.push(p.to_path_buf());
    }
}

/// Classes of every LVL, tagged with their file stem.
fn load(paths: &[String]) -> R<Vec<(String, Class)>> {
    let mut files = Vec::new();
    for p in paths {
        lvls(Path::new(p), &mut files);
    }
    if files.is_empty() {
        return Err("no .lvl inputs".into());
    }
    let mut out = Vec::new();
    for f in files {
        let buf = std::fs::read(&f)?;
        let Ok(inner) = open(&buf) else { continue };
        let stem = f.file_stem().unwrap().to_string_lossy().to_ascii_lowercase();
        for c in find_classes(inner) {
            out.push((stem.clone(), c));
        }
    }
    Ok(out)
}

fn key_names(extra: &[String]) -> R<HashMap<u32, String>> {
    let mut m = HashMap::new();
    let mut add = |text: &str| {
        for l in text.lines() {
            let l = l.trim();
            if !l.is_empty() && !l.starts_with('#') {
                m.entry(fnv(l)).or_insert_with(|| l.to_string());
            }
        }
    };
    add(BUILTIN_KEYS);
    for f in extra {
        add(&std::fs::read_to_string(f)?);
    }
    Ok(m)
}

fn kname(keys: &HashMap<u32, String>, h: u32) -> String {
    keys.get(&h).cloned().unwrap_or_else(|| format!("#{h:08x}"))
}

fn write_out(out: &Option<String>, text: String) -> R {
    match out {
        Some(p) => {
            std::fs::write(p, text)?;
            eprintln!("wrote {p}");
        }
        None => println!("{text}"),
    }
    Ok(())
}

fn dump(a: &[String]) -> R {
    let a = parse_args(a);
    let keys = key_names(&a.keys)?;
    let classes = load(&a.pos)?;
    let mut unknown = BTreeMap::new();
    let list: Vec<Value> = classes
        .iter()
        .map(|(lvl, c)| {
            let props: Vec<Value> = c
                .props
                .iter()
                .map(|(k, v)| {
                    if !keys.contains_key(k) {
                        *unknown.entry(*k).or_insert(0usize) += 1;
                    }
                    json!([kname(&keys, *k), v])
                })
                .collect();
            json!({"lvl": lvl, "kind": c.kind, "name": c.name, "base": c.base, "props": props})
        })
        .collect();
    let doc = json!({
        "classes": list,
        "unnamed_keys": unknown.len(),
        "note": "props are [key, value] in file order; '#xxxxxxxx' = key hash without a known name",
    });
    eprintln!("{} classes, {} distinct unnamed keys", classes.len(), unknown.len());
    write_out(&a.out, serde_json::to_string_pretty(&doc)?)
}

/// Class lookup by lower-case name; a later LVL does not replace an earlier one.
struct Db<'a> {
    by_name: HashMap<String, &'a Class>,
    keys: HashMap<u32, String>,
}

impl<'a> Db<'a> {
    fn new(classes: &'a [(String, Class)], keys: HashMap<u32, String>) -> Self {
        let mut by_name = HashMap::new();
        for (_, c) in classes {
            by_name.entry(c.name.to_ascii_lowercase()).or_insert(c);
        }
        Db { by_name, keys }
    }

    /// Props of `name` with its BASE chain applied (parent first, child wins), the
    /// chain itself, and the engine class label the chain ends on.
    fn resolve(&self, name: &str) -> Option<(BTreeMap<String, Vec<String>>, Vec<String>, String)> {
        let mut chain = Vec::new();
        let mut cur = self.by_name.get(&name.to_ascii_lowercase()).copied()?;
        let label;
        loop {
            chain.push(cur);
            match self.by_name.get(&cur.base.to_ascii_lowercase()) {
                Some(p) if chain.len() < 16 && !chain.iter().any(|c| std::ptr::eq(*c, *p)) => cur = p,
                _ => {
                    label = cur.base.clone();
                    break;
                }
            }
        }
        let mut props: BTreeMap<String, Vec<String>> = BTreeMap::new();
        for c in chain.iter().rev() {
            let mut own: BTreeMap<String, Vec<String>> = BTreeMap::new();
            for (k, v) in &c.props {
                own.entry(kname(&self.keys, *k)).or_default().push(v.clone());
            }
            props.extend(own); // a key set by the child replaces all of the parent's values
        }
        Some((props, chain.iter().map(|c| c.name.clone()).collect(), label))
    }
}

fn first<'p>(p: &'p BTreeMap<String, Vec<String>>, k: &str) -> Option<&'p str> {
    p.iter().find(|(n, _)| n.eq_ignore_ascii_case(k)).and_then(|(_, v)| v.first()).map(String::as_str)
}

fn num(p: &BTreeMap<String, Vec<String>>, k: &str) -> Option<f64> {
    first(p, k)?.split_whitespace().next()?.trim_matches('"').parse().ok()
}

/// Normalized stats of one weapon and its ordnance (BF1/BF2 semantics per openbf
/// analysis/re-blaster-damage.md §7-8).
fn weapon_json(db: &Db, name: &str) -> Value {
    let Some((w, wchain, wlabel)) = db.resolve(name) else {
        return json!({"name": name, "error": "class not in the given LVLs"});
    };
    let ord_name = first(&w, "OrdnanceName").or_else(|| first(&w, "Ordnance")).map(|s| s.trim_matches('"').to_string());
    let ord = ord_name.as_deref().and_then(|o| db.resolve(o));
    let o = ord.as_ref().map(|x| &x.0);
    let on = |k: &str| o.and_then(|o| num(o, k));
    let shot_delay = num(&w, "ShotDelay");
    let velocity = on("Velocity");
    let lifespan = on("LifeSpan");
    let damage = on("MaxDamage").or_else(|| on("Damage"));
    let mut n = Map::new();
    let mut put = |k: &str, v: Option<f64>| {
        if let Some(v) = v {
            n.insert(k.into(), json!(v));
        }
    };
    put("shot_delay_s", shot_delay);
    put("rounds_per_second", shot_delay.filter(|d| *d > 0.0).map(|d| 1.0 / d));
    put("rounds_per_clip", num(&w, "RoundsPerClip"));
    put("reload_time_s", num(&w, "ReloadTime"));
    put("shots_per_salvo", num(&w, "ShotsPerSalvo"));
    put("salvo_count", num(&w, "SalvoCount"));
    put("heat_per_shot", num(&w, "HeatPerShot"));
    put("yaw_spread_deg", num(&w, "YawSpread"));
    put("pitch_spread_deg", num(&w, "PitchSpread"));
    put("spread_per_shot_deg", num(&w, "SpreadPerShot"));
    put("spread_recover_rate_deg_s", num(&w, "SpreadRecoverRate"));
    put("spread_threshold_deg", num(&w, "SpreadThreshold"));
    put("spread_limit_deg", num(&w, "SpreadLimit"));
    put("zoom_max", num(&w, "ZoomMax"));
    put("lock_on_range_m", num(&w, "LockOnRange"));
    put("ai_min_range_m", num(&w, "MinRange"));
    put("ai_optimal_range_m", num(&w, "OptimalRange"));
    put("ai_max_range_m", num(&w, "MaxRange"));
    put("bolt_velocity_m_s", velocity);
    put("bolt_lifespan_s", lifespan);
    put("bolt_range_m", velocity.zip(lifespan).map(|(v, l)| v * l));
    put("damage", damage);
    // BF2 time-based falloff keys (names not recovered; openbf re-blaster-damage §7.3)
    put("falloff_start_s", o.and_then(|o| num(o, "#a74561b2")));
    put("falloff_duration_s", o.and_then(|o| num(o, "#ee08d1ba")));
    put("end_damage", o.and_then(|o| num(o, "#955f71e9")));
    for s in ["PersonScale", "DroidScale", "AnimalScale", "VehicleScale", "BuildingScale", "ShieldScale"] {
        put(&format!("{}_scale", s.trim_end_matches("Scale").to_ascii_lowercase()), on(s));
    }
    let snd = |k: &str| first(&w, k).map(|s| s.trim_matches('"').to_string());
    json!({
        "name": name,
        "chain": wchain,
        "class_label": wlabel,
        "ordnance": ord_name,
        "ordnance_chain": ord.as_ref().map(|x| x.1.clone()),
        "ordnance_label": ord.as_ref().map(|x| x.2.clone()),
        "fire_sound": snd("FireSound"),
        "normalized": n,
        "weapon_props": w,
        "ordnance_props": o,
    })
}

fn unit_json(db: &Db, name: &str) -> R<Value> {
    let (p, chain, label) = db.resolve(name).ok_or_else(|| format!("{name}: no such class in the given LVLs"))?;
    let mut weapons: Vec<String> = Vec::new();
    for (k, v) in &p {
        if k.to_ascii_lowercase().starts_with("weaponname") {
            weapons.extend(v.iter().map(|s| s.trim_matches('"').to_string()));
        }
    }
    let mut n = Map::new();
    for (k, out) in [
        ("MaxHealth", "max_health"),
        ("MaxSpeed", "max_speed_m_s"),
        ("MaxStrafeSpeed", "max_strafe_speed_m_s"),
        ("JumpHeight", "jump_height_m"),
        ("AddHealth", "health_regen_per_s"),
        ("MaxShield", "max_shield"),
    ] {
        if let Some(v) = num(&p, k) {
            n.insert(out.into(), json!(v));
        }
    }
    Ok(json!({
        "name": name,
        "chain": chain,
        "class_label": label,
        "normalized": n,
        "weapons": weapons.iter().map(|w| weapon_json(db, w)).collect::<Vec<_>>(),
        "props": p,
    }))
}

fn unit_cmd(a: &[String]) -> R {
    let a = parse_args(a);
    let (name, inputs) = a.pos.split_first().ok_or("usage: odf unit NAME LVL...")?;
    let classes = load(inputs)?;
    let db = Db::new(&classes, key_names(&a.keys)?);
    write_out(&a.out, serde_json::to_string_pretty(&unit_json(&db, name)?)?)
}

/// MAPPING.json:
/// { "trooper_health": { "bf_unit": "rep_inf_ep3_rifleman", "swbf3": 1.6 },
///   "units": [ { "unit": "rep_inf_ep3_rifleman", "weapon": 0, "gun": "bfdc15BR", "fields": [...] },
///              { "unit": "cis_inf_rifleman", "weapon": "cis_weap_inf_rifle", "gun": "bfE5Blaster" } ] }
/// `weapon`: index into the unit's WeaponName list, or a weapon class name. Damage is scaled
/// from the BF trooper's MaxHealth (`bf_unit`, or a number `bf`) to the SWBF3 trooper's.
/// Field rules (BF value -> SWBF3 fireInfo field):
///   bulletDamage     = damage / bf trooper health * swbf3 trooper health
///   autoFireTime     = shot_delay_s;  manualFireTime = shot_delay_s
///   clipSize         = rounds_per_clip
///   bulletSpeed      = bolt_velocity_m_s;  bulletExpireTime = bolt_lifespan_s
///   inaccuracyMax    = tan(spread_limit_deg);  inaccuracyIncreasePerBullet = tan(spread_per_shot_deg)
///   inaccuracyDecreaseRate = tan(spread_recover_rate_deg_s)
fn map_cmd(a: &[String]) -> R {
    let a = parse_args(a);
    let (mapping, inputs) = a.pos.split_first().ok_or("usage: odf map MAPPING.json LVL...")?;
    let m: Value = serde_json::from_str(&std::fs::read_to_string(mapping)?)?;
    let classes = load(inputs)?;
    let db = Db::new(&classes, key_names(&a.keys)?);
    let mut tsv = String::from("gun\tblock\tfield\tvalue\tsource\n");
    let swbf3_health = m["trooper_health"]["swbf3"].as_f64().unwrap_or(1.0);
    for u in m["units"].as_array().ok_or("mapping: no units")? {
        let unit = u["unit"].as_str().ok_or("mapping: unit name")?;
        let gun = u["gun"].as_str().ok_or("mapping: gun name")?;
        let uj = unit_json(&db, unit)?;
        let w = match &u["weapon"] {
            Value::String(name) => weapon_json(&db, name),
            v => {
                let wi = v.as_u64().unwrap_or(0) as usize;
                uj["weapons"].get(wi).cloned().ok_or_else(|| format!("{unit}: no weapon {wi}"))?
            }
        };
        if w.get("error").is_some() {
            return Err(format!("{unit}: {}", w).into());
        }
        let n = &w["normalized"];
        let bf_health = match (m["trooper_health"]["bf"].as_f64(), m["trooper_health"]["bf_unit"].as_str()) {
            (Some(h), _) => Some(h),
            (None, Some(t)) => unit_json(&db, t)?["normalized"]["max_health"].as_f64(),
            _ => uj["normalized"]["max_health"].as_f64(),
        };
        let g = |k: &str| n[k].as_f64();
        let tan = |deg: Option<f64>| deg.map(|d| d.to_radians().tan());
        let rules: Vec<(&str, Option<f64>, String)> = vec![
            (
                "bulletDamage",
                g("damage").zip(bf_health).map(|(d, h)| d / h * swbf3_health),
                format!(
                    "MaxDamage {} / BF trooper MaxHealth {} x SWBF3 trooper fullhealth {swbf3_health}",
                    g("damage").map_or("?".into(), |v| v.to_string()),
                    bf_health.map_or("?".into(), |v| v.to_string())
                ),
            ),
            ("autoFireTime", g("shot_delay_s"), "ShotDelay".into()),
            ("manualFireTime", g("shot_delay_s"), "ShotDelay".into()),
            ("clipSize", g("rounds_per_clip"), "RoundsPerClip".into()),
            ("bulletSpeed", g("bolt_velocity_m_s"), "ordnance Velocity".into()),
            ("bulletExpireTime", g("bolt_lifespan_s"), "ordnance LifeSpan".into()),
            ("inaccuracyMax", tan(g("spread_limit_deg")), "tan(SpreadLimit)".into()),
            ("inaccuracyIncreasePerBullet", tan(g("spread_per_shot_deg")), "tan(SpreadPerShot)".into()),
            ("inaccuracyDecreaseRate", tan(g("spread_recover_rate_deg_s")), "tan(SpreadRecoverRate)".into()),
        ];
        let want: Vec<&str> = u["fields"].as_array().map(|f| f.iter().filter_map(Value::as_str).collect()).unwrap_or_default();
        for (field, v, src) in rules {
            if !want.is_empty() && !want.contains(&field) {
                continue;
            }
            let Some(v) = v else {
                eprintln!("{unit} -> {gun}: {field}: no source value, left alone");
                continue;
            };
            let val = if field == "clipSize" { format!("{}", v.round() as i64) } else { format!("{}f", round6(v)) };
            tsv.push_str(&format!(
                "{gun}\tfireInfo\t{field}\t{val}\t{unit} / {} ({src})\n",
                w["name"].as_str().unwrap_or("?")
            ));
        }
    }
    write_out(&a.out, tsv)
}

fn round6(v: f64) -> f64 {
    (v * 1e6).round() / 1e6
}

fn keys_cmd(a: &[String]) -> R {
    let a = parse_args(a);
    let (cands, inputs) = a.pos.split_first().ok_or("usage: odf keys CANDIDATES.txt LVL...")?;
    let classes = load(inputs)?;
    let mut used: BTreeMap<u32, usize> = BTreeMap::new();
    for (_, c) in &classes {
        for (k, _) in &c.props {
            *used.entry(*k).or_default() += 1;
        }
    }
    let mut found = BTreeMap::new();
    for l in std::fs::read_to_string(cands)?.lines() {
        let l = l.trim();
        if !l.is_empty() && used.contains_key(&fnv(l)) {
            found.entry(fnv(l)).or_insert_with(|| l.to_string());
        }
    }
    for name in found.values() {
        println!("{name}");
    }
    eprintln!("{} of {} distinct key hashes named", found.len(), used.len());
    Ok(())
}
