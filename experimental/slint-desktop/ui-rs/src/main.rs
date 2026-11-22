slint::include_modules!();

// Event numbers vary between the two known rear-panel controllers and boots.
// Never fall back to the front fts_ts panel; an explicit override remains available.
fn rear_touch_device() -> Option<String> {
    if let Ok(path) = std::env::var("STORYCAM_TOUCH_DEV") {
        if !path.is_empty() { return Some(path); }
    }
    let devices = std::fs::read_to_string("/proc/bus/input/devices").ok()?;
    for block in devices.split("\n\n") {
        if !block.lines().any(|line| line == "N: Name=\"fts_ts_3269\"" || line == "N: Name=\"cyttsp5_mt\"") { continue; }
        for handlers in block.lines().filter_map(|line| line.strip_prefix("H: Handlers=")) {
            if let Some(event) = handlers.split_whitespace().find(|part| part.strip_prefix("event").map_or(false, |n| !n.is_empty() && n.bytes().all(|b| b.is_ascii_digit()))) {
                return Some(format!("/dev/input/{}", event));
            }
        }
    }
    None
}

use std::cell::RefCell;
use std::collections::BTreeMap;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::rc::Rc;
use std::sync::atomic::{AtomicBool, AtomicI32, Ordering};
use std::time::{Duration, Instant};

use slint::{ModelRc, SharedString, Timer, TimerMode, VecModel};

const SC: &str = "/mnt/media_rw/emulated/StoryCam";
const CFG: &str = "/mnt/media_rw/emulated/StoryCam/desktop-settings.cfg";
// Slint-only settings live in their own file: the LVGL UI rewrites
// desktop-settings.cfg and drops keys it doesn't know.
const SCUI_CFG: &str = "/mnt/media_rw/emulated/StoryCam/storycam-ui.cfg";
const SECONDARY_CFG: &str = "/mnt/media_rw/emulated/StoryCam/secondary-display.cfg";
const RDP_CFG: &str = "/mnt/media_rw/emulated/StoryCam/rdp.cfg";
const DCIM: &str = "/mnt/media_rw/emulated/DCIM";
const SD: &str = "/mnt/media_rw/emulated";
const KERNEL_CFG: &str = "/mnt/media_rw/emulated/StoryCam/ui-kernel.cfg";
const BACKLIGHT: &str = "/sys/class/backlight/panel0-backlight/brightness";

const VW: u32 = 712;
const VH: u32 = 400;
const FRAME_BYTES: usize = (VW as usize) * (VH as usize) * 4;

static GST_PID: AtomicI32 = AtomicI32::new(0);
static TOUCH_MONITOR: AtomicBool = AtomicBool::new(false);

// ── config ──────────────────────────────────────────────────────────────────
fn read_kv(path: &str) -> BTreeMap<String, String> {
    let mut m = BTreeMap::new();
    if let Ok(s) = std::fs::read_to_string(path) {
        for line in s.lines() {
            if let Some((k, v)) = line.split_once('=') {
                m.insert(k.trim().to_string(), v.trim().to_string());
            }
        }
    }
    m
}
fn write_kv(path: &str, m: &BTreeMap<String, String>) {
    let mut s = String::new();
    for (k, v) in m {
        s.push_str(k);
        s.push('=');
        s.push_str(v);
        s.push('\n');
    }
    let _ = std::fs::write(path, s);
}
fn cfg_set(key: &str, value: &str) {
    let mut m = read_kv(CFG);
    m.insert(key.to_string(), value.to_string());
    write_kv(CFG, &m);
}
fn cfg_get(key: &str, def: &str) -> String {
    read_kv(CFG).get(key).cloned().unwrap_or_else(|| def.to_string())
}
fn scui_set(key: &str, value: &str) {
    let mut m = read_kv(SCUI_CFG);
    m.insert(key.to_string(), value.to_string());
    write_kv(SCUI_CFG, &m);
}
fn scui_get(key: &str, def: &str) -> String {
    read_kv(SCUI_CFG).get(key).cloned().unwrap_or_else(|| def.to_string())
}

fn secondary_config() -> (bool, i32) {
    let config = read_kv(SECONDARY_CFG);
    let enabled = config.get("enabled").map(|v| v == "1").unwrap_or(false);
    let timeout = config.get("timeout").and_then(|v| v.parse::<i32>().ok()).filter(|v| (0..=3600).contains(v)).unwrap_or(30);
    (enabled, timeout)
}
fn secondary_save(enabled: bool, timeout: i32) -> std::io::Result<()> {
    // Preserve the brightness written by the small screen's quick panel
    // (default 38 mirrors the C SECONDARY_BRIGHTNESS_DEFAULT).
    let config = read_kv(SECONDARY_CFG);
    let brightness = config.get("brightness").and_then(|v| v.parse::<i32>().ok()).filter(|v| (2..=100).contains(v)).unwrap_or(38);
    let temp = format!("{}.tmp.{}", SECONDARY_CFG, std::process::id());
    std::fs::write(&temp, format!("enabled={}\ntimeout={}\nbrightness={}\n", i32::from(enabled), timeout, brightness))?;
    std::fs::rename(&temp, SECONDARY_CFG)
}
fn secondary_refresh(ui: &AppWindow) {
    let (enabled, timeout) = secondary_config();
    ui.set_secondary_enabled(enabled); ui.set_secondary_timeout(timeout);
}

// ── shell ───────────────────────────────────────────────────────────────────
fn run_out(prog: &str, args: &[&str]) -> String {
    match Command::new(prog).args(args).output() {
        Ok(o) => String::from_utf8_lossy(&o.stdout).to_string(),
        Err(_) => String::new(),
    }
}
fn run_sh(script: &str, args: &[&str]) -> String {
    let mut a: Vec<&str> = vec![script];
    a.extend_from_slice(args);
    run_out("sh", &a)
}
fn spawn_detached(script: &str, args: &[&str]) {
    let mut cmd = Command::new("sh");
    cmd.arg(script).args(args);
    cmd.stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null());
    let _ = cmd.spawn();
}
fn spawn_setsid(script: &str, args: &[&str]) {
    let mut cmd = Command::new("setsid");
    cmd.arg("sh").arg(script).args(args);
    cmd.stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null());
    let _ = cmd.spawn();
}
fn set_backlight(v: f32) {
    let val = (v.clamp(0.0, 1.0) * 255.0).round() as i32;
    let _ = std::fs::write(BACKLIGHT, val.to_string());
    cfg_set("brightness", &val.to_string());
}

// ── files ───────────────────────────────────────────────────────────────────
fn ext_of(name: &str) -> String {
    Path::new(name).extension().and_then(|e| e.to_str()).unwrap_or("").to_lowercase()
}
fn classify(name: &str, is_dir: bool) -> &'static str {
    if is_dir { return "dir"; }
    match ext_of(name).as_str() {
        "txt"|"md"|"log"|"json"|"csv"|"tsv"|"ini"|"cfg"|"conf"|"sh"|"py"|"lua"|"c"|"h"|"rs"|"js"|"css"|"html"|"xml"|"yaml"|"yml"|"toml"|"lrc"|"srt"|"nfo"|"go"|"zig" => "text",
        "jpg"|"jpeg"|"png"|"bmp"|"gif"|"webp"|"tif"|"tiff"|"heic" => "image",
        "mp4"|"mov"|"mkv"|"avi"|"webm"|"m4v"|"ts"|"3gp"|"m2ts"|"flv"|"wmv" => "video",
        "mp3"|"wav"|"flac"|"aac"|"m4a"|"ogg"|"opus"|"wma" => "audio",
        _ => "other",
    }
}
fn human_size(n: u64) -> String {
    if n < 1024 { format!("{} B", n) }
    else if n < 1048576 { format!("{:.1} KB", n as f64 / 1024.0) }
    else if n < 1073741824 { format!("{:.1} MB", n as f64 / 1048576.0) }
    else { format!("{:.2} GB", n as f64 / 1073741824.0) }
}
fn default_media_dir() -> String {
    for candidate in ["/mnt/media_rw/sd/DCIM", "/mnt/media_rw/emulated/DCIM", "/mnt/media_rw/emulated", "/mnt/media_rw"] {
        if Path::new(candidate).is_dir() { return candidate.to_string(); }
    }
    "/mnt/media_rw/emulated".to_string()
}

