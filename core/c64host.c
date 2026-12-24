/*
 * c64host.c – the C64 for a host layer, see c64host.h.
 */
#include "c64host.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "c64.h"
#include "c64keys.h"
#include "d64.h"
#include "drive1541.h"
#include "geos.h"
#include "psid.h"
#include "t64.h"

#define DRIVE_ROM_SIZE 16384
#define HOST_QUEUE   512
#define HOST_HELD    16
#define HOST_PIXELS  (C64HOST_W * C64HOST_H)
#define HOLD_FRAMES  2      /* key stays pressed at least this long */
#define GAP_FRAMES   1      /* then released for this long */

enum { EV_KEY, EV_SHIFT, EV_RESTORE };

typedef struct { uint8_t kind, down; int32_t id, key; } host_event;
typedef struct { int32_t id, key; uint64_t down_frame; } held_key;

struct c64host {
    c64 m;
    c64_typer typer;
    pthread_mutex_t lock;

    host_event q[HOST_QUEUE];       /* events from the host layer */
    int qhead, qtail;

    held_key held[HOST_HELD];       /* keys held on the computer */
    int nheld;
    int host_shift;
    uint8_t matrix[8];              /* matrix bits set by them */
    uint64_t key_free[64];          /* key is free again from this frame */
    uint64_t shift_frame;           /* frame in which the SHIFT bit last changed */
    int restore_down;
    uint64_t restore_frame;

    uint8_t *prg;                   /* waiting program */
    size_t prg_len;
    int prg_run;
    const char *autostart;          /* type after READY. */
    int autorun;                    /* then RUN once the LOAD is done (READY. again) */
    uint8_t *sid;                   /* SID music file */
    size_t sid_len;
    int sid_song, sid_pending, sid_playing;

    c64 *files;                     /* the user's ROM files, kept in a machine that never runs */
    int roms;                       /* set in use (C64HOST_ROMS_...), -1 = none or the demo */
    int choice;                     /* set chosen by the user, comes back with a restart */

    d64 disk;                       /* disk in drive 8 */
    drive1541 *drive;               /* real 1541 (once it has been needed) */
    uint8_t *drive_rom;             /* its ROM from the user's files, NULL = none */
    int true_drive;                 /* 1 = the real 1541 instead of the image traps, now */
    int drive_choice;               /* the same as chosen by the user, comes back with a restart */
    uint8_t *tape;                  /* T64 image in the datasette */
    size_t tape_len;
    int joy[2];
    /* [port][0 = left/right, 1 = up/down], see joystick_frame */
    int stick[2][2];                /* deflection -256..256 */
    int stick_acc[2][2];
    int slide[2][2];                /* distance still to go, 1/256 frames */
    int pulse[2];                   /* directions pressed for this frame */

    int mouse_port;                 /* C64HOST_MOUSE_AUTO or the port */
    int geos;                       /* frames for which GEOS still counts as running */
    double mouse_dx, mouse_dy;      /* way still to go */
    int mouse_x, mouse_y;           /* position of the 1351 */
    uint64_t mouse_cycle;           /* of its last step */
    int mouse_to, mouse_tx, mouse_ty;   /* GEOS: go to this point */
    int mouse_want, mouse_click;    /* buttons that are down, that have been pressed since */
    int mouse_now;                  /* buttons as the C64 sees them */
    uint64_t mouse_since[2];        /* and since which frame */
    int mouse_wait;                 /* frames a button has waited for the way to end */

    uint64_t frame, vic_frames;
    int ready_seen;
    int used;                       /* keys, joystick or programs since power on */

    /* Triple buffer: the emulation writes work, the host layer reads front */
    uint8_t *work, *ready, *front;
    uint64_t seq, ready_seq, front_seq;
    uint8_t pal[16][4];
    uint8_t pixels[3][HOST_PIXELS * 4];
};

/* ---------- Keys ---------- */

#define SHIFT_BIT(m) (((m)[C64K_LSHIFT >> 3] >> (C64K_LSHIFT & 7)) & 1)

/* SHIFT state the held keys (plus extra, if >= 0) and the host's SHIFT ask for */
static int shift_wanted(const c64host *h, int extra)
{
    int forced = 0, forbid = 0;
    for (int i = 0; i <= h->nheld; i++) {
        int k = i < h->nheld ? h->held[i].key : extra;
        if (k < 0) continue;
        if ((k & C64_SHIFTED) || (k & 0x3F) == C64K_LSHIFT) forced = 1;
        if (k & C64HOST_NOSHIFT) forbid = 1;
    }
    return forced || (h->host_shift && !forbid);
}

static void set_matrix_shift(c64host *h, int down)
{
    uint8_t bit = (uint8_t)(1 << (C64K_LSHIFT & 7));
    c64_key(&h->m, C64K_LSHIFT, down);
    if (down) h->matrix[C64K_LSHIFT >> 3] |= bit;
    else h->matrix[C64K_LSHIFT >> 3] &= (uint8_t)~bit;
    h->shift_frame = h->frame;
}

static void update_matrix(c64host *h)
{
    uint8_t want[8] = { 0 };
    for (int i = 0; i < h->nheld; i++) {
        int mk = h->held[i].key & 0x3F;
        want[mk >> 3] |= (uint8_t)(1 << (mk & 7));
    }
    if (shift_wanted(h, -1))
        want[C64K_LSHIFT >> 3] |= (uint8_t)(1 << (C64K_LSHIFT & 7));
    if (SHIFT_BIT(want) != SHIFT_BIT(h->matrix)) h->shift_frame = h->frame;
    for (int col = 0; col < 8; col++) {
        uint8_t diff = want[col] ^ h->matrix[col];
        for (int row = 0; diff; row++, diff >>= 1)
            if (diff & 1) c64_key(&h->m, C64_KEY(col, row), (want[col] >> row) & 1);
        h->matrix[col] = want[col];
    }
}

static int find_held(const c64host *h, int id)
{
    for (int i = 0; i < h->nheld; i++)
        if (h->held[i].id == id) return i;
    return -1;
}

