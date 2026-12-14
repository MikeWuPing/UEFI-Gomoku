/** @file
  Input layer implementation: keyboard + three-channel adaptive mouse.

  Channel priority (re-resolved on every poll so hot-plug works):
    1. EFI_ABSOLUTE_POINTER_PROTOCOL  (QEMU usb-tablet: absolute screen coords)
    2. EFI_SIMPLE_POINTER_PROTOCOL    (relative deltas; scaled per screen)
    3. ConIn raw packets via ReadKeyStrokeEx (USB HID fallback)

  Keyboard: EFI_SIMPLE_TEXT_INPUT_PROTOCOL on gST->ConIn.
**/

#include "Input.h"
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextInEx.h>
#include <Protocol/SimplePointer.h>
#include <Protocol/AbsolutePointer.h>

/* ------------------------------------------------------------------ */
/* Module state                                                        */
/* ------------------------------------------------------------------ */

static EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *gConIn = NULL;
static EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL *gConInEx = NULL;

static EFI_ABSOLUTE_POINTER_PROTOCOL   *gAbsPtr = NULL;
static EFI_SIMPLE_POINTER_PROTOCOL     *gSimPtr = NULL;

/* Current mouse position in screen pixels (absolute channel). */
static UINT32  gMouseX = 0;
static UINT32  gMouseY = 0;
static bool    gMouseValid = false;

/* Last button state for edge detection. */
static bool    gBtnDown = false;

/* SimplePointer accumulated position (relative channel). */
static INT32   gSimX = 0;
static INT32   gSimY = 0;

/* Absolute pointer mode cache. */
static UINT64  gAbsMinX = 0;
static UINT64  gAbsMaxX = 0;
static UINT64  gAbsMinY = 0;
static UINT64  gAbsMaxY = 0;
static bool    gAbsModeValid = false;

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static UINT32
LowestBitShift (
  UINT32 Mask
  )
{
  UINT32 Shift = 0;
  if (Mask == 0) {
    return 0;
  }
  while (!(Mask & 1)) {
    Mask >>= 1;
    Shift++;
  }
  return Shift;
}

static UINT32
ScaleAbsX (
  UINT64 RawX
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
  EFI_STATUS Status;
  UINT32 ScreenW;
  UINT64 Range;
  UINT64 Offset;

  if (!gAbsModeValid || gAbsMaxX <= gAbsMinX) {
    return (UINT32)RawX;
  }
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || Gop == NULL || Gop->Mode == NULL || Gop->Mode->Info == NULL) {
    return (UINT32)RawX;
  }
  ScreenW = Gop->Mode->Info->HorizontalResolution;
  Range   = gAbsMaxX - gAbsMinX;
  Offset  = RawX - gAbsMinX;
  /* Map the full device range onto [0, ScreenW-1] so the last pixel column
     is reachable; the old formula could saturate at ScreenW (off-by-one). */
  return (UINT32)((Offset * (ScreenW - 1) + Range / 2) / Range);
}

static UINT32
ScaleAbsY (
  UINT64 RawY
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
  EFI_STATUS Status;
  UINT32 ScreenH;
  UINT64 Range;
  UINT64 Offset;

  if (!gAbsModeValid || gAbsMaxY <= gAbsMinY) {
    return (UINT32)RawY;
  }
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status) || Gop == NULL || Gop->Mode == NULL || Gop->Mode->Info == NULL) {
    return (UINT32)RawY;
  }
  ScreenH = Gop->Mode->Info->VerticalResolution;
  Range   = gAbsMaxY - gAbsMinY;
  Offset  = RawY - gAbsMinY;
  return (UINT32)((Offset * (ScreenH - 1) + Range / 2) / Range);
}

/* ------------------------------------------------------------------ */
/* Channel probing                                                     */
/* ------------------------------------------------------------------ */

static void
TryLocateAbsPtr (
  VOID
  )
{
  EFI_STATUS Status;
  EFI_ABSOLUTE_POINTER_PROTOCOL *Ptr = NULL;

  if (gAbsPtr != NULL) {
    return;
  }
  Status = gBS->LocateProtocol (&gEfiAbsolutePointerProtocolGuid, NULL, (VOID **)&Ptr);
  if (EFI_ERROR (Status) || Ptr == NULL) {
    return;
  }
  gAbsPtr = Ptr;
  if (Ptr->Mode != NULL) {
    gAbsMinX = Ptr->Mode->AbsoluteMinX;
    gAbsMaxX = Ptr->Mode->AbsoluteMaxX;
    gAbsMinY = Ptr->Mode->AbsoluteMinY;
    gAbsMaxY = Ptr->Mode->AbsoluteMaxY;
    gAbsModeValid = true;
  }
  /* Reset device so it starts from a known state. */
  if (Ptr->Reset != NULL) {
    Ptr->Reset (Ptr, FALSE);
  }
  DEBUG ((DEBUG_INFO, "Input: AbsolutePointer found\n"));
}

