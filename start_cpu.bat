@echo off
chcp 65001 >nul
echo ===================================
echo   Paraformer CPU Backend (sherpa-onnx)
echo ===================================
set HTTPS_PROXY=http://127.0.0.1:1080
C:\Users\xieke\AppData\Local\Programs\Python\Python312\python.exe E:\qwen_version\backend_cpu.py
pause