fn list_dir(ui: &AppWindow, dir: &str) {
    let mut items: Vec<(bool, String, u64, &'static str)> = Vec::new();
    if let Ok(rd) = std::fs::read_dir(Path::new(dir)) {
        for e in rd.flatten() {
            let name = e.file_name().to_string_lossy().to_string();
            if name.starts_with('.') { continue; }
            let md = match e.metadata() { Ok(m) => m, Err(_) => continue };
            let d = md.is_dir();
            items.push((d, name.clone(), md.len(), classify(&name, d)));
        }
    }
    items.sort_by(|a, b| b.0.cmp(&a.0).then_with(|| a.1.to_lowercase().cmp(&b.1.to_lowercase())));
    let model: Vec<FileItem> = items.into_iter().map(|(d, name, sz, kind)| FileItem {
        name: SharedString::from(name),
        sub: SharedString::from(if d { "文件夹".to_string() } else { human_size(sz) }),
        kind: SharedString::from(kind),
        is_dir: d,
    }).collect();
    ui.set_files(ModelRc::new(VecModel::from(model)));
    ui.set_file_path(SharedString::from(dir.to_string()));
}
fn read_text(path: &Path) -> String {
    match std::fs::read(path) {
        Ok(bytes) => {
            let trunc = bytes.len() > 512 * 1024;
            let slice = if trunc { &bytes[..512 * 1024] } else { &bytes[..] };
            let mut s = String::from_utf8_lossy(slice).to_string();
            if trunc { s.push_str("\n\n…(文件过大，已截断)"); }
            s
        }
        Err(e) => format!("无法读取：{}", e),
    }
}
fn empty_image() -> slint::Image {
    let mut pb = slint::SharedPixelBuffer::<slint::Rgba8Pixel>::new(1, 1);
    pb.make_mut_slice()[0] = slint::Rgba8Pixel { r: 0, g: 0, b: 0, a: 255 };
    slint::Image::from_rgba8(pb)
}

// ── media ───────────────────────────────────────────────────────────────────
#[derive(Default)]
struct PlayerCtl {
    offset: f64,
    dur: f64,
    start: Option<Instant>,
    paused: bool,
    paused_accum: f64,
    paused_at: Option<Instant>,
}
fn parse_duration(text: &str) -> f64 {
    for line in text.lines() {
        if let Some(rest) = line.trim().strip_prefix("Duration:") {
            let t = rest.trim();
            let main = t.split('.').next().unwrap_or("");
            let p: Vec<&str> = main.split(':').collect();
            if p.len() == 3 {
                return p[0].parse::<f64>().unwrap_or(0.0) * 3600.0
                    + p[1].parse::<f64>().unwrap_or(0.0) * 60.0
                    + p[2].parse::<f64>().unwrap_or(0.0);
            }
        }
    }
    0.0
}
fn fmt_time(secs: f64) -> String {
    let s = secs.max(0.0) as u64;
    let (h, m, sec) = (s / 3600, (s % 3600) / 60, s % 60);
    if h > 0 { format!("{}:{:02}:{:02}", h, m, sec) } else { format!("{}:{:02}", m, sec) }
}
fn kill_player() {
    let pid = GST_PID.load(Ordering::SeqCst);
    if pid > 0 { let _ = Command::new("kill").arg("-9").arg(pid.to_string()).status(); }
    GST_PID.store(0, Ordering::SeqCst);
}
fn start_player(ui: &AppWindow, ctl: &Rc<RefCell<PlayerCtl>>, path: &str, offset: f64) {
    kill_player();
    let dur = parse_duration(&run_out("gst-discoverer-1.0", &[path]));
    {
        let mut c = ctl.borrow_mut();
        c.dur = dur; c.offset = offset; c.start = Some(Instant::now());
        c.paused = false; c.paused_accum = 0.0; c.paused_at = None;
    }
    ui.set_video_dur_label(SharedString::from(fmt_time(dur)));
    ui.set_video_playing(true);

    let mut uri = format!("file://{}", path);
    if offset > 0.5 { uri.push_str(&format!("#t={}", offset as u64)); }
    let child = Command::new(format!("{}/storycam-player.sh", SC))
        .arg("--file").arg(path)
        .arg("--width").arg(VW.to_string())
        .arg("--height").arg(VH.to_string())
        .arg("--format").arg("RGBA")
        .arg("--start").arg(format!("{:.3}", offset))
        .stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::null())
        .spawn();
    match child {
        Ok(mut c) => {
            GST_PID.store(c.id() as i32, Ordering::SeqCst);
            let stdout = c.stdout.take();
            let weak = ui.as_weak();
            std::thread::spawn(move || {
                if let Some(mut out) = stdout {
                    let mut buf = vec![0u8; FRAME_BYTES];
                    loop {
                        if out.read_exact(&mut buf).is_err() { break; }
                        let data = std::mem::replace(&mut buf, vec![0u8; FRAME_BYTES]);
                        let w2 = weak.clone();
                        if slint::invoke_from_event_loop(move || {
                            if let Some(ui) = w2.upgrade() {
                                let mut pb = slint::SharedPixelBuffer::<slint::Rgba8Pixel>::new(VW, VH);
                                {
                                    let dst = pb.make_mut_slice();
                                    let src = unsafe {
                                        std::slice::from_raw_parts(data.as_ptr() as *const slint::Rgba8Pixel, (VW * VH) as usize)
                                    };
                                    dst.copy_from_slice(src);
                                }
                                ui.set_video_frame(slint::Image::from_rgba8(pb));
                            }
                        }).is_err() { break; }
                    }
                }
                let _ = c.wait();
            });
        }
        Err(_) => { ui.set_video_playing(false); }
    }
}
fn player_position(c: &PlayerCtl) -> f64 {
    match c.start {
        None => c.offset,
        Some(st) => {
            let now = match (c.paused, c.paused_at) { (true, Some(p)) => p, _ => Instant::now() };
            c.offset + (now.duration_since(st).as_secs_f64() - c.paused_accum).max(0.0)
        }
    }
}

// ── wifi ────────────────────────────────────────────────────────────────────
fn refresh_wifi_status(ui: &AppWindow) {
    let out = run_sh(&format!("{}/wifi-status.sh", SC), &[]);
    let t = out.trim();
    let up = std::fs::read_to_string("/sys/class/net/wlan0/operstate").map(|s| s.trim() == "up").unwrap_or(false);
    ui.set_wifi_on(up);
    if t.starts_with("UP ") {
        let p: Vec<&str> = t.splitn(4, ' ').collect();
        ui.set_wifi_status(SharedString::from(format!("已连接 {} · {}", p.get(1).unwrap_or(&""), p.get(2).unwrap_or(&""))));
    } else {
        ui.set_wifi_status(SharedString::from("未连接"));
    }
}

