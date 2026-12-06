#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/extensions/XShm.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
}

static Display *dpy;
static volatile sig_atomic_t stop_flag;
static int xerr_code;
static enum AVPixelFormat hw_fmt = AV_PIX_FMT_NONE;

static void on_term(int s) { (void)s; stop_flag = 1; }

static int xerr_handler(Display *d, XErrorEvent *e) {
    (void)d;
    xerr_code = e->error_code;
    return 0;
}

static int seek_start(AVFormatContext *fc, int si) {
    return avformat_seek_file(fc, si, INT64_MIN, 0, INT64_MAX, 0);
}

static int64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static int64_t ts_to_ns(int64_t ts, AVRational tb) {
    __int128 v = (__int128)ts * tb.num * 1000000000 / tb.den;
    if (v > INT64_MAX) return INT64_MAX;
    if (v < INT64_MIN) return INT64_MIN;
    return (int64_t)v;
}

static void sleep_until(int64_t target) {
    struct timespec t = { target / 1000000000, target % 1000000000 };
    int r;
    while (!stop_flag &&
           (r = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL)) == EINTR) {
    }
    (void)r;
}

static pid_t killold(void) {
    int fd = open("/tmp/mwc.pid", O_RDONLY);
    if (fd < 0) return 0;
    char buf[32];
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = 0;
    long p = strtol(buf, NULL, 10);
    if (p <= 0 || p == getpid()) return 0;
    char path[64];
    snprintf(path, sizeof path, "/proc/%ld/cmdline", p);
    int cfd = open(path, O_RDONLY);
    if (cfd >= 0) {
        char cmd[256];
        ssize_t cn = read(cfd, cmd, sizeof cmd - 1);
        close(cfd);
        if (cn > 0) {
            cmd[cn] = 0;
            if (!strstr(cmd, "mwc")) return 0;
        }
    }
    kill((pid_t)p, SIGTERM);
    return (pid_t)p;
}

static void wait_dead(pid_t p) {
    for (int i = 0; i < 250 && p > 0; i++) {
        if (kill(p, 0) < 0 && errno == ESRCH) return;
        struct timespec ts = { 0, 1000000 };
        nanosleep(&ts, NULL);
    }
}

