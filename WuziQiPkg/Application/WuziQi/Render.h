/** @file
  GOP rendering: double-buffered framebuffer, board, stones, cursor,
  menus, difficulty icons (baby -> expert), status bar.
**/

#ifndef RENDER_H
#define RENDER_H

#include <Uefi.h>
#include <Protocol/GraphicsOutput.h>   /* EFI_GRAPHICS_OUTPUT_PROTOCOL at RenderCtx.Gop */
#include "Game.h"
#include "Ai.h"

#define MAX_WIDTH    1920
#define MAX_HEIGHT   1080

/* Colors are 0xRRGGBB; the app converts via the GOP pixel format at blit time. */
#define COLOR_BLACK     0x000000
#define COLOR_WHITE     0xFFFFFF
/* Warm lacquered wood board (procedural grain). */
#define COLOR_WOOD      0xC89858   /* base heartwood */
#define COLOR_WOOD_HI   0xE2BC80   /* light grain band */
#define COLOR_WOOD_LO   0x9A6A34   /* dark grain band */
#define COLOR_WOOD_EDGE 0x5C3E1E   /* frame deep wood */
#define COLOR_WOOD_GLOW 0xF2DCB0   /* lacquer sheen highlight */
#define COLOR_GRID      0x6B4A26   /* grid line on wood */
#define COLOR_HILIGHT   0xFF3030
#define COLOR_TEXT      0xF0F0F0
#define COLOR_PANEL     0x1E2A38
#define COLOR_PANEL_LIT 0x3A5A7A
#define COLOR_ACCENT    0xFFC857
/* Stone shading (glass material). */
#define COLOR_STONE_HI  0x6E6E6E   /* black-stone highlight (upper-left) */
#define COLOR_STONE_LO  0x000000   /* black-stone shadow (lower-right) */
#define COLOR_WHI_HI    0xFFFFFF   /* white-stone highlight */
#define COLOR_WHI_LO    0xD2D2D2   /* white-stone shadow */
#define COLOR_STONE_RIM 0x46586A   /* black-stone cool rim light */
#define COLOR_WHI_RIM   0xB08A50   /* white-stone warm rim light */
/* Board frame / star point. */
#define COLOR_FRAME     0x4A2E14
#define COLOR_STAR      0x5A3A18
/* UI accents. */
#define COLOR_SHADOW    0x4A3218   /* drop shadow under stones (warm) */
#define COLOR_GHOST     0x8A7A5A   /* hover preview stone */
#define COLOR_DIM       0x101820   /* dimmed backdrop for result panel */
#define COLOR_LINE_HI   0xFFD700   /* winning five-in-a-row highlight */
/* Modern theme: deep-space backdrop + brushed metal accents. */
#define COLOR_SLAB      0x24333E   /* board surface base */
#define COLOR_SLAB_DK   0x1A262E   /* board surface shadow band */
#define COLOR_SLAB_LT   0x2E3F4B   /* board surface light band */
#define COLOR_METAL     0x6E8494   /* brushed-metal frame */
#define COLOR_METAL_HI  0xB9CCD8   /* metal top/left highlight */
#define COLOR_METAL_LO  0x121B22   /* metal bottom/right shadow */
#define COLOR_GRID_LITE 0x54707C   /* grid line on slate */
#define COLOR_STAR_LITE 0xC8A24C   /* glowing star point */
#define COLOR_COORD     0x9FB4BF   /* coordinate label on metal */
#define COLOR_COORD_WARM 0xF0DFC0  /* coordinate label engraved on wood frame */
#define COLOR_INK       0x0A1218   /* deep ink for outlines */
#define COLOR_TEAL      0x4FD1C5   /* secondary accent (modern cyan) */
#define COLOR_CARD      0x273A4A   /* glass card fill */
#define COLOR_CARD_HI   0x334C60   /* glass card fill, selected */

typedef enum {
  SCREEN_TITLE = 0,     /* title + mode select */
  SCREEN_GAME,          /* board + status */
  SCREEN_HELP,          /* help overlay */
  SCREEN_ABOUT          /* about overlay (version/build) */
} ScreenId;

