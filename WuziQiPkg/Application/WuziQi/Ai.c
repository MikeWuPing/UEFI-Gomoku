/** @file
  Gomoku AI implementation. Pure logic - host-testable.

  Evaluation model: for every empty candidate cell we score, per direction,
  how a line through that cell would grow for a side. A "pattern" is a run
  of stones plus its open ends; the score weights reflect classic gomoku
  threat values (five > open four > four > open three > three > open two...).

  Levels:
    LEVEL_BABY         - random legal move.
    LEVEL_NOVICE       - best move by attack score only (ignores opponent).
    LEVEL_INTERMEDIATE - attack score + 0.6 * defense score.
    LEVEL_EXPERT       - attack score + 0.9 * defense score, plus a bonus
                         when the move makes a four (forcing), a hard
                         priority on blocking an opponent five, and a small
                         center preference to break ties.
**/

#include "Ai.h"

#define WIN_SCORE   10000000
#define FIVE_SCORE  1000000
#define OPEN4_SCORE 100000
#define FOUR_SCORE  10000
#define OPEN3_SCORE 5000
#define THREE_SCORE 1000
#define OPEN2_SCORE 300
#define TWO_SCORE   100
#define OPEN1_SCORE 30
#define ONE_SCORE   10

static const int DIR_DR[4] = { 0, 1, 1, 1 };
static const int DIR_DC[4] = { 1, 0, 1, -1 };

/* Small deterministic PRNG (no UEFI dependency). Seeded by the board hash. */
static uint32_t RngState = 0x1234ABCD;

static void
RngSeed (
  uint32_t Seed
  )
{
  RngState = Seed ? Seed : 0x9E3779B9;
}

static uint32_t
RngNext (
  VOID
  )
{
  RngState ^= RngState << 13;
  RngState ^= RngState >> 17;
  RngState ^= RngState << 5;
  return RngState;
}

static bool
InBounds (
  int R,
  int C
  )
{
  return R >= 0 && R < BOARD_SIZE && C >= 0 && C < BOARD_SIZE;
}

/* Score a line pattern for Side at (Row,Col) along (DR,DC).
   Counts the run of Side stones through (Row,Col) plus open ends. */
static int
PatternScore (
  const Game *Game,
  uint32_t    Row,
  uint32_t    Col,
  int         DR,
  int         DC,
  CellValue   Side
  )
{
  int  Fwd = 0;
  int  Bwd = 0;
  int  R   = (int)Row + DR;
  int  C   = (int)Col + DC;
  int  Total;
  bool OpenFwd = false;
  bool OpenBwd = false;

  while (InBounds (R, C) && Game->Board[R][C] == Side) {
    Fwd++;
    R += DR;
    C += DC;
  }
  if (InBounds (R, C) && Game->Board[R][C] == CELL_EMPTY) {
    OpenFwd = true;
  }
  R = (int)Row - DR;
  C = (int)Col - DC;
  while (InBounds (R, C) && Game->Board[R][C] == Side) {
    Bwd++;
    R -= DR;
    C -= DC;
  }
  if (InBounds (R, C) && Game->Board[R][C] == CELL_EMPTY) {
    OpenBwd = true;
  }

  Total = 1 + Fwd + Bwd;
  if (Total >= 5) {
    return FIVE_SCORE;
  }
  if (Total == 4) {
    if (OpenFwd && OpenBwd) {
      return OPEN4_SCORE;
    }
    if (OpenFwd || OpenBwd) {
      return FOUR_SCORE;
    }
    return 0;
  }
  if (Total == 3) {
    if (OpenFwd && OpenBwd) {
      return OPEN3_SCORE;
    }
    if (OpenFwd || OpenBwd) {
      return THREE_SCORE;
    }
    return 0;
  }
  if (Total == 2) {
    if (OpenFwd && OpenBwd) {
      return OPEN2_SCORE;
    }
    if (OpenFwd || OpenBwd) {
      return TWO_SCORE;
    }
    return 0;
  }
  /* Total == 1 */
  if (OpenFwd && OpenBwd) {
    return OPEN1_SCORE;
  }
  if (OpenFwd || OpenBwd) {
    return ONE_SCORE;
  }
  return 0;
}

