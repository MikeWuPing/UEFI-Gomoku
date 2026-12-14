/** @file
  Host-side unit tests for Ai.c (pure logic, no UEFI dependency).

  Build (MSVC, from repo root):
    cl /nologo /W3 /std:c11 /I WuziQiPkg\Application\WuziQi ^
       WuziQiPkg\Application\WuziQi\Game.c WuziQiPkg\Application\WuziQi\Ai.c ^
       tests\test_ai.c /Fe:build\test_ai.exe
**/

#include <assert.h>
#include <stdio.h>
#include "Game.h"
#include "Ai.h"

static int gPassed = 0;

#define CHECK(cond) do { \
  if (!(cond)) { \
    printf ("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    return 1; \
  } \
  gPassed++; \
} while (0)

static bool HasStone (const Game *g, uint32_t r, uint32_t c)
{
  return g->Board[r][c] != CELL_EMPTY;
}

/* Full board: AI has no legal move -> false. */
static int test_full_board (void)
{
  Game g;
  uint32_t r, c;
  GameInit (&g);
  for (uint32_t rr = 0; rr < BOARD_SIZE; rr++) {
    for (uint32_t cc = 0; cc < BOARD_SIZE; cc++) {
      CHECK (GamePlaceStone (&g, rr, cc, CELL_BLACK));
    }
  }
  CHECK (!AiChooseMove (&g, LEVEL_EXPERT, &r, &c));
  return 0;
}

/* Baby: always returns a legal (empty) cell. */
static int test_baby (void)
{
  Game g;
  uint32_t r, c;
  GameInit (&g);
  CHECK (GamePlaceStone (&g, 7, 7, CELL_BLACK));
  for (int i = 0; i < 50; i++) {
    CHECK (AiChooseMove (&g, LEVEL_BABY, &r, &c));
    CHECK (r < BOARD_SIZE && c < BOARD_SIZE);
    CHECK (!HasStone (&g, r, c));
  }
  return 0;
}

/* Expert blocks an open three (four-in-a-row threat for black). */
static int test_expert_blocks (void)
{
  Game g;
  uint32_t r, c;
  GameInit (&g);
  /* Black has four in a row at row 7, cols 3..6 (open ends 2 and 7). */
  for (int i = 0; i < 4; i++) {
    CHECK (GamePlaceStone (&g, 7, 3 + i, CELL_BLACK));
  }
  /* Give white a distant stone so the candidate set is non-trivial. */
  CHECK (GamePlaceStone (&g, 12, 12, CELL_WHITE));
  CHECK (AiChooseMove (&g, LEVEL_EXPERT, &r, &c));
  CHECK ((r == 7 && (c == 2 || c == 7)) || (r == 7 && c == 3) || (r == 7 && c == 6));
  /* Actually the block must be at an end of the run: (7,2) or (7,7). */
  CHECK (r == 7 && (c == 2 || c == 7));
  return 0;
}

/* Expert takes its own win when available. */
static int test_expert_wins (void)
{
  Game g;
  uint32_t r, c;
  GameInit (&g);
  /* White has four: row 3, cols 2..5, open end at col 6. */
  for (int i = 0; i < 4; i++) {
    CHECK (GamePlaceStone (&g, 3, 2 + i, CELL_WHITE));
  }
  /* Black has an open three at row 10 (would be a bigger threat if
     unblocked, but white's own five wins immediately). */
  CHECK (GamePlaceStone (&g, 10, 3, CELL_BLACK));
  CHECK (GamePlaceStone (&g, 10, 4, CELL_BLACK));
  CHECK (GamePlaceStone (&g, 10, 5, CELL_BLACK));
  CHECK (AiChooseMove (&g, LEVEL_EXPERT, &r, &c));
  CHECK (r == 3 && (c == 1 || c == 6));
  return 0;
}

/* Expert prefers winning over blocking when both exist. */
static int test_expert_prefers_win (void)
{
  Game g;
  uint32_t r, c;
  GameInit (&g);
  /* White four in row 3: cols 2..5, open ends 1 and 6. */
  for (int i = 0; i < 4; i++) {
    CHECK (GamePlaceStone (&g, 3, 2 + i, CELL_WHITE));
  }
  /* Black four in row 11: cols 2..5, open ends 1 and 6. */
  for (int i = 0; i < 4; i++) {
    CHECK (GamePlaceStone (&g, 11, 2 + i, CELL_BLACK));
  }
  CHECK (AiChooseMove (&g, LEVEL_EXPERT, &r, &c));
  /* White must complete its own five, not block black's. */
  CHECK (r == 3 && (c == 1 || c == 6));
  return 0;
}

/* Novice ignores defense: with black's open four, novice does not block. */
static int test_novice_ignores_defense (void)
{
  Game g;
  uint32_t r, c;
  GameInit (&g);
  /* Black four: row 7, cols 3..6, open ends (7,2) and (7,7). */
  for (int i = 0; i < 4; i++) {
    CHECK (GamePlaceStone (&g, 7, 3 + i, CELL_BLACK));
  }
  /* Give white a stone adjacent to its own group so attack scores exist
     elsewhere; novice should still pick its own attack, not the block. */
  CHECK (GamePlaceStone (&g, 2, 2, CELL_WHITE));
  CHECK (GamePlaceStone (&g, 2, 3, CELL_WHITE));
  CHECK (AiChooseMove (&g, LEVEL_NOVICE, &r, &c));
  /* Novice extends its own two-in-a-row (attack), does not block row 7. */
  CHECK (!(r == 7 && (c == 2 || c == 7)));
  return 0;
}

/* Determinism: same board -> same move (xorshift seeded from board hash). */
static int test_determinism (void)
{
  Game g;
  uint32_t r1, c1, r2, c2;
  GameInit (&g);
  CHECK (GamePlaceStone (&g, 7, 7, CELL_BLACK));
  CHECK (GamePlaceStone (&g, 7, 8, CELL_BLACK));
  CHECK (AiChooseMove (&g, LEVEL_BABY, &r1, &c1));
  CHECK (AiChooseMove (&g, LEVEL_BABY, &r2, &c2));
  CHECK (r1 == r2 && c1 == c2);
  return 0;
}

/* Invalid level clamps to expert (no crash, legal move returned). */
static int test_level_clamp (void)
{
  Game g;
  uint32_t r, c;
  GameInit (&g);
  CHECK (GamePlaceStone (&g, 7, 7, CELL_BLACK));
  CHECK (AiChooseMove (&g, (AiLevel)99, &r, &c));
  CHECK (!HasStone (&g, r, c));
  return 0;
}

/* Crowded mid/late game: the candidate list grows past the search width.
   AlphaBeta used to hold that list in a MAX_SEARCH_CELLS-sized buffer, so
   the surplus entries smashed its stack and the app page-faulted in QEMU
   around move 25. The expert search must stay inside its buffers and
   return a legal cell on a board this full. */
static int test_expert_crowded (void)
{
  Game g;
  uint32_t r, c;
  uint32_t rr, cc;
  uint32_t seeded = 42;
  uint32_t placed = 0;
  uint32_t adjacentEmpty = 0;

  GameInit (&g);
  for (r = 0; r < BOARD_SIZE; r++) {
    for (c = 0; c < BOARD_SIZE; c++) {
      seeded = seeded * 1103515245u + 12345u;
      if (((seeded >> 16) % 100) >= 55) {
        continue;   /* ~55% density, no stone placement order needed */
      }
      g.Board[r][c] = (placed % 2 == 0) ? CELL_BLACK : CELL_WHITE;
      /* Undo anything that already completes five: the search assumes a
         live position (no winner on the board). */
      if (GameCheckWin (&g, r, c) != STATUS_PLAYING) {
        g.Board[r][c] = CELL_EMPTY;
        continue;
      }
      if (placed % 2 == 0) {
        g.BlackCount++;
      } else {
        g.WhiteCount++;
      }
      placed++;
    }
  }
  g.MoveCount = placed;
  CHECK (placed > 24);

  /* Count empty cells next to a stone: this is what CollectCandidates
     returns, so it must exceed the old 24-entry buffer for the test to be
     meaningful. */
  for (r = 0; r < BOARD_SIZE; r++) {
    for (c = 0; c < BOARD_SIZE; c++) {
      bool Adjacent = false;
      if (g.Board[r][c] != CELL_EMPTY) {
        continue;
      }
      for (rr = (r > 0 ? r - 1 : 0); rr <= r + 1 && rr < BOARD_SIZE; rr++) {
        for (cc = (c > 0 ? c - 1 : 0); cc <= c + 1 && cc < BOARD_SIZE; cc++) {
          if (g.Board[rr][cc] != CELL_EMPTY) {
            Adjacent = true;
          }
        }
      }
      if (Adjacent) {
        adjacentEmpty++;
      }
    }
  }
  CHECK (adjacentEmpty > 24);

  CHECK (AiChooseMove (&g, LEVEL_EXPERT, &r, &c));
  CHECK (r < BOARD_SIZE && c < BOARD_SIZE);
  CHECK (!HasStone (&g, r, c));
  return 0;
}

/* Broken five: XX.XX must be completed even though the run is not solid. */
static int test_expert_broken_five (void)
{
  Game g;
  uint32_t r, c;

  GameInit (&g);
  CHECK (GamePlaceStone (&g, 7, 3, CELL_WHITE));
  CHECK (GamePlaceStone (&g, 7, 4, CELL_WHITE));
  CHECK (GamePlaceStone (&g, 7, 6, CELL_WHITE));
  CHECK (GamePlaceStone (&g, 7, 7, CELL_WHITE));
  CHECK (AiChooseMove (&g, LEVEL_EXPERT, &r, &c));
  CHECK (r == 7 && c == 5);
  return 0;
}

/* Open four: the winning move leaves two five points, so even after the
   opponent blocks one the other still wins. */
static int test_expert_open_four (void)
{
  Game g;
  uint32_t r, c;

  GameInit (&g);
  CHECK (GamePlaceStone (&g, 7, 4, CELL_WHITE));
  CHECK (GamePlaceStone (&g, 7, 5, CELL_WHITE));
  CHECK (GamePlaceStone (&g, 7, 6, CELL_WHITE));
  CHECK (AiChooseMove (&g, LEVEL_EXPERT, &r, &c));
  CHECK (r == 7 && (c == 3 || c == 7));
  return 0;
}

int main (void)
{
  struct { const char *name; int (*fn) (void); } tests[] = {
    { "full_board", test_full_board },
    { "baby", test_baby },
    { "expert_blocks", test_expert_blocks },
    { "expert_wins", test_expert_wins },
    { "expert_prefers_win", test_expert_prefers_win },
    { "novice_ignores_defense", test_novice_ignores_defense },
    { "determinism", test_determinism },
    { "level_clamp", test_level_clamp },
    { "expert_crowded", test_expert_crowded },
    { "expert_broken_five", test_expert_broken_five },
    { "expert_open_four", test_expert_open_four },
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