/** @file
  WuziQi (Gomoku) UEFI Shell application entry point.

  State machine: TITLE -> GAME -> (HELP | ABOUT overlay).
  PVE: human black vs AI white. PVP: two humans alternate.

  Serial banner: APP_VERSION=<string> on every boot (for QEMU -serial capture).
**/

#include <Uefi.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/BaseLib.h>
#include <Protocol/GraphicsOutput.h>

#include "Game.h"
#include "Ai.h"
#include "Render.h"
#include "Input.h"
#include "Version.h"

/* ------------------------------------------------------------------ */
/* App state                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
  RenderCtx   Rnd;
  Game        Game;
  AiLevel     Level;
  UINT32      TitleSel;       /* 0=PVE 1=PVP */
  UINT32      CursorRow;
  UINT32      CursorCol;
  bool        CursorVisible;
  bool        AiTurn;         /* true when AI is to move */
  bool        GameOver;
  UINT32      RoundCount;
  /* Session score (PVE only): rounds won and lost against the AI. */
  UINT32      Wins;
  UINT32      Losses;
  UINT32      Draws;
  /* Restart needs an explicit confirmation now. */
  bool        ConfirmRestart;
  /* Frames since the last stone landed; 0..2 animate the placement. */
  UINT32      PlaceAge;
  ScreenId    PrevScreen;     /* for overlay restore */
  /* Software cursor position (screen px), refreshed every frame. */
  UINT32      MouseX;
  UINT32      MouseY;
  bool        MouseValid;
  /* Animation tick, advanced every main-loop frame. */
  UINT32      Tick;
} AppState;

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static void
DrawScreen (
  AppState *App
  )
{
  switch (App->Rnd.Screen) {
    case SCREEN_TITLE:
      RenderTitle (&App->Rnd, App->TitleSel, App->Level);
      break;
    case SCREEN_GAME:
      RenderGame (&App->Rnd, &App->Game, App->Level,
                  App->CursorRow, App->CursorCol,
                  App->CursorVisible, App->AiTurn,
                  App->RoundCount, App->Wins, App->Losses);
      if (App->Game.Status != STATUS_PLAYING) {
        /* Result overlay on top of the final board. */
        RenderGameOver (&App->Rnd, &App->Game, App->Game.MoveCount);
      }
      if (App->ConfirmRestart) {
        RenderConfirmRestart (&App->Rnd);
      }
      break;
    case SCREEN_HELP:
      RenderHelp (&App->Rnd);
      break;
    case SCREEN_ABOUT:
      RenderAbout (&App->Rnd, APP_VERSION_ASCII, APP_BUILD_NUMBER,
                   APP_BUILD_TIMESTAMP);
      break;
  }
  /* Software mouse cursor on top of every screen. */
  App->Rnd.MouseX      = App->MouseX;
  App->Rnd.MouseY      = App->MouseY;
  App->Rnd.MouseValid  = App->MouseValid;
  App->Rnd.Tick        = App->Tick;
  App->Rnd.PlaceAge    = App->PlaceAge;
  RenderMouseCursor (&App->Rnd);
  RenderPresent (&App->Rnd);
}

static void
StartGame (
  AppState *App,
  GameMode Mode
  )
{
  GameNewRound (&App->Game, Mode);
  /* Difficulty comes from the title screen now; do not reset it here. */
  App->CursorRow    = BOARD_SIZE / 2;
  App->CursorCol    = BOARD_SIZE / 2;
  App->CursorVisible = true;
  App->AiTurn       = false;
  App->GameOver     = false;
  App->ConfirmRestart = false;
  App->PlaceAge     = 10;
  App->RoundCount++;
  App->Rnd.Screen   = SCREEN_GAME;
}

/* Records the finished round once, so the sidebar tally stays honest. */
static void
TallyResult (
  AppState   *App,
  GameStatus  Result
  )
{
  if (Result == STATUS_BLACK_WIN) {
    App->Wins++;          /* human plays black in PVE */
  } else if (Result == STATUS_WHITE_WIN) {
    App->Losses++;
  } else if (Result == STATUS_DRAW) {
    App->Draws++;
  }
}

/* Undo support: in PVE both the AI reply and the human stone go back so it
   is the human's turn again; in PVP a single stone is enough. */