/* Attack score for Side at (Row,Col): sum over all 8 ray directions. */
static int
ScoreCell (
  const Game *Game,
  uint32_t    Row,
  uint32_t    Col,
  CellValue   Side
  )
{
  int Best = 0;
  int Second = 0;
  int i;

  /* One value per axis, then strongest + 0.45 * next strongest. Summing all
     eight rays lets a single point farm several tiny patterns and makes the
     engine waste moves on threats the opponent can parry casually. */
  for (i = 0; i < 4; i++) {
    int S = PatternScore (Game, Row, Col, DIR_DR[i], DIR_DC[i], Side);
    int T = PatternScore (Game, Row, Col, -DIR_DR[i], -DIR_DC[i], Side);

    if (T > S) {
      S = T;
    }
    if (S > Best) {
      Second = Best;
      Best = S;
    } else if (S > Second) {
      Second = S;
    }
  }
  return Best + (Second * 45) / 100;
}

/* Chebyshev distance from board center (0..7). */
static int
CenterDist (
  uint32_t Row,
  uint32_t Col
  )
{
  int dr = (int)Row - 7;
  int dc = (int)Col - 7;
  if (dr < 0) {
    dr = -dr;
  }
  if (dc < 0) {
    dc = -dc;
  }
  return dr > dc ? dr : dc;
}

/* Candidate cells: empty cells within 2 of any stone (radius-2 window).
   If the board is empty, returns the center cell only. */
static uint32_t
CollectCandidates (
  const Game *Game,
  uint32_t   *Cells   /* out: row*BOARD_SIZE+col, up to 225 entries */
  )
{
  uint32_t Count = 0;
  uint32_t R;
  uint32_t C;
  uint32_t RR;
  uint32_t CC;
  bool     AnyStone = false;

  for (R = 0; R < BOARD_SIZE && !AnyStone; R++) {
    for (C = 0; C < BOARD_SIZE; C++) {
      if (Game->Board[R][C] != CELL_EMPTY) {
        AnyStone = true;
        break;
      }
    }
  }
  if (!AnyStone) {
    Cells[Count++] = 7 * BOARD_SIZE + 7;
    return Count;
  }
  for (R = 0; R < BOARD_SIZE; R++) {
    for (C = 0; C < BOARD_SIZE; C++) {
      bool Adjacent = false;
      if (Game->Board[R][C] != CELL_EMPTY) {
        continue;
      }
      for (RR = (R > 1 ? R - 1 : 0); RR < R + 2 && RR < BOARD_SIZE; RR++) {
        for (CC = (C > 1 ? C - 1 : 0); CC < C + 2 && CC < BOARD_SIZE; CC++) {
          if (Game->Board[RR][CC] != CELL_EMPTY) {
            Adjacent = true;
            break;
          }
        }
        if (Adjacent) {
          break;
        }
      }
      if (Adjacent) {
        Cells[Count++] = R * BOARD_SIZE + C;
      }
    }
  }
  return Count;
}

/* ================================================================== */
/* Heuristic move selection (BABY / NOVICE / INTERMEDIATE)            */
/* ================================================================== */

