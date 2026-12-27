# Cubot KingKong 11 · Local SIM/MD1 AI Phone Agent (`#118`)

Real-time voice bridge connecting incoming cellular calls on the on-device SIM/MD1 modem (`ModemManager1` + `kingkong-11-speech` + MT6855 AFE digital crossbar) directly to Gemini Live over WebSocket, delegating device/tool/memory requests to the local OpenClaw agent.

No Twilio, Telnyx, Plivo, or external telephony provider. No kernel change or boot-image flash required.

## Components

| File | Installed path | Role |
|---|---|---|
| [`kingkong-11-phone-agent`](kingkong-11-phone-agent) | `/usr/local/sbin/kingkong-11-phone-agent` | Node.js `v24` daemon: allowlist gating, speech/mixer orchestration, `arecord`/`aplay` 20 ms full-duplex pump, Gemini Live WebSocket client, barge-in, OpenClaw tool bridge, Unix control socket (`/run/kingkong-11-phone-agent/ctl.sock`, `0600`) |
| [`kingkong-11-phone-agent-lib.mjs`](kingkong-11-phone-agent-lib.mjs) | `/usr/local/sbin/kingkong-11-phone-agent-lib.mjs` | Pure helpers: strict E.164/national allowlist matcher, Blackman-windowed FIR streaming PCM16 resampler (`8/16/24 kHz`), circular playback ring buffer, Gemini Live setup/parser, config validator |
| [`kingkong-11-phone-agent-mm`](kingkong-11-phone-agent-mm) | `/usr/local/sbin/kingkong-11-phone-agent-mm` | Python 3 `gi.repository.Gio` event-driven `ModemManager1.Modem.Voice` / `Call` D-Bus helper (JSONL IPC; never logs phone numbers to stderr) |
| [`kingkong-11-phone-agent.service`](kingkong-11-phone-agent.service) | `/etc/systemd/system/kingkong-11-phone-agent.service` | systemd unit (`RestartPreventExitStatus=78`, `StartLimitBurst=5`, `EnvironmentFile=-/etc/kingkong-11-phone-agent/env`) |
| [`kingkong-11-phone-agent.env.example`](kingkong-11-phone-agent.env.example) | `/etc/kingkong-11-phone-agent/env.example` | Secret-free configuration template |

## Digital Audio Path (Measured, Zero Kernel Change)

During an active allowlisted call (while `kingkong-11-speech` holds `Hostless_Speech` `hw:0,5` open to clock `PCM 2`), the bridge saves the existing mixer state, switches `kingkong-11-speech` to `route=none`, mutes the physical microphone, and opens pure digital full-duplex PCM:

- **Caller → Agent (uplink):** `MD1_TO_AFE` → `PCM 2 Capture` → `UL_MONO_1_CH1 PCM_2_CAP_CH1=on` → `Capture_Mono_1` (`hw:0,10`, `S16_LE`, `1ch`, `16 kHz` or `8 kHz`) → resampled to `16 kHz` → Gemini Live `realtimeInput.audio`.
- **Agent → Caller (downlink):** Gemini Live `serverContent` (`24 kHz` PCM16) → FIR-resampled to modem rate (`16 kHz` or `8 kHz`) → circular ring buffer (cleared instantly on `serverContent.interrupted` for barge-in) → continuous 20 ms stereo pump (silence when idle) → `DL2` (`hw:0,1`, `--buffer-time=80000 --period-time=20000`, `PCM_2_PB_CH1 ADDA_UL_CH1=off`, `PCM_2_PB_CH1 DL2_CH1=on`) → `AFE_TO_MD1`.

On hangup, `SIGTERM`, or WS error, the bridge stops `arecord`/`aplay`, restores all saved mixer controls, and restores `kingkong-11-speech` `route=rcv`.

Measured non-call full-duplex isolation on `KINGKONG_11` (`7.3.8-g207d2909935a`, 2026-12-27):

