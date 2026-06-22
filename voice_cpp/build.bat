@echo off
echo === Voice IME Build ===
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if %ERRORLEVEL% neq 0 (
    call "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" >nul 2>&1
)
cd /d "%~dp0"

echo Compiling...
cl.exe /nologo /EHsc /std:c++17 /LD /Fe:voice_ime.dll ^
    /I sherpa_onnx\include ^
    dllmain.cpp voice_ime.cpp audio.cpp asr.cpp log.cpp config.cpp sv.cpp hybrid_asr.cpp ^
    sherpa_onnx\lib\sherpa-onnx-c-api.lib ^
    winhttp.lib ole32.lib oleaut32.lib uuid.lib advapi32.lib user32.lib shell32.lib shlwapi.lib ^
    /link /DEF:voice_ime.def

if %ERRORLEVEL% equ 0 (
    echo.
    echo === Build SUCCESS ===
    echo DLL -- voice_ime.dll
    echo.
    echo To register, run as Administrator:
    echo   regsvr32 voice_ime.dll
    echo.
    echo Required files to deploy together:
    echo   voice_ime.dll
    echo   voice_config.json (with hybrid_url)
    echo   hotwords.txt
) else (
    echo BUILD FAILED - see errors above
)