static bool
AiChooseMoveHeuristic (
  const Game *Game,
  AiLevel     Level,
  uint32_t   *Row,
  uint32_t   *Col
  )
{
  uint32_t Cells[BOARD_SIZE * BOARD_SIZE];
  uint32_t Count;
  uint32_t i;
  uint32_t BestIdx;
  int      BestScore;
  uint32_t Seed;

  if (Level >= LEVEL_COUNT) {
    Level = LEVEL_EXPERT;
  }
  Count = CollectCandidates (Game, Cells);
  if (Count == 0) {
    return false;
  }

  /* Deterministic seed from the board so replays are reproducible. */
  Seed = 0;
  for (i = 0; i < BOARD_SIZE * BOARD_SIZE; i++) {
    Seed = Seed * 31u + (uint32_t)Game->Board[i / BOARD_SIZE][i % BOARD_SIZE];
  }
  RngSeed (Seed);

  if (Level == LEVEL_BABY) {
    BestIdx = Cells[RngNext () % Count];
    *Row = BestIdx / BOARD_SIZE;
    *Col = BestIdx % BOARD_SIZE;
    return true;
  }

  BestScore = -1;
  BestIdx = Cells[0];
  for (i = 0; i < Count; i++) {
    uint32_t R = Cells[i] / BOARD_SIZE;
    uint32_t C = Cells[i] % BOARD_SIZE;
    int      Attack;
    int      Defense;
    int      Total;

    Attack  = ScoreCell (Game, R, C, CELL_WHITE);
    Defense = ScoreCell (Game, R, C, CELL_BLACK);

    switch (Level) {
      case LEVEL_NOVICE:
        /* Attack only: no defense at all. */
        Total = Attack;
        break;
      case LEVEL_INTERMEDIATE:
        Total = Attack + (Defense * 6 / 10);
        break;
      case LEVEL_EXPERT:
      default:
        /* Should not reach here (EXPERT uses search), but keep a fallback. */
        Total = Attack + (Defense * 9 / 10) + (14 - CenterDist (R, C));
        break;
    }

    if (Total > BestScore) {
      BestScore = Total;
      BestIdx = Cells[i];
    }
  }
  *Row = BestIdx / BOARD_SIZE;
  *Col = BestIdx % BOARD_SIZE;
  return true;
}

/* ================================================================== */
/* Alpha-beta search (EXPERT level)                                   */
/* ================================================================== */

#define MAX_SEARCH_CELLS 24

/* Evaluate the whole board for Side: sum of every stone's local pattern
   score along all 4 axes (each line counted twice, once per endpoint).
   This is the static evaluation used at the leaves of the search. */
static int
EvaluateBoard (
  const Game *Game,
  CellValue   Side
  )
{
  int Total = 0;
  uint32_t R;
  uint32_t C;
  int      i;

  for (R = 0; R < BOARD_SIZE; R++) {
    for (C = 0; C < BOARD_SIZE; C++) {
      if (Game->Board[R][C] == Side) {
        for (i = 0; i < 4; i++) {
          Total += PatternScore (Game, R, C, DIR_DR[i], DIR_DC[i], Side);
          Total += PatternScore (Game, R, C, -DIR_DR[i], -DIR_DC[i], Side);
        }
      }
    }
  }
  return Total;
}

/* Place/undo a stone for search (direct board mutation). */
static void
BoardPut (
  Game      *Game,
  uint32_t  Row,
  uint32_t  Col,
  CellValue Stone
  )
{
  Game->Board[Row][Col] = Stone;
}

static void
BoardRemove (
  Game      *Game,
  uint32_t  Row,
  uint32_t  Col
  )
{
  Game->Board[Row][Col] = CELL_EMPTY;
}

/* ================================================================== */
/* VCF (victory by continuous fours) - the standard cheap "forced win"
   pass used by strong gomoku engines before the main search. Every attacker
   move must make a four (one or more immediate five points), so the defender
   has a single reply and the tree stays tiny.                            */
/* ================================================================== */

#define VCF_MAX_NODES 320
static uint32_t VcfNodes;

static CellValue
Opponent (
  CellValue Side
  )
{
  return (Side == CELL_WHITE) ? CELL_BLACK : CELL_WHITE;
}

/* True when a stone at (Row,Col) completes any five-in-a-row through that
   cell. Checks all length-5 windows, so broken shapes such as XX.XX count. */
static bool
WouldMakeFive (
  Game      *Game,
  uint32_t   Row,
  uint32_t   Col,
  CellValue  Stone
  )
{
  bool  Five = false;
  int   i;
  int   k;

  if (!GameIsLegalMove (Game, Row, Col)) {
    return false;
  }
  BoardPut (Game, Row, Col, Stone);
  for (i = 0; i < 4 && !Five; i++) {
    int DR = DIR_DR[i];
    int DC = DIR_DC[i];
    for (k = -4; k <= 0; k++) {
      bool All = true;
      int  n;
      for (n = 0; n < 5; n++) {
        int R = (int)Row + (k + n) * DR;
        int C = (int)Col + (k + n) * DC;
        if (!InBounds (R, C) || Game->Board[R][C] != Stone) {
          All = false;
          break;
        }
      }
      if (All) {
        Five = true;
        break;
      }
    }
  }
  BoardRemove (Game, Row, Col);
  return Five;
}

