/*
 * test_d64.c – Diskettenabbild ohne C64: Formatieren, Speichern, Lesen,
 * Muster, Ersetzen, volles Verzeichnis, volle Diskette, Verzeichnis als
 * BASIC-Programm, kaputte Ketten.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d64.h"

static int errors;

static void check(int ok, const char *what)
{
    printf("%-58s %s\n", what, ok ? "ok" : "FEHLER");
    if (!ok) errors++;
}

static int save(d64 *d, const char *name, size_t len, uint8_t seed)
{
    uint8_t *buf = malloc(len);
    buf[0] = 0x01;
    buf[1] = 0x08;
    for (size_t i = 2; i < len; i++) buf[i] = (uint8_t)(i * 7 + seed);
    int rc = d64_save(d, (const uint8_t *)name, (int)strlen(name), buf, len);
    free(buf);
    return rc;
}

static int read_ok(const d64 *d, const char *name, size_t len, uint8_t seed)
{
    d64_entry e;
    if (d64_find(d, (const uint8_t *)name, (int)strlen(name), &e) != 0) return 0;
    size_t n = 0;
    uint8_t *data = d64_read_file(d, &e, &n);
    int ok = data && n == len && data[0] == 0x01 && data[1] == 0x08;
    for (size_t i = 2; ok && i < len; i++) ok = data[i] == (uint8_t)(i * 7 + seed);
    free(data);
    return ok;
}

static int found(const d64 *d, const char *pattern, const char *expect)
{
    d64_entry e;
    if (d64_find(d, (const uint8_t *)pattern, (int)strlen(pattern), &e) != 0) return expect == NULL;
    return expect && e.namelen == (int)strlen(expect) && !memcmp(e.name, expect, (size_t)e.namelen);
}

static int contains(const uint8_t *hay, size_t n, const char *needle)
{
    size_t m = strlen(needle);
    for (size_t i = 0; i + m <= n; i++)
        if (memcmp(hay + i, needle, m) == 0) return 1;
    return 0;
}

/* Summe der Blöcke aller Dateien + freie Blöcke = 664 */
static int consistent(const d64 *d)
{
    d64_entry list[144];
    int n = d64_dir(d, list, 144), sum = 0;
    for (int i = 0; i < n; i++) sum += list[i].blocks;
    return sum + d64_blocks_free(d) == 664;
}

