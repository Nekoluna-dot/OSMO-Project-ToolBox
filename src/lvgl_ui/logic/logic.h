#ifndef LOGIC_H
#define LOGIC_H
#include <stddef.h>

/* App logic API (called by the UI). Knows nothing about LVGL widgets. */
extern int g_run;
extern int g_restore;   /* set once kiosk-exit has been kicked off */

enum { CARD_CAMERA, CARD_SETTINGS, CARD_BROWSER, CARD_GALLERY, CARD_TOOLS, CARD_MORE, CARD_SUBSYSTEM };

/* WiFi scan result (best signal per SSID, sorted by the scan script). */
struct wifi_net {
    char ssid[64];
    int  dbm;
    char sec[8];        /* WPA2 / WPA / OPEN */
};

enum { WIFI_IDLE, WIFI_SCANNING, WIFI_CONNECTING };

void logic_init(void);
void logic_restore(void);   /* run kiosk-exit (restore stock weston + DJI) once */
void logic_card(int id);
/* Browser has a single mode: windowed Chrome (its own toolbar is the address
 * bar) plus the standalone on-screen keyboard. */
void logic_browser_open(void);
void logic_debian_start(void);
void logic_poll(void);                  /* reap finished sessions + WiFi polling */

/* ---------- WiFi: shell backends + result-file polling (never blocks on them) ---------- */
void logic_wifi_scan(void);
void logic_wifi_off(void);
void logic_wifi_connect(const char *ssid, const char *psk);
int  logic_wifi_psk(const char *ssid, char *out, size_t n);   /* saved password, 1 = found */
int  logic_wifi_radio(void);                          /* 1 = radio on */
void logic_wifi_radio_set(int on);
void logic_wifi_psk_forget(const char *ssid);   /* 忘记：删掉保存的密码 */
void logic_wifi_link_info(char *ip, size_t nip, char *gw, size_t ngw,
                          char *mac, size_t nmac, char *freq, size_t nf);
void logic_wifi_status_refresh(void);   /* blocking popen (~100 ms): call on screen entry */
int  logic_wifi_state(void);            /* WIFI_IDLE / WIFI_SCANNING / WIFI_CONNECTING */
const char *logic_wifi_status(void);    /* "未连接" / "已连接 <ssid> <ip> <dbm>" */
int  logic_wifi_nets(struct wifi_net *out, int max);
unsigned logic_wifi_version(void);      /* bumped on every WiFi state change */
int  logic_take_event(char *out, size_t n);   /* 1 = one pending message was taken */

/* ---------- Backlight: direct sysfs write ---------- */
int  logic_brightness_get(void);
int  logic_brightness_max(void);
void logic_brightness_set(int v);       /* apply now */
void logic_brightness_commit(void);     /* persist to $SC/desktop-settings.cfg */

/* ---------- Auto screen off: blank the backlight after N s without touch ---------- */
void logic_autoscreen_set(int seconds); /* 0 = never */
int  logic_autoscreen_get(void);
int  logic_screen_is_off(void);
void logic_screen_off(void);
void logic_screen_on(void);             /* also swallows the waking tap */

/* ---------- Battery / charger (sysfs, no shell) ---------- */
struct power {
    int  online;        /* charger plugged in */
    int  charging;      /* status == Charging */
    int  full;          /* status == Full */
    int  capacity;      /* percent */
    int  batt_uv;       /* battery voltage, uV */
    int  batt_ua;       /* battery current, uA (negative = discharging) */
    int  batt_temp;     /* 0.1 degC */
    int  in_uv;         /* charger input voltage, uV */
    int  in_ua;         /* charger input current, uA */
    int  in_ua_max;     /* negotiated input current limit, uA */
    int  usb_temp;      /* 0.1 degC */
    int  charge_full;   /* full charge capacity, uAh */
    char health[16];
};
void logic_power_read(struct power *p);

/* ---------- Volume (ALSA Master, via amixer) ---------- */
int  logic_volume_get(void);            /* 0..100 */
void logic_volume_set(int pct);         /* apply now (blocking ~50 ms) */
void logic_settings_commit(void);       /* persist brightness + volume + autoscreen */

/* ---------- CPU / GPU readouts for the home header ---------- */
void logic_cpu_freqs(int *khz, int n);  /* per cluster, 0 when unknown */
int  logic_gpu_temp(void);              /* 0.1 degC, -1 when unknown */

/* ---------- RID scanner: hand the screen over to rid-ui.service ---------- */
void logic_rid_open(void);

/* ---------- AI: OpenAI-compatible chat, backend is device/ai-chat.py ---------- */
#define AI_BASE_MAX  192
#define AI_KEY_MAX   192
#define AI_MODEL_MAX 96
/* thinking intensity */
enum { AI_EFFORT_OFF, AI_EFFORT_LOW, AI_EFFORT_MED, AI_EFFORT_HIGH };
#define AI_OUT      "/tmp/ai.out"        /* streamed answer text (grown in place) */
#define AI_STATUS   "/tmp/ai.status"     /* "running" / "done" / "error: ..." */
#define AI_PID      "/tmp/ai.pid"

void logic_ai_get_base(char *out, size_t n);
void logic_ai_get_key(char *out, size_t n);
void logic_ai_get_model(char *out, size_t n);
void logic_ai_set_base(const char *v);      /* each persists the settings file */
void logic_ai_set_key(const char *v);
void logic_ai_set_model(const char *v);
int  logic_ai_effort(void);                 /* AI_EFFORT_* */
void logic_ai_set_effort(int e);
int  logic_ai_stream(void);                 /* 1 = stream the answer */
void logic_ai_set_stream(int on);
int  logic_ai_configured(void);             /* base + model at least */
int  logic_ai_ask(const char *prompt);      /* start a request; 1 = started */
int  logic_ai_running(void);                /* backend process still alive */
void logic_ai_stop(void);

/* fetch the model list from the API's /models endpoint (the backend does the HTTP) */
#define AI_MODELS   "/tmp/ai.models"        /* one model id per line */
void logic_ai_fetch_models(void);           /* start the fetch (async) */
int  logic_ai_models(char *buf, size_t n);  /* read the fetched list */
void logic_ai_import_json(void);            /* api.json -> settings file (async) */

#endif
