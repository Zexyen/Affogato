//! recomplauncher.json's settings are the launcher's rows (setting_defs() in launcher/src/app.cpp): the same keys, values,
//! names and tabs, and the defaults of config/*.ini. A row the game has no hook for (game_row() in game_options.h) is in
//! neither. The two are read as text, so a new spelling there may need a line here; it fails, it does not pass unread.

use serde_json::Value;
use std::collections::BTreeSet;
use std::path::Path;

const TABS: [&str; 5] = ["Display", "Graphics", "Upscaling", "Controls", "General"];

fn read(rel: &str) -> String {
    // the shared files, then the project's own (recomplauncher.json, config/, the game's project.h)
    let shared = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..").join(rel);
    let own = Path::new(env!("AG_GAME_DIR")).join("../..").join(rel);
    let p = if rel.starts_with("launcher/") || rel.starts_with("runtime/") { shared } else { own };
    std::fs::read_to_string(&p)
        .unwrap_or_else(|e| panic!("{}: {}", p.display(), e))
        .replace("\r\n", "\n")
}

fn between<'a>(text: &'a str, from: &str, to: &str) -> &'a str {
    let a = text.find(from).unwrap_or_else(|| panic!("no {from:?}")) + from.len();
    &text[a..a + text[a..].find(to).unwrap_or_else(|| panic!("no {to:?} after {from:?}"))]
}

/// the lines of `#define NAME(X) \`, the first there is: the game's project.h is read before the defaults
fn macro_body(options: &str, name: &str) -> String {
    let mut lines = options.lines().skip_while(|l| !l.starts_with(&format!("#define {name}(X)")));
    let mut out = String::new();
    while let Some(l) = lines.next() {
        out += l.trim_end_matches('\\');
        if !l.ends_with('\\') {
            break;
        }
    }
    out
}

/// GAME_LANGUAGES's X("code", "name") pairs as JSON pairs
fn languages(options: &str) -> String {
    let list = macro_body(options, "GAME_LANGUAGES");
    let pairs: Vec<String> = list.split("X(").skip(1).map(|x| format!("[{}\"]", &x[..x.find("\")").unwrap()])).collect();
    assert!(!pairs.is_empty());
    pairs.join(",")
}

/// a row's name in the game's own words (GAME_ROW_TEXTS's X("key", "name", "help")), if it has one
fn own_name(options: &str, key: &str) -> Option<String> {
    let list = macro_body(options, "GAME_ROW_TEXTS");
    let name = list.split("X(").find_map(|x| x.strip_prefix(&format!("\"{key}\",")))?.split('"').nth(1)?;
    (!name.is_empty()).then(|| name.to_string())
}

/// GAME_SCALES's X("0.5") as setting_defs()'s options (its SCALE_OPTION)
fn scales(options: &str) -> String {
    let list = macro_body(options, "GAME_SCALES");
    list.split("X(\"").skip(1).map(|x| x.split('"').next().unwrap()).map(|v| format!("[\"{v}\",\"{v} ×\"],")).collect()
}

/// GAME_SWITCHES's or GAME_PAD_SWITCHES's X(ID, "key", "name", "note", "help") as setting_defs()'s rows (its SWITCH_OPTION)
fn switches(options: &str, name: &str) -> String {
    let list = macro_body(options, name);
    let rest = if name == "GAME_SWITCHES" {
        r#"[["on","On"],["off","Off"]],4"#
    } else {
        r#"[["off","Off"],["on","On"]],3,null,"/controllers.ini","general""#
    };
    let rows = list.split("X(").skip(1).map(|x| {
        let s: Vec<&str> = x.split('"').skip(1).step_by(2).collect();
        format!("[\"{}\",\"{}\",\"{}\",{rest}],", s[0], s[1], s[2])
    });
    rows.collect()
}