/* Works through the queue as long as the timing rules allow it.
 * An event that has to wait holds back all later ones. */
static void process_events(c64host *h)
{
    while (h->qhead != h->qtail) {
        const host_event *e = &h->q[h->qhead];
        if (e->kind == EV_KEY && e->down) {
            if (find_held(h, e->id) < 0 && h->nheld < HOST_HELD) {
                if (h->frame < h->key_free[e->key & 0x3F]) return;
                /* SHIFT changes get a frame of their own. Otherwise SHIFT can
                 * change in the same instant as one key is released and the next
                 * pressed; a KERNAL keyboard scan running then (it runs as long
                 * as a key is down) reads the new key with the old SHIFT state:
                 * "2" instead of '"' after a space, a graphics character after '"' */
                if (h->frame == h->shift_frame) return;
                int s = shift_wanted(h, e->key);
                if (s != SHIFT_BIT(h->matrix)) {
                    set_matrix_shift(h, s);
                    return;
                }
                h->held[h->nheld++] = (held_key){ e->id, e->key, h->frame };
                update_matrix(h);
            }
        } else if (e->kind == EV_KEY) {
            int i = find_held(h, e->id);
            if (i >= 0) {
                if (h->frame < h->held[i].down_frame + HOLD_FRAMES) return;
                h->key_free[h->held[i].key & 0x3F] = h->frame + GAP_FRAMES;
                h->held[i] = h->held[--h->nheld];
                update_matrix(h);
            }
        } else if (e->kind == EV_SHIFT) {
            h->host_shift = e->down;
            update_matrix(h);
        } else if (e->down) {               /* RESTORE */
            if (!h->restore_down) {
                c64_restore(&h->m, 1);
                h->restore_down = 1;
                h->restore_frame = h->frame;
            }
        } else if (h->restore_down) {
            if (h->frame < h->restore_frame + HOLD_FRAMES) return;
            c64_restore(&h->m, 0);
            h->restore_down = 0;
        }
        h->qhead = (h->qhead + 1) % HOST_QUEUE;
    }
}

static void push_event(c64host *h, int kind, int id, int key, int down)
{
    pthread_mutex_lock(&h->lock);
    int next = (h->qtail + 1) % HOST_QUEUE;
    if (next != h->qhead) {
        h->q[h->qtail] = (host_event){ (uint8_t)kind, (uint8_t)(down != 0), id, key };
        h->qtail = next;
    }
    pthread_mutex_unlock(&h->lock);
}

void c64host_key(c64host *h, int id, int key, int down)
{
    if (down && (key < 0 || (key & 0x3F) != (key & 0xFF))) return;
    push_event(h, EV_KEY, id, key, down);
}

void c64host_shift(c64host *h, int down)
{
    push_event(h, EV_SHIFT, 0, 0, down);
}

void c64host_restore(c64host *h, int down)
{
    push_event(h, EV_RESTORE, 0, 0, down);
}

static void release_all_locked(c64host *h)
{
    h->qhead = h->qtail = 0;
    h->nheld = 0;
    h->host_shift = 0;
    update_matrix(h);
    if (h->restore_down) {
        c64_restore(&h->m, 0);
        h->restore_down = 0;
    }
    h->mouse_want = h->mouse_click = 0;
}

void c64host_release_all(c64host *h)
{
    pthread_mutex_lock(&h->lock);
    release_all_locked(h);
    pthread_mutex_unlock(&h->lock);
}

/* ---------- Screen ---------- */

/* READY. on the line above the cursor: BASIC waits for input again */
static int ready_above_cursor(const c64 *m)
{
    static const uint8_t ready[] = { 0x12, 0x05, 0x01, 0x04, 0x19, 0x2E };
    int row = m->ram[0xD6];
    if (row < 1 || row > 24) return 0;
    return memcmp(&m->ram[(uint16_t)(c64_screen_addr(m) + (row - 1) * 40)], ready, sizeof ready) == 0;
}

static int screen_has_ready(const c64 *m)
{
    static const uint8_t ready[] = { 0x12, 0x05, 0x01, 0x04, 0x19, 0x2E };  /* READY. */
    const uint8_t *s = &m->ram[c64_screen_addr(m)];
    for (int i = 0; i + (int)sizeof ready <= 1000; i++)
        if (memcmp(&s[i], ready, sizeof ready) == 0) return 1;
    return 0;
}

static char screen_ascii(uint8_t code, int lowercase)
{
    code &= 0x7F;
    if (code == 0x00) return '@';
    if (code < 0x1B) return (char)((lowercase ? 'a' : 'A') + code - 1);
    if (code < 0x20) return "[#]^_"[code - 0x1B];      /* # = pound */
    if (code < 0x40) return (char)code;
    if (lowercase && code >= 0x41 && code <= 0x5A) return (char)('A' + code - 0x41);
    if (code == 0x60) return ' ';
    return '~';                                         /* graphics character */
}

void c64host_screen_text(c64host *h, char *out, size_t len)
{
    if (!out || len == 0) return;
    pthread_mutex_lock(&h->lock);
    const uint8_t *s = &h->m.ram[c64_screen_addr(&h->m)];
    int lowercase = (h->m.vic.reg[0x18] & 0x02) != 0;
    size_t n = 0;
    for (int row = 0; row < 25; row++) {
        for (int col = 0; col < 40 && n + 1 < len; col++)
            out[n++] = screen_ascii(s[row * 40 + col], lowercase);
        if (n + 1 < len) out[n++] = '\n';
    }
    out[n] = 0;
    pthread_mutex_unlock(&h->lock);
}

/* ---------- Emulation ---------- */

static void publish_frame(c64host *h)
{
    const uint8_t *fb = vic_frame(&h->m.vic);
    uint8_t *dst = h->work;
    for (int y = 0; y < C64HOST_H; y++) {
        const uint8_t *src = fb + (VIC_VIEW_Y0 + y) * VIC_LINE_PIXELS + VIC_VIEW_X0;
        for (int x = 0; x < C64HOST_W; x++, dst += 4) memcpy(dst, h->pal[src[x] & 15], 4);
    }
    uint8_t *t = h->ready;
    h->ready = h->work;
    h->work = t;
    h->ready_seq = ++h->seq;
}

