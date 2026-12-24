/*
 * c64cli.c – the C64 on the command line (no graphics).
 *
 *   c64cli [-r romdir] [-d disk.d64] [-T tape.t64] [-p file.prg] [-t text] [-s seconds]
 *          [-o image.png] [-w sound.wav] [-i]
 *
 *   -r  directory with basic, kernal, chargen; "builtin" = our own ROMs, part
 *       of the program (default: roms, without files there the built-in ones)
 *   -d  disk in drive 8 (LOAD/SAVE; the file itself stays unchanged)
 *   -1  real 1541 instead of the fast image traps, at the original speed
 *       (it also takes over by itself when a program needs it; with the DOS ROM
 *       from romdir, e.g. 1541.rom or dos1541, otherwise and
 *       with the built-in ROMs with our own DOS)
 *   -T  tape in the datasette (.t64): LOAD on device 1, e.g. -t 'LOAD\nRUN\n'
 *   -S  play a SID music file (.sid), -n song number (default: start song);
 *       with -s seconds and -w save as WAV
 *   -p  load a .prg directly into memory after start
 *   -t  type text as soon as READY. appears; \n = RETURN, \e = RUN/STOP,
 *       \w = wait 1 s
 *   -s  without -t/-p/-i: run this long; with -t: keep running this long afterwards
 *   -w  save the sound as WAV (16 bit, mono, 44.1 kHz)
 *   -o  at the end save the last completed frame as PNG (384 × 272)
 *   -m  SID chip 6581 (default) or 8580
 *   -i  interactive in real time in the terminal (Esc = RUN/STOP,
 *       Ctrl-R = RESTORE, arrow keys = cursor, F1-F4 = F1/F3/F5/F7,
 *       Ctrl-C = quit)
 *
 * At the end the screen memory is printed as text.
 */
#include "c64.h"
#include "c64keys.h"
#include "d64.h"
#include "drive1541.h"
#include "psid.h"
#include "png.h"
#include "t64.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define FRAME_CYCLES (C64_PAL_LINES * C64_PAL_LINE_CYCLES)

static c64 machine;
static uint8_t *tape;           /* T64 image in the datasette */
static size_t tape_len;
static c64_typer typer;

/* ---------- Screen ---------- */

/* screen code -> UTF-8 */
static const char *screen_char(uint8_t code, int lowercase, char buf[2])
{
    code &= 0x7F;
    if (code < 0x20) {
        switch (code) {
        case 0x00: return "@";
        case 0x1B: return "[";
        case 0x1C: return "£";
        case 0x1D: return "]";
        case 0x1E: return "↑";
        case 0x1F: return "←";
        default:
            buf[0] = (char)((lowercase ? 'a' : 'A') + code - 1);
            buf[1] = 0;
            return buf;
        }
    }
    if (code < 0x40) { buf[0] = (char)code; buf[1] = 0; return buf; }
    if (lowercase && code >= 0x41 && code <= 0x5A) {
        buf[0] = (char)('A' + code - 0x41); buf[1] = 0; return buf;
    }
    switch (code) {
    case 0x40: return "─";
    case 0x5B: return "┼";
    case 0x5D: return "│";
    case 0x60: return " ";
    case 0x66: return "▒";
    default:   return "·";   /* remaining graphics characters */
    }
}

static const uint8_t *screen_ram(const c64 *m)
{
    return &m->ram[c64_screen_addr(m)];
}

static int screen_has_ready(const c64 *m)
{
    static const uint8_t ready[] = { 0x12, 0x05, 0x01, 0x04, 0x19, 0x2E };  /* READY. */
    const uint8_t *s = screen_ram(m);
    for (int i = 0; i + (int)sizeof ready <= 1000; i++) {
        if (memcmp(&s[i], ready, sizeof ready) == 0) return 1;
    }
    return 0;
}

