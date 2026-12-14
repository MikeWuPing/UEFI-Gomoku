## @file
# WuziQi package platform description (UEFI Shell GOP gomoku game).
#
# Pure ASCII only: BaseTools parses meta files with the cp936 code page.
#
# DebugLib is routed to the serial port so the QEMU `-serial file:` capture
# is a real log channel (version banner + area reports + errors). SerialIoLib
# (PCD-free 16550 COM1 0x3F8) plus our own FixedDebugPrintErrorLevelLib are
# required: the stock PcdDebugPrintErrorLevelLib can silently zero the error
# level on some toolchains and mute the serial log entirely.
#

[Defines]
  PLATFORM_NAME                  = WuziQiPkg
  PLATFORM_GUID                  = 7D2C83F5-A04B-4E6D-9F32-C8BAE1E5D467
  PLATFORM_VERSION               = 1.0
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/WuziQiPkg
  SUPPORTED_ARCHITECTURES        = X64
  BUILD_TARGETS                  = DEBUG|RELEASE
  SKUID_IDENTIFIER               = DEFAULT

[LibraryClasses]
  UefiLib|MdePkg/Library/UefiLib/UefiLib.inf
  UefiBootServicesTableLib|MdePkg/Library/UefiBootServicesTableLib/UefiBootServicesTableLib.inf
  # UefiLib + the ShellLib chain consume the runtime services table lib.
  UefiRuntimeServicesTableLib|MdePkg/Library/UefiRuntimeServicesTableLib/UefiRuntimeServicesTableLib.inf
  UefiDriverEntryPoint|MdePkg/Library/UefiDriverEntryPoint/UefiDriverEntryPoint.inf
  BaseMemoryLib|MdePkg/Library/BaseMemoryLib/BaseMemoryLib.inf
  BaseLib|MdePkg/Library/BaseLib/BaseLib.inf
  PrintLib|MdePkg/Library/BasePrintLib/BasePrintLib.inf
  DebugLib|MdePkg/Library/BaseDebugLibSerialPort/BaseDebugLibSerialPort.inf
  SerialPortLib|PcAtChipsetPkg/Library/SerialIoLib/SerialIoLib.inf
  # SerialIoLib (and the PCD/FileHandle chain) consumes IoLib; the
  # PCD-free intrinsic instance keeps the serial path self-contained.
  IoLib|MdePkg/Library/BaseIoLibIntrinsic/BaseIoLibIntrinsic.inf
  DebugPrintErrorLevelLib|WuziQiPkg/Library/FixedDebugPrintErrorLevelLib/FixedDebugPrintErrorLevelLib.inf
  MemoryAllocationLib|MdePkg/Library/UefiMemoryAllocationLib/UefiMemoryAllocationLib.inf
  UefiApplicationEntryPoint|MdePkg/Library/UefiApplicationEntryPoint/UefiApplicationEntryPoint.inf
  StackCheckLib|MdePkg/Library/StackCheckLibNull/StackCheckLibNull.inf
  PcdLib|MdePkg/Library/BasePcdLibNull/BasePcdLibNull.inf
  RegisterFilterLib|MdePkg/Library/RegisterFilterLibNull/RegisterFilterLibNull.inf
  # MSVC synthesizes memcpy/memset calls for struct copies and fill loops in
  # freestanding builds; CompilerIntrinsicsLib provides them.
  CompilerIntrinsicsLib|MdePkg/Library/CompilerIntrinsicsLib/CompilerIntrinsicsLib.inf
  DevicePathLib|MdePkg/Library/UefiDevicePathLib/UefiDevicePathLib.inf
  FileHandleLib|MdePkg/Library/UefiFileHandleLib/UefiFileHandleLib.inf
  # UefiShellLib consumes HiiLib + SortLib (transitive deps of ShellPkg's
  # library instance; same mapping set as advmemtest's DSC).
  HiiLib|MdeModulePkg/Library/UefiHiiLib/UefiHiiLib.inf
  UefiHiiServicesLib|MdeModulePkg/Library/UefiHiiServicesLib/UefiHiiServicesLib.inf
  SortLib|MdeModulePkg/Library/BaseSortLib/BaseSortLib.inf
  ShellLib|ShellPkg/Library/UefiShellLib/UefiShellLib.inf

[Components]
  WuziQiPkg/Application/WuziQi/WuziQi.inf

[BuildOptions]
  MSFT:*_*_*_CC_FLAGS = /wd4100 /wd4189

# _gPcd_FixedAtBuild_* constants are baked at build time; value overrides must
# live here. The MdePkg.dec default PcdDebugPropertyMask=0 gates off
# DebugPrintEnabled()/DebugAssertEnabled() at every DEBUG()/ASSERT() call site
# in DebugLib.h, silently killing the serial log (and the APP_VERSION banner
# the QEMU version assertion depends on). 0x03 = ASSERT_ENABLED | PRINT_ENABLED.
[PcdsFixedAtBuild]
  gEfiMdePkgTokenSpaceGuid.PcdDebugPropertyMask|0x03
  gEfiMdePkgTokenSpaceGuid.PcdMaximumAsciiStringLength|1000000
  gEfiMdePkgTokenSpaceGuid.PcdMaximumUnicodeStringLength|1000000
  gEfiMdePkgTokenSpaceGuid.PcdDebugClearMemoryValue|0xAF
  # Backstop for the _DEBUG_PRINT macro path: DebugLib.h gates every DEBUG()
  # on DebugPrintLevelEnabled() against this PCD, so 0xFFFFFFFF lets all
  # levels through the first gate. Real filtering happens one layer down in
  # BaseDebugLibSerialPort via GetDebugPrintErrorLevel() from our
  # FixedDebugPrintErrorLevelLib, which hard-wires ERROR|INIT|WARN|LOAD|INFO.
  gEfiMdePkgTokenSpaceGuid.PcdFixedDebugPrintErrorLevel|0xFFFFFFFF