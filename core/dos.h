/*
 * dos.h - our own DOS for the real 1541: the operating system of the floppy
 * drive as part of the emulator, so that no original ROM is needed.
 *
 * It works like our KERNAL (kernal.h): the ROM image has only the well-known
 * entry points. There the drive's CPU finds an opcode that no program uses and
 * the number of a function in dos.c. The functions work with the hardware of
 * the drive like a program would: serial bus, stepper motor, head and SYNC.
 */
#ifndef DOS_H
#define DOS_H

#include <stdint.h>

struct drive1541;

#define DOS_OPCODE 0x02
#define DOS_LEVELS 14

/* An open file or buffer, one for each secondary address 0-14 */
typedef struct dos_channel {
    uint8_t mode, type;         /* what it is used for, type of the file (1 = SEQ ...) */
    uint8_t buffer;             /* 0-3 */
    uint8_t track, sector;      /* the block in the buffer */
    uint8_t changed;            /* it has to be written */
    uint8_t last_track, last_sector;    /* writing: the block before */
    uint8_t finished;           /* the last byte has been read */
    uint8_t fresh;              /* a buffer (or a file of one byte), nothing read or written yet */
    uint8_t replace;            /* "@": the old file goes when this one is closed */
    uint16_t pos, end;          /* next byte, last valid one */
    uint8_t first_track, first_sector;
    uint8_t dir_sector, dir_entry;
    uint16_t blocks;
    uint8_t length;             /* REL: bytes in a record, */
    uint8_t loaded;             /* the current one is in records[], */
    uint8_t offset, last;       /* place in it, its last byte that is not 0, */
    uint8_t written;            /* something new is in it, */
    uint8_t grown;              /* the directory has to get the number of blocks; */
    uint8_t side_track, side_sector;    /* first side sector; */
    uint32_t record;            /* the number of the record (from 0), */
    int block;                  /* the data block in the buffer (from 0) */
} dos_channel;

/* What the DOS keeps besides the drive's RAM. A snapshot has it, but only the
 * same version of dos.c goes on with it ("at" are lines in there). */
typedef struct dos_state {
    int at[3 * DOS_LEVELS];     /* where waiting functions go on: DOS, controller, the latter
                                 * for a program in the RAM */
    uint64_t since[3 * DOS_LEVELS];
    int saved[DOS_LEVELS];      /* the same while a program in the RAM runs */
    int running;

    /* serial bus */
    uint8_t attention, under_atn, listening, talking, sa, opening;
    uint8_t byte, eoi, aborted, bit, last, kept;
    uint8_t pending;            /* 1 + channel: an OPEN or a command (15) has arrived */

    /* controller */
    uint8_t sensor, settle, header[10], gcr[330];
    int job, tries, i, n, want_track, want_sector, error, idle;

    /* files */
    int result, attempts;       /* error number of the last job, 0 = ok */
    uint8_t mounted, bam_changed, used[4];
    uint8_t aux[256];           /* buffer 5: blocks of the directory */
    uint8_t records[4][256];    /* REL: the current record of the channel with this buffer */
    int aux_track, aux_sector;  /* the block in aux */
    uint8_t ahead[256];         /* the next block of a file that is read, */
    uint8_t ahead_job, ahead_at[2];     /* its job and where it is */
    int dir_sector, dir_entry, dir_end, free_sector, free_entry;
    int t, s, t2, s2, k, m, count, c, r; /* what the functions have to remember */
    uint8_t part[6], part_len[6];       /* names in the command: place, length */
    int parts, equals, len;
    uint8_t mode, type, record_len, replace, last_track, last_sector;
    dos_channel ch[18];         /* 16 and 17: for the DOS itself */
    uint8_t first_program;      /* find() takes only a PRG */
    uint8_t message[260];       /* what channel 15 has to say */
    int message_pos, message_end;
    uint8_t line[40];           /* of the directory */
    int line_pos, line_end, listing;
    uint8_t list_command[42];   /* "$..." and the place in the directory, while other orders come */
    int list_len, list_sector, list_entry;
    uint8_t failed;             /* the LED flashes */
} dos_state;

uint32_t dos_state_id(void);
int dos_state_ok(const dos_state *s);

/* The ROM image, and 1 if an image is ours */
void dos_make_rom(uint8_t rom[16384]);
int dos_is_own(const uint8_t *rom);

/* The CPU is about to fetch DOS_OPCODE at PC: carry out the function */
void dos_run(struct drive1541 *d);

#endif