static void print_screen(const c64 *m, int ansi)
{
    int lowercase = (m->vic.reg[0x18] & 0x02) != 0;
    const uint8_t *s = screen_ram(m);
    char buf[2];
    printf("+----------------------------------------+\n");
    for (int row = 0; row < 25; row++) {
        putchar('|');
        for (int col = 0; col < 40; col++) {
            uint8_t code = s[row * 40 + col];
            const char *ch = screen_char(code, lowercase, buf);
            if ((code & 0x80) && ansi) printf("\033[7m%s\033[0m", ch);
            else if (code & 0x80) fputs((code & 0x7F) == 0x20 ? "█" : ch, stdout);
            else fputs(ch, stdout);
        }
        printf("|\n");
    }
    printf("+----------------------------------------+\n");
}

/* ---------- Sound as WAV ---------- */

static FILE *wav;
static uint32_t wav_samples;

static void put_le(uint8_t *p, uint32_t v, int n)
{
    for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void wav_header(uint32_t samples)
{
    uint8_t h[44];
    memcpy(h, "RIFF", 4);  put_le(h + 4, 36 + samples * 2, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le(h + 16, 16, 4); put_le(h + 20, 1, 2); put_le(h + 22, 1, 2);
    put_le(h + 24, C64_SAMPLE_RATE, 4); put_le(h + 28, C64_SAMPLE_RATE * 2, 4);
    put_le(h + 32, 2, 2);  put_le(h + 34, 16, 2);
    memcpy(h + 36, "data", 4); put_le(h + 40, samples * 2, 4);
    fseek(wav, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, wav);
    fseek(wav, 0, SEEK_END);
}

static void drain_audio(void)
{
    int16_t s[1024];
    int n;
    while ((n = sid_read_samples(&machine.sid, s, 1024)) > 0) {
        if (!wav) continue;
        uint8_t b[2048];
        for (int i = 0; i < n; i++) put_le(b + 2 * i, (uint16_t)s[i], 2);
        fwrite(b, 2, (size_t)n, wav);
        wav_samples += (uint32_t)n;
    }
}

static void run_frame(void)
{
    typer_frame(&typer, &machine);
    if (tape) c64_run_tape(&machine, FRAME_CYCLES, tape, tape_len);
    else c64_run(&machine, FRAME_CYCLES);
    drain_audio();
}

static int save_png(const char *path)
{
    static uint8_t rgb[VIC_VIEW_W * VIC_VIEW_H * 3];
    const uint8_t *fb = vic_frame(&machine.vic);
    for (int y = 0; y < VIC_VIEW_H; y++) {
        for (int x = 0; x < VIC_VIEW_W; x++) {
            uint8_t c = fb[(VIC_VIEW_Y0 + y) * VIC_LINE_PIXELS + VIC_VIEW_X0 + x] & 0x0F;
            memcpy(&rgb[(y * VIC_VIEW_W + x) * 3], vic_palette[c], 3);
        }
    }
    if (png_write_rgb(path, VIC_VIEW_W, VIC_VIEW_H, rgb) != 0) {
        fprintf(stderr, "%s: cannot write\n", path);
        return -1;
    }
    return 0;
}

/* ---------- interactive ---------- */

static struct termios saved_tio;
static int raw_active;

static void raw_off(void)
{
    if (!raw_active) return;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved_tio);
    printf("\033[?25h\n");
    fflush(stdout);
    raw_active = 0;
}

static void on_signal(int sig)
{
    raw_off();
    signal(sig, SIG_DFL);
    raise(sig);
}

static int raw_on(void)
{
    struct termios t;
    if (tcgetattr(STDIN_FILENO, &saved_tio) != 0) return -1;
    t = saved_tio;
    t.c_lflag &= (tcflag_t)~(ECHO | ICANON | ISIG | IEXTEN);
    t.c_iflag &= (tcflag_t)~(IXON | ICRNL | INLCR | BRKINT | ISTRIP);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &t) != 0) return -1;
    raw_active = 1;
    atexit(raw_off);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    return 0;
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