static void writepid(void) {
    int fd = open("/tmp/mwc.pid", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    char buf[24];
    int l = snprintf(buf, sizeof buf, "%d", (int)getpid());
    ssize_t w = write(fd, buf, l);
    (void)w;
    close(fd);
}

typedef struct {
    Pixmap pm;
    GC gc;
    XImage *im;
    void *data;
    int pitch;
    int shm;
    int shmid;
    XShmSegmentInfo si;
} Surf;

typedef struct {
    Surf surf;
    Window root;
    int dw, dh;
    enum AVPixelFormat dst_fmt;
    Pixmap oldpm;
    Atom atom_a, atom_b;
    AVFormatContext *fc;
    AVCodecContext *cc;
    int si;
    AVRational tbase;
    int64_t interval_ns, dur_ns;
    SwsContext *swc;
    int swc_w, swc_h;
    enum AVPixelFormat swc_fmt;
    AVFrame *sysfr;
    int sys_ready, hw, hw_broken, no_map;
    enum AVPixelFormat sys_fmt;
    int readyfd;
    int shown, fatal;
    int64_t start_ns, loop_base, fallback_ns, first_pts_ns, last_pts_ns;
    long loop_decoded;
} Player;

static enum AVPixelFormat pick_dst_fmt(Visual *v, int depth) {
    unsigned long r = v->red_mask, g = v->green_mask, b = v->blue_mask;
    if (depth >= 24) {
        if (r == 0xff0000 && g == 0xff00 && b == 0xff) return AV_PIX_FMT_BGR0;
        if (r == 0xff && g == 0xff00 && b == 0xff0000) return AV_PIX_FMT_RGB0;
        return AV_PIX_FMT_BGRA;
    }
    if (depth == 16) return b == 0xf800 ? AV_PIX_FMT_BGR565 : AV_PIX_FMT_RGB565;
    if (depth == 15) return AV_PIX_FMT_RGB555;
    return AV_PIX_FMT_BGRA;
}

static void surf_free_shm(Surf *s) {
    if (s->si.shmaddr && s->si.shmaddr != (void *)-1) shmdt(s->si.shmaddr);
    if (s->shmid >= 0) shmctl(s->shmid, IPC_RMID, NULL);
    s->si.shmaddr = NULL;
    s->shmid = -1;
}

static int make_surface(Player *p, Visual *vis, int depth) {
    Surf *s = &p->surf;
    s->shmid = -1;
    if (!getenv("MWC_NO_SHM") && XShmQueryExtension(dpy)) {
        memset(&s->si, 0, sizeof s->si);
        s->im = XShmCreateImage(dpy, vis, depth, ZPixmap, NULL, &s->si, p->dw, p->dh);
        if (s->im) {
            size_t sz = (size_t)s->im->bytes_per_line * p->dh;
            s->shmid = shmget(IPC_PRIVATE, sz, IPC_CREAT | 0600);
            if (s->shmid >= 0) {
                s->si.shmid = s->shmid;
                s->si.shmaddr = (char *)shmat(s->shmid, NULL, 0);
                s->si.readOnly = False;
                if (s->si.shmaddr != (void *)-1) {
                    s->im->data = s->si.shmaddr;
                    xerr_code = 0;
                    if (XShmAttach(dpy, &s->si)) {
                        XSync(dpy, False);
                        if (!xerr_code) {
                            s->pm = XCreatePixmap(dpy, p->root, p->dw, p->dh, depth);
                            s->gc = XCreateGC(dpy, s->pm, 0, NULL);
                            if (s->pm && s->gc) {
                                XShmPutImage(dpy, s->pm, s->gc, s->im, 0, 0, 0, 0,
                                             p->dw, p->dh, False);
                                XSync(dpy, False);
                                if (!xerr_code) {
                                    s->shm = 1;
                                    s->pitch = s->im->bytes_per_line;
                                    s->data = s->im->data;
                                    return 0;
                                }
                            }
                            if (s->pm) XFreePixmap(dpy, s->pm);
                            if (s->gc) XFreeGC(dpy, s->gc);
                        }
                        XShmDetach(dpy, &s->si);
                    }
                }
            }
            surf_free_shm(s);
            XDestroyImage(s->im);
            s->im = NULL;
        }
    }
    void *buf = malloc((size_t)p->dw * p->dh * 4);
    if (!buf) return -1;
    s->im = XCreateImage(dpy, vis, depth, ZPixmap, 0, (char *)buf, p->dw, p->dh, 32, 0);
    if (!s->im) {
        free(buf);
        return -1;
    }
    s->pm = XCreatePixmap(dpy, p->root, p->dw, p->dh, depth);
    if (!s->pm) return -1;
    s->gc = XCreateGC(dpy, s->pm, 0, NULL);
    s->data = s->im->data;
    s->pitch = s->im->bytes_per_line;
    return 0;
}

static void present(Player *p) {
    xerr_code = 0;
    if (p->surf.shm)
        XShmPutImage(dpy, p->surf.pm, p->surf.gc, p->surf.im, 0, 0, 0, 0,
                     p->dw, p->dh, False);
    else
        XPutImage(dpy, p->surf.pm, p->surf.gc, p->surf.im, 0, 0, 0, 0, p->dw, p->dh);
    Pixmap pm = p->surf.pm;
    XChangeProperty(dpy, p->root, p->atom_a, XA_PIXMAP, 32, PropModeReplace,
                    (unsigned char *)&pm, 1);
    XChangeProperty(dpy, p->root, p->atom_b, XA_PIXMAP, 32, PropModeReplace,
                    (unsigned char *)&pm, 1);
    XSetWindowBackgroundPixmap(dpy, p->root, p->surf.pm);
    XClearWindow(dpy, p->root);
    XSync(dpy, False);
    if (xerr_code) p->fatal = 1;
}

static int packed_eq(enum AVPixelFormat sf, enum AVPixelFormat df) {
    if (sf == df) return 1;
    if (df == AV_PIX_FMT_BGR0 && sf == AV_PIX_FMT_BGRA) return 1;
    if (df == AV_PIX_FMT_RGB0 && sf == AV_PIX_FMT_RGBA) return 1;
    return 0;
}

static void convert(Player *p, AVFrame *s) {
    Surf *sf = &p->surf;
    if (s->width == p->dw && s->height == p->dh &&
        packed_eq((enum AVPixelFormat)s->format, p->dst_fmt)) {
        const AVPixFmtDescriptor *d = av_pix_fmt_desc_get((enum AVPixelFormat)s->format);
        size_t row = (size_t)p->dw * d->comp[0].step;
        if (s->linesize[0] == sf->pitch)
            memcpy(sf->data, s->data[0], (size_t)sf->pitch * p->dh);
        else
            for (int y = 0; y < p->dh; y++)
                memcpy((char *)sf->data + (size_t)y * sf->pitch,
                       s->data[0] + (size_t)y * s->linesize[0], row);
        return;
    }
    if (!p->swc || p->swc_w != s->width || p->swc_h != s->height ||
        p->swc_fmt != s->format) {
        p->swc = sws_getCachedContext(p->swc, s->width, s->height,
                                      (enum AVPixelFormat)s->format,
                                      p->dw, p->dh, p->dst_fmt, SWS_FAST_BILINEAR,
                                      0, 0, 0);
        p->swc_w = s->width;
        p->swc_h = s->height;
        p->swc_fmt = (enum AVPixelFormat)s->format;
    }
    uint8_t *dst[4] = { (uint8_t *)sf->data, NULL, NULL, NULL };
    int ls[4] = { sf->pitch, 0, 0, 0 };
    sws_scale(p->swc, (const uint8_t *const *)s->data, s->linesize, 0, s->height,
              dst, ls);
}

static enum AVPixelFormat pick_hw_fmt(AVCodecContext *c,
                                      const enum AVPixelFormat *f) {
    (void)c;
    for (int i = 0; f[i] != AV_PIX_FMT_NONE; i++)
        if (f[i] == hw_fmt) return hw_fmt;
    return f[0];
}

static int try_hw(AVCodecContext *cc, const AVCodec *codec) {
    hw_fmt = AV_PIX_FMT_NONE;
    for (int i = 0;; i++) {
        const AVCodecHWConfig *c = avcodec_get_hw_config(codec, i);
        if (!c) break;
        if (c->device_type == AV_HWDEVICE_TYPE_VAAPI &&
            (c->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) {
            hw_fmt = c->pix_fmt;
            break;
        }
    }
    if (hw_fmt == AV_PIX_FMT_NONE) return 0;
    AVBufferRef *dev = NULL;
    if (av_hwdevice_ctx_create(&dev, AV_HWDEVICE_TYPE_VAAPI, "/dev/dri/renderD128",
                               NULL, 0) < 0 &&
        av_hwdevice_ctx_create(&dev, AV_HWDEVICE_TYPE_VAAPI, NULL, NULL, 0) < 0)
        return 0;
    cc->hw_device_ctx = dev;
    cc->get_format = pick_hw_fmt;
    return 1;
}

static AVCodecContext *open_cc(const AVCodec *codec, AVCodecParameters *par,
                               int want_hw, int *is_hw) {
    *is_hw = 0;
    AVCodecContext *cc = avcodec_alloc_context3(codec);
    if (!cc) return NULL;
    if (avcodec_parameters_to_context(cc, par) < 0) {
        avcodec_free_context(&cc);
        return NULL;
    }
    int hw = want_hw ? try_hw(cc, codec) : 0;
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    cc->thread_count = (int)(n < 1 ? 1 : n > 8 ? 8 : n);
    if (avcodec_open2(cc, codec, NULL) < 0) {
        if (!hw) {
            avcodec_free_context(&cc);
            return NULL;
        }
        av_buffer_unref(&cc->hw_device_ctx);
        cc->hw_device_ctx = NULL;
        cc->get_format = NULL;
        hw_fmt = AV_PIX_FMT_NONE;
        if (avcodec_open2(cc, codec, NULL) < 0) {
            avcodec_free_context(&cc);
            return NULL;
        }
    } else if (hw) {
        *is_hw = 1;
    }
    return cc;
}

static int hw_to_sys(Player *p, AVFrame *src) {
    AVFrame *d = p->sysfr;
    static const enum AVPixelFormat cand[] = { AV_PIX_FMT_NV12, AV_PIX_FMT_P010,
                                               AV_PIX_FMT_BGR0 };
    if (p->sys_ready && (d->width != src->width || d->height != src->height))
        p->sys_ready = 0;
    if (!p->sys_ready) {
        for (size_t i = 0; i < sizeof cand / sizeof *cand; i++) {
            av_frame_unref(d);
            d->format = cand[i];
            d->width = src->width;
            d->height = src->height;
            if (av_frame_get_buffer(d, 32) < 0) continue;
            if (av_hwframe_transfer_data(d, src, 0) < 0) {
                av_frame_unref(d);
                continue;
            }
            p->sys_fmt = cand[i];
            p->sys_ready = 1;
            return 0;
        }
        return -1;
    }
    if (av_hwframe_transfer_data(d, src, 0) >= 0) return 0;
    av_frame_unref(d);
    d->format = p->sys_fmt;
    d->width = src->width;
    d->height = src->height;
    if (av_frame_get_buffer(d, 32) < 0) return -1;
    return av_hwframe_transfer_data(d, src, 0);
}

static Pixmap get_old_pm(Player *p, Atom a) {
    Atom actual = None;
    int fmt = 0;
    unsigned long nun = 0, remain = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, p->root, a, 0, 1, False, XA_PIXMAP,
                           &actual, &fmt, &nun, &remain, &data) != Success ||
        !data || nun == 0 || actual != XA_PIXMAP) {
        if (data) XFree(data);
        return 0;
    }
    unsigned long v = 0;
    memcpy(&v, data, 4);
    XFree(data);
    return (Pixmap)v;
}

