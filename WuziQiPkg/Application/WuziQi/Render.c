/** @file
  GOP rendering implementation: double-buffered framebuffer + drawing
  primitives + screen composition. All UI is drawn into the back buffer
  and presented with a single Blt (no flicker).
**/

#include "Render.h"
#include "Font8x8.h"
#include "Font16x16.h"
#include "Font12x16.h"
#include "Version.h"
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Protocol/GraphicsOutput.h>

/* Forward declaration: the FX helpers below blend onto existing pixels,
   but RenderPixelBlend itself is defined further down in this file. */
static void
RenderPixelBlend (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     Color,
  UINT32     T
  );

/* ------------------------------------------------------------------ */
/* Color conversion                                                     */
/*                                                                     */
/* OVMF reports PixelFormat = EfiBgr888 (fixed). Per GraphicsOutput.h, */
/* the PixelInformation masks are ONLY valid when PixelFormat ==       */
/* PixelBitMask; for fixed formats they are zero, so mask-based        */
/* conversion would turn every color black. Dispatch on PixelFormat:   */
/*   - fixed formats: standard bit layouts per UEFI spec               */
/*   - PixelBitMask: shift each channel by its mask's lowest set bit   */
/* Result is returned as EFI_GRAPHICS_OUTPUT_BLT_PIXEL (union), the    */
/* type the Blt() call expects.                                        */
/* ------------------------------------------------------------------ */

/* The back buffer is a linear array of 4-byte pixels presented to GOP via
   Blt(). For the fixed 8-bit-per-channel formats the in-memory byte order
   is fixed by the spec:
     PixelRedGreenBlueReserved8BitPerColor   -> memory [R][G][B][Reserved]
     PixelBlueGreenRedReserved8BitPerColor   -> memory [B][G][R][Reserved]
   On little-endian x64 that means Raw = 0xRRGGBBXX / 0xBBGGRRXX. For
   PixelBitMask the channel shifts come from PixelInformation (only valid
   in that format). We pack into a UINT32 via the BLT_PIXEL_UNION and
   return it as the buffer's pixel type. */
static EFI_GRAPHICS_OUTPUT_BLT_PIXEL
ToPixel (
  RenderCtx *Ctx,
  UINT32     Rgb
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Pixel;
  UINT32 R = (Rgb >> 16) & 0xFF;
  UINT32 G = (Rgb >> 8) & 0xFF;
  UINT32 B = Rgb & 0xFF;
  UINT32 Packed;

  switch (Ctx->PixelFormat) {
    case PixelRedGreenBlueReserved8BitPerColor:
      /* memory bytes R,G,B,Reserved -> little-endian Raw = R<<24|G<<16|B<<8 */
      Packed = (R << 24) | (G << 16) | (B << 8);
      break;
    case PixelBlueGreenRedReserved8BitPerColor:
      /* The Blt library copies BltBuffer bytes verbatim for this format
         (no channel conversion), so the buffer must hold the memory
         layout [B][G][R][X] itself. Little-endian that is Raw =
         X<<24 | R<<16 | G<<8 | B. Packing B into the top byte instead
         shifts every channel one position and swaps R/G on screen. */
      Packed = (R << 16) | (G << 8) | B;
      break;
    case PixelBitMask:
      Packed = 0;
      if (Ctx->PixelRedMask) {
        Packed |= (R << Ctx->PixelRedMaskShift) & Ctx->PixelRedMask;
      }
      if (Ctx->PixelGreenMask) {
        Packed |= (G << Ctx->PixelGreenMaskShift) & Ctx->PixelGreenMask;
      }
      if (Ctx->PixelBlueMask) {
        Packed |= (B << Ctx->PixelBlueMaskShift) & Ctx->PixelBlueMask;
      }
      break;
    case PixelBltOnly:
    default:
      Packed = 0;
      break;
  }
  /* Assign through the union so the packed value lands in the buffer's
     native memory layout (the Blt library copies these bytes verbatim for
     the fixed 8-bit formats). */
  {
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL_UNION U;
    U.Raw = Packed;
    Pixel = U.Pixel;
  }
  return Pixel;
}

/* ------------------------------------------------------------------ */
/* Init / present / clear                                              */
/* ------------------------------------------------------------------ */

bool
RenderInit (
  RenderCtx *Ctx
  )
{
  EFI_STATUS             Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop = NULL;

  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || Gop == NULL) {
    return false;
  }
  if (Gop->Mode == NULL || Gop->Mode->Info == NULL) {
    return false;
  }

  Ctx->Gop               = Gop;
  Ctx->Width             = Gop->Mode->Info->HorizontalResolution;
  Ctx->Height            = Gop->Mode->Info->VerticalResolution;
  Ctx->PixelsPerScanLine = Gop->Mode->Info->PixelsPerScanLine;
  Ctx->PixelFormat       = Gop->Mode->Info->PixelFormat;
  DEBUG ((DEBUG_INFO, "[WuziQi] GOP: %ux%u stride=%u fmt=%u mode=%u max=%u R=%x G=%x B=%x\n",
          Ctx->Width, Ctx->Height, Ctx->PixelsPerScanLine,
          Gop->Mode->Info->PixelFormat, Gop->Mode->Mode, Gop->Mode->MaxMode,
          Gop->Mode->Info->PixelInformation.RedMask,
          Gop->Mode->Info->PixelInformation.GreenMask,
          Gop->Mode->Info->PixelInformation.BlueMask));

  /* Diagnostic: dump every mode's format + masks so the pixel packing can
     be matched to what this OVMF actually exposes (verified 2026-12-13:
     the screen showed channel-swapped colors under fmt=1 with zero masks). */
  {
    UINT32 M;
    UINT32 MaxM = Gop->Mode->MaxMode;
    if (MaxM > 40) {
      MaxM = 40;
    }
    for (M = 0; M < MaxM; M++) {
      UINTN  Sz = 0;
      EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Inf = NULL;
      if (Gop->QueryMode (Gop, M, &Sz, &Inf) != EFI_SUCCESS || Inf == NULL) {
        continue;
      }
      DEBUG ((DEBUG_INFO, "[WuziQi] mode %02u: %ux%u fmt=%u R=%08x G=%08x B=%08x\n",
              M, Inf->HorizontalResolution, Inf->VerticalResolution, Inf->PixelFormat,
              Inf->PixelInformation.RedMask, Inf->PixelInformation.GreenMask,
              Inf->PixelInformation.BlueMask));
    }
  }

  if (Ctx->Width > MAX_WIDTH || Ctx->Height > MAX_HEIGHT) {
    return false;
  }

  Ctx->PixelBitMask   = Gop->Mode->Info->PixelInformation.RedMask
                      | Gop->Mode->Info->PixelInformation.GreenMask
                      | Gop->Mode->Info->PixelInformation.BlueMask
                      | Gop->Mode->Info->PixelInformation.ReservedMask;
  Ctx->PixelBlueMask  = Gop->Mode->Info->PixelInformation.BlueMask;
  Ctx->PixelGreenMask = Gop->Mode->Info->PixelInformation.GreenMask;
  Ctx->PixelRedMask   = Gop->Mode->Info->PixelInformation.RedMask;
  /* Compute shifts from the masks (lowest set bit position). */
  {
    UINT32 m;
    Ctx->PixelRedMaskShift = 0;
    m = Ctx->PixelRedMask;
    while (m && !(m & 1)) {
      m >>= 1;
      Ctx->PixelRedMaskShift++;
    }
    Ctx->PixelGreenMaskShift = 0;
    m = Ctx->PixelGreenMask;
    while (m && !(m & 1)) {
      m >>= 1;
      Ctx->PixelGreenMaskShift++;
    }
    Ctx->PixelBlueMaskShift = 0;
    m = Ctx->PixelBlueMask;
    while (m && !(m & 1)) {
      m >>= 1;
      Ctx->PixelBlueMaskShift++;
    }
  }

  /* Layout: board fills the left area, HUD glass floats on the right. */
  Ctx->PanelW   = 264;
  Ctx->PanelX   = Ctx->Width - Ctx->PanelW;
  {
    UINT32 availW = Ctx->PanelX - 40;
    UINT32 availH = Ctx->Height - 120;
    UINT32 cell   = availW / BOARD_SIZE;
    UINT32 cellH  = availH / BOARD_SIZE;
    if (cellH < cell) {
      cell = cellH;
    }
    if (cell < 20) {
      cell = 20;
    }
    if (cell > 46) {
      cell = 46;
    }
    Ctx->Cell = cell;
  }
  Ctx->BoardX = 20 + (Ctx->PanelX - 40 - Ctx->Cell * BOARD_SIZE) / 2;
  Ctx->BoardY = 60 + (Ctx->Height - 120 - Ctx->Cell * BOARD_SIZE) / 2;
  Ctx->StoneRadius = Ctx->Cell / 2 - 2;
  Ctx->StatusY = Ctx->Height - 44;

  Ctx->Screen = SCREEN_TITLE;

  /* Back buffer: one EFI_GRAPHICS_OUTPUT_BLT_PIXEL (4 bytes) per pixel. */
  {
    UINTN  Bytes = (UINTN)Ctx->Width * Ctx->Height * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
    Ctx->BackBuffer = AllocateZeroPool (Bytes);
    if (Ctx->BackBuffer == NULL) {
      return false;
    }
  }
  return true;
}

void
RenderPresent (
  RenderCtx *Ctx
  )
{
  EFI_STATUS Status;

  Status = Ctx->Gop->Blt (
                        Ctx->Gop,
                        (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)Ctx->BackBuffer,
                        EfiBltBufferToVideo,
                        0,
                        0,
                        0,
                        0,
                        Ctx->Width,
                        Ctx->Height,
                        /* The Blt library copies BltBuffer bytes verbatim for
                           the fixed 8-bit formats, so the source row must be
                           Width*4 bytes (one BLT_PIXEL per pixel); passing
                           Width*3 would truncate every row and skew the image. */
                        Ctx->Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
                        );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[WuziQi] ERROR: Blt failed: %r\n", Status));
  }
}

void
RenderClear (
  RenderCtx *Ctx,
  UINT32     Color
  )
{
  UINT32 i;
  UINT32 Total = Ctx->Width * Ctx->Height;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Px = ToPixel (Ctx, Color);

  for (i = 0; i < Total; i++) {
    Ctx->BackBuffer[i] = Px;
  }
}

/* ------------------------------------------------------------------ */
/* Primitives                                                          */
/* ------------------------------------------------------------------ */

void
RenderPixel (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     Color
  )
{
  if (X < Ctx->Width && Y < Ctx->Height) {
    Ctx->BackBuffer[Y * Ctx->Width + X] = ToPixel (Ctx, Color);
  }
}

void
RenderRect (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     W,
  UINT32     H,
  UINT32     Color
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Px = ToPixel (Ctx, Color);
  UINT32 r;
  UINT32 c;

  for (r = 0; r < H; r++) {
    for (c = 0; c < W; c++) {
      UINT32 Xp = X + c;
      UINT32 Yp = Y + r;
      if (Xp < Ctx->Width && Yp < Ctx->Height) {
        Ctx->BackBuffer[Yp * Ctx->Width + Xp] = Px;
      }
    }
  }
}

void
RenderRectOutline (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     W,
  UINT32     H,
  UINT32     Color
  )
{
  UINT32 c;

  for (c = 0; c < W; c++) {
    RenderPixel (Ctx, X + c, Y, Color);
    RenderPixel (Ctx, X + c, Y + H - 1, Color);
  }
  for (c = 0; c < H; c++) {
    RenderPixel (Ctx, X, Y + c, Color);
    RenderPixel (Ctx, X + W - 1, Y + c, Color);
  }
}

