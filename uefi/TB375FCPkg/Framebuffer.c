// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Handoff.h"

// Five columns, seven rows, enough for the diagnostic labels below.
STATIC CONST UINT8 Glyphs[26][7] = {
  ['A' - 'A'] = { 14, 17, 17, 31, 17, 17, 17 },
  ['B' - 'A'] = { 30, 17, 17, 30, 17, 17, 30 },
  ['C' - 'A'] = { 14, 17, 16, 16, 16, 17, 14 },
  ['D' - 'A'] = { 30, 17, 17, 17, 17, 17, 30 },
  ['E' - 'A'] = { 31, 16, 16, 30, 16, 16, 31 },
  ['F' - 'A'] = { 31, 16, 16, 30, 16, 16, 16 },
  ['H' - 'A'] = { 17, 17, 17, 31, 17, 17, 17 },
  ['I' - 'A'] = { 31, 4, 4, 4, 4, 4, 31 },
  ['K' - 'A'] = { 17, 18, 20, 24, 20, 18, 17 },
  ['P' - 'A'] = { 30, 17, 17, 30, 16, 16, 16 },
  ['L' - 'A'] = { 16, 16, 16, 16, 16, 16, 31 },
  ['N' - 'A'] = { 17, 25, 25, 21, 19, 19, 17 },
  ['O' - 'A'] = { 14, 17, 17, 17, 17, 17, 14 },
  ['R' - 'A'] = { 30, 17, 17, 30, 20, 18, 17 },
  ['S' - 'A'] = { 15, 16, 16, 14, 1, 1, 30 },
  ['T' - 'A'] = { 31, 4, 4, 4, 4, 4, 4 },
  ['U' - 'A'] = { 17, 17, 17, 17, 17, 17, 14 },
  ['V' - 'A'] = { 17, 17, 17, 17, 17, 10, 4 },
  ['X' - 'A'] = { 17, 17, 10, 4, 10, 17, 17 },
  ['Y' - 'A'] = { 17, 17, 10, 4, 4, 4, 4 },
};

STATIC VOID
Fill (UINTN X, UINTN Y, UINTN Width, UINTN Height, UINT32 Color)
{
  volatile UINT32 *Pixels = (volatile UINT32 *)TB375FC_FRAMEBUFFER;
  UINTN Row, Column;

  for (Row = Y; Row < Y + Height; Row++) {
    for (Column = X; Column < X + Width; Column++) {
      Pixels[Row * TB375FC_WIDTH + Column] = Color;
    }
  }
}

STATIC VOID
DrawText (CONST CHAR8 *Text, UINTN X, UINTN Y, UINTN Scale)
{
  UINTN Row, Column;

  for (; *Text != '\0'; Text++, X += 6 * Scale) {
    if (*Text == ' ') {
      continue;
    }

    for (Row = 0; Row < 7; Row++) {
      for (Column = 0; Column < 5; Column++) {
        if ((Glyphs[*Text - 'A'][Row] & (16U >> Column)) != 0) {
          Fill (X + Column * Scale, Y + Row * Scale, Scale, Scale, 0xFFFFFFFF);
        }
      }
    }
  }
}

#if !TB375FC_QEMU
// Diagnostic log: every Report() line is also drawn below the trampoline band.
STATIC CONST UINT8 LogFont[64][7] = {
  { 0, 0, 0, 0, 0, 0, 0 },
  { 4, 4, 4, 4, 4, 0, 4 },
  { 10, 10, 0, 0, 0, 0, 0 },
  { 10, 10, 31, 10, 31, 10, 10 },
  { 31, 17, 17, 17, 17, 17, 31 },
  { 24, 25, 2, 4, 8, 19, 3 },
  { 31, 17, 17, 17, 17, 17, 31 },
  { 4, 4, 8, 0, 0, 0, 0 },
  { 2, 4, 8, 8, 8, 4, 2 },
  { 8, 4, 2, 2, 2, 4, 8 },
  { 0, 4, 21, 14, 21, 4, 0 },
  { 0, 4, 4, 31, 4, 4, 0 },
  { 0, 0, 0, 0, 12, 4, 8 },
  { 0, 0, 0, 31, 0, 0, 0 },
  { 0, 0, 0, 0, 0, 12, 12 },
  { 0, 1, 2, 4, 8, 16, 0 },
  { 14, 17, 19, 21, 25, 17, 14 },
  { 4, 12, 4, 4, 4, 4, 14 },
  { 14, 17, 1, 2, 4, 8, 31 },
  { 31, 2, 4, 2, 1, 17, 14 },
  { 2, 6, 10, 18, 31, 2, 2 },
  { 31, 16, 30, 1, 1, 17, 14 },
  { 6, 8, 16, 30, 17, 17, 14 },
  { 31, 1, 2, 4, 8, 8, 8 },
  { 14, 17, 17, 14, 17, 17, 14 },
  { 14, 17, 17, 15, 1, 2, 12 },
  { 0, 12, 12, 0, 12, 12, 0 },
  { 0, 12, 12, 0, 12, 4, 8 },
  { 2, 4, 8, 16, 8, 4, 2 },
  { 0, 0, 31, 0, 31, 0, 0 },
  { 8, 4, 2, 1, 2, 4, 8 },
  { 14, 17, 1, 2, 4, 0, 4 },
  { 14, 17, 23, 21, 23, 16, 14 },
  { 14, 17, 17, 31, 17, 17, 17 },
  { 30, 17, 17, 30, 17, 17, 30 },
  { 14, 17, 16, 16, 16, 17, 14 },
  { 30, 17, 17, 17, 17, 17, 30 },
  { 31, 16, 16, 30, 16, 16, 31 },
  { 31, 16, 16, 30, 16, 16, 16 },
  { 14, 17, 16, 23, 17, 17, 15 },
  { 17, 17, 17, 31, 17, 17, 17 },
  { 31, 4, 4, 4, 4, 4, 31 },
  { 7, 2, 2, 2, 2, 18, 12 },
  { 17, 18, 20, 24, 20, 18, 17 },
  { 16, 16, 16, 16, 16, 16, 31 },
  { 17, 27, 21, 21, 17, 17, 17 },
  { 17, 25, 25, 21, 19, 19, 17 },
  { 14, 17, 17, 17, 17, 17, 14 },
  { 30, 17, 17, 30, 16, 16, 16 },
  { 14, 17, 17, 17, 21, 18, 13 },
  { 30, 17, 17, 30, 20, 18, 17 },
  { 15, 16, 16, 14, 1, 1, 30 },
  { 31, 4, 4, 4, 4, 4, 4 },
  { 17, 17, 17, 17, 17, 17, 14 },
  { 17, 17, 17, 17, 17, 10, 4 },
  { 17, 17, 17, 21, 21, 21, 10 },
  { 17, 17, 10, 4, 10, 17, 17 },
  { 17, 17, 10, 4, 4, 4, 4 },
  { 31, 1, 2, 4, 8, 16, 31 },
  { 14, 8, 8, 8, 8, 8, 14 },
  { 31, 17, 17, 17, 17, 17, 31 },
  { 14, 2, 2, 2, 2, 2, 14 },
  { 31, 17, 17, 17, 17, 17, 31 },
  { 0, 0, 0, 0, 0, 0, 31 },
};
STATIC UINTN mLogLine, mLogColumn;

