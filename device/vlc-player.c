/* StoryCam libVLC headless frame bridge.
 *
 * The desktop UI expects a raw frame stream, so VLC uses the vmem video
 * callbacks and writes exactly width*height*4 bytes per frame to stdout.
 * Audio goes through VLC's PulseAudio output. This process is deliberately
 * isolated: a codec/driver crash cannot take the Wayland desktop down, and
 * storycam-player.sh falls back to the old GStreamer path on any failure.
 *
 * Build: scripts/build-vlc-player.ps1
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vlc/vlc.h>

static volatile sig_atomic_t stopped;
static int frame_w = 712, frame_h = 400;
static int audio_only, still_image;
static uint8_t *frame;
static size_t frame_bytes;
static unsigned long frames;
static libvlc_media_player_t *mp;
static int control_fd = -1;

static void on_signal(int sig) { (void)sig; stopped = 1; if (mp) libvlc_media_player_stop(mp); }
static void write_all(int fd, const void *data, size_t len) {
    const uint8_t *p = data;
    while (len && !stopped) {
        ssize_t n = write(fd, p, len);
        if (n > 0) { p += n; len -= (size_t)n; continue; }
        if (n < 0 && (errno == EINTR)) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) { usleep(1000); continue; }
        stopped = 1;
    }
}
static void *lock_cb(void *opaque, void **planes) {
    (void)opaque;
    planes[0] = frame;
    return frame;
}
static void unlock_cb(void *opaque, void *picture, void *const *planes) {
    (void)opaque; (void)picture; (void)planes;
}
static void display_cb(void *opaque, void *picture) {
    (void)opaque; (void)picture;
    if (!frame || stopped) return;
    write_all(STDOUT_FILENO, frame, frame_bytes);
    frames++;
    if (still_image) stopped = 1;
}
static void log_cb(void *data, int level, const libvlc_log_t *ctx, const char *fmt, va_list args) {
    (void)data; (void)level; (void)ctx; vfprintf(stderr, fmt, args); fputc('\n', stderr);
}
static void event_cb(const libvlc_event_t *event, void *opaque) {
    (void)opaque;
    if (event->type == libvlc_MediaPlayerEndReached)
        fprintf(stderr, "SC_VLC end frames=%lu\n", frames);
    else if (event->type == libvlc_MediaPlayerEncounteredError)
        fprintf(stderr, "SC_VLC error frames=%lu\n", frames);
    else if (event->type == libvlc_MediaPlayerStopped)
        fprintf(stderr, "SC_VLC stopped frames=%lu\n", frames);
}

int main(int argc, char **argv) {
    const char *file = NULL, *chroma = "BGRA", *control = NULL;
    double start = 0.0;
    int volume = -1;
    for (int i = 1; i < argc; i++) {
        if (!argv[i][0]) continue;
        if (!strcmp(argv[i], "--file") && i + 1 < argc) file = argv[++i];
        else if (!strcmp(argv[i], "--width") && i + 1 < argc) frame_w = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--height") && i + 1 < argc) frame_h = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--format") && i + 1 < argc) chroma = argv[++i];
        else if (!strcmp(argv[i], "--start") && i + 1 < argc) start = atof(argv[++i]);
        else if (!strcmp(argv[i], "--volume") && i + 1 < argc) volume = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--audio")) audio_only = 1;
        else if (!strcmp(argv[i], "--still")) still_image = 1;
        else if (!strcmp(argv[i], "--control") && i + 1 < argc) control = argv[++i];
        else { fprintf(stderr, "invalid argument %s\n", argv[i]); return 2; }
    }
    if (!file || frame_w < 16 || frame_h < 16 || frame_w > 4096 || frame_h > 4096) {
        fprintf(stderr, "usage: --file FILE [--width N --height N --format BGRA|RGBA] [--start S] [--audio] [--still]\n");
        return 2;
    }
    frame_bytes = (size_t)frame_w * (size_t)frame_h * 4;
    if (!audio_only) {
        frame = calloc(1, frame_bytes);
        if (!frame) return 3;
    }
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    const char *args[] = {
        "--verbose=2", "--no-video-title-show", "--no-xlib", "--no-osd", "--no-spu",
        audio_only ? "--no-video" : "--vout=vmem", "--aout=pulse", "--drop-late-frames", "--skip-frames",
        "--avcodec-hw=any", "--no-video-on-top", NULL
    };
    libvlc_instance_t *vlc = libvlc_new((int)(sizeof args / sizeof args[0]) - 1, args);
    if (!vlc) { fprintf(stderr, "SC_VLC_ERROR libvlc_new\n"); return 4; }
    libvlc_log_set(vlc, log_cb, NULL);
    libvlc_media_t *media = libvlc_media_new_path(vlc, file);
    if (!media) { fprintf(stderr, "SC_VLC_ERROR media_new\n"); libvlc_release(vlc); return 5; }
    mp = libvlc_media_player_new_from_media(media);
    libvlc_media_release(media);
    if (!mp) { fprintf(stderr, "SC_VLC_ERROR player_new\n"); libvlc_release(vlc); return 6; }
    libvlc_event_manager_t *em = libvlc_media_player_event_manager(mp);
    libvlc_event_attach(em, libvlc_MediaPlayerEndReached, event_cb, NULL);
    libvlc_event_attach(em, libvlc_MediaPlayerEncounteredError, event_cb, NULL);
    libvlc_event_attach(em, libvlc_MediaPlayerStopped, event_cb, NULL);
    if (!audio_only) {
        /* The vmem callbacks are ignored until after the first frame arrives. */
        libvlc_video_set_callbacks(mp, lock_cb, unlock_cb, display_cb, NULL);
        libvlc_video_set_format(mp, chroma, frame_w, frame_h, frame_w * 4);
    }
    if (volume >= 0) libvlc_audio_set_volume(mp, volume);
    if (control) control_fd = open(control, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (start > 0.0) libvlc_media_player_set_time(mp, (libvlc_time_t)(start * 1000.0));
    fprintf(stderr, "SC_VLC start %dx%d %s\n", frame_w, frame_h, audio_only ? "audio" : chroma);
    int rc = libvlc_media_player_play(mp);
    if (rc) { fprintf(stderr, "SC_VLC_ERROR play rc=%d\n", rc); libvlc_media_player_release(mp); libvlc_release(vlc); return 7; }
    for (int i = 0; i < 12000 && !stopped; i++) usleep(100000);
    if (!stopped) fprintf(stderr, "SC_VLC timeout frames=%lu\n", frames);
    libvlc_media_player_stop(mp);
    libvlc_media_player_release(mp);
    libvlc_release(vlc);
    free(frame);
    fprintf(stderr, "SC_VLC exit frames=%lu\n", frames);
    return stopped && frames == 0 ? 8 : 0;
}
