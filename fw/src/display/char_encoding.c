// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "char_encoding.h"

#include "ui/terminal.h"

/**
 * ASCII to PET Video ROM offset mapping table.
 * 
 * This table maps ASCII characters (0x00-0x7F) to their corresponding
 * PET Video ROM offsets for the lower-case character set (POKE 59468,14).
 *
 * Layout: 8 rows x 16 columns, organized by ASCII code.
 */
const uint8_t ascii_to_vrom_map[128] = {
    /*              0               1               2               3               4               5               6               7               8               9               A               B               C               D               E               F  */
    /* 0 | NUL */ 0x00, /* SOH */ 0x01, /* STX */ 0x02, /* ETX */ 0x03, /* EOT */ 0x04, /* ENQ */ 0x05, /* ACK */ 0x06, /* BEL */ 0x07, /*  BS */ 0x08, /*  HT */ 0x09, /*  LF */ 0x0A, /*  VT */ 0x0B, /*  FF */ 0x0C, /*  CR */ 0x0D, /*  SO */ 0x0E, /*  SI */ 0x0F,
    /* 1 | DLE */ 0x10, /* DC1 */ 0x11, /* DC2 */ 0x12, /* DC3 */ 0x13, /* DC4 */ 0x14, /* NAK */ 0x15, /* SYN */ 0x16, /* ETB */ 0x17, /* CAN */ 0x18, /*  EM */ 0x19, /* SUB */ 0x1A, /* ESC */ 0x1B, /*  FS */ 0x1C, /*  GS */ 0x1D, /*  RS */ 0x1E, /*  US */ 0x1F,
    /* 2 |  SP */ 0x20, /*   ! */ 0x21, /*   " */ 0x22, /*   # */ 0x23, /*   $ */ 0x24, /*   % */ 0x25, /*   & */ 0x26, /*   ' */ 0x27, /*   ( */ 0x28, /*   ) */ 0x29, /*   * */ 0x2A, /*   + */ 0x2B, /*   , */ 0x2C, /*   - */ 0x2D, /*   . */ 0x2E, /*   / */ 0x2F,
    /* 3 |   0 */ 0x30, /*   1 */ 0x31, /*   2 */ 0x32, /*   3 */ 0x33, /*   4 */ 0x34, /*   5 */ 0x35, /*   6 */ 0x36, /*   7 */ 0x37, /*   8 */ 0x38, /*   9 */ 0x39, /*   : */ 0x3A, /*   ; */ 0x3B, /*   < */ 0x3C, /*   = */ 0x3D, /*   > */ 0x3E, /*   ? */ 0x3F,
    /* 4 |   @ */ 0x00, /*   A */ 0x41, /*   B */ 0x42, /*   C */ 0x43, /*   D */ 0x44, /*   E */ 0x45, /*   F */ 0x46, /*   G */ 0x47, /*   H */ 0x48, /*   I */ 0x49, /*   J */ 0x4A, /*   K */ 0x4B, /*   L */ 0x4C, /*   M */ 0x4D, /*   N */ 0x4E, /*   O */ 0x4F,
    /* 5 |   P */ 0x50, /*   Q */ 0x51, /*   R */ 0x52, /*   S */ 0x53, /*   T */ 0x54, /*   U */ 0x55, /*   V */ 0x56, /*   W */ 0x57, /*   X */ 0x58, /*   Y */ 0x59, /*   Z */ 0x5A, /*   [ */ 0x1B, /*   \ */ 0x1C, /*   ] */ 0x1D, /*   ^ */ 0x1E, /*   _ */ 0x64,
    /* 6 |   ` */ 0x27, /*   a */ 0x01, /*   b */ 0x02, /*   c */ 0x03, /*   d */ 0x04, /*   e */ 0x05, /*   f */ 0x06, /*   g */ 0x07, /*   h */ 0x08, /*   i */ 0x09, /*   j */ 0x0A, /*   k */ 0x0B, /*   l */ 0x0C, /*   m */ 0x0D, /*   n */ 0x0E, /*   o */ 0x0F,
    /* 7 |   p */ 0x10, /*   q */ 0x11, /*   r */ 0x12, /*   s */ 0x13, /*   t */ 0x14, /*   u */ 0x15, /*   v */ 0x16, /*   w */ 0x17, /*   x */ 0x18, /*   y */ 0x19, /*   z */ 0x1A, /*   { */ 0x6B, /*   | */ 0x5B, /*   } */ 0x73, /*   ~ */ 0x71, /* DEL */ 0x7F,
};