/* The C64's joystick only knows on and off. Finer control comes from time:
 * most games move something by a fixed step in every frame in which they see
 * a direction, so the number of frames is the distance. Per axis:
 * - stick: pressed for a share of the time that grows with the deflection, in
 *   pulses of two frames (some games look only every other frame)
 * - slide: pressed for exactly as many frames as asked for */
static void joystick_apply(c64host *h, int p)
{
    c64_joystick(&h->m, p + 1, (uint8_t)(h->joy[p] | h->pulse[p]));
}

static void joystick_frame(c64host *h)
{
    static const int dir[2][2] = { { C64_JOY_LEFT, C64_JOY_RIGHT }, { C64_JOY_UP, C64_JOY_DOWN } };
    for (int p = 0; p < 2; p++) {
        int bits = 0;
        for (int a = 0; a < 2; a++) {
            int both = dir[a][0] | dir[a][1], d = h->stick[p][a], *acc = &h->stick_acc[p][a];
            if (d == 0) {
                *acc = 256;                     /* the first pulse comes at once */
            } else if (h->frame & 1) {
                bits |= h->pulse[p] & both;     /* second frame of the pulse */
            } else {
                *acc += d < 0 ? -d : d;
                if (*acc >= 256) {
                    *acc = *acc >= 512 ? 256 : *acc - 256;
                    bits |= dir[a][d > 0];
                }
            }
            int *s = &h->slide[p][a];
            if (*s >= 256) { bits |= dir[a][1]; *s -= 256; }
            else if (*s <= -256) { bits |= dir[a][0]; *s += 256; }
        }
        if (bits != h->pulse[p]) {
            h->pulse[p] = bits;
            joystick_apply(h, p);
        }
    }
}

/* ---------- Mouse ---------- */

static int mouse_in(const c64host *h)
{
    return h->mouse_port != C64HOST_MOUSE_AUTO ? h->mouse_port : h->geos ? 1 : 0;
}

static void mouse_apply(c64host *h)
{
    int port = mouse_in(h);
    if (port || h->m.mouse_port) c64_mouse(&h->m, port, h->mouse_x, h->mouse_y, h->mouse_now);
}

static int mouse_moving(const c64host *h)
{
    return h->mouse_to || fabs(h->mouse_dx) >= 1 || fabs(h->mouse_dy) >= 1;
}

/* Programs look at the 1351 once per frame and can tell up to 31 steps in one
 * direction from the same way back: one step in 700 cycles stays below that. */
enum { MOUSE_STEP_CYCLES = 700 };

static void mouse_run(c64host *h)
{
    if (h->geos) {
        int x, y;
        if (!geos_pointer(&h->m, &x, &y)) return;
        int dx = (int)h->mouse_dx, dy = (int)h->mouse_dy;
        x = h->mouse_to ? h->mouse_tx : (int16_t)x + dx;
        y = h->mouse_to ? h->mouse_ty : y + dy;
        if (!geos_move_pointer(&h->m, x, y)) return;
        h->mouse_to = 0;
        h->mouse_dx -= dx;
        h->mouse_dy -= dy;
        return;
    }
    if (h->m.cycle - h->mouse_cycle < MOUSE_STEP_CYCLES) return;
    h->mouse_cycle = h->m.cycle;
    h->mouse_to = 0;
    if (fabs(h->mouse_dx) >= 1) {
        int d = h->mouse_dx > 0 ? 1 : -1;
        h->mouse_dx -= d;
        h->mouse_x += d;
    }
    if (fabs(h->mouse_dy) >= 1) {
        int d = h->mouse_dy > 0 ? 1 : -1;
        h->mouse_dy -= d;
        h->mouse_y -= d;                        /* the 1351 counts upwards */
    }
    mouse_apply(h);
}

/* Once per frame: is it GEOS, and the buttons. They wait until the pointer is where
 * it was when they were pressed, and stay long enough for programs to notice. */
static void mouse_frame(c64host *h)
{
    int port = mouse_in(h);
    if (geos_pointer(&h->m, NULL, NULL)) h->geos = 500;     /* not visible while it uses the disk */
    else if (h->geos) h->geos--;
    int now = h->mouse_now;
    if (!mouse_moving(h) || ++h->mouse_wait > 25) {
        for (int i = 0; i < 2; i++) {
            int b = 1 << i;
            uint64_t n = h->frame - h->mouse_since[i];
            if (now & b ? (!(h->mouse_want & b) || (h->mouse_click & b)) && n >= 3 : (h->mouse_click & b) && n >= 2) {
                if (!(now & b)) h->mouse_click &= ~b;
                now ^= b;
                h->mouse_since[i] = h->frame;
                h->mouse_wait = 0;
            }
        }
    }
    if (now != h->mouse_now || port != mouse_in(h)) {
        h->mouse_now = now;
        mouse_apply(h);
    }
}

static void mouse_reset(c64host *h)
{
    h->geos = 0;
    h->mouse_dx = h->mouse_dy = 0;
    h->mouse_to = h->mouse_want = h->mouse_click = h->mouse_now = 0;
    mouse_apply(h);
}

static void frame_done(c64host *h)
{
    h->frame++;
    publish_frame(h);
    process_events(h);
    joystick_frame(h);
    mouse_frame(h);
    typer_frame(&h->typer, &h->m);
    h->ready_seen = screen_has_ready(&h->m);
    if (h->nheld || h->host_shift || h->restore_down || typer_busy(&h->typer) || h->sid_playing ||
        h->joy[0] || h->joy[1] || h->pulse[0] || h->pulse[1])
        h->used = 1;
    if (h->prg && h->ready_seen) {
        h->used = 1;
        uint16_t start, end;
        if (c64_load_prg(&h->m, h->prg, h->prg_len, &start, &end) == 0 &&
            h->prg_run && start == 0x0801)
            typer_push_text(&h->typer, "RUN\r");
        free(h->prg);
        h->prg = NULL;
    }
    if (h->sid_pending && h->ready_seen) {
        h->sid_pending = 0;
        h->sid_playing = c64_play_psid(&h->m, h->sid, h->sid_len, h->sid_song) == 0;
    }
    if (h->autostart && h->ready_seen) {
        typer_push_text(&h->typer, h->autostart);
        h->autostart = NULL;
    } else if (h->autorun && !typer_busy(&h->typer) && ready_above_cursor(&h->m)) {
        typer_push_text(&h->typer, "RUN\r");   /* the real 1541 takes its time */
        h->autorun = 0;
    }
}

