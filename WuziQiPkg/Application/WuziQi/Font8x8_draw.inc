UINT32
Font8x8DrawChar (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Framebuffer,
  IN     UINT32  ScreenWidth,
  IN     UINT32  ScreenHeight,
  IN     UINT32  X,
  IN     UINT32  Y,
  IN     UINT8   Char,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  )
{
  UINT8        Row;
  UINT8        Col;
  CONST UINT8 *Glyph;
  UINT8        Index;

  if (Char < FONT8X8_FIRST || Char >= FONT8X8_FIRST + FONT8X8_COUNT) {
    /* Out of range: draw nothing (caller decides spacing). */
    return FONT8X8_WIDTH + 1;
  }
  Index = (UINT8)(Char - FONT8X8_FIRST);
  Glyph = Font8x8Data[Index];
  for (Row = 0; Row < FONT8X8_HEIGHT; Row++) {
    UINT8 Bits = Glyph[Row];
    for (Col = 0; Col < FONT8X8_WIDTH; Col++) {
      if (Bits & (0x80 >> Col)) {
        UINT32 Px = X + Col;
        UINT32 Py = Y + Row;
        if (Px < ScreenWidth && Py < ScreenHeight) {
          Framebuffer[Py * ScreenWidth + Px] = Color;
        }
      }
    }
  }
  return FONT8X8_WIDTH + 1;
}

void
Font8x8DrawString (
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Framebuffer,
  IN     UINT32    ScreenWidth,
  IN     UINT32    ScreenHeight,
  IN     UINT32    X,
  IN     UINT32    Y,
  IN     CONST CHAR8 *String,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color
  )
{
  UINT32 CurX = X;
  UINT32 i = 0;

  while (String[i] != '\0') {
    CurX += Font8x8DrawChar (Framebuffer, ScreenWidth, ScreenHeight,
                             CurX, Y, (UINT8)String[i], Color);
    i++;
  }
}