static void
UndoMoves (
  AppState *App
  )
{
  if (App->Game.Status != STATUS_PLAYING) {
    /* The result overlay is up: undo the stone that ended the game. */
    App->GameOver = false;
  }
  if (App->Game.Mode == PLAY_PVE) {
    if (App->Game.MoveCount > 0 &&
        App->Game.MoveHist[App->Game.MoveCount - 1].Stone == CELL_WHITE) {
      GameUndoLast (&App->Game);
    }
    if (App->Game.MoveCount > 0 &&
        App->Game.MoveHist[App->Game.MoveCount - 1].Stone == CELL_BLACK) {
      GameUndoLast (&App->Game);
    }
  } else {
    GameUndoLast (&App->Game);
  }
  App->AiTurn  = false;
  App->GameOver = false;
  App->PlaceAge = 10;
  App->CursorVisible = true;
}

static void
PlaceHumanStone (
  AppState *App,
  UINT32   Row,
  UINT32   Col
  )
{
  CellValue Stone;
  GameStatus Result;

  if (App->Game.Status != STATUS_PLAYING) {
    return;
  }
  if (App->AiTurn) {
    return;  /* not your turn */
  }
  /* Determine whose stone. */
  if (App->Game.Mode == PLAY_PVE) {
    Stone = CELL_BLACK;  /* human is always black in PVE */
  } else {
    /* PVP: alternate based on MoveCount parity. */
    Stone = (App->Game.MoveCount % 2 == 0) ? CELL_BLACK : CELL_WHITE;
  }
  if (!GamePlaceStone (&App->Game, Row, Col, Stone)) {
    return;
  }
  App->PlaceAge = 0;
  Result = GameCheckWin (&App->Game, Row, Col);
  if (Result != STATUS_PLAYING) {
    App->Game.Status = Result;
    App->GameOver = true;
    if (Result == STATUS_BLACK_WIN || Result == STATUS_WHITE_WIN) {
      GameFindWinLine (&App->Game, Row, Col);
    }
    if (App->Game.Mode == PLAY_PVE) {
      TallyResult (App, Result);
    }
    return;
  }
  /* In PVE, AI responds immediately. */
  if (App->Game.Mode == PLAY_PVE) {
    UINT32 AiRow = 0;
    UINT32 AiCol = 0;
    App->AiTurn = true;
    DrawScreen (App);  /* show "thinking" state */
    if (AiChooseMove (&App->Game, App->Level, &AiRow, &AiCol)) {
      GamePlaceStone (&App->Game, AiRow, AiCol, CELL_WHITE);
      App->PlaceAge = 0;
      Result = GameCheckWin (&App->Game, AiRow, AiCol);
      if (Result != STATUS_PLAYING) {
        App->Game.Status = Result;
        App->GameOver = true;
        if (Result == STATUS_WHITE_WIN) {
          GameFindWinLine (&App->Game, AiRow, AiCol);
        }
        TallyResult (App, Result);
      }
    }
    App->AiTurn = false;
  }
}

static void
MoveCursor (
  AppState *App,
  INT32    DRow,
  INT32    DCol
  )
{
  INT32 R = (INT32)App->CursorRow + DRow;
  INT32 C = (INT32)App->CursorCol + DCol;
  if (R < 0) R = 0;
  if (C < 0) C = 0;
  if (R >= (INT32)BOARD_SIZE) R = (INT32)BOARD_SIZE - 1;
  if (C >= (INT32)BOARD_SIZE) C = (INT32)BOARD_SIZE - 1;
  App->CursorRow = (UINT32)R;
  App->CursorCol = (UINT32)C;
  App->CursorVisible = true;
}