int c64host_render(c64host *h, float *out, int n)
{
    int16_t tmp[256];
    int got = 0;
    pthread_mutex_lock(&h->lock);
    process_events(h);
    while (got < n) {
        int want = n - got < 256 ? n - got : 256;
        int r = sid_read_samples(&h->m.sid, tmp, want);
        if (r == 0) {
            if (h->tape) c64_run_tape(&h->m, 64, h->tape, h->tape_len);
            else c64_run(&h->m, 64);
            if (mouse_moving(h)) mouse_run(h);
            if (h->m.drive) h->true_drive = 1;  /* a program needed it (c64_attach_spare) */
            if (h->m.vic.frames != h->vic_frames) {
                h->vic_frames = h->m.vic.frames;
                frame_done(h);
            }
            continue;
        }
        if (out)
            for (int i = 0; i < r; i++) out[got + i] = (float)tmp[i] * (1.0f / 32768.0f);
        got += r;
    }
    pthread_mutex_unlock(&h->lock);
    return got;
}

/* ---------- Management ---------- */

c64host *c64host_create(void)
{
    c64host *h = calloc(1, sizeof *h);
    if (!h) return NULL;
    pthread_mutex_init(&h->lock, NULL);
    c64_init(&h->m);
    typer_init(&h->typer);
    h->roms = -1;
    h->mouse_port = C64HOST_MOUSE_AUTO;
    for (int i = 0; i < 16; i++) {
        memcpy(h->pal[i], vic_palette[i], 3);
        h->pal[i][3] = 255;
    }
    h->work = h->pixels[0];
    h->ready = h->pixels[1];
    h->front = h->pixels[2];
    return h;
}

void c64host_destroy(c64host *h)
{
    if (!h) return;
    pthread_mutex_destroy(&h->lock);
    free(h->prg);
    free(h->sid);
    if (h->drive) drive1541_eject(h->drive);
    free(h->drive);
    free(h->drive_rom);
    d64_free(&h->disk);
    free(h->tape);
    free(h->files);
    free(h);
}

/* only the ROMs, the machine goes on with them */
/* the real 1541 with our own DOS or with the ROM from the user's files */
static int set_dos_locked(c64host *h, int own)
{
    if (!own && !h->drive_rom) return -1;
    if (!h->drive) {
        h->drive = malloc(sizeof *h->drive);
        if (!h->drive) return -1;
        drive1541_init(h->drive);
    }
    if (h->drive->has_rom && h->drive->own_dos == own && (own || !memcmp(h->drive->rom, h->drive_rom, DRIVE_ROM_SIZE))) return 0;
    uint8_t rom[DRIVE_ROM_SIZE];
    if (own) dos_make_rom(rom);
    drive1541_load_rom(h->drive, own ? rom : h->drive_rom, DRIVE_ROM_SIZE);
    if (h->m.spare) c64_attach_spare(&h->m, h->drive);
    else drive1541_reset(h->drive);
    return 0;
}

static int wants_own_dos(const c64host *h) { return h->roms != C64HOST_ROMS_FILES || !h->drive_rom; }

static void switch_drive_locked(c64host *h, int on);

static int set_roms_locked(c64host *h, int set)
{
    if (set == C64HOST_ROMS_FILES) {
        if (!h->files) return -1;
        memcpy(h->m.basic, h->files->basic, sizeof h->m.basic);
        memcpy(h->m.kernal, h->files->kernal, sizeof h->m.kernal);
        memcpy(h->m.chargen, h->files->chargen, sizeof h->m.chargen);
    } else {
        c64_load_builtin_roms(&h->m);
    }
    h->roms = set;
    if (h->drive) set_dos_locked(h, wants_own_dos(h));
    return 0;
}

static void reset_locked(c64host *h)
{
    if (h->roms >= 0 && h->roms != h->choice) set_roms_locked(h, h->choice);
    if (h->drive) set_dos_locked(h, wants_own_dos(h));
    if (h->true_drive != h->drive_choice) switch_drive_locked(h, h->drive_choice);
    release_all_locked(h);
    memset(h->key_free, 0, sizeof h->key_free);
    memset(h->matrix, 0, sizeof h->matrix);
    c64_reset(&h->m);
    typer_init(&h->typer);
    h->vic_frames = h->m.vic.frames;
    h->ready_seen = 0;
    h->used = 0;
    h->autostart = NULL;
    h->autorun = 0;
    h->sid_pending = h->sid_playing = 0;
    joystick_apply(h, 0);
    joystick_apply(h, 1);
    mouse_reset(h);
}

/* Before a program is started: power off and on, unless nothing has happened
 * since. READY. on the screen is not enough: after RUN/STOP + RESTORE a game's
 * remains are still in memory, and LOAD ends with ?OUT OF MEMORY ERROR. */
static void start_fresh_locked(c64host *h)
{
    free(h->prg);
    h->prg = NULL;
    if (h->used) reset_locked(h);
}

int c64host_find_roms(c64host *h, const char *dir, char *err, size_t errlen)
{
    char info[512];
    c64 *found = calloc(1, sizeof *found);
    if (!found) return -1;
    if (c64_load_roms(found, dir, err, errlen, info, sizeof info) != 0) {
        free(found);
        return -1;
    }
    pthread_mutex_lock(&h->lock);
    free(h->files);
    h->files = found;
    pthread_mutex_unlock(&h->lock);
    return 0;
}