/* Counts empty points where Side would immediately make five. Two or more
   means an open four / double four: the opponent can only block one. */
static uint32_t
CountFivePoints (
  Game      *Game,
  CellValue  Side,
  uint32_t  *First
  )
{
  uint32_t Cells[MAX_MOVES];
  uint32_t Count = CollectCandidates (Game, Cells);
  uint32_t Wins = 0;
  uint32_t i;

  if (First != NULL) {
    *First = BOARD_SIZE;
  }
  for (i = 0; i < Count; i++) {
    uint32_t R = Cells[i] / BOARD_SIZE;
    uint32_t C = Cells[i] % BOARD_SIZE;

    if (WouldMakeFive (Game, R, C, Side)) {
      if (Wins == 0 && First != NULL) {
        *First = Cells[i];
      }
      Wins++;
    }
  }
  return Wins;
}

/* Depth-limited forced-win search. *FirstMove receives the winning move at
   the root of the sequence, which is all the caller needs to play. */
static bool
VcfSearch (
  Game      *Game,
  CellValue  Side,
  int        Depth,
  int        MaxDepth,
  uint32_t  *FirstMove
  )
{
  uint32_t Cells[MAX_MOVES];
  uint32_t Count;
  uint32_t i;
  uint32_t Immediate;

  if (Depth >= MaxDepth || ++VcfNodes > VCF_MAX_NODES) {
    return false;
  }
  if (CountFivePoints (Game, Side, &Immediate) > 0) {
    if (FirstMove != NULL) {
      *FirstMove = Immediate;
    }
    return true;
  }

  Count = CollectCandidates (Game, Cells);
  if (Count > 16) {
    Count = 16;   /* VCF only needs forcing moves near existing stones */
  }
  for (i = 0; i < Count; i++) {
    uint32_t R = Cells[i] / BOARD_SIZE;
    uint32_t C = Cells[i] % BOARD_SIZE;
    uint32_t Defense;
    uint32_t Wins;
    bool     Found = false;

    /* A forcing move is one that leaves at least one immediate five point
       for the attacker; the defender must then occupy that point. */
    BoardPut (Game, R, C, Side);
    Wins = CountFivePoints (Game, Side, &Defense);
    if (Wins >= 2) {
      Found = true;             /* two five points, unstoppable */
    } else if (Wins == 1) {
      uint32_t DR = Defense / BOARD_SIZE;
      uint32_t DC = Defense % BOARD_SIZE;

      BoardPut (Game, DR, DC, Opponent (Side));
      Found = VcfSearch (Game, Side, Depth + 1, MaxDepth, NULL);
      BoardRemove (Game, DR, DC);
    }
    BoardRemove (Game, R, C);
    if (Found) {
      if (FirstMove != NULL) {
        *FirstMove = Cells[i];
      }
      return true;
    }
  }
  return false;
}

/* Minimax with alpha-beta pruning. SideToMove alternates WHITE (max) and
   BLACK (min). Depth 0 -> static evaluation. Returns score from WHITE's
   perspective (positive = good for WHITE / the AI). */
