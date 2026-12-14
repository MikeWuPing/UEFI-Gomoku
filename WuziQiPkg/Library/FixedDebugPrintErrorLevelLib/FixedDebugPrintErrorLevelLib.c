/** @file
  Fixed debug print error level: always allow ERROR|INIT|WARN|LOAD|INFO.

  The stock PcdDebugPrintErrorLevelLib returns the PCD value, which on some
  toolchains/defaults ends up 0 and silently mutes BaseDebugLibSerialPort.
  This hard-wired replacement guarantees the serial log channel stays alive.
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>

UINT32
EFIAPI
GetDebugPrintErrorLevel (
  VOID
  )
{
  return DEBUG_ERROR | DEBUG_INIT | DEBUG_WARN | DEBUG_LOAD | DEBUG_INFO;
}

BOOLEAN
EFIAPI
SetDebugPrintErrorLevel (
  IN UINT32  ErrorLevel
  )
{
  return TRUE;
}