static void notify_ready(Player *p) {
    if (p->readyfd >= 0) {
        ssize_t w = write(p->readyfd, "1", 1);
        (void)w;
        close(p->readyfd);
        p->readyfd = -1;
    }
}

static void handle_frame(Player *p, AVFrame *fr) {
    int64_t pts_ns;
    if (fr->best_effort_timestamp == AV_NOPTS_VALUE) {
        pts_ns = p->fallback_ns;
        p->fallback_ns += p->interval_ns;
    } else {
        pts_ns = ts_to_ns(fr->best_effort_timestamp, p->tbase);
    }
    if (p->loop_decoded == 0) p->first_pts_ns = pts_ns;
    p->last_pts_ns = pts_ns;
    p->loop_decoded++;
    if (p->fatal || stop_flag) return;

    if (p->shown > 0) {
        int64_t target = p->start_ns + p->loop_base + pts_ns;
        int64_t now = now_ns();
        if (now > target + p->interval_ns) return;
        if (target > now) sleep_until(target);
        if (p->fatal || stop_flag) return;
    }

    AVFrame *src = fr;
    int mapped = 0;
    if (p->hw && fr->format == hw_fmt) {
        if (!p->no_map) {
            AVFrame *mf = p->sysfr;
            mf->format = AV_PIX_FMT_NV12;
            if (av_hwframe_map(mf, fr, 0) < 0) {
                av_frame_unref(mf);
                mf->format = AV_PIX_FMT_P010;
                if (av_hwframe_map(mf, fr, 0) < 0) {
                    av_frame_unref(mf);
                    p->no_map = 1;
                }
            }
            if (!p->no_map) {
                src = mf;
                mapped = 1;
            }
        }
        if (!mapped) {
            int xr = hw_to_sys(p, fr);
            if (xr < 0) {
                p->hw_broken = 1;
                return;
            }
            src = p->sysfr;
        }
    }

    convert(p, src);
    if (mapped) av_frame_unref(p->sysfr);
    if (p->shown == 0) {
        Pixmap pm = p->surf.pm;
        present(p);
        pid_t old = killold();
        if (old) {
            wait_dead(old);
            present(p);
        }
        writepid();
        notify_ready(p);
        if (p->oldpm && p->oldpm != pm) {
            xerr_code = 0;
            XFreePixmap(dpy, p->oldpm);
            XSync(dpy, False);
            xerr_code = 0;
            p->oldpm = 0;
        }
        p->start_ns = now_ns() - pts_ns;
    } else {
        present(p);
    }
    p->shown++;
}

