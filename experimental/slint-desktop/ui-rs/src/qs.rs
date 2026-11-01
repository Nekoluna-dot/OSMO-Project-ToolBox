// qs-daemon: standalone QuickSwitch (QS) button service.
// Runs as its own systemd unit while the desktop is up, independent of the UI
// kernel (lvgl-ui / storycam-ui).
//   QS   (0x163) long press 3s   -> open the menu
//   in the menu:  QS short press   -> next item
//                 PHOTO (0x165) short press -> confirm
//   12s idle -> cancel.  Short QS no longer toggles the screen.
slint::include_modules!();

use std::fs::File;
use std::io::Read;
use std::sync::{mpsc, Arc, Mutex};
use std::time::{Duration, Instant};

const BL: &str = "/sys/class/backlight/panel0-backlight/brightness";
const CFG: &str = "/mnt/media_rw/emulated/StoryCam/desktop-settings.cfg";
const SC: &str = "/mnt/media_rw/emulated/StoryCam";
const KERNEL_CFG: &str = "/mnt/media_rw/emulated/StoryCam/ui-kernel.cfg";

const QS: u16 = 0x165;
const PHOTO: u16 = 0x163;

fn read_bl() -> i32 {
    std::fs::read_to_string(BL).ok().and_then(|s| s.trim().parse().ok()).unwrap_or(0)
}

fn write_bl(v: i32) {
    let _ = std::fs::write(BL, v.to_string());
}

fn cfg_get(key: &str, def: &str) -> String {
    std::fs::read_to_string(CFG)
        .ok()
        .and_then(|s| s.lines().find_map(|l| {
            let (k, v) = l.split_once('=')?;
            if k.trim() == key { Some(v.trim().to_string()) } else { None }
        }))
        .unwrap_or_else(|| def.to_string())
}

fn run_sh(cmd: &str) {
    let _ = std::process::Command::new("sh").arg("-c").arg(cmd)
        .stdin(std::process::Stdio::null())
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null())
        .spawn();
}

// Run a command in a transient scope so it survives the teardown of the
// qs.service cgroup (desktop-ui's ExecStopPost stops qs.service, which would
// otherwise kill the very `systemctl` that restarts the desktop).
fn run_outside(cmd: &str) {
    let _ = std::process::Command::new("systemd-run")
        .args(["--scope", "--collect", "sh", "-c", cmd])
        .stdin(std::process::Stdio::null())
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null())
        .spawn();
}

fn saved_bright() -> i32 {
    std::fs::read_to_string("/tmp/qs-bright")
        .ok()
        .and_then(|s| s.trim().parse().ok())
        .unwrap_or_else(|| cfg_get("brightness", "139").parse().unwrap_or(139))
}

fn wake() {
    if read_bl() == 0 {
        write_bl(saved_bright().max(10));
    }
}

fn toggle_screen() {
    if read_bl() > 0 {
        let _ = std::fs::write("/tmp/qs-bright", read_bl().max(10).to_string());
        write_bl(0);
    } else {
        write_bl(saved_bright().max(10));
    }
}

// Button-driven menu. rx delivers (code, value) events.
fn show_menu(rx: &Arc<Mutex<mpsc::Receiver<(u16, i32)>>>) -> i32 {
    let menu = QsMenu::new().unwrap();
    menu.window().set_size(slint::PhysicalSize::new(712, 400));
    let _ = menu.window().set_fullscreen(true);
    menu.set_hint(slint::SharedString::from("短按 QS 选择 · 短按拍照键确认".to_string()));

    let result = Arc::new(Mutex::new(-1));
    let sel = Arc::new(Mutex::new(0));
    let qs_press = Arc::new(Mutex::new(None::<Instant>));
    let photo_press = Arc::new(Mutex::new(None::<Instant>));
    let last_act = Arc::new(Mutex::new(Instant::now()));
    // the QS key that opened the menu is still held: swallow its release
    let swallow = Arc::new(Mutex::new(true));

    {
        let result = result.clone();
        let sel = sel.clone();
        let qs_press = qs_press.clone();
        let photo_press = photo_press.clone();
        let last_act = last_act.clone();
        let swallow = swallow.clone();
        let rx = Arc::clone(rx);
        let mw = menu.as_weak();
        let timer = slint::Timer::default();
        timer.start(slint::TimerMode::Repeated, Duration::from_millis(80), move || {
            let now = Instant::now();
            let mut did = false;
            loop {
                match rx.lock().unwrap().try_recv() {
                    Ok((code, val)) => {
                        did = true;
                        *last_act.lock().unwrap() = Instant::now();
                        if code == QS {
                            if val == 1 {
                                *qs_press.lock().unwrap() = Some(Instant::now());
                            } else if val == 0 {
                                if *swallow.lock().unwrap() {
                                    *swallow.lock().unwrap() = false;
                                } else if let Some(t) = qs_press.lock().unwrap().take() {
                                    if now.duration_since(t) < Duration::from_millis(700) {
                                        let mut s = sel.lock().unwrap();
                                        *s = (*s + 1) % 6;
                                        if let Some(m) = mw.upgrade() { m.set_sel(*s); }
                                    }
                                }
                            }
                        } else if code == PHOTO {
                            if val == 1 {
                                *photo_press.lock().unwrap() = Some(Instant::now());
                            } else if val == 0 {
                                if let Some(t) = photo_press.lock().unwrap().take() {
                                    if now.duration_since(t) < Duration::from_millis(700) {
                                        *result.lock().unwrap() = *sel.lock().unwrap();
                                        let _ = slint::quit_event_loop();
                                        return;
                                    }
                                }
                            }
                        }
                    }
                    Err(mpsc::TryRecvError::Empty) => break,
                    Err(_) => return,
                }
            }
            if !did && now.duration_since(*last_act.lock().unwrap()) >= Duration::from_secs(12) {
                *result.lock().unwrap() = -1;
                let _ = slint::quit_event_loop();
            }
        });
        std::mem::forget(timer);
    }

    let _ = menu.run();
    let out = *result.lock().unwrap();
    out
}