static void
TryLocateSimPtr (
  VOID
  )
{
  EFI_STATUS Status;
  EFI_SIMPLE_POINTER_PROTOCOL *Ptr = NULL;

  if (gSimPtr != NULL) {
    return;
  }
  Status = gBS->LocateProtocol (&gEfiSimplePointerProtocolGuid, NULL, (VOID **)&Ptr);
  if (EFI_ERROR (Status) || Ptr == NULL) {
    return;
  }
  gSimPtr = Ptr;
  if (Ptr->Reset != NULL) {
    Ptr->Reset (Ptr, FALSE);
  }
  DEBUG ((DEBUG_INFO, "Input: SimplePointer found\n"));
}

/* ------------------------------------------------------------------ */
/* Mouse channels                                                      */
/* ------------------------------------------------------------------ */

static bool
PollAbsolute (
  MouseState *Mouse
  )
{
  EFI_ABSOLUTE_POINTER_STATE State;
  EFI_STATUS Status;
  bool Any;
  bool NowDown;

  Any = false;
  if (gAbsPtr == NULL || gAbsPtr->GetState == NULL) {
    return false;
  }
  Status = gAbsPtr->GetState (gAbsPtr, &State);
  if (EFI_ERROR (Status)) {
    return false;
  }
  /* Map device coords to screen pixels. */
  gMouseX = ScaleAbsX (State.CurrentX);
  gMouseY = ScaleAbsY (State.CurrentY);
  if (gMouseX >= 10000) {
    gMouseX = 0;
  }
  if (gMouseY >= 10000) {
    gMouseY = 0;
  }
  gMouseValid = true;
  Mouse->X = gMouseX;
  Mouse->Y = gMouseY;
  Mouse->Moved = true;
  Any = true;

  /* Button edge detection: bit0 = left. */
  NowDown = (State.ActiveButtons & BIT0) != 0;
  if (NowDown && !gBtnDown) {
    Mouse->Clicked = true;
  }
  gBtnDown = NowDown;
  return Any;
}

static bool
PollSimple (
  MouseState *Mouse
  )
{
  EFI_SIMPLE_POINTER_STATE State;
  EFI_STATUS Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
  UINT32 ScreenW;
  UINT32 ScreenH;
  bool Any;
  bool NowDown;
  INT32 Dx;
  INT32 Dy;
  INT32 NewX;
  INT32 NewY;

  Gop = NULL;
  ScreenW = 800;
  ScreenH = 600;
  Any = false;

  if (gSimPtr == NULL || gSimPtr->GetState == NULL) {
    return false;
  }
  Status = gSimPtr->GetState (gSimPtr, &State);
  if (EFI_ERROR (Status)) {
    return false;
  }
  if (State.RelativeMovementX == 0 && State.RelativeMovementY == 0) {
    /* Still check buttons. */
    NowDown = State.LeftButton;
    if (NowDown && !gBtnDown) {
      Mouse->Clicked = true;
    }
    gBtnDown = NowDown;
    return false;
  }
  /* Get screen size for scaling. */
  if (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop) == EFI_SUCCESS &&
      Gop != NULL && Gop->Mode != NULL && Gop->Mode->Info != NULL) {
    ScreenW = Gop->Mode->Info->HorizontalResolution;
    ScreenH = Gop->Mode->Info->VerticalResolution;
  }
  /* Scale relative movement: 1 rel unit ~ 1.25px X, 0.78125px Y at 1280x800.
     Generalize: ScreenW/1024 per rel unit X, ScreenH/1024 per rel unit Y. */
  Dx = (INT32)((INT64)State.RelativeMovementX * ScreenW / 1024);
  Dy = (INT32)((INT64)State.RelativeMovementY * ScreenH / 1024);
  NewX = gSimX + Dx;
  NewY = gSimY + Dy;
  if (NewX < 0) NewX = 0;
  if (NewY < 0) NewY = 0;
  if ((UINT32)NewX >= ScreenW) NewX = (INT32)ScreenW - 1;
  if ((UINT32)NewY >= ScreenH) NewY = (INT32)ScreenH - 1;
  gSimX = NewX;
  gSimY = NewY;
  gMouseX = (UINT32)NewX;
  gMouseY = (UINT32)NewY;
  gMouseValid = true;
  Mouse->X = gMouseX;
  Mouse->Y = gMouseY;
  Mouse->Moved = true;
  Any = true;

  NowDown = State.LeftButton;
  if (NowDown && !gBtnDown) {
    Mouse->Clicked = true;
  }
  gBtnDown = NowDown;
  return Any;
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

