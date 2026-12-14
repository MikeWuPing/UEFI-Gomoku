@echo off
setlocal
set MSVCVER=14.29.30133
set MSSDK=10.0.22621.0
set VCDIR=C:\Program Files (x86)\Microsoft Visual Studio\2019\Professional\VC
set KDIR=C:\Program Files (x86)\Windows Kits\10
set PATH=%VCDIR%\Tools\MSVC\%MSVCVER%\bin\Hostx64\x64;%PATH%
set INCLUDE=%VCDIR%\Tools\MSVC\%MSVCVER%\include;%KDIR%\Include\%MSSDK%\ucrt;%KDIR%\Include\%MSSDK%\um;%KDIR%\Include\%MSSDK%\shared
set LIB=%VCDIR%\Tools\MSVC\%MSVCVER%\lib\x64;%KDIR%\Lib\%MSSDK%\ucrt\x64;%KDIR%\Lib\%MSSDK%\um\x64
cd /d D:\Work\Code\BIOS_wuziqi
if not exist build mkdir build
cl /nologo /W3 /std:c11 /I WuziQiPkg\Application\WuziQi WuziQiPkg\Application\WuziQi\Game.c tests\test_game.c /Fe:build\test_game.exe
if errorlevel 1 exit /b 1
cl /nologo /W3 /std:c11 /I WuziQiPkg\Application\WuziQi WuziQiPkg\Application\WuziQi\Game.c WuziQiPkg\Application\WuziQi\Ai.c tests\test_ai.c /Fe:build\test_ai.exe
exit /b %errorlevel%