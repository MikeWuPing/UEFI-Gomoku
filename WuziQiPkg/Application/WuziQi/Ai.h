/** @file
  Gomoku AI: four difficulty levels (baby -> novice -> intermediate -> expert).

  Pure logic, no UEFI dependency - host-testable (see tests/test_ai.c).
**/

#ifndef AI_H
#define AI_H

#include <stdint.h>
#include <stdbool.h>
#include "Game.h"

typedef enum {
  LEVEL_BABY = 0,        /* random legal move */
  LEVEL_NOVICE,          /* simple heuristic, no defense */
  LEVEL_INTERMEDIATE,    /* balanced attack+defense heuristic */
  LEVEL_EXPERT,          /* threat-weighted heuristic (shallow search) */
  LEVEL_COUNT
} AiLevel;

/* Chooses a move for White on the current board. Returns true on success. */
bool AiChooseMove (const Game *Game, AiLevel Level, uint32_t *Row, uint32_t *Col);

#endif