typedef struct {
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
  UINT32                        Width;
  UINT32                        Height;
  UINT32                        PixelsPerScanLine;
  EFI_GRAPHICS_PIXEL_FORMAT     PixelFormat;    /* dispatch key for ToPixel */
  UINT32                        PixelBitMask;   /* combined RGB mask */
  UINT32                        PixelBlueMask;
  UINT32                        PixelGreenMask;
  UINT32                        PixelRedMask;
  UINT32                        PixelBlueMaskShift;
  UINT32                        PixelGreenMaskShift;
  UINT32                        PixelRedMaskShift;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *BackBuffer;
  ScreenId                      Screen;
  /* Layout (computed at init): */
  UINT32                        BoardX;        /* top-left intersection of the grid */
  UINT32                        BoardY;
  UINT32                        Cell;          /* cell size in px */
  UINT32                        StoneRadius;
  UINT32                        StatusY;       /* status bar baseline */
  UINT32                        PanelX;        /* right panel x */
  UINT32                        PanelW;
  /* Software mouse cursor position (screen px); OVMF has no hw cursor. */
  UINT32                        MouseX;
  UINT32                        MouseY;
  bool                          MouseValid;
  /* Animation tick, advanced by Main.c each frame. */
  UINT32                        Tick;
  /* Frames since the last stone landed (0..2 = pulse), 0xFFFFFFFF = idle. */
  UINT32                        PlaceAge;
} RenderCtx;

/* Initializes GOP + back buffer. Returns false on failure. */
bool
RenderInit (
  RenderCtx *Ctx
  );

/* Presents the back buffer to the screen (single Blt). */
void
RenderPresent (
  RenderCtx *Ctx
  );

void
RenderClear (
  RenderCtx *Ctx,
  UINT32     Color
  );

/* Pixel helpers (clipped). */
void
RenderPixel (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     Color
  );

void
RenderRect (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     W,
  UINT32     H,
  UINT32     Color
  );

void
RenderRectOutline (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     W,
  UINT32     H,
  UINT32     Color
  );

void
RenderCircle (
  RenderCtx *Ctx,
  UINT32     CX,
  UINT32     CY,
  UINT32     Radius,
  UINT32     Color
  );

/* 3D stone: radial-gradient highlight + shadow + rim. Black/White variants. */
void
RenderStoneBlack (
  RenderCtx *Ctx,
  UINT32     CX,
  UINT32     CY,
  UINT32     Radius
  );

void
RenderStoneWhite (
  RenderCtx *Ctx,
  UINT32     CX,
  UINT32     CY,
  UINT32     Radius
  );

/* Gold halo on the five (or more) stones GameFindWinLine anchored. Safe to
   call on a game without a winner: it draws nothing then. */
void
RenderWinHighlight (
  RenderCtx *Ctx,
  const Game *Game
  );

/* Wooden board background with grain texture. */
void
RenderWoodBoard (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     W,
  UINT32     H
  );

void
RenderLine (
  RenderCtx *Ctx,
  UINT32     X0,
  UINT32     Y0,
  UINT32     X1,
  UINT32     Y1,
  UINT32     Color
  );

/* Text: ASCII via 8x8, CJK via 16x16 table. */
void
RenderText (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  CONST CHAR8 *String,     /* ASCII */
  UINT32     Color
  );

void
RenderCjk (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT16     Code,
  UINT32     Color
  );

void
RenderCjkString (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  CONST UINT16 *Codes,     /* NUL-terminated codepoint array */
  UINT32     Color
  );

/* Screen composition. */
void
RenderTitle (
  RenderCtx *Ctx,
  UINT32     SelectedIndex,   /* 0 = PVE, 1 = PVP */
  AiLevel    Level            /* difficulty applied on start */
  );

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
  );

/* Restart confirmation: small centred panel over the live board. */
void
RenderConfirmRestart (
  RenderCtx *Ctx
  );

/* Result overlay shown on top of the final board: dimmed backdrop + panel
   with the outcome, the winning five highlighted in gold, and the
   restart / menu hints. */
void
RenderGameOver (
  RenderCtx *Ctx,
  const Game *Game,
  UINT32      MoveCount
  );

void
RenderHelp (
  RenderCtx *Ctx
  );

void
RenderAbout (
  RenderCtx *Ctx,
  CONST CHAR8  *VersionAscii,
  UINT32        BuildNumber,
  CONST CHAR16 *BuildStamp
  );

/* Difficulty icon drawing (used by title screen and panel). */
void
RenderIcon (
  RenderCtx *Ctx,
  UINT32     X,
  UINT32     Y,
  UINT32     Size,
  AiLevel    Level
  );

/* Software mouse cursor (arrow) at Ctx->MouseX/MouseY. OVMF provides no
   hardware cursor, so the app must draw it every frame. */
void
RenderMouseCursor (
  RenderCtx *Ctx
  );

/* Board geometry helpers (single source of truth for Main.c hit testing):
   pixel center of the intersection at (Row,Col). */
UINT32
RenderCellCenterX (
  const RenderCtx *Ctx,
  UINT32           Col
  );

UINT32
RenderCellCenterY (
  const RenderCtx *Ctx,
  UINT32           Row
  );

/* Maps a pixel to the nearest intersection; returns false when the point
   is farther than half a cell from any intersection (outside the board). */
bool
RenderPixelToCell (
  const RenderCtx *Ctx,
  UINT32           X,
  UINT32           Y,
  UINT32          *Row,
  UINT32          *Col
  );

#endif