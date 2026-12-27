"""Host unit and mock integration tests for kingkong-11-phone-agent (#118)."""

from __future__ import annotations

import base64
import hashlib
import json
import math
import os
from pathlib import Path
import py_compile
import socket
import struct
import subprocess
import tempfile
import threading
import time
import unittest

REPO_ROOT = Path(__file__).resolve().parents[3]
DEV_DIR = REPO_ROOT / "Documentation" / "kingkong-11"
DAEMON_PATH = DEV_DIR / "kingkong-11-phone-agent"
LIB_PATH = DEV_DIR / "kingkong-11-phone-agent-lib.mjs"
MM_HELPER_PATH = DEV_DIR / "kingkong-11-phone-agent-mm"
UNIT_PATH = DEV_DIR / "kingkong-11-phone-agent.service"
ENV_EXAMPLE_PATH = DEV_DIR / "kingkong-11-phone-agent.env.example"


def _ws_accept_key(client_key: str) -> str:
    magic = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
    digest = hashlib.sha1((client_key + magic).encode("ascii")).digest()
    return base64.b64encode(digest).decode("ascii")


def _ws_send_text(conn: socket.socket, text: str) -> None:
    payload = text.encode("utf-8")
    n = len(payload)
    if n < 126:
        hdr = bytes([0x81, n])
    elif n < 65536:
        hdr = struct.pack("!BBH", 0x81, 126, n)
    else:
        hdr = struct.pack("!BBQ", 0x81, 127, n)
    conn.sendall(hdr + payload)


def _ws_recv_frame(conn: socket.socket) -> tuple[int, bytes] | None:
    def read_exact(k: int) -> bytes | None:
        buf = bytearray()
        while len(buf) < k:
            chunk = conn.recv(k - len(buf))
            if not chunk:
                return None
            buf.extend(chunk)
        return bytes(buf)

    hdr = read_exact(2)
    if hdr is None:
        return None
    opcode = hdr[0] & 0x0F
    masked = bool(hdr[1] & 0x80)
    length = hdr[1] & 0x7F
    if length == 126:
        ext = read_exact(2)
        if ext is None:
            return None
        (length,) = struct.unpack("!H", ext)
    elif length == 127:
        ext = read_exact(8)
        if ext is None:
            return None
        (length,) = struct.unpack("!Q", ext)
    mask = read_exact(4) if masked else b""
    if masked and mask is None:
        return None
    data = read_exact(length)
    if data is None:
        return None
    if masked:
        data = bytes(b ^ mask[i % 4] for i, b in enumerate(data))
    return opcode, data


