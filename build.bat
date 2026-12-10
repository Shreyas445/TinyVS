@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0"

echo ============================================================
echo   Tiny VS - Ultra-Lightweight Native Code Editor Builder
echo ============================================================

:: Auto-locate g++ if not already in PATH
where g++ >nul 2>nul
if errorlevel 1 (
    for %%D in (
        "C:\msys64\ucrt64\bin"
        "C:\msys64\mingw64\bin"
        "C:\mingw64\bin"
        "C:\MinGW\bin"
        "C:\TDM-GCC-64\bin"
        "C:\w64devkit\bin"
        "%USERPROFILE%\scoop\apps\gcc\current\bin"
        "%LOCALAPPDATA%\Programs\mingw64\bin"
    ) do (
        if exist "%%~D\g++.exe" (
            set "PATH=%%~D;!PATH!"
            echo [Toolchain] Found g++ in %%~D
            goto :found_gcc
        )
    )
    echo [ERROR] Could not find g++.exe in PATH or standard MinGW locations.
    echo Please ensure your g++ bin folder is added to PATH and re-run build.bat.
    exit /b 1
)
:found_gcc

if not exist "build" mkdir "build"
if not exist "dist" mkdir "dist"

:: Check if Tiny VS is currently running (locks dist\tinyvs.exe on Windows)
if exist "dist\tinyvs.exe" (
    del /f /q "dist\tinyvs.exe" >nul 2>nul
    if exist "dist\tinyvs.exe" (
        echo [ERROR] dist\tinyvs.exe is currently running and locked by Windows.
        echo Please close Tiny VS first, then re-run .\build.bat.
        exit /b 1
    )
)

echo [1/4] Generating transparent Retro CRT TV icon (resources\tinyvs.ico)...
g++ -std=c++17 -O2 tools\gen_tv_icon.cpp -o build\gen_tv_icon.exe
if not errorlevel 1 (
    build\gen_tv_icon.exe resources\tinyvs.ico
)
if not exist "resources\tinyvs.ico" (
    echo [ERROR] resources\tinyvs.ico could not be generated.
    exit /b 1
)

set "RES_OBJ="
where windres >nul 2>nul
if not errorlevel 1 (
    echo [2/4] Compiling Windows PE resources and High-DPI manifest...
    windres -I resources resources\tinyvs.rc -O coff -o build\tinyvs_res.o
    if not errorlevel 1 set "RES_OBJ=build\tinyvs_res.o"
) else (
    echo [2/4] windres not found. Using the built-in window icon.
)

echo [3/4] Compiling Tiny VS with g++ (Size + Speed optimized)...
set "CXXFLAGS=-std=c++17 -Os -ffunction-sections -fdata-sections -Wall -Wextra -Wno-unused-parameter -DUNICODE -D_UNICODE"
set "LDFLAGS=-mwindows -static -static-libgcc -static-libstdc++ -Wl,--gc-sections -s"
set "LIBS=-lgdi32 -luser32 -lcomdlg32 -lshell32 -lole32 -luuid -ldwmapi"

g++ %CXXFLAGS% ^
    src\main.cpp ^
    src\icons.cpp ^
    src\renderer.cpp ^
    src\platform_win32.cpp ^
    src\piecetree.cpp ^
    src\syntax.cpp ^
    src\workspace.cpp ^
    src\terminal.cpp ^
    src\agent.cpp ^
    src\cli_agent.cpp ^
    src\extensions.cpp ^
    src\workbench.cpp ^
    %RES_OBJ% ^
    -o dist\tinyvs.exe ^
    %LDFLAGS% %LIBS%

if errorlevel 1 (
    echo [Fallback] Retrying link without full -static in case pthread/winhttp is dynamic-only...
    g++ %CXXFLAGS% ^
        src\main.cpp ^
        src\icons.cpp ^
        src\renderer.cpp ^
        src\platform_win32.cpp ^
        src\piecetree.cpp ^
        src\syntax.cpp ^
        src\workspace.cpp ^
        src\terminal.cpp ^
        src\agent.cpp ^
        src\cli_agent.cpp ^
        src\extensions.cpp ^
        src\workbench.cpp ^
        %RES_OBJ% ^
        -o dist\tinyvs.exe ^
        -mwindows -static-libgcc -static-libstdc++ -Wl,--gc-sections -s %LIBS%
    if errorlevel 1 (
        echo [ERROR] Compilation failed.
        exit /b 1
    )
)

echo [4/4] Creating CLI launcher (dist\tvs.cmd)...
(
    echo @echo off
    echo start "" "%%~dp0tinyvs.exe" %%*
) > dist\tvs.cmd

for %%F in ("dist\tinyvs.exe") do echo [SUCCESS] Built dist\tinyvs.exe (Size: %%~zF bytes)!
echo Run: dist\tinyvs.exe
exit /b 0
