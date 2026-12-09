use crate::windows_job::{elapsed_ms, hide_console};
use serde::Serialize;
use serde_json::{json, Value};
use std::{
    fs,
    io::Read,
    path::{Path, PathBuf},
    process::{Command, Stdio},
    thread,
    time::{Duration, SystemTime, UNIX_EPOCH},
};

#[derive(Clone, Debug, Serialize)]
pub struct AdbStatus {
    pub path: Option<String>,
    pub version: Option<String>,
    pub ok: bool,
    pub error: Option<String>,
}

#[derive(Clone, Debug, Serialize)]
pub struct DiagnosticsBundleResult {
    pub zip_path: String,
    pub directory: String,
    pub files: Vec<String>,
}

/// Read-only ADB check: runs ONLY `adb version`. Never calls `start-server`, `reconnect`, or `kill-server`.
pub fn check_adb_status(adb_path: Option<&Path>) -> AdbStatus {
    let Some(path) = adb_path else {
        return AdbStatus {
            path: None,
            version: None,
            ok: false,
            error: Some("未找到 ADB 可执行文件".into()),
        };
    };
    let path_str = path.to_string_lossy().to_string();
    if !path.is_file() {
        return AdbStatus {
            path: Some(path_str),
            version: None,
            ok: false,
            error: Some("ADB 文件不存在，请检查 platform-tools 安装".into()),
        };
    }
    let mut cmd = Command::new(path);
    cmd.arg("version")
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    hide_console(&mut cmd);
    let mut child = match cmd.spawn() {
        Ok(c) => c,
        Err(e) => {
            return AdbStatus {
                path: Some(path_str),
                version: None,
                ok: false,
                error: Some(format!("无法执行 adb version：{e}")),
            };
        }
    };
    let deadline = elapsed_ms() + 5_000;
    loop {
        match child.try_wait() {
            Ok(Some(status)) => {
                let mut stdout = String::new();
                let mut stderr = String::new();
                if let Some(mut out) = child.stdout.take() {
                    let _ = out.read_to_string(&mut stdout);
                }
                if let Some(mut err) = child.stderr.take() {
                    let _ = err.read_to_string(&mut stderr);
                }
                let version_text = stdout
                    .lines()
                    .map(str::trim)
                    .filter(|line| !line.is_empty())
                    .collect::<Vec<_>>()
                    .join(" · ");
                if status.success() && !version_text.is_empty() {
                    return AdbStatus {
                        path: Some(path_str),
                        version: Some(version_text),
                        ok: true,
                        error: None,
                    };
                }
                let reason = stderr.trim();
                return AdbStatus {
                    path: Some(path_str),
                    version: if version_text.is_empty() { None } else { Some(version_text) },
                    ok: false,
                    error: Some(if reason.is_empty() {
                        format!("adb version 返回异常状态 ({status})")
                    } else {
                        reason.to_string()
                    }),
                };
            }
            Ok(None) => {
                if elapsed_ms() >= deadline {
                    let _ = child.kill();
                    let _ = child.wait();
                    return AdbStatus {
                        path: Some(path_str),
                        version: None,
                        ok: false,
                        error: Some("adb version 执行超时".into()),
                    };
                }
                thread::sleep(Duration::from_millis(20));
            }
            Err(e) => {
                let _ = child.kill();
                let _ = child.wait();
                return AdbStatus {
                    path: Some(path_str),
                    version: None,
                    ok: false,
                    error: Some(format!("等待 adb version 失败：{e}")),
                };
            }
        }
    }
}

pub fn mask_serial(serial: &str) -> String {
    let trimmed = serial.trim();
    let chars: Vec<char> = trimmed.chars().collect();
    if chars.len() <= 4 {
        "****".to_string()
    } else {
        let tail: String = chars[chars.len() - 4..].iter().collect();
        format!("****{tail}")
    }
}