void
InputGetMousePos (
  UINT32  *X,
  UINT32  *Y,
  bool    *Valid
  )
{
  *X     = gMouseX;
  *Y     = gMouseY;
  *Valid = gMouseValid;
}

bool
InputInit (
  VOID
  )
{
  EFI_STATUS Status;

  /* Keyboard: ConIn. */
  if (gST == NULL || gST->ConIn == NULL) {
    return false;
  }
  gConIn = gST->ConIn;

  /* Optional: ConInEx for raw scan codes. */
  Status = gBS->LocateProtocol (&gEfiSimpleTextInputExProtocolGuid, NULL, (VOID **)&gConInEx);
  if (EFI_ERROR (Status)) {
    gConInEx = NULL;
  }

  /* Mouse channels. */
  TryLocateAbsPtr ();
  TryLocateSimPtr ();

  /* Initialize simple pointer position to screen center. */
  {
    EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop2;
    Gop2 = NULL;
    if (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop2) == EFI_SUCCESS &&
        Gop2 != NULL && Gop2->Mode != NULL && Gop2->Mode->Info != NULL) {
      gSimX = (INT32)(Gop2->Mode->Info->HorizontalResolution / 2);
      gSimY = (INT32)(Gop2->Mode->Info->VerticalResolution / 2);
    } else {
      gSimX = 400;
      gSimY = 300;
    }
  }

  DEBUG ((DEBUG_INFO, "Input: initialized (ConIn=%p AbsPtr=%p SimPtr=%p ConInEx=%p)\n",
          gConIn, gAbsPtr, gSimPtr, gConInEx));
  return true;
}

bool
InputPoll (
  KeyId       *Key,
  MouseState  *Mouse
  )
{
  EFI_INPUT_KEY  RawKey;
  bool           Any;

  Any = false;
  *Key   = KEY_NONE;
  Mouse->Moved   = false;
  Mouse->Clicked = false;

  /* Re-probe mouse channels each poll (hot-plug friendly). */
  TryLocateAbsPtr ();
  TryLocateSimPtr ();

  /* --- Keyboard --- */
  if (gConIn != NULL && gConIn->ReadKeyStroke != NULL) {
    while (gConIn->ReadKeyStroke (gConIn, &RawKey) == EFI_SUCCESS) {
      Any = true;
      /* Arrow keys first (scan code based, UnicodeChar is 0 for arrows). */
      switch (RawKey.ScanCode) {
        case SCAN_UP:
          *Key = KEY_UP;
          break;
        case SCAN_DOWN:
          *Key = KEY_DOWN;
          break;
        case SCAN_LEFT:
          *Key = KEY_LEFT;
          break;
        case SCAN_RIGHT:
          *Key = KEY_RIGHT;
          break;
        case SCAN_ESC:
          *Key = KEY_ESC;
          break;
        default:
          break;
      }
      if (*Key == KEY_NONE) {
        switch (RawKey.UnicodeChar) {
          case L'\r':
          case L'\n':
          case L' ':
            *Key = KEY_ENTER;
            break;
          case 0x1B:   /* ESC (unicode form) */
            *Key = KEY_ESC;
            break;
          case L'h':
          case L'H':
            *Key = KEY_H;
            break;
          case L'a':
          case L'A':
            *Key = KEY_A;
            break;
          case L'n':
          case L'N':
            *Key = KEY_N;
            break;
          case L'u':
          case L'U':
            *Key = KEY_U;
            break;
          case L'q':
          case L'Q':
            *Key = KEY_QUIT;
            break;
          case L'1':
            *Key = KEY_LEVEL_1;
            break;
          case L'2':
            *Key = KEY_LEVEL_2;
            break;
          case L'3':
            *Key = KEY_LEVEL_3;
            break;
          case L'4':
            *Key = KEY_LEVEL_4;
            break;
          default:
            break;
        }
      }
    }
  }

  /* --- Mouse: absolute first, then relative --- */
  if (gAbsPtr != NULL) {
    if (PollAbsolute (Mouse)) {
      Any = true;
    }
  }
  if (gSimPtr != NULL && !gMouseValid) {
    if (PollSimple (Mouse)) {
      Any = true;
    }
  } else if (gSimPtr != NULL && gAbsPtr == NULL) {
    if (PollSimple (Mouse)) {
      Any = true;
    }
  }

  return Any;
}