- `MD1 1000 Hz` tone → `Capture_Mono_1` (`hw:0,10`): `m1k=14060.8`, `m2k=6.6`, `rms=13031.2`.
- `DL2` (`hw:0,1`) `1500 Hz` sine (mic muted) → `MD1 md_rx`: `rms=13407.9`, `peak=27554`, `nz=320/320`; idle floor `2.4`; `xruns=0/0`.
- Simultaneous full-duplex (`1000 Hz` MD1 tone + `1500 Hz` DL2 sine): `MONO1` `m1k=14127.9` vs `m1.5k=8.1`; `MD1_RX` `rms=11290.5`, `peak=23138`.
- Continuous 20 ms paced `DL2` pump (`--buffer-time=80000 --period-time=20000`):
  - `16000 Hz`: `rms=2.3 → 13240.1 → 278.8`, `pb_err=''`, `xruns=0/0`.
  - `8000 Hz`: `rms=2.3 → 9360.2 → 1492.8`, `pb_err=''`, `xruns=0/0`.

## OpenClaw Integration & Privacy

- Gemini Live declares two function tools: `ask_openclaw(message)` and `hangup_call(reason)`.
- `ask_openclaw` invokes the local OpenClaw agent as `user` via `/sbin/runuser` (`--agent main --session-key agent:main:phone --json`), sharing the device's `main` agent, workspace, tools, and memory.
- Incoming calls are matched against `PHONE_AGENT_ALLOWLIST` (strict E.164 / `defaultCountryCode` matching; empty/unknown/private caller IDs are always rejected; spaces inside numbers are tolerated without splitting).
- Neither API keys, WebSocket query parameters, nor raw phone numbers are ever logged to journald, stdout, stderr, or `ctl.sock` `status`.

## Configuration & Service Operation

```sh
sudo cp /etc/kingkong-11-phone-agent/env.example /etc/kingkong-11-phone-agent/env
sudo chmod 0600 /etc/kingkong-11-phone-agent/env
# Edit /etc/kingkong-11-phone-agent/env to set GEMINI_API_KEY and PHONE_AGENT_ALLOWLIST
sudo systemctl enable --now kingkong-11-phone-agent.service
```

When `GEMINI_API_KEY` or `PHONE_AGENT_ALLOWLIST` is missing/invalid, the daemon logs the exact configuration error and exits with `78` (`EX_CONFIG`). `RestartPreventExitStatus=78` prevents restart loops or reboot loops while keeping the failure visible in `systemctl status` and `journalctl -u kingkong-11-phone-agent`.

## Status & Remaining Live Acceptance

- ✅ Unit and mock end-to-end integration tests: `Documentation/kingkong-11/tests/test_kingkong_11_phone_agent.py` + `test_kingkong_11_speech.py` (`10/10 OK`).
- ✅ Non-call digital full-duplex `Capture_Mono_1` + `DL2` audio isolation verified (`xruns=0/0`, `16 kHz` & `8 kHz`).
- ✅ Real `ModemManager1` D-Bus helper probe (`mm_ready`, `ping`, `list`) and systemd `EX_CONFIG=78` loud-failure check (`NRestarts=0`) verified.
- ✅ Real `openclaw agent --agent main --session-key agent:main:phone --json` invocation via `/sbin/runuser -u user` verified (`status="ok"`, `5585 ms`, `result.payloads[0].text == "PHONE_BRIDGE_OK"`).
- ⚪ Owner live incoming call acceptance pending (`GEMINI_API_KEY` + `PHONE_AGENT_ALLOWLIST` in `/etc/kingkong-11-phone-agent/env`, 30 s two-way call, greeting, barge-in, OpenClaw tool turn, clean hangup). Also tracks whether live cellular MT calls deliver audio on `Capture_Mono_1` / `DL2` given `#100`'s earlier MO CSFB observation (`0` `0xaf90`/`0xaf75`/`+ESPEECH:`).