/* Read input; returns 0 if the program should quit. */
static int handle_input(int *restore_frames)
{
    unsigned char buf[64];
    ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
    for (ssize_t i = 0; i < n; i++) {
        unsigned char ch = buf[i];
        if (ch == 0x03) return 0;                       /* Ctrl-C */
        if (ch == 0x12) {                               /* Ctrl-R */
            c64_restore(&machine, 1);
            *restore_frames = 2;
            continue;
        }
        if (ch == 0x1B && i + 1 < n && (buf[i + 1] == '[' || buf[i + 1] == 'O')) {
            /* control sequence: ESC [ number ; number final-char */
            ssize_t j = i + 2;
            int num = 0, key = -1;
            while (j < n && ((buf[j] >= '0' && buf[j] <= '9') || buf[j] == ';')) {
                if (buf[j] == ';') num = 0; else num = num * 10 + (buf[j] - '0');
                j++;
            }
            if (j >= n) break;                          /* incomplete */
            i = j;
            switch (buf[j]) {
            case 'A': key = C64K_CRSR_DOWN | C64_SHIFTED; break;
            case 'B': key = C64K_CRSR_DOWN; break;
            case 'C': key = C64K_CRSR_RIGHT; break;
            case 'D': key = C64K_CRSR_RIGHT | C64_SHIFTED; break;
            case 'H': key = C64K_HOME; break;
            case 'F': key = C64K_HOME | C64_SHIFTED; break;   /* End = CLR */
            case 'P': key = C64K_F1; break;
            case 'Q': key = C64K_F3; break;
            case 'R': key = C64K_F5; break;
            case 'S': key = C64K_F7; break;
            case '~':
                switch (num) {
                case 1: case 7: key = C64K_HOME; break;
                case 4: case 8: key = C64K_HOME | C64_SHIFTED; break;
                case 2: key = C64K_DEL | C64_SHIFTED; break;      /* Ins = INST */
                case 3: key = C64K_DEL; break;
                case 11: key = C64K_F1; break;
                case 12: key = C64K_F3; break;
                case 13: key = C64K_F5; break;
                case 14: key = C64K_F7; break;
                default: break;
                }
                break;
            default: break;
            }
            if (key >= 0) typer_push_key(&typer, key);
            continue;
        }
        if (ch == 0x1B) {                               /* Esc alone */
            typer_push_key(&typer, C64K_RUNSTOP);
            continue;
        }
        int key = c64_ascii_key(ch);
        if (key >= 0) typer_push_key(&typer, key);
    }
    return 1;
}

static void interactive(void)
{
    if (raw_on() != 0) {
        fprintf(stderr, "No terminal for -i\n");
        return;
    }
    printf("\033[2J\033[?25l");
    uint8_t last[1000] = {0};
    int first = 1, restore_frames = 0;
    double frame_s = (double)FRAME_CYCLES / C64_PAL_HZ;
    double next = now_s();
    for (;;) {
        if (!handle_input(&restore_frames)) break;
        if (restore_frames > 0 && --restore_frames == 0) c64_restore(&machine, 0);
        run_frame();
        const uint8_t *s = screen_ram(&machine);
        if (first || memcmp(last, s, sizeof last) != 0) {
            memcpy(last, s, sizeof last);
            first = 0;
            printf("\033[H");
            print_screen(&machine, 1);
            printf(" Esc = RUN/STOP  Ctrl-R = RESTORE  Ctrl-C = quit\n");
            fflush(stdout);
        }
        next += frame_s;
        double wait = next - now_s();
        if (wait > 0) {
            struct timespec ts = { (time_t)wait, (long)((wait - (time_t)wait) * 1e9) };
            nanosleep(&ts, NULL);
        } else if (wait < -0.2) {
            next = now_s();                              /* too far behind */
        }
    }
    raw_off();
}

/* ---------- Main program ---------- */

/* resolve "\n", "\r" and "\\" in the -t text */
static void unescape(const char *in, char *out, size_t outlen)
{
    size_t o = 0;
    for (; *in && o + 1 < outlen; in++) {
        if (in[0] == '\\' && in[1]) {
            in++;
            out[o++] = (*in == 'n' || *in == 'r') ? '\n' : (*in == 'e') ? 0x1B
                     : (*in == 'w') ? 0x01 : *in;
        } else {
            out[o++] = *in;
        }
    }
    out[o] = 0;
}

