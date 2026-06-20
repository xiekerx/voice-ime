@echo off
echo =============================================
echo   VoiceIME Complete Uninstaller
echo   Run as Administrator
echo =============================================
cd /d "E:\qwen_version\voice_cpp"

echo.
echo [1/5] Kill ctfmon...
taskkill /f /im ctfmon.exe >nul 2>&1
taskkill /f /im TextInputHost.exe >nul 2>&1
timeout /t 2 /nobreak >nul

echo [2/5] Unregister all DLLs...
for %%f in (voice_ime_v*.dll voice_ime.dll) do (
    if exist "%%f" (
        C:\Windows\System32\regsvr32 /u /s "%%f" >nul 2>&1
        echo   Unregistered: %%f
    )
)

echo [3/5] Clean registry...
set CLSID_OLD={A1B2C3D4-E5F6-7890-ABCD-EF1234567890}
set CLSID_NEW={A1B2C3D4-E5F6-8890-ABCD-EF1234567890}
set TIP={B2C3D4E5-F6A7-8901-BCDE-F12345678901}
set PROF={C3D4E5F6-A7B8-9012-CDEF-123456789012}

for %%G in (%CLSID_OLD% %CLSID_NEW%) do (
    reg delete "HKLM\SOFTWARE\Classes\CLSID\%%G" /f >nul 2>&1
    reg delete "HKCU\Software\Classes\CLSID\%%G" /f >nul 2>&1
)
reg delete "HKCU\Software\Microsoft\CTF\TIP\%TIP%" /f >nul 2>&1
reg delete "HKCU\Software\Microsoft\Windows\CurrentVersion\RunOnce" /v VoiceIMECleanup /f >nul 2>&1
echo   Registry cleaned.

echo [4/5] Remove from language list...
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$l=Get-WinUserLanguageList; $toRemove=@(); $l[0].InputMethodTips ^| %%{ if($_ -match '%CLSID_NEW%' -or $_ -match '%CLSID_OLD%'){$toRemove+=$_}}; $toRemove ^| %%{$l[0].InputMethodTips.Remove($_)}; Set-WinUserLanguageList $l -Force; Write-Output 'Removed from language list'"

echo [5/5] Delete files...
del /f /q voice_ime*.dll 2>nul
del /f /q voice_ime*.lib 2>nul
del /f /q voice_ime*.exp 2>nul
del /f /q cleanup_next_boot.bat 2>nul
del /f /q voice_ime_debug.log 2>nul
echo   Files deleted.

echo.
echo =============================================
echo   Uninstall complete.
echo   VoiceIME has been removed from your system.
echo =============================================
start ctfmon.exe
pause
