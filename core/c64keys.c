/*
 * c64keys.c – Text in Tastendrücke übersetzen und tippen.
 *
 * Das KERNAL fragt die Tastatur 60-mal pro Sekunde ab (alle 16,7 ms).
 * Eine Taste wird 2 Bilder (40 ms) gehalten und 1 Bild (20 ms) losgelassen,
 * so sieht jede Abfrage sicher Drücken und Loslassen, auch bei doppelten
 * Buchstaben.
 */
#include "c64keys.h"

static const uint8_t letter_key[26] = {
    C64K_A, C64K_B, C64K_C, C64K_D, C64K_E, C64K_F, C64K_G, C64K_H, C64K_I,
    C64K_J, C64K_K, C64K_L, C64K_M, C64K_N, C64K_O, C64K_P, C64K_Q, C64K_R,
    C64K_S, C64K_T, C64K_U, C64K_V, C64K_W, C64K_X, C64K_Y, C64K_Z
};

static const uint8_t digit_key[10] = {
    C64K_0, C64K_1, C64K_2, C64K_3, C64K_4, C64K_5, C64K_6, C64K_7, C64K_8, C64K_9
};

int c64_ascii_key(int ch)
{
    if (ch >= 'a' && ch <= 'z') return letter_key[ch - 'a'];
    if (ch >= 'A' && ch <= 'Z') return letter_key[ch - 'A'];
    if (ch >= '0' && ch <= '9') return digit_key[ch - '0'];
    switch (ch) {
    case ' ':  return C64K_SPACE;
    case '\r': case '\n': return C64K_RETURN;
    case 0x08: case 0x7F: return C64K_DEL;
    case 0x1B: return C64K_RUNSTOP;
    case '!':  return C64K_1 | C64_SHIFTED;
    case '"':  return C64K_2 | C64_SHIFTED;
    case '#':  return C64K_3 | C64_SHIFTED;
    case '$':  return C64K_4 | C64_SHIFTED;
    case '%':  return C64K_5 | C64_SHIFTED;
    case '&':  return C64K_6 | C64_SHIFTED;
    case '\'': return C64K_7 | C64_SHIFTED;
    case '(':  return C64K_8 | C64_SHIFTED;
    case ')':  return C64K_9 | C64_SHIFTED;
    case '+':  return C64K_PLUS;
    case '-':  return C64K_MINUS;
    case '*':  return C64K_ASTERISK;
    case '/':  return C64K_SLASH;
    case '=':  return C64K_EQUALS;
    case ':':  return C64K_COLON;
    case ';':  return C64K_SEMICOLON;
    case ',':  return C64K_COMMA;
    case '.':  return C64K_PERIOD;
    case '@':  return C64K_AT;
    case '^':  return C64K_UPARROW;
    case '_':  return C64K_LEFTARROW;
    case '\\': return C64K_POUND;
    case '<':  return C64K_COMMA | C64_SHIFTED;
    case '>':  return C64K_PERIOD | C64_SHIFTED;
    case '?':  return C64K_SLASH | C64_SHIFTED;
    case '[':  return C64K_COLON | C64_SHIFTED;
    case ']':  return C64K_SEMICOLON | C64_SHIFTED;
    default:   return -1;
    }
}

void typer_init(c64_typer *t)
{
    t->head = t->tail = 0;
    t->frames = 0;
    t->pressed = -1;
}

int typer_push_key(c64_typer *t, int key)
{
    int next = (t->tail + 1) % (int)(sizeof t->q / sizeof t->q[0]);
    if (next == t->head) return 0;
    t->q[t->tail] = (uint16_t)key;
    t->tail = next;
    return 1;
}

int typer_push_text(c64_typer *t, const char *s)
{
    int n = 0;
    for (; *s; s++) {
        int k = c64_ascii_key((unsigned char)*s);
        if (k < 0) continue;
        if (!typer_push_key(t, k)) break;
        n++;
    }
    return n;
}

int typer_busy(const c64_typer *t)
{
    return t->head != t->tail || t->pressed >= 0 || t->frames > 0;
}

static void set_key(c64 *m, int key, int down)
{
    if (key & C64_SHIFTED) c64_key(m, C64K_LSHIFT, down);
    c64_key(m, key & 0xFF, down);
}

void typer_frame(c64_typer *t, c64 *m)
{
    if (t->frames > 0 && --t->frames > 0) return;
    if (t->pressed >= 0) {                  /* Halten vorbei: loslassen */
        set_key(m, t->pressed, 0);
        t->pressed = -1;
        t->frames = 1;
        return;
    }
    if (t->head == t->tail) return;
    int key = t->q[t->head];
    t->head = (t->head + 1) % (int)(sizeof t->q / sizeof t->q[0]);
    if (key == C64_TYPER_PAUSE) {
        t->frames = 50;
        return;
    }
    t->pressed = key;
    set_key(m, key, 1);
    t->frames = 2;
}
