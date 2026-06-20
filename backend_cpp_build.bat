@echo off
echo === CPU Backend Build (C++) ===
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if %ERRORLEVEL% neq 0 (
    call "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" >nul 2>&1
)
cd /d "%~dp0"

echo Compiling backend_cpp.exe...
cl.exe /nologo /EHsc /std:c++17 /Fe:backend_cpp.exe ^
    backend_cpp.cpp ^
    /I voice_cpp\sherpa_onnx\include ^
    voice_cpp\sherpa_onnx\lib\sherpa-onnx-c-api.lib ^
    winhttp.lib ws2_32.lib

if %ERRORLEVEL% equ 0 (
    echo.
    echo === Build SUCCESS ===
    echo.
    echo To run:
    echo   backend_cpp.exe
    echo.
    echo Required files alongside:
    echo   backend_cpp.exe
    echo   voice_cpp\sherpa_onnx\lib\onnxruntime.dll
    echo   voice_cpp\sherpa_onnx\lib\sherpa-onnx-c-api.dll
    echo   models\sherpa-onnx-paraformer-zh-2024-03-09\*
    echo   models\sherpa-onnx-punct-ct-transformer-zh-en-vocab272727-2024-04-12\*
) else (
    echo BUILD FAILED
)
pause
