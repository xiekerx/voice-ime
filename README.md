# Voice IME - 离线语音输入法

C++ 前端采集音频 + Python/C++ 多后端 ASR，完全离线。

## 架构

```
C++ IME (voice_cpp/)         后端 (选其一)
┌─────────────────┐        ┌──────────────────────┐
│ 音频采集 + VAD   │  HTTP  │ SenseVoice GPU        │
│ 声纹验证         │ ─────> │ Paraformer GPU        │
│ 网络转发         │  8765  │ Qwen3 GPU             │
│                 │        │ Paraformer CPU Python  │
└─────────────────┘        │ Paraformer CPU C++ ⭐  │
                           └──────────────────────┘
```

## 后端选型

| 启动脚本 | 模型 | 标点 | 速度 | 资源 | 依赖 |
|---|---|---|---|---|---|
| `start_gpu_sensevoice.bat` | SenseVoice-Small | ✅ | <100ms | GPU 500MB | FunASR |
| `start_gpu_paraformer.bat` | Paraformer-Large | ✅ | ~1s | GPU 800MB | FunASR |
| `start_gpu_qwen3.bat` | Qwen3-ASR 0.6B | ✅ | 600ms | GPU 4GB | qwen_asr |
| `start_cpu.bat` | Paraformer-Large | ✅ | 1-2s | CPU 700MB | sherpa-onnx |
| `start_cpp.bat` | Paraformer-Large | ✅ | 1-2s | CPU 600MB | 无 ⭐ |

## 快速开始

### 1. 安装前端 IME
以管理员运行 `voice_cpp/install_admin.bat`

### 2. 选一个后端启动
推荐：双击 `start_gpu_sensevoice.bat`（最轻量：双击 `start_cpp.bat`）

### 3. 切换到 Voice IME 说话

## 下载模型

GPU 后端首次运行自动下载。CPU 后端需手动下载模型放到 `models/` 目录：

- [Paraformer-Large ONNX](https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/sherpa-onnx-paraformer-zh-2024-03-09.tar.bz2)
- [CT-Transformer 标点](https://github.com/k2-fsa/sherpa-onnx/releases/download/punctuation-models/sherpa-onnx-punct-ct-transformer-zh-en-vocab272727-2024-04-12.tar.bz2)
- [3D-Speaker 声纹](https://github.com/k2-fsa/sherpa-onnx/releases/download/speaker-models/sherpa-onnx-speaker-campplus-zh-3dspeaker-16k.tar.bz2)

C++ 后端还需 `onnxruntime.dll` 和 `sherpa-onnx-c-api.dll`（放在根目录）。

## Python 环境

```
pip install sherpa-onnx        # CPU 后端
pip install funasr torch       # GPU 后端（SenseVoice/Paraformer）
```
