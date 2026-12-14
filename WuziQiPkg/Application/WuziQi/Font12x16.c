/** @file
  12x16 ASCII bitmap font lookup + renderer.
**/

#include "Font12x16.h"

static CONST FONT12X16_GLYPH *
FindGlyph (
  UINT8 Code
  )
{
  UINT32 i;
  UINT32 n = Font12x16Count;

  if (n > FONT12X16_COUNT) {
    n = FONT12X16_COUNT;
  }
  for (i = 0; i < n; i++) {
    if (Font12x16Table[i].Code == Code) {
      return &Font12x16Table[i];
    }
  }
  return NULL;
}

UINT32
Font12x16DrawChar (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Framebuffer,
  IN     UINT32  ScreenWidth,
  IN     UINT32  ScreenHeight,
  IN     UINT32  X,
  IN     UINT32  Y,
  IN     UINT8   Char,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  )
{
  CONST FONT12X16_GLYPH *Glyph = FindGlyph (Char);
  UINT32 Row;
  UINT32 Col;

  if (Glyph == NULL) {
    return FONT12X16_ADVANCE;
  }
  for (Row = 0; Row < FONT12X16_HEIGHT; Row++) {
    UINT16 Bits = (UINT16)((Glyph->Data[Row * 2] << 8) | Glyph->Data[Row * 2 + 1]);
    for (Col = 0; Col < FONT12X16_WIDTH; Col++) {
      if (Bits & (0x8000 >> Col)) {
        UINT32 Px = X + Col;
        UINT32 Py = Y + Row;
        if (Px < ScreenWidth && Py < ScreenHeight) {
          Framebuffer[Py * ScreenWidth + Px] = Color;
        }
      }
    }
  }
  return FONT12X16_ADVANCE;
}

UINT32
Font12x16DrawString (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Framebuffer,
  IN     UINT32  ScreenWidth,
  IN     UINT32  ScreenHeight,
  IN     UINT32  X,
  IN     UINT32  Y,
  IN     CONST CHAR8 *String,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  )
{
  UINT32 CurX = X;
  UINT32 i    = 0;

  while (String[i] != 0) {
    CurX += Font12x16DrawChar (Framebuffer, ScreenWidth, ScreenHeight,
                               CurX, Y, (UINT8)String[i], Color);
    i++;
  }
  return CurX - X;
}