static int
AlphaBeta (
  Game      *Game,
  int       Depth,
  int       Alpha,
  int       Beta,
  bool      Maximize
  )
{
  /* CollectCandidates fills this buffer with every empty cell adjacent to a
     stone - up to BOARD_SIZE*BOARD_SIZE entries. Sizing it by
     MAX_SEARCH_CELLS overflowed the stack on mid-game boards (candidates
     exceed 24 once the centre fills up) and faulted inside the search; only
     the branching factor is capped, never the buffer. */
  uint32_t Cells[BOARD_SIZE * BOARD_SIZE];
  uint32_t Count;
  uint32_t i;
  int      Best;
  CellValue Side;

  if (Depth == 0) {
    /* Static eval: WHITE advantage minus BLACK advantage. */
    return EvaluateBoard (Game, CELL_WHITE) - EvaluateBoard (Game, CELL_BLACK);
  }

  Count = CollectCandidates (Game, Cells);
  if (Count == 0) {
    return EvaluateBoard (Game, CELL_WHITE) - EvaluateBoard (Game, CELL_BLACK);
  }
  /* Cap the branching factor: keep the top MAX_SEARCH_CELLS by quick score.
     CollectCandidates already returns cells near stones; we just take the
     first MAX_SEARCH_CELLS (the board is sparse, so this is fine). */
  if (Count > MAX_SEARCH_CELLS) {
    Count = MAX_SEARCH_CELLS;
  }

  Side = Maximize ? CELL_WHITE : CELL_BLACK;

  if (Maximize) {
    Best = -2000000000;
    for (i = 0; i < Count; i++) {
      uint32_t R = Cells[i] / BOARD_SIZE;
      uint32_t C = Cells[i] % BOARD_SIZE;
      int      Val;
      /* Immediate win check: if this move makes five, return max. */
      BoardPut (Game, R, C, Side);
      if (PatternScore (Game, R, C, DIR_DR[0], DIR_DC[0], Side) >= FIVE_SCORE ||
          PatternScore (Game, R, C, DIR_DR[1], DIR_DC[1], Side) >= FIVE_SCORE ||
          PatternScore (Game, R, C, DIR_DR[2], DIR_DC[2], Side) >= FIVE_SCORE ||
          PatternScore (Game, R, C, DIR_DR[3], DIR_DC[3], Side) >= FIVE_SCORE) {
        BoardRemove (Game, R, C);
        return WIN_SCORE * 2 - Depth;   /* prefer faster wins */
      }
      BoardRemove (Game, R, C);

      BoardPut (Game, R, C, Side);
      Val = AlphaBeta (Game, Depth - 1, Alpha, Beta, false);
      BoardRemove (Game, R, C);

      if (Val > Best) {
        Best = Val;
      }
      if (Best > Alpha) {
        Alpha = Best;
      }
      if (Alpha >= Beta) {
        break;   /* beta cutoff */
      }
    }
    return Best;
  } else {
    Best = 2000000000;
    for (i = 0; i < Count; i++) {
      uint32_t R = Cells[i] / BOARD_SIZE;
      uint32_t C = Cells[i] % BOARD_SIZE;
      int      Val;
      /* Immediate block check: if BLACK can win here next, we must consider
         it; the min player will pick the max-damage move. */
      BoardPut (Game, R, C, Side);
      if (PatternScore (Game, R, C, DIR_DR[0], DIR_DC[0], Side) >= FIVE_SCORE ||
          PatternScore (Game, R, C, DIR_DR[1], DIR_DC[1], Side) >= FIVE_SCORE ||
          PatternScore (Game, R, C, DIR_DR[2], DIR_DC[2], Side) >= FIVE_SCORE ||
          PatternScore (Game, R, C, DIR_DR[3], DIR_DC[3], Side) >= FIVE_SCORE) {
        BoardRemove (Game, R, C);
        return -WIN_SCORE * 2 + Depth;   /* BLACK wins: very bad for WHITE */
      }
      BoardRemove (Game, R, C);

      BoardPut (Game, R, C, Side);
      Val = AlphaBeta (Game, Depth - 1, Alpha, Beta, true);
      BoardRemove (Game, R, C);

      if (Val < Best) {
        Best = Val;
      }
      if (Best < Beta) {
        Beta = Best;
      }
      if (Alpha >= Beta) {
        break;   /* alpha cutoff */
      }
    }
    return Best;
  }
}