static void pump(Player *p, AVFrame *fr) {
    while (!stop_flag && !p->fatal && !p->hw_broken) {
        if (avcodec_receive_frame(p->cc, fr) != 0) return;
        handle_frame(p, fr);
        av_frame_unref(fr);
    }
}

static int finish(Player *p, int still) {
    if (p->fatal) _exit(1);
    if (still) XSetCloseDownMode(dpy, RetainPermanent);
    if (p->surf.shm) {
        XShmDetach(dpy, &p->surf.si);
        XSync(dpy, False);
        shmctl(p->surf.si.shmid, IPC_RMID, NULL);
        shmdt(p->surf.si.shmaddr);
    }
    XCloseDisplay(dpy);
    return 0;
}

static int daemon_main(const char *path) {
    prctl(PR_SET_NAME, "mwc", 0, 0, 0);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    setsid();
    int nfd = open("/dev/null", O_RDWR);
    if (nfd >= 0) {
        dup2(nfd, 0);
        dup2(nfd, 1);
        dup2(nfd, 2);
        if (nfd > 2) close(nfd);
    }

    Player p;
    memset(&p, 0, sizeof p);
    p.no_map = getenv("MWC_NO_MAP") != NULL;
    const char *r = getenv("MWC_READY_FD");
    p.readyfd = r ? atoi(r) : -1;
    if (p.readyfd >= 0 && p.readyfd < 3) p.readyfd = -1;

    dpy = XOpenDisplay(NULL);
    if (!dpy) return 1;
    XSetErrorHandler(xerr_handler);
    int scr = DefaultScreen(dpy);
    p.root = RootWindow(dpy, scr);
    p.dw = DisplayWidth(dpy, scr);
    p.dh = DisplayHeight(dpy, scr);
    int depth = DefaultDepth(dpy, scr);
    p.dst_fmt = pick_dst_fmt(DefaultVisual(dpy, scr), depth);
    if (make_surface(&p, DefaultVisual(dpy, scr), depth) < 0) return 1;
    p.atom_a = XInternAtom(dpy, "_XROOTPMAP_ID", False);
    p.atom_b = XInternAtom(dpy, "ESETROOT_PMAP_ID", False);
    p.oldpm = get_old_pm(&p, p.atom_a);

    av_log_set_level(AV_LOG_QUIET);
    AVFormatContext *fc = NULL;
    AVDictionary *o = NULL;
    av_dict_set(&o, "probesize", "256k", 0);
    av_dict_set(&o, "analyzeduration", "100000", 0);
    if (avformat_open_input(&fc, path, NULL, &o) < 0) {
        av_dict_free(&o);
        return 1;
    }
    av_dict_free(&o);
    if (avformat_find_stream_info(fc, NULL) < 0) return 1;
    int si = av_find_best_stream(fc, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (si < 0) return 1;
    p.fc = fc;
    p.si = si;
    AVStream *st = fc->streams[si];
    p.tbase = st->time_base;
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) return 1;
    p.cc = open_cc(codec, st->codecpar, 1, &p.hw);
    if (!p.cc) return 1;

    AVRational fr = st->avg_frame_rate;
    if (fr.num <= 0 || fr.den <= 0) fr = st->r_frame_rate;
    double fps = (fr.num > 0 && fr.den > 0) ? av_q2d(fr) : 0;
    p.interval_ns = (fps > 0 && fps <= 1000)
                        ? (int64_t)(1000000000.0 / fps)
                        : 40000000;
    p.dur_ns = st->duration > 0 ? ts_to_ns(st->duration, st->time_base) : 0;

    p.sysfr = av_frame_alloc();
    AVFrame *fr2 = av_frame_alloc();
    AVPacket *pkt = av_packet_alloc();
    if (!p.sysfr || !fr2 || !pkt) return 1;

    for (;;) {
        while (!stop_flag && !p.fatal && !p.hw_broken) {
            int r = av_read_frame(fc, pkt);
            if (r < 0) {
                avcodec_send_packet(p.cc, NULL);
                pump(&p, fr2);
                break;
            }
            if (pkt->stream_index != si) {
                av_packet_unref(pkt);
                continue;
            }
            r = avcodec_send_packet(p.cc, pkt);
            if (r == AVERROR(EAGAIN)) {
                pump(&p, fr2);
                r = avcodec_send_packet(p.cc, pkt);
            }
            av_packet_unref(pkt);
            pump(&p, fr2);
        }
        if (p.fatal) return finish(&p, 0);
        if (stop_flag) return finish(&p, 0);
        if (p.hw_broken) {
            avcodec_free_context(&p.cc);
            p.cc = open_cc(codec, st->codecpar, 0, &p.hw);
            if (!p.cc) return 1;
            if (p.swc) {
                sws_freeContext(p.swc);
                p.swc = NULL;
            }
            av_frame_unref(p.sysfr);
            p.sys_ready = 0;
            p.hw_broken = 0;
            p.shown = 0;
            p.loop_decoded = 0;
            p.loop_base = 0;
            p.start_ns = 0;
            p.fallback_ns = 0;
            seek_start(fc, si);
            avcodec_flush_buffers(p.cc);
            continue;
        }
        if (p.loop_decoded <= 1) {
            if (p.shown == 0) return 1;
            return finish(&p, 1);
        }
        int64_t dur = p.dur_ns > 0 ? p.dur_ns
                                  : (p.last_pts_ns - p.first_pts_ns + p.interval_ns);
        if (dur <= 0) dur = p.interval_ns;
        p.loop_base += dur;
        if (seek_start(fc, si) < 0) {
            finish(&p, 0);
            return 1;
        }
        avcodec_flush_buffers(p.cc);
        p.loop_decoded = 0;
        p.fallback_ns = 0;
    }
}

static int spawn(char **argv) {
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return 1;
    pid_t pid = fork();
    if (pid < 0) return 1;
    if (pid == 0) {
        close(fds[0]);
        int wf = fds[1];
        if (wf < 3) {
            int n = fcntl(wf, F_DUPFD, 3);
            if (n >= 0) {
                close(wf);
                wf = n;
            }
        }
        fcntl(wf, F_SETFD, 0);
        char num[16];
        snprintf(num, sizeof num, "%d", wf);
        setenv("MWC_READY_FD", num, 1);
        setenv("MWC_DAEMON", "1", 1);
        execl("/proc/self/exe", argv[0], argv[1], (char *)0);
        _exit(127);
    }
    close(fds[1]);
    char c;
    ssize_t n;
    do n = read(fds[0], &c, 1); while (n < 0 && errno == EINTR);
    close(fds[0]);
    if (n == 1) return 0;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

int main(int argc, char **argv) {
    if (argc < 2) return 1;
    if (getenv("MWC_DAEMON")) return daemon_main(argv[1]);
    return spawn(argv);
}