pub fn collect_known_serials(snapshot: &Value) -> Vec<String> {
    let mut serials = Vec::new();
    let mut push = |v: &Value| {
        if let Some(s) = v.as_str() {
            let trimmed = s.trim();
            if trimmed.len() >= 4 && !serials.iter().any(|x| x == trimmed) {
                serials.push(trimmed.to_string());
            }
        }
    };
    push(&snapshot["target"]["serial"]);
    push(&snapshot["target_observation"]["serial"]);
    push(&snapshot["session"]["target"]["serial"]);
    if let Some(arr) = snapshot["devices"].as_array() {
        for d in arr {
            push(&d["serial"]);
        }
    }
    serials.sort_by(|a, b| b.len().cmp(&a.len()));
    serials
}

fn replace_case_insensitive(haystack: &str, needle: &str, replacement: &str) -> String {
    if needle.is_empty() {
        return haystack.to_string();
    }
    let hay_lower = haystack.to_lowercase();
    let needle_lower = needle.to_lowercase();
    if hay_lower.len() != haystack.len() || needle_lower.len() != needle.len() {
        return haystack.replace(needle, replacement);
    }
    let mut out = String::with_capacity(haystack.len());
    let mut idx = 0;
    while let Some(pos) = hay_lower[idx..].find(&needle_lower) {
        out.push_str(&haystack[idx..idx + pos]);
        out.push_str(replacement);
        idx += pos + needle.len();
    }
    out.push_str(&haystack[idx..]);
    out
}

fn mask_json_serial_fields(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    let bytes = input.as_bytes();
    let needle = "\"serial\"";
    let mut i = 0;
    while i < bytes.len() {
        if input[i..].starts_with(needle) {
            out.push_str(needle);
            i += needle.len();
            let start_ws = i;
            while i < bytes.len() && matches!(bytes[i], b' ' | b'\t' | b'\r' | b'\n') {
                i += 1;
            }
            if i < bytes.len() && bytes[i] == b':' {
                i += 1;
                while i < bytes.len() && matches!(bytes[i], b' ' | b'\t' | b'\r' | b'\n') {
                    i += 1;
                }
                if i < bytes.len() && bytes[i] == b'"' {
                    out.push_str(&input[start_ws..=i]);
                    i += 1;
                    let val_start = i;
                    while i < bytes.len() {
                        if bytes[i] == b'\\' && i + 1 < bytes.len() {
                            i += 2;
                            continue;
                        }
                        if bytes[i] == b'"' {
                            break;
                        }
                        i += 1;
                    }
                    let val = &input[val_start..i];
                    if val.is_empty() {
                        out.push_str(val);
                    } else {
                        out.push_str(&mask_serial(val));
                    }
                    if i < bytes.len() && bytes[i] == b'"' {
                        out.push('"');
                        i += 1;
                    }
                    continue;
                }
            }
            out.push_str(&input[start_ws..i]);
            continue;
        }
        let ch = input[i..].chars().next().unwrap();
        out.push(ch);
        i += ch.len_utf8();
    }
    out
}

fn mask_cli_serial_flags(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    let mut i = 0;
    let bytes = input.as_bytes();
    while i < bytes.len() {
        let matched = if input[i..].starts_with(" -s ") {
            Some(" -s ")
        } else if input[i..].starts_with("serial=") {
            Some("serial=")
        } else {
            None
        };
        if let Some(prefix) = matched {
            out.push_str(prefix);
            i += prefix.len();
            let start = i;
            while i < bytes.len()
                && !matches!(bytes[i], b' ' | b'\t' | b'\r' | b'\n' | b'"' | b'\'' | b',' | b')' | b']' | b'}')
            {
                i += 1;
            }
            let token = &input[start..i];
            if token.is_empty() {
                out.push_str(token);
            } else {
                out.push_str(&mask_serial(token));
            }
            continue;
        }
        let ch = input[i..].chars().next().unwrap();
        out.push(ch);
        i += ch.len_utf8();
    }
    out
}

fn parse_octet(s: &str) -> Option<(u8, usize)> {
    let bytes = s.as_bytes();
    let mut len = 0;
    while len < bytes.len() && len < 3 && bytes[len].is_ascii_digit() {
        len += 1;
    }
    if len == 0 {
        return None;
    }
    if len > 1 && bytes[0] == b'0' {
        return None;
    }
    let val: u16 = s[..len].parse().ok()?;
    if val > 255 {
        return None;
    }
    Some((val as u8, len))
}