/* Testdiskette für den Fenster-Selbsttest: 10 PRINT "HALLO VON DISKETTE" */
static int write_test_disk(const char *path)
{
    static const uint8_t prog[] = {
        0x01, 0x08, 0x1C, 0x08, 0x0A, 0x00, 0x99, 0x20, 0x22,
        'H', 'A', 'L', 'L', 'O', ' ', 'V', 'O', 'N', ' ', 'D', 'I', 'S', 'K', 'E', 'T', 'T', 'E',
        0x22, 0x00, 0x00, 0x00
    };
    d64 d = { 0 };
    d64_format(&d, "fenstertest", "ft");
    d64_save(&d, (const uint8_t *)"HALLO", 5, prog, sizeof prog);
    FILE *f = fopen(path, "wb");
    int ok = f && fwrite(d.data, 1, d.size, f) == d.size;
    if (f) fclose(f);
    d64_free(&d);
    printf("Testdiskette %s: %s\n", path, ok ? "geschrieben" : "FEHLER");
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc == 2) return write_test_disk(argv[1]);

    d64 d = { 0 };
    uint8_t small[100] = { 0 };
    check(d64_open(&d, small, sizeof small) == -1, "falsche Größe abgelehnt");

    check(d64_format(&d, "testdisk", "t1") == 0 && d.size == D64_SIZE_35, "Formatieren: 174848 Byte");
    check(d.data[0x16500] == 18 && d.data[0x16501] == 1 && d.data[0x16502] == 0x41,
          "BAM auf Spur 18/0 (Offset $16500)");
    check(d.data[0x16600] == 0 && d.data[0x16601] == 0xFF, "Verzeichnis auf Spur 18/1 leer");
    check(d64_blocks_free(&d) == 664, "664 Blöcke frei");
    char name[17];
    d64_disk_name(&d, name);
    check(strcmp(name, "TESTDISK") == 0, "Diskname TESTDISK");

    check(save(&d, "HALLO", 1000, 1) == 0, "HALLO speichern (1000 Byte = 4 Blöcke)");
    check(d64_blocks_free(&d) == 660, "danach 660 frei");
    d64_entry list[144];
    int n = d64_dir(&d, list, 144);
    check(n == 1 && list[0].type == 0x82 && list[0].blocks == 4 && list[0].namelen == 5,
          "Verzeichniseintrag PRG, 4 Blöcke");
    check(read_ok(&d, "HALLO", 1000, 1), "Inhalt zurückgelesen");
    check(d.dirty, "Abbild als geändert markiert");

    check(found(&d, "HAL*", "HALLO") && found(&d, "H?LLO", "HALLO") && found(&d, "*", "HALLO"),
          "Muster: HAL*, H?LLO, *");
    check(found(&d, "HALL", NULL) && found(&d, "HALLOX", NULL), "Muster: HALL und HALLOX nicht");
    check(found(&d, "0:HALLO", "HALLO") && found(&d, "HALLO,P", "HALLO"), "0:HALLO und HALLO,P");

    check(save(&d, "@0:HALLO", 300, 2) == 0 && d64_dir(&d, list, 144) == 1 &&
          d64_blocks_free(&d) == 662 && read_ok(&d, "HALLO", 300, 2),
          "@0:HALLO ersetzt (2 Blöcke)");
    check(save(&d, "HALLO", 600, 3) == 0 && d64_dir(&d, list, 144) == 1 && read_ok(&d, "HALLO", 600, 3),
          "HALLO ohne @ ersetzt ebenfalls");

    int ok = 1;
    for (int i = 0; i < 20; i++) {
        char nm[8];
        snprintf(nm, sizeof nm, "DATEI%02d", i);
        ok &= save(&d, nm, 254 * (size_t)(i % 3 + 1), (uint8_t)i) == 0;
    }
    n = d64_dir(&d, list, 144);
    check(ok && n == 21, "21 Dateien: Verzeichnis über mehrere Sektoren");
    ok = 1;
    for (int i = 0; i < 20; i++) {
        char nm[8];
        snprintf(nm, sizeof nm, "DATEI%02d", i);
        ok &= read_ok(&d, nm, 254 * (size_t)(i % 3 + 1), (uint8_t)i);
    }
    check(ok && consistent(&d), "alle lesbar, Blöcke stimmen mit der BAM");

    int before = d64_blocks_free(&d);
    check(save(&d, "RIESIG", 200000, 0) == -1 && d64_blocks_free(&d) == before && d64_dir(&d, list, 144) == 21,
          "zu groß: abgelehnt, nichts verändert");
    check(save(&d, "A*", 10, 0) == -2 && save(&d, "", 10, 0) == -2 && save(&d, "0:", 10, 0) == -2,
          "ungültige Namen abgelehnt");

    int k = 0;
    while (k < 1000) {
        char nm[8];
        snprintf(nm, sizeof nm, "F%03d", k);
        if (save(&d, nm, 254 * 8, (uint8_t)k) != 0) break;
        k++;
    }
    check(consistent(&d) && d64_blocks_free(&d) < 8, "Diskette bis zum Rand gefüllt, BAM stimmt");

    /* Verzeichnis als BASIC-Programm */
    size_t plen = 0;
    uint8_t *p = d64_dir_program(&d, &plen);
    ok = p && p[0] == 0x01 && p[1] == 0x04;
    size_t pos = 2;
    int lines = 0;
    unsigned last_number = 0;
    int header_ok = 0, footer_ok = 0;
    while (ok && pos + 4 <= plen && (p[pos] | p[pos + 1])) {
        unsigned link = (unsigned)(p[pos] | p[pos + 1] << 8);
        last_number = (unsigned)(p[pos + 2] | p[pos + 3] << 8);
        size_t end = pos + 4;
        while (end < plen && p[end]) end++;
        if (lines == 0) header_ok = contains(p + pos + 4, end - pos - 4, "\"TESTDISK        \" T1 2A");
        footer_ok = memcmp(p + pos + 4, "BLOCKS FREE.", 12) == 0;
        ok = link == 0x0401 + (end + 1) - 2;
        pos = end + 1;
        lines++;
    }
    check(ok, "Verzeichnis: Zeilenzeiger stimmen");
    check(header_ok, "Verzeichnis: Kopfzeile \"TESTDISK        \" T1 2A");
    check(footer_ok && last_number == (unsigned)d64_blocks_free(&d) && lines == d64_dir(&d, list, 144) + 2,
          "Verzeichnis: eine Zeile je Datei, BLOCKS FREE am Ende");
    free(p);

    /* kaputte Kette: Sektor zeigt auf sich selbst */
    d64_free(&d);
    d64_format(&d, "KAPUTT", "00");
    save(&d, "KREIS", 600, 0);
    d64_find(&d, (const uint8_t *)"KREIS", 5, &list[0]);
    {
        /* Offset des ersten Sektors berechnen */
        long off = 0;
        for (int t = 1; t < list[0].track; t++) off += t <= 17 ? 21 : t <= 24 ? 19 : t <= 30 ? 18 : 17;
        uint8_t *s = d.data + (off + list[0].sector) * 256;
        s[0] = list[0].track;
        s[1] = list[0].sector;
    }
    size_t dummy;
    uint8_t *loop = d64_read_file(&d, &list[0], &dummy);
    check(loop == NULL, "Kette im Kreis: Abbruch statt Hänger");
    free(loop);
    d64_free(&d);

    uint8_t *big = calloc(1, D64_SIZE_40);
    check(d64_open(&d, big, D64_SIZE_40) == 0 && d.tracks == 40, "40-Spur-Abbild erkannt");
    d64_free(&d);
    free(big);

    printf("%d Fehler\n", errors);
    return errors != 0;
}
