// xserver.c — X11 server mini in-process untuk CK2Droid (M3.3).
// Tujuan: memberi guest (ck2 + SDL2 statis + libX11 glibc emulasi) sebuah
// display ":0" supaya SDL x11 video driver bisa init dan membuat window.
// Framebuffer software (XRGB8888) diekspos ke app lewat xs_frame_*.
//
// Protokol: cukup untuk SDL2 x11 driver (window, event, property, GC,
// PutImage/GetImage/CopyArea/PolyFillRectangle, colormap, cursor, keyboard).
// Ekstensi: hanya BIG-REQUESTS. (RANDR/XInput2/XFixes/Xkb/SHM tidak
// diiklankan → SDL otomatis pakai fallback-nya masing-masing.)

#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <stdarg.h>

#define XS_DEFAULT_W 1280
#define XS_DEFAULT_H 720
#define XS_MAX_CLIENTS 4
#define XS_MAX_WINS 32
#define XS_MAX_PIXMAPS 64
#define XS_MAX_GCS 64
#define XS_MAX_ATOMS 512
#define XS_MAX_PROPS 256
#define XS_MAX_CURSORS 64
#define XS_MAX_COLORMAPS 32

static int xs_log_on = 1;
static int xs_log_fd = -1;
static void xs_log_printf(const char *fmt, ...)
{
    char b[512];
    int n = snprintf(b, sizeof(b), "[XS] ");
    va_list ap; va_start(ap, fmt);
    int m = vsnprintf(b + n, sizeof(b) - (size_t)n - 1, fmt, ap);
    va_end(ap);
    if (m < 0) return;
    n += m;
    if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
    b[n++] = '\n';
    fwrite(b, 1, (size_t)n, stderr);
    if (xs_log_fd >= 0) { ssize_t w = write(xs_log_fd, b, (size_t)n); (void)w; }
}
#define XLOG(...) do { if (xs_log_on) xs_log_printf(__VA_ARGS__); } while (0)

/* ─────────────────────────── util buffer ─────────────────────────── */
typedef struct {
    uint8_t *d;
    uint32_t len, cap;
} Buf;

static void buf_reserve(Buf *b, uint32_t extra)
{
    if (b->len + extra <= b->cap) return;
    uint32_t nc = b->cap ? b->cap * 2 : 4096;
    while (nc < b->len + extra) nc *= 2;
    b->d = (uint8_t *)realloc(b->d, nc);
    b->cap = nc;
}
static void buf_put(Buf *b, const void *p, uint32_t n)
{
    buf_reserve(b, n);
    memcpy(b->d + b->len, p, n);
    b->len += n;
}
static void buf_u8(Buf *b, uint8_t v) { buf_put(b, &v, 1); }
static void put16(uint8_t *p, uint16_t v);
static void put32(uint8_t *p, uint32_t v);
static void buf_u16(Buf *b, uint16_t v)
{
    uint8_t t[2];
    put16(t, v);
    buf_put(b, t, 2);
}
static void buf_u32(Buf *b, uint32_t v)
{
    uint8_t t[4];
    put32(t, v);
    buf_put(b, t, 4);
}
static void buf_pad(Buf *b, int n) { while (n-- > 0) buf_u8(b, 0); }
static void buf_align4(Buf *b) { while (b->len & 3) buf_u8(b, 0); }

/* X11: byte order ditentukan klien saat setup ('l' = LSBFirst, 'B' = MSBFirst).
   Semua request/reply/event memakai byte order koneksi. */
static int g_lsb = 1;

