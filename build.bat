@echo off
setlocal
cd /d "%~dp0"

where cmake >nul 2>nul
if not errorlevel 1 goto :cmake

where cl >nul 2>nul
if not errorlevel 1 goto :msvc

where g++ >nul 2>nul
if not errorlevel 1 goto :gcc

echo [ERROR] No C++ build tool was found.
echo Install CMake with Visual Studio Build Tools, or put cl/g++ on PATH.
exit /b 1

:cmake
cmake -S "%~dp0." -B "%~dp0build" -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1
cmake --build "%~dp0build" --config Release
if errorlevel 1 exit /b 1

if not exist "%~dp0release" mkdir "%~dp0release"
if exist "%~dp0build\Release\GameValueHelper.exe" copy /y "%~dp0build\Release\GameValueHelper.exe" "%~dp0release\GameValueHelper.exe" >nul
if exist "%~dp0build\GameValueHelper.exe" copy /y "%~dp0build\GameValueHelper.exe" "%~dp0release\GameValueHelper.exe" >nul

echo.
echo Build finished: %~dp0release\GameValueHelper.exe
exit /b 0

:msvc
if not exist "%~dp0build" mkdir "%~dp0build"
if not exist "%~dp0release" mkdir "%~dp0release"
cl /nologo /std:c++17 /O2 /Ob2 /GL /Gy /Gw /GF /MT /EHsc /utf-8 ^
   /DNDEBUG /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX ^
   /Fo:"%~dp0build\\" ^
   "%~dp0main.cpp" ^
   /Fe:"%~dp0release\GameValueHelper.exe" ^
   /link /SUBSYSTEM:WINDOWS /INCREMENTAL:NO /OPT:REF /OPT:ICF /LTCG ^
   comctl32.lib psapi.lib shell32.lib user32.lib gdi32.lib
if errorlevel 1 exit /b 1
echo.
echo Build finished: %~dp0release\GameValueHelper.exe
exit /b 0

:gcc
if not exist "%~dp0build" mkdir "%~dp0build"
if not exist "%~dp0release" mkdir "%~dp0release"
g++ -std=c++17 -O3 -s ^
    -static -static-libgcc -static-libstdc++ ^
    -municode -mwindows ^
    -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX ^
    -Wall -Wextra ^
    -ffunction-sections -fdata-sections ^
    -Wl,--gc-sections ^
    "%~dp0main.cpp" ^
    -o "%~dp0release\GameValueHelper.exe" ^
    -lcomctl32 -lpsapi -lshell32 -luser32 -lgdi32
if errorlevel 1 exit /b 1
echo.
echo Build finished: %~dp0release\GameValueHelper.exe
exit /b 0
