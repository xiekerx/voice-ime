@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0"

echo === VoiceIME Versioned Deploy ===

:: Read current version
set /p VER=<version.txt
echo Current version: %VER%

:: Step 1: Copy build output to versioned DLL
set DLL_DIR=E:\qwen_version\voice_cpp
set SRC=%DLL_DIR%\voice_ime.dll
set DST=%DLL_DIR%\voice_ime_v%VER%.dll

if not exist "%SRC%" (
    echo ERROR: %SRC% not found. Run build.bat first.
    pause
    exit /b 1
)

echo Step 1: Copy to voice_ime_v%VER%.dll...
copy /y "%SRC%" "%DST%" >nul
if %ERRORLEVEL% neq 0 (
    echo ERROR: Copy failed.
    pause
    exit /b 1
)

:: Step 2: Unregister all old versions (non-destructively, skip if locked)
echo Step 2: Unregister old versions...
for %%f in ("%DLL_DIR%\voice_ime_v*.dll") do (
    set fname=%%~nxf
    if not "!fname!"=="voice_ime_v%VER%.dll" (
        C:\Windows\System32\regsvr32 /u /s "%%f" 2>nul
        echo   Unregistered: !fname!
    )
)

:: Also try unregistering the non-versioned one
C:\Windows\System32\regsvr32 /u /s "%SRC%" 2>nul

:: Step 3: Register the new versioned DLL
echo Step 3: Register voice_ime_v%VER%.dll...
C:\Windows\System32\regsvr32 /s "%DST%"
if %ERRORLEVEL% neq 0 (
    echo WARNING: Registration returned error. Trying with full regsvr32...
    C:\Windows\System32\regsvr32 "%DST%"
)

:: Step 4: Create cleanup script for next reboot
echo Step 4: Schedule old version cleanup on next reboot...
(
echo @echo off
echo echo Cleaning up old VoiceIME DLLs...
for %%f in ("%DLL_DIR%\voice_ime_v*.dll") do (
    set fname=%%~nxf
    if not "!fname!"=="voice_ime_v%VER%.dll" (
        echo del /f /q "%DLL_DIR%\!fname!" 2^>nul
    )
)
echo del /f /q "%%~dp0cleanup_next_boot.bat" 2^>nul
) > "%DLL_DIR%\cleanup_next_boot.bat"

:: Schedule cleanup on next login
reg add "HKCU\Software\Microsoft\Windows\CurrentVersion\RunOnce" /v "VoiceIMECleanup" /t REG_SZ /d "cmd /c \"%DLL_DIR%\cleanup_next_boot.bat\"" /f >nul 2>&1

:: Step 5: Increment version for next build
set /a NEXT_VER=%VER%+1
echo !NEXT_VER!>version.txt

echo.
echo === DEPLOY SUCCESS ===
echo Version %VER% deployed as: voice_ime_v%VER%.dll
echo Old DLLs will be cleaned on next reboot.
echo.
echo Now use Win+Space to switch to VoiceIME.
echo.
pause
