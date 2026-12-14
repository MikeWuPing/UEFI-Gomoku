/** @file
  16x16 CJK bitmap font (generated table + lookup API).
**/

#ifndef FONT16X16_H
#define FONT16X16_H

#include <Uefi.h>
#include <Protocol/GraphicsOutput.h>

#define FONT16X16_WIDTH   16
#define FONT16X16_HEIGHT  16
#define FONT16X16_BYTES   32   /* 16 rows x 2 bytes */

/* Capacity of the generated table; regenerated with slack. */
#define FONT16X16_COUNT   192

typedef struct {
  UINT16            Code;    /* Unicode codepoint (UCS-2) */
  CONST UINT8       Data[FONT16X16_BYTES];
} FONT16X16_GLYPH;

extern CONST FONT16X16_GLYPH Font16x16Table[FONT16X16_COUNT];

/* Number of valid entries in Font16x16Table (set by the generated file). */
extern CONST UINT32 Font16x16Count;

/* Draws one CJK char; out-of-range codepoints draw nothing. Returns 16+2. */
UINT32
Font16x16DrawChar (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Framebuffer,
  IN     UINT32  ScreenWidth,
  IN     UINT32  ScreenHeight,
  IN     UINT32  X,
  IN     UINT32  Y,
  IN     UINT16  Code,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  );

#endif