/*
 * demo_rom.h – the built-in demo: a program of our own in place of the
 * KERNAL and characters of our own, so the C64 can show something without
 * the user's ROM files. Source: demo/, built by "make demo".
 */
#ifndef DEMO_ROM_H
#define DEMO_ROM_H

#include <stdint.h>

extern const uint8_t demo_kernal[8192];
extern const uint8_t demo_chargen[4096];

#endif