int c64host_use_roms(c64host *h, int set)
{
    pthread_mutex_lock(&h->lock);
    int rc = set_roms_locked(h, set);
    if (rc == 0) {
        h->choice = set;
        reset_locked(h);
    }
    pthread_mutex_unlock(&h->lock);
    return rc;
}

int c64host_roms(c64host *h)
{
    return h->roms;
}

int c64host_load_roms(c64host *h, const char *dir, char *err, size_t errlen)
{
    int rc = c64host_find_roms(h, dir, err, errlen);
    return rc == 0 ? c64host_use_roms(h, C64HOST_ROMS_FILES) : rc;
}

/* the set of ROMs that a snapshot was saved with, -1 = neither */
static int roms_of_locked(c64host *h, const c64_snapinfo *info)
{
    c64 *set[2] = { calloc(1, sizeof(c64)), h->files };
    int found = -1;
    if (set[0]) c64_load_builtin_roms(set[0]);
    for (int k = 0; k < 2 && found < 0; k++) {
        int same = set[k] != NULL;
        for (int i = 0; same && i < 3; i++) same = info->rom_crc[i] == c64_rom_crc(set[k], i);
        if (same) found = k;
    }
    free(set[0]);
    return found;
}

static void mount_locked(c64host *h);
static void unmount_locked(c64host *h);

void c64host_load_demo(c64host *h)
{
    c64host_set_true_drive(h, 0);
    c64host_eject_disk(h);
    c64host_eject_tape(h);
    pthread_mutex_lock(&h->lock);
    c64_load_demo(&h->m);
    h->roms = -1;
    c64_set_ntsc(&h->m, 0);
    reset_locked(h);
    pthread_mutex_unlock(&h->lock);
}

/* ---------- Real 1541 ---------- */

int c64host_load_drive_rom(c64host *h, const char *dir)
{
    uint8_t *rom = malloc(DRIVE_ROM_SIZE);
    if (!rom || drive1541_find_rom(dir, rom) != 0) {
        free(rom);
        return -1;
    }
    pthread_mutex_lock(&h->lock);
    free(h->drive_rom);
    h->drive_rom = rom;
    if (h->drive && !h->true_drive && h->roms == C64HOST_ROMS_FILES) set_dos_locked(h, 0);
    pthread_mutex_unlock(&h->lock);
    return 0;
}

int c64host_own_dos(c64host *h)
{
    pthread_mutex_lock(&h->lock);
    int own = h->true_drive ? h->drive->own_dos : wants_own_dos(h);
    pthread_mutex_unlock(&h->lock);
    return own;
}

static void switch_drive_locked(c64host *h, int on)
{
    unmount_locked(h);
    h->true_drive = on;
    c64_attach_spare(&h->m, NULL);
    if (on) drive1541_reset(h->drive);
    c64_attach_drive(&h->m, on ? h->drive : NULL);
    mount_locked(h);
}

int c64host_set_true_drive(c64host *h, int on)
{
    pthread_mutex_lock(&h->lock);
    int rc = 0;
    if (on && !h->true_drive && set_dos_locked(h, wants_own_dos(h)) != 0) {
        rc = -1;
    } else {
        h->drive_choice = on != 0;
        if (h->drive_choice != h->true_drive) switch_drive_locked(h, h->drive_choice);
    }
    pthread_mutex_unlock(&h->lock);
    return rc;
}

int c64host_true_drive(c64host *h)
{
    return h->true_drive;
}

int c64host_drive_status(c64host *h)
{
    pthread_mutex_lock(&h->lock);
    int r = 0;
    if (h->true_drive) r = drive1541_led(h->drive) | drive1541_motor(h->drive) << 1 | (h->drive->halftrack / 2 + 1) << 8;
    pthread_mutex_unlock(&h->lock);
    return r;
}

void c64host_reset(c64host *h)
{
    pthread_mutex_lock(&h->lock);
    reset_locked(h);
    free(h->prg);
    h->prg = NULL;
    pthread_mutex_unlock(&h->lock);
}

void c64host_set_ntsc(c64host *h, int ntsc)
{
    pthread_mutex_lock(&h->lock);
    if ((h->m.vic.ntsc != 0) != (ntsc != 0)) {
        c64_set_ntsc(&h->m, ntsc);
        reset_locked(h);
    }
    pthread_mutex_unlock(&h->lock);
}

int c64host_ntsc(c64host *h)
{
    pthread_mutex_lock(&h->lock);
    int r = h->m.vic.ntsc;
    pthread_mutex_unlock(&h->lock);
    return r;
}

int c64host_paste(c64host *h, const char *utf8)
{
    const unsigned char *s = (const unsigned char *)utf8;
    int n = 0;
    pthread_mutex_lock(&h->lock);
    while (*s) {
        int key = -1;
        if (s[0] == '\r' && s[1] == '\n') {
            key = C64K_RETURN;
            s += 2;
        } else if (s[0] == 0xC2 && s[1] == 0xA3) {   /* £ */
            key = C64K_POUND;
            s += 2;
        } else if (*s >= 0x80) {                      /* skip remaining non-ASCII */
            s++;
            while ((*s & 0xC0) == 0x80) s++;
        } else {
            key = c64_ascii_key(*s);
            s++;
        }
        if (key < 0) continue;
        if (!typer_push_key(&h->typer, key)) break;
        n++;
    }
    pthread_mutex_unlock(&h->lock);
    return n;
}

int c64host_load_prg(c64host *h, const uint8_t *data, size_t len, int run)
{
    if (!data || len < 3) return -1;
    uint8_t *copy = malloc(len);
    if (!copy) return -1;
    memcpy(copy, data, len);
    pthread_mutex_lock(&h->lock);
    if (run) start_fresh_locked(h);
    free(h->prg);
    h->prg = copy;
    h->prg_len = len;
    h->prg_run = run;
    pthread_mutex_unlock(&h->lock);
    return 0;
}

/* ---------- SID music ---------- */