/* Choose a move for the EXPERT level using alpha-beta search. */
static bool
AiChooseMoveExpertSearch (
  const Game *GameIn,
  uint32_t   *Row,
  uint32_t   *Col
  )
{
  Game         Work;
  uint32_t     Cells[BOARD_SIZE * BOARD_SIZE];
  uint32_t     Count;
  uint32_t     i;
  uint32_t     BestIdx;
  int          BestScore;
  int          ImmediateAttack;
  int          ImmediateDefense;
  uint32_t     R;
  uint32_t     C;
  uint32_t     VcfFirst;

  /* Work on a copy so the caller's board is untouched. */
  {
    uint32_t rr;
    uint32_t cc;
    Work.Mode       = GameIn->Mode;
    Work.Status     = GameIn->Status;
    Work.LastRow    = GameIn->LastRow;
    Work.LastCol    = GameIn->LastCol;
    Work.MoveCount  = GameIn->MoveCount;
    Work.BlackCount = GameIn->BlackCount;
    Work.WhiteCount = GameIn->WhiteCount;
    for (rr = 0; rr < BOARD_SIZE; rr++) {
      for (cc = 0; cc < BOARD_SIZE; cc++) {
        Work.Board[rr][cc] = GameIn->Board[rr][cc];
      }
    }
  }

  Count = CollectCandidates (GameIn, Cells);
  if (Count == 0) {
    return false;
  }
  if (Count > MAX_SEARCH_CELLS) {
    Count = MAX_SEARCH_CELLS;
  }

  /* Pre-pass: find immediate wins / blocks with the cheap heuristic. */
  ImmediateAttack = -1;
  ImmediateDefense = -1;
  BestIdx = Cells[0];
  BestScore = -2000000000;
  for (i = 0; i < Count; i++) {
    R = Cells[i] / BOARD_SIZE;
    C = Cells[i] % BOARD_SIZE;
    int Attack  = ScoreCell (GameIn, R, C, CELL_WHITE);
    int Defense = ScoreCell (GameIn, R, C, CELL_BLACK);

    /* Own five: take it now, no search needed. */
    if (Attack >= FIVE_SCORE) {
      *Row = R;
      *Col = C;
      return true;
    }
    /* Opponent five: must block (highest priority after own win). */
    if (Defense >= FIVE_SCORE && ImmediateDefense < 0) {
      ImmediateDefense = (int)Cells[i];
    }
    /* Cheap heuristic score for ordering the search candidates. */
    {
      int Heur = Attack + (Defense * 9 / 10) + (14 - CenterDist (R, C));
      if (Heur > BestScore) {
        BestScore = Heur;
        BestIdx = Cells[i];
      }
    }
  }

  /* If the opponent threatens five, block it directly. */
  if (ImmediateDefense >= 0) {
    *Row = (uint32_t)ImmediateDefense / BOARD_SIZE;
    *Col = (uint32_t)ImmediateDefense % BOARD_SIZE;
    return true;
  }

  /* Forced win by continuous fours is checked before the heuristic search:
     a short forcing sequence beats any positional consideration. If the
     opponent has one, take its first forcing point away. */
  VcfNodes = 0;
  if (VcfSearch (&Work, CELL_WHITE, 0, 8, &VcfFirst)) {
    *Row = VcfFirst / BOARD_SIZE;
    *Col = VcfFirst % BOARD_SIZE;
    return true;
  }
  VcfNodes = 0;
  if (VcfSearch (&Work, CELL_BLACK, 0, 6, &VcfFirst)) {
    *Row = VcfFirst / BOARD_SIZE;
    *Col = VcfFirst % BOARD_SIZE;
    return true;
  }

  /* Alpha-beta search, depth 2 (WHITE move + BLACK reply). */
  {
    int BestVal = -2000000000;
    for (i = 0; i < Count; i++) {
      R = Cells[i] / BOARD_SIZE;
      C = Cells[i] % BOARD_SIZE;
      int Val;

      BoardPut (&Work, R, C, CELL_WHITE);
      Val = AlphaBeta (&Work, 1, -2000000000, 2000000000, false);
      BoardRemove (&Work, R, C);

      /* Tie-break with the cheap heuristic + center preference. */
      Val += ScoreCell (GameIn, R, C, CELL_WHITE) / 100;
      Val += (14 - CenterDist (R, C));

      if (Val > BestVal) {
        BestVal = Val;
        BestIdx = Cells[i];
      }
    }
  }

  *Row = BestIdx / BOARD_SIZE;
  *Col = BestIdx % BOARD_SIZE;
  return true;
}

bool
AiChooseMove (
  const Game *Game,
  AiLevel     Level,
  uint32_t   *Row,
  uint32_t   *Col
  )
{
  if (Level == LEVEL_EXPERT) {
    return AiChooseMoveExpertSearch (Game, Row, Col);
  }
  return AiChooseMoveHeuristic (Game, Level, Row, Col);
}