fn load_wifi_saved(ui: &AppWindow) {
    let out = run_sh(&format!("{}/wifi-saved.sh", SC), &["list"]);
    let mut v: Vec<WifiItem> = Vec::new();
    for line in out.lines() {
        let s = line.trim();
        if !s.is_empty() {
            v.push(WifiItem { ssid: SharedString::from(s.to_string()), signal: SharedString::from(""), sec: SharedString::from("") });
        }
    }
    ui.set_wifi_saved(ModelRc::new(VecModel::from(v)));
}
fn wifi_scan(ui: &AppWindow) {
    ui.set_wifi_scanning(true);
    ui.set_wifi_msg(SharedString::from("正在扫描…"));
    let weak = ui.as_weak();
    std::thread::spawn(move || {
        let _ = run_sh(&format!("{}/wifi-scan.sh", SC), &[]);
        let out = std::fs::read_to_string("/tmp/wifi-scan.out").unwrap_or_default();
        let mut items: Vec<WifiItem> = Vec::new();
        for line in out.lines() {
            if line == "SCANNING" || line.starts_with("FAIL") || line == "DOWN" || line.starts_with("OK ") { continue; }
            let p: Vec<&str> = line.split('|').collect();
            if p.len() >= 3 {
                items.push(WifiItem {
                    ssid: SharedString::from(p[0].to_string()),
                    signal: SharedString::from(p[1].to_string()),
                    sec: SharedString::from(p[2].to_string()),
                });
            }
        }
        let _ = slint::invoke_from_event_loop(move || {
            if let Some(ui) = weak.upgrade() {
                ui.set_wifi_scanning(false);
                ui.set_wifi_msg(SharedString::from(format!("扫描完成：{} 个网络", items.len())));
                ui.set_wifi_list(ModelRc::new(VecModel::from(items)));
            }
        });
    });
}
fn wifi_connect(ui: &AppWindow, ssid: String, psk: String) {
    // for saved networks the UI passes an empty psk: look it up first
    let psk = if psk.is_empty() {
        run_sh(&format!("{}/wifi-saved.sh", SC), &["psk", &ssid]).trim().to_string()
    } else { psk };
    let weak = ui.as_weak();
    std::thread::spawn(move || {
        let _ = std::fs::remove_file("/tmp/wifi-conn.out");
        let _ = run_sh(&format!("{}/wifi-connect.sh", SC), &[&ssid, &psk]);
        let out = std::fs::read_to_string("/tmp/wifi-conn.out").unwrap_or_default();
        let msg = out.lines().last().unwrap_or("").to_string();
        let _ = slint::invoke_from_event_loop(move || {
            if let Some(ui) = weak.upgrade() {
                ui.set_wifi_msg(SharedString::from(msg));
                ui.set_wifi_psk(SharedString::from(""));
                ui.set_wifi_target_ssid(SharedString::from(""));
                ui.set_kb_visible(false);
                ui.set_screen(6);
                refresh_wifi_status(&ui);
                load_wifi_saved(&ui);
            }
        });
    });
}

// ── sysinfo / tasks ─────────────────────────────────────────────────────────
fn load_sysinfo(ui: &AppWindow) {
    let out = run_sh(&format!("{}/sysinfo.sh", SC), &[]);
    let mut rows: Vec<InfoRow> = Vec::new();
    for line in out.lines() {
        if line == "#end" { break; }
        if let Some(sec) = line.strip_prefix('#') {
            rows.push(InfoRow { section: SharedString::from(sec.to_string()), key: SharedString::from(""), value: SharedString::from("") });
        } else if let Some((k, v)) = line.split_once('|') {
            rows.push(InfoRow { section: SharedString::from(""), key: SharedString::from(k.to_string()), value: SharedString::from(v.to_string()) });
        }
    }
    ui.set_sysinfo(ModelRc::new(VecModel::from(rows)));
}
fn load_tasks(ui: &AppWindow) {
    let out = run_sh(&format!("{}/tasks.sh", SC), &[]);
    let mut rows: Vec<TaskItem> = Vec::new();
    let mut info = String::new();
    for line in out.lines() {
        if line == "#end" { break; }
        if let Some(rest) = line.strip_prefix("#info|") { info = rest.to_string(); continue; }
        let p: Vec<&str> = line.split('|').collect();
        if p.len() >= 5 {
            let rss: u64 = p[3].parse().unwrap_or(0);
            rows.push(TaskItem {
                pid: SharedString::from(p[0].to_string()),
                name: SharedString::from(p[1].to_string()),
                cpu: SharedString::from(p[2].to_string()),
                mem: SharedString::from(human_size(rss * 1024)),
                killable: p[4] == "1",
            });
        }
    }
    ui.set_tasks_info(SharedString::from(info));
    ui.set_tasks(ModelRc::new(VecModel::from(rows)));
}
fn load_battery(ui: &AppWindow) {
    let cap = std::fs::read_to_string("/sys/class/power_supply/battery/capacity").unwrap_or_default();
    let st = std::fs::read_to_string("/sys/class/power_supply/battery/status").unwrap_or_default();
    if !cap.trim().is_empty() {
        let icon = if st.trim() == "Charging" || st.trim() == "Full" { "⚡" } else { "🔋" };
        ui.set_battery(SharedString::from(format!("{} {}%", icon, cap.trim())));
    }
}
fn set_clock(ui: &AppWindow) {
    ui.set_clock(SharedString::from(run_out("date", &["+%H:%M"]).trim().to_string()));
    ui.set_date(SharedString::from(run_out("date", &["+%Y-%m-%d"]).trim().to_string()));
}

// ── CPU tuning ──────────────────────────────────────────────────────────────
fn cpu_online(n: i32) -> bool {
    std::fs::read_to_string(format!("/sys/devices/system/cpu/cpu{}/online", n))
        .map(|s| s.trim() == "1")
        .unwrap_or(true)
}

fn cpu_online_count() -> i32 {
    (0..8).filter(|n| cpu_online(*n)).count() as i32
}

fn load_cpu(ui: &AppWindow) {
    let mut cores: Vec<CoreItem> = Vec::new();
    for n in 0..8 {
        cores.push(CoreItem {
            name: SharedString::from(format!("核心 {}", n)),
            on: cpu_online(n),
        });
    }
    ui.set_cpu_cores(ModelRc::new(VecModel::from(cores)));
    let mut govs: Vec<ModelItem> = Vec::new();
    let mut cur = String::new();
    if let Ok(s) = std::fs::read_to_string("/sys/devices/system/cpu/cpufreq/policy0/scaling_available_governors") {
        for g in s.split_whitespace() {
            govs.push(ModelItem { name: SharedString::from(g.to_string()) });
        }
    }
    if let Ok(s) = std::fs::read_to_string("/sys/devices/system/cpu/cpufreq/policy0/scaling_governor") {
        cur = s.trim().to_string();
    }
    ui.set_cpu_govs(ModelRc::new(VecModel::from(govs)));
    ui.set_cpu_gov_current(SharedString::from(cur));
}

fn cpu_set_gov(g: &str) {
    if let Ok(rd) = std::fs::read_dir("/sys/devices/system/cpu/cpufreq") {
        for e in rd.flatten() {
            let name = e.file_name().to_string_lossy().to_string();
            if name.starts_with("policy") {
                let _ = std::fs::write(format!("/sys/devices/system/cpu/cpufreq/{}/scaling_governor", name), g);
            }
        }
    }
}

fn cpu_toggle_core(n: i32, on: bool) {
    if !on && cpu_online_count() <= 1 {
        return; // keep at least one core alive
    }
    let _ = std::fs::write(format!("/sys/devices/system/cpu/cpu{}/online", n), if on { "1" } else { "0" });
}

fn run_capture(cmd: &str) -> String {
    match Command::new("timeout").args(["10", "sh", "-c", cmd]).output() {
        Ok(o) => {
            let mut s = String::from_utf8_lossy(&o.stdout).to_string();
            let e = String::from_utf8_lossy(&o.stderr).to_string();
            if !e.trim().is_empty() { s.push_str(&e); }
            s
        }
        Err(e) => format!("执行失败：{}", e),
    }
}

fn panel_refresh_hz() -> String {
    if let Ok(s) = std::fs::read_to_string("/sys/class/drm/card0-DSI-1/modes") {
        if let Some(first) = s.lines().next() {
            let parts: Vec<&str> = first.split('x').collect();
            if let Some(last) = parts.last() {
                let hz: String = last.chars().take_while(|c| c.is_ascii_digit()).collect();
                if !hz.is_empty() { return format!("{} Hz", hz); }
            }
        }
    }
    "60 Hz".to_string()
}

// ── bluetooth ───────────────────────────────────────────────────────────────
fn load_bt_remembered(ui: &AppWindow) {
    let out = run_sh(&format!("{}/bt.sh", SC), &["remembered"]);
    let mut v: Vec<BtItem> = Vec::new();
    for line in out.lines() {
        let line = line.trim();
        if line.is_empty() || line.starts_with('（') { continue; }
        let mut it = line.rsplitn(2, ' ');
        let addr = it.next().unwrap_or("").trim().to_string();
        let name = it.next().unwrap_or("").trim().to_string();
        if addr.len() == 17 && addr.matches(':').count() == 5 {
            v.push(BtItem { name: SharedString::from(name), addr: SharedString::from(addr) });
        }
    }
    ui.set_bt_remembered(ModelRc::new(VecModel::from(v)));
}