static d64 disk;

static int insert_disk_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "%s: not readable\n", path);
        return -1;
    }
    static uint8_t buf[D64_SIZE_40_ERR + 1];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    if (d64_open(&disk, buf, n) != 0) {
        fprintf(stderr, "%s: not a .d64 image (%zu bytes)\n", path, n);
        return -1;
    }
    if (machine.drive) drive1541_insert(machine.drive, &disk);
    else {
        c64_attach_disk(&machine, &disk);
        drive1541_insert(machine.spare, &disk);
    }
    return 0;
}

static int insert_tape_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "%s: not readable\n", path);
        return -1;
    }
    static uint8_t buf[1 << 20];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    t64_entry dir[T64_MAX_ENTRIES];
    int count = t64_dir(buf, n, dir, T64_MAX_ENTRIES);
    if (count < 1) {
        fprintf(stderr, "%s: not a .t64 image with programs\n", path);
        return -1;
    }
    char name[32];
    t64_tape_name(buf, n, name, sizeof name);
    fprintf(stderr, "%s: tape \"%s\", %d program(s), first at $%04X\n", path, name, count, dir[0].start);
    tape = buf;
    tape_len = n;
    return 0;
}

static int play_sid_file(const char *path, int song)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "%s: not readable\n", path);
        return -1;
    }
    static uint8_t buf[65536 + 0x7C + 2];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    psid_info info;
    if (psid_parse(buf, n, &info) != 0 || c64_play_psid(&machine, buf, n, song) != 0) {
        fprintf(stderr, "%s: not a playable SID file\n", path);
        return -1;
    }
    fprintf(stderr, "SID: %s – %s (%s), song %d of %d, $%04X-$%04X, Init $%04X, Play $%04X\n",
            info.name, info.author, info.released, song >= 1 && song <= info.songs ? song : info.start_song,
            info.songs, info.load, info.end, info.init, info.play);
    return 0;
}

static int load_prg_file(const char *path)
{
    static uint8_t buf[65536 + 2];
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "%s: not readable\n", path);
        return -1;
    }
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    uint16_t start, end;
    if (c64_load_prg(&machine, buf, n, &start, &end) != 0) {
        fprintf(stderr, "%s: not a valid .prg\n", path);
        return -1;
    }
    fprintf(stderr, "%s loaded: $%04X-$%04X\n", path, start, (unsigned)(end - 1));
    return 0;
}