static void
HandleKey (
  AppState *App,
  KeyId    Key
  )
{
  switch (App->Rnd.Screen) {
    case SCREEN_TITLE:
      switch (Key) {
        case KEY_UP:
        case KEY_DOWN:
          App->TitleSel = (App->TitleSel + 1) % 2;
          break;
        case KEY_LEFT:
          App->Level = (AiLevel)((App->Level + LEVEL_COUNT - 1) % LEVEL_COUNT);
          break;
        case KEY_RIGHT:
          App->Level = (AiLevel)((App->Level + 1) % LEVEL_COUNT);
          break;
        case KEY_ENTER:
          StartGame (App, App->TitleSel == 0 ? PLAY_PVE : PLAY_PVP);
          break;
        case KEY_LEVEL_1:
          App->Level = LEVEL_BABY;
          break;
        case KEY_LEVEL_2:
          App->Level = LEVEL_NOVICE;
          break;
        case KEY_LEVEL_3:
          App->Level = LEVEL_INTERMEDIATE;
          break;
        case KEY_LEVEL_4:
          App->Level = LEVEL_EXPERT;
          break;
        case KEY_H:
          App->PrevScreen = SCREEN_TITLE;
          App->Rnd.Screen = SCREEN_HELP;
          break;
        case KEY_A:
          App->PrevScreen = SCREEN_TITLE;
          App->Rnd.Screen = SCREEN_ABOUT;
          break;
        case KEY_QUIT:
          gBS->Exit (gImageHandle, RETURN_SUCCESS, 0, NULL);
          break;
        default:
          break;
      }
      break;

    case SCREEN_GAME:
      /* Restart confirmation takes the whole keyboard while it is up. */
      if (App->ConfirmRestart) {
        if (Key == KEY_ENTER) {
          StartGame (App, App->Game.Mode);
        } else if (Key == KEY_ESC || Key == KEY_N) {
          App->ConfirmRestart = false;
        }
        break;
      }
      switch (Key) {
        case KEY_UP:
          MoveCursor (App, -1, 0);
          break;
        case KEY_DOWN:
          MoveCursor (App, 1, 0);
          break;
        case KEY_LEFT:
          MoveCursor (App, 0, -1);
          break;
        case KEY_RIGHT:
          MoveCursor (App, 0, 1);
          break;
        case KEY_ENTER:
          PlaceHumanStone (App, App->CursorRow, App->CursorCol);
          break;
        case KEY_ESC:
          App->Rnd.Screen = SCREEN_TITLE;
          break;
        case KEY_H:
          App->PrevScreen = SCREEN_GAME;
          App->Rnd.Screen = SCREEN_HELP;
          break;
        case KEY_A:
          App->PrevScreen = SCREEN_GAME;
          App->Rnd.Screen = SCREEN_ABOUT;
          break;
        case KEY_U:
          UndoMoves (App);
          break;
        case KEY_N:
          /* Never wipe a live position on a single keystroke. */
          if (App->Game.MoveCount > 0) {
            App->ConfirmRestart = true;
          } else {
            StartGame (App, App->Game.Mode);
          }
          break;
        case KEY_LEVEL_1:
          App->Level = LEVEL_BABY;
          break;
        case KEY_LEVEL_2:
          App->Level = LEVEL_NOVICE;
          break;
        case KEY_LEVEL_3:
          App->Level = LEVEL_INTERMEDIATE;
          break;
        case KEY_LEVEL_4:
          App->Level = LEVEL_EXPERT;
          break;
        default:
          break;
      }
      break;

    case SCREEN_HELP:
    case SCREEN_ABOUT:
      if (Key == KEY_H || Key == KEY_A || Key == KEY_ESC) {
        App->Rnd.Screen = App->PrevScreen;
      }
      break;
  }
}

static void
HandleMouse (
  AppState *App,
  MouseState *Mouse
  )
{
  if (!Mouse->Moved && !Mouse->Clicked) {
    return;
  }
  switch (App->Rnd.Screen) {
    case SCREEN_TITLE: {
      /* Mode cards: 320 wide, y 292..350 and 366..424. Difficulty chips:
         96 wide with a 10 gutter, four of them, y 470..524. */
      UINT32 W = App->Rnd.Width;
      UINT32 BoxW = 320;
      UINT32 BoxX = (W - BoxW) / 2;
      UINT32 ChipW = 96;
      UINT32 Gap = 10;
      UINT32 Total = 4 * ChipW + 3 * Gap;
      UINT32 CX = (W - Total) / 2;
      UINT32 i;

      for (i = 0; i < 4; i++) {
        UINT32 x = CX + i * (ChipW + Gap);
        if (Mouse->Y >= 470 && Mouse->Y <= 524 &&
            Mouse->X >= x && Mouse->X <= x + ChipW) {
          App->Level = (AiLevel)i;
          return;   /* picking a level must not start the game */
        }
      }
      if (Mouse->Y >= 292 && Mouse->Y <= 350 &&
          Mouse->X >= BoxX && Mouse->X <= BoxX + BoxW) {
        App->TitleSel = 0;
      } else if (Mouse->Y >= 366 && Mouse->Y <= 424 &&
                 Mouse->X >= BoxX && Mouse->X <= BoxX + BoxW) {
        App->TitleSel = 1;
      }
      if (Mouse->Clicked) {
        StartGame (App, App->TitleSel == 0 ? PLAY_PVE : PLAY_PVP);
      }
      break;
    }
    case SCREEN_GAME: {
      /* Restart confirmation swallows clicks (any click cancels it). */
      if (App->ConfirmRestart) {
        if (Mouse->Clicked) {
          App->ConfirmRestart = false;
        }
        break;
      }
      /* Game-over overlay: the panel owns the sidebar; its top half
         restarts, the lower hint area returns to the menu. */
      if (App->Game.Status != STATUS_PLAYING) {
        if (Mouse->Clicked) {
          if (Mouse->X >= App->Rnd.PanelX &&
              Mouse->Y > 430) {
            App->Rnd.Screen = SCREEN_TITLE;
          } else {
            StartGame (App, App->Game.Mode);
          }
        }
        break;
      }
      /* Difficulty block in the right panel is clickable (PVE only). */
      if (App->Game.Mode == PLAY_PVE && Mouse->Clicked &&
          Mouse->X >= App->Rnd.PanelX + 8 &&
          Mouse->X <= App->Rnd.PanelX + 96 &&
          Mouse->Y >= 66 && Mouse->Y <= 150) {
        App->Level = (AiLevel)((App->Level + 1) % LEVEL_COUNT);
        return;
      }
      /* Map mouse position to the nearest board intersection. */
      {
        UINT32 Row;
        UINT32 Col;
        if (RenderPixelToCell (&App->Rnd, Mouse->X, Mouse->Y, &Row, &Col)) {
          App->CursorRow = Row;
          App->CursorCol = Col;
          App->CursorVisible = true;
          if (Mouse->Clicked) {
            PlaceHumanStone (App, Row, Col);
          }
        }
      }
      break;
    }
    case SCREEN_HELP:
    case SCREEN_ABOUT:
      if (Mouse->Clicked) {
        App->Rnd.Screen = App->PrevScreen;
      }
      break;
  }
}

