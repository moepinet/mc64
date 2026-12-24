/* speed.c - time for some calls: original KERNAL and the other one that is built in
 *   speed [dos.rom]    dos.rom: ROM for the drive of the second one, else both have the original */
#include "c64.h"
#include "d64.h"
#include "drive1541.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static c64 *M[2];
static long call(c64 *m, uint16_t addr, int a, int x, int y)
{
    static const uint8_t stop[] = { 0x4C, 0x40, 0x03 };
    memcpy(&m->ram[0x340], stop, 3);
    while (!cpu_at_fetch(&m->cpu)) c64_tick(m);
    m->cpu.s = 0xF0; m->ram[0x1F2] = 0x03; m->ram[0x1F1] = 0x3F;
    m->cpu.a = (uint8_t)a; m->cpu.x = (uint8_t)x; m->cpu.y = (uint8_t)y; m->cpu.p = 0x20; m->cpu.pc = addr;
    long n = 0;
    do c64_tick(m); while (!(cpu_at_fetch(&m->cpu) && m->cpu.pc == 0x340 && m->cpu.s == 0xF2) && ++n < 100000000);
    return n;
}
int main(int argc, char **argv)
{
    static drive1541 drive[2]; static d64 disk[2]; static uint8_t rom[2][16384], data[20002]; char err[512]; int wrong = 0;
    long t[8][2];
    drive1541_find_rom("roms", rom[0]);
    memcpy(rom[1], rom[0], sizeof rom[1]);
    if (argc > 1) {
        FILE *f = fopen(argv[1], "rb");
        if (!f || fread(rom[1], 1, sizeof rom[1], f) != sizeof rom[1]) { fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
        fclose(f);
    }
    for (int i = 0; i < 20002; i++) data[i] = (uint8_t)(i * 7);
    data[0] = 0; data[1] = 0x20;
    for (int k = 0; k < 2; k++) {
        c64 *m = M[k] = calloc(1, sizeof(c64)); c64_init(m);
        if (k) c64_load_builtin_roms(m); else c64_load_roms(m, "roms", err, sizeof err, NULL, 0);
        d64_format(&disk[k], "SPEED", "SP"); d64_save(&disk[k], (const uint8_t *)"BIG", 3, data, sizeof data);
        drive1541_init(&drive[k]); drive1541_load_rom(&drive[k], rom[k], sizeof rom[k]); c64_attach_drive(m, &drive[k]); drive1541_insert(&drive[k], &disk[k]);
        c64_reset(m);
        long n = 0; while (!(m->ram[0xCC] == 0 && m->ram[0x2B] == 1 && cpu_at_fetch(&m->cpu)) && ++n < 9000000) c64_tick(m);
        t[0][k] = n;
        c64_run(m, 3000000);
        m->ram[0xCC] = 1;
        call(m, 0xE544, 0, 0, 0);
        t[1][k] = 0; for (int i = 0; i < 400; i++) t[1][k] += call(m, 0xFFD2, 'A' + i % 26, 0, 0);
        for (int i = 0; i < 25; i++) call(m, 0xFFD2, 13, 0, 0);
        t[2][k] = 0; for (int i = 0; i < 50; i++) t[2][k] += call(m, 0xFFD2, 13, 0, 0);
        memcpy(&m->ram[0x380], "BIG", 3);
        call(m, 0xFFBD, 3, 0x80, 3); call(m, 0xFFBA, 1, 8, 1); call(m, 0xFF90, 0, 0, 0);
        t[3][k] = call(m, 0xFFD5, 0, 0, 0);
        printf("%s: end $%02X%02X, status %02X, %s\n", k ? "machine code" : "original", m->ram[0xAF], m->ram[0xAE], m->ram[0x90], memcmp(&m->ram[0x2000], data + 2, 20000) ? "WRONG" : "data right");
        wrong |= memcmp(&m->ram[0x2000], data + 2, 20000) != 0;
        t[4][k] = 0; for (int i = 0; i < 100; i++) { c64_run(m, 777); t[4][k] += call(m, 0xFF9F, 0, 0, 0); }
    }
    static const char *const names[] = { "start until the prompt", "print a character (400)", "print RETURN with scrolling (50)", "LOAD 20000 bytes", "SCNKEY without a key (100)" };
    static const int per[] = { 1, 400, 50, 1, 100 };
    for (int i = 0; i < 5; i++) printf("%-34s %10ld %10ld  %.2f\n", names[i], t[i][0] / per[i], t[i][1] / per[i], (double)t[i][1] / t[i][0]);
    return wrong;
}