int c64host_play_sid(c64host *h, const uint8_t *data, size_t len, int song)
{
    psid_info info;
    if (psid_parse(data, len, &info) != 0 || info.basic) return -1;
    uint8_t *copy = malloc(len);
    if (!copy) return -1;
    memcpy(copy, data, len);
    pthread_mutex_lock(&h->lock);
    int playing = h->sid_playing && h->m.vic.ntsc == info.ntsc;
    if (!playing) {
        c64_set_ntsc(&h->m, info.ntsc);         /* the speed the tune was made for */
        reset_locked(h);                        /* clean start up to READY. */
    }
    free(h->sid);
    h->sid = copy;
    h->sid_len = len;
    h->sid_song = song;
    if (playing) h->sid_playing = c64_play_psid(&h->m, h->sid, h->sid_len, song) == 0;
    else h->sid_pending = 1;
    pthread_mutex_unlock(&h->lock);
    return 0;
}

/* ---------- Disk ---------- */

/* the disk goes to the traps or into the real drive */
static void mount_locked(c64host *h)
{
    d64 *disk = h->disk.data ? &h->disk : NULL;
    if (h->true_drive) {
        c64_attach_disk(&h->m, NULL);
        drive1541_insert(h->drive, disk);
        return;
    }
    c64_attach_disk(&h->m, disk);
    if (!disk || set_dos_locked(h, wants_own_dos(h)) != 0) return;
    drive1541_insert(h->drive, disk);           /* the real one has it, too, in case it is needed */
    if (h->m.spare) c64_spare_disk(&h->m);
    else c64_attach_spare(&h->m, h->drive);
}

static void unmount_locked(c64host *h)
{
    if (h->drive) drive1541_eject(h->drive);
    c64_attach_disk(&h->m, NULL);
}

int c64host_insert_disk(c64host *h, const uint8_t *data, size_t len, int autostart)
{
    d64 nd = { 0 };
    if (d64_open(&nd, data, len) != 0) return -1;
    pthread_mutex_lock(&h->lock);
    unmount_locked(h);
    d64_free(&h->disk);
    h->disk = nd;
    mount_locked(h);
    if (autostart) start_fresh_locked(h);
    h->autostart = autostart ? "LOAD\"*\",8,1\r" : NULL;
    h->autorun = autostart != 0;
    pthread_mutex_unlock(&h->lock);
    return 0;
}

int c64host_new_disk(c64host *h, const char *name)
{
    d64 nd = { 0 };
    if (d64_format(&nd, name, "01") != 0) return -1;
    nd.dirty = 1;                               /* create as a file right away */
    pthread_mutex_lock(&h->lock);
    unmount_locked(h);
    d64_free(&h->disk);
    h->disk = nd;
    mount_locked(h);
    pthread_mutex_unlock(&h->lock);
    return 0;
}

/* ---------- Tape ---------- */

int c64host_insert_tape(c64host *h, const uint8_t *data, size_t len, int autostart)
{
    t64_entry dir[1];
    if (!data || t64_dir(data, len, dir, 1) < 1) return -1;
    uint8_t *copy = malloc(len);
    if (!copy) return -1;
    memcpy(copy, data, len);
    pthread_mutex_lock(&h->lock);
    free(h->tape);
    h->tape = copy;
    h->tape_len = len;
    if (autostart) start_fresh_locked(h);
    h->autostart = autostart ? "LOAD\r" : NULL;
    h->autorun = autostart != 0;
    pthread_mutex_unlock(&h->lock);
    return 0;
}

void c64host_eject_tape(c64host *h)
{
    pthread_mutex_lock(&h->lock);
    free(h->tape);
    h->tape = NULL;
    h->tape_len = 0;
    pthread_mutex_unlock(&h->lock);
}

int c64host_tape_name(c64host *h, char *out, size_t len)
{
    pthread_mutex_lock(&h->lock);
    int rc = h->tape ? t64_tape_name(h->tape, h->tape_len, out, len) : 0;
    pthread_mutex_unlock(&h->lock);
    return rc;
}

void c64host_eject_disk(c64host *h)
{
    pthread_mutex_lock(&h->lock);
    unmount_locked(h);
    d64_free(&h->disk);
    pthread_mutex_unlock(&h->lock);
}

int c64host_disk_name(c64host *h, char *out, size_t len)
{
    char name[17] = "";
    pthread_mutex_lock(&h->lock);
    int have = h->disk.data != NULL;
    if (have) d64_disk_name(&h->disk, name);
    pthread_mutex_unlock(&h->lock);
    if (out && len) {
        strncpy(out, name, len - 1);
        out[len - 1] = 0;
    }
    return have;
}

uint8_t *c64host_take_dirty_disk(c64host *h, size_t *len)
{
    uint8_t *copy = NULL;
    pthread_mutex_lock(&h->lock);
    if (h->true_drive) drive1541_flush(h->drive);   /* written tracks back into the image */
    if (h->disk.data && h->disk.dirty && (copy = malloc(h->disk.size)) != NULL) {
        memcpy(copy, h->disk.data, h->disk.size);
        *len = h->disk.size;
        h->disk.dirty = 0;
    }
    pthread_mutex_unlock(&h->lock);
    return copy;
}

int c64host_disk_event(c64host *h)
{
    pthread_mutex_lock(&h->lock);
    int r = h->m.disk_result;
    h->m.disk_result = 0;
    pthread_mutex_unlock(&h->lock);
    return r;
}

/* ---------- Joystick and snapshots ---------- */

void c64host_joystick(c64host *h, int port, int bits)
{
    if (port != 1 && port != 2) return;
    pthread_mutex_lock(&h->lock);
    h->joy[port - 1] = bits & 0x1F;
    joystick_apply(h, port - 1);
    pthread_mutex_unlock(&h->lock);
}

int c64host_joystick_bits(c64host *h, int port)
{
    if (port != 1 && port != 2) return 0;
    pthread_mutex_lock(&h->lock);
    int bits = h->joy[port - 1] | h->pulse[port - 1];
    pthread_mutex_unlock(&h->lock);
    return bits;
}

