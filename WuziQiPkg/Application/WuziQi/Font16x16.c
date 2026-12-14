/** @file
  16x16 CJK font lookup + renderer.
**/

#include "Font16x16.h"

static CONST FONT16X16_GLYPH *
FindGlyph (
  UINT16 Code
  )
{
  UINT32 i;
  UINT32 n = Font16x16Count;

  if (n > FONT16X16_COUNT) {
    n = FONT16X16_COUNT;
  }
  for (i = 0; i < n; i++) {
    if (Font16x16Table[i].Code == Code) {
      return &Font16x16Table[i];
    }
  }
  return NULL;
}

UINT32
Font16x16DrawChar (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Framebuffer,
  IN     UINT32  ScreenWidth,
  IN     UINT32  ScreenHeight,
  IN     UINT32  X,
  IN     UINT32  Y,
  IN     UINT16  Code,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  )
{
  CONST FONT16X16_GLYPH *Glyph = FindGlyph (Code);
  UINT32 Row;
  UINT32 Col;

  if (Glyph == NULL) {
    return FONT16X16_WIDTH + 2;
  }
  for (Row = 0; Row < FONT16X16_HEIGHT; Row++) {
    UINT8 Hi = Glyph->Data[Row * 2];
    UINT8 Lo = Glyph->Data[Row * 2 + 1];
    for (Col = 0; Col < 8; Col++) {
      if (Hi & (0x80 >> Col)) {
        UINT32 Px = X + Col;
        UINT32 Py = Y + Row;
        if (Px < ScreenWidth && Py < ScreenHeight) {
          Framebuffer[Py * ScreenWidth + Px] = Color;
        }
      }
    }
    for (Col = 0; Col < 8; Col++) {
      if (Lo & (0x80 >> Col)) {
        UINT32 Px = X + 8 + Col;
        UINT32 Py = Y + Row;
        if (Px < ScreenWidth && Py < ScreenHeight) {
          Framebuffer[Py * ScreenWidth + Px] = Color;
        }
      }
    }
  }
  return FONT16X16_WIDTH + 2;
}