#define LOG_SCALE  4
#define LOG_TOP    48
#define LOG_PITCH  36
#define LOG_COLS   (TB375FC_WIDTH / (6 * LOG_SCALE) - 1)

VOID
ScreenFill (IN UINT32 Color)
{
  Fill (0, 0, TB375FC_WIDTH, TB375FC_HEIGHT, Color);
  __asm__ volatile ("dsb sy" ::: "memory");
}

VOID
ScreenLog (IN CONST CHAR8 *Text)
{
  UINTN Row, Column, X, Y;
  CHAR8 Char;

  for (; *Text != '\0'; Text++) {
    Char = *Text;
    if (Char == '\r') {
      continue;
    }
    if (Char == '\n' || mLogColumn >= LOG_COLS) {
      mLogLine = (mLogLine + 1) % ((TB375FC_HEIGHT - LOG_TOP) / LOG_PITCH);
      mLogColumn = 0;
      if (Char == '\n') {
        continue;
      }
    }
    Y = LOG_TOP + mLogLine * LOG_PITCH;
    if (mLogColumn == 0) {
      Fill (0, Y, TB375FC_WIDTH, LOG_PITCH, 0xFF000000);
    }
    if (Char >= 'a' && Char <= 'z') {
      Char = (CHAR8)(Char - 'a' + 'A');
    }
    if (Char < 0x20 || Char >= 0x60) {
      Char = '?';
    }
    X = 8 + mLogColumn * 6 * LOG_SCALE;
    for (Row = 0; Row < 7; Row++) {
      for (Column = 0; Column < 5; Column++) {
        if ((LogFont[Char - 0x20][Row] & (16U >> Column)) != 0) {
          Fill (X + Column * LOG_SCALE, Y + Row * LOG_SCALE, LOG_SCALE, LOG_SCALE, 0xFFFFFFFF);
        }
      }
    }
    mLogColumn++;
  }
  __asm__ volatile ("dsb sy" ::: "memory");
}
#endif

BOOLEAN
ProbeFramebuffer (VOID)
{
  volatile UINT32 *Pixel = (volatile UINT32 *)TB375FC_FRAMEBUFFER;
  UINT32 Saved = *Pixel;
  UINT32 Test = Saved ^ 1;
  BOOLEAN Passed;

  *Pixel = Test;
  __asm__ volatile ("dsb sy" ::: "memory");
  Passed = *Pixel == Test;
  *Pixel = Saved;
  __asm__ volatile ("dsb sy" ::: "memory");
  return Passed;
}

BOOLEAN
DrawCheckpoint (IN BOOLEAN Passed)
{
  CONST UINTN Y = TB375FC_HEIGHT / 2 - 200;
  CONST UINT32 Color = Passed ? 0xFF08784A : 0xFFAA2424;
  volatile CONST UINT32 *Pixels = (volatile CONST UINT32 *)TB375FC_FRAMEBUFFER;

  Fill (0, Y, TB375FC_WIDTH, 400, Color);
  DrawText ("UEFI DXE", 184, Y + 44, 14);
  DrawText (Passed ? "BOOT SERVICES OK" : "BOOT SERVICES FAIL", 184, Y + 190, 18);
  __asm__ volatile ("dsb sy" ::: "memory");
  return Pixels[Y * TB375FC_WIDTH] == Color &&
         Pixels[(Y + 399) * TB375FC_WIDTH + TB375FC_WIDTH - 1] == Color;
}

#if TB375FC_UFS_SNAPSHOT || TB375FC_UART_LOOPBACK
VOID
DrawProbeStatus (IN CONST CHAR8 *Status)
{
  CONST UINTN Y = TB375FC_HEIGHT / 2 + 220;
  Fill (0, Y, TB375FC_WIDTH, 155, 0xFF143452);
  DrawText (Status, 184, Y + 35, 11);
  __asm__ volatile ("dsb sy" ::: "memory");
}
#endif