/// the braces of setting_defs() as JSON: { } are lists, a macro of the game's is its value, another name (nullptr) is null
fn rows(app: &str, options: &str) -> Vec<Value> {
    let define = |name: &str| options.lines().find_map(|l| l.strip_prefix(&format!("#define {name} "))).unwrap().split_whitespace().next().unwrap();
    let table = between(app, "std::vector<SettingDef> d = {", "\n\t};");
    let (mut out, mut it) = (String::from("["), table.chars().peekable());
    while let Some(c) = it.next() {
        match c {
            '"' => {
                out.push(c);
                while let Some(c) = it.next() {
                    out.push(c);
                    match c {
                        '\\' => out.push(it.next().unwrap()),
                        '"' => break,
                        _ => {}
                    }
                }
            }
            '#' => while it.next_if(|c| *c != '\n').is_some() {},
            '/' if it.peek() == Some(&'/') => while it.next_if(|c| *c != '\n').is_some() {},
            '{' => out.push('['),
            '}' => {
                out.truncate(out.trim_end_matches(',').len());
                out.push(']');
            }
            c if c.is_ascii_alphabetic() => {
                let mut name = c.to_string();
                while let Some(c) = it.next_if(|c| c.is_ascii_alphanumeric() || *c == '_') {
                    name.push(c);
                }
                if name == "GAME_LANGUAGES" {
                    while it.next() != Some(')') {}
                    out += &languages(options);
                } else if name == "GAME_SCALES" {
                    while it.next() != Some(')') {}
                    out += &scales(options);
                } else if name == "GAME_SWITCHES" || name == "GAME_PAD_SWITCHES" {
                    while it.next() != Some(')') {}
                    out += &switches(options, &name);
                } else if name == "LAUNCHER_ROWS" {
                    // the launcher's own (launcher.ini): not RecompLauncher's
                } else if name == "GAME_STR" {
                    it.next();
                    let name: String = std::iter::from_fn(|| it.next_if(|c| *c != ')')).collect();
                    it.next();
                    out += &format!("\"{}\"", define(&name));
                } else if name == "GAME_MOUSE_CAMERA_DEFAULT" || name == "GAME_MP_DEFAULT" {
                    out += define(&name);
                } else {
                    out += "null";
                }
            }
            c if c.is_whitespace() => {}
            c => out.push(c),
        }
    }
    out.truncate(out.trim_end_matches(',').len());
    out.push(']');
    serde_json::from_str(&out).unwrap_or_else(|e| panic!("setting_defs(): {e}\n{out}"))
}

/// game_row(key): the macros' defaults put into its return expression (names, numbers, !=, && and ||)
fn shown(options: &str, key: &str) -> bool {
    let Some((_, rest)) = options.split_once(&format!("if (!strcmp(key, \"{key}\")) return ")) else {
        return true;
    };
    let value = |s: &str| -> i64 {
        let s = s.trim();
        let define = || options.lines().find_map(|l| l.strip_prefix(&format!("#define {s} ")));
        s.parse()
            .ok()
            .or_else(|| define()?.split_whitespace().next()?.parse().ok())
            .unwrap_or_else(|| panic!("game_row({key}): {s:?} is not a number"))
    };
    rest[..rest.find(';').unwrap()].split("||").any(|any| {
        any.split("&&").all(|all| match all.split_once("!=") {
            Some((a, b)) => value(a) != value(b),
            None => value(all) != 0,
        })
    })
}

/// GAME_GFX_PRESETS's keys whose row the game has: (key, the values of Low, Medium, High, Ultra)
fn presets(options: &str) -> Vec<(String, Vec<String>)> {
    let list = macro_body(options, "GAME_GFX_PRESETS");
    let all = list.split("X(").skip(1).map(|x| {
        let mut v = x[..x.find(')').unwrap()].split(',').map(|s| s.trim().trim_matches('"').to_string());
        (v.next().unwrap(), v.collect())
    });
    all.filter(|(key, _)| shown(options, key)).collect()
}

/// the value of [section] key in an ini file's text
fn ini<'a>(text: &'a str, section: &str, key: &str) -> Option<&'a str> {
    let mut now = "";
    text.lines().find_map(|l| {
        if let Some(s) = l.strip_prefix('[') {
            now = s.trim_end().trim_end_matches(']');
        }
        let (k, v) = l.split_once('=')?;
        (now == section && !l.starts_with(';') && k.trim() == key).then(|| v.trim())
    })
}

fn plain(label: &Value) -> String {
    label.as_str().unwrap().replace('×', "x").replace(' ', "").to_lowercase()
}