void
RenderCircle (
  RenderCtx *Ctx,
  UINT32     CX,
  UINT32     CY,
  UINT32     Radius,
  UINT32     Color
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Px = ToPixel (Ctx, Color);
  int    dx;
  int    dy;

  for (dy = -(int)Radius; dy <= (int)Radius; dy++) {
    for (dx = -(int)Radius; dx <= (int)Radius; dx++) {
      if (dx * dx + dy * dy <= (int)Radius * (int)Radius) {
        UINT32 Xp = (UINT32)((int)CX + dx);
        UINT32 Yp = (UINT32)((int)CY + dy);
        if (Xp < Ctx->Width && Yp < Ctx->Height) {
          Ctx->BackBuffer[Yp * Ctx->Width + Xp] = Px;
        }
      }
    }
  }
}

void
RenderLine (
  RenderCtx *Ctx,
  UINT32     X0,
  UINT32     Y0,
  UINT32     X1,
  UINT32     Y1,
  UINT32     Color
  )
{
  int dx = (int)X1 - (int)X0;
  int dy = (int)Y1 - (int)Y0;
  int ax = dx < 0 ? -dx : dx;
  int ay = dy < 0 ? -dy : dy;
  int sx = dx < 0 ? -1 : 1;
  int sy = dy < 0 ? -1 : 1;
  int err = ax - ay;
  int x = (int)X0;
  int y = (int)Y0;

  for (;;) {
    RenderPixel (Ctx, (UINT32)x, (UINT32)y, Color);
    if (x == (int)X1 && y == (int)Y1) {
      break;
    }
    int e2 = err * 2;
    if (e2 > -ay) {
      err -= ay;
      x += sx;
    }
    if (e2 < ax) {
      err += ax;
      y += sy;
    }
  }
}

/* ------------------------------------------------------------------ */
/* 3D stones + wooden board                                            */
/* ------------------------------------------------------------------ */

/* Linear interpolation between two 0xRRGGBB colors. T = 0 -> a, 255 -> b. */
static UINT32
LerpColor (
  UINT32 A,
  UINT32 B,
  UINT32 T
  )
{
  UINT32 ar = (A >> 16) & 0xFF;
  UINT32 ag = (A >> 8) & 0xFF;
  UINT32 ab = A & 0xFF;
  UINT32 br = (B >> 16) & 0xFF;
  UINT32 bg = (B >> 8) & 0xFF;
  UINT32 bb = B & 0xFF;
  UINT32 rr = ar + ((br - ar) * T) / 255;
  UINT32 rg = ag + ((bg - ag) * T) / 255;
  UINT32 rb = ab + ((bb - ab) * T) / 255;
  return (rr << 16) | (rg << 8) | rb;
}

/* ------------------------------------------------------------------ */
/* Modern UI effects                                                   */
/* ------------------------------------------------------------------ */

/* Integer square root (Newton/bit method), no FP in freestanding code. */
static UINT32
Isqrt (
  UINT32 V
  )
{
  UINT32 Res = 0;
  UINT32 Bit = 1u << 30;

  while (Bit > V) {
    Bit >>= 2;
  }
  while (Bit != 0) {
    if (V >= Res + Bit) {
      V -= Res + Bit;
      Res = (Res >> 1) + Bit;
    } else {
      Res >>= 1;
    }
    Bit >>= 2;
  }
  return Res;
}

/* Deterministic 2D hash -> 0..255. */
static UINT32
Hash2d (
  UINT32 X,
  UINT32 Y
  )
{
  UINT32 h = X * 374761393u + Y * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return (h ^ (h >> 16)) & 0xFF;
}

/* Smooth value noise (bilinear over an 8px lattice), 0..255. All mixing is
   done in signed math: unsigned subtraction would wrap to huge values when
   b < a and poison every downstream lerp with an out-of-range T. */
static UINT32
ValueNoise (
  UINT32 X,
  UINT32 Y
  )
{
  UINT32 gx = X / 8;
  UINT32 gy = Y / 8;
  UINT32 fx = (X % 8) * 255 / 8;
  UINT32 fy = (Y % 8) * 255 / 8;
  UINT32 a = Hash2d (gx, gy);
  UINT32 b = Hash2d (gx + 1, gy);
  UINT32 c = Hash2d (gx, gy + 1);
  UINT32 d = Hash2d (gx + 1, gy + 1);
  INT32  top = (INT32)a + (((INT32)b - (INT32)a) * (INT32)fx) / 255;
  INT32  bot = (INT32)c + (((INT32)d - (INT32)c) * (INT32)fx) / 255;
  INT32  out = top + ((bot - top) * (INT32)fy) / 255;

  if (out < 0) {
    out = 0;
  }
  if (out > 255) {
    out = 255;
  }
  return (UINT32)out;
}

/* Drifting light motes for the title backdrop. Stateless: each mote's
   position is a pure function of (index, Tick), so there is no per-frame
   storage and the field loops seamlessly as Tick advances. */
static void
RenderParticles (
  RenderCtx *Ctx
  )
{
  UINT32 i;

  for (i = 0; i < 26; i++) {
    UINT32 h1 = Hash2d (i * 7 + 1, 101);
    UINT32 h2 = Hash2d (i * 7 + 2, 202);
    UINT32 h3 = Hash2d (i * 7 + 3, 303);
    UINT32 x  = h1 % Ctx->Width;
    UINT32 speed = 12 + (h2 % 36);              /* px per 256 ticks */
    UINT32 base  = h3 % Ctx->Height;
    UINT32 y     = (base + Ctx->Tick * speed / 256) % Ctx->Height;
    UINT32 tw    = 90 + (h2 & 0x3F)
                 + ((Ctx->Tick * (6 + i % 5)) & 0x2F);
    if (tw > 190) {
      tw = 190;
    }
    RenderPixelBlend (Ctx, x, y, COLOR_TEAL, tw);
    RenderPixelBlend (Ctx, x + 1, y, COLOR_TEAL, tw / 2);
    RenderPixelBlend (Ctx, x, y + 1, COLOR_TEAL, tw / 3);
  }
}

/* Vertical linear gradient. */
static void
RenderGradientV (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     W,
  UINT32     H,
  UINT32     Top,
  UINT32     Bottom
  )
{
  UINT32 r;
  UINT32 Den = H ? (H - 1) : 1;

  for (r = 0; r < H; r++) {
    RenderRect (Ctx, X, Y + r, W, 1,
                LerpColor (Top, Bottom, r * 255 / Den));
  }
}

/* Fill a rounded rectangle. */
static void
RenderRoundRect (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     W,
  UINT32     H,
  UINT32     R,
  UINT32     Color
  )
{
  UINT32 row;
  UINT32 inset;

  if (R > W / 2) {
    R = W / 2;
  }
  if (R > H / 2) {
    R = H / 2;
  }
  for (row = 0; row < H; row++) {
    inset = 0;
    if (row < R) {
      UINT32 dy = R - row;
      inset = R - Isqrt (R * R - dy * dy);
    } else if (row >= H - R) {
      UINT32 dy = row - (H - 1 - R);
      inset = R - Isqrt (R * R - dy * dy);
    }
    if (inset < W / 2) {
      RenderRect (Ctx, X + inset, Y + row, W - 2 * inset, 1, Color);
    }
  }
}

/* Outline a rounded rectangle. */
static void
RenderRoundOutline (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     W,
  UINT32     H,
  UINT32     R,
  UINT32     Color
  )
{
  UINT32 row;
  UINT32 inset;

  if (R > W / 2) {
    R = W / 2;
  }
  if (R > H / 2) {
    R = H / 2;
  }
  for (row = 0; row < H; row++) {
    inset = 0;
    if (row < R) {
      UINT32 dy = R - row;
      inset = R - Isqrt (R * R - dy * dy);
    } else if (row >= H - R) {
      UINT32 dy = row - (H - 1 - R);
      inset = R - Isqrt (R * R - dy * dy);
    }
    if (row == 0 || row == H - 1) {
      RenderRect (Ctx, X + inset, Y + row, W - 2 * inset, 1, Color);
    } else {
      RenderPixel (Ctx, X + inset, Y + row, Color);
      RenderPixel (Ctx, X + W - 1 - inset, Y + row, Color);
    }
  }
}

/* Draw a CJK glyph scaled by an integer factor directly from the table. */
static void
RenderCjkScaled (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT16     Code,
  UINT32     Scale,
  UINT32     Color
  )
{
  CONST FONT16X16_GLYPH *Glyph = NULL;
  UINT32 n = Font16x16Count;
  UINT32 i;

  if (n > FONT16X16_COUNT) {
    n = FONT16X16_COUNT;
  }
  for (i = 0; i < n; i++) {
    if (Font16x16Table[i].Code == Code) {
      Glyph = &Font16x16Table[i];
      break;
    }
  }
  if (Glyph == NULL) {
    return;
  }
  for (i = 0; i < 16; i++) {
    UINT8 Hi = Glyph->Data[i * 2];
    UINT8 Lo = Glyph->Data[i * 2 + 1];
    UINT32 Col;
    for (Col = 0; Col < 8; Col++) {
      if (Hi & (0x80 >> Col)) {
        RenderRect (Ctx, X + Col * Scale, Y + i * Scale, Scale, Scale, Color);
      }
      if (Lo & (0x80 >> Col)) {
        RenderRect (Ctx, X + (8 + Col) * Scale, Y + i * Scale, Scale, Scale, Color);
      }
    }
  }
}

/* Big heading with a dark offset shadow and a subtle halo outline. */
static void
RenderBigTitle (
  RenderCtx *Ctx,
  UINT32     Y,
  CONST UINT16 *Codes,
  UINT32     Scale,
  UINT32     Color
  )
{
  UINT32 Count = 0;
  UINT32 Total;
  UINT32 StartX;
  UINT32 i;

  while (Codes[Count] != 0) {
    Count++;
  }
  Total = Count * (16 * Scale + Scale) - Scale;
  StartX = (Ctx->Width > Total) ? (Ctx->Width - Total) / 2 : 0;

  /* Halo: draw the glyphs 1px in every direction in a dark tone. */
  for (i = 0; i < Count; i++) {
    UINT32 GX = StartX + i * (16 * Scale + Scale);
    RenderCjkScaled (Ctx, GX + Scale, Y + Scale, Codes[i], Scale, COLOR_INK);
    RenderCjkScaled (Ctx, GX - Scale, Y, Codes[i], Scale, COLOR_INK);
    RenderCjkScaled (Ctx, GX, Y - Scale, Codes[i], Scale, COLOR_INK);
  }
  /* Drop shadow + face. */
  for (i = 0; i < Count; i++) {
    UINT32 GX = StartX + i * (16 * Scale + Scale);
    RenderCjkScaled (Ctx, GX + Scale, Y + Scale, Codes[i], Scale, COLOR_METAL_LO);
  }
  for (i = 0; i < Count; i++) {
    UINT32 GX = StartX + i * (16 * Scale + Scale);
    RenderCjkScaled (Ctx, GX, Y, Codes[i], Scale, Color);
  }
}

/* Faint decorative board watermark on the title background. */
static void
RenderBoardWatermark (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     Cell,
  UINT32     N
  )
{
  UINT32 i;

  for (i = 0; i < N; i++) {
    RenderLine (Ctx, X, Y + i * Cell, X + (N - 1) * Cell, Y + i * Cell,
                COLOR_SLAB_LT);
    RenderLine (Ctx, X + i * Cell, Y, X + i * Cell, Y + (N - 1) * Cell,
                COLOR_SLAB_LT);
  }
  /* A few scattered stones hint at a game in progress. */
  RenderCircle (Ctx, X + 2 * Cell, Y + 1 * Cell, Cell / 3, COLOR_INK);
  RenderCircle (Ctx, X + 4 * Cell, Y + 2 * Cell, Cell / 3, COLOR_METAL_HI);
  RenderCircle (Ctx, X + 1 * Cell, Y + 3 * Cell, Cell / 3, COLOR_INK);
  RenderCircle (Ctx, X + 3 * Cell, Y + 4 * Cell, Cell / 3, COLOR_METAL_HI);
}