fn bt_scan_impl(ui: &AppWindow) {
    ui.set_bt_scanning(true);
    ui.set_bt_msg(SharedString::from("正在扫描…"));
    let weak = ui.as_weak();
    std::thread::spawn(move || {
        let _ = run_sh(&format!("{}/bt-ui.sh", SC), &["scan"]);
        let out = std::fs::read_to_string("/tmp/storycam-bt/scan.txt").unwrap_or_default();
        let mut v: Vec<BtItem> = Vec::new();
        for line in out.lines() {
            let Some((name, addr)) = line.trim().split_once('|') else { continue };
            let addr = addr.trim().to_uppercase();
            if addr.len() != 17 || addr.matches(':').count() != 5 { continue; }
            v.push(BtItem { name: SharedString::from(if name.trim().is_empty() { "未命名设备" } else { name.trim() }), addr: SharedString::from(addr) });
        }
        let _ = slint::invoke_from_event_loop(move || {
            if let Some(ui) = weak.upgrade() {
                ui.set_bt_scanning(false);
                ui.set_bt_msg(SharedString::from(format!("扫描完成：{} 台设备", v.len())));
                ui.set_bt_list(ModelRc::new(VecModel::from(v)));
            }
        });
    });
}

fn debian_status(ui: &AppWindow) {
    let s = if Path::new(&format!("{}/debian-enabled", SC)).exists() {
        run_sh(&format!("{}/debian-control.sh", SC), &["status"])
    } else { "未安装：请在电脑运行 scripts/install-debian.py".to_string() };
    let get = |key: &str| s.lines().find_map(|line| line.strip_prefix(&format!("{key}="))).unwrap_or("").to_string();
    let mask = get("mask").parse::<u32>().unwrap_or(255);
    ui.set_debian_core_on(ModelRc::new(VecModel::from((0..8).map(|n| mask & (1 << n) != 0).collect::<Vec<bool>>())));
    ui.set_debian_gov(SharedString::from(get("governor")));
    ui.set_debian_mhz(SharedString::from(get("mhz")));
    ui.set_debian_swap(SharedString::from(get("swap")));
    ui.set_debian_status(SharedString::from(s));
}

fn android_status(ui: &AppWindow) {
    let s = run_sh(&format!("{}/android-control.sh", SC), &["status"]);
    let get = |key: &str| s.lines().find_map(|line| line.strip_prefix(&format!("{key}="))).unwrap_or("").to_string();
    let size = get("size_mib");
    if !size.is_empty() {
        ui.set_android_size(SharedString::from(size));
    }
    ui.set_android_status(SharedString::from(s));
}

fn run_while_hidden(ui: &AppWindow, script: &str, args: &[&str]) {
    // The browser (seat-proxy) and OSK map their own surfaces AFTER the desktop
    // window, so they stack on top naturally — no need to hide/show the desktop
    // window (hiding and re-showing it trips the DJI weston's private xdg
    // protocol and freezes the screen when Chrome exits).
    let script = script.to_string();
    let args: Vec<String> = args.iter().map(|s| s.to_string()).collect();
    std::thread::spawn(move || {
        let mut cmd = Command::new("sh");
        cmd.arg(&script);
        for a in &args { cmd.arg(a); }
        let mut child = cmd.spawn();
        if let Ok(c) = child.as_mut() { let _ = c.wait(); }
    });
}

fn open_by_kind(ui: &AppWindow, ctl: &Rc<RefCell<PlayerCtl>>, media_path: &Rc<RefCell<String>>, full: &Path, kind: &str) {
    let name = full.file_name().unwrap_or_default().to_string_lossy().to_string();
    match kind {
        "text" => {
            ui.set_text_title(SharedString::from(name));
            ui.set_text_body(SharedString::from(read_text(full)));
            ui.set_screen(3);
        }
        "image" => {
            ui.set_image_title(SharedString::from(name));
            ui.set_image_scale(1.0);
            ui.set_image_src(slint::Image::load_from_path(full).unwrap_or_else(|_| empty_image()));
            ui.set_screen(4);
        }
        "video" | "audio" => {
            let p = full.to_string_lossy().to_string();
            *media_path.borrow_mut() = p.clone();
            ui.set_video_title(SharedString::from(name));
            ui.set_video_frame(empty_image());
            ui.set_video_pos(0.0);
            ui.set_video_pos_label(SharedString::from("0:00"));
            start_player(ui, ctl, &p, 0.0);
            ui.set_screen(5);
        }
        _ => {
            ui.set_open_name(SharedString::from(name));
            ui.set_screen(12);
        }
    }
}

fn seek_to(ui: &AppWindow, ctl: &Rc<RefCell<PlayerCtl>>, media_path: &Rc<RefCell<String>>, target: f64) {
    let path = media_path.borrow().clone();
    if path.is_empty() { return; }
    start_player(ui, ctl, &path, target.max(0.0));
}

fn external_display_refresh(ui: &AppWindow) {
    let values = read_kv("/run/storycam-display/external-display.txt");
    let phase = values.get("phase").map(String::as_str).unwrap_or("stopped");
    let session = values.get("session").cloned().unwrap_or_default();
    ui.set_display_status(SharedString::from(values.get("message").cloned()
        .unwrap_or_else(|| "外屏实验已暂停或服务未启动；复制尚未完成".into())));
    ui.set_display_session(SharedString::from(session.clone()));
    if phase == "prompt" && !session.is_empty() && ui.get_display_seen().as_str() != session {
        ui.set_display_seen(SharedString::from(session));
        ui.set_display_prompt(true);
        ui.set_kb_visible(false);
    } else if phase != "prompt" { ui.set_display_prompt(false); }
}

// ── main ────────────────────────────────────────────────────────────────────
extern "C" fn on_signal(sig: libc::c_int) {
    // leave kiosk mode when the desktop service stops us (SIGTERM/SIGINT)
    unsafe {
        libc::signal(sig, libc::SIG_DFL);
    }
    let _ = std::process::Command::new("setsid")
        .arg("sh")
        .arg(format!("{}/kiosk-exit.sh", SC))
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn();
    unsafe { libc::_exit(0); }
}