static int clamp(int v, int limit)
{
    return v < -limit ? -limit : v > limit ? limit : v;
}

void c64host_mouse(c64host *h, int port)
{
    pthread_mutex_lock(&h->lock);
    h->mouse_port = port;
    h->mouse_dx = h->mouse_dy = 0;
    h->mouse_to = h->mouse_want = h->mouse_click = h->mouse_now = 0;
    mouse_apply(h);
    pthread_mutex_unlock(&h->lock);
}

int c64host_mouse_state(c64host *h, int *x, int *y)
{
    pthread_mutex_lock(&h->lock);
    int state = mouse_in(h) == 0 ? C64HOST_MOUSE_NONE : h->geos ? C64HOST_MOUSE_POINTER : C64HOST_MOUSE_MOVES, gx, gy;
    if (state == C64HOST_MOUSE_POINTER && geos_pointer(&h->m, &gx, &gy)) {
        if (x) *x = gx;
        if (y) *y = gy;
    }
    pthread_mutex_unlock(&h->lock);
    return state;
}

static double limited(double v, double max) { return v < -max ? -max : v > max ? max : v; }

void c64host_mouse_move(c64host *h, double dx, double dy)
{
    pthread_mutex_lock(&h->lock);
    if (mouse_in(h)) {
        double max = h->geos ? 320 : 120;       /* a longer way than that would lag behind */
        h->mouse_dx = limited(h->mouse_dx + dx, max);
        h->mouse_dy = limited(h->mouse_dy + dy, max);
    }
    pthread_mutex_unlock(&h->lock);
}

void c64host_mouse_to(c64host *h, int x, int y)
{
    pthread_mutex_lock(&h->lock);
    if (mouse_in(h) && h->geos) {
        h->mouse_to = 1;
        h->mouse_tx = x;
        h->mouse_ty = y;
        h->mouse_dx = h->mouse_dy = 0;
    }
    pthread_mutex_unlock(&h->lock);
}

void c64host_mouse_button(c64host *h, int button, int down)
{
    pthread_mutex_lock(&h->lock);
    if (mouse_in(h) && (button == C64_MOUSE_LEFT || button == C64_MOUSE_RIGHT)) {
        if (down && !(h->mouse_want & button)) h->mouse_click |= button;
        h->mouse_want = down ? h->mouse_want | button : h->mouse_want & ~button;
    }
    pthread_mutex_unlock(&h->lock);
}

void c64host_joystick_stick(c64host *h, int port, int x, int y)
{
    if (port != 1 && port != 2) return;
    pthread_mutex_lock(&h->lock);
    h->stick[port - 1][0] = clamp(x, 256);
    h->stick[port - 1][1] = clamp(y, 256);
    pthread_mutex_unlock(&h->lock);
}

void c64host_joystick_slide(c64host *h, int port, int dx, int dy)
{
    if (port != 1 && port != 2) return;
    pthread_mutex_lock(&h->lock);
    int *s = h->slide[port - 1];
    s[0] = clamp(s[0] + clamp(dx, C64HOST_SLIDE_MAX), C64HOST_SLIDE_MAX);
    s[1] = clamp(s[1] + clamp(dy, C64HOST_SLIDE_MAX), C64HOST_SLIDE_MAX);
    pthread_mutex_unlock(&h->lock);
}

void c64host_joystick_stop(c64host *h)
{
    pthread_mutex_lock(&h->lock);
    memset(h->stick, 0, sizeof h->stick);
    memset(h->slide, 0, sizeof h->slide);
    for (int p = 0; p < 2; p++) {
        h->pulse[p] = 0;
        joystick_apply(h, p);
    }
    pthread_mutex_unlock(&h->lock);
}

/* With the real 1541 the snapshot carries its state behind the machine:
 * "1541", size, layout (32 bit each), the state. Size and layout tell if it had
 * our own DOS. */
#define DRIVE_BLOCK_HEADER 12

static size_t drive_block_at(const uint8_t *data, size_t len)
{
    size_t n = c64_snapshot_size();
    if (len < n + DRIVE_BLOCK_HEADER || memcmp(data + n, "1541", 4) != 0) return 0;
    return n;
}

/* the DOS that a drive block was saved with: 1 = ours, 0 = the original (or an
 * older version of either: then *fits is 0) */
static int dos_of_block(const uint8_t *b, size_t len, int *fits)
{
    uint32_t size = 0, layout = 0;
    for (int k = 0; k < 4; k++) {
        size |= (uint32_t)b[4 + k] << (8 * k);
        layout |= (uint32_t)b[8 + k] << (8 * k);
    }
    int own = size > drive1541_state_size(0);
    *fits = size == drive1541_state_size(own) && layout == drive1541_state_layout(own) && len >= DRIVE_BLOCK_HEADER + size;
    return own;
}

uint8_t *c64host_snapshot_save(c64host *h, size_t *len)
{
    pthread_mutex_lock(&h->lock);
    size_t core = c64_snapshot_size();
    int with_drive = h->true_drive || h->m.spare_loaded;    /* also when a program has only prepared it */
    int own = with_drive && h->drive->own_dos;
    size_t n = core + (with_drive ? DRIVE_BLOCK_HEADER + drive1541_state_size(own) : 0);
    uint8_t *buf = malloc(n);
    int rc = -1;
    if (buf) {
        if (h->true_drive) drive1541_flush(h->drive);
        rc = c64_snapshot_save(&h->m, buf, core);
        if (rc == 0 && h->tape) c64_snapshot_set_tape(buf, core, h->tape, h->tape_len);
        if (rc == 0 && with_drive) {
            uint8_t *b = buf + core;
            uint32_t v[2] = { (uint32_t)drive1541_state_size(own), drive1541_state_layout(own) };
            memcpy(b, "1541", 4);
            for (int i = 0; i < 2; i++)
                for (int k = 0; k < 4; k++) b[4 + 4 * i + k] = (uint8_t)(v[i] >> (8 * k));
            drive1541_save_state(h->drive, b + DRIVE_BLOCK_HEADER);
        }
    }
    pthread_mutex_unlock(&h->lock);
    if (rc != 0) {
        free(buf);
        return NULL;
    }
    *len = n;
    return buf;
}