class _MockGeminiServer:
    """Minimal stdlib RFC6455 mock for Gemini Live BidiGenerateContent."""

    def __init__(self) -> None:
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(2)
        self.port = self.sock.getsockname()[1]
        self.received: list[dict] = []
        self.setup_event = threading.Event()
        self.greeting_event = threading.Event()
        self.tool_reply_event = threading.Event()
        self.req_path = ""
        self._stop = False
        self._thread = threading.Thread(target=self._serve, daemon=True)
        self._thread.start()

    def _serve(self) -> None:
        self.sock.settimeout(0.5)
        while not self._stop:
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            conn.settimeout(5.0)
            try:
                req = b""
                while b"\r\n\r\n" not in req:
                    chunk = conn.recv(4096)
                    if not chunk:
                        return
                    req += chunk
                req_text = req.decode("latin1")
                self.req_path = req_text.splitlines()[0].split(" ")[1]
                key = ""
                for ln in req_text.splitlines():
                    if ln.lower().startswith("sec-websocket-key:"):
                        key = ln.split(":", 1)[1].strip()
                resp = (
                    "HTTP/1.1 101 Switching Protocols\r\n"
                    "Upgrade: websocket\r\n"
                    "Connection: Upgrade\r\n"
                    f"Sec-WebSocket-Accept: {_ws_accept_key(key)}\r\n\r\n"
                )
                conn.sendall(resp.encode("ascii"))

                while not self._stop:
                    frame = _ws_recv_frame(conn)
                    if frame is None:
                        break
                    opcode, data = frame
                    if opcode == 0x8:
                        break
                    if opcode == 0x9:
                        conn.sendall(bytes([0x8A, len(data)]) + data)
                        continue
                    if opcode != 0x1:
                        continue
                    msg = json.loads(data.decode("utf-8"))
                    self.received.append(msg)
                    if "setup" in msg:
                        self.setup_event.set()
                        _ws_send_text(conn, json.dumps({"setupComplete": {}}))
                    elif "clientContent" in msg:
                        self.greeting_event.set()
                        # Emit a 24 kHz PCM tone chunk + toolCall for ask_openclaw.
                        pcm24 = bytearray()
                        for i in range(480):
                            pcm24 += struct.pack(
                                "<h", int(8000 * math.sin(2 * math.pi * 440 * i / 24000))
                            )
                        _ws_send_text(
                            conn,
                            json.dumps(
                                {
                                    "serverContent": {
                                        "modelTurn": {
                                            "parts": [
                                                {
                                                    "inlineData": {
                                                        "mimeType": "audio/pcm;rate=24000",
                                                        "data": base64.b64encode(pcm24).decode("ascii"),
                                                    }
                                                }
                                            ]
                                        }
                                    }
                                }
                            ),
                        )
                        _ws_send_text(
                            conn,
                            json.dumps(
                                {
                                    "toolCall": {
                                        "functionCalls": [
                                            {
                                                "id": "tc-1",
                                                "name": "ask_openclaw",
                                                "args": {"message": "status check"},
                                            }
                                        ]
                                    }
                                }
                            ),
                        )
                    elif "toolResponse" in msg:
                        self.tool_reply_event.set()
                        _ws_send_text(
                            conn,
                            json.dumps(
                                {
                                    "serverContent": {"interrupted": True},
                                    "toolCall": {
                                        "functionCalls": [
                                            {
                                                "id": "tc-2",
                                                "name": "hangup_call",
                                                "args": {"reason": "test_done"},
                                            }
                                        ]
                                    },
                                }
                            ),
                        )
            except (OSError, json.JSONDecodeError):
                pass
            finally:
                try:
                    conn.close()
                except OSError:
                    pass

    def close(self) -> None:
        self._stop = True
        try:
            self.sock.close()
        except OSError:
            pass
        self._thread.join(timeout=2.0)


