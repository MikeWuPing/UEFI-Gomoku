/** @file
  8x8 bitmap font (ASCII printable subset + box drawing).
  Each glyph: 8 bytes, 1 row per byte, MSB = leftmost pixel.
**/

#ifndef FONT8X8_H
#define FONT8X8_H

#include <Uefi.h>
#include <Protocol/GraphicsOutput.h>

#define FONT8X8_WIDTH   8
#define FONT8X8_HEIGHT  8

/* Index base: glyphs cover 0x20..0x7E (95 chars). */
#define FONT8X8_FIRST   0x20
#define FONT8X8_COUNT   95

extern CONST UINT8 Font8x8Data[FONT8X8_COUNT][FONT8X8_HEIGHT];

/* Draws one char (or a filled box for out-of-range). Returns advance.
   Framebuffer is the GOP pixel buffer; Color is 0xRRGGBB and is packed
   per the active pixel format by the caller-side wrapper. */
UINT32
Font8x8DrawChar (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Framebuffer,
  IN     UINT32  ScreenWidth,
  IN     UINT32  ScreenHeight,
  IN     UINT32  X,
  IN     UINT32  Y,
  IN     UINT8   Char,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  );

/* Draws a NUL-terminated string. */
void
Font8x8DrawString (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Framebuffer,
  IN     UINT32  ScreenWidth,
  IN     UINT32  ScreenHeight,
  IN     UINT32  X,
  IN     UINT32  Y,
  IN     CONST CHAR8 *String,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  );

#endif