static uint16_t be16(const uint8_t *p)
{
    return g_lsb ? (uint16_t)(p[0] | (p[1] << 8)) : (uint16_t)((p[0] << 8) | p[1]);
}
static uint32_t be32(const uint8_t *p)
{
    if (g_lsb) return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void put16(uint8_t *p, uint16_t v)
{
    if (g_lsb) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
    else { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
}
static void put32(uint8_t *p, uint32_t v)
{
    if (g_lsb) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
    else { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
}

/* ─────────────────────────── state ─────────────────────────── */
typedef struct {
    int used;
    uint32_t id;
    int client;
    int is_root;
    int x, y, w, h, bw;
    int depth;
    uint32_t visual;
    int mapped;
    int override_redirect;
    int bg_pixmap;   /* -1 = None */
    uint32_t bg_pixel;
    uint32_t event_mask;
    int have_class;
    char res_name[64], res_class[64];
    uint8_t *fb;     /* hanya untuk pixmap */
    int is_pixmap;
} Win;

typedef struct {
    int used;
    uint32_t id;
    uint32_t fg, bg;
    uint8_t depth;
} Gc;

typedef struct {
    int used;
    uint32_t window, property, type;
    int format;
    uint8_t *data;
    uint32_t nbytes;
} Prop;

typedef struct {
    int fd;
    int used;
    uint8_t *in;
    uint32_t in_len, in_cap;
    Buf out;
    uint32_t id_base, id_mask;
    uint16_t seq;
    int lsb;
    int grab_ptr, grab_kbd;
    int dead;
} Client;

static struct {
    int lfd_tcp, lfd_unix;
    int running;
    pthread_t thr;
    pthread_mutex_t lock;
    uint8_t *fb;
    int w, h, stride;
    int frame_seq;
    int frame_dirty;
    int client_ready;
    Client cl[XS_MAX_CLIENTS];
    Win wins[XS_MAX_WINS];
    Gc gcs[XS_MAX_GCS];
    Prop props[XS_MAX_PROPS];
    char *atoms[XS_MAX_ATOMS];
    int natoms;
    uint32_t curid;
    int pointer_x, pointer_y;
    uint32_t root, root_cmap;
    uint32_t visual_id;
    int depth;
    volatile unsigned long req_count;      /* total request diproses (statistik) */
    volatile unsigned long cli_total;      /* total klien yang pernah diterima */
    volatile unsigned long op_count[256];  /* frekuensi tiap opcode */
    volatile unsigned long ev_sent;        /* total event terkirim */
} S;

/* atom predefinisi (1..68) */
static const char *const k_predef_atoms[] = {
    "PRIMARY", "SECONDARY", "ARC", "ATOM", "BITMAP", "CARDINAL", "COLORMAP", "CURSOR",
    "CUT_BUFFER0", "CUT_BUFFER1", "CUT_BUFFER2", "CUT_BUFFER3", "CUT_BUFFER4",
    "CUT_BUFFER5", "CUT_BUFFER6", "CUT_BUFFER7", "DRAWABLE", "FONT", "INTEGER", "PIXMAP",
    "POINT", "RECTANGLE", "RESOURCE_MANAGER", "RGB_COLOR_MAP", "RGB_BEST_MAP",
    "RGB_BLUE_MAP", "RGB_DEFAULT_MAP", "RGB_GRAY_MAP", "RGB_GREEN_MAP", "RGB_RED_MAP",
    "STRING", "VISUALID", "WINDOW", "WM_COMMAND", "WM_HINTS", "WM_CLIENT_MACHINE",
    "WM_ICON_NAME", "", "WM_NAME", "WM_NORMAL_HINTS", "WM_SIZE_HINTS", "WM_ZOOM_HINTS",
    "MIN_SPACE", "NORM_SPACE", "MAX_SPACE", "END_SPACE", "SUPERSCRIPT_X", "SUPERSCRIPT_Y",
    "SUBSCRIPT_X", "SUBSCRIPT_Y", "UNDERLINE_POSITION", "UNDERLINE_THICKNESS",
    "STRIKEOUT_ASCENT", "STRIKEOUT_DESCENT", "ITALIC_ANGLE", "X_HEIGHT", "QUAD_WIDTH",
    "WEIGHT", "POINT_SIZE", "RESOLUTION", "COPYRIGHT", "NOTICE", "FONT", "FAMILY_NAME",
    "FULL_NAME", "CAP_HEIGHT", "WM_CLASS", "WM_TRANSIENT_FOR"
};

static uint32_t atom_intern(const char *name, int only_if_exists, int *ok)
{
    for (int i = 1; i <= S.natoms; i++) {
        if (S.atoms[i] && strcmp(S.atoms[i], name) == 0) { *ok = 1; return (uint32_t)i; }
    }
    if (only_if_exists) { *ok = 1; return 0; }
    if (S.natoms + 1 >= XS_MAX_ATOMS) { *ok = 0; return 0; }
    S.atoms[++S.natoms] = strdup(name);
    *ok = 1;
    return (uint32_t)S.natoms;
}
static const char *atom_name(uint32_t a)
{
    if (a == 0 || (int)a > S.natoms || !S.atoms[a]) return NULL;
    return S.atoms[a];
}

static Win *win_find(uint32_t id)
{
    for (int i = 0; i < XS_MAX_WINS; i++)
        if (S.wins[i].used && S.wins[i].id == id) return &S.wins[i];
    return NULL;
}
static Win *win_alloc(void)
{
    for (int i = 0; i < XS_MAX_WINS; i++)
        if (!S.wins[i].used) { memset(&S.wins[i], 0, sizeof(Win)); S.wins[i].used = 1; S.wins[i].bg_pixmap = -1; S.wins[i].visual = S.visual_id; return &S.wins[i]; }
    return NULL;
}
static Gc *gc_find(uint32_t id)
{
    for (int i = 0; i < XS_MAX_GCS; i++)
        if (S.gcs[i].used && S.gcs[i].id == id) return &S.gcs[i];
    return NULL;
}

/* ─────────────────────────── kirim balasan/event ─────────────────────────── */
static void c_flush(Client *c)
{
    uint32_t off = 0;
    while (off < c->out.len) {
        ssize_t n = send(c->fd, c->out.d + off, c->out.len - off, MSG_NOSIGNAL);
        if (n <= 0) { if (getenv("XS_TRACE")) XLOG("send err: %s", strerror(errno)); c->dead = 1; break; }
        off += (uint32_t)n;
    }
    if (getenv("XS_TRACE")) XLOG("flushed %u bytes (of %u)", off, c->out.len);
    c->out.len = 0;
}

static void send_event(Client *c, const uint8_t *ev32)
{
    if (!c || c->dead) return;
    buf_put(&c->out, ev32, 32);
    c_flush(c);
}

static Client *client_by_index(int i) { return (i >= 0 && i < XS_MAX_CLIENTS && S.cl[i].used) ? &S.cl[i] : NULL; }

static void ev_base(uint8_t *e, uint8_t type, Client *c)
{
    memset(e, 0, 32);
    e[0] = type;
    put16(e + 2, c->seq);
}
static void ev_map_notify(Client *c, Win *w)
{
    uint8_t e[32];
    ev_base(e, 19, c);
    put32(e + 4, w->id); put32(e + 8, w->id);
    e[12] = (uint8_t)w->override_redirect;
    send_event(c, e);
}
static void ev_unmap_notify(Client *c, Win *w)
{
    uint8_t e[32];
    ev_base(e, 18, c);
    put32(e + 4, w->id); put32(e + 8, w->id);
    send_event(c, e);
}
static void ev_destroy_notify(Client *c, uint32_t id)
{
    uint8_t e[32];
    ev_base(e, 17, c);
    put32(e + 4, id); put32(e + 8, id);
    send_event(c, e);
}
static void ev_configure_notify(Client *c, Win *w)
{
    uint8_t e[32];
    ev_base(e, 22, c);
    put32(e + 4, w->is_root ? w->id : S.root);
    put32(e + 8, w->id);
    put16(e + 16, (uint16_t)w->x);
    put16(e + 18, (uint16_t)w->y);
    put16(e + 20, (uint16_t)w->w);
    put16(e + 22, (uint16_t)w->h);
    put16(e + 24, (uint16_t)w->bw);
    e[26] = (uint8_t)w->override_redirect;
    send_event(c, e);
}
static void ev_expose(Client *c, Win *w, int x, int y, int ww, int wh)
{
    uint8_t e[32];
    ev_base(e, 12, c);
    put32(e + 4, w->id);
    put16(e + 8, (uint16_t)x);
    put16(e + 10, (uint16_t)y);
    put16(e + 12, (uint16_t)ww);
    put16(e + 14, (uint16_t)wh);
    send_event(c, e);
}
static void ev_property_notify(Client *c, Win *w, uint32_t atom)
{
    uint8_t e[32];
    ev_base(e, 28, c);
    put32(e + 4, w->id);
    put32(e + 8, atom);
    e[12] = 0;
    send_event(c, e);
}

static void send_error(Client *c, uint8_t code, uint32_t bad, uint16_t minor, uint8_t major)
{
    if (!c || c->dead) return;
    uint8_t e[32];
    memset(e, 0, sizeof(e));
    e[0] = 0; e[1] = code;
    put16(e + 2, c->seq);
    put32(e + 4, bad);
    put16(e + 8, minor);
    e[10] = major;
    XLOG("send_error code=%u major=%u", code, major);
    send_event(c, e);
}

/* reply helpers: setiap reply ditulis ke Buf lokal lalu di-patch panjangnya */
#define RSTART(c, b, d1) do { (b)->len = 0; buf_u8((b), 1); buf_u8((b), (d1)); buf_u16((b), (c)->seq); buf_u32((b), 0); } while (0)
#define RFINISH(c, b) do { buf_align4(b); while ((b)->len < 32) buf_u8((b), 0); uint32_t _n = ((b)->len - 32) / 4; put32((b)->d + 4, _n); buf_put(&(c)->out, (b)->d, (b)->len); c_flush(c); } while (0)
/* ─────────────────────────── helpers gambar ─────────────────────────── */
static void fb_fill_rect(int x, int y, int w, int h, uint32_t rgb)
{
    uint32_t p = 0xFF000000u | (rgb & 0xFFFFFF);
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > S.w) w = S.w - x;
    if (y + h > S.h) h = S.h - y;
    if (w <= 0 || h <= 0) return;
    for (int j = y; j < y + h; j++) {
        uint32_t *row = (uint32_t *)(S.fb + (size_t)j * S.stride) + x;
        for (int i = 0; i < w; i++) row[i] = p;
    }
    S.frame_dirty = 1;
    S.frame_seq++;
}

static uint32_t gc_fg(Client *c, uint32_t gcid)
{
    Gc *g = gc_find(gcid);
    return g ? (g->fg & 0xFFFFFF) : 0;
}

/* koordinat window → layar (tanpa hirarki; window anak dari root) */
static void win_to_screen(Win *w, int *sx, int *sy)
{
    if (!w || w->is_root) { *sx = 0; *sy = 0; return; }
    *sx = w->x;
    *sy = w->y;
}

static void props_clear(uint32_t window)
{
    for (int i = 0; i < XS_MAX_PROPS; i++) {
        if (S.props[i].used && S.props[i].window == window) {
            free(S.props[i].data);
            S.props[i].used = 0;
        }
    }
}

static void window_destroy(Win *w)
{
    if (!w || w->is_root) return;
    props_clear(w->id);
    free(w->fb);
    w->fb = NULL;
    w->used = 0;
}

/* ─────────────────────────── handler request ─────────────────────────── */
static void handle_request(Client *c, const uint8_t *r, uint32_t words)
{
    g_lsb = c->lsb;
    c->seq++;   /* nomor urut request (dipakai reply/event/error) */
    const uint8_t op = r[0];
    const uint8_t d1 = r[1];
    S.req_count++;
    S.op_count[op]++;
    if (getenv("XS_TRACE")) XLOG("op=%u d1=%u words=%u", op, d1, words);
    Buf b;
    memset(&b, 0, sizeof(b));

    switch (op) {
    case 1: { /* CreateWindow */
        if (words < 8) break;
        uint32_t wid = be32(r + 4), parent = be32(r + 8);
        int x = (int16_t)be16(r + 12), y = (int16_t)be16(r + 14);
        int w = be16(r + 16), h = be16(r + 18), bw = be16(r + 20);
        int cls = be16(r + 22);
        uint32_t visual = be32(r + 24);
        uint32_t mask = be32(r + 28);
        Win *nw = win_find(wid);
        if (!nw) nw = win_alloc();
        if (!nw) break;
        nw->id = wid; nw->client = (int)(c - S.cl);
        nw->x = x; nw->y = y; nw->w = w; nw->h = h; nw->bw = bw;
        nw->depth = d1 ? d1 : S.depth;
        nw->visual = visual ? visual : S.visual_id;
        nw->bg_pixel = 0; nw->bg_pixmap = -1; nw->event_mask = 0;
        nw->is_pixmap = 0;
        int val = 32;
        for (int bit = 0; bit < 32 && mask; bit++) {
            if (!(mask & (1u << bit))) continue;
            if (val + 4 > (int)(words * 4)) break;
            uint32_t v = be32(r + val); val += 4;
            switch (bit) {
            case 1: nw->bg_pixmap = (int)v; break;
            case 2: nw->bg_pixel = v; break;
            case 9: nw->override_redirect = v ? 1 : 0; break;
            case 11: nw->event_mask = v; break;
            default: break;
            }
        }
        XLOG("CreateWindow id=0x%x parent=0x%x %dx%d+%d+%d ovr=%d mask=0x%x", wid, parent, w, h, x, y, nw->override_redirect, nw->event_mask);
        (void)cls;
        break;
    }
    case 2: { /* ChangeWindowAttributes */
        if (words < 4) break;
        Win *w = win_find(be32(r + 4));
        if (!w) break;
        uint32_t mask = be32(r + 8);
        int val = 12;
        for (int bit = 0; bit < 32 && mask; bit++) {
            if (!(mask & (1u << bit))) continue;
            if (val + 4 > (int)(words * 4)) break;
            uint32_t v = be32(r + val); val += 4;
            if (bit == 11) w->event_mask = v;
            else if (bit == 2) w->bg_pixel = v;
            else if (bit == 1) w->bg_pixmap = (int)v;
        }
        break;
    }
    case 3: { /* GetWindowAttributes */
        if (words < 2) break;
        Win *w = win_find(be32(r + 4));
        if (!w) { send_error(c, 3, be32(r + 4), 0, 3); break; }
        RSTART(c, &b, 0); /* data1 = backing-store (0) */
        buf_u32(&b, w->visual);
        buf_u16(&b, 1); /* InputOutput class */
        buf_u8(&b, 0);  /* bit-gravity */
        buf_u8(&b, 0);  /* win-gravity */
        buf_u32(&b, 0); /* backing-planes */
        buf_u32(&b, 0); /* backing-pixel */
        buf_u8(&b, 0);  /* save-under */
        buf_u8(&b, 0);  /* map-is-installed */
        buf_u8(&b, w->mapped ? 2 : 0); /* map-state: viewable/unmapped */
        buf_u8(&b, (uint8_t)w->override_redirect);
        buf_u32(&b, S.root_cmap); /* colormap */
        buf_u32(&b, 0x1ffffff);   /* all-event-masks */
        buf_u32(&b, w->event_mask);
        buf_u16(&b, 0); /* do-not-propagate */
        buf_u16(&b, 0);
        RFINISH(c, &b);
        break;
    }
    case 4: { /* DestroyWindow */
        Win *w = win_find(be32(r + 4));
        if (w && !w->is_root) {
            uint32_t id = w->id;
            Client *oc = client_by_index(w->client);
            window_destroy(w);
            if (oc) ev_destroy_notify(oc, id);
        }
        break;
    }
    case 5: break; /* DestroySubwindows */
    case 7: { /* ReparentWindow */
        if (words < 4) break;
        Win *w = win_find(be32(r + 4));
        if (w) { w->x = (int16_t)be16(r + 12); w->y = (int16_t)be16(r + 14); }
        break;
    }
    case 8: { /* MapWindow */
        Win *w = win_find(be32(r + 4));
        if (!w) break;
        XLOG("MapWindow 0x%x %dx%d", w->id, w->w, w->h);
        if (!w->mapped) {
            w->mapped = 1;
            Client *oc = client_by_index(w->client);
            if (oc) {
                ev_map_notify(oc, w);
                ev_expose(oc, w, 0, 0, w->w, w->h);
            }
        }
        break;
    }
    case 9: break; /* MapSubwindows */
    case 10: { /* UnmapWindow */
        Win *w = win_find(be32(r + 4));
        if (w && w->mapped) {
            w->mapped = 0;
            Client *oc = client_by_index(w->client);
            if (oc) ev_unmap_notify(oc, w);
        }
        break;
    }
    case 11: break;
    case 12: { /* ConfigureWindow */
        if (words < 3) break;
        Win *w = win_find(be32(r + 4));
        if (!w) break;
        uint16_t mask = be16(r + 8);
        int val = 12;
        for (int bit = 0; bit < 16 && mask; bit++) {
            if (!(mask & (1u << bit))) continue;
            if (val + 4 > (int)(words * 4)) break;
            uint32_t v = be32(r + val); val += 4;
            switch (bit) {
            case 0: w->x = (int16_t)v; break;
            case 1: w->y = (int16_t)v; break;
            case 2: w->w = (int)(v & 0xFFFF); break;
            case 3: w->h = (int)(v & 0xFFFF); break;
            case 4: w->bw = (int)(v & 0xFFFF); break;
            default: break;
            }
        }
        Client *oc = client_by_index(w->client);
        if (oc) {
            ev_configure_notify(oc, w);
            if (w->mapped) ev_expose(oc, w, 0, 0, w->w, w->h);
        }
        break;
    }
    case 14: { /* GetGeometry */
        if (words < 2) break;
        uint32_t id = be32(r + 4);
        Win *w = win_find(id);
        if (!w) { send_error(c, 9, id, 0, 14); break; }
        RSTART(c, &b, w->depth);
        buf_u32(&b, S.root);
        buf_u16(&b, (uint16_t)w->x);
        buf_u16(&b, (uint16_t)w->y);
        buf_u16(&b, (uint16_t)w->w);
        buf_u16(&b, (uint16_t)w->h);
        buf_u16(&b, (uint16_t)w->bw);
        buf_u16(&b, 0);
        RFINISH(c, &b);
        break;
    }
    case 15: { /* QueryTree */
        uint32_t id = be32(r + 4);
        Win *w = win_find(id);
        uint32_t root = S.root, parent = w && !w->is_root ? S.root : 0;
        int nchild = 0;
        uint32_t kids[XS_MAX_WINS];
        if (w && w->is_root) {
            for (int i = 0; i < XS_MAX_WINS; i++)
                if (S.wins[i].used && !S.wins[i].is_root) kids[nchild++] = S.wins[i].id;
        }
        RSTART(c, &b, 0);
        buf_u32(&b, root);
        buf_u32(&b, parent);
        buf_u16(&b, (uint16_t)nchild);
        buf_pad(&b, 14);
        for (int i = 0; i < nchild; i++) buf_u32(&b, kids[i]);
        RFINISH(c, &b);
        break;
    }
    case 16: { /* InternAtom */
        int only = d1;
        int nlen = be16(r + 4);
        char name[256];
        int nl = nlen < 255 ? nlen : 255;
        memcpy(name, r + 8, (size_t)nl);
        name[nl] = 0;
        int ok = 1;
        uint32_t a = atom_intern(name, only, &ok);
        RSTART(c, &b, 0);
        buf_u32(&b, a);
        RFINISH(c, &b);
        break;
    }
    case 17: { /* GetAtomName */
        uint32_t a = be32(r + 4);
        const char *nm = atom_name(a);
        if (!nm) { send_error(c, 5, a, 0, 17); break; }
        uint16_t n = (uint16_t)strlen(nm);
        RSTART(c, &b, 0);
        buf_u16(&b, n);
        buf_pad(&b, 22);
        buf_put(&b, nm, n);
        RFINISH(c, &b);
        break;
    }
    case 18: { /* ChangeProperty */
        if (words < 6) break;
        int mode = d1; /* 0=Replace 1=Prepend 2=Append */
        Win *w = win_find(be32(r + 4));
        if (!w) break;
        uint32_t prop = be32(r + 8), type = be32(r + 12);
        int fmt = r[16];
        uint32_t ndata = be32(r + 20);
        uint32_t nbytes = fmt == 8 ? ndata : (fmt == 16 ? ndata * 2 : ndata * 4);
        if (24 + nbytes > words * 4) nbytes = words > 6 ? words * 4 - 24 : 0;
        Prop *ex = NULL, *free_slot = NULL;
        for (int i = 0; i < XS_MAX_PROPS; i++) {
            if (S.props[i].used && S.props[i].window == w->id && S.props[i].property == prop) ex = &S.props[i];
            if (!S.props[i].used && !free_slot) free_slot = &S.props[i];
        }
        if (mode == 2) { /* Append */
            if (ex) {
                uint32_t add = nbytes;
                ex->data = (uint8_t *)realloc(ex->data, ex->nbytes + add + 1);
                memcpy(ex->data + ex->nbytes, r + 24, add);
                ex->nbytes += add;
            } else if (free_slot) {
                free_slot->used = 1; free_slot->window = w->id; free_slot->property = prop;
                free_slot->type = type; free_slot->format = fmt;
                free_slot->nbytes = nbytes; free_slot->data = (uint8_t *)malloc(nbytes + 1);
                memcpy(free_slot->data, r + 24, nbytes);
                ex = free_slot;
            }
        } else {
            Prop *t = ex;
            if (!t) t = free_slot;
            if (!t) break;
            if (ex && mode == 1) { /* Prepend */
                uint8_t *nd = (uint8_t *)malloc(ex->nbytes + nbytes + 1);
                memcpy(nd, r + 24, nbytes);
                memcpy(nd + nbytes, ex->data, ex->nbytes);
                free(ex->data);
                ex->data = nd; ex->nbytes += nbytes; ex->type = type; ex->format = fmt;
            } else {
                if (t->used) { free(t->data); t->data = NULL; t->used = 0; }
                t->used = 1; t->window = w->id; t->property = prop; t->type = type; t->format = fmt;
                t->nbytes = nbytes; t->data = (uint8_t *)malloc(nbytes + 1);
                memcpy(t->data, r + 24, nbytes);
            }
        }
        Client *oc = client_by_index(w->client);
        if (oc && (w->event_mask & (1 << 28))) ev_property_notify(oc, w, prop);
        break;
    }
    case 19: { /* DeleteProperty */
        Win *w = win_find(be32(r + 4));
        uint32_t prop = be32(r + 8);
        if (!w) break;
        for (int i = 0; i < XS_MAX_PROPS; i++)
            if (S.props[i].used && S.props[i].window == w->id && S.props[i].property == prop) {
                free(S.props[i].data); S.props[i].used = 0;
            }
        break;
    }
    case 20: { /* GetProperty */
        if (words < 6) break;
        int del = d1;
        Win *w = win_find(be32(r + 4));
        uint32_t prop = be32(r + 8), type = be32(r + 12);
        uint32_t off = be32(r + 16), len = be32(r + 20);
        Prop *p = NULL;
        if (w) for (int i = 0; i < XS_MAX_PROPS; i++)
            if (S.props[i].used && S.props[i].window == w->id && S.props[i].property == prop) { p = &S.props[i]; break; }
        if (!p || (type && type != p->type)) {
            RSTART(c, &b, 0);
            buf_u32(&b, 0); buf_u32(&b, 0); buf_u32(&b, 0);
            buf_pad(&b, 12);
            RFINISH(c, &b);
            break;
        }
        uint32_t unit = p->format == 8 ? 1 : (p->format == 16 ? 2 : 4);
        uint32_t total = p->nbytes / unit;
        uint32_t start = off * 4 / unit;
        if (start > total) start = total;
        uint32_t cnt = total - start;
        if (len && cnt > len) cnt = len;
        uint32_t nbytes = cnt * unit;
        RSTART(c, &b, p->format);
        buf_u32(&b, p->type);
        buf_u32(&b, (total - start - cnt) * unit); /* bytes-after */
        buf_u32(&b, cnt);
        buf_pad(&b, 12);
        buf_put(&b, p->data + start * unit, nbytes);
        RFINISH(c, &b);
        if (del) { free(p->data); p->used = 0; }
        break;
    }
    case 21: { /* ListProperties */
        Win *w = win_find(be32(r + 4));
        uint32_t list[XS_MAX_PROPS]; int n = 0;
        if (w) for (int i = 0; i < XS_MAX_PROPS; i++)
            if (S.props[i].used && S.props[i].window == w->id) list[n++] = S.props[i].property;
        RSTART(c, &b, 0);
        buf_u16(&b, (uint16_t)n);
        buf_pad(&b, 22);
        for (int i = 0; i < n; i++) buf_u32(&b, list[i]);
        RFINISH(c, &b);
        break;
    }
    case 22: break; /* SetSelectionOwner */
    case 23: { /* GetSelectionOwner */
        RSTART(c, &b, 0);
        buf_u32(&b, 0);
        RFINISH(c, &b);
        break;
    }
    case 24: break; /* ConvertSelection */
    case 25: break; /* SendEvent */
    case 26: { /* GrabPointer */
        c->grab_ptr = 1;
        RSTART(c, &b, 0);
        buf_pad(&b, 24);
        RFINISH(c, &b);
        break;
    }
    case 27: c->grab_ptr = 0; break; /* UngrabPointer */
    case 28: break; /* GrabButton */
    case 29: break; /* UngrabButton */
    case 31: /* GrabKeyboard */
        c->grab_kbd = 1;
        RSTART(c, &b, 0);
        buf_pad(&b, 24);
        RFINISH(c, &b);
        break;
    case 32: c->grab_kbd = 0; break; /* UngrabKeyboard */
    case 35: break; /* AllowEvents */
    case 36: break; /* GrabServer */
    case 37: break; /* UngrabServer */
    case 38: { /* QueryPointer */
        Win *w = win_find(be32(r + 4));
        int wx = 0, wy = 0, sx = 0, sy = 0;
        if (w) { win_to_screen(w, &sx, &sy); wx = S.pointer_x - sx; wy = S.pointer_y - sy; }
        RSTART(c, &b, 1);
        buf_u32(&b, S.root);
        buf_u32(&b, 0);
        buf_u16(&b, (uint16_t)S.pointer_x);
        buf_u16(&b, (uint16_t)S.pointer_y);
        buf_u16(&b, (uint16_t)wx);
        buf_u16(&b, (uint16_t)wy);
        buf_u16(&b, 0);
        buf_pad(&b, 6);
        RFINISH(c, &b);
        break;
    }
    case 40: { /* TranslateCoords */
        int sx = (int16_t)be16(r + 12), sy = (int16_t)be16(r + 14);
        RSTART(c, &b, 1);
        buf_u32(&b, 0);
        buf_u16(&b, (uint16_t)sx);
        buf_u16(&b, (uint16_t)sy);
        buf_pad(&b, 16);
        RFINISH(c, &b);
        break;
    }
    case 41: break; /* WarpPointer */
    case 42: break; /* SetInputFocus */
    case 43: { /* GetInputFocus */
        RSTART(c, &b, 0);
        buf_u32(&b, 0);
        buf_pad(&b, 20);
        RFINISH(c, &b);
        break;
    }
    case 44: { /* QueryKeymap: keys[32] mulai di offset 8 */
        RSTART(c, &b, 0);
        buf_pad(&b, 32);
        RFINISH(c, &b);
        break;
    }
    case 45: /* OpenFont → tidak ada font; kirim BadName (SDL mengabaikan) */
        send_error(c, 8, be32(r + 4), 0, 45);
        break;
    case 46: break; /* CloseFont */
    case 47: { /* QueryFont */
        uint32_t fid = be32(r + 4);
        send_error(c, 9, fid, 0, 47);
        break;
    }
    case 48: { /* QueryTextExtents */
        RSTART(c, &b, 0);
        buf_pad(&b, 24);
        RFINISH(c, &b);
        break;
    }
    case 49: { /* ListFonts */
        RSTART(c, &b, 0);
        buf_u16(&b, 0);
        buf_pad(&b, 22);
        RFINISH(c, &b);
        break;
    }
    case 51: break; /* SetFontPath */
    case 52: { /* GetFontPath */
        RSTART(c, &b, 0);
        buf_u16(&b, 0);
        buf_pad(&b, 22);
        RFINISH(c, &b);
        break;
    }
    case 53: { /* CreatePixmap */
        if (words < 4) break;
        uint32_t pid = be32(r + 4);
        int w = be16(r + 8), h = be16(r + 10);
        Win *p = win_find(pid);
        if (!p) p = win_alloc();
        if (!p) break;
        p->id = pid; p->client = (int)(c - S.cl); p->is_pixmap = 1; p->depth = d1;
        p->w = w; p->h = h; p->visual = S.visual_id;
        p->fb = (uint8_t *)calloc(1, (size_t)w * h * 4 + 4);
        p->mapped = 1;
        break;
    }
    case 54: { /* FreePixmap */
        Win *p = win_find(be32(r + 4));
        if (p && p->is_pixmap) { free(p->fb); p->fb = NULL; p->used = 0; }
        break;
    }
    case 55: { /* CreateGC */
        if (words < 5) break;
        uint32_t gid = be32(r + 4);
        uint32_t mask = be32(r + 12);
        Gc *g = NULL;
        for (int i = 0; i < XS_MAX_GCS; i++) if (!S.gcs[i].used) { g = &S.gcs[i]; break; }
        if (!g) break;
        memset(g, 0, sizeof(*g));
        g->used = 1; g->id = gid; g->fg = 0; g->bg = 1;
        int val = 16;
        for (int bit = 0; bit < 32 && mask; bit++) {
            if (!(mask & (1u << bit))) continue;
            if (val + 4 > (int)(words * 4)) break;
            uint32_t v = be32(r + val); val += 4;
            if (bit == 2) g->fg = v;
            else if (bit == 3) g->bg = v;
        }
        break;
    }
    case 56: { /* ChangeGC */
        if (words < 4) break;
        Gc *g = gc_find(be32(r + 4));
        if (!g) break;
        uint32_t mask = be32(r + 8);
        int val = 12;
        for (int bit = 0; bit < 32 && mask; bit++) {
            if (!(mask & (1u << bit))) continue;
            if (val + 4 > (int)(words * 4)) break;
            uint32_t v = be32(r + val); val += 4;
            if (bit == 2) g->fg = v;
            else if (bit == 3) g->bg = v;
        }
        break;
    }
    case 60: { /* FreeGC */
        Gc *g = gc_find(be32(r + 4));
        if (g) g->used = 0;
        break;
    }
    case 61: { /* ClearArea */
        Win *w = win_find(be32(r + 4));
        if (w) {
            int x = (int16_t)be16(r + 8), y = (int16_t)be16(r + 10);
            int ww = be16(r + 12), wh = be16(r + 14);
            if (ww == 0) ww = w->w - x;
            if (wh == 0) wh = w->h - y;
            int sx, sy; win_to_screen(w, &sx, &sy);
            fb_fill_rect(sx + x, sy + y, ww, wh, w->bg_pixel);
            Client *oc = client_by_index(w->client);
            if (oc && d1) ev_expose(oc, w, x, y, ww, wh);
        }
        break;
    }
    case 62: { /* CopyArea */
        if (words < 7) break;
        Win *src = win_find(be32(r + 4));
        Win *dst = win_find(be32(r + 8));
        int sx0 = (int16_t)be16(r + 16), sy0 = (int16_t)be16(r + 18);
        int dx0 = (int16_t)be16(r + 20), dy0 = (int16_t)be16(r + 22);
        int cw = be16(r + 24), ch = be16(r + 26);
        if (src && dst && !src->is_pixmap && !dst->is_pixmap) {
            int ssx, ssy, dsx, dsy;
            win_to_screen(src, &ssx, &ssy); win_to_screen(dst, &dsx, &dsy);
            for (int j = 0; j < ch; j++) {
                int sy2 = ssy + sy0 + j, dy2 = dsy + dy0 + j;
                if (sy2 < 0 || sy2 >= S.h || dy2 < 0 || dy2 >= S.h) continue;
                int xs0 = ssx + sx0, xd0 = dsx + dx0;
                if (xs0 < 0) { xd0 -= xs0; xs0 = 0; }
                if (xd0 < 0) { xs0 -= xd0; xd0 = 0; }
                int n = cw;
                if (xs0 + n > S.w) n = S.w - xs0;
                if (xd0 + n > S.w) n = S.w - xd0;
                if (n <= 0) continue;
                memmove(S.fb + (size_t)dy2 * S.stride + xd0 * 4, S.fb + (size_t)sy2 * S.stride + xs0 * 4, (size_t)n * 4);
            }
            S.frame_dirty = 1; S.frame_seq++;
        }
        break;
    }
    case 64: case 65: case 66: case 67: case 68: case 69: case 70: case 71: { /* primitif gambar */
        if (op == 70) { /* PolyFillRectangle */
            Win *w = win_find(be32(r + 4));
            uint32_t gcid = be32(r + 8);
            if (w && !w->is_pixmap) {
                int sx, sy; win_to_screen(w, &sx, &sy);
                int p = 12;
                while (p + 8 <= (int)(words * 4)) {
                    int rx = (int16_t)be16(r + p), ry = (int16_t)be16(r + p + 2);
                    int rw = be16(r + p + 4), rh = be16(r + p + 6);
                    fb_fill_rect(sx + rx, sy + ry, rw, rh, gc_fg(c, gcid));
                    p += 8;
                }
            }
        }
        break;
    }
    case 72: { /* PutImage */
        if (words < 6) break;
        int fmt = d1;
        Win *w = win_find(be32(r + 4));
        uint32_t gcid = be32(r + 8);
        int iw = be16(r + 12), ih = be16(r + 14);
        int dx = (int16_t)be16(r + 16), dy = (int16_t)be16(r + 18);
        int leftpad = r[20];
        int depth = r[21];
        (void)gcid; (void)leftpad; (void)depth;
        if (!w) break;
        const uint8_t *data = r + 24;
        uint32_t avail = words * 4 - 24;
        if (w->is_pixmap) {
            if (!w->fb) break;
            for (int j = 0; j < ih; j++) {
                int ty = dy + j;
                if (ty < 0 || ty >= w->h) continue;
                for (int i = 0; i < iw; i++) {
                    int tx = dx + i;
                    if (tx < 0 || tx >= w->w) continue;
                    uint32_t off = (uint32_t)(j * iw + i) * 4;
                    if (off + 4 > avail) break;
                    uint32_t pix = 0xFF000000u | (be32(data + off) & 0xFFFFFF);
                    ((uint32_t *)(w->fb + (size_t)ty * w->w * 4))[tx] = pix;
                }
            }
            break;
        }
        int sx, sy; win_to_screen(w, &sx, &sy);
        for (int j = 0; j < ih; j++) {
            int ty = sy + dy + j;
            if (ty < 0 || ty >= S.h) continue;
            for (int i = 0; i < iw; i++) {
                int tx = sx + dx + i;
                if (tx < 0 || tx >= S.w) continue;
                uint32_t off = (uint32_t)(j * iw + i) * 4;
                if (off + 4 > avail) break;
                uint32_t pix = 0xFF000000u | (be32(data + off) & 0xFFFFFF);
                ((uint32_t *)(S.fb + (size_t)ty * S.stride))[tx] = pix;
            }
        }
        S.frame_dirty = 1; S.frame_seq++;
        (void)fmt;
        break;
    }
    case 73: { /* GetImage */
        if (words < 6) break;
        Win *w = win_find(be32(r + 4));
        int x = (int16_t)be16(r + 8), y = (int16_t)be16(r + 10);
        int iw = be16(r + 12), ih = be16(r + 14);
        uint32_t nwords = (uint32_t)iw * ih;
        RSTART(c, &b, S.depth);
        buf_u32(&b, S.visual_id);
        buf_pad(&b, 16);
        if (w && !w->is_pixmap) {
            int sx, sy; win_to_screen(w, &sx, &sy);
            for (int j = 0; j < ih; j++)
                for (int i = 0; i < iw; i++) {
                    int tx = sx + x + i, ty = sy + y + j;
                    uint32_t v = 0;
                    if (tx >= 0 && tx < S.w && ty >= 0 && ty < S.h)
                        v = ((uint32_t *)(S.fb + (size_t)ty * S.stride))[tx] & 0xFFFFFF;
                    buf_u32(&b, v);
                }
        } else {
            for (uint32_t i = 0; i < nwords; i++) buf_u32(&b, 0);
        }
        RFINISH(c, &b);
        break;
    }
    case 78: break; /* CreateColormap (tanpa reply) */
    case 79: case 80: case 81: case 82: break; /* colormap ops */
    case 83: { /* ListInstalledColormaps */
        RSTART(c, &b, 0);
        buf_u16(&b, 1);
        buf_pad(&b, 22);
        buf_u32(&b, S.root_cmap);
        RFINISH(c, &b);
        break;
    }
    case 84: { /* AllocColor */
        uint16_t rr = be16(r + 8), gg = be16(r + 10), bb = be16(r + 12);
        uint32_t pix = ((uint32_t)(rr >> 8) << 16) | ((uint32_t)(gg >> 8) << 8) | (uint32_t)(bb >> 8);
        RSTART(c, &b, 0);
        buf_u16(&b, rr); buf_u16(&b, gg); buf_u16(&b, bb);
        buf_pad(&b, 2);
        buf_u32(&b, pix);
        buf_pad(&b, 12);
        RFINISH(c, &b);
        break;
    }
    case 85: { /* AllocNamedColor */
        RSTART(c, &b, 0);
        buf_pad(&b, 24);
        buf_u32(&b, 0);
        RFINISH(c, &b);
        break;
    }
    case 88: case 89: case 90: break; /* FreeColors / StoreColors / StoreNamedColor */
    case 91: { /* QueryColors */
        int n = (int)(words * 4 - 8) / 4;
        RSTART(c, &b, 0);
        buf_u16(&b, (uint16_t)n);
        buf_pad(&b, 22);
        for (int i = 0; i < n; i++) { buf_u16(&b, 0); buf_u16(&b, 0); buf_u16(&b, 0); buf_pad(&b, 2); }
        RFINISH(c, &b);
        break;
    }
    case 92: { /* LookupColor */
        RSTART(c, &b, 0);
        buf_pad(&b, 24);
        RFINISH(c, &b);
        break;
    }
    case 93: case 94: break; /* CreateCursor / CreateGlyphCursor */
    case 95: break; /* FreeCursor */
    case 96: break; /* RecolorCursor */
    case 97: { /* QueryBestSize */
        RSTART(c, &b, 0);
        buf_u16(&b, be16(r + 8));
        buf_u16(&b, be16(r + 10));
        buf_pad(&b, 20);
        RFINISH(c, &b);
        break;
    }
    case 98: { /* QueryExtension */
        int nlen = be16(r + 4);
        char nm[128];
        int nl = nlen < 127 ? nlen : 127;
        memcpy(nm, r + 8, (size_t)nl); nm[nl] = 0;
        int present = 0, major = 0;
        if (strcmp(nm, "BIG-REQUESTS") == 0) { present = 1; major = 0; }
        XLOG("QueryExtension '%s' → present=%d", nm, present);
        RSTART(c, &b, present);
        buf_u8(&b, (uint8_t)major);
        buf_u8(&b, 0);
        buf_u8(&b, 0);
        buf_pad(&b, 20);
        RFINISH(c, &b);
        break;
    }
    case 99: { /* ListExtensions */
        const char *e = "BIG-REQUESTS";
        RSTART(c, &b, 1);
        buf_u8(&b, 1);
        buf_pad(&b, 24);
        buf_put(&b, e, (uint32_t)strlen(e));
        RFINISH(c, &b);
        break;
    }
    case 100: break; /* ChangeKeyboardMapping */
    case 101: { /* GetKeyboardMapping: first-keycode ada di byte 4, sampai max-keycode */
        int first = r[4], cnt = 255 - first + 1;
        if (first < 8) first = 8;
        if (cnt < 0) cnt = 0;
        int per = 2;
        RSTART(c, &b, (uint8_t)per);
        buf_pad(&b, 24);
        for (int k = 0; k < cnt; k++) {
            uint32_t lo = 0, hi = 0;
            int kc = first + k;
            if (kc >= 9 && kc <= 12) { lo = 0xFF51 + (kc - 9); hi = lo; }        /* q w e r */
            else if (kc >= 24 && kc <= 26) { lo = 0xFF53 + (kc - 24); hi = lo; } /* s d f */
            else if (kc == 38) { lo = 0x61; hi = 0x41; }
            else if (kc == 40) { lo = 0x64; hi = 0x44; }
            else if (kc == 41) { lo = 0x66; hi = 0x46; }
            else if (kc == 46) { lo = 0x63; hi = 0x43; }
            else if (kc == 56) { lo = 0x62; hi = 0x42; }
            else if (kc == 58) { lo = 0x6D; hi = 0x4D; }
            else if (kc == 65) { lo = 0x20; hi = 0x20; }
            else if (kc == 36) { lo = 0xFF0D; hi = 0xFF0D; }
            else if (kc == 22) { lo = 0xFF08; hi = 0xFF08; }
            else if (kc == 23) { lo = 0xFF09; hi = 0xFF09; }
            else if (kc == 9)  { lo = 0xFF1B; hi = 0xFF1B; }
            else { lo = 0; hi = 0; }
            buf_u32(&b, lo);
            buf_u32(&b, hi);
        }
        RFINISH(c, &b);
        if (getenv("XS_TRACE")) {
            XLOG("101 reply: first=%d cnt=%d per=%d len=%u bytes: %02x %02x %02x %02x | %02x %02x %02x %02x", first, cnt, per, b.len, b.d[0], b.d[1], b.d[2], b.d[3], b.d[4], b.d[5], b.d[6], b.d[7]);
        }
        break;
    }
    case 103: { /* GetKeyboardControl (52 byte) */
        RSTART(c, &b, 1); /* global-auto-repeat */
        buf_u32(&b, 0);   /* led-mask */
        buf_u8(&b, 50); buf_u8(&b, 50);
        buf_u16(&b, 400); buf_u16(&b, 100);
        buf_pad(&b, 2);
        buf_pad(&b, 32);
        RFINISH(c, &b);
        break;
    }
    case 106: { /* GetPointerControl */
        RSTART(c, &b, 0);
        buf_u16(&b, 2); buf_u16(&b, 1); buf_u16(&b, 4);
        buf_pad(&b, 18);
        RFINISH(c, &b);
        break;
    }
    case 108: { /* GetScreenSaver */
        RSTART(c, &b, 0);
        buf_u16(&b, 600); buf_u16(&b, 600); buf_u8(&b, 1); buf_u8(&b, 0);
        buf_pad(&b, 18);
        RFINISH(c, &b);
        break;
    }
    case 117: { /* GetPointerMapping */
        RSTART(c, &b, 0);
        buf_u8(&b, 3);
        buf_u8(&b, 1); buf_u8(&b, 2); buf_u8(&b, 3);
        buf_pad(&b, 24);
        RFINISH(c, &b);
        break;
    }
    case 119: { /* GetModifierMapping: 1 keycode per modifier, 8 modifier */
        RSTART(c, &b, 1);
        buf_pad(&b, 24);
        for (int i = 0; i < 8; i++) buf_u8(&b, 0);
        RFINISH(c, &b);
        break;
    }
    case 102: break; /* ChangeKeyboardControl (auto-repeat dll: no-op) */
    case 104: break; /* Bell */
    case 105: break; /* ChangePointerControl */
    case 6: break;   /* ChangeSaveSet */
    case 13: break;  /* CirculateWindow */
    case 30: break;  /* ChangeActivePointerGrab */
    case 33: break;  /* GrabKey */
    case 34: break;  /* UngrabKey */
    case 57: break;  /* CopyGC */
    case 58: break;  /* SetDashes */
    case 59: break;  /* SetClipRectangles */
    case 63: break;  /* CopyPlane */
    case 74: case 75: case 76: case 77: break; /* PolyText8/16, ImageText8/16 (tidak digambar) */
    case 39: { /* GetMotionEvents: selalu kosong */
        RSTART(c, &b, 1);
        buf_u32(&b, 0);
        buf_pad(&b, 20);
        RFINISH(c, &b);
        break;
    }
    case 107: break; /* SetScreenSaver */
    case 109: break; /* ChangeHosts */
    case 110: { /* ListHosts */
        RSTART(c, &b, 0);
        buf_u16(&b, 0);
        buf_pad(&b, 22);
        RFINISH(c, &b);
        break;
    }
    case 111: break; /* SetAccessControl */
    case 112: break; /* SetCloseDownMode */
    case 113: break; /* KillClient */
    case 114: break; /* RotateProperties */
    case 115: break; /* ForceScreenSaver */
    case 116: break; /* SetPointerMapping */
    case 118: break; /* SetModifierMapping */
    case 127: break; /* NoOperation */
    default:
        XLOG("unhandled opcode %u (data=%u, words=%u)", op, d1, words);
        if (op < 128) send_error(c, 1, 0, 0, op); /* BadRequest */
        break;
    }
    free(b.d);
}
/* ─────────────────────────── input injection ─────────────────────────── */
static void ev_pointer(Client *c, Win *w, uint8_t type, int x, int y, int detail, uint16_t state)
{
    uint8_t e[32];
    ev_base(e, type, c);
    uint32_t ev = w ? w->id : S.root;
    put32(e + 4, ev); put32(e + 8, S.root); put32(e + 12, ev);
    put16(e + 16, (uint16_t)x); put16(e + 18, (uint16_t)y);
    put16(e + 20, (uint16_t)x); put16(e + 22, (uint16_t)y);
    put16(e + 24, state);
    e[26] = (uint8_t)detail;
    send_event(c, e);
}
static void ev_key(Client *c, Win *w, uint8_t type, int keycode, uint16_t state)
{
    uint8_t e[32];
    ev_base(e, type, c);
    uint32_t ev = w ? w->id : S.root;
    put32(e + 4, ev); put32(e + 8, S.root); put32(e + 12, ev);
    put16(e + 16, (uint16_t)keycode);
    put16(e + 24, state);
    send_event(c, e);
}

static Win *first_mapped_window(Client **out)
{
    for (int i = 0; i < XS_MAX_WINS; i++) {
        if (S.wins[i].used && !S.wins[i].is_root && !S.wins[i].is_pixmap && S.wins[i].mapped) {
            Client *c = client_by_index(S.wins[i].client);
            if (c) { *out = c; return &S.wins[i]; }
        }
    }
    *out = NULL;
    return NULL;
}

void xs_inject_motion(int x, int y)
{
    pthread_mutex_lock(&S.lock);
    Client *c = NULL; Win *w = first_mapped_window(&c);
    S.pointer_x = x; S.pointer_y = y;
    if (c) ev_pointer(c, w, 6, x - (w ? w->x : 0), y - (w ? w->y : 0), 0, 0);
    pthread_mutex_unlock(&S.lock);
}
void xs_inject_button(int button, int press, int x, int y)
{
    pthread_mutex_lock(&S.lock);
    Client *c = NULL; Win *w = first_mapped_window(&c);
    S.pointer_x = x; S.pointer_y = y;
    if (c) ev_pointer(c, w, press ? 4 : 5, x - (w ? w->x : 0), y - (w ? w->y : 0), button, press ? 0 : (1 << (button + 7)));
    pthread_mutex_unlock(&S.lock);
}
void xs_inject_key(int keycode, int press)
{
    pthread_mutex_lock(&S.lock);
    Client *c = NULL; Win *w = first_mapped_window(&c);
    if (c) ev_key(c, w, press ? 2 : 3, keycode, 0);
    pthread_mutex_unlock(&S.lock);
}

/* ─────────────────────────── connection setup ─────────────────────────── */
static void send_setup_reply(Client *c)
{
    g_lsb = c->lsb;
    Buf b; memset(&b, 0, sizeof(b));
    const char *vendor = "CK2Droid";
    uint16_t vlen = (uint16_t)strlen(vendor);
    buf_u8(&b, 1);
    buf_u8(&b, 0);
    buf_u16(&b, 11);
    buf_u16(&b, 0);
    uint32_t lpos = b.len;
    buf_u16(&b, 0); /* length placeholder */
    buf_u32(&b, 0x00010000);  /* release */
    buf_u32(&b, 0x00400000);  /* resource-id-base */
    buf_u32(&b, 0x001FFFFF);  /* resource-id-mask */
    buf_u32(&b, 0);           /* motion-buffer-size */
    buf_u16(&b, vlen);
    buf_u16(&b, 65535);       /* maximum-request-length */
    buf_u8(&b, 1);            /* screens */
    buf_u8(&b, 2);            /* formats */
    buf_u8(&b, 0);            /* image-byte-order LSBFirst */
    buf_u8(&b, 0);            /* bitmap-bit-order LSBFirst */
    buf_u8(&b, 32);           /* scanline-unit */
    buf_u8(&b, 32);           /* scanline-pad */
    buf_u8(&b, 8);            /* min-keycode */
    buf_u8(&b, 255);          /* max-keycode */
    buf_pad(&b, 4);
    buf_put(&b, vendor, vlen);
    buf_align4(&b);
    /* pixmap formats */
    buf_u8(&b, 24); buf_u8(&b, 32); buf_u8(&b, 32); buf_pad(&b, 5);
    buf_u8(&b, 32); buf_u8(&b, 32); buf_u8(&b, 32); buf_pad(&b, 5);
    /* screen */
    buf_u32(&b, S.root);
    buf_u32(&b, S.root_cmap);
    buf_u32(&b, 0xFFFFFF);  /* white */
    buf_u32(&b, 0);         /* black */
    buf_u32(&b, 0);         /* current input masks */
    buf_u16(&b, (uint16_t)S.w);
    buf_u16(&b, (uint16_t)S.h);
    buf_u16(&b, (uint16_t)(S.w * 254 / 960)); /* mm */
    buf_u16(&b, (uint16_t)(S.h * 254 / 960));
    buf_u16(&b, 1);
    buf_u16(&b, 1);
    buf_u32(&b, S.visual_id);
    buf_u8(&b, 0);          /* backing-stores */
    buf_u8(&b, 0);          /* save-unders */
    buf_u8(&b, 24);         /* root-depth */
    buf_u8(&b, 1);          /* allowed depths */
    /* depth 24 */
    buf_u8(&b, 24);
    buf_u8(&b, 0);
    buf_u16(&b, 1);
    buf_pad(&b, 4);
    buf_u32(&b, S.visual_id);
    buf_u8(&b, 4);          /* TrueColor */
    buf_u8(&b, 8);          /* bits per rgb */
    buf_u16(&b, 256);       /* colormap entries */
    buf_u32(&b, 0xFF0000);
    buf_u32(&b, 0x00FF00);
    buf_u32(&b, 0x0000FF);
    buf_pad(&b, 4);

    uint16_t words = (uint16_t)((b.len - 8) / 4);
    put16(b.d + lpos, words);
    buf_put(&c->out, b.d, b.len);
    free(b.d);
    c_flush(c);
}

static void client_close(Client *c)
{
    XLOG("client_close fd=%d dead=%d in_len=%u", c->fd, c->dead, c->in_len);
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
    c->used = 0;
    c->in_len = 0;
    c->out.len = 0;
    /* hapus resource milik client */
    for (int i = 0; i < XS_MAX_WINS; i++)
        if (S.wins[i].used && !S.wins[i].is_root && S.wins[i].client == (int)(c - S.cl)) window_destroy(&S.wins[i]);
    for (int i = 0; i < XS_MAX_GCS; i++) if (S.gcs[i].used && S.gcs[i].id >= c->id_base && S.gcs[i].id <= c->id_base + c->id_mask) S.gcs[i].used = 0;
}

/* baca dari fd klien dan proses semua request lengkap */
static void client_read(Client *c)
{
    uint8_t tmp[65536];
    for (;;) {
        ssize_t n = recv(c->fd, tmp, sizeof(tmp), MSG_DONTWAIT);
        if (n <= 0) {
            if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) c->dead = 1;
            break;
        }
        if (c->in_len + (uint32_t)n > c->in_cap) {
            uint32_t nc = c->in_cap ? c->in_cap : 65536;
            while (nc < c->in_len + (uint32_t)n) nc *= 2;
            c->in = (uint8_t *)realloc(c->in, nc);
            c->in_cap = nc;
        }
        memcpy(c->in + c->in_len, tmp, (size_t)n);
        c->in_len += (uint32_t)n;
    }
    if (!c->id_base) {
        /* tunggu setup request lengkap */
        if (c->in_len < 12) return;
        uint32_t namelen = be16(c->in + 6), datalen = be16(c->in + 8);
        uint32_t need = 12 + ((namelen + 3) & ~3u) + ((datalen + 3) & ~3u);
        if (c->in_len < need) return;
        uint8_t order = c->in[0];
        c->lsb = (order == 'l');
        g_lsb = c->lsb;
        c->id_base = 0x00400000; c->id_mask = 0x001FFFFF;
        XLOG("setup: order=%c proto=%u.%u", order, be16(c->in + 2), be16(c->in + 4));
        send_setup_reply(c);
        memmove(c->in, c->in + need, c->in_len - need);
        c->in_len -= need;
    }
    uint32_t off = 0;
    while (c->in_len - off >= 4) {
        const uint8_t *r = c->in + off;
        uint32_t words = be16(r + 2);
        if (words == 0) {
            if (c->in_len - off < 8) break;
            words = be32(r + 4) / 4;
            if (words < 2) { off += 8; continue; }
        }
        if (c->in_len - off < words * 4) break;
        handle_request(c, r, words);
        off += words * 4;
    }
    if (off) {
        memmove(c->in, c->in + off, c->in_len - off);
        c->in_len -= off;
    }
}

static void *server_thread(void *arg)
{
    (void)arg;
    struct pollfd pfds[XS_MAX_CLIENTS + 2];
    while (S.running) {
        int nf = 0;
        pfds[nf].fd = S.lfd_tcp; pfds[nf].events = POLLIN; nf++;
        if (S.lfd_unix >= 0) { pfds[nf].fd = S.lfd_unix; pfds[nf].events = POLLIN; nf++; }
        int idx[XS_MAX_CLIENTS + 2];
        int ci[XS_MAX_CLIENTS + 2];
        for (int i = 0; i < XS_MAX_CLIENTS; i++) {
            if (S.cl[i].used && S.cl[i].fd >= 0) {
                pfds[nf].fd = S.cl[i].fd; pfds[nf].events = POLLIN; ci[nf] = i; nf++;
            }
        }
        (void)idx;
        int pr = poll(pfds, (nfds_t)nf, 200);
        if (pr <= 0) continue;
        if (pfds[0].revents & POLLIN) {
            int fd = accept(S.lfd_tcp, NULL, NULL);
            if (fd >= 0) {
                int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                int slot = -1;
                for (int i = 0; i < XS_MAX_CLIENTS; i++) if (!S.cl[i].used) { slot = i; break; }
                if (slot < 0) close(fd);
                else { Client *c = &S.cl[slot]; memset(c, 0, sizeof(*c)); c->used = 1; c->fd = fd; c->id_base = 0; XLOG("client accepted (tcp)"); S.cli_total++; }
            }
        }
        int base = 1;
        if (S.lfd_unix >= 0) {
            if (pfds[1].revents & POLLIN) {
                int fd = accept(S.lfd_unix, NULL, NULL);
                if (fd >= 0) {
                    int slot = -1;
                    for (int i = 0; i < XS_MAX_CLIENTS; i++) if (!S.cl[i].used) { slot = i; break; }
                    if (slot < 0) close(fd);
                    else { Client *c = &S.cl[slot]; memset(c, 0, sizeof(*c)); c->used = 1; c->fd = fd; c->id_base = 0; XLOG("client accepted (unix)"); S.cli_total++; }
                }
            }
            base = 2;
        }
        for (int k = base; k < nf; k++) {
            if (pfds[k].revents & (POLLIN | POLLHUP | POLLERR)) {
                Client *c = &S.cl[ci[k]];
                if (!c->used) continue;
                pthread_mutex_lock(&S.lock);
                client_read(c);
                if (c->dead) client_close(c);
                pthread_mutex_unlock(&S.lock);
            }
        }
    }
    return NULL;
}

/* ─────────────────────────── API publik ─────────────────────────── */
int xs_start(int width, int height)
{
    if (S.running) return 0;
    {
        const char *lp = getenv("XS_LOG");
        if (lp && *lp) {
            if (xs_log_fd >= 0) close(xs_log_fd);
            xs_log_fd = open(lp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        }
    }
    XLOG("xs_start %dx%d (pid=%d)", width, height, (int)getpid());
    memset(&S, 0, sizeof(S));
    S.w = width > 0 ? width : XS_DEFAULT_W;
    S.h = height > 0 ? height : XS_DEFAULT_H;
    S.stride = S.w * 4;
    S.fb = (uint8_t *)calloc(1, (size_t)S.stride * S.h);
    if (!S.fb) return -1;
    S.depth = 24;
    S.visual_id = 0x21;
    S.root = 0x0000012D;
    S.root_cmap = 0x00000020;
    S.lfd_tcp = -1; S.lfd_unix = -1;
    S.natoms = (int)(sizeof(k_predef_atoms) / sizeof(k_predef_atoms[0]));
    for (int i = 0; i < S.natoms; i++) S.atoms[i + 1] = strdup(k_predef_atoms[i]);
    /* root window */
    Win *rw = win_alloc();
    rw->id = S.root; rw->is_root = 1; rw->w = S.w; rw->h = S.h; rw->depth = 24;
    rw->visual = S.visual_id; rw->mapped = 1; rw->client = -1;

    S.lfd_tcp = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (S.lfd_tcp < 0) XLOG("socket(AF_INET) gagal: %s (errno=%d)", strerror(errno), errno);
    if (S.lfd_tcp >= 0) {
        int one = 1; setsockopt(S.lfd_tcp, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        struct sockaddr_in a; memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons(6000);
        if (bind(S.lfd_tcp, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(S.lfd_tcp, 4) != 0) {
            XLOG("tcp bind 6000 gagal: %s", strerror(errno));
            close(S.lfd_tcp); S.lfd_tcp = -1;
        } else XLOG("listen tcp 127.0.0.1:6000");
    }
    /* abstract unix socket "@/tmp/.X11-unix/X0" (Android tak punya /tmp/.X11-unix) */
    S.lfd_unix = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (S.lfd_unix >= 0) {
        struct sockaddr_un u; memset(&u, 0, sizeof(u));
        u.sun_family = AF_UNIX;
        const char *nm = "/tmp/.X11-unix/X0";
        u.sun_path[0] = 0;
        memcpy(u.sun_path + 1, nm, strlen(nm));
        socklen_t ulen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(nm));
        if (bind(S.lfd_unix, (struct sockaddr *)&u, ulen) != 0 || listen(S.lfd_unix, 4) != 0) {
            XLOG("unix bind gagal: %s", strerror(errno));
            close(S.lfd_unix); S.lfd_unix = -1;
        } else XLOG("listen unix @%s", nm);
    }
    S.running = 1;
    pthread_mutex_init(&S.lock, NULL);
    if (pthread_create(&S.thr, NULL, server_thread, NULL) != 0) { XLOG("pthread_create gagal"); S.running = 0; return -1; }
    XLOG("started %dx%d", S.w, S.h);
    return 0;
}

/* Statistik singkat untuk diagnosa (dipanggil dari thread lain). */
int xs_stats(char *out, int n)
{
    if (!out || n <= 0) return 0;
    int live = 0, mapped = 0;
    for (int i = 0; i < XS_MAX_CLIENTS; i++) if (S.cl[i].used) live++;
    for (int i = 0; i < XS_MAX_WINS; i++) if (S.wins[i].used && S.wins[i].mapped) mapped++;
    return snprintf(out, n,
        "req=%lu clients=%d/%lu win_mapped=%d",
        S.req_count, live, S.cli_total, mapped);
}

void xs_stop(void)
{
    if (!S.running) return;
    S.running = 0;
    if (S.lfd_tcp >= 0) { close(S.lfd_tcp); S.lfd_tcp = -1; }
    if (S.lfd_unix >= 0) { close(S.lfd_unix); S.lfd_unix = -1; }
}

int xs_frame_ready(void)
{
    return S.frame_dirty;
}

/* salin frame terbaru (XRGB8888 → RGBA8888). return 1 bila ada frame baru */
int xs_grab_frame(uint8_t *rgba_out, int *w, int *h)
{
    pthread_mutex_lock(&S.lock);
    int seq = S.frame_seq;
    S.frame_dirty = 0;
    if (w) *w = S.w;
    if (h) *h = S.h;
    if (rgba_out) {
        const uint32_t *src = (const uint32_t *)S.fb;
        uint32_t *dst = (uint32_t *)rgba_out;
        int n = S.w * S.h;
        for (int i = 0; i < n; i++) {
            uint32_t p = src[i];
            dst[i] = 0xFF000000u | ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >> 16) & 0xFF);
        }
    }
    pthread_mutex_unlock(&S.lock);
    return seq;
}

int xs_is_client_ready(void)
{
    return S.client_ready;
}
