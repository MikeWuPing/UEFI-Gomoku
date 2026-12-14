/** @file
  Input layer: keyboard (EFI_SIMPLE_TEXT_INPUT_PROTOCOL) plus mouse
  with three adaptive channels (AbsolutePointer -> SimplePointer ->
  raw ConIn packets).

  Pure logic-free UEFI wrappers; the app polls InputPoll once per frame.
**/

#ifndef INPUT_H
#define INPUT_H

#include <Uefi.h>
#include <stdbool.h>

/* Keyboard events reported by InputPoll. */
typedef enum {
  KEY_NONE = 0,
  KEY_UP,
  KEY_DOWN,
  KEY_LEFT,
  KEY_RIGHT,
  KEY_ENTER,        /* Enter or Space */
  KEY_ESC,
  KEY_H,            /* help toggle */
  KEY_A,            /* about toggle */
  KEY_N,            /* new round (asks for confirmation) */
  KEY_U,            /* undo */
  KEY_LEVEL_1,      /* difficulty select 1..4 */
  KEY_LEVEL_2,
  KEY_LEVEL_3,
  KEY_LEVEL_4,
  KEY_QUIT          /* Ctrl-Q or Q */
} KeyId;

/* Mouse state reported by InputPoll. Coordinates are screen pixels. */
typedef struct {
  bool     Moved;
  bool     Clicked;     /* left button press edge */
  UINT32   X;
  UINT32   Y;
} MouseState;

/* Initializes input channels. Returns false if keyboard is unavailable. */
bool
InputInit (
  VOID
  );

/* Polls keyboard + mouse once. Returns true if anything happened. */
bool
InputPoll (
  KeyId       *Key,
  MouseState  *Mouse
  );

/* Returns the last known mouse position in screen pixels. *Valid is set
   false when no mouse channel has produced a position yet. Used by the
   software cursor (OVMF provides no hardware cursor). */
void
InputGetMousePos (
  UINT32  *X,
  UINT32  *Y,
  bool    *Valid
  );

#endif