class TestKingKong11PhoneAgent(unittest.TestCase):
    def test_lib_unit_checks(self) -> None:
        script = f"""
import assert from "node:assert/strict";
import {{
  GEMINI_INPUT_RATE,
  PcmRingBuffer,
  StreamingResampler,
  buildGeminiSetupMessage,
  buildRealtimeAudioChunk,
  buildWsUrlWithKey,
  computePcmStats,
  extractOpenClawReplyText,
  isAllowlisted,
  monoToStereoLeBuffer,
  normalizePhoneNumber,
  parseAllowlist,
  parseGeminiServerMessage,
  resamplePcm16,
  validateConfig,
}} from {json.dumps(str(LIB_PATH))};

// Phone normalization & strict allowlist
assert.equal(normalizePhoneNumber("+49 (151) 1234-5678"), "+4915112345678");
assert.equal(normalizePhoneNumber("0049 151 12345678"), "+4915112345678");
assert.equal(normalizePhoneNumber("unknown"), "");
assert.equal(normalizePhoneNumber("anonymous"), "");
assert.equal(normalizePhoneNumber("123"), "");

const allow = parseAllowlist("+49 151 12345678, invalid, +4915112345678");
assert.deepEqual(allow, ["+4915112345678"]);
assert.equal(isAllowlisted("+4915112345678", allow, "49"), true);
assert.equal(isAllowlisted("004915112345678", allow, "49"), true);
assert.equal(isAllowlisted("4915112345678", allow, "49"), true);
assert.equal(isAllowlisted("015112345678", allow, "49"), true);
assert.equal(isAllowlisted("+4915112345679", allow, "49"), false);
assert.equal(isAllowlisted("12345678", allow, "49"), false);
assert.equal(isAllowlisted("", allow, "49"), false);
assert.equal(isAllowlisted("private", allow, "49"), false);
assert.equal(isAllowlisted("+4915112345678", [], "49"), false);

// Goertzel helper for resampler quality check
function goertzel(samples, rate, freq) {{
  const n = samples.length;
  const k = Math.round((n * freq) / rate);
  const w = (2 * Math.PI * k) / n;
  const c = 2 * Math.cos(w);
  let s1 = 0, s2 = 0;
  for (let i = 0; i < n; i++) {{
    const s0 = samples[i] + c * s1 - s2;
    s2 = s1;
    s1 = s0;
  }}
  return (2 / n) * Math.sqrt(Math.max(0, s1 * s1 + s2 * s2 - c * s1 * s2));
}}

function sine(rate, freq, count, amp = 10000) {{
  const out = new Int16Array(count);
  for (let i = 0; i < count; i++) {{
    out[i] = Math.round(amp * Math.sin((2 * Math.PI * freq * i) / rate));
  }}
  return out;
}}

// Streaming 24k -> 16k keeps 1kHz passband amplitude cleanly
const rs24to16 = new StreamingResampler(24000, 16000);
const src24 = sine(24000, 1000, 24000);
const chunks = [];
for (let i = 0; i < src24.length; i += 480) {{
  chunks.push(rs24to16.process(src24.subarray(i, i + 480)));
}}
const total16 = chunks.reduce((a, b) => a + b.length, 0);
const out16 = new Int16Array(total16);
let off = 0;
for (const c of chunks) {{ out16.set(c, off); off += c.length; }}
assert.ok(Math.abs(out16.length - 16000) < 100, "unexpected len " + out16.length);
const mid16 = out16.subarray(2000, 14000);
assert.ok(goertzel(mid16, 16000, 1000) > 8500, "24k->16k passband low");
assert.ok(goertzel(mid16, 16000, 2000) < 150, "24k->16k harmonic high");

// 16k -> 8k anti-alias filter suppresses 6kHz stopband strongly
const hi = sine(16000, 6000, 16000);
const down8 = resamplePcm16(hi, 16000, 8000);
const mid8 = down8.subarray(1000, 7000);
assert.ok(goertzel(mid8, 8000, 2000) < 500, "6kHz aliased too strongly to 2kHz");

// 8k -> 16k upsampling keeps 1kHz cleanly
const up16 = resamplePcm16(sine(8000, 1000, 8000), 8000, 16000);
assert.ok(goertzel(up16.subarray(1000, 15000), 16000, 1000) > 8000, "8k->16k passband low");

// PcmRingBuffer wrap, overflow, pad, instant clear (barge-in)
const rb = new PcmRingBuffer(4);
rb.push(new Int16Array([1, 2, 3, 4, 5]));
assert.equal(rb.length, 4);
assert.equal(rb.droppedSamples, 1);
const dst = new Int16Array(6);
assert.equal(rb.readInto(dst), 4);
assert.deepEqual(Array.from(dst), [2, 3, 4, 5, 0, 0]);
rb.push(new Int16Array([9, 8]));
rb.clear();
assert.equal(rb.length, 0);

// Stereo conversion & stats
const st = monoToStereoLeBuffer(new Int16Array([100, -200]));
assert.equal(st.length, 8);
assert.equal(st.readInt16LE(0), 100);
assert.equal(st.readInt16LE(2), 100);
assert.equal(st.readInt16LE(4), -200);
assert.equal(st.readInt16LE(6), -200);
const stats = computePcmStats(new Int16Array([0, 300, -400, 0]));
assert.equal(stats.peak, 400);
assert.equal(stats.nonzero, 2);

// Config validation (loud errors on missing key/allowlist/insecure URL/bad rate)
assert.equal(validateConfig({{}}).ok, false);
assert.ok(validateConfig({{}}).errors.some((e) => e.includes("GEMINI_API_KEY")));
assert.ok(validateConfig({{}}).errors.some((e) => e.includes("PHONE_AGENT_ALLOWLIST")));
assert.equal(
  validateConfig({{
    GEMINI_API_KEY: "test-key",
    PHONE_AGENT_ALLOWLIST: "+4915112345678",
    GEMINI_LIVE_WS_URL: "ws://example.com/insecure",
  }}).ok,
  false
);
assert.equal(
  validateConfig({{
    GEMINI_API_KEY: "test-key",
    PHONE_AGENT_ALLOWLIST: "+4915112345678",
    GEMINI_LIVE_WS_URL: "ws://127.0.0.1:9999/ws",
    PHONE_AGENT_MODEM_RATE: "16000",
  }}).ok,
  true
);
assert.equal(
  validateConfig({{
    GEMINI_API_KEY: "test-key",
    PHONE_AGENT_ALLOWLIST: "+4915112345678",
    PHONE_AGENT_MODEM_RATE: "44100",
  }}).ok,
  false
);

// Gemini setup, realtime audio chunk, server parser & WS URL key injection
const cfg = validateConfig({{
  GEMINI_API_KEY: "k-123",
  PHONE_AGENT_ALLOWLIST: "+4915112345678",
}}).config;
const setup = buildGeminiSetupMessage(cfg, "identity test");
assert.deepEqual(setup.setup.generationConfig.responseModalities, ["AUDIO"]);
assert.equal(setup.setup.tools[0].functionDeclarations.length, 2);
assert.equal(buildWsUrlWithKey("wss://example.org/ws", "k-123"), "wss://example.org/ws?key=k-123");
const rt = buildRealtimeAudioChunk(new Int16Array([1, -2]));
assert.equal(rt.realtimeInput.audio.mimeType, `audio/pcm;rate=${{GEMINI_INPUT_RATE}}`);
const parsed = parseGeminiServerMessage({{
  setupComplete: {{}},
  serverContent: {{
    interrupted: true,
    outputTranscription: {{ text: "hello" }},
    modelTurn: {{
      parts: [{{
        inlineData: {{
          mimeType: "audio/pcm;rate=24000",
          data: Buffer.from([1, 0, 255, 255]).toString("base64"),
        }},
      }}],
    }},
  }},
  toolCall: {{ functionCalls: [{{ id: "1", name: "ask_openclaw", args: {{ message: "hi" }} }}] }},
  toolCallCancellation: {{ ids: ["2"] }},
}});
assert.equal(parsed.setupComplete, true);
assert.equal(parsed.interrupted, true);
assert.equal(parsed.outputTranscript, "hello");
assert.equal(parsed.audioChunks[0].sampleRate, 24000);
assert.deepEqual(Array.from(parsed.audioChunks[0].samples), [1, -1]);
assert.equal(parsed.toolCalls[0].name, "ask_openclaw");
assert.deepEqual(parsed.toolCallCancellationIds, ["2"]);

// OpenClaw reply extraction
assert.equal(extractOpenClawReplyText(JSON.stringify({{ payloads: [{{ text: "done" }}] }})), "done");
assert.equal(extractOpenClawReplyText(JSON.stringify({{ result: {{ payloads: [{{ text: "ok" }}] }} }})), "ok");
assert.equal(extractOpenClawReplyText("plain reply"), "plain reply");
console.log("LIB_OK");
"""
        res = subprocess.run(
            ["/usr/bin/node", "--input-type=module", "-e", script],
            text=True,
            capture_output=True,
        )
        self.assertEqual(res.returncode, 0, f"stderr:\n{res.stderr}\nstdout:\n{res.stdout}")
        self.assertEqual(res.stdout.strip(), "LIB_OK")

    def test_missing_config_fails_loudly_with_ex_config(self) -> None:
        env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin")}
        res = subprocess.run(
            ["/usr/bin/node", str(DAEMON_PATH)],
            env=env,
            text=True,
            capture_output=True,
            timeout=5,
        )
        self.assertEqual(res.returncode, 78)
        self.assertIn("GEMINI_API_KEY", res.stderr)
        self.assertIn("PHONE_AGENT_ALLOWLIST", res.stderr)

    def test_mm_helper_compiles_and_no_number_logging(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfile = str(Path(td) / "mm.pyc")
            py_compile.compile(str(MM_HELPER_PATH), cfile=cfile, doraise=True)
        src = MM_HELPER_PATH.read_text(encoding="utf-8")
        # Ensure stderr logger never mentions number.
        for ln in src.splitlines():
            if "log_err(" in ln:
                self.assertNotIn("number", ln.lower())

    def test_systemd_unit_and_no_secrets_in_repo_files(self) -> None:
        unit = UNIT_PATH.read_text(encoding="utf-8")
        self.assertIn("RestartPreventExitStatus=78", unit)
        self.assertIn("StartLimitBurst=5", unit)
        self.assertIn("EnvironmentFile=-/etc/kingkong-11-phone-agent/env", unit)
        self.assertIn("ExecStart=/usr/bin/node /usr/local/sbin/kingkong-11-phone-agent", unit)
        example = ENV_EXAMPLE_PATH.read_text(encoding="utf-8")
        self.assertIn("GEMINI_API_KEY=\n", example)
        self.assertIn("PHONE_AGENT_ALLOWLIST=\n", example)

    def test_end_to_end_mock_call_flow(self) -> None:
        mock_ws = _MockGeminiServer()
        try:
            with tempfile.TemporaryDirectory() as td:
                td_path = Path(td)
                mm_log = td_path / "mm.log"
                oc_log = td_path / "oc.log"
                ctl_sock = td_path / "ctl.sock"

                fake_mm = td_path / "fake-mm"
                fake_mm.write_text(
                    f"""#!/usr/bin/env python3
import json, sys, threading, time

log_path = {str(mm_log)!r}
def record(obj):
    with open(log_path, "a", encoding="utf-8") as f:
        f.write(json.dumps(obj) + "\\n")

def emit(obj):
    sys.stdout.write(json.dumps(obj) + "\\n")
    sys.stdout.flush()

def reader():
    for raw in sys.stdin:
        cmd = json.loads(raw)
        record(cmd)
        emit({{"event": "reply", "id": cmd["id"], "ok": True}})
        if cmd["cmd"] == "accept":
            time.sleep(0.05)
            emit({{"event": "call_state", "path": cmd["path"], "old_state": 3, "state": 4, "state_reason": 0, "direction": 1, "number": "+4915112345678"}})
        elif cmd["cmd"] == "hangup":
            emit({{"event": "call_state", "path": cmd["path"], "old_state": 4, "state": 7, "state_reason": 4, "direction": 1}})

threading.Thread(target=reader, daemon=True).start()
emit({{"event": "mm_ready"}})
time.sleep(0.1)
# Non-allowlisted caller must be ignored
emit({{"event": "call_added", "path": "/Call/99", "state": 3, "state_reason": 0, "direction": 1, "number": "+4916099999999"}})
time.sleep(0.15)
# Allowlisted caller must be accepted
emit({{"event": "call_added", "path": "/Call/1", "state": 3, "state_reason": 0, "direction": 1, "number": "+4915112345678"}})
time.sleep(5.0)
""",
                    encoding="utf-8",
                )
                fake_mm.chmod(0o755)

                fake_oc = td_path / "fake-oc"
                fake_oc.write_text(
                    f"""#!/usr/bin/env python3
import json, sys
with open({str(oc_log)!r}, "a", encoding="utf-8") as f:
    f.write(json.dumps(sys.argv[1:]) + "\\n")
print(json.dumps({{"payloads": [{{"text": "All systems nominal on kingkong-11."}}]}}))
""",
                    encoding="utf-8",
                )
                fake_oc.chmod(0o755)

                secret = "dummy-secret-token-xyz"
                owner_num = "+4915112345678"
                env = {
                    "PATH": os.environ.get("PATH", "/usr/bin:/bin"),
                    "GEMINI_API_KEY": secret,
                    "GEMINI_LIVE_WS_URL": f"ws://127.0.0.1:{mock_ws.port}/ws",
                    "PHONE_AGENT_ALLOWLIST": owner_num,
                    "PHONE_AGENT_MM_HELPER": str(fake_mm),
                    "PHONE_AGENT_CTL_SOCK": str(ctl_sock),
                    "PHONE_AGENT_NO_ALSA": "1",
                    "OPENCLAW_CMD_OVERRIDE": str(fake_oc),
                    "OPENCLAW_WORKSPACE": str(td_path),
                }
                proc = subprocess.Popen(
                    ["/usr/bin/node", str(DAEMON_PATH)],
                    env=env,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                )
                try:
                    self.assertTrue(mock_ws.setup_event.wait(5.0), "setup not received")
                    self.assertTrue(mock_ws.greeting_event.wait(5.0), "greeting not received")
                    self.assertTrue(mock_ws.tool_reply_event.wait(5.0), "toolResponse not received")

                    # Wait briefly for hangup drain + call termination
                    deadline = time.monotonic() + 4.0
                    cmds = []
                    while time.monotonic() < deadline:
                        if mm_log.exists():
                            cmds = [
                                json.loads(ln)
                                for ln in mm_log.read_text(encoding="utf-8").splitlines()
                                if ln.strip()
                            ]
                            if any(c["cmd"] == "hangup" for c in cmds):
                                break
                        time.sleep(0.05)

                    # Privacy check on ctl.sock status
                    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                    s.settimeout(2.0)
                    s.connect(str(ctl_sock))
                    s.sendall(b'{"cmd":"status"}\n')
                    status = json.loads(s.recv(4096).decode("utf-8"))
                    s.close()
                    self.assertTrue(status["ok"])
                    self.assertEqual(status["calls_answered"], 1)
                    self.assertEqual(status["calls_ignored"], 1)
                    self.assertNotIn(owner_num, json.dumps(status))
                    self.assertNotIn(secret, json.dumps(status))

                    # Verify non-allowlisted /Call/99 was NEVER accepted
                    accept_paths = [c["path"] for c in cmds if c["cmd"] == "accept"]
                    hangup_paths = [c["path"] for c in cmds if c["cmd"] == "hangup"]
                    self.assertEqual(accept_paths, ["/Call/1"])
                    self.assertEqual(hangup_paths, ["/Call/1"])

                    # Verify OpenClaw was invoked with session key and message
                    oc_args = json.loads(oc_log.read_text(encoding="utf-8").splitlines()[0])
                    self.assertIn("agent:main:phone", oc_args)
                    self.assertIn("status check", oc_args)

                    # Verify toolResponse carried OpenClaw result
                    tr = next(m for m in mock_ws.received if "toolResponse" in m)
                    self.assertEqual(
                        tr["toolResponse"]["functionResponses"][0]["response"]["result"],
                        "All systems nominal on kingkong-11.",
                    )
                    # Verify secret was sent in WS query string
                    self.assertIn(f"key={secret}", mock_ws.req_path)
                finally:
                    proc.terminate()
                    _, stderr = proc.communicate(timeout=5)
                    # Privacy invariant: stderr must never leak secret or phone numbers.
                    self.assertNotIn(secret, stderr)
                    self.assertNotIn(owner_num, stderr)
                    self.assertNotIn("+4916099999999", stderr)
                    self.assertIn("incoming call ignored (not allowlisted)", stderr)
                    self.assertIn("barge-in:", stderr)
        finally:
            mock_ws.close()


if __name__ == "__main__":
    unittest.main()