/* ------------------------------------------------------------------ */
/* Entry point                                                         */
/* ------------------------------------------------------------------ */

EFI_STATUS
EFIAPI
UefiMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  AppState    App;
  KeyId       Key;
  MouseState  Mouse;
  bool        AnyInput;

  /* Serial version banner (parsed by Test-AppVersion.ps1). */
  DEBUG ((DEBUG_INFO, "APP_VERSION=%a\n", APP_VERSION_ASCII));
  DEBUG ((DEBUG_INFO, "WuziQi Gomoku UEFI Shell App\n"));
  DEBUG ((DEBUG_INFO, "Build: %a\n", APP_VERSION_ASCII));

  /* Initialize subsystems. */
  if (!RenderInit (&App.Rnd)) {
    DEBUG ((DEBUG_ERROR, "[WuziQi] ERROR: RenderInit failed (no GOP or OOM)\n"));
    return EFI_DEVICE_ERROR;
  }
  if (!InputInit ()) {
    DEBUG ((DEBUG_ERROR, "[WuziQi] ERROR: InputInit failed (no ConIn)\n"));
    return EFI_DEVICE_ERROR;
  }

  /* Clear app state. */
  App.TitleSel    = 0;
  App.CursorRow   = BOARD_SIZE / 2;
  App.CursorCol   = BOARD_SIZE / 2;
  App.CursorVisible = true;
  App.AiTurn      = false;
  App.GameOver    = false;
  App.RoundCount  = 0;
  App.Wins        = 0;
  App.Losses      = 0;
  App.Draws       = 0;
  App.ConfirmRestart = false;
  App.PlaceAge    = 10;
  App.PrevScreen  = SCREEN_TITLE;
  App.Level       = LEVEL_EXPERT;
  App.MouseX      = 0;
  App.MouseY      = 0;
  App.MouseValid  = false;
  App.Tick        = 0;
  GameInit (&App.Game);
  App.Rnd.Screen  = SCREEN_TITLE;

  /* Main loop. */
  DrawScreen (&App);
  for (;;) {
    /* Stall briefly to avoid busy-waiting (GOP Blt is already slow). */
    gBS->Stall (10000);  /* 10ms */
    App.Tick++;
    if (App.PlaceAge < 10) {
      App.PlaceAge++;
    }

    AnyInput = InputPoll (&Key, &Mouse);
    /* Refresh the software-cursor position every frame (even when the
       mouse did not move, so the cursor survives screen switches). */
    InputGetMousePos (&App.MouseX, &App.MouseY, &App.MouseValid);
    if (AnyInput) {
      if (Key != KEY_NONE) {
        HandleKey (&App, Key);
      }
      HandleMouse (&App, &Mouse);
      DrawScreen (&App);
    } else if (App.Rnd.Screen == SCREEN_TITLE && (App.Tick % 3) == 0) {
      /* Idle title screen: redraw every 30ms so the particle field and the
         breathing halo animate even without user input. */
      DrawScreen (&App);
    } else if (App.Rnd.Screen == SCREEN_GAME &&
               App.Game.Status != STATUS_PLAYING) {
      /* Result overlay stays up until the player clicks (restart/menu). */
      App.Rnd.Tick = App.Tick;
      App.Rnd.PlaceAge = App.PlaceAge;
      App.Rnd.MouseX     = App.MouseX;
      App.Rnd.MouseY     = App.MouseY;
      App.Rnd.MouseValid = App.MouseValid;
      RenderMouseCursor (&App.Rnd);
      RenderPresent (&App.Rnd);
    }
  }
}