int c64host_snapshot_check(c64host *h, const uint8_t *data, size_t len, c64_snapinfo *info)
{
    c64_snapinfo tmp;
    if (!info) info = &tmp;
    size_t core = drive_block_at(data, len);
    if (c64_snapshot_info(data, core ? core : len, info) != 0) return C64SNAP_NOT_SNAPSHOT;
    if (!info->compatible) return C64SNAP_INCOMPATIBLE;
    int flags = 0;
    pthread_mutex_lock(&h->lock);
    for (int i = 0; i < 3; i++)
        if (info->rom_crc[i] && info->rom_crc[i] != c64_rom_crc(&h->m, i)) flags |= C64SNAP_OTHER_ROMS;
    if (flags && h->roms >= 0 && roms_of_locked(h, info) >= 0) flags = 0;      /* loading switches to them */
    if (info->has_disk) {
        char name[17] = "", id[3] = "";
        if (h->disk.data) {
            d64_disk_name(&h->disk, name);
            d64_disk_id(&h->disk, id);
        }
        if (!h->disk.data || strcmp(name, info->disk_name) != 0 || strcmp(id, info->disk_id) != 0)
            flags |= C64SNAP_DISK_MISSING;
    }
    if (info->has_tape && (!h->tape || c64_crc32(h->tape, h->tape_len) != info->tape_crc))
        flags |= C64SNAP_TAPE_MISSING;
    if (info->sid_model >= 0 && info->sid_model != h->m.sid.model) flags |= C64SNAP_OTHER_SID;
    int fits;
    if (core && !h->drive_rom && !dos_of_block(data + core, len - core, &fits)) flags |= C64SNAP_NEEDS_1541;
    pthread_mutex_unlock(&h->lock);
    return flags;
}

int c64host_tape_ident(const uint8_t *data, size_t len, uint32_t *crc)
{
    t64_entry dir[1];
    if (!data || t64_dir(data, len, dir, 1) < 1) return -1;
    *crc = c64_crc32(data, len);
    return 0;
}

int c64host_disk_ident(const uint8_t *data, size_t len, char *name, char *id)
{
    d64 d = { 0 };
    if (d64_open(&d, data, len) != 0) return -1;
    d64_disk_name(&d, name);
    d64_disk_id(&d, id);
    d64_free(&d);
    return 0;
}

void c64host_sid_model(c64host *h, int model)
{
    pthread_mutex_lock(&h->lock);
    sid_set_model(&h->m.sid, model);
    pthread_mutex_unlock(&h->lock);
}

int c64host_snapshot_load(c64host *h, const uint8_t *data, size_t len)
{
    pthread_mutex_lock(&h->lock);
    uint8_t sid_model = h->m.sid.model;                    /* setting, not part of the snapshot */
    size_t core = drive_block_at(data, len);
    c64_snapinfo info;
    int before = h->roms;
    if (before >= 0 && c64_snapshot_info(data, core ? core : len, &info) == 0 && info.compatible) {
        int set = roms_of_locked(h, &info);
        if (set >= 0 && set != before) set_roms_locked(h, set);
    }
    int rc = c64_snapshot_load(&h->m, data, core ? core : len);
    sid_set_model(&h->m.sid, sid_model);
    if (rc == 0) {
        /* the real 1541: its state if saved with it, otherwise it starts anew */
        const uint8_t *b = core ? data + core : NULL;
        int fits = 0, own = b ? dos_of_block(b, len - core, &fits) : 0;
        if (fits && set_dos_locked(h, own) == 0) {
            if (!h->true_drive) switch_drive_locked(h, 1);
            drive1541_load_state(h->drive, b + DRIVE_BLOCK_HEADER);
        } else if (h->true_drive != h->drive_choice) {
            switch_drive_locked(h, h->drive_choice);
        } else if (h->true_drive) {
            drive1541_reset(h->drive);
        }
        /* keys and RESTORE belong to the computer, not to the snapshot */
        h->qhead = h->qtail = 0;
        h->nheld = 0;
        h->host_shift = 0;
        memset(h->matrix, 0, sizeof h->matrix);
        memset(h->m.keys, 0, sizeof h->m.keys);
        memset(h->key_free, 0, sizeof h->key_free);
        c64_restore(&h->m, 0);
        h->restore_down = 0;
        joystick_apply(h, 0);
        joystick_apply(h, 1);
        mouse_reset(h);
        h->m.disk_result = 0;
        typer_init(&h->typer);
        h->autostart = NULL;
        h->autorun = 0;
        h->sid_pending = h->sid_playing = 0;
        h->vic_frames = h->m.vic.frames;
        h->ready_seen = screen_has_ready(&h->m);
        h->used = 1;
    }
    pthread_mutex_unlock(&h->lock);
    return rc;
}

const uint8_t *c64host_frame(c64host *h, uint64_t *seq)
{
    pthread_mutex_lock(&h->lock);
    if (h->ready_seq != h->front_seq) {
        uint8_t *t = h->front;
        h->front = h->ready;
        h->ready = t;
        h->front_seq = h->ready_seq;
    }
    if (seq) *seq = h->front_seq;
    const uint8_t *p = h->front;
    pthread_mutex_unlock(&h->lock);
    return p;
}

int c64host_ready(c64host *h)
{
    pthread_mutex_lock(&h->lock);
    int r = h->ready_seen;
    pthread_mutex_unlock(&h->lock);
    return r;
}

uint8_t c64host_ram(c64host *h, uint16_t addr)
{
    pthread_mutex_lock(&h->lock);
    uint8_t v = h->m.ram[addr];
    pthread_mutex_unlock(&h->lock);
    return v;
}

uint64_t c64host_frames(c64host *h)
{
    pthread_mutex_lock(&h->lock);
    uint64_t f = h->frame;
    pthread_mutex_unlock(&h->lock);
    return f;
}
