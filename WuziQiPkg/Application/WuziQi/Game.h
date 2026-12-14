/** @file
  Gomoku game core: board state, move handling, win detection.

  Pure logic, no UEFI dependency - host-testable (see tests/test_game.c).
**/

#ifndef GAME_H
#define GAME_H

#include <stdint.h>
#include <stdbool.h>

#define BOARD_SIZE    15
/* One entry per stone; the board cannot hold more. */
#define MAX_MOVES     (BOARD_SIZE * BOARD_SIZE)

/* Compact move record: the panel lists recent moves and undo needs to know
   which cell to clear, so the history is part of the game state. */
typedef struct {
  uint8_t Row;
  uint8_t Col;
  uint8_t Stone;      /* CELL_BLACK / CELL_WHITE */
} GameMove;


typedef enum {
  CELL_EMPTY = 0,
  CELL_BLACK = 1,   /* human plays black, moves first */
  CELL_WHITE = 2    /* AI plays white */
} CellValue;

typedef enum {
  PLAY_NONE = 0,
  PLAY_PVE,         /* human vs AI */
  PLAY_PVP          /* two humans */
} GameMode;

typedef enum {
  STATUS_PLAYING = 0,
  STATUS_BLACK_WIN,
  STATUS_WHITE_WIN,
  STATUS_DRAW
} GameStatus;

typedef struct {
  CellValue  Board[BOARD_SIZE][BOARD_SIZE];
  GameMode   Mode;
  GameStatus Status;
  uint32_t   LastRow;
  uint32_t   LastCol;
  uint32_t   MoveCount;
  uint32_t   BlackCount;
  uint32_t   WhiteCount;
  /* Winning line bookkeeping (filled by GameFindWinLine). */
  uint32_t   WinRow;           /* anchor cell of the winning five */
  uint32_t   WinCol;
  uint32_t   WinDir;           /* index into GameWinDirs */
  /* Move history in play order; MoveHist[0] is the first stone. */
  GameMove   MoveHist[MAX_MOVES];
} Game;

void GameInit (Game *Game);
void GameNewRound (Game *Game, GameMode Mode);
bool GameIsLegalMove (const Game *Game, uint32_t Row, uint32_t Col);
/* Places a stone; returns false when illegal (occupied / game over). */
bool GamePlaceStone (Game *Game, uint32_t Row, uint32_t Col, CellValue Stone);
/* Recomputes Status after the stone at (Row,Col) was just placed. */
GameStatus GameCheckWin (const Game *Game, uint32_t Row, uint32_t Col);
/* Locates the five-in-a-row through (Row,Col); returns false when the cell
   is empty or does not complete a line. Fills Game->WinRow/WinCol/WinDir. */
bool GameFindWinLine (Game *Game, uint32_t Row, uint32_t Col);

/* Takes back the most recent stone and restores the playing state.
   Returns false when there is nothing to undo. */
bool GameUndoLast (Game *Game);

/* Direction table (row delta, col delta) for the four axes; WinDir indexes
   into it. Shared by the win check and the renderer's gold highlight. */
extern const int GameWinDirs[4][2];

#endif