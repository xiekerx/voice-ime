@echo off
echo === VoiceIME Admin Installer v3 ===
echo This cleans HKLM stale keys and registers latest DLL

cd /d "E:\qwen_version\voice_cpp"

:: Find latest versioned DLL
set "LATEST="
for /f "delims=" %%f in ('dir /b /o-d voice_ime_v*.dll 2^>nul') do (
    set "LATEST=%%f"
    goto :got_latest
)
:got_latest
if "%LATEST%"=="" (
    echo ERROR: No voice_ime_v*.dll found. Build first.
    pause
    exit /b 1
)
echo Latest DLL: %LATEST%

echo.
echo [1/6] Kill input processes...
taskkill /f /im ctfmon.exe >nul 2>&1
taskkill /f /im TextInputHost.exe >nul 2>&1
taskkill /f /im TabTip.exe >nul 2>&1
timeout /t 2 /nobreak >nul
echo   Processes killed.

echo [2/6] Delete ALL stale CLSID keys (HKLM + HKCU)...
reg delete "HKLM\SOFTWARE\Classes\CLSID\{A1B2C3D4-E5F6-7890-ABCD-EF1234567890}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\Classes\CLSID\{A1B2C3D4-E5F6-8890-ABCD-EF1234567890}" /f >nul 2>&1
reg delete "HKCU\Software\Classes\CLSID\{A1B2C3D4-E5F6-7890-ABCD-EF1234567890}" /f >nul 2>&1
reg delete "HKCU\Software\Classes\CLSID\{A1B2C3D4-E5F6-8890-ABCD-EF1234567890}" /f >nul 2>&1
echo   Old CLSID keys cleaned.

echo [3/6] Register CLSID + DLL: %LATEST%...

:: Write CLSID directly via registry (regsvr32 admin context has DLL loading issues)
set CLSID={A1B2C3D4-E5F6-8890-ABCD-EF1234567890}
set TIP={B2C3D4E5-F6A7-8901-BCDE-F12345678901}
set PROFILE={C3D4E5F6-A7B8-9012-CDEF-123456789012}

reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%" /ve /d "Voice IME" /f >nul
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%\InprocServer32" /ve /d "%CD%\%LATEST%" /f >nul
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%\InprocServer32" /v ThreadingModel /d "Apartment" /f >nul
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%\Profiles\%TIP%" /f /ve >nul
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%\Implemented Categories\{34745C63-B2F0-4784-8B67-5E12C8701A31}" /f /ve >nul

:: Now try regsvr32 for COM registration (AddLanguageProfile etc.)
regsvr32 /s "%CD%\%LATEST%"
echo   regsvr32 exit code: %ERRORLEVEL% (COM ops may fail, CLSID done via registry)

echo [4/6] Write CTF TIP keys...
reg add "HKCU\Software\Microsoft\CTF\TIP\{B2C3D4E5-F6A7-8901-BCDE-F12345678901}" /v Enable /t REG_DWORD /d 1 /f >nul
reg add "HKCU\Software\Microsoft\CTF\TIP\{B2C3D4E5-F6A7-8901-BCDE-F12345678901}" /v CLSID /t REG_SZ /d "{A1B2C3D4-E5F6-8890-ABCD-EF1234567890}" /f >nul
reg add "HKCU\Software\Microsoft\CTF\TIP\{B2C3D4E5-F6A7-8901-BCDE-F12345678901}" /v Description /t REG_SZ /d "Voice IME" /f >nul
reg add "HKCU\Software\Microsoft\CTF\TIP\{B2C3D4E5-F6A7-8901-BCDE-F12345678901}\LanguageProfile\0804\{C3D4E5F6-A7B8-9012-CDEF-123456789012}" /v Enable /t REG_DWORD /d 1 /f >nul
reg add "HKCU\Software\Microsoft\CTF\TIP\{B2C3D4E5-F6A7-8901-BCDE-F12345678901}\LanguageProfile\0804\{C3D4E5F6-A7B8-9012-CDEF-123456789012}" /v Description /t REG_SZ /d "Voice IME" /f >nul
echo   Done.

echo [5/6] Add to language list...
powershell -NoProfile -ExecutionPolicy Bypass -File "%CD%\add_tip.ps1"

echo [6/6] Start ctfmon...
start ctfmon.exe
echo   ctfmon started.

echo.
echo === DONE ===
echo Currently loaded: %LATEST%
echo Check Win+Space for Voice IME.
pause
