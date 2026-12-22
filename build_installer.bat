@echo off
setlocal EnableExtensions EnableDelayedExpansion
chcp 65001 >nul

set "ROOT_DIR=%~dp0"
if "%ROOT_DIR:~-1%"=="\" set "ROOT_DIR=%ROOT_DIR:~0,-1%"

set "SKIP_BUILD=0"
set "NO_PAUSE=0"
for %%A in (%*) do (
    if /i "%%~A"=="--skip-build" set "SKIP_BUILD=1"
    if /i "%%~A"=="--no-pause"   set "NO_PAUSE=1"
)

echo ============================================================================
echo  Camera-Screen - Windows Installer Builder (CMake + Inno Setup 6)
echo ============================================================================
echo.

if "%SKIP_BUILD%"=="0" (
    where cmake >nul 2>&1
    if errorlevel 1 (
        echo [INFO] CMake not found in PATH; checking for an existing Camera-Screen.exe...
    ) else (
        echo [1/2] Building Camera-Screen ^(Release^)...
        if exist "%ROOT_DIR%\build\CMakeCache.txt" (
            cmake --build "%ROOT_DIR%\build" --config Release -j
            if errorlevel 1 (
                echo [ERROR] Build failed.
                goto :fail
            )
        ) else (
            where ninja >nul 2>&1
            set "HAS_NINJA=!errorlevel!"
            where g++ >nul 2>&1
            set "HAS_GPP=!errorlevel!"
            if "!HAS_NINJA!"=="0" if "!HAS_GPP!"=="0" (
                cmake -S "%ROOT_DIR%" -B "%ROOT_DIR%\build" -G Ninja -DCMAKE_BUILD_TYPE=Release
                if errorlevel 1 goto :build_err
                cmake --build "%ROOT_DIR%\build" -j
                if errorlevel 1 goto :build_err
            ) else (
                cmake -S "%ROOT_DIR%" -B "%ROOT_DIR%\build" -A x64
                if errorlevel 1 goto :build_err
                cmake --build "%ROOT_DIR%\build" --config Release -j
                if errorlevel 1 goto :build_err
            )
        )
    )
) else (
    echo [1/2] Skipping CMake build ^(--skip-build^).
)

set "BUILD_DIR="
if exist "%ROOT_DIR%\build-msvc\Release\Camera-Screen.exe" set "BUILD_DIR=%ROOT_DIR%\build-msvc\Release"
if not defined BUILD_DIR if exist "%ROOT_DIR%\build\Release\Camera-Screen.exe" set "BUILD_DIR=%ROOT_DIR%\build\Release"
if not defined BUILD_DIR if exist "%ROOT_DIR%\build\Camera-Screen.exe" set "BUILD_DIR=%ROOT_DIR%\build"

if not defined BUILD_DIR (
    echo [ERROR] Camera-Screen.exe not found in build\, build\Release\, or build-msvc\Release\.
    echo         Build the Release target first with CMake.
    goto :fail
)
echo [OK] Found binary: "%BUILD_DIR%\Camera-Screen.exe"
echo.

echo [2/2] Locating Inno Setup 6 ^(ISCC.exe^)...
set "ISCC="
for /f "delims=" %%I in ('where ISCC.exe 2^>nul') do (
    if not defined ISCC set "ISCC=%%I"
)
if not defined ISCC if exist "%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe" set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not defined ISCC if exist "%ProgramFiles%\Inno Setup 6\ISCC.exe" set "ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not defined ISCC if exist "%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe" set "ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"

if not defined ISCC (
    echo [ERROR] Inno Setup 6 ^(ISCC.exe^) was not found.
    echo         Install it with: winget install JRSoftware.InnoSetup
    echo         Or download from: https://jrsoftware.org/isdl.php
    goto :fail
)

echo [OK] Using compiler: "%ISCC%"
echo.

"%ISCC%" "/DBuildDir=%BUILD_DIR%" "%ROOT_DIR%\installer\Camera-Screen.iss"
if errorlevel 1 (
    echo [ERROR] Inno Setup compilation failed.
    goto :fail
)

echo.
echo ============================================================================
echo  SUCCESS! Installer created in:
echo    "%ROOT_DIR%\dist\Camera-Screen-Setup-1.1.0-win64.exe"
echo ============================================================================
call :maybe_pause
exit /b 0

:build_err
echo [ERROR] CMake configure/build failed.

:fail
call :maybe_pause
exit /b 1

:maybe_pause
if "%NO_PAUSE%"=="1" exit /b 0
set "_CMD=%cmdcmdline:"=%"
if /i not "%_CMD%"=="%_CMD:/c =%" (
    if not "%cmdcmdline%"=="%cmdcmdline:""=%" pause
)
exit /b 0