int main(int argc, char **argv)
{
    const char *romdir = NULL, *prg = NULL, *text = NULL, *png = NULL, *wavpath = NULL;
    const char *diskpath = NULL, *sidpath = NULL, *tapepath = NULL;
    int song = 0;
    double seconds = 0;
    int inter = 0, opt, sid_model = SID_6581, real_drive = 0;
    while ((opt = getopt(argc, argv, "r:d:T:p:t:s:o:w:S:n:m:ih1")) != -1) {
        switch (opt) {
        case '1': real_drive = 1; break;
        case 'r': romdir = optarg; break;
        case 'd': diskpath = optarg; break;
        case 'T': tapepath = optarg; break;
        case 'S': sidpath = optarg; break;
        case 'n': song = atoi(optarg); break;
        case 'p': prg = optarg; break;
        case 't': text = optarg; break;
        case 's': seconds = atof(optarg); break;
        case 'o': png = optarg; break;
        case 'w': wavpath = optarg; break;
        case 'i': inter = 1; break;
        case 'm':
            if (strcmp(optarg, "6581") && strcmp(optarg, "8580")) {
                fprintf(stderr, "-m: 6581 or 8580\n");
                return 2;
            }
            sid_model = !strcmp(optarg, "8580") ? SID_8580 : SID_6581;
            break;
        default:
            fprintf(stderr, "Usage: %s [-r romdir] [-d disk.d64] [-T tape.t64] [-p file.prg] [-t text] "
                            "[-s seconds] [-o image.png] [-w sound.wav] [-S song.sid [-n nr]] [-m 6581|8580] [-1] [-i]\n", argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }

    c64_init(&machine);
    sid_set_model(&machine.sid, sid_model);
    typer_init(&typer);
    char err[512], info[512];
    int builtin = romdir && !strcmp(romdir, "builtin"), rc = 0;
    if (!builtin) rc = c64_load_roms(&machine, romdir ? romdir : "roms", err, sizeof err, info, sizeof info);
    if (builtin || (rc != 0 && !romdir)) {
        c64_load_builtin_roms(&machine);
        snprintf(info, sizeof info, "Built-in ROMs\n");
        builtin = 1;
        rc = 0;
    }
    if (!romdir) romdir = "roms";                   /* for the 1541 */
    if (!inter) fputs(info, stderr);
    if (rc != 0) {
        fprintf(stderr, "ROMs: %s\n", err);
        return 1;
    }
    static drive1541 drive;
    if (real_drive || diskpath) {               /* without -1 it only waits until something needs it */
        static uint8_t rom[16384];
        drive1541_init(&drive);
        if (builtin || drive1541_find_rom(romdir, rom) != 0) dos_make_rom(rom);
        drive1541_load_rom(&drive, rom, sizeof rom);
        if (real_drive) c64_attach_drive(&machine, &drive);
        else c64_attach_spare(&machine, &drive);
    }
    c64_reset(&machine);
    if (diskpath && insert_disk_file(diskpath) != 0) return 1;
    if (tapepath && insert_tape_file(tapepath) != 0) return 1;
    if (wavpath) {
        wav = fopen(wavpath, "wb");
        if (!wav) {
            fprintf(stderr, "%s: cannot write\n", wavpath);
            return 1;
        }
        wav_header(0);
    }

    clock_t t0 = clock();
    if (seconds > 0 && !text && !prg && !inter && !sidpath) {
        uint64_t until = (uint64_t)(seconds * C64_PAL_HZ);
        while (machine.cycle < until && !machine.cpu.jammed) run_frame();
    } else {
        uint64_t limit = 10ULL * C64_PAL_HZ;
        while (machine.cycle < limit && !screen_has_ready(&machine) && !machine.cpu.jammed) {
            run_frame();
        }
        if (prg && load_prg_file(prg) != 0) return 1;
        if (sidpath && play_sid_file(sidpath, song) != 0) return 1;
        if (text) {
            char buf[4096];
            unescape(text, buf, sizeof buf);
            for (const char *q = buf; *q; q++) {
                if (*q == 0x01) { typer_push_key(&typer, C64_TYPER_PAUSE); continue; }
                char one[2] = { *q, 0 };
                typer_push_text(&typer, one);
            }
            while (typer_busy(&typer) && !machine.cpu.jammed) run_frame();
        }
        if (inter) {
            interactive();
            return 0;
        }
        uint64_t settle = (uint64_t)((seconds > 0 ? seconds : (text ? 1.0 : 0.5)) * C64_PAL_HZ);
        uint64_t until = machine.cycle + settle;
        while (machine.cycle < until && !machine.cpu.jammed) run_frame();
    }
    double host = (double)(clock() - t0) / CLOCKS_PER_SEC;

    print_screen(&machine, isatty(STDOUT_FILENO));
    if (png && save_png(png) != 0) return 1;
    if (wav) {
        wav_header(wav_samples);
        fclose(wav);
    }
    const cpu6510 *c = &machine.cpu;
    fprintf(stderr, "%.2f s emulated (%llu cycles) in %.3f s; PC=$%04X A=%02X X=%02X Y=%02X "
            "S=%02X P=%02X%s\n",
            (double)machine.cycle / C64_PAL_HZ, (unsigned long long)machine.cycle, host,
            c->pc, c->a, c->x, c->y, c->s, c->p,
            c->jammed ? "  [CPU halted: unknown opcode]" : "");
    if (c->jammed) {
        fprintf(stderr, "Opcode $%02X at $%04X\n", c->ir, c->last_op_pc);
        return 1;
    }
    return screen_has_ready(&machine) ? 0 : 3;
}