fn main() {
    unsafe {
        libc::signal(libc::SIGTERM, on_signal as libc::sighandler_t);
        libc::signal(libc::SIGINT, on_signal as libc::sighandler_t);
    }
    let ui = AppWindow::new().unwrap();
    let ctl = Rc::new(RefCell::new(PlayerCtl::default()));
    let media_path = Rc::new(RefCell::new(String::new()));

    let bright: f32 = cfg_get("brightness", "140").parse::<f32>().unwrap_or(140.0) / 255.0;
    let vol: f32 = cfg_get("volume", "50").parse::<f32>().unwrap_or(50.0) / 100.0;
    let autoscreen = cfg_get("autoscreen", "0") == "1";
    let dpi: i32 = scui_get("dpi", "1").parse().unwrap_or(1);
    let theme: i32 = scui_get("theme", "0").parse().unwrap_or(0);
    let kernel: i32 = if std::fs::read_to_string(KERNEL_CFG).map(|s| s.trim() == "slint").unwrap_or(false) { 1 } else { 0 };
    ui.set_brightness(bright);
    ui.set_volume(vol);
    ui.set_autoscreen(autoscreen);
    secondary_refresh(&ui);
    ui.set_dpi(dpi);
    ui.set_style(theme);
    ui.set_kernel(kernel);
    set_backlight(bright);

    {
        let m = read_kv(RDP_CFG);
        ui.set_rdp_host(SharedString::from(m.get("host").cloned().unwrap_or_default()));
        ui.set_rdp_user(SharedString::from(m.get("user").cloned().unwrap_or_default()));
        ui.set_rdp_pass(SharedString::from(m.get("pass").cloned().unwrap_or_default()));
        ui.set_rdp_w(m.get("width").and_then(|v| v.parse().ok()).unwrap_or(1280));
        ui.set_rdp_h(m.get("height").and_then(|v| v.parse().ok()).unwrap_or(720));
    }

    set_clock(&ui);
    load_battery(&ui);
    refresh_wifi_status(&ui);
    let start_dir = default_media_dir();
    list_dir(&ui, &start_dir);
    load_bt_remembered(&ui);

    {
        let uiw = ui.as_weak();
        ui.on_open_app(move |id| {
            let ui = match uiw.upgrade() { Some(u) => u, None => return };
            match id {
                1 => { secondary_refresh(&ui); ui.set_screen(1); }
                19..=22 => { debian_status(&ui); ui.set_screen(id); }
                23 => { external_display_refresh(&ui); ui.set_screen(23); }
                24 => { android_status(&ui); ui.set_screen(24); }
                2 => { let d = ui.get_file_path().to_string(); list_dir(&ui, &d); ui.set_screen(2); }
                6 => { refresh_wifi_status(&ui); load_wifi_saved(&ui); ui.set_screen(6); }
                7 => { load_sysinfo(&ui); ui.set_screen(7); }
                8 => { load_tasks(&ui); ui.set_screen(8); }
                100 => run_while_hidden(&ui, "/data/storycam-browser.sh", &["half"]),
                13 => { load_bt_remembered(&ui); ui.set_screen(13); }
                14 => ui.set_screen(14),
                15 => { ui.set_kb_target(SharedString::from("term")); ui.set_screen(15); }
                16 => { load_cpu(&ui); ui.set_screen(16); }
                n => ui.set_screen(n),
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_back(move || { if let Some(ui) = uiw.upgrade() { ui.set_screen(0); } });
    }
    {
        let uiw = ui.as_weak();
        ui.on_set_brightness(move |v| { set_backlight(v); if let Some(ui) = uiw.upgrade() { ui.set_brightness(v); } });
    }
    {
        let uiw = ui.as_weak();
        ui.on_set_volume(move |v| {
            let pct = (v.clamp(0.0, 1.0) * 100.0).round() as i32;
            spawn_detached(&format!("{}/volume.sh", SC), &["set", &pct.to_string()]);
            cfg_set("volume", &pct.to_string());
            if let Some(ui) = uiw.upgrade() { ui.set_volume(v); }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_set_autoscreen(move |b| {
            cfg_set("autoscreen", if b { "1" } else { "0" });
            if let Some(ui) = uiw.upgrade() { ui.set_autoscreen(b); }
        });
    }
    {
        let weak = ui.as_weak();
        ui.on_debian_action(move |action| {
            let Some(ui) = weak.upgrade() else { return };
            if !Path::new(&format!("{}/debian-enabled", SC)).exists() { debian_status(&ui); return; }
            let action = action.to_string();
            let weak = ui.as_weak();
            ui.set_debian_status(SharedString::from("操作中，请勿断电或拔卡…"));
            std::thread::spawn(move || {
                let args: Vec<&str> = match action.as_str() {
                    "cores" | "governor" | "mhz" | "swap" => vec!["cycle", &action],
                    "launch" => vec!["launch"],
                    "migrate" => vec!["migrate"],
                    a if a.starts_with("cpu:") => vec!["toggle", &a[4..]],
                    a if a.starts_with("resize:") => vec!["resize", &a[7..]],
                    _ => vec!["status"],
                };
                let _ = run_sh(&format!("{}/debian-control.sh", SC), &args);
                let _ = slint::invoke_from_event_loop(move || {
                    if let Some(ui) = weak.upgrade() { debian_status(&ui); }
                });
            });
        });
    }
    {
        let weak = ui.as_weak();
        ui.on_android_action(move |action| {
            let Some(ui) = weak.upgrade() else { return };
            match action.as_str() {
                "start" => {
                    ui.set_android_status(SharedString::from("正在切换到 Android…"));
                    spawn_detached(&format!("{}/android-control.sh", SC), &["start"]);
                }
                "status" => android_status(&ui),
                a if a.starts_with("resize:") => {
                    let target = a[7..].trim().to_string();
                    if target.is_empty() || !target.chars().all(|c| c.is_ascii_digit()) {
                        ui.set_android_status(SharedString::from("目标 MiB 必须是整数"));
                        return;
                    }
                    let weak = ui.as_weak();
                    ui.set_android_status(SharedString::from("镜像调整中，请勿断电…"));
                    std::thread::spawn(move || {
                        let _ = run_sh(&format!("{}/android-control.sh", SC), &["resize", &target]);
                        let _ = slint::invoke_from_event_loop(move || {
                            if let Some(ui) = weak.upgrade() { android_status(&ui); }
                        });
                    });
                }
                _ => android_status(&ui),
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_secondary_toggle(move |value| {
            if let Some(ui) = uiw.upgrade() {
                let (_, timeout) = secondary_config();
                if let Err(e) = secondary_save(value, timeout) { eprintln!("secondary settings: {e}"); }
                secondary_refresh(&ui);
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_secondary_cycle(move || {
            if let Some(ui) = uiw.upgrade() {
                let (enabled, timeout) = secondary_config();
                let choices = [0, 15, 30, 60, 300];
                let next = choices.iter().position(|v| *v == timeout).map(|i| choices[(i + 1) % choices.len()]).unwrap_or(0);
                if let Err(e) = secondary_save(enabled, next) { eprintln!("secondary settings: {e}"); }
                secondary_refresh(&ui);
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_set_dpi(move |v| { scui_set("dpi", &v.to_string()); if let Some(ui) = uiw.upgrade() { ui.set_dpi(v); } });
    }
    {
        let uiw = ui.as_weak();
        ui.on_set_style(move |v| { scui_set("theme", &v.to_string()); if let Some(ui) = uiw.upgrade() { ui.set_style(v); } });
    }
    {
        let uiw = ui.as_weak();
        ui.on_file_up(move || {
            if let Some(ui) = uiw.upgrade() {
                if let Some(parent) = PathBuf::from(ui.get_file_path().to_string()).parent() {
                    let s = parent.to_string_lossy().to_string();
                    if !s.is_empty() { list_dir(&ui, &s); }
                }
            }
        });
    }
    {
        let uiw = ui.as_weak();
        let ctl = ctl.clone();
        let mp = media_path.clone();
        ui.on_open_file(move |name| {
            let ui = match uiw.upgrade() { Some(u) => u, None => return };
            let full = Path::new(&ui.get_file_path().to_string()).join(name.to_string());
            if full.is_dir() {
                list_dir(&ui, &full.to_string_lossy());
            } else {
                open_by_kind(&ui, &ctl, &mp, &full, classify(&name, false));
            }
        });
    }
    {
        let uiw = ui.as_weak();
        let ctl = ctl.clone();
        let mp = media_path.clone();
        ui.on_open_with(move |name, kind| {
            let ui = match uiw.upgrade() { Some(u) => u, None => return };
            let full = Path::new(&ui.get_file_path().to_string()).join(name.to_string());
            let mapped = match kind.as_str() {
                "text" => "text",
                "image" => "image",
                "media" => { if classify(&name, false) == "audio" { "audio" } else { "video" } }
                _ => "other",
            };
            open_by_kind(&ui, &ctl, &mp, &full, mapped);
        });
    }
    {
        let uiw = ui.as_weak();
        let ctl = ctl.clone();
        ui.on_player_toggle(move || {
            let ui = match uiw.upgrade() { Some(u) => u, None => return };
            let pid = GST_PID.load(Ordering::SeqCst);
            if pid <= 0 { return; }
            let mut c = ctl.borrow_mut();
            if c.paused {
                let _ = Command::new("kill").arg("-CONT").arg(pid.to_string()).status();
                if let Some(p) = c.paused_at.take() { c.paused_accum += p.elapsed().as_secs_f64(); }
                c.paused = false;
                ui.set_video_playing(true);
            } else {
                let _ = Command::new("kill").arg("-STOP").arg(pid.to_string()).status();
                c.paused = true;
                c.paused_at = Some(Instant::now());
                ui.set_video_playing(false);
            }
        });
    }
    {
        let uiw = ui.as_weak();
        let ctl = ctl.clone();
        let mp = media_path.clone();
        ui.on_player_seek(move |v| {
            let ui = match uiw.upgrade() { Some(u) => u, None => return };
            let dur = ctl.borrow().dur;
            let target = (v as f64 * dur).clamp(0.0, (dur - 0.5).max(0.0));
            seek_to(&ui, &ctl, &mp, target);
        });
    }
    {
        let uiw = ui.as_weak();
        let ctl = ctl.clone();
        let mp = media_path.clone();
        ui.on_player_back10(move || {
            if let Some(ui) = uiw.upgrade() {
                let cur = player_position(&ctl.borrow());
                seek_to(&ui, &ctl, &mp, (cur - 10.0).max(0.0));
            }
        });
    }
    {
        let uiw = ui.as_weak();
        let ctl = ctl.clone();
        let mp = media_path.clone();
        ui.on_player_fwd10(move || {
            if let Some(ui) = uiw.upgrade() {
                let (cur, dur) = { let c = ctl.borrow(); (player_position(&c), c.dur) };
                seek_to(&ui, &ctl, &mp, (cur + 10.0).min((dur - 1.0).max(0.0)));
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_player_close(move || {
            kill_player();
            if let Some(ui) = uiw.upgrade() { ui.set_video_playing(false); ui.set_screen(0); }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_wifi_scan(move || { if let Some(ui) = uiw.upgrade() { wifi_scan(&ui); } });
    }
    {
        let uiw = ui.as_weak();
        ui.on_wifi_connect(move |ssid, psk| { if let Some(ui) = uiw.upgrade() { wifi_connect(&ui, ssid.to_string(), psk.to_string()); } });
    }
    {
        let uiw = ui.as_weak();
        ui.on_wifi_off(move || {
            if let Some(ui) = uiw.upgrade() { let _ = run_sh(&format!("{}/wifi-off.sh", SC), &[]); refresh_wifi_status(&ui); }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_wifi_toggle(move |v| {
            if let Some(ui) = uiw.upgrade() {
                if v {
                    let _ = run_out("ip", &["link", "set", "wlan0", "up"]);
                } else {
                    let _ = run_sh(&format!("{}/wifi-off.sh", SC), &[]);
                }
                refresh_wifi_status(&ui);
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_wifi_forget(move |ssid| {
            let s = ssid.to_string();
            std::thread::spawn(move || { let _ = run_sh(&format!("{}/wifi-saved.sh", SC), &["forget", &s]); });
            if let Some(ui) = uiw.upgrade() {
                ui.set_screen(6);
                load_wifi_saved(&ui);
            }
        });
    }
    // cpu tuning
    {
        let uiw = ui.as_weak();
        ui.on_cpu_set_gov(move |g| {
            let g = g.to_string();
            cpu_set_gov(&g);
            if let Some(ui) = uiw.upgrade() { ui.set_cpu_gov_current(SharedString::from(g)); }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_cpu_toggle_core(move |n, on| {
            cpu_toggle_core(n, on);
            if let Some(ui) = uiw.upgrade() { load_cpu(&ui); }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_tasks_refresh(move || { if let Some(ui) = uiw.upgrade() { load_tasks(&ui); } });
    }
    {
        let uiw = ui.as_weak();
        ui.on_task_kill(move |pid| {
            let _ = Command::new("kill").arg("-9").arg(pid.to_string()).status();
            if let Some(ui) = uiw.upgrade() { load_tasks(&ui); }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_power_action(move |a| {
            match a.as_str() {
                "exit" => {
                    spawn_setsid(&format!("{}/kiosk-exit.sh", SC), &[]);
                    std::thread::spawn(|| { std::thread::sleep(Duration::from_millis(700)); std::process::exit(0); });
                }
                "restart" => {
                    let _ = Command::new("sh").arg("-c").arg("sleep 0.5; systemctl restart desktop-ui").spawn();
                    std::thread::spawn(|| { std::thread::sleep(Duration::from_millis(300)); std::process::exit(0); });
                }
                "android" => {
                    if Path::new(&format!("{}/android-control.sh", SC)).is_file() && !Path::new("/run/storycam-debian/running").exists() {
                        spawn_detached(&format!("{}/android-control.sh", SC), &["start"]);
                    }
                }
                "standby" => { let _ = Command::new("sh").arg("-c").arg("systemctl suspend").spawn(); }
                "shutdown" => { let _ = Command::new("sh").arg("-c").arg("poweroff").spawn(); }
                _ => {}
            }
            if let Some(ui) = uiw.upgrade() { ui.set_screen(0); }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_ai_send(move || {
            let ui = match uiw.upgrade() { Some(u) => u, None => return };
            let prompt = ui.get_ai_prompt().to_string();
            if prompt.trim().is_empty() { return; }
            let _ = std::fs::write("/tmp/ai.prompt", &prompt);
            let _ = std::fs::remove_file("/tmp/ai.out");
            let effort = cfg_get("ai_effort", "1");
            let stream = if cfg_get("ai_stream", "0") == "1" { "1" } else { "0" };
            spawn_detached(&format!("{}/ai-chat.sh", SC), &["/tmp/ai.prompt", effort.as_str(), stream]);
            ui.set_ai_prompt(SharedString::from(""));
            ui.set_ai_status(SharedString::from("请求中…"));
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_rdp_save(move || {
            if let Some(ui) = uiw.upgrade() {
                let mut m = read_kv(RDP_CFG);
                m.insert("host".into(), ui.get_rdp_host().to_string());
                m.insert("user".into(), ui.get_rdp_user().to_string());
                m.insert("pass".into(), ui.get_rdp_pass().to_string());
                m.entry("port".into()).or_insert_with(|| "3389".into());
                m.insert("width".into(), ui.get_rdp_w().to_string());
                m.insert("height".into(), ui.get_rdp_h().to_string());
                write_kv(RDP_CFG, &m);
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_rdp_connect(move || {
            if let Some(ui) = uiw.upgrade() {
                let w = ui.get_rdp_w().to_string();
                let h = ui.get_rdp_h().to_string();
                run_while_hidden(&ui, &format!("{}/rdp-start.sh", SC), &[w.as_str(), h.as_str()]);
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_kb_hide(move || { if let Some(ui) = uiw.upgrade() { ui.set_kb_visible(false); } });
    }
    // developer options + terminal
    {
        let uiw = ui.as_weak();
        ui.on_set_dev_touches(move |v| {
            if let Some(ui) = uiw.upgrade() { ui.set_dev_touches(v); }
            TOUCH_MONITOR.store(v, Ordering::SeqCst);
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_set_dev_fps(move |v| {
            if let Some(ui) = uiw.upgrade() {
                ui.set_dev_fps(v);
    ui.set_fps_text(SharedString::from(panel_refresh_hz()));
    if let Ok(s) = std::env::var("STORYCAM_SCREEN") {
        if let Ok(n) = s.parse::<i32>() { ui.set_screen(n); }
    }
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_term_run(move || {
            let ui = match uiw.upgrade() { Some(u) => u, None => return };
            let cmd = ui.get_term_cmd().to_string();
            if cmd.trim().is_empty() { return; }
            let out = run_capture(&cmd);
            let line = format!("\n$ {}\n{}\n", cmd, out.trim_end());
            ui.set_term_output(SharedString::from(format!("{}{}", ui.get_term_output(), line)));
            ui.set_term_cmd(SharedString::from(""));
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_term_clear(move || {
            if let Some(ui) = uiw.upgrade() {
                ui.set_term_output(SharedString::from("本地终端 — 输入命令后点“执行”\n"));
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_kb_key(move |ch| {
            let ui = match uiw.upgrade() { Some(u) => u, None => return };
            let s = ch.to_string();
            match ui.get_kb_target().to_string().as_str() {
                "wifi" => ui.set_wifi_psk(SharedString::from(format!("{}{}", ui.get_wifi_psk(), s))),
                "ai" => ui.set_ai_prompt(SharedString::from(format!("{}{}", ui.get_ai_prompt(), s))),
                "rdp-host" => ui.set_rdp_host(SharedString::from(format!("{}{}", ui.get_rdp_host(), s))),
                "rdp-user" => ui.set_rdp_user(SharedString::from(format!("{}{}", ui.get_rdp_user(), s))),
                "rdp-pass" => ui.set_rdp_pass(SharedString::from(format!("{}{}", ui.get_rdp_pass(), s))),
                "term" => ui.set_term_cmd(SharedString::from(format!("{}{}", ui.get_term_cmd(), s))),
                "debian-size" => {
                    if s.chars().all(|c| c.is_ascii_digit()) { ui.set_debian_size(SharedString::from(format!("{}{}", ui.get_debian_size(), s))); }
                },
                "android-size" => {
                    if s.chars().all(|c| c.is_ascii_digit()) { ui.set_android_size(SharedString::from(format!("{}{}", ui.get_android_size(), s))); }
                },
                _ => {}
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_kb_back(move || {
            let ui = match uiw.upgrade() { Some(u) => u, None => return };
            fn chop(s: &str) -> String { let mut t = s.to_string(); t.pop(); t }
            match ui.get_kb_target().to_string().as_str() {
                "wifi" => ui.set_wifi_psk(SharedString::from(chop(&ui.get_wifi_psk()))),
                "ai" => ui.set_ai_prompt(SharedString::from(chop(&ui.get_ai_prompt()))),
                "rdp-host" => ui.set_rdp_host(SharedString::from(chop(&ui.get_rdp_host()))),
                "rdp-user" => ui.set_rdp_user(SharedString::from(chop(&ui.get_rdp_user()))),
                "rdp-pass" => ui.set_rdp_pass(SharedString::from(chop(&ui.get_rdp_pass()))),
                "term" => ui.set_term_cmd(SharedString::from(chop(&ui.get_term_cmd()))),
                "debian-size" => ui.set_debian_size(SharedString::from(chop(&ui.get_debian_size()))),
                "android-size" => ui.set_android_size(SharedString::from(chop(&ui.get_android_size()))),
                _ => {}
            }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_kb_enter(move || { if let Some(ui) = uiw.upgrade() { ui.set_kb_visible(false); } });
    }
    // bluetooth
    {
        let uiw = ui.as_weak();
        ui.on_bt_scan(move || { if let Some(ui) = uiw.upgrade() { bt_scan_impl(&ui); } });
    }
    {
        let uiw = ui.as_weak();
        ui.on_bt_pair(move |addr| {
            let a = addr.to_string();
            std::thread::spawn(move || { let _ = run_sh(&format!("{}/bt-ui.sh", SC), &["pair", &a]); });
            if let Some(ui) = uiw.upgrade() { ui.set_bt_msg(SharedString::from(format!("配对请求已发出：{}", addr))); }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_bt_connect(move |addr| {
            let a = addr.to_string();
            let _ = &a;
            if let Some(ui) = uiw.upgrade() { ui.set_bt_msg(SharedString::from("当前固件不支持蓝牙音频连接；仅有扫描/配对")); }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_bt_disconnect(move |addr| {
            let a = addr.to_string();
            let _ = a;
            if let Some(ui) = uiw.upgrade() { ui.set_bt_msg(SharedString::from("当前固件不支持蓝牙音频连接")); }
        });
    }
    {
        let uiw = ui.as_weak();
        ui.on_bt_forget(move |addr| {
            let a = addr.to_string();
            std::thread::spawn(move || { let _ = run_sh(&format!("{}/bt.sh", SC), &["forget", &a]); });
            if let Some(ui) = uiw.upgrade() { load_bt_remembered(&ui); }
        });
    }
    // UI kernel selection
    {
        let uiw = ui.as_weak();
        ui.on_set_kernel(move |v| {
            let _ = std::fs::write(KERNEL_CFG, if v == 1 { "slint" } else { "lvgl" });
            if let Some(ui) = uiw.upgrade() { ui.set_kernel(v); }
        });
    }

    {
        let weak = ui.as_weak();
        ui.on_display_choose(move |mode| {
            let Some(ui) = weak.upgrade() else { return };
            let session = ui.get_display_session().to_string();
            if session.len() != 32 || !session.bytes().all(|c| c.is_ascii_hexdigit()) { return; }
            if mode != "device" && mode != "mirror" { return; }
            spawn_detached("/usr/bin/python3", &[&format!("{}/external-display.py", SC),
                "choose", "--mode", mode.as_str(), "--session", &session]);
            ui.set_display_prompt(false);
        });
    }
    let display_timer = Timer::default();
    {
        let weak = ui.as_weak();
        display_timer.start(TimerMode::Repeated, Duration::from_millis(500), move || {
            if let Some(ui) = weak.upgrade() { external_display_refresh(&ui); }
        });
    }
    // timers
    let t1 = Timer::default();
    { let uiw = ui.as_weak(); t1.start(TimerMode::Repeated, Duration::from_secs(20), move || { if let Some(ui) = uiw.upgrade() { set_clock(&ui); } }); }
    let t2 = Timer::default();
    { let uiw = ui.as_weak(); t2.start(TimerMode::Repeated, Duration::from_secs(30), move || { if let Some(ui) = uiw.upgrade() { load_battery(&ui); } }); }
    let t3 = Timer::default();
    {
        let uiw = ui.as_weak();
        let ctl = ctl.clone();
        t3.start(TimerMode::Repeated, Duration::from_millis(400), move || {
            let ui = match uiw.upgrade() { Some(u) => u, None => return };
            if ui.get_screen() != 5 { return; }
            let (pos, frac) = { let c = ctl.borrow(); let p = player_position(&c); let f = if c.dur > 0.0 { (p / c.dur).clamp(0.0, 1.0) } else { 0.0 }; (p, f) };
            ui.set_video_pos(frac as f32);
            ui.set_video_pos_label(SharedString::from(fmt_time(pos)));
        });
    }
    let t4 = Timer::default();
    {
        let uiw = ui.as_weak();
        t4.start(TimerMode::Repeated, Duration::from_millis(600), move || {
            let ui = match uiw.upgrade() { Some(u) => u, None => return };
            if ui.get_screen() == 9 {
                if let Ok(o) = std::fs::read_to_string("/tmp/ai.out") { ui.set_ai_out(SharedString::from(o)); }
                if let Ok(s) = std::fs::read_to_string("/tmp/ai.status") {
                    let s = s.trim().to_string();
                    if s == "done" || s.starts_with("error") { ui.set_ai_status(SharedString::from(s)); }
                }
            }
        });
    }

    // NOTE: no set_size()/set_fullscreen() here - the DJI weston's patched
    // xdg_toplevel rejects the size-constraint requests winit sends with them.
    // The window size is fixed by the .slint (width/height = 712x400), which
    // fills the single logical output.
    let _fullscreen = std::env::var("STORYCAM_FS").ok().map(|_| ());

    // Raw touchscreen input: the DJI weston advertises no input seat (the DJI
    // GUI reads raw devices itself), so discover the rear touchscreen and
    // dispatch Slint pointer events.  Panel is 400x712 portrait; the display
    // is rotated 270 degrees, so logical = (py, 400 - px).
    {
        let weak = ui.as_weak();
        std::thread::spawn(move || {
            use std::io::{Read, Write};
            let logf = std::env::var("STORYCAM_TOUCH_LOG").ok();
            let mut slot: i32 = 0;
            let mut xs = [0i32; 8];
            let mut ys = [0i32; 8];
            let mut track = [-1i32; 8];
            let mut down = false;
            let mut last = (0f32, 0f32);
            let mut last_pinch = 0f32;
            loop {
                let Some(dev) = rear_touch_device() else {
                    std::thread::sleep(Duration::from_secs(1)); continue;
                };
                let mut f = match std::fs::File::open(&dev) {
                    Ok(f) => f,
                    Err(_) => { std::thread::sleep(Duration::from_secs(1)); continue; }
                };
                let mut buf = [0u8; 24];
                loop {
                    if f.read_exact(&mut buf).is_err() { break; }
                    if Path::new("/run/storycam-debian/running").exists() || Path::new("/tmp/storycam-qs-menu").exists() || Path::new("/tmp/storycam-screen-locked").exists() {
                        if down {
                            let w = weak.clone();
                            let pos = slint::LogicalPosition::new(last.0, last.1);
                            let _ = slint::invoke_from_event_loop(move || {
                                if let Some(ui) = w.upgrade() { ui.window().dispatch_event(slint::platform::WindowEvent::PointerReleased { position: pos, button: slint::platform::PointerEventButton::Left }); }
                            });
                        }
                        down = false; track = [-1; 8]; continue;
                    }
                    let typ = u16::from_ne_bytes([buf[16], buf[17]]);
                    let code = u16::from_ne_bytes([buf[18], buf[19]]);
                    let val = i32::from_ne_bytes([buf[20], buf[21], buf[22], buf[23]]);
                    if let Some(ref lf) = logf {
                        if let Ok(mut l) = std::fs::OpenOptions::new().create(true).append(true).open(lf) {
                            let _ = writeln!(l, "ev typ={} code={:#x} val={}", typ, code, val);
                        }
                    }
                    if typ == 3 {
                        match code {
                            0x2f => slot = val,
                            0x39 => { if (0..8).contains(&slot) { track[slot as usize] = val; } }
                            0x35 => { if (0..8).contains(&slot) { xs[slot as usize] = val; } }
                            0x36 => { if (0..8).contains(&slot) { ys[slot as usize] = val; } }
                            _ => {}
                        }
                    } else if typ == 0 {
                        let active: Vec<(i32, i32)> = (0..8)
                            .filter(|s| track[*s] >= 0)
                            .map(|s| (xs[s], ys[s]))
                            .collect();
                        if active.len() >= 2 {
                            let (px1, py1) = active[0];
                            let (px2, py2) = active[1];
                            let (lx1, ly1) = (py1 as f32, 400.0 - px1 as f32);
                            let (lx2, ly2) = (py2 as f32, 400.0 - px2 as f32);
                            let dist = ((lx2 - lx1).powi(2) + (ly2 - ly1).powi(2)).sqrt();
                            if last_pinch > 1.0 && dist > 1.0 {
                                let weak = weak.clone();
                                let ratio = dist / last_pinch;
                                let _ = slint::invoke_from_event_loop(move || {
                                    if let Some(ui) = weak.upgrade() {
                                        if ui.get_screen() == 4 {
                                            let next = (ui.get_image_scale() * ratio).clamp(1.0, 4.0);
                                            ui.set_image_scale(next);
                                        }
                                    }
                                });
                            }
                            last_pinch = dist;
                            down = false;
                            last = (lx1, ly1);
                            continue;
                        }
                        last_pinch = 0.0;
                        let mut cur: Option<(i32, i32)> = None;
                        for s in 0..8 {
                            if track[s] >= 0 { cur = Some((xs[s], ys[s])); break; }
                        }
                        let now_down = cur.is_some();
                        let (lx, ly) = if now_down {
                            let (px, py) = cur.unwrap();
                            (py as f32, 400.0 - px as f32)
                        } else {
                            last
                        };
                        if let Some(ref lf) = logf {
                            if let Ok(mut l) = std::fs::OpenOptions::new().create(true).append(true).open(lf) {
                                let _ = writeln!(l, "touch down={} -> lx={} ly={}", now_down, lx, ly);
                            }
                        }
                        let pos = slint::LogicalPosition::new(lx, ly);
                        if now_down && !down {
                            let weak = weak.clone();
                            let _ = slint::invoke_from_event_loop(move || {
                                if let Some(ui) = weak.upgrade() {
                                    ui.window().dispatch_event(slint::platform::WindowEvent::PointerPressed {
                                        position: pos,
                                        button: slint::platform::PointerEventButton::Left,
                                    });
                                }
                            });
                        } else if now_down && (lx != last.0 || ly != last.1) {
                            let weak = weak.clone();
                            let _ = slint::invoke_from_event_loop(move || {
                                if let Some(ui) = weak.upgrade() {
                                    ui.window().dispatch_event(slint::platform::WindowEvent::PointerMoved { position: pos });
                                }
                            });
                        } else if !now_down && down {
                            let weak = weak.clone();
                            let _ = slint::invoke_from_event_loop(move || {
                                if let Some(ui) = weak.upgrade() {
                                    ui.window().dispatch_event(slint::platform::WindowEvent::PointerReleased {
                                        position: pos,
                                        button: slint::platform::PointerEventButton::Left,
                                    });
                                }
                            });
                        }
                        down = now_down;
                        last = (lx, ly);
                    }
                }
            }
        });
    }

    // NOTE: QS button handling moved to the standalone qs-daemon service.

    ui.set_fps_text(SharedString::from(panel_refresh_hz()));

    // developer option: show touch positions (reads the touchscreen in parallel
    // with weston, no grab, so it never disturbs normal input)
    {
        let weak = ui.as_weak();
        std::thread::spawn(move || {
            use std::io::Read;
            let mut slots: std::collections::BTreeMap<i32, (f32, f32, bool)> = std::collections::BTreeMap::new();
            let mut cur: i32 = 0;
            let mut last = std::time::Instant::now();
            loop {
                if !TOUCH_MONITOR.load(Ordering::SeqCst) {
                    std::thread::sleep(Duration::from_millis(200));
                    continue;
                }
                let Some(dev) = rear_touch_device() else {
                    std::thread::sleep(Duration::from_secs(1)); continue;
                };
                match std::fs::File::open(dev) {
                    Ok(mut f) => {
                        let mut buf = [0u8; 24];
                        loop {
                            if !TOUCH_MONITOR.load(Ordering::SeqCst) { break; }
                            if f.read_exact(&mut buf).is_err() { break; }
                            let typ = u16::from_ne_bytes([buf[16], buf[17]]);
                            let code = u16::from_ne_bytes([buf[18], buf[19]]);
                            let val = i32::from_ne_bytes([buf[20], buf[21], buf[22], buf[23]]);
                            if typ == 3 {
                                match code {
                                    0x2f => cur = val, // ABS_MT_SLOT
                                    0x35 => { slots.entry(cur).or_insert((0.0, 0.0, false)).0 = val as f32; }
                                    0x36 => { slots.entry(cur).or_insert((0.0, 0.0, false)).1 = val as f32; }
                                    0x39 => { // ABS_MT_TRACKING_ID
                                        if val < 0 { slots.remove(&cur); } else { slots.entry(cur).or_insert((0.0, 0.0, false)).2 = true; }
                                    }
                                    _ => {}
                                }
                            }
                            if last.elapsed() >= Duration::from_millis(40) {
                                last = std::time::Instant::now();
                                let mut dots: Vec<TouchDot> = Vec::new();
                                for (_id, (rx, ry, active)) in &slots {
                                    if *active {
                                        // panel 400x712 portrait -> logical 712x400 (rotate-270)
                                        dots.push(TouchDot { x: (1.0 - *ry / 711.0).clamp(0.0, 1.0), y: (*rx / 400.0).clamp(0.0, 1.0) });
                                    }
                                }
                                let w = weak.clone();
                                let _ = slint::invoke_from_event_loop(move || {
                                    if let Some(ui) = w.upgrade() {
                                        ui.set_touch_dots(ModelRc::new(VecModel::from(dots)));
                                    }
                                });
                            }
                        }
                    }
                    Err(_) => {}
                }
                std::thread::sleep(Duration::from_millis(300));
            }
        });
    }

    let _shot_timer = match std::env::var("STORYCAM_SHOT") {
        Ok(shot) => {
            let t = Timer::default();
            let uiw = ui.as_weak();
            let ms: u64 = std::env::var("STORYCAM_SHOT_MS").ok().and_then(|v| v.parse().ok()).unwrap_or(2500);
            t.start(TimerMode::SingleShot, Duration::from_millis(ms), move || {
                if let Some(ui) = uiw.upgrade() {
                    if let Ok(buf) = ui.window().take_snapshot() {
                        let (w, h) = (buf.width(), buf.height());
                        let mut out = Vec::with_capacity(15 + (w * h * 3) as usize);
                        out.extend_from_slice(format!("P6\n{} {}\n255\n", w, h).as_bytes());
                        for px in buf.as_slice() { out.push(px.r); out.push(px.g); out.push(px.b); }
                        let _ = std::fs::write(&shot, out);
                    }
                }
                std::process::exit(0);
            });
            Some(t)
        }
        Err(_) => None,
    };
    ui.run().unwrap();
}
