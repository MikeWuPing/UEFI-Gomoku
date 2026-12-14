/** @file
  Gomoku game core implementation. Pure logic - host-testable.
**/

#include "Game.h"

static const int DIR_DR[4] = { 0, 1, 1, 1 };
static const int DIR_DC[4] = { 1, 0, 1, -1 };

void
GameInit (
  Game *Game
  )
{
  GameNewRound (Game, PLAY_PVE);
}

void
GameNewRound (
  Game    *Game,
  GameMode Mode
  )
{
  uint32_t R;
  uint32_t C;

  for (R = 0; R < BOARD_SIZE; R++) {
    for (C = 0; C < BOARD_SIZE; C++) {
      Game->Board[R][C] = CELL_EMPTY;
    }
  }
  Game->Mode       = Mode;
  Game->Status     = STATUS_PLAYING;
  Game->LastRow    = BOARD_SIZE;
  Game->LastCol    = BOARD_SIZE;
  Game->MoveCount  = 0;
  Game->BlackCount = 0;
  Game->WhiteCount = 0;
  Game->WinRow     = BOARD_SIZE;
  Game->WinCol     = BOARD_SIZE;
  Game->WinDir     = 0;
}

bool
GameIsLegalMove (
  const Game *Game,
  uint32_t    Row,
  uint32_t    Col
  )
{
  if (Row >= BOARD_SIZE || Col >= BOARD_SIZE) {
    return false;
  }
  if (Game->Status != STATUS_PLAYING) {
    return false;
  }
  return Game->Board[Row][Col] == CELL_EMPTY;
}

bool
GamePlaceStone (
  Game      *Game,
  uint32_t  Row,
  uint32_t  Col,
  CellValue Stone
  )
{
  if (!GameIsLegalMove (Game, Row, Col)) {
    return false;
  }
  Game->Board[Row][Col] = Stone;
  if (Game->MoveCount < MAX_MOVES) {
    Game->MoveHist[Game->MoveCount].Row   = (uint8_t)Row;
    Game->MoveHist[Game->MoveCount].Col   = (uint8_t)Col;
    Game->MoveHist[Game->MoveCount].Stone = (uint8_t)Stone;
  }
  Game->LastRow = Row;
  Game->LastCol = Col;
  Game->MoveCount++;
  if (Stone == CELL_BLACK) {
    Game->BlackCount++;
  } else {
    Game->WhiteCount++;
  }
  return true;
}

bool
GameUndoLast (
  Game *Game
  )
{
  const GameMove *Move;

  if (Game->MoveCount == 0) {
    return false;
  }
  Game->MoveCount--;
  Move = &Game->MoveHist[Game->MoveCount];
  Game->Board[Move->Row][Move->Col] = CELL_EMPTY;
  if (Move->Stone == CELL_BLACK) {
    if (Game->BlackCount > 0) {
      Game->BlackCount--;
    }
  } else {
    if (Game->WhiteCount > 0) {
      Game->WhiteCount--;
    }
  }
  /* The position is playable again: clear any finished result. */
  Game->Status = STATUS_PLAYING;
  Game->WinRow = BOARD_SIZE;
  Game->WinCol = BOARD_SIZE;
  Game->WinDir = 0;
  if (Game->MoveCount > 0) {
    const GameMove *Prev = &Game->MoveHist[Game->MoveCount - 1];
    Game->LastRow = Prev->Row;
    Game->LastCol = Prev->Col;
  } else {
    Game->LastRow = BOARD_SIZE;
    Game->LastCol = BOARD_SIZE;
  }
  return true;
}

/* Walks from (Row,Col) along (DR,DC) while cells hold Stone. */
static uint32_t
CountLine (
  const Game *Game,
  uint32_t    Row,
  uint32_t    Col,
  int         DR,
  int         DC,
  CellValue   Stone
  )
{
  uint32_t Count = 0;
  int      R     = (int)Row + DR;
  int      C     = (int)Col + DC;

  while (R >= 0 && R < BOARD_SIZE && C >= 0 && C < BOARD_SIZE &&
         Game->Board[R][C] == Stone) {
    Count++;
    R += DR;
    C += DC;
  }
  return Count;
}

GameStatus
GameCheckWin (
  const Game *Game,
  uint32_t    Row,
  uint32_t    Col
  )
{
  CellValue Stone;
  int       i;

  if (Row >= BOARD_SIZE || Col >= BOARD_SIZE) {
    return Game->Status;
  }
  Stone = Game->Board[Row][Col];
  if (Stone == CELL_EMPTY) {
    return STATUS_PLAYING;
  }
  for (i = 0; i < 4; i++) {
    uint32_t Total = 1 +
                     CountLine (Game, Row, Col, DIR_DR[i], DIR_DC[i], Stone) +
                     CountLine (Game, Row, Col, -DIR_DR[i], -DIR_DC[i], Stone);
    if (Total >= 5) {
      return (Stone == CELL_BLACK) ? STATUS_BLACK_WIN : STATUS_WHITE_WIN;
    }
  }
  if (Game->MoveCount >= BOARD_SIZE * BOARD_SIZE) {
    return STATUS_DRAW;
  }
  return STATUS_PLAYING;
}

/* Direction table shared with the renderer: index matches DIR_DR/DIR_DC. */
const int GameWinDirs[4][2] = {
  { 0, 1 }, { 1, 0 }, { 1, 1 }, { 1, -1 }
};

bool
GameFindWinLine (
  Game      *Game,
  uint32_t  Row,
  uint32_t  Col
  )
{
  CellValue Stone;
  int       i;

  if (Row >= BOARD_SIZE || Col >= BOARD_SIZE) {
    return false;
  }
  Stone = Game->Board[Row][Col];
  if (Stone == CELL_EMPTY) {
    return false;
  }
  for (i = 0; i < 4; i++) {
    int      DR = DIR_DR[i];
    int      DC = DIR_DC[i];
    int      R  = (int)Row;
    int      C  = (int)Col;
    uint32_t Fwd = CountLine (Game, Row, Col, DR, DC, Stone);
    uint32_t Bwd = CountLine (Game, Row, Col, -DR, -DC, Stone);

    if (1 + Fwd + Bwd < 5) {
      continue;
    }
    /* Walk back to the first stone of the run, then record the anchor. */
    R -= (int)Bwd * DR;
    C -= (int)Bwd * DC;
    Game->WinRow = (uint32_t)R;
    Game->WinCol = (uint32_t)C;
    Game->WinDir = (uint32_t)i;
    return true;
  }
  return false;
}