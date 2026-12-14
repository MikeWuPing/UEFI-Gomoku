/** @file
  Host-side unit tests for Game.c (pure logic, no UEFI dependency).

  Build (MSVC, from repo root):
    cl /nologo /W3 /std:c11 /I WuziQiPkg\Application\WuziQi ^
       WuziQiPkg\Application\WuziQi\Game.c tests\test_game.c /Fe:build\test_game.exe
**/

#include <assert.h>
#include <stdio.h>
#include "Game.h"

static int gPassed = 0;

#define CHECK(cond) do { \
  if (!(cond)) { \
    printf ("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    return 1; \
  } \
  gPassed++; \
} while (0)

/* Empty board: legal anywhere, no winner. */
static int test_init (void)
{
  Game g;
  GameInit (&g);
  CHECK (g.Board[7][7] == CELL_EMPTY);
  CHECK (g.MoveCount == 0);
  CHECK (g.BlackCount == 0);
  CHECK (g.WhiteCount == 0);
  CHECK (g.Status == STATUS_PLAYING);
  CHECK (GameIsLegalMove (&g, 0, 0));
  CHECK (GameIsLegalMove (&g, 14, 14));
  /* Out of bounds is illegal. */
  CHECK (!GameIsLegalMove (&g, 15, 0));
  CHECK (!GameIsLegalMove (&g, 0, 15));
  return 0;
}

/* Occupied cell rejects the second stone. */
static int test_occupied (void)
{
  Game g;
  GameInit (&g);
  CHECK (GamePlaceStone (&g, 7, 7, CELL_BLACK));
  CHECK (g.Board[7][7] == CELL_BLACK);
  CHECK (g.BlackCount == 1);
  CHECK (!GamePlaceStone (&g, 7, 7, CELL_WHITE));
  CHECK (g.Board[7][7] == CELL_BLACK);
  CHECK (g.MoveCount == 1);
  return 0;
}

/* Horizontal five-in-a-row, both ends of the board. */
static int test_win_horizontal (void)
{
  Game g;
  GameStatus st;
  GameInit (&g);
  for (int i = 0; i < 5; i++) {
    CHECK (GamePlaceStone (&g, 3, 2 + i, CELL_BLACK));
  }
  st = GameCheckWin (&g, 3, 4);
  CHECK (st == STATUS_BLACK_WIN);
  /* GameCheckWin is a pure query; the caller writes back Status
     (see Main.c). Placing after a decided win is rejected via Status. */
  g.Status = st;
  CHECK (!GamePlaceStone (&g, 0, 0, CELL_WHITE));
  return 0;
}

/* Vertical five-in-a-row. */
static int test_win_vertical (void)
{
  Game g;
  GameInit (&g);
  for (int i = 0; i < 5; i++) {
    CHECK (GamePlaceStone (&g, 1 + i, 9, CELL_WHITE));
  }
  CHECK (GameCheckWin (&g, 3, 9) == STATUS_WHITE_WIN);
  return 0;
}

/* Diagonal five-in-a-row, both directions. */
static int test_win_diagonal (void)
{
  Game g;
  GameInit (&g);
  /* Down-right diagonal. */
  for (int i = 0; i < 5; i++) {
    CHECK (GamePlaceStone (&g, 2 + i, 4 + i, CELL_BLACK));
  }
  CHECK (GameCheckWin (&g, 4, 6) == STATUS_BLACK_WIN);
  /* New round, up-right diagonal. */
  GameNewRound (&g, PLAY_PVE);
  for (int i = 0; i < 5; i++) {
    CHECK (GamePlaceStone (&g, 8 - i, 3 + i, CELL_WHITE));
  }
  CHECK (GameCheckWin (&g, 6, 5) == STATUS_WHITE_WIN);
  return 0;
}

/* Four in a row is not a win; broken pattern is not a win. */
static int test_no_win (void)
{
  Game g;
  GameInit (&g);
  for (int i = 0; i < 4; i++) {
    CHECK (GamePlaceStone (&g, 5, 5 + i, CELL_BLACK));
  }
  CHECK (GameCheckWin (&g, 5, 6) == STATUS_PLAYING);
  /* Broken pattern: X X . X X - no five. */
  GameNewRound (&g, PLAY_PVE);
  CHECK (GamePlaceStone (&g, 1, 1, CELL_BLACK));
  CHECK (GamePlaceStone (&g, 1, 2, CELL_BLACK));
  CHECK (GamePlaceStone (&g, 1, 4, CELL_BLACK));
  CHECK (GamePlaceStone (&g, 1, 5, CELL_BLACK));
  CHECK (GameCheckWin (&g, 1, 2) == STATUS_PLAYING);
  return 0;
}

/* Full board with no five = draw. */
static int test_draw (void)
{
  Game g;
  GameInit (&g);
  /* Fill the board in a column-major pattern that never makes five:
     row index cycled mod 5 within each column of 5 rows is NOT safe
     (would make 5 vertical). Use a knight-order fill: for each cell,
     assign (row * 2 + col) % 3, which is provably five-free because
     five consecutive cells along any line differ by at least 2 in the
     (row*2+col) index ... simpler: fill all cells black except a
     scattered set of white stones that break every potential five. */
  /* Deterministic fill with no five anywhere: colour = (c + 4*(r%4)) % 8.
     Horizontal/vertical runs cycle period 4 -> max run 4. For diagonals
     the step is (1 + 4*dr) mod 8, which for dr=+/-1 is 5/3 (coprime to 8,
     period 8 > 5) and for dr=+/-1,dc=-1 is -3 (period 8) -> no five. */
  for (uint32_t r = 0; r < BOARD_SIZE; r++) {
    for (uint32_t c = 0; c < BOARD_SIZE; c++) {
      int color = (int)((c + 4 * (r % 4)) % 8);
      CellValue v = (color < 4) ? CELL_BLACK : CELL_WHITE;
      CHECK (GamePlaceStone (&g, r, c, v));
    }
  }
  /* Board full: no further moves possible. */
  CHECK (g.MoveCount == BOARD_SIZE * BOARD_SIZE);
  /* Every cell is occupied; the pattern has no five anywhere, so no
     cell wins. */
  for (uint32_t r = 0; r < BOARD_SIZE; r++) {
    for (uint32_t c = 0; c < BOARD_SIZE; c++) {
      GameStatus s = GameCheckWin (&g, r, c);
      CHECK (s != STATUS_BLACK_WIN);
      CHECK (s != STATUS_WHITE_WIN);
    }
  }
  return 0;
}

/* NewRound resets everything and switches mode. */
static int test_newround (void)
{
  Game g;
  GameInit (&g);
  GameNewRound (&g, PLAY_PVE);
  CHECK (g.Mode == PLAY_PVE);
  CHECK (g.MoveCount == 0);
  CHECK (g.Status == STATUS_PLAYING);
  CHECK (GamePlaceStone (&g, 0, 0, CELL_BLACK));
  CHECK (GamePlaceStone (&g, 1, 1, CELL_BLACK));
  CHECK (GamePlaceStone (&g, 0, 1, CELL_WHITE));
  CHECK (GamePlaceStone (&g, 1, 0, CELL_WHITE));
  GameNewRound (&g, PLAY_PVP);
  CHECK (g.Mode == PLAY_PVP);
  CHECK (g.Board[0][0] == CELL_EMPTY);
  CHECK (g.Board[1][1] == CELL_EMPTY);
  CHECK (g.BlackCount == 0);
  CHECK (g.WhiteCount == 0);
  CHECK (g.MoveCount == 0);
  return 0;
}

/* MoveCount / BlackCount / WhiteCount accounting over an alternating game. */
static int test_counts (void)
{
  Game g;
  GameInit (&g);
  for (int i = 0; i < 10; i++) {
    CHECK (GamePlaceStone (&g, 7, i, (i % 2 == 0) ? CELL_BLACK : CELL_WHITE));
  }
  CHECK (g.MoveCount == 10);
  CHECK (g.BlackCount == 5);
  CHECK (g.WhiteCount == 5);
  CHECK (g.LastRow == 7);
  CHECK (g.LastCol == 9);
  return 0;
}

/* GameFindWinLine locates the winning five and records its anchor + axis. */
static int test_winline (void)
{
  Game g;
  GameInit (&g);
  /* Horizontal five: black at (7,3)..(7,7). */
  for (int c = 3; c <= 7; c++) {
    GamePlaceStone (&g, 7, c, CELL_BLACK);
  }
  CHECK (GameCheckWin (&g, 7, 5) == STATUS_BLACK_WIN);
  CHECK (GameFindWinLine (&g, 7, 5));
  CHECK (g.WinRow == 7);
  CHECK (g.WinCol == 3);
  CHECK (g.WinDir == 0);   /* horizontal */

  /* Diagonal five: white at (2,2)..(6,6). */
  GameInit (&g);
  for (int i = 0; i < 5; i++) {
    GamePlaceStone (&g, 2 + i, 2 + i, CELL_WHITE);
  }
  CHECK (GameCheckWin (&g, 4, 4) == STATUS_WHITE_WIN);
  CHECK (GameFindWinLine (&g, 4, 4));
  CHECK (g.WinRow == 2);
  CHECK (g.WinCol == 2);
  CHECK (g.WinDir == 2);   /* down-right diagonal */

  /* Empty cell or non-winning cell: no line. */
  GameInit (&g);
  GamePlaceStone (&g, 7, 7, CELL_BLACK);
  CHECK (!GameFindWinLine (&g, 7, 7));
  CHECK (!GameFindWinLine (&g, 0, 0));
  return 0;
}

/* Move history feeds the sidebar list; undo pops it and restores the board. */
static int test_history_undo (void)
{
  Game g;
  GameInit (&g);
  CHECK (GamePlaceStone (&g, 7, 7, CELL_BLACK));
  CHECK (GamePlaceStone (&g, 7, 8, CELL_WHITE));
  CHECK (GamePlaceStone (&g, 6, 7, CELL_BLACK));
  CHECK (g.MoveCount == 3);
  CHECK (g.MoveHist[0].Row == 7 && g.MoveHist[0].Col == 7 &&
         g.MoveHist[0].Stone == CELL_BLACK);
  CHECK (g.MoveHist[2].Row == 6 && g.MoveHist[2].Col == 7 &&
         g.MoveHist[2].Stone == CELL_BLACK);

  CHECK (GameUndoLast (&g));
  CHECK (g.MoveCount == 2);
  CHECK (g.Board[6][7] == CELL_EMPTY);
  CHECK (g.BlackCount == 1 && g.WhiteCount == 1);
  CHECK (g.LastRow == 7 && g.LastCol == 8);

  CHECK (GameUndoLast (&g));
  CHECK (GameUndoLast (&g));
  CHECK (g.MoveCount == 0);
  CHECK (g.Board[7][7] == CELL_EMPTY);
  CHECK (g.BlackCount == 0 && g.WhiteCount == 0);
  CHECK (g.LastRow == BOARD_SIZE && g.LastCol == BOARD_SIZE);
  /* Nothing left: undo reports failure instead of underflowing. */
  CHECK (!GameUndoLast (&g));
  CHECK (g.MoveCount == 0);
  return 0;
}

/* A finished position becomes playable again after an undo. */
static int test_undo_clears_win (void)
{
  Game g;
  GameInit (&g);
  for (int c = 3; c <= 6; c++) {
    CHECK (GamePlaceStone (&g, 7, c, CELL_BLACK));
  }
  CHECK (GamePlaceStone (&g, 7, 7, CELL_BLACK));
  CHECK (GameCheckWin (&g, 7, 7) == STATUS_BLACK_WIN);
  g.Status = STATUS_BLACK_WIN;
  CHECK (GameFindWinLine (&g, 7, 7));
  CHECK (g.WinDir == 0 && g.WinRow == 7 && g.WinCol == 3);

  CHECK (GameUndoLast (&g));
  CHECK (g.Status == STATUS_PLAYING);
  CHECK (g.WinRow == BOARD_SIZE && g.WinCol == BOARD_SIZE);
  CHECK (GameIsLegalMove (&g, 7, 7));
  return 0;
}

int main (void)
{
  struct { const char *name; int (*fn) (void); } tests[] = {
    { "init", test_init },
    { "occupied", test_occupied },
    { "win_horizontal", test_win_horizontal },
    { "win_vertical", test_win_vertical },
    { "win_diagonal", test_win_diagonal },
    { "no_win", test_no_win },
    { "draw", test_draw },
    { "newround", test_newround },
    { "counts", test_counts },
    { "history_undo", test_history_undo },
    { "undo_clears_win", test_undo_clears_win },
    { "winline", test_winline },
  };
  int failed = 0;
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++) {
    int rc = tests[i].fn ();
    printf ("%s %s\n", tests[i].name, rc == 0 ? "PASS" : "FAIL");
    if (rc != 0) failed++;
  }
  printf ("total checks passed: %d, suites failed: %d\n", gPassed, failed);
  return failed == 0 ? 0 : 1;
}