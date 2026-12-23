/*
 * d64.h – 1541 disk image (.d64).
 *
 * Layout: 35 (or 40) tracks, tracks 1–17 with 21 sectors, 18–24 with 19,
 * 25–30 with 18, from 31 on with 17; one sector = 256 bytes. Track 18
 * sector 0 is the BAM (allocation, disk name, ID), from sector 1 on follows
 * the directory with 8 entries of 32 bytes per sector. Files are sector
 * chains: byte 0/1 = next track/sector; track 0 means last sector, byte 1
 * is then the index of the last used byte.
 *
 * Names are PETSCII, padded with $A0.
 */
#ifndef D64_H
#define D64_H

#include <stddef.h>
#include <stdint.h>

#define D64_SIZE_35      174848   /* 683 sectors */
#define D64_SIZE_35_ERR  175531   /* with error bytes */
#define D64_SIZE_40      196608   /* 768 sectors */
#define D64_SIZE_40_ERR  197376

enum { D64_DEL = 0, D64_SEQ = 1, D64_PRG = 2, D64_USR = 3, D64_REL = 4 };

/* What drive 8 keeps while a program talks to it over the serial bus
 * (OPEN, GET#, INPUT#, PRINT#15, error channel). c64.c fills it; d64_open
 * and d64_format clear it, d64_free releases the buffers. */
typedef struct d64_channel {
    uint8_t *buf;       /* bytes the drive sends (file, directory, error text) */
    size_t len, pos;
    uint8_t name[64];   /* what it was opened with (for a real drive that takes over) */
    int namelen;
} d64_channel;

typedef struct d64_drive {
    int listening;      /* addressed with LISTEN */
    int talking;        /* addressed with TALK */
    int sa;             /* secondary address of the current transfer */
    int opening;        /* receiving a file name after OPEN ($Fx) */
    uint8_t in[64];     /* file name or command being received */
    int inlen;
    char status[48];    /* text of the error channel, "" = after power on */
    d64_channel ch[16];
} d64_drive;

typedef struct d64 {
    uint8_t *data;      /* whole image (own copy) */
    size_t size;
    int tracks;         /* 35 or 40 */
    int dirty;          /* modified since loading (SAVE) */
    d64_drive drive;    /* drive 8 with this disk inserted */
} d64;

typedef struct d64_entry {
    uint8_t type;       /* raw value: bit 7 = closed, bit 6 = protected, bits 0-2 = type */
    uint8_t name[16];   /* without $A0 padding */
    int namelen;
    uint16_t blocks;
    uint8_t track, sector;          /* first sector of the file */
    uint8_t dir_track, dir_sector;  /* where the entry is located */
    uint8_t dir_index;
} d64_entry;

/* Sectors on a track (21, 19, 18 or 17) and a sector's 256 bytes (NULL
 * outside the image). Error byte of a sector for images with error bytes
 * (1 = ok, 20-29 = 1541 error codes); 1 for images without. */
int d64_sectors_in(int track);
uint8_t *d64_sector(const d64 *d, int track, int sector);
int d64_error_code(const d64 *d, int track, int sector);

/* Take over an image (it is copied). 0 = ok, -1 = unknown size. */
int d64_open(d64 *d, const uint8_t *img, size_t len);

/* empty, formatted disk (35 tracks); name and id in ASCII */
int d64_format(d64 *d, const char *name, const char *id);

void d64_free(d64 *d);

/* Read the directory: number of entries (at most max) */
int d64_dir(const d64 *d, d64_entry *out, int max);

/* Look up a file by pattern (PETSCII; '*' = rest is arbitrary, '?' = any
 * single character; "0:" and ",P" are stripped). 0 = found. */
int d64_find(const d64 *d, const uint8_t *pattern, int len, d64_entry *e);

/* File contents (for PRG with the 2-byte load address); malloc, NULL on error */
uint8_t *d64_read_file(const d64 *d, const d64_entry *e, size_t *len);

/* Directory as a BASIC program (like LOAD"$",8), load address $0401 */
uint8_t *d64_dir_program(const d64 *d, size_t *len);

/* Save a PRG; a file of the same name is replaced ("@0:" is
 * allowed). 0 = ok, -1 = disk full, -2 = invalid name. */
int d64_save(d64 *d, const uint8_t *name, int namelen, const uint8_t *data, size_t len);

int d64_blocks_free(const d64 *d);

/* Disk name as ASCII (for the host layer), out at least 17 bytes */
void d64_disk_name(const d64 *d, char *out);

/* Disk ID (2 characters from the BAM) as ASCII, out at least 3 bytes */
void d64_disk_id(const d64 *d, char *out);

#endif