/* Diagonal stripe band used as a divider accent. */
static void
RenderStripeBand (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     W,
  UINT32     H,
  UINT32     Color
  )
{
  UINT32 row;
  UINT32 col;

  for (row = 0; row < H; row++) {
    for (col = 0; col < W; col++) {
      if (((col + row * 2) / 6) & 1) {
        RenderPixel (Ctx, X + col, Y + row, Color);
      }
    }
  }
}

void
RenderStoneBlack (
  RenderCtx *Ctx,
  UINT32     CX,
  UINT32     CY,
  UINT32     Radius
  )
{
  int dx;
  int dy;
  int rr = (int)Radius;
  int rr2 = rr * rr;
  /* Highlight center offset toward upper-left. */
  int hx = -rr / 3;
  int hy = -rr / 3;
  int hl = (rr / 3) * (rr / 3) * 2;

  /* Deep-wood rim so the glass stone separates from the board. */
  RenderCircle (Ctx, CX, CY, rr + 1, COLOR_FRAME);

  for (dy = -rr; dy <= rr; dy++) {
    for (dx = -rr; dx <= rr; dx++) {
      int dist2 = dx * dx + dy * dy;
      if (dist2 <= rr2) {
        UINT32 Xp = (UINT32)((int)CX + dx);
        UINT32 Yp = (UINT32)((int)CY + dy);
        int    hd = (dx - hx) * (dx - hx) + (dy - hy) * (dy - hy);
        UINT32 Color;
        if (hd <= hl / 5) {
          /* tight specular highlight: polished glass */
          Color = COLOR_WHITE;
        } else if (hd <= hl) {
          Color = LerpColor (COLOR_STONE_HI, COLOR_BLACK, (UINT32)hd * 255 / hl);
        } else {
          Color = LerpColor (COLOR_BLACK, COLOR_STONE_LO, 60);
        }
        /* rim light: a cool band hugging the edge, brighter on the lower
           right where light bounces back off the board */
        if (dist2 >= rr2 - 2 * rr - 2) {
          UINT32 T = (dy < 0) ? 40 : 85;
          Color = LerpColor (Color, COLOR_STONE_RIM, T);
        }
        if (Xp < Ctx->Width && Yp < Ctx->Height) {
          Ctx->BackBuffer[Yp * Ctx->Width + Xp] = ToPixel (Ctx, Color);
        }
      }
    }
  }
}

void
RenderStoneWhite (
  RenderCtx *Ctx,
  UINT32     CX,
  UINT32     CY,
  UINT32     Radius
  )
{
  int dx;
  int dy;
  int rr = (int)Radius;
  int rr2 = rr * rr;
  int hx = -rr / 3;
  int hy = -rr / 3;
  int hl = (rr / 3) * (rr / 3) * 2;

  /* Warm golden rim: porcelain glow against the wood. */
  RenderCircle (Ctx, CX, CY, rr + 1, COLOR_WHI_RIM);

  for (dy = -rr; dy <= rr; dy++) {
    for (dx = -rr; dx <= rr; dx++) {
      int dist2 = dx * dx + dy * dy;
      if (dist2 <= rr2) {
        UINT32 Xp = (UINT32)((int)CX + dx);
        UINT32 Yp = (UINT32)((int)CY + dy);
        int    hd = (dx - hx) * (dx - hx) + (dy - hy) * (dy - hy);
        UINT32 Color;
        if (hd <= hl / 5) {
          Color = COLOR_WHITE;
        } else if (hd <= hl) {
          Color = LerpColor (COLOR_WHITE, 0xF4F4F4, (UINT32)hd * 255 / hl);
        } else {
          Color = LerpColor (0xF4F4F4, COLOR_WHI_LO, 96);
        }
        /* rim light: warm reflection band near the edge */
        if (dist2 >= rr2 - 2 * rr - 2) {
          UINT32 T = (dy < 0) ? 26 : 55;
          Color = LerpColor (Color, COLOR_WHI_RIM, T);
        }
        if (Xp < Ctx->Width && Yp < Ctx->Height) {
          Ctx->BackBuffer[Yp * Ctx->Width + Xp] = ToPixel (Ctx, Color);
        }
      }
    }
  }
}

/* Gold halo around every stone of the winning five. GameFindWinLine only
   records the anchor cell and direction, so the run length is recovered
   here (it can exceed five). Called again after the result overlay dims the
   board, otherwise the highlight would be swallowed by the dim layer. */
void
RenderWinHighlight (
  RenderCtx *Ctx,
  const Game *Game
  )
{
  uint32_t  Len = 0;
  uint32_t  i;
  int       Dr;
  int       Dc;
  CellValue Stone;

  if (Game->Status != STATUS_BLACK_WIN && Game->Status != STATUS_WHITE_WIN) {
    return;
  }
  if (Game->WinDir >= 4 || Game->WinRow >= BOARD_SIZE || Game->WinCol >= BOARD_SIZE) {
    return;
  }
  Stone = Game->Board[Game->WinRow][Game->WinCol];
  if (Stone == CELL_EMPTY) {
    return;
  }
  Dr = GameWinDirs[Game->WinDir][0];
  Dc = GameWinDirs[Game->WinDir][1];
  while (Len < BOARD_SIZE) {
    int R = (int)Game->WinRow + (int)Len * Dr;
    int C = (int)Game->WinCol + (int)Len * Dc;
    if (R < 0 || C < 0 || R >= (int)BOARD_SIZE || C >= (int)BOARD_SIZE) {
      break;
    }
    if (Game->Board[R][C] != Stone) {
      break;
    }
    Len++;
  }
  if (Len < 5) {
    return;
  }

  for (i = 0; i < Len; i++) {
    UINT32 sx = Ctx->BoardX + (UINT32)((int)Game->WinCol + (int)i * Dc) * Ctx->Cell;
    UINT32 sy = Ctx->BoardY + (UINT32)((int)Game->WinRow + (int)i * Dr) * Ctx->Cell;
    RenderCircle (Ctx, sx, sy, Ctx->StoneRadius + 3, COLOR_ACCENT);
    if (Stone == CELL_BLACK) {
      RenderStoneBlack (Ctx, sx, sy, Ctx->StoneRadius);
    } else {
      RenderStoneWhite (Ctx, sx, sy, Ctx->StoneRadius);
    }
  }
}

/* Cached procedural wood texture for the playing surface. Generated once
   per geometry; later frames just copy rows out of the cache. */
static EFI_GRAPHICS_OUTPUT_BLT_PIXEL *WoodCache = NULL;
static UINT32 WoodCacheW = 0;
static UINT32 WoodCacheH = 0;

/* Procedural lacquered-wood surface: vertical grain bands warped by smooth
   value noise, fine pore speckle, a diagonal lacquer sheen and edge shading.
   Renders into Dst (W*H pixels). */
static void
RenderWoodSurface (
  RenderCtx                     *Ctx,
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Dst,
  UINT32                         W,
  UINT32                         H
  )
{
  UINT32 r;
  UINT32 c;

  for (r = 0; r < H; r++) {
    for (c = 0; c < W; c++) {
      /* Low-frequency warp bends the grain bands; high frequency adds pores. */
      UINT32 Warp  = ValueNoise (c / 2 + 900, r / 5 + 700);
      UINT32 Pore  = ValueNoise (c * 3 + 55, r * 3 + 66);
      UINT32 BandX = c + ((Warp * 5) / 32) * 2;    /* up to ~10px sway */
      UINT32 Band  = (BandX / 34) & 1;
      UINT32 Tint;
      UINT32 Color;

      if (Band) {
        Tint = 26 + ((Warp * 3) / 24);
        Color = LerpColor (COLOR_WOOD, COLOR_WOOD_LO, Tint);
      } else {
        Tint = 20 + ((Warp * 3) / 24);
        Color = LerpColor (COLOR_WOOD_HI, COLOR_WOOD, Tint);
      }
      /* pores: darken scattered speckle */
      if ((Pore & 0x1C) == 4) {
        Color = LerpColor (Color, COLOR_WOOD_LO, 26);
      }
      /* lacquer sheen: one soft diagonal highlight band */
      {
        UINT32 d;
        INT32  dd = (INT32)(c + r) - (INT32)((W + H) * 5 / 12);
        if (dd < 0) {
          dd = -dd;
        }
        d = (UINT32)dd;
        if (d < 70) {
          Color = LerpColor (Color, COLOR_WOOD_GLOW, (70 - d) * 22 / 70);
        }
      }
      /* vignette: darken toward the surface rim */
      {
        UINT32 m = r;
        if (c < m) {
          m = c;
        }
        if (H - 1 - r < m) {
          m = H - 1 - r;
        }
        if (W - 1 - c < m) {
          m = W - 1 - c;
        }
        if (m < 14) {
          Color = LerpColor (Color, COLOR_WOOD_EDGE, (14 - m) * 10);
        }
      }
      Dst[r * W + c] = ToPixel (Ctx, Color);
    }
  }
}