fn mask_ipv4_addresses(input: &str) -> String {
    let bytes = input.as_bytes();
    let mut out = String::with_capacity(input.len());
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i].is_ascii_digit() {
            let prev_ok = i == 0 || (!bytes[i - 1].is_ascii_alphanumeric() && bytes[i - 1] != b'.');
            if prev_ok {
                if let Some((_o1, l1)) = parse_octet(&input[i..]) {
                    let p1 = i + l1;
                    if p1 < bytes.len() && bytes[p1] == b'.' {
                        if let Some((_o2, l2)) = parse_octet(&input[p1 + 1..]) {
                            let p2 = p1 + 1 + l2;
                            if p2 < bytes.len() && bytes[p2] == b'.' {
                                if let Some((_o3, l3)) = parse_octet(&input[p2 + 1..]) {
                                    let p3 = p2 + 1 + l3;
                                    if p3 < bytes.len() && bytes[p3] == b'.' {
                                        if let Some((o4, l4)) = parse_octet(&input[p3 + 1..]) {
                                            let end = p3 + 1 + l4;
                                            let next_ok = end == bytes.len()
                                                || (!bytes[end].is_ascii_alphanumeric() && bytes[end] != b'.');
                                            if next_ok {
                                                out.push_str(&format!("x.x.x.{o4}"));
                                                i = end;
                                                continue;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        let ch = input[i..].chars().next().unwrap();
        out.push(ch);
        i += ch.len_utf8();
    }
    out
}

pub fn sanitize_diagnostic_text(text: &str, known_serials: &[String], user_profile: Option<&str>) -> String {
    let mut result = text.to_string();
    for serial in known_serials {
        if serial.len() >= 4 {
            let masked = mask_serial(serial);
            result = result.replace(serial, &masked);
        }
    }
    result = mask_json_serial_fields(&result);
    result = mask_cli_serial_flags(&result);
    result = mask_ipv4_addresses(&result);
    if let Some(profile) = user_profile {
        let trimmed = profile.trim_end_matches(['\\', '/']);
        if !trimmed.is_empty() {
            let escaped_bs = trimmed.replace('\\', "\\\\");
            let forward = trimmed.replace('\\', "/");
            result = replace_case_insensitive(&result, &escaped_bs, "<USERPROFILE>");
            result = replace_case_insensitive(&result, trimmed, "<USERPROFILE>");
            result = replace_case_insensitive(&result, &forward, "<USERPROFILE>");
        }
    }
    result
}

fn crc32(data: &[u8]) -> u32 {
    let mut crc: u32 = 0xFFFF_FFFF;
    for &b in data {
        crc ^= b as u32;
        for _ in 0..8 {
            if crc & 1 != 0 {
                crc = (crc >> 1) ^ 0xEDB8_8320;
            } else {
                crc >>= 1;
            }
        }
    }
    !crc
}

pub fn write_stored_zip(entries: &[(&str, &[u8])]) -> Vec<u8> {
    let mut buf = Vec::new();
    let mut central = Vec::new();
    for &(name, data) in entries {
        let name_bytes = name.as_bytes();
        let crc = crc32(data);
        let size = data.len() as u32;
        let offset = buf.len() as u32;

        // Local file header
        buf.extend_from_slice(&0x0403_4b50u32.to_le_bytes());
        buf.extend_from_slice(&20u16.to_le_bytes()); // version needed
        buf.extend_from_slice(&0x0800u16.to_le_bytes()); // UTF-8 flag
        buf.extend_from_slice(&0u16.to_le_bytes()); // method: stored
        buf.extend_from_slice(&0u16.to_le_bytes()); // mod time
        buf.extend_from_slice(&0u16.to_le_bytes()); // mod date
        buf.extend_from_slice(&crc.to_le_bytes());
        buf.extend_from_slice(&size.to_le_bytes());
        buf.extend_from_slice(&size.to_le_bytes());
        buf.extend_from_slice(&(name_bytes.len() as u16).to_le_bytes());
        buf.extend_from_slice(&0u16.to_le_bytes()); // extra len
        buf.extend_from_slice(name_bytes);
        buf.extend_from_slice(data);

        // Central directory header
        central.extend_from_slice(&0x0201_4b50u32.to_le_bytes());
        central.extend_from_slice(&20u16.to_le_bytes()); // version made by
        central.extend_from_slice(&20u16.to_le_bytes()); // version needed
        central.extend_from_slice(&0x0800u16.to_le_bytes()); // UTF-8 flag
        central.extend_from_slice(&0u16.to_le_bytes()); // method: stored
        central.extend_from_slice(&0u16.to_le_bytes()); // mod time
        central.extend_from_slice(&0u16.to_le_bytes()); // mod date
        central.extend_from_slice(&crc.to_le_bytes());
        central.extend_from_slice(&size.to_le_bytes());
        central.extend_from_slice(&size.to_le_bytes());
        central.extend_from_slice(&(name_bytes.len() as u16).to_le_bytes());
        central.extend_from_slice(&0u16.to_le_bytes()); // extra len
        central.extend_from_slice(&0u16.to_le_bytes()); // comment len
        central.extend_from_slice(&0u16.to_le_bytes()); // disk number
        central.extend_from_slice(&0u16.to_le_bytes()); // internal attrs
        central.extend_from_slice(&0u32.to_le_bytes()); // external attrs
        central.extend_from_slice(&offset.to_le_bytes());
        central.extend_from_slice(name_bytes);
    }
    let central_offset = buf.len() as u32;
    let central_size = central.len() as u32;
    let count = entries.len() as u16;
    buf.extend_from_slice(&central);

    // End of central directory
    buf.extend_from_slice(&0x0605_4b50u32.to_le_bytes());
    buf.extend_from_slice(&0u16.to_le_bytes());
    buf.extend_from_slice(&0u16.to_le_bytes());
    buf.extend_from_slice(&count.to_le_bytes());
    buf.extend_from_slice(&count.to_le_bytes());
    buf.extend_from_slice(&central_size.to_le_bytes());
    buf.extend_from_slice(&central_offset.to_le_bytes());
    buf.extend_from_slice(&0u16.to_le_bytes());
    buf
}

fn utc_datetime_parts() -> (i64, u32, u32, u32, u32, u32) {
    let secs = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs() as i64;
    let days = secs.div_euclid(86_400);
    let rem = secs.rem_euclid(86_400) as u32;
    let hour = rem / 3600;
    let minute = (rem % 3600) / 60;
    let second = rem % 60;
    // Howard Hinnant civil_from_days
    let z = days + 719_468;
    let era = if z >= 0 { z } else { z - 146_096 } / 146_097;
    let doe = (z - era * 146_097) as u64;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let y = yoe as i64 + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = (if mp < 10 { mp + 3 } else { mp - 9 }) as u32;
    let year = y + if m <= 2 { 1 } else { 0 };
    (year, m, d, hour, minute, second)
}

pub fn export_diagnostics_bundle(
    data_dir: &Path,
    reports_dir: &Path,
    snapshot: &Value,
    host_status: &Value,
    adb_status: &AdbStatus,
) -> Result<DiagnosticsBundleResult, String> {
    let (year, month, day, hour, minute, second) = utc_datetime_parts();
    let stamp = format!("{year:04}{month:02}{day:02}-{hour:02}{minute:02}{second:02}");
    let iso = format!("{year:04}-{month:02}-{day:02}T{hour:02}:{minute:02}:{second:02}Z");
    let known_serials = collect_known_serials(snapshot);
    let user_profile = std::env::var("USERPROFILE").ok().or_else(|| std::env::var("HOME").ok());
    let sanitize = |raw: &str| sanitize_diagnostic_text(raw, &known_serials, user_profile.as_deref());

    let summary_raw = serde_json::to_string_pretty(&json!({
        "app": "PerfCat",
        "version": env!("CARGO_PKG_VERSION"),
        "protocol_version": 1,
        "exported_at_utc": iso,
        "sanitization_notice": "设备序列号仅保留后4位，IP 地址已掩码为 x.x.x.<末段>，用户目录已替换为 <USERPROFILE>；为便于诊断，应用包名已保留。",
        "host_status": host_status,
        "adb_status": adb_status,
        "snapshot": {
            "core_instance_id": snapshot["core_instance_id"],
            "control_revision": snapshot["control_revision"],
            "event_sequence": snapshot["event_sequence"],
            "lifecycle": snapshot["lifecycle"],
            "persistence": snapshot["persistence"],
            "settlement": snapshot["settlement"],
            "integrity": snapshot["integrity"],
            "cleanup": snapshot["cleanup"],
            "device_state": snapshot["device_state"],
            "target": snapshot["target"],
            "save_directory": snapshot["save_directory"],
            "diagnostics": snapshot["diagnostics"],
            "capabilities": snapshot["capabilities"],
            "export_jobs": snapshot["export_jobs"],
            "maintenance_jobs": snapshot["maintenance_jobs"],
        }
    }))
    .map_err(|e| format!("序列化诊断摘要失败：{e}"))?;

    let mut owned_entries: Vec<(String, Vec<u8>)> = vec![(
        "summary.json".to_string(),
        sanitize(&summary_raw).into_bytes(),
    )];

    let diag_dir = data_dir.join("diagnostics");
    for name in [
        "host.jsonl",
        "host.previous.jsonl",
        "core.stderr.log",
        "core.stderr.previous.log",
    ] {
        let path = diag_dir.join(name);
        if path.is_file() {
            if let Ok(bytes) = fs::read(&path) {
                let capped = if bytes.len() > 4 * 1024 * 1024 {
                    &bytes[bytes.len() - 4 * 1024 * 1024..]
                } else {
                    &bytes[..]
                };
                let text = String::from_utf8_lossy(capped);
                owned_entries.push((format!("diagnostics/{name}"), sanitize(&text).into_bytes()));
            }
        }
    }

    let entry_refs: Vec<(&str, &[u8])> = owned_entries
        .iter()
        .map(|(k, v)| (k.as_str(), v.as_slice()))
        .collect();
    let zip_bytes = write_stored_zip(&entry_refs);

    fs::create_dir_all(reports_dir).map_err(|e| format!("无法创建诊断输出目录：{e}"))?;
    let filename = format!("diagnostics-{stamp}.zip");
    let mut final_path = reports_dir.join(&filename);
    if final_path.exists() {
        final_path = reports_dir.join(format!("diagnostics-{stamp}-{}.zip", std::process::id()));
    }
    let temp_path: PathBuf = reports_dir.join(format!(".{filename}.{}.tmp", std::process::id()));
    fs::write(&temp_path, &zip_bytes).map_err(|e| format!("写入诊断包失败：{e}"))?;
    fs::rename(&temp_path, &final_path).map_err(|e| {
        let _ = fs::remove_file(&temp_path);
        format!("保存诊断包失败：{e}")
    })?;

    Ok(DiagnosticsBundleResult {
        zip_path: final_path.to_string_lossy().to_string(),
        directory: reports_dir.to_string_lossy().to_string(),
        files: owned_entries.into_iter().map(|(k, _)| k).collect(),
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn sanitizes_serials_ips_and_user_profile_while_keeping_package_name() {
        let raw = r#"{"serial":"FIXTURE9999ABCD","package":"com.demo.game","endpoint":"192.168.1.42:5555","path":"C:\\Users\\Alice\\AppData\\Local\\com.perfcat.desktop\\records","cmd":"adb -s FIXTURE9999ABCD shell","home":"C:/Users/Alice/docs","raw_path":"C:\Users\Alice\test"}"#;
        let known = vec!["FIXTURE9999ABCD".to_string()];
        let out = sanitize_diagnostic_text(raw, &known, Some(r"C:\Users\Alice"));
        assert!(!out.contains("FIXTURE9999ABCD"), "raw serial leaked: {out}");
        assert!(out.contains("****ABCD"), "expected last 4 chars of serial: {out}");
        assert!(!out.contains("192.168.1.42"), "raw IP leaked: {out}");
        assert!(out.contains("x.x.x.42"), "expected masked IP: {out}");
        assert!(!out.to_lowercase().contains("alice"), "raw USERPROFILE leaked: {out}");
        assert!(out.contains("<USERPROFILE>"), "expected USERPROFILE placeholder: {out}");
        assert!(out.contains("com.demo.game"), "package name must be preserved: {out}");
    }

    #[test]
    fn masks_unlisted_serial_fields_in_logs() {
        let raw = r#"{"serial":"R58M1234ABCD"} serial=ZX1G223344 adb -s 10.0.2.15:5555 logcat"#;
        let out = sanitize_diagnostic_text(raw, &[], None);
        assert!(!out.contains("R58M1234ABCD"));
        assert!(out.contains("****ABCD"));
        assert!(!out.contains("ZX1G223344"));
        assert!(out.contains("****3344"));
        assert!(!out.contains("10.0.2.15"));
    }

    #[test]
    fn exports_sanitized_zip_bundle_with_logs_and_summary() {
        let base = std::env::temp_dir().join(format!("perfcat-diag-test-{}", std::process::id()));
        let _ = fs::remove_dir_all(&base);
        let data_dir = base.join("data");
        let diag_dir = data_dir.join("diagnostics");
        let reports_dir = base.join("reports");
        fs::create_dir_all(&diag_dir).unwrap();
        fs::write(
            diag_dir.join("host.jsonl"),
            "{\"event\":\"host_started\",\"serial\":\"FIXTURE9999ABCD\",\"ip\":\"192.168.50.99\",\"package\":\"com.demo.game\"}\n",
        )
        .unwrap();
        fs::write(
            diag_dir.join("core.stderr.log"),
            "adb -s FIXTURE9999ABCD connected 10.20.30.40 com.demo.game\n",
        )
        .unwrap();

        let snapshot = json!({
            "core_instance_id": "inst-1",
            "control_revision": "2",
            "event_sequence": "5",
            "lifecycle": "idle",
            "persistence": "none",
            "settlement": "none",
            "integrity": "unknown",
            "cleanup": "not_required",
            "device_state": "connected",
            "target": {"serial": "FIXTURE9999ABCD", "package": "com.demo.game", "model": "Pixel 7a"},
            "save_directory": data_dir.to_string_lossy(),
            "diagnostics": [],
            "capabilities": [],
            "export_jobs": [],
            "maintenance_jobs": []
        });
        let adb = AdbStatus {
            path: Some("platform-tools/adb.exe".into()),
            version: Some("Android Debug Bridge version 1.0.41".into()),
            ok: true,
            error: None,
        };
        let result = export_diagnostics_bundle(
            &data_dir,
            &reports_dir,
            &snapshot,
            &json!({"phase": "ready"}),
            &adb,
        )
        .unwrap();
        assert!(Path::new(&result.zip_path).is_file());
        assert!(result.files.contains(&"summary.json".to_string()));
        assert!(result.files.contains(&"diagnostics/host.jsonl".to_string()));
        assert!(result.files.contains(&"diagnostics/core.stderr.log".to_string()));

        let raw_zip = fs::read(&result.zip_path).unwrap();
        assert_eq!(&raw_zip[0..4], b"PK\x03\x04");
        let zip_str = String::from_utf8_lossy(&raw_zip);
        assert!(!zip_str.contains("FIXTURE9999ABCD"));
        assert!(!zip_str.contains("192.168.50.99"));
        assert!(!zip_str.contains("10.20.30.40"));
        assert!(zip_str.contains("****ABCD"));
        assert!(zip_str.contains("x.x.x.99"));
        assert!(zip_str.contains("x.x.x.40"));
        assert!(zip_str.contains("com.demo.game"));

        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn check_adb_status_handles_missing_binary() {
        let missing = check_adb_status(None);
        assert!(!missing.ok);
        assert!(missing.error.is_some());
        let nonexistent = check_adb_status(Some(Path::new("__perfcat_nonexistent_adb__.exe")));
        assert!(!nonexistent.ok);
        assert!(nonexistent.error.is_some());
    }
}