fn main() {
    if std::env::var("QS_TEST").is_ok() {
        let (_tx, rx) = mpsc::channel::<(u16, i32)>();
        let rx = Arc::new(Mutex::new(rx));
        let c = show_menu(&rx);
        println!("menu chose: {}", c);
        std::process::exit(0);
    }
    let (tx, rx) = mpsc::channel::<(u16, i32)>();
    let rx = Arc::new(Mutex::new(rx));
    std::thread::spawn(move || {
        let mut f = loop {
            if let Ok(f) = File::open("/dev/input/event0") {
                break f;
            }
            std::thread::sleep(Duration::from_secs(2));
        };
        let mut buf = [0u8; 24];
        loop {
            if f.read_exact(&mut buf).is_err() {
                std::thread::sleep(Duration::from_secs(1));
                continue;
            }
            let typ = u16::from_ne_bytes([buf[16], buf[17]]);
            let code = u16::from_ne_bytes([buf[18], buf[19]]);
            let val = i32::from_ne_bytes([buf[20], buf[21], buf[22], buf[23]]);
            if typ == 1 && (code == QS || code == PHOTO) {
                let _ = tx.send((code, val));
            }
        }
    });

    let mut pressed: Option<Instant> = None;
    let mut skip_until_release = false;

    loop {
        std::thread::sleep(Duration::from_millis(50));
        let now = Instant::now();

        if let Some(t) = pressed {
            if now.duration_since(t) >= Duration::from_millis(3000) {
                pressed = None;
                skip_until_release = true;
                wake();
                match show_menu(&rx) {
                    0 => {
                        run_outside(&format!("systemctl stop desktop-ui; sh {}/kiosk-exit.sh >/tmp/qs.log 2>&1", SC));
                        std::thread::sleep(Duration::from_millis(700));
                        std::process::exit(0);
                    }
                    1 => {
                        run_outside("systemctl restart desktop-ui");
                        std::thread::sleep(Duration::from_millis(700));
                        std::process::exit(0);
                    }
                    2 => {
                        let next = if std::fs::read_to_string(KERNEL_CFG)
                            .map(|s| s.trim() == "slint")
                            .unwrap_or(false)
                        { "lvgl" } else { "slint" };
                        let _ = std::fs::write(KERNEL_CFG, next);
                        run_outside("systemctl restart desktop-ui");
                        std::thread::sleep(Duration::from_millis(700));
                        std::process::exit(0);
                    }
                    3 => {
                        let _ = std::fs::write("/tmp/qs-bright", read_bl().max(10).to_string());
                        write_bl(0);
                    }
                    4 => {
                        run_outside("poweroff");
                        std::thread::sleep(Duration::from_millis(700));
                        std::process::exit(0);
                    }
                    _ => {}
                }
                // the release of the long-press that opened the menu was already
                // swallowed inside the menu: ready for fresh presses right away
                pressed = None;
                skip_until_release = false;
            }
        }

        match rx.lock().unwrap().try_recv() {
            Ok((code, val)) => {
                if code == QS {
                    if val == 1 {
                        if !skip_until_release {
                            pressed = Some(Instant::now());
                        }
                    } else if val == 0 {
                        if let Some(t) = pressed.take() {
                            if !skip_until_release && now.duration_since(t) < Duration::from_millis(3000) {
                                toggle_screen();
                            }
                        }
                        skip_until_release = false;
                    }
                }
            }
            Err(mpsc::TryRecvError::Empty) => {}
            Err(_) => break,
        }
    }
}