void
RenderWoodBoard (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     W,
  UINT32     H
  )
{
  UINT32 r;
  UINT32 Border = 12;
  UINT32 SW = W - 2 * Border;
  UINT32 SH = H - 2 * Border;

  /* Deep-wood outer frame with a bevel: light top/left, dark bottom/right,
     rounded silhouette and corner studs. */
  RenderRoundRect (Ctx, X, Y, W, H, 14, COLOR_INK);
  RenderRoundRect (Ctx, X + 1, Y + 1, W - 2, H - 2, 13, COLOR_WOOD_EDGE);
  RenderRoundRect (Ctx, X + 2, Y + 2, W - 4, H - 4, 12,
                   LerpColor (COLOR_WOOD_EDGE, COLOR_WOOD, 70));
  /* bevel highlights */
  RenderRect (Ctx, X + 4, Y + 2, W - 8, 2, COLOR_WOOD_HI);
  RenderRect (Ctx, X + 2, Y + 4, 2, H - 8, COLOR_WOOD_HI);
  RenderRect (Ctx, X + 4, Y + H - 4, W - 8, 2, COLOR_WOOD_EDGE);
  RenderRect (Ctx, X + W - 4, Y + 4, 2, H - 8, COLOR_WOOD_EDGE);
  /* corner studs */
  RenderCircle (Ctx, X + 14, Y + 14, 3, COLOR_METAL);
  RenderCircle (Ctx, X + W - 14, Y + 14, 3, COLOR_METAL);
  RenderCircle (Ctx, X + 14, Y + H - 14, 3, COLOR_METAL);
  RenderCircle (Ctx, X + W - 14, Y + H - 14, 3, COLOR_METAL);
  RenderCircle (Ctx, X + 14, Y + 14, 1, COLOR_METAL_HI);
  RenderCircle (Ctx, X + W - 14, Y + 14, 1, COLOR_METAL_HI);
  RenderCircle (Ctx, X + 14, Y + H - 14, 1, COLOR_METAL_HI);
  RenderCircle (Ctx, X + W - 14, Y + H - 14, 1, COLOR_METAL_HI);

  /* Playing surface: generate once, then copy from cache every frame. */
  if (WoodCache == NULL || WoodCacheW != SW || WoodCacheH != SH) {
    if (WoodCache != NULL) {
      FreePool (WoodCache);
      WoodCache = NULL;
    }
    WoodCache = AllocatePool ((UINTN)SW * SH * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
    if (WoodCache == NULL) {
      /* Fall back to a flat fill if the allocation fails. */
      RenderRect (Ctx, X + Border, Y + Border, SW, SH, COLOR_WOOD);
      return;
    }
    WoodCacheW = SW;
    WoodCacheH = SH;
    RenderWoodSurface (Ctx, WoodCache, SW, SH);
  }
  {
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Base =
      Ctx->BackBuffer + (UINTN)Y * Ctx->Width + X;
    for (r = 0; r < SH; r++) {
      CopyMem (Base + (UINTN)r * Ctx->Width,
               WoodCache + (UINTN)r * SW,
               (UINTN)SW * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
    }
  }
}

/* ------------------------------------------------------------------ */
/* Text                                                                */
/* ------------------------------------------------------------------ */

void
RenderText (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  CONST CHAR8 *String,
  UINT32     Color
  )
{
  Font8x8DrawString (Ctx->BackBuffer, Ctx->Width, Ctx->Height, X, Y, String,
                     ToPixel (Ctx, Color));
}

void
RenderCjk (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT16     Code,
  UINT32     Color
  )
{
  Font16x16DrawChar (Ctx->BackBuffer, Ctx->Width, Ctx->Height, X, Y, Code,
                     ToPixel (Ctx, Color));
}

void
RenderCjkString (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  CONST UINT16 *Codes,
  UINT32     Color
  )
{
  UINT32 CurX = X;
  UINT32 i = 0;

  while (Codes[i] != 0) {
    CurX += Font16x16DrawChar (Ctx->BackBuffer, Ctx->Width, Ctx->Height,
                               CurX, Y, Codes[i], ToPixel (Ctx, Color));
    i++;
  }
}

/* ------------------------------------------------------------------ */
/* Difficulty icons: baby -> novice -> intermediate -> expert          */
/* ------------------------------------------------------------------ */

void
RenderIcon (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     Size,
  AiLevel    Level
  )
{
  INT32 cx = (INT32)X + (INT32)Size / 2;
  INT32 cy = (INT32)Y + (INT32)Size / 2;
  INT32 r  = (INT32)Size / 2 - 1;
  INT32 er = r / 5;          /* eye radius */
  INT32 ex = r / 2;          /* eye offset from center */

  switch (Level) {
    case LEVEL_BABY: {
      /* Baby: round face, big eyes, open smile, one curl of hair. */
      RenderCircle (Ctx, (UINT32)cx, (UINT32)cy, (UINT32)r, COLOR_WHITE);
      RenderCircle (Ctx, (UINT32)(cx - ex), (UINT32)(cy - r / 5), (UINT32)er, COLOR_BLACK);
      RenderCircle (Ctx, (UINT32)(cx + ex), (UINT32)(cy - r / 5), (UINT32)er, COLOR_BLACK);
      /* Smile: a short curved line (three segments). */
      RenderLine (Ctx, (UINT32)(cx - r / 2), (UINT32)(cy + r / 3),
                  (UINT32)cx, (UINT32)(cy + r / 2), COLOR_BLACK);
      RenderLine (Ctx, (UINT32)cx, (UINT32)(cy + r / 2),
                  (UINT32)(cx + r / 2), (UINT32)(cy + r / 3), COLOR_BLACK);
      /* Hair curl on top. */
      RenderLine (Ctx, (UINT32)cx, (UINT32)(cy - r),
                  (UINT32)(cx + r / 4), (UINT32)(cy - r - r / 4), COLOR_BLACK);
      break;
    }
    case LEVEL_NOVICE: {
      /* Novice: face + flat cap + neutral eyes. */
      RenderCircle (Ctx, (UINT32)cx, (UINT32)(cy + r / 5), (UINT32)(r * 3 / 4), COLOR_WHITE);
      RenderRect (Ctx, (UINT32)(cx - r), (UINT32)(cy - r / 2),
                  (UINT32)Size, (UINT32)(r / 2), COLOR_PANEL_LIT);
      RenderCircle (Ctx, (UINT32)(cx - r / 3), (UINT32)(cy + r / 5), (UINT32)(r / 6), COLOR_BLACK);
      RenderCircle (Ctx, (UINT32)(cx + r / 3), (UINT32)(cy + r / 5), (UINT32)(r / 6), COLOR_BLACK);
      break;
    }
    case LEVEL_INTERMEDIATE: {
      /* Intermediate: face + headband + determined angled eyes. */
      RenderCircle (Ctx, (UINT32)cx, (UINT32)cy, (UINT32)r, COLOR_WHITE);
      RenderRect (Ctx, (UINT32)(cx - r), (UINT32)(cy - r / 2),
                  (UINT32)Size, (UINT32)(r / 3), COLOR_ACCENT);
      RenderCircle (Ctx, (UINT32)(cx - r / 3), (UINT32)(cy + r / 6), (UINT32)(r / 6), COLOR_BLACK);
      RenderCircle (Ctx, (UINT32)(cx + r / 3), (UINT32)(cy + r / 6), (UINT32)(r / 6), COLOR_BLACK);
      /* Determined brows. */
      RenderLine (Ctx, (UINT32)(cx - r / 2), (UINT32)(cy - r / 6),
                  (UINT32)(cx - r / 6), (UINT32)(cy - r / 4), COLOR_BLACK);
      RenderLine (Ctx, (UINT32)(cx + r / 6), (UINT32)(cy - r / 4),
                  (UINT32)(cx + r / 2), (UINT32)(cy - r / 6), COLOR_BLACK);
      break;
    }
    case LEVEL_EXPERT:
    default: {
      /* Expert: old master - bald top, bushy white brows, long beard. */
      RenderCircle (Ctx, (UINT32)cx, (UINT32)(cy - r / 5), (UINT32)(r * 2 / 3), COLOR_WHITE);
      /* Beard: a tapering triangle of white below the face. */
      RenderLine (Ctx, (UINT32)(cx - r / 2), (UINT32)(cy + r / 4),
                  (UINT32)cx, (UINT32)(cy + r), COLOR_WHITE);
      RenderLine (Ctx, (UINT32)(cx + r / 2), (UINT32)(cy + r / 4),
                  (UINT32)cx, (UINT32)(cy + r), COLOR_WHITE);
      RenderLine (Ctx, (UINT32)(cx - r / 2), (UINT32)(cy + r / 4),
                  (UINT32)(cx + r / 2), (UINT32)(cy + r / 4), COLOR_WHITE);
      /* Eyes. */
      RenderCircle (Ctx, (UINT32)(cx - r / 4), (UINT32)(cy - r / 4), (UINT32)(r / 8), COLOR_BLACK);
      RenderCircle (Ctx, (UINT32)(cx + r / 4), (UINT32)(cy - r / 4), (UINT32)(r / 8), COLOR_BLACK);
      /* Bushy brows: thick horizontal bars above the eyes. */
      RenderRect (Ctx, (UINT32)(cx - r / 2), (UINT32)(cy - r / 3),
                  (UINT32)(r / 3), 2, COLOR_BLACK);
      RenderRect (Ctx, (UINT32)(cx + r / 6), (UINT32)(cy - r / 3),
                  (UINT32)(r / 3), 2, COLOR_BLACK);
      break;
    }
  }
}

/* ------------------------------------------------------------------ */
/* Software mouse cursor                                               */
/* ------------------------------------------------------------------ */

/* A clean arrow for menus and panels: 8 wide x 16 tall, MSB = leftmost.
   The 1px outline is generated by dilation so the shape stays crisp on
   both light wood and dark panels. */
static const UINT8 ArrowShape[16] = {
  0x80, 0xC0, 0xE0, 0xF0, 0xF8, 0xFC, 0xFE, 0xFF,
  0xFC, 0xD8, 0xCC, 0x0C, 0x0C, 0x00, 0x00, 0x00
};

#define ARROW_W 8
#define ARROW_H 16

static bool
ArrowPixelSet (
  INT32 X,
  INT32 Y
  )
{
  if (X < 0 || Y < 0 || X >= ARROW_W || Y >= ARROW_H) {
    return false;
  }
  return (ArrowShape[Y] & (0x80 >> X)) != 0;
}

static void
CursorPixel (
  RenderCtx *Ctx,
  INT32      X,
  INT32      Y,
  UINT32     Color
  )
{
  if (X < 0 || Y < 0 || (UINT32)X >= Ctx->Width || (UINT32)Y >= Ctx->Height) {
    return;
  }
  Ctx->BackBuffer[(UINT32)Y * Ctx->Width + (UINT32)X] = ToPixel (Ctx, Color);
}

/* Over the board the arrow is replaced by a crosshair centred exactly on
   the hit-test pixel, with a small white centre dot. This makes it obvious
   which intersection a click will choose. */
static void
RenderBoardCrosshair (
  RenderCtx *Ctx,
  INT32      X,
  INT32      Y
  )
{
  INT32  dx;
  INT32  dy;
  UINT32 Color;
  INT32  t;

  for (dy = -11; dy <= 11; dy++) {
    for (dx = -11; dx <= 11; dx++) {
      INT32 D2 = dx * dx + dy * dy;

      if (D2 > 121) {
        continue;
      }
      if (D2 >= 81) {
        Color = COLOR_BLACK;        /* thin shadow outside the bright ring */
      } else if (D2 >= 49) {
        Color = COLOR_ACCENT;       /* 2px gold ring */
      } else if (D2 <= 4) {
        Color = COLOR_WHITE;        /* exact hotspot */
      } else if (D2 <= 9) {
        Color = COLOR_BLACK;        /* ring around the centre dot */
      } else {
        continue;
      }
      CursorPixel (Ctx, X + dx, Y + dy, Color);
    }
  }
  /* Four ticks make the cross legible against any wood grain. */
  for (t = 13; t <= 16; t++) {
    CursorPixel (Ctx, X + t, Y, COLOR_WHITE);
    CursorPixel (Ctx, X - t, Y, COLOR_WHITE);
    CursorPixel (Ctx, X, Y + t, COLOR_WHITE);
    CursorPixel (Ctx, X, Y - t, COLOR_WHITE);
    CursorPixel (Ctx, X + t, Y + 1, COLOR_BLACK);
    CursorPixel (Ctx, X - t, Y - 1, COLOR_BLACK);
    CursorPixel (Ctx, X + 1, Y + t, COLOR_BLACK);
    CursorPixel (Ctx, X - 1, Y - t, COLOR_BLACK);
  }
}

static void
RenderArrowCursor (
  RenderCtx *Ctx,
  INT32      X,
  INT32      Y
  )
{
  INT32 Row;
  INT32 Col;

  /* White fill. */
  for (Row = 0; Row < ARROW_H; Row++) {
    for (Col = 0; Col < ARROW_W; Col++) {
      if (ArrowPixelSet (Col, Row)) {
        CursorPixel (Ctx, X + Col, Y + Row, COLOR_WHITE);
      }
    }
  }
  /* 1px black outline generated from the fill mask. */
  for (Row = -1; Row <= ARROW_H; Row++) {
    for (Col = -1; Col <= ARROW_W; Col++) {
      bool Inside = ArrowPixelSet (Col, Row);
      bool Near = false;
      INT32 ddy;
      INT32 ddx;

      if (Inside) {
        continue;
      }
      for (ddy = -1; ddy <= 1 && !Near; ddy++) {
        for (ddx = -1; ddx <= 1; ddx++) {
          if (ArrowPixelSet (Col + ddx, Row + ddy)) {
            Near = true;
            break;
          }
        }
      }
      if (Near) {
        CursorPixel (Ctx, X + Col, Y + Row, COLOR_BLACK);
      }
    }
  }
}

void
RenderMouseCursor (
  RenderCtx *Ctx
  )
{
  INT32  X;
  INT32  Y;
  UINT32 Row;
  UINT32 Col;

  if (!Ctx->MouseValid) {
    return;
  }
  X = (INT32)Ctx->MouseX;
  Y = (INT32)Ctx->MouseY;

  /* Snap the crosshair with the very same mapping HandleMouse uses when a
     click lands, so the reticle, the ghost stone and the placed stone are
     guaranteed to share one intersection. */
  if (Ctx->Screen == SCREEN_GAME &&
      RenderPixelToCell (Ctx, (UINT32)X, (UINT32)Y, &Row, &Col)) {
    RenderBoardCrosshair (Ctx,
                          (INT32)(Ctx->BoardX + Col * Ctx->Cell),
                          (INT32)(Ctx->BoardY + Row * Ctx->Cell));
  } else {
    RenderArrowCursor (Ctx, X, Y);
  }
}

/* ------------------------------------------------------------------ */
/* Blended primitives (for hover ghost stones + result panel)          */
/* ------------------------------------------------------------------ */

/* Writes a pixel blended with the existing back-buffer content. T=255 means
   fully the new color. Used for translucent overlays (ghost stones, the
   dimmed result backdrop) without a separate alpha channel. */
static void
RenderPixelBlend (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     Color,
  UINT32     T
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Px;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL_UNION U;
  UINT32 R;
  UINT32 G;
  UINT32 B;

  if (X >= Ctx->Width || Y >= Ctx->Height) {
    return;
  }
  Px = Ctx->BackBuffer[Y * Ctx->Width + X];
  U.Pixel = Px;
  /* Unpack the destination in its native channel order. For the BGR fixed
     format the buffer bytes are [B][G][R][X] (ToPixel packs them that way),
     so on little-endian Raw the channels sit at bits 0/8/16. */
  if (Ctx->PixelFormat == PixelBlueGreenRedReserved8BitPerColor) {
    B = (U.Raw >> 0) & 0xFF;
    G = (U.Raw >> 8) & 0xFF;
    R = (U.Raw >> 16) & 0xFF;
  } else {
    R = (U.Raw >> 24) & 0xFF;
    G = (U.Raw >> 16) & 0xFF;
    B = (U.Raw >> 8) & 0xFF;
  }
  R = R + (((Color >> 16) & 0xFF) - R) * T / 255;
  G = G + (((Color >> 8) & 0xFF) - G) * T / 255;
  B = B + ((Color & 0xFF) - B) * T / 255;
  Ctx->BackBuffer[Y * Ctx->Width + X] = ToPixel (Ctx, (R << 16) | (G << 8) | B);
}

/* Translucent disc: a ghost preview of the stone about to be placed. */
static void
RenderGhostStone (
  RenderCtx *Ctx,
  UINT32     CX,
  UINT32     CY,
  UINT32     Radius,
  bool       Black
  )
{
  int dx;
  int dy;
  int rr = (int)Radius;
  int rr2 = rr * rr;
  UINT32 Base = Black ? 0x202020 : 0xE0E0E0;

  for (dy = -rr; dy <= rr; dy++) {
    for (dx = -rr; dx <= rr; dx++) {
      if (dx * dx + dy * dy <= rr2) {
        RenderPixelBlend (Ctx, (UINT32)((int)CX + dx), (UINT32)((int)CY + dy),
                          Base, 110);
      }
    }
  }
}

/* ------------------------------------------------------------------ */
/* Screens                                                             */
/* ------------------------------------------------------------------ */

UINT32
RenderCellCenterX (
  const RenderCtx *Ctx,
  UINT32           Col
  )
{
  return Ctx->BoardX + Col * Ctx->Cell + Ctx->Cell / 2;
}

UINT32
RenderCellCenterY (
  const RenderCtx *Ctx,
  UINT32           Row
  )
{
  return Ctx->BoardY + Row * Ctx->Cell + Ctx->Cell / 2;
}

bool
RenderPixelToCell (
  const RenderCtx *Ctx,
  UINT32           X,
  UINT32           Y,
  UINT32          *Row,
  UINT32          *Col
  )
{
  INT32 bx;
  INT32 by;
  INT32 cell = (INT32)Ctx->Cell;
  INT32 half = cell / 2;
  INT32 span = (INT32)BOARD_SIZE * cell;

  if (cell <= 0) {
    return false;
  }
  bx = (INT32)X - (INT32)Ctx->BoardX - half;
  by = (INT32)Y - (INT32)Ctx->BoardY - half;
  if (bx < 0 || by < 0 || bx >= span || by >= span) {
    return false;
  }
  /* Nearest intersection: round to the closest cell center. */
  *Col = (UINT32)((bx + half) / cell);
  *Row = (UINT32)((by + half) / cell);
  if (*Row >= BOARD_SIZE || *Col >= BOARD_SIZE) {
    return false;
  }
  return true;
}

/* ------------------------------------------------------------------ */
/* Screens                                                             */
/* ------------------------------------------------------------------ */

/* CJK strings used by the UI (codepoint arrays, NUL-terminated). */
static const UINT16 CjkTitle[]     = { 0x4E94, 0x5B50, 0x68CB, 0x6E38, 0x620F, 0 }; /* WuziQi game */
static const UINT16 CjkPve[]       = { 0x4EBA, 0x673A, 0x5BF9, 0x5F08, 0 };          /* PvE */
static const UINT16 CjkPvp[]       = { 0x53CC, 0x4EBA, 0x5BF9, 0x6218, 0 };          /* PvP */
static const UINT16 CjkSelectMode[]= { 0x9009, 0x62E9, 0x6A21, 0x5F0F, 0 };          /* Select mode */
static const UINT16 CjkEnterStart[]= { 0x56DE, 0x8F66, 0x5F00, 0x59CB, 0 };          /* Enter to start */
static const UINT16 CjkYou[]       = { 0x8F6E, 0x5230, 0x4F60, 0x843D, 0x5B50, 0 };  /* Your turn */
static const UINT16 CjkAiThink[]   = { 0x7535, 0x8111, 0x601D, 0x8003, 0x4E2D, 0 };  /* AI thinking */
static const UINT16 CjkBlackWin[]  = { 0x9ED1, 0x65B9, 0x80DC, 0x5229, 0x21, 0 };    /* Black wins! */
static const UINT16 CjkWhiteWin[]  = { 0x767D, 0x65B9, 0x80DC, 0x5229, 0x21, 0 };    /* White wins! */
static const UINT16 CjkDraw[]      = { 0x5E73, 0x5C40, 0 };                          /* Draw */
static const UINT16 CjkAgain[]     = { 0x56DE, 0x8F66, 0x91CD, 0x65B0, 0x5F00, 0x59CB, 0 }; /* Enter to restart */
static const UINT16 CjkMenu[]      = { 0x83DC, 0x5355, 0 };                          /* Menu */
static const UINT16 CjkHelp[]      = { 0x5E2E, 0x52A9, 0 };                          /* Help */
static const UINT16 CjkAbout[]     = { 0x5173, 0x4E8E, 0 };                          /* About */
static const UINT16 CjkLevel[]     = { 0x96BE, 0x5EA6, 0 };                          /* Difficulty */
static const UINT16 CjkBaby[]      = { 0x5A74, 0x513F, 0 };                          /* Baby */
static const UINT16 CjkNovice[]    = { 0x521D, 0x7EA7, 0 };                          /* Novice */
static const UINT16 CjkMiddle[]    = { 0x4E2D, 0x7EA7, 0 };                          /* Intermediate */
static const UINT16 CjkExpert[]    = { 0x4E13, 0x5BB6, 0 };                          /* Expert */
static const UINT16 CjkMove[]      = { 0x7B2C, 0 };                                  /* Round */
static const UINT16 CjkRound[]     = { 0x5C40, 0 };                                  /*  */
static const UINT16 CjkLevelWords[4][3] = {
  { 0x5A74, 0x513F, 0 },   /* Baby */
  { 0x521D, 0x7EA7, 0 },   /* Novice */
  { 0x4E2D, 0x7EA7, 0 },   /* Intermediate */
  { 0x4E13, 0x5BB6, 0 }    /* Expert */
};
static const UINT16 CjkResult[]    = { 0x7ED3, 0x679C, 0 };                          /* Result */
static const UINT16 CjkHistory[]   = { 0x843D, 0x5B50, 0x8BB0, 0x5F55, 0 };          /* Move history */
static const UINT16 CjkTurn[]      = { 0x56DE, 0x5408, 0 };                          /* Turn */
static const UINT16 CjkBackMenu[]  = { 0x8FD4, 0x56DE, 0x83DC, 0x5355, 0 };          /* Back to menu */
static const UINT16 CjkClickLevel[]= { 0x70B9, 0x51FB, 0x5207, 0x6362, 0 };          /* Click to switch */

/* ================================================================== */
/* 12x16 text helpers: same 16-row baseline as the CJK face            */
/* ================================================================== */

static UINT32
Width12 (
  CONST CHAR8 *String
  )
{
  UINT32 Len = 0;

  if (String == NULL) {
    return 0;
  }
  while (String[Len] != 0) {
    Len++;
  }
  return Len * FONT12X16_ADVANCE;
}

static void
Text12 (
  RenderCtx   *Ctx,
  UINT32       X,
  UINT32       Y,
  CONST CHAR8 *String,
  UINT32       Color
  )
{
  Font12x16DrawString (Ctx->BackBuffer, Ctx->Width, Ctx->Height,
                       X, Y, String, ToPixel (Ctx, Color));
}

static void
Text12Center (
  RenderCtx   *Ctx,
  UINT32       Y,
  CONST CHAR8 *String,
  UINT32       Color
  )
{
  UINT32 W = Width12 (String);

  Text12 (Ctx, (Ctx->Width > W) ? (Ctx->Width - W) / 2 : 0, Y, String, Color);
}

/* UTF-16 to the ASCII face, one cell per code unit (build stamps etc). */
static void
Text12Wide (
  RenderCtx    *Ctx,
  UINT32        X,
  UINT32        Y,
  CONST CHAR16 *String,
  UINT32        Color
  )
{
  UINT32 i = 0;

  if (String == NULL) {
    return;
  }
  while (String[i] != 0) {
    if (String[i] < 0x80) {
      Font12x16DrawChar (Ctx->BackBuffer, Ctx->Width, Ctx->Height, X, Y,
                         (UINT8)String[i], ToPixel (Ctx, Color));
    }
    X += FONT12X16_ADVANCE;
    i++;
  }
}

static UINT32
WidthCjk (
  CONST UINT16 *Codes
  )
{
  UINT32 n = 0;

  while (Codes[n] != 0) {
    n++;
  }
  return n * (FONT16X16_WIDTH + 2);
}

static void
CjkCenter (
  RenderCtx    *Ctx,
  UINT32        Y,
  CONST UINT16 *Codes,
  UINT32        Color
  )
{
  UINT32 W = WidthCjk (Codes);

  RenderCjkString (Ctx, (Ctx->Width > W) ? (Ctx->Width - W) / 2 : 0, Y,
                   Codes, Color);
}

/* Decimal without printf; returns the digit count. */
static UINT32
UintToAscii (
  UINT32 Value,
  CHAR8  *Out
  )
{
  CHAR8  Tmp[12];
  UINT32 n = 0;
  UINT32 i;

  if (Value == 0) {
    Out[0] = '0';
    Out[1] = 0;
    return 1;
  }
  while (Value > 0) {
    Tmp[n++] = (CHAR8)('0' + (Value % 10));
    Value /= 10;
  }
  for (i = 0; i < n; i++) {
    Out[i] = Tmp[n - 1 - i];
  }
  Out[n] = 0;
  return n;
}

/* One glyph, two chars: "" and "" around the round number. */
static const UINT16 CjkDi[]  = { 0x7B2C, 0 };        /* round: di */
static const UINT16 CjkJu[]  = { 0x5C40, 0 };        /* round: ju */
static const UINT16 CjkNi[]  = { 0x4F60, 0 };        /* named */
static const UINT16 CjkCpu[] = { 0x7535, 0x8111, 0 };/* named */
static const UINT16 CjkUndo[]= { 0x6094, 0x68CB, 0 };    /* undo */
static const UINT16 CjkConfirmRestart[] =
  { 0x786E, 0x8BA4, 0x91CD, 0x5F00, 0 };             /* named */
static const UINT16 CjkMouse[]    = { 0x9F20, 0x6807, 0 };        /* named */
static const UINT16 CjkKeys[]     = { 0x952E, 0x76D8, 0 };        /* named */
static const UINT16 CjkScore[]    = { 0x6BD4, 0x5206, 0 };        /* named */

/* " N " */
static void
ScoreRound (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     RoundNo
  )
{
  CHAR8  Buf[12];
  UINT32 Len = UintToAscii (RoundNo, Buf);

  RenderCjkString (Ctx, X, Y, CjkDi, COLOR_TEXT);
  Text12 (Ctx, X + 22, Y + 2, Buf, COLOR_ACCENT);
  RenderCjkString (Ctx, X + 22 + Len * FONT12X16_ADVANCE + 8, Y, CjkJu, COLOR_TEXT);
}

/* " x : y " */
static void
ScoreTally (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     Wins,
  UINT32     Losses
  )
{
  CHAR8 Buf[8];
  UINT32 Len;

  RenderCjkString (Ctx, X, Y, CjkNi, COLOR_TEXT);
  X += 22;
  Len = UintToAscii (Wins, Buf);
  Text12 (Ctx, X, Y + 2, Buf, COLOR_ACCENT);
  X += Len * FONT12X16_ADVANCE + 6;
  Text12 (Ctx, X, Y + 2, ":", COLOR_TEXT);
  X += FONT12X16_ADVANCE + 6;
  Len = UintToAscii (Losses, Buf);
  Text12 (Ctx, X, Y + 2, Buf, COLOR_TEXT);
  X += Len * FONT12X16_ADVANCE + 10;
  RenderCjkString (Ctx, X, Y, CjkCpu, COLOR_TEXT);
}

/* ================================================================== */
/* Title screen: mode cards + difficulty chips                         */
/* ================================================================== */

void
RenderTitle (
  RenderCtx *Ctx,
  UINT32     SelectedIndex,
  AiLevel    Level
  )
{
  UINT32 i;
  UINT32 W = Ctx->Width;
  UINT32 CardW = 480;
  UINT32 CardX = (W - CardW) / 2;

  /* Deep-space gradient backdrop. */
  RenderGradientV (Ctx, 0, 0, W, Ctx->Height, 0x0E1720, 0x1E2C3A);

  /* Breathing halo behind the heading: brightness follows a triangle wave
     over Tick, giving the menu a subtle pulse. */
  {
    UINT32 Span = 64;
    UINT32 Phase = Ctx->Tick % (Span * 2);
    UINT32 Tri = (Phase < Span) ? Phase : (Span * 2 - Phase);
    UINT32 Glow = 14 + Tri * 26 / Span;
    UINT32 hy;
    for (hy = 70; hy < 240; hy++) {
      UINT32 rowW = 300 + (hy - 70) * (hy < 155 ? 6 : -6);
      if (rowW > W) {
        rowW = W;
      }
      RenderRect (Ctx, (W - rowW) / 2, hy, rowW, 1,
                  LerpColor (0x0E1720, COLOR_TEAL, Glow));
    }
  }

  /* Drifting light motes (pure function of Tick; redrawn by Main). */
  RenderParticles (Ctx);

  /* Faint board watermarks in the lower corners for a game-like feel. */
  RenderBoardWatermark (Ctx, 44, 470, 30, 6);
  RenderBoardWatermark (Ctx, W - 44 - 5 * 30, 470, 30, 6);

  /* Thin outer frame with a metal top rail. */
  RenderRectOutline (Ctx, 10, 10, W - 20, Ctx->Height - 20, COLOR_SLAB_LT);
  RenderRect (Ctx, 10, 10, W - 20, 3, COLOR_METAL);
  /* Title-detection rule: GIF driver samples (100,96) for PANEL_LIT. */
  RenderRect (Ctx, 0, 96, W, 2, COLOR_PANEL_LIT);
  RenderStripeBand (Ctx, 0, 212, W, 4, COLOR_SLAB_LT);

  /* Oversized outlined heading. */
  RenderBigTitle (Ctx, 118, CjkTitle, 3, COLOR_ACCENT);
  Text12Center (Ctx, 176, "G O M O K U   /   F I V E   I N   A   R O W", COLOR_TEAL);

  /* Section label + two glass mode cards. */
  CjkCenter (Ctx, 230, CjkSelectMode, COLOR_TEXT);
  for (i = 0; i < 2; i++) {
    UINT32 y = 264 + i * 82;
    bool   Selected = (SelectedIndex == i);

    RenderRoundRect (Ctx, CardX, y, CardW, 68, 12,
                     Selected ? COLOR_CARD_HI : COLOR_CARD);
    RenderRoundOutline (Ctx, CardX, y, CardW, 68, 12,
                        Selected ? COLOR_ACCENT : COLOR_METAL);

    /* Accent colour bar on the left edge. */
    RenderRect (Ctx, CardX + 4, y + 10, 5, 48,
                Selected ? COLOR_ACCENT : COLOR_METAL);

    if (Selected) {
      Text12 (Ctx, CardX + 18, y + 26, ">", COLOR_ACCENT);
    }
    if (i == 0) {
      RenderIcon (Ctx, CardX + 40, y + 10, 48, LEVEL_EXPERT);
      RenderCjkString (Ctx, CardX + 108, y + 12, CjkPve, COLOR_TEXT);
      Text12 (Ctx, CardX + 108, y + 36, "PLAY VS COMPUTER", COLOR_COORD);
    } else {
      RenderStoneBlack (Ctx, CardX + 62, y + 34, 15);
      RenderStoneWhite (Ctx, CardX + 96, y + 34, 15);
      RenderCjkString (Ctx, CardX + 128, y + 12, CjkPvp, COLOR_TEXT);
      Text12 (Ctx, CardX + 128, y + 36, "TWO PLAYERS", COLOR_COORD);
    }
  }

  /* Difficulty row: four rounded chips. */
  {
    UINT32 ChipW = 112;
    UINT32 Gap = 12;
    UINT32 Total = 4 * ChipW + 3 * Gap;
    UINT32 CX = (W - Total) / 2;
    UINT32 CY = 448;

    CjkCenter (Ctx, 426, CjkLevel, COLOR_TEXT);
    for (i = 0; i < 4 && i < LEVEL_COUNT; i++) {
      UINT32 x = CX + i * (ChipW + Gap);
      bool   On = ((UINT32)Level == i);

      RenderRoundRect (Ctx, x, CY, ChipW, 56, 10,
                       On ? COLOR_CARD_HI : COLOR_CARD);
      RenderRoundOutline (Ctx, x, CY, ChipW, 56, 10,
                          On ? COLOR_ACCENT : COLOR_METAL);
      RenderIcon (Ctx, x + 8, CY + 10, 36, (AiLevel)i);
      RenderCjkString (Ctx, x + 50, CY + 20, CjkLevelWords[i],
                       On ? COLOR_ACCENT : COLOR_TEXT);
    }
  }

  /* Primary call to action. */
  RenderRoundRect (Ctx, (W - 260) / 2, 536, 260, 40, 10, COLOR_CARD);
  RenderRoundOutline (Ctx, (W - 260) / 2, 536, 260, 40, 10, COLOR_TEAL);
  CjkCenter (Ctx, 544, CjkEnterStart, COLOR_ACCENT);

  /* Key-cap shortcut strip. */
  {
    UINT32 Ky = 606;
    UINT32 KW = 150;
    UINT32 Gap = 20;
    UINT32 Total = 3 * KW + 2 * Gap;
    UINT32 KX = (W - Total) / 2;
    for (i = 0; i < 3; i++) {
      UINT32 x = KX + i * (KW + Gap);
      RenderRoundRect (Ctx, x, Ky, KW, 30, 8, COLOR_SLAB_DK);
      RenderRoundOutline (Ctx, x, Ky, KW, 30, 8, COLOR_METAL);
    }
    /* Centre each label in its own key cap. */
    {
      UINT32 Tw = Width12 ("ENTER=START");
      Text12 (Ctx, KX + (KW - Tw) / 2, Ky + 9, "ENTER=START", COLOR_COORD);
      Tw = Width12 ("H = HELP");
      Text12 (Ctx, KX + KW + Gap + (KW - Tw) / 2, Ky + 9, "H = HELP", COLOR_COORD);
      Tw = Width12 ("A = ABOUT");
      Text12 (Ctx, KX + 2 * (KW + Gap) + (KW - Tw) / 2, Ky + 9, "A = ABOUT", COLOR_COORD);
    }
  }

  /* Version corner mark. */
  Text12 (Ctx, W - 10 * FONT12X16_ADVANCE - 20, Ctx->Height - 34,
          APP_VERSION_ASCII, COLOR_METAL);
}

/* ================================================================== */
/* Game screen                                                         */
/* ================================================================== */

void
RenderGame (
  RenderCtx *Ctx,
  const Game *Game,
  AiLevel     Level,
  UINT32      CursorRow,
  UINT32      CursorCol,
  bool        CursorVisible,
  bool        AiThinking,
  UINT32      RoundNo,
  UINT32      Wins,
  UINT32      Losses
  )
{
  UINT32 R;
  UINT32 C;
  UINT32 PX = Ctx->PanelX;
  UINT32 PW = Ctx->PanelW - 20;

  /* Same deep-space backdrop as the title, so the HUD floats on it. */
  RenderGradientV (Ctx, 0, 0, Ctx->Width, Ctx->Height, 0x0E1720, 0x1E2C3A);

  /* Board: lacquered wood, bevelled frame, grid, star points. */
  RenderWoodBoard (Ctx, Ctx->BoardX - 12, Ctx->BoardY - 12,
                   Ctx->Cell * BOARD_SIZE + 24, Ctx->Cell * BOARD_SIZE + 24);
  for (R = 0; R < BOARD_SIZE; R++) {
    RenderLine (Ctx, Ctx->BoardX, Ctx->BoardY + R * Ctx->Cell,
                Ctx->BoardX + (BOARD_SIZE - 1) * Ctx->Cell,
                Ctx->BoardY + R * Ctx->Cell, COLOR_GRID);
  }
  for (C = 0; C < BOARD_SIZE; C++) {
    RenderLine (Ctx, Ctx->BoardX + C * Ctx->Cell, Ctx->BoardY,
                Ctx->BoardX + C * Ctx->Cell,
                Ctx->BoardY + (BOARD_SIZE - 1) * Ctx->Cell, COLOR_GRID);
  }
  {
    static const UINT32 Stars[5][2] = {
      { 3, 3 }, { 3, 11 }, { 11, 3 }, { 11, 11 }, { 7, 7 }
    };
    UINT32 i;
    for (i = 0; i < 5; i++) {
      UINT32 sx = Ctx->BoardX + Stars[i][1] * Ctx->Cell;
      UINT32 sy = Ctx->BoardY + Stars[i][0] * Ctx->Cell;
      /* glowing star: dark wood rim + warm core */
      RenderCircle (Ctx, sx, sy, 4, COLOR_FRAME);
      RenderCircle (Ctx, sx, sy, 2, COLOR_STAR_LITE);
    }
  }

  /* Coordinates: light engravings on the metal bezel. Row numbers use a
     fixed two-digit slot, keeping the right edge aligned for 1..15. */
  {
    CHAR8  Lab[4];
    UINT32 i;
    for (i = 0; i < BOARD_SIZE; i++) {
      Lab[0] = (CHAR8)('A' + i);
      Lab[1] = 0;
      RenderText (Ctx, Ctx->BoardX + i * Ctx->Cell + (Ctx->Cell - 8) / 2,
                  Ctx->BoardY - 21, Lab, COLOR_COORD_WARM);
      Lab[0] = (CHAR8)('0' + (i + 1) / 10);
      Lab[1] = (CHAR8)('0' + (i + 1) % 10);
      Lab[2] = 0;
      RenderText (Ctx, Ctx->BoardX - 27, Ctx->BoardY + i * Ctx->Cell - 4,
                  Lab, COLOR_COORD_WARM);
    }
  }

  /* Stones with drop shadow. */
  for (R = 0; R < BOARD_SIZE; R++) {
    for (C = 0; C < BOARD_SIZE; C++) {
      if (Game->Board[R][C] != CELL_EMPTY) {
        UINT32 sx = Ctx->BoardX + C * Ctx->Cell;
        UINT32 sy = Ctx->BoardY + R * Ctx->Cell;
        RenderCircle (Ctx, sx + 3, sy + 3, Ctx->StoneRadius, COLOR_SHADOW);
        if (Game->Board[R][C] == CELL_BLACK) {
          RenderStoneBlack (Ctx, sx, sy, Ctx->StoneRadius);
        } else {
          RenderStoneWhite (Ctx, sx, sy, Ctx->StoneRadius);
        }
      }
    }
  }

  /* Placement pulse: a widening accent rim for the first frames after a
     stone lands. Stands in for sound, which UEFI does not give us. */
  if (Game->LastRow < BOARD_SIZE && Game->LastCol < BOARD_SIZE &&
      Ctx->PlaceAge < 3) {
    UINT32 sx = Ctx->BoardX + Game->LastCol * Ctx->Cell;
    UINT32 sy = Ctx->BoardY + Game->LastRow * Ctx->Cell;
    UINT32 rr = Ctx->StoneRadius + 3 + Ctx->PlaceAge * 2;
    RenderCircle (Ctx, sx, sy, rr, COLOR_ACCENT);
    if (Game->Board[Game->LastRow][Game->LastCol] == CELL_BLACK) {
      RenderStoneBlack (Ctx, sx, sy, Ctx->StoneRadius);
    } else {
      RenderStoneWhite (Ctx, sx, sy, Ctx->StoneRadius);
    }
  } else if (Game->LastRow < BOARD_SIZE && Game->LastCol < BOARD_SIZE) {
    /* Steady state: thin marker rim on the latest stone. */
    UINT32 sx = Ctx->BoardX + Game->LastCol * Ctx->Cell;
    UINT32 sy = Ctx->BoardY + Game->LastRow * Ctx->Cell;
    RenderCircle (Ctx, sx, sy, Ctx->StoneRadius + 2, COLOR_HILIGHT);
    if (Game->Board[Game->LastRow][Game->LastCol] == CELL_BLACK) {
      RenderStoneBlack (Ctx, sx, sy, Ctx->StoneRadius);
    } else {
      RenderStoneWhite (Ctx, sx, sy, Ctx->StoneRadius);
    }
  }

  /* Hover ghost + cursor box. */
  if (CursorVisible && CursorRow < BOARD_SIZE && CursorCol < BOARD_SIZE &&
      Game->Status == STATUS_PLAYING &&
      Game->Board[CursorRow][CursorCol] == CELL_EMPTY) {
    UINT32 sx = Ctx->BoardX + CursorCol * Ctx->Cell;
    UINT32 sy = Ctx->BoardY + CursorRow * Ctx->Cell;
    bool   Black = (Game->Mode == PLAY_PVE) || (Game->MoveCount % 2 == 0);
    INT32  hw = (INT32)Ctx->StoneRadius + 4;

    RenderGhostStone (Ctx, sx, sy, Ctx->StoneRadius, Black);
    RenderRectOutline (Ctx, sx - (UINT32)hw, sy - (UINT32)hw,
                       (UINT32)(hw * 2), (UINT32)(hw * 2), COLOR_ACCENT);
  }

  /* ---------------- Sidebar: translucent HUD glass ---------------- */
  for (R = 24; R < Ctx->Height - 76; R++) {
    for (C = PX; C < PX + PW; C++) {
      RenderPixelBlend (Ctx, C, R, COLOR_DIM, 178);
    }
  }
  RenderRoundOutline (Ctx, PX, 24, PW, Ctx->Height - 100, 10, COLOR_METAL);
  RenderRect (Ctx, PX + 12, 56, PW - 24, 2, COLOR_CARD_HI);
  RenderCjkString (Ctx, PX + 16, 33, CjkLevel, COLOR_ACCENT);

  RenderIcon (Ctx, PX + 14, 72, 44, Level);
  RenderCjkString (Ctx, PX + 68, 86, CjkLevelWords[Level], COLOR_TEXT);
  Text12 (Ctx, PX + 14, 124, "CLICK TO CHANGE", COLOR_PANEL_LIT);
  RenderRect (Ctx, PX + 14, 148, PW - 28, 2, COLOR_CARD_HI);

  /* Match score across rounds. */
  ScoreRound (Ctx, PX + 14, 160, RoundNo);
  ScoreTally (Ctx, PX + 14, 188, Wins, Losses);
  RenderRect (Ctx, PX + 14, 216, PW - 28, 2, COLOR_CARD_HI);

  Text12 (Ctx, PX + 14, 228, "MODE", COLOR_PANEL_LIT);
  RenderCjkString (Ctx, PX + 74, 226, Game->Mode == PLAY_PVE ? CjkPve : CjkPvp, COLOR_TEXT);

  {
    CHAR8  Buf[16];
    UINT32 Len = UintToAscii (Game->MoveCount, Buf);
    Text12 (Ctx, PX + 14, 254, "MOVES", COLOR_PANEL_LIT);
    Text12 (Ctx, PX + 94, 254, Buf, COLOR_ACCENT);
    (void)Len;
  }

  {
    CHAR8 Buf[16];

    RenderStoneBlack (Ctx, PX + 22, 290, 8);
    Text12 (Ctx, PX + 36, 282, "B:", COLOR_TEXT);
    UintToAscii (Game->BlackCount, Buf);
    Text12 (Ctx, PX + 36 + 2 * FONT12X16_ADVANCE, 282, Buf, COLOR_TEXT);

    RenderStoneWhite (Ctx, PX + 112, 290, 8);
    Text12 (Ctx, PX + 126, 282, "W:", COLOR_TEXT);
    UintToAscii (Game->WhiteCount, Buf);
    Text12 (Ctx, PX + 126 + 2 * FONT12X16_ADVANCE, 282, Buf, COLOR_TEXT);
  }
  RenderRect (Ctx, PX + 14, 306, PW - 28, 2, COLOR_CARD_HI);

  /* Move history: last eight moves from the game record. */
  RenderCjkString (Ctx, PX + 14, 316, CjkHistory, COLOR_ACCENT);
  {
    UINT32 Shown = 0;
    UINT32 Start;
    UINT32 y = 344;
    UINT32 Total = Game->MoveCount;

    if (Total > MAX_MOVES) {
      Total = MAX_MOVES;
    }
    Start = (Total > 8) ? (Total - 8) : 0;
    while (Start < Total) {
      const GameMove *Mv = &Game->MoveHist[Start];
      CHAR8  Line[16];
      UINT32 r = (UINT32)Mv->Row + 1;
      UINT32 c = (UINT32)Mv->Col + 1;

      Line[0] = (CHAR8)('0' + (r / 10) % 10);
      Line[1] = (CHAR8)('0' + r % 10);
      Line[2] = ',';
      Line[3] = (CHAR8)('0' + (c / 10) % 10);
      Line[4] = (CHAR8)('0' + c % 10);
      Line[5] = ' ';
      Line[6] = (Mv->Stone == CELL_BLACK) ? 'B' : 'W';
      Line[7] = 0;
      Text12 (Ctx, PX + 16, y, Line,
              (Mv->Stone == CELL_BLACK) ? COLOR_TEXT : COLOR_WHI_LO);
      Shown++;
      y += 20;
      Start++;
    }
    if (Shown == 0) {
      Text12 (Ctx, PX + 16, 344, "-", COLOR_PANEL_LIT);
    }
  }

  RenderRect (Ctx, PX + 14, 516, PW - 28, 2, COLOR_CARD_HI);
  RenderCjkString (Ctx, PX + 14, 526, CjkTurn, COLOR_ACCENT);
  if (Game->Status != STATUS_PLAYING) {
    RenderCjkString (Ctx, PX + 74, 526, CjkResult, COLOR_TEXT);
  } else if (AiThinking) {
    RenderCjkString (Ctx, PX + 74, 526, CjkAiThink, COLOR_TEXT);
  } else {
    RenderCjkString (Ctx, PX + 74, 526, CjkYou, COLOR_ACCENT);
  }
  RenderRect (Ctx, PX + 14, 560, PW - 28, 2, COLOR_CARD_HI);

  Text12 (Ctx, PX + 14, 574, "U =", COLOR_PANEL_LIT);
  RenderCjkString (Ctx, PX + 14 + 4 * FONT12X16_ADVANCE, 572, CjkUndo, COLOR_PANEL_LIT);
  Text12 (Ctx, PX + 14, 600, "N = NEW ROUND", COLOR_PANEL_LIT);
  Text12 (Ctx, PX + 14, 626, "ESC = MENU", COLOR_PANEL_LIT);

  /* Status bar */
  if (Game->Status == STATUS_BLACK_WIN) {
    CjkCenter (Ctx, Ctx->StatusY, CjkBlackWin, COLOR_ACCENT);
  } else if (Game->Status == STATUS_WHITE_WIN) {
    CjkCenter (Ctx, Ctx->StatusY, CjkWhiteWin, COLOR_ACCENT);
  } else if (Game->Status == STATUS_DRAW) {
    CjkCenter (Ctx, Ctx->StatusY, CjkDraw, COLOR_ACCENT);
  } else if (AiThinking) {
    UINT32 Phase = Ctx->Tick % 20;
    CjkCenter (Ctx, Ctx->StatusY, CjkAiThink,
               (Phase < 10) ? COLOR_ACCENT : COLOR_TEXT);
  } else {
    CjkCenter (Ctx, Ctx->StatusY, CjkYou, COLOR_TEXT);
  }
  Text12 (Ctx, 20, Ctx->StatusY - 2, "ESC = MENU    H = HELP    A = ABOUT",
          COLOR_PANEL_LIT);

  RenderWinHighlight (Ctx, Game);
}

/* ================================================================== */
/* Result overlay: takes over the whole sidebar                        */
/* ================================================================== */

void
RenderGameOver (
  RenderCtx *Ctx,
  const Game *Game,
  UINT32      MoveCount
  )
{
  UINT32 Px;
  UINT32 Py;
  UINT32 Pxx = Ctx->PanelX;
  UINT32 Pw = Ctx->PanelW - 20;
  UINT32 Pyy = 24;
  UINT32 Ph = Ctx->Height - 100;

  /* Light dim so the final position stays readable; halos go on top. */
  for (Py = 0; Py < Ctx->Height; Py++) {
    for (Px = 0; Px < Ctx->Width; Px++) {
      RenderPixelBlend (Ctx, Px, Py, COLOR_DIM, 60);
    }
  }
  RenderWinHighlight (Ctx, Game);

  /* The panel owns the sidebar, so no half-hidden info peeks out. */
  RenderRect (Ctx, Pxx, Pyy, Pw, Ph, COLOR_PANEL);
  RenderRectOutline (Ctx, Pxx, Pyy, Pw, Ph, COLOR_ACCENT);
  RenderRectOutline (Ctx, Pxx + 4, Pyy + 4, Pw - 8, Ph - 8, COLOR_PANEL_LIT);
  RenderRect (Ctx, Pxx, Pyy + 44, Pw, 2, COLOR_PANEL_LIT);

  CjkCenter (Ctx, 56, CjkResult, COLOR_ACCENT);
  {
    UINT32 W;
    UINT32 X;
    if (Game->Status == STATUS_BLACK_WIN) {
      W = WidthCjk (CjkBlackWin);
      X = Pxx + (Pw - W) / 2;
      RenderCjkString (Ctx, X, 120, CjkBlackWin, COLOR_ACCENT);
    } else if (Game->Status == STATUS_WHITE_WIN) {
      W = WidthCjk (CjkWhiteWin);
      X = Pxx + (Pw - W) / 2;
      RenderCjkString (Ctx, X, 120, CjkWhiteWin, COLOR_ACCENT);
    } else {
      W = WidthCjk (CjkDraw);
      X = Pxx + (Pw - W) / 2;
      RenderCjkString (Ctx, X, 120, CjkDraw, COLOR_ACCENT);
    }
  }

  {
    CHAR8  Buf[16];
    UINT32 X = Pxx + 22;

    Text12 (Ctx, X, 200, "MOVES", COLOR_PANEL);
    UintToAscii (MoveCount, Buf);
    Text12 (Ctx, X + 78, 200, Buf, COLOR_TEXT);

    RenderStoneBlack (Ctx, X + 10, 250, 9);
    UintToAscii (Game->BlackCount, Buf);
    Text12 (Ctx, X + 26, 242, "B:", COLOR_TEXT);
    Text12 (Ctx, X + 26 + 2 * FONT12X16_ADVANCE, 242, Buf, COLOR_TEXT);

    RenderStoneWhite (Ctx, X + 130, 250, 9);
    UintToAscii (Game->WhiteCount, Buf);
    Text12 (Ctx, X + 146, 242, "W:", COLOR_TEXT);
    Text12 (Ctx, X + 146 + 2 * FONT12X16_ADVANCE, 242, Buf, COLOR_TEXT);
  }

  RenderRect (Ctx, Pxx + 20, 300, Pw - 40, 2, COLOR_PANEL_LIT);
  Text12 (Ctx, Pxx + 22, 316, "GOLD RING = FIVE", COLOR_PANEL_LIT);
  Text12 (Ctx, Pxx + 22, 344, "DIM = GAME OVER", COLOR_PANEL_LIT);

  RenderRect (Ctx, Pxx + 20, 390, Pw - 40, 2, COLOR_PANEL_LIT);
  {
    UINT32 W = WidthCjk (CjkAgain);
    RenderCjkString (Ctx, Pxx + (Pw - W) / 2, 408, CjkAgain, COLOR_TEXT);
  }
  {
    UINT32 W = WidthCjk (CjkBackMenu);
    RenderCjkString (Ctx, Pxx + (Pw - W) / 2, 444, CjkBackMenu, COLOR_PANEL_LIT);
  }
  {
    UINT32 Tw = Width12 ("ENTER = RESTART");
    Text12 (Ctx, Pxx + (Pw - Tw) / 2, 486, "ENTER = RESTART", COLOR_PANEL_LIT);
    Tw = Width12 ("ESC = MENU");
    Text12 (Ctx, Pxx + (Pw - Tw) / 2, 512, "ESC = MENU", COLOR_PANEL_LIT);
  }
}

/* Restart confirmation over the live board. */
void
RenderConfirmRestart (
  RenderCtx *Ctx
  )
{
  UINT32 W = 460;
  UINT32 H = 200;
  UINT32 X = (Ctx->Width - W) / 2;
  UINT32 Y = (Ctx->Height - H) / 2;
  UINT32 T;
  UINT32 Tw;
  UINT32 Px;
  UINT32 Py;

  for (Py = 0; Py < Ctx->Height; Py++) {
    for (Px = 0; Px < Ctx->Width; Px++) {
      RenderPixelBlend (Ctx, Px, Py, COLOR_DIM, 110);
    }
  }
  RenderRect (Ctx, X, Y, W, H, COLOR_PANEL);
  RenderRectOutline (Ctx, X, Y, W, H, COLOR_ACCENT);
  RenderRectOutline (Ctx, X + 4, Y + 4, W - 8, H - 8, COLOR_PANEL_LIT);

  T = WidthCjk (CjkConfirmRestart);
  RenderCjkString (Ctx, X + (W - T) / 2, Y + 36, CjkConfirmRestart, COLOR_ACCENT);

  Tw = Width12 ("ENTER = YES     ESC = NO");
  Text12 (Ctx, X + (W - Tw) / 2, Y + 100, "ENTER = YES     ESC = NO", COLOR_TEXT);

  Tw = Width12 ("THE CURRENT GAME WILL BE LOST");
  Text12 (Ctx, X + (W - Tw) / 2, Y + 144, "THE CURRENT GAME WILL BE LOST",
          COLOR_PANEL_LIT);
}

/* ================================================================== */
/* Help: two columns, keys on the left, difficulty + score on the right */
/* ================================================================== */

void
RenderHelp (
  RenderCtx *Ctx
  )
{
  UINT32 y;

  RenderClear (Ctx, COLOR_PANEL);
  RenderRectOutline (Ctx, 12, 12, Ctx->Width - 24, Ctx->Height - 24, COLOR_PANEL_LIT);
  CjkCenter (Ctx, 48, CjkHelp, COLOR_ACCENT);
  RenderRect (Ctx, 0, 92, Ctx->Width, 2, COLOR_PANEL_LIT);

  /* Left column: mouse and keyboard. */
  RenderCjkString (Ctx, 120, 120, CjkMouse, COLOR_ACCENT);
  Text12 (Ctx, 120, 152, "MOVE POINTER  = HOVER CELL", COLOR_TEXT);
  Text12 (Ctx, 120, 176, "LEFT BUTTON   = PLACE STONE", COLOR_TEXT);

  RenderCjkString (Ctx, 120, 224, CjkKeys, COLOR_ACCENT);
  y = 256;
  Text12 (Ctx, 120, y, "ARROWS        = MOVE CURSOR", COLOR_TEXT);
  Text12 (Ctx, 120, y + 24, "ENTER / SPACE = PLACE STONE", COLOR_TEXT);
  Text12 (Ctx, 120, y + 48, "1 - 4         = PICK LEVEL", COLOR_TEXT);
  Text12 (Ctx, 120, y + 72, "U             = UNDO BOTH SIDES", COLOR_TEXT);
  Text12 (Ctx, 120, y + 96, "N             = NEW ROUND", COLOR_TEXT);
  Text12 (Ctx, 120, y + 120, "ESC           = BACK TO MENU", COLOR_TEXT);

  /* Right column: the four levels and the scoring rules. */
  RenderCjkString (Ctx, 700, 120, CjkLevel, COLOR_ACCENT);
  for (y = 0; y < 4; y++) {
    UINT32 cy = 156 + y * 44;
    RenderIcon (Ctx, 700, cy, 32, (AiLevel)y);
    RenderCjkString (Ctx, 742, cy + 8, CjkLevelWords[y], COLOR_TEXT);
    if (y == 0) {
      Text12 (Ctx, 810, cy + 8, "RANDOM MOVES", COLOR_TEXT);
    } else if (y == 1) {
      Text12 (Ctx, 810, cy + 8, "ATTACKS ONLY", COLOR_TEXT);
    } else if (y == 2) {
      Text12 (Ctx, 810, cy + 8, "ATTACK + DEFEND", COLOR_TEXT);
    } else {
      Text12 (Ctx, 810, cy + 8, "SEARCHES AHEAD", COLOR_TEXT);
    }
  }

  RenderCjkString (Ctx, 700, 360, CjkScore, COLOR_ACCENT);
  Text12 (Ctx, 700, 392, "FIVE IN A ROW WINS.", COLOR_TEXT);
  Text12 (Ctx, 700, 416, "WINS ARE TALLIED PER SIDE", COLOR_TEXT);
  Text12 (Ctx, 700, 440, "ACROSS ROUNDS IN A SESSION.", COLOR_TEXT);

  RenderRect (Ctx, 0, 664, Ctx->Width, 2, COLOR_PANEL_LIT);
  Text12Center (Ctx, 684, "H / ESC = BACK", COLOR_PANEL_LIT);
}

/* ================================================================== */
/* About: build identity + a small board motif                         */
/* ================================================================== */

void
RenderAbout (
  RenderCtx    *Ctx,
  CONST CHAR8  *VersionAscii,
  UINT32        BuildNumber,
  CONST CHAR16 *BuildStamp
  )
{
  UINT32 i;
  CHAR8  Buf[8];

  RenderClear (Ctx, COLOR_PANEL);
  RenderRectOutline (Ctx, 12, 12, Ctx->Width - 24, Ctx->Height - 24, COLOR_PANEL_LIT);

  CjkCenter (Ctx, 60, CjkAbout, COLOR_ACCENT);
  RenderRect (Ctx, 0, 104, Ctx->Width, 2, COLOR_PANEL_LIT);

  CjkCenter (Ctx, 150, CjkTitle, COLOR_ACCENT);
  Text12Center (Ctx, 196, "UEFI SHELL GOMOKU APP", COLOR_TEXT);

  if (VersionAscii != NULL) {
    Text12Center (Ctx, 250, VersionAscii, COLOR_ACCENT);
  }

  UintToAscii (BuildNumber, Buf);
  {
    CHAR8  Line[48];
    UINT32 n = 0;
    CONST CHAR8 *Label = "BUILD ";
    while (Label[n] != 0) {
      Line[n] = Label[n];
      n++;
    }
    {
      UINT32 k = 0;
      while (Buf[k] != 0) {
        Line[n++] = Buf[k++];
      }
    }
    Line[n] = 0;
    Text12Center (Ctx, 278, Line, COLOR_TEXT);
  }
  if (BuildStamp != NULL) {
    UINT32 W = 0;
    while (BuildStamp[W] != 0) {
      W++;
    }
    Text12Wide (Ctx, (Ctx->Width - W * FONT12X16_ADVANCE) / 2, 306,
                BuildStamp, COLOR_PANEL_LIT);
  }

  RenderRect (Ctx, 0, 356, Ctx->Width, 2, COLOR_PANEL_LIT);
  Text12Center (Ctx, 380, "LICENSE : MIT", COLOR_TEXT);
  Text12Center (Ctx, 406, "SOURCE  : GITHUB.COM/MIKEWUPING", COLOR_TEXT);
  Text12Center (Ctx, 432, "AUTHOR  : MIKE WU", COLOR_TEXT);
  Text12Center (Ctx, 458, "PLATFORM: X64 UEFI / GOP", COLOR_PANEL);

  /* Small board motif, bottom right. */
  {
    UINT32 BX = Ctx->Width - 300;
    UINT32 BY = 520;
    UINT32 Cell = 26;
    for (i = 0; i < 6; i++) {
      RenderLine (Ctx, BX, BY + i * Cell, BX + 5 * Cell, BY + i * Cell, COLOR_PANEL_LIT);
      RenderLine (Ctx, BX + i * Cell, BY, BX + i * Cell, BY + 5 * Cell, COLOR_PANEL_LIT);
    }
    RenderStoneBlack (Ctx, BX + 2 * Cell, BY + 2 * Cell, 11);
    RenderStoneWhite (Ctx, BX + 3 * Cell, BY + 3 * Cell, 11);
    RenderStoneBlack (Ctx, BX + 3 * Cell, BY + 2 * Cell, 11);
  }

  Text12Center (Ctx, 700, "H = BACK", COLOR_PANEL_LIT);
}