#[test]
fn settings_are_the_launchers() {
    let app = read("launcher/src/app.cpp");
    let project = std::fs::read_to_string(Path::new(env!("AG_GAME_DIR")).join("runtime/project.h")).unwrap();
    let options = project + &read("runtime/game_options.h") + &read("runtime/mp_game.h");
    let defs = rows(&app, &options);
    let manifest: Value = serde_json::from_str(&read("recomplauncher.json")).unwrap();
    let (graphics, controllers) = (read("config/graphics.ini"), read("config/controllers.ini"));
    let mut seen = BTreeSet::new();
    for s in manifest["settings"].as_array().unwrap() {
        let id = s["id"].as_str().unwrap();
        let pads = s.get("in").is_some_and(|v| v == "controllers");
        // one value: the first key's; the window's size is two keys here and one row there
        let value = |set: &Value| match (set.get("width"), set.get("height")) {
            (Some(w), Some(h)) => format!("{}x{}", w.as_str().unwrap(), h.as_str().unwrap()),
            _ => set.as_object().unwrap().values().next().unwrap().as_str().unwrap().to_string(),
        };
        let choices = s["choices"].as_array().unwrap();
        if id == "graphics_preset" {
            // sets several keys, each with a row of its own: game_options.h's table
            let row = defs.iter().find(|d| d[0] == id).unwrap();
            seen.insert(id.to_string());
            for (i, c) in choices.iter().enumerate() {
                assert_eq!(plain(&c["label"]), plain(&row[3][i][1]), "{id}: choice {i}");
                let want: serde_json::Map<_, _> = presets(&options).into_iter().map(|(k, v)| (k, v[i].clone().into())).collect();
                assert_eq!(c["set"], Value::Object(want), "{id}: choice {i} and GAME_GFX_PRESETS");
            }
            assert_eq!((choices.len(), &s["defaults"]), (4, &choices[1]["set"]), "{id}: Medium is the default");
            continue;
        }
        let first = choices[0]["set"].as_object().unwrap().keys().next().unwrap().as_str();
        let (section, key) = first.split_once('/').unwrap_or(("", first));
        let key = if key == "width" { "size" } else { key };
        let file = if pads { "/controllers.ini" } else { "/graphics.ini" };
        let row = defs
            .iter()
            .find(|d| {
                d[0] == key && d.get(6).and_then(Value::as_str).unwrap_or("/graphics.ini") == file && d.get(7).and_then(Value::as_str).unwrap_or("") == section
            })
            .unwrap_or_else(|| panic!("{id}: the launcher has no row for {first} in {file}"));
        assert!(
            shown(&options, key),
            "{id}: the launcher hides this row until the game has its hook (game_options.h)"
        );
        assert!(seen.insert(key.to_string()), "{id}: {key} is there twice");
        let name = own_name(&options, key).map_or(row[1].clone(), Value::from);
        assert_eq!(plain(&s["label"]), plain(&name), "{id}: name");
        assert_eq!(s["group"], TABS[row[4].as_u64().unwrap_or(0) as usize], "{id}: tab");
        let here: Vec<_> = choices.iter().map(|c| (value(&c["set"]), plain(&c["label"]))).collect();
        let there: Vec<_> = row[3]
            .as_array()
            .unwrap()
            .iter()
            .map(|o| (o[0].as_str().unwrap().to_string(), plain(&o[1])))
            .collect();
        assert_eq!(here, there, "{id}: choices, recomplauncher.json's and then setting_defs()'s");
        let dflt = row.get(5).filter(|v| !v.is_null()).unwrap_or(&row[3][0][0]);
        assert_eq!(value(&s["defaults"]), dflt.as_str().unwrap(), "{id}: default");
        let text = if pads { &controllers } else { &graphics };
        for (k, v) in s["defaults"].as_object().unwrap() {
            let (section, key) = k.split_once('/').unwrap_or(("", k));
            assert_eq!(ini(text, section, key), v.as_str(), "{id}: {k} in config{file}");
        }
        for k in choices.iter().flat_map(|c| c["set"].as_object().unwrap().keys()) {
            assert!(s["defaults"].get(k).is_some(), "{id}: {k} has no default");
        }
    }
    for d in &defs {
        let key = d[0].as_str().unwrap();
        // (launcher.ini: the launcher's own sounds and update check)
        if d.get(6).is_none_or(|f| f != "/launcher.ini") && shown(&options, key) {
            assert!(seen.contains(key), "recomplauncher.json has no setting for the launcher's row {key}");
        }
    }
}

#[test]
fn hidden_rows_are_read() {
    let o =
        "#define A 0\n#define B 7\nif (!strcmp(key, \"a\")) return A;\nif (!strcmp(key, \"b\")) return A != B;\nif (!strcmp(key, \"c\")) return A || B && 1;\n";
    assert!(!shown(o, "a") && shown(o, "b") && shown(o, "c") && shown(o, "d"));
}
