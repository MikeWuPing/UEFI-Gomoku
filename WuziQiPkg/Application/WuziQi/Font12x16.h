/** @file
  12x16 ASCII bitmap font: 12 px cell, 16 rows, 13 px advance.

  Shares the 16-row baseline with the CJK face so a line that mixes English
  labels and Chinese text does not jump vertically. Generated table plus a
  small lookup/renderer (see tools/gen_font12x16.py).
**/

#ifndef FONT12X16_H
#define FONT12X16_H

#include <Uefi.h>
#include <Protocol/GraphicsOutput.h>

#define FONT12X16_WIDTH    12
#define FONT12X16_HEIGHT   16
#define FONT12X16_ADVANCE  13
#define FONT12X16_BYTES    (FONT12X16_HEIGHT * 2)

/* Capacity with slack; the generated table sets Font12x16Count. */
#define FONT12X16_COUNT    128

typedef struct {
  UINT8       Code;                    /* ASCII 0x20..0x7E */
  CONST UINT8 Data[FONT12X16_BYTES];   /* 16 rows, 2 bytes, MSB = left */
} FONT12X16_GLYPH;

extern CONST FONT12X16_GLYPH Font12x16Table[FONT12X16_COUNT];
extern CONST UINT32 Font12x16Count;

/* Draws one ASCII char; returns the advance (13). Unknown chars draw
   nothing but still advance, so layout stays predictable. */
UINT32
Font12x16DrawChar (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Framebuffer,
  IN     UINT32  ScreenWidth,
  IN     UINT32  ScreenHeight,
  IN     UINT32  X,
  IN     UINT32  Y,
  IN     UINT8   Char,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  );

/* Draws a NUL-terminated string; returns the total advance. */
UINT32
Font12x16DrawString (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Framebuffer,
  IN     UINT32  ScreenWidth,
  IN     UINT32  ScreenHeight,
  IN     UINT32  X,
  IN     UINT32  Y,
  IN     CONST CHAR8 *String,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  );

#endif
