# VoiceIME - C++ 语音输入法

基于 sherpa-onnx + WASAPI 的 TSF 语音输入法，切到输入法后说话即可出字。

## 安装

```
右键管理员 → install_admin.bat
```

Win+Space 切到「语音输入」，打开任意文本输入框说话。

## 卸载

```
右键管理员 → uninstall.bat
```

## 设置

所有参数在 `voice_config.json`：

```json
{
    "vad_threshold": 200,      // 开始录音的 RMS 阈值 (50-500)
    "silence_ms": 1500,        // 静音多久断句 (毫秒)
    "hotwords_file": "..\\hotwords.txt",  // 热词文件路径
    "hotwords_score": 3.0,     // 热词加权分 (1-10)
    "speaker_model": "",       // 声纹模型路径 (留空=关闭)
    "speaker_enroll": false,   // true=下一句话注册声纹
    "speaker_threshold": 0.5   // 声纹匹配置信度 (0-1)
}
```

改配置后切走再切回输入法生效，不用重启。

## 热词

编辑 `E:\qwen_version\hotwords.txt`，一行一个词：

```
Python
CUDA
深度学习
```

切走再切回输入法生效。热词会提高这些词的识别率。

## 声纹 (需下载模型)

1. 下载 sherpa-onnx 声纹模型 (如 `nemo_en_speakerverification_speakernet.onnx`) 放到 `models/` 下
2. 配置 `speaker_model: "models\\speaker.onnx"`
3. 设 `speaker_enroll: true`，说一句话，自动注册
4. 之后只会响应你的声音，他人说话自动忽略
5. 想关闭：`speaker_model` 留空或删 `voiceprint.dat`

## 录音回放

`voice_logs\continuous\YYYY-MM-DD\` 下有每次识别的 wav 录音。

同目录下有 `YYYY-MM-DD.md` 转写日志，格式：

```
[22:30:15] path\223015.wav | 现在测试一下。 | 记事本
```

## 开发

- 编译：`build.bat` (需 VS2022)
- 部署：`deploy.bat` 然后 `install_admin.bat` (管理员)
- 调试日志：`voice_ime_debug.log`
- 音频捕获：WASAPI 共享模式，16kHz mono 16-bit PCM
- ASR：sherpa-onnx Paraformer + CT-Transformer 标点
- 文字输出：PostMessage(WM_CHAR) 直投目标窗口

## 移植到其他电脑

打包以下文件到一个文件夹：

```
voice_ime_v28.dll
onnxruntime.dll
sherpa-onnx-c-api.dll
voice_config.json
hotwords.txt
models/    (asr.onnx, punct.onnx, tokens.txt)
install_admin.bat
uninstall.bat
```

目标电脑右键管理员运行 `install_admin.bat` 即可使用。
