"""
cpu_backend.py - Lightweight CPU ASR backend (sherpa-onnx)
Uses Paraformer-Large ONNX, no heavy Python deps (no PyTorch, no FunASR).
Deps: pip install sherpa-onnx

POST /v1/recognize  →  {"text": "..."}
GET  /health         →  {"status":"ok"}
"""

import sys, os, wave, tempfile, time, json, re, threading
from http.server import HTTPServer, BaseHTTPRequestHandler
from socketserver import ThreadingMixIn

DIR = os.path.dirname(os.path.abspath(__file__))

class ThreadedHTTPServer(ThreadingMixIn, HTTPServer):
    daemon_threads = True

_model = None
_punct = None
_lock = threading.Lock()

def get_model():
    global _model
    if _model is None:
        with _lock:
            if _model is None:
                import sherpa_onnx
                model_dir = os.path.join(DIR, "models", "sherpa-onnx-paraformer-zh-2024-03-09")
                if not os.path.exists(model_dir):
                    print("[Init] Downloading Paraformer-Large ONNX (217MB)...", flush=True)
                    import tarfile, urllib.request
                    os.makedirs(os.path.dirname(model_dir), exist_ok=True)
                    url = "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/sherpa-onnx-paraformer-zh-2024-03-09.tar.bz2"
                    tarball = os.path.join(DIR, "paraformer_cpu.tar.bz2")
                    try:
                        proxy = os.environ.get("HTTPS_PROXY","") or os.environ.get("https_proxy","")
                        if proxy:
                            urllib.request.install_opener(
                                urllib.request.build_opener(urllib.request.ProxyHandler({"https":proxy}), urllib.request.HTTPHandler))
                        urllib.request.urlretrieve(url, tarball)
                        with tarfile.open(tarball, "r:bz2") as tf:
                            tf.extractall(path=os.path.join(DIR, "models"))
                        os.unlink(tarball)
                    except Exception as e:
                        print(f"[Init] Download failed: {e}", flush=True)

                if not os.path.exists(model_dir):
                    print("[Init] ERROR: model not found at", model_dir, flush=True)
                    return None

                _model = sherpa_onnx.OfflineRecognizer.from_paraformer(
                    paraformer=os.path.join(model_dir, "model.int8.onnx"),
                    tokens=os.path.join(model_dir, "tokens.txt"),
                    num_threads=2,
                )
                print("[Init] ASR model loaded OK", flush=True)

                # Load punctuation model
                punct_dir = os.path.join(DIR, "models", "sherpa-onnx-punct-ct-transformer-zh-en-vocab272727-2024-04-12")
                if not os.path.exists(punct_dir):
                    print("[Init] Downloading punctuation model...", flush=True)
                    os.makedirs(os.path.dirname(punct_dir), exist_ok=True)
                    import tarfile, urllib.request
                    url = "https://github.com/k2-fsa/sherpa-onnx/releases/download/punctuation-models/sherpa-onnx-punct-ct-transformer-zh-en-vocab272727-2024-04-12.tar.bz2"
                    tarball = os.path.join(DIR, "punct.tar.bz2")
                    try:
                        urllib.request.urlretrieve(url, tarball)
                        with tarfile.open(tarball, "r:bz2") as tf:
                            tf.extractall(path=os.path.dirname(punct_dir))
                        os.unlink(tarball)
                    except Exception as e:
                        print(f"[Init] Punctuation download failed: {e}", flush=True)

                global _punct
                if os.path.exists(punct_dir):
                    punct_model = os.path.join(punct_dir, "model.onnx")
                    punct_tokens = os.path.join(punct_dir, "tokens.txt")
                    if os.path.exists(punct_model):
                        punct_config = sherpa_onnx.OfflinePunctuationConfig(
                            model=sherpa_onnx.OfflinePunctuationModelConfig(
                                ct_transformer=punct_model,
                                num_threads=2,
                                provider="cpu",
                            ),
                        )
                        _punct = sherpa_onnx.OfflinePunctuation(punct_config)
                        print("[Init] Punctuation model loaded OK", flush=True)

                print("[Init] Model loaded OK", flush=True)
    return _model


class ASRHandler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args): pass

    def do_GET(self):
        if self.path == "/health":
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            self.wfile.write(json.dumps({"status":"ok","model":"Paraformer-Large-CPU"}).encode())

    def do_POST(self):
        if self.path != "/v1/recognize":
            self.send_response(404); self.end_headers(); return

        ct = self.headers.get("Content-Type", "")
        if "multipart/form-data" not in ct:
            self.send_response(400); self.end_headers()
            self.wfile.write(b'{"error":"multipart required"}'); return

        boundary = ct.split("boundary=")[-1].strip().strip('"')
        if boundary.startswith("--"): boundary = boundary[2:]
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        parts = self._parse(body, boundary.encode())
        pcm = parts.get("audio", b"")

        if not pcm:
            self.send_response(400); self.end_headers()
            self.wfile.write(b'{"text":"","error":"empty"}'); return

        tmp = None
        try:
            t0 = time.time()
            model = get_model()
            if model is None:
                self.send_response(503); self.end_headers()
                self.wfile.write(b'{"error":"model not loaded"}'); return

            # Convert int16 PCM to float32 waveform
            import struct
            nsamples = len(pcm) // 2
            waveform = [struct.unpack_from('<h', pcm, i*2)[0] / 32768.0 for i in range(nsamples)]

            stream = model.create_stream()
            stream.accept_waveform(16000, waveform)
            model.decode_stream(stream)
            text = stream.result.text or ""

            # Add punctuation
            global _punct
            if text and _punct:
                punct_result = _punct.add_punctuation(text)
                if punct_result:
                    text = punct_result

            elapsed = (time.time() - t0) * 1000

            print(f"[ASR] {len(pcm)/32:.1f}s → \"{text}\" ({elapsed:.0f}ms)", flush=True)

            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            self.wfile.write(json.dumps({"text": text, "elapsed_ms": round(elapsed)}, ensure_ascii=False).encode())
        except Exception as e:
            import traceback; traceback.print_exc()
            self.send_response(500); self.end_headers()
            self.wfile.write(json.dumps({"text":"","error":str(e)}).encode())
        finally:
            if tmp and os.path.exists(tmp.name):
                os.unlink(tmp.name)

    def _parse(self, body, boundary):
        """RFC 2046 multipart parser. Safe for binary audio data."""
        parts = {}
        marker = b"--" + boundary
        
        chunks = body.split(marker)
        
        for chunk in chunks[1:]:
            if chunk.startswith(b"--"):
                break
            
            if chunk.startswith(b"\r\n"):
                chunk = chunk[2:]
            
            pos = chunk.find(b"\r\n\r\n")
            if pos < 0:
                continue
            
            hdr = chunk[:pos].decode("utf-8", "ignore")
            data = chunk[pos + 4:]
            
            if data.endswith(b"\r\n"):
                data = data[:-2]
            
            m = re.search(r'name="([^"]+)"', hdr)
            if m:
                parts[m.group(1)] = data
        
        return parts


def main():
    import argparse
    p = argparse.ArgumentParser()
    p.add_argument("--port", type=int, default=8765)
    p.add_argument("--host", default="127.0.0.1")
    args = p.parse_args()

    print(f"[CPU Backend] {args.host}:{args.port}", flush=True)
    print("[CPU Backend] Pre-loading sherpa-onnx model...", flush=True)
    get_model()
    server = ThreadedHTTPServer((args.host, args.port), ASRHandler)
    print("[CPU Backend] Ready.", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n[CPU Backend] Shutting down", flush=True)
        server.shutdown()

if __name__ == "__main__":
    main()