#define VT_G(c) TERM_CHARSET_LINE_DRAWING c TERM_CHARSET_ASCII

/**
 * 4KB Character ROM quadrant + VROM offset to VT102 terminal string mapping table.
 *
 * First index selects the active 1KB quadrant of the 4KB character ROM
 * ({crtc_chr_option, video_text_mode}):
 *   0: PET uppercase / graphics
 *   1: PET lowercase / business
 *   2: SuperPET ASCII
 *   3: SuperPET APL
 *
 * Second index is the PET VROM offset (0x00-0x7F). Graphics and math symbols
 * are approximated using VT102 DEC Special Graphics escape sequences:
 *   \e(0 - Enter DEC Special Graphics mode
 *   \e(B - Return to US-ASCII mode
 *
 * Layout per quadrant: 8 rows x 16 columns, organized by VROM offset.
 */
const char* const vrom_to_term_map[VROM_QUADRANT_COUNT][VROM_GLYPH_COUNT] = {
    // Quadrant 0: PET uppercase / graphics (CRTC R12[5]=0, CA2=0)
    {
        //       0          1          2          3          4          5          6          7          8          9          A          B          C          D          E          F
        /* 00 */ "@",       "A",       "B",       "C",       "D",       "E",       "F",       "G",       "H",       "I",       "J",       "K",       "L",       "M",       "N",       "O",
        /* 10 */ "P",       "Q",       "R",       "S",       "T",       "U",       "V",       "W",       "X",       "Y",       "Z",       "[",       "\\",      "]",       "^",       "<",
        /* 20 */ " ",       "!",       "\"",      "#",       "$",       "%",       "&",       "'",       "(",       ")",       "*",       "+",       ",",       "-",       ".",       "/",
        /* 30 */ "0",       "1",       "2",       "3",       "4",       "5",       "6",       "7",       "8",       "9",       ":",       ";",       "<",       "=",       ">",       "?",
        /* 40 */ VT_G("q"), "^",       VT_G("x"), VT_G("p"), VT_G("p"), VT_G("o"), VT_G("r"), VT_G("x"), VT_G("x"), VT_G("k"), VT_G("m"), VT_G("j"), VT_G("m"), "\\",      "/",       VT_G("l"),
        /* 50 */ VT_G("k"), VT_G("~"), VT_G("s"), "v",       VT_G("x"), VT_G("l"), "X",       "o",       "*",       VT_G("x"), VT_G("`"), VT_G("n"), VT_G("a"), VT_G("x"), VT_G("{"), "\\",
        /* 60 */ " ",       VT_G("a"), VT_G("a"), VT_G("o"), "_",       VT_G("x"), VT_G("a"), VT_G("x"), ".",       "/",       VT_G("x"), VT_G("t"), ".",       VT_G("m"), VT_G("k"), VT_G("s"),
        /* 70 */ VT_G("l"), VT_G("v"), VT_G("w"), VT_G("u"), VT_G("x"), VT_G("x"), VT_G("x"), VT_G("o"), VT_G("o"), VT_G("s"), VT_G("j"), ".",       "'",       VT_G("j"), "`",       VT_G("a"),
    },

    // Quadrant 1: PET lowercase / business (CRTC R12[5]=0, CA2=1)
    {
        //       0          1          2          3          4          5          6          7          8          9          A          B          C          D          E          F
        /* 00 */ "@",       "a",       "b",       "c",       "d",       "e",       "f",       "g",       "h",       "i",       "j",       "k",       "l",       "m",       "n",       "o",
        /* 10 */ "p",       "q",       "r",       "s",       "t",       "u",       "v",       "w",       "x",       "y",       "z",       "[",       "\\",      "]",       "^",       "<",
        /* 20 */ " ",       "!",       "\"",      "#",       "$",       "%",       "&",       "'",       "(",       ")",       "*",       "+",       ",",       "-",       ".",       "/",
        /* 30 */ "0",       "1",       "2",       "3",       "4",       "5",       "6",       "7",       "8",       "9",       ":",       ";",       "<",       "=",       ">",       "?",
        /* 40 */ VT_G("q"), "A",       "B",       "C",       "D",       "E",       "F",       "G",       "H",       "I",       "J",       "K",       "L",       "M",       "N",       "O",
        /* 50 */ "P",       "Q",       "R",       "S",       "T",       "U",       "V",       "W",       "X",       "Y",       "Z",       VT_G("n"), VT_G("a"), VT_G("x"), VT_G("a"), "\\",
        /* 60 */ " ",       VT_G("a"), VT_G("a"), VT_G("o"), "_",       VT_G("x"), VT_G("a"), VT_G("x"), ".",       "/",       VT_G("x"), VT_G("t"), ".",       VT_G("m"), VT_G("k"), VT_G("s"),
        /* 70 */ VT_G("l"), VT_G("v"), VT_G("w"), VT_G("u"), VT_G("x"), VT_G("x"), VT_G("x"), VT_G("o"), VT_G("o"), VT_G("s"), "v",       ".",       "'",       VT_G("j"), "`",       VT_G("a"),
    },

    // Quadrant 2: SuperPET ASCII (CRTC R12[5]=1, CA2=0)
    {
        //       0          1          2          3          4          5          6          7          8          9          A          B          C          D          E          F
        /* 00 */ VT_G("a"), VT_G("x"), VT_G("q"), VT_G("j"), VT_G("m"), VT_G("l"), VT_G("k"), VT_G("v"), VT_G("t"), VT_G("w"), VT_G("u"), VT_G("n"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"),
        /* 10 */ VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), VT_G("a"), "u",
        /* 20 */ " ",       "!",       "\"",      "#",       "$",       "%",       "&",       "'",       "(",       ")",       "*",       "+",       ",",       "-",       ".",       "/",
        /* 30 */ "0",       "1",       "2",       "3",       "4",       "5",       "6",       "7",       "8",       "9",       ":",       ";",       "<",       "=",       ">",       "?",
        /* 40 */ "@",       "A",       "B",       "C",       "D",       "E",       "F",       "G",       "H",       "I",       "J",       "K",       "L",       "M",       "N",       "O",
        /* 50 */ "P",       "Q",       "R",       "S",       "T",       "U",       "V",       "W",       "X",       "Y",       "Z",       "[",       "\\",      "]",       "^",       "_",
        /* 60 */ "`",       "a",       "b",       "c",       "d",       "e",       "f",       "g",       "h",       "i",       "j",       "k",       "l",       "m",       "n",       "o",
        /* 70 */ "p",       "q",       "r",       "s",       "t",       "u",       "v",       "w",       "x",       "y",       "z",       "{",       "|",       "}",       "~",       VT_G("a"),
    },

    // Quadrant 3: SuperPET APL (CRTC R12[5]=1, CA2=1)
    {
        //       0          1          2          3          4          5          6          7          8          9          A          B          C          D          E          F
        /* 00 */ VT_G("a"), VT_G("x"), VT_G("q"), VT_G("j"), VT_G("m"), VT_G("l"), VT_G("k"), VT_G("v"), VT_G("t"), VT_G("w"), VT_G("u"), VT_G("n"), VT_G("a"), VT_G("a"), "v",       "^",
        /* 10 */ "v",       "^",       "0",       "0",       "0",       "*",       "v",       VT_G("v"), VT_G("w"), "\\",      "/",       "A",       "#",       "!",       "%",       "I",
        /* 20 */ " ",       "\"",      ")",       "<",       VT_G("y"), "=",       ">",       "]",       "v",       "^",       VT_G("|"), "/",       ",",       "+",       ".",       "/",
        /* 30 */ "0",       "1",       "2",       "3",       "4",       "5",       "6",       "7",       "8",       "9",       "(",       "[",       ";",       "x",       ":",       "\\",
        /* 40 */ VT_G("o"), "a",       VT_G("v"), "n",       VT_G("m"), "e",       "_",       "v",       "^",       "i",       VT_G("f"), "'",       "#",       "|",       VT_G("w"), "o",
        /* 50 */ "*",       "?",       "p",       VT_G("l"), "~",       "v",       "u",       "w",       ")",       "^",       "(",       "<",       VT_G("t"), ">",       VT_G("z"), "-",
        /* 60 */ VT_G("`"), "A",       "B",       "C",       "D",       "E",       "F",       "G",       "H",       "I",       "J",       "K",       "L",       "M",       "N",       "O",
        /* 70 */ "P",       "Q",       "R",       "S",       "T",       "U",       "V",       "W",       "X",       "Y",       "Z",       "{",       VT_G("u"), "}",       "$",       VT_G("a"),
    },
};
