@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0\.."

echo ============================================================
echo   Tiny VS v1.2.0 - Inno Setup Installer Builder
echo ============================================================

if not exist "dist\tinyvs.exe" (
    echo [1/2] dist\tinyvs.exe not found. Building Tiny VS first...
    call build.bat
    if errorlevel 1 exit /b 1
) else (
    echo [1/2] Found dist\tinyvs.exe
)

set "ISCC_EXE="
where iscc >nul 2>nul
if not errorlevel 1 (
    set "ISCC_EXE=iscc"
)

if not defined ISCC_EXE (
    for %%P in (
        "%ProgramFiles(x86)%\Inno Setup 7\ISCC.exe"
        "%ProgramFiles%\Inno Setup 7\ISCC.exe"
        "%LOCALAPPDATA%\Programs\Inno Setup 7\ISCC.exe"
        "%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
        "%ProgramFiles%\Inno Setup 6\ISCC.exe"
        "%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"
        "%USERPROFILE%\scoop\apps\inno-setup\current\ISCC.exe"
    ) do (
        if exist "%%~P" (
            set "ISCC_EXE=%%~P"
            goto :found_iscc
        )
    )
)

:found_iscc
if not defined ISCC_EXE (
    echo [ERROR] Could not find ISCC.exe ^(Inno Setup 6 or 7^).
    echo.
    echo You can either:
    echo   1. Open installer\tinyvs_inno7.iss directly in Inno Setup Compiler GUI and press Ctrl+F9
    echo   2. Or install Inno Setup from https://jrsoftware.org/isdl.php and re-run this script.
    exit /b 1
)

echo [2/2] Compiling installer\tinyvs_inno7.iss using: %ISCC_EXE%
"%ISCC_EXE%" "installer\tinyvs_inno7.iss"
if errorlevel 1 (
    echo [ERROR] Inno Setup compilation failed.
    exit /b 1
)

echo.
for %%F in ("installer\Output\TinyVS-Setup-1.2.0.exe") do echo [SUCCESS] Built %%~fF ^(Size: %%~zF bytes^)
exit /b 0
