"""backend_paraformer.py - SeACo-Paraformer GPU with hotwords & punctuation"""
import sys, os, json, wave, tempfile, time, re, threading
DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(DIR, "site-packages"))
os.environ["MODELSCOPE_CACHE"] = os.path.join(DIR, "models")

from http.server import HTTPServer, BaseHTTPRequestHandler
from socketserver import ThreadingMixIn

class ThreadedHTTPServer(ThreadingMixIn, HTTPServer):
    daemon_threads = True

_model = None
_punct = None
_hotwords = ""
_lock = threading.Lock()

def load_hotwords():
    """Read hotwords from hotwords.txt, skip comments and CORRECTIONS section."""
    global _hotwords
    hw_path = os.path.join(DIR, "hotwords.txt")
    words = []
    if not os.path.exists(hw_path):
        print("[Hotwords] hotwords.txt not found, skip", flush=True)
        return
    in_corrections = False
    with open(hw_path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#=CORRECTIONS"):
                if line.startswith("#=CORRECTIONS"):
                    in_corrections = True
                continue
            if in_corrections:
                continue  # skip correction pairs, will be handled by LLM polish later
            if line.startswith("#"):
                continue
            words.append(line)
    _hotwords = " ".join(words)
    print(f"[Hotwords] Loaded {len(words)} hotwords: {_hotwords[:120]}...", flush=True)

def get_model():
    global _model
    if _model is None:
        with _lock:
            if _model is None:
                from funasr import AutoModel
                print("[Init] Loading SeACo-Paraformer (paraformer-zh)...", flush=True)
                _model = AutoModel(
                    model="paraformer-zh",
                    device="cuda:0",
                    disable_pbar=True, disable_update=True,
                )
                print("[Init] Model loaded OK", flush=True)
                # Load punctuation model
                global _punct
                print("[Init] Loading punctuation model...", flush=True)
                _punct = AutoModel(
                    model="iic/punc_ct-transformer_zh-cn-common-vocab272727-pytorch",
                    device="cuda:0",
                    disable_pbar=True, disable_update=True,
                )
                print("[Init] Punctuation model loaded OK", flush=True)
    return _model

def _parse(body, boundary):
    """RFC 2046 multipart parser. Safe for binary audio data."""
    parts = {}
    marker = b"--" + boundary
    
    # Split on boundary markers
    chunks = body.split(marker)
    # chunks[0] = preamble (empty), chunks[1:] = parts delimited by --boundary
    
    for chunk in chunks[1:]:
        # Closing delimiter: --boundary--
        if chunk.startswith(b"--"):
            break
        
        # Strip leading \r\n after the boundary marker
        if chunk.startswith(b"\r\n"):
            chunk = chunk[2:]
        
        # Find header/body separator
        pos = chunk.find(b"\r\n\r\n")
        if pos < 0:
            continue
        
        hdr = chunk[:pos].decode("utf-8", "ignore")
        data = chunk[pos + 4:]
        
        # Strip trailing \r\n that belongs to MIME framing
        if data.endswith(b"\r\n"):
            data = data[:-2]
        
        m = re.search(r'name="([^"]+)"', hdr)
        if m:
            parts[m.group(1)] = data
    
    return parts

class H(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args): pass
    def do_GET(self):
        if self.path == "/health":
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            self.wfile.write(b'{"status":"ok","model":"SeACo-Paraformer"}')

    def do_POST(self):
        if self.path != "/v1/recognize":
            self.send_response(404); self.end_headers(); return
        ct = self.headers.get("Content-Type","")
        if "multipart" not in ct:
            self.send_response(400); self.end_headers()
            self.wfile.write(b'{"error":"multipart"}'); return
        boundary = ct.split("boundary=")[-1].strip().strip('"')
        if boundary.startswith("--"): boundary = boundary[2:]
        body = self.rfile.read(int(self.headers.get("Content-Length",0)))
        pcm = _parse(body, boundary.encode()).get("audio", b"")
        if not pcm:
            self.send_response(400); self.end_headers()
            self.wfile.write(b'{"text":"","error":"empty"}'); return
        tmp = None
        try:
            tmp = tempfile.NamedTemporaryFile(suffix=".wav", delete=False)
            wf = wave.open(tmp.name, "wb")
            wf.setnchannels(1); wf.setsampwidth(2); wf.setframerate(16000)
            wf.writeframes(pcm); wf.close(); tmp.close()
            t0 = time.time()
            gen_kwargs = {"input": tmp.name}
            global _hotwords
            if _hotwords:
                gen_kwargs["hotword"] = _hotwords
            results = get_model().generate(**gen_kwargs)
            elapsed = (time.time()-t0)*1000
            text = ""
            if results and len(results) > 0:
                r = results[0]
                text = r.text if hasattr(r,'text') else (r.get("text","") if isinstance(r,dict) else str(r))
            # Add punctuation
            global _punct
            if text and _punct:
                pr = _punct.generate(input=text)
                if pr and len(pr) > 0:
                    pt = pr[0].get("text","") if isinstance(pr[0], dict) else (pr[0].text if hasattr(pr[0],'text') else "")
                    if pt: text = pt
            print(f"[ASR] {len(pcm)/32:.1f}s → \"{text}\" ({elapsed:.0f}ms)", flush=True)
            self.send_response(200)
            self.send_header("Content-Type","application/json")
            self.end_headers()
            self.wfile.write(json.dumps({"text":text,"elapsed_ms":round(elapsed)},ensure_ascii=False).encode())
        except:
            import traceback; traceback.print_exc()
            self.send_response(500); self.end_headers()
            self.wfile.write(b'{"text":"","error":"exception"}')
        finally:
            if tmp and os.path.exists(tmp.name): os.unlink(tmp.name)

if __name__ == "__main__":
    import argparse
    p = argparse.ArgumentParser()
    p.add_argument("--port", type=int, default=8765)
    p.add_argument("--host", default="127.0.0.1")
    p.add_argument("--polish", action="store_true", default=False, help="Enable LLM polish after ASR (requires LLM backend on port 8766)")
    args = p.parse_args()
    print(f"[SeACo-Paraformer GPU] {args.host}:{args.port} | polish={'on' if args.polish else 'off'}", flush=True)
    load_hotwords()
    get_model()
    server = ThreadedHTTPServer((args.host, args.port), H)
    print("[SeACo-Paraformer GPU] Ready.", flush=True)
    try: server.serve_forever()
    except KeyboardInterrupt: print("\nShutting down", flush=True)
