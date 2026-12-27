// Pure, unit-testable helpers for kingkong-11-phone-agent.
// Zero external dependencies; Node.js >= 24.

export const MM_CALL_STATE = Object.freeze({
  UNKNOWN: 0,
  DIALING: 1,
  RINGING_OUT: 2,
  RINGING_IN: 3,
  ACTIVE: 4,
  HELD: 5,
  WAITING: 6,
  TERMINATED: 7,
});

export const MM_CALL_DIRECTION = Object.freeze({
  UNKNOWN: 0,
  INCOMING: 1,
  OUTGOING: 2,
});

export const DEFAULT_GEMINI_LIVE_WS_URL =
  "wss://generativelanguage.googleapis.com/ws/google.ai.generativelanguage.v1beta.GenerativeService.BidiGenerateContent";

export const DEFAULT_GEMINI_LIVE_MODEL =
  "models/gemini-2.5-flash-native-audio-preview-12-2025";

export const DEFAULT_VOICE_NAME = "Kore";
export const GEMINI_INPUT_RATE = 16000;
export const GEMINI_OUTPUT_RATE = 24000;

/**
 * Normalize a phone number string to canonical digits with optional leading '+'.
 * Returns "" if invalid, anonymous, or containing fewer than 4 digits.
 */
export function normalizePhoneNumber(raw) {
  if (typeof raw !== "string") return "";
  const trimmed = raw.trim();
  if (!trimmed) return "";
  if (/^(unknown|anonymous|private|restricted|withheld|blocked|unavailable)$/i.test(trimmed)) {
    return "";
  }
  let cleaned = trimmed.replace(/[\s().\-_/]+/g, "");
  if (cleaned.startsWith("00")) {
    cleaned = "+" + cleaned.slice(2);
  }
  if (cleaned.startsWith("+")) {
    const digits = cleaned.slice(1);
    if (!/^\d{4,20}$/.test(digits)) return "";
    return "+" + digits;
  }
  if (!/^\d{4,20}$/.test(cleaned)) return "";
  return cleaned;
}

/**
 * Parse comma-, semicolon-, or newline-separated allowlist entries.
 * Spaces inside an individual phone number are preserved during splitting and
 * stripped by normalizePhoneNumber() so "+49 151 1234 5678" parses as one entry.
 */
export function parseAllowlist(raw) {
  if (typeof raw !== "string") return [];
  const seen = new Set();
  const out = [];
  for (const part of raw.split(/[,;\r\n]+/)) {
    const norm = normalizePhoneNumber(part);
    if (norm && !seen.has(norm)) {
      seen.add(norm);
      out.push(norm);
    }
  }
  return out;
}

function toCanonicalVariants(num, defaultCountryCode) {
  const cc = (defaultCountryCode || "").replace(/^\+/, "").replace(/\D/g, "");
  const variants = new Set();
  if (!num) return variants;
  variants.add(num);
  if (num.startsWith("+")) {
    const digits = num.slice(1);
    variants.add(digits);
    if (cc && digits.startsWith(cc) && digits.length - cc.length >= 6) {
      variants.add("0" + digits.slice(cc.length));
    }
  } else if (cc) {
    if (num.startsWith("0") && num.length >= 7) {
      const nat = num.slice(1);
      variants.add("+" + cc + nat);
      variants.add(cc + nat);
    } else if (num.startsWith(cc) && num.length - cc.length >= 6) {
      variants.add("+" + num);
      variants.add("0" + num.slice(cc.length));
    }
  }
  return variants;
}

/**
 * Strict owner allowlist matcher. Never accepts empty/unknown numbers.
 */
export function isAllowlisted(callerRaw, allowlist, defaultCountryCode = "49") {
  const caller = normalizePhoneNumber(callerRaw);
  if (!caller || !Array.isArray(allowlist) || allowlist.length === 0) {
    return false;
  }
  const callerVariants = toCanonicalVariants(caller, defaultCountryCode);
  for (const entry of allowlist) {
    const normEntry = normalizePhoneNumber(entry);
    if (!normEntry) continue;
    const entryVariants = toCanonicalVariants(normEntry, defaultCountryCode);
    for (const v of callerVariants) {
      if (entryVariants.has(v)) return true;
    }
  }
  return false;
}

/**
 * Parse sample rate from MIME type like "audio/pcm;rate=24000".
 */
export function parseSampleRateFromMime(mimeType, fallback = GEMINI_OUTPUT_RATE) {
  if (typeof mimeType !== "string") return fallback;
  const m = mimeType.match(/rate\s*=\s*(\d+)/i);
  if (!m) return fallback;
  const rate = Number.parseInt(m[1], 10);
  return Number.isFinite(rate) && rate >= 4000 && rate <= 96000 ? rate : fallback;
}

/**
 * Clamp a floating-point sample into signed 16-bit integer range.
 */
export function clampInt16(v) {
  if (v > 32767) return 32767;
  if (v < -32768) return -32768;
  return Math.round(v);
}

/**
 * Design a normalized Blackman-windowed low-pass FIR kernel.
 */
function buildLowpassKernel(cutoffNorm, taps) {
  const kernel = new Float64Array(taps);
  const mid = (taps - 1) / 2;
  let sum = 0;
  for (let i = 0; i < taps; i++) {
    const x = i - mid;
    const sinc = x === 0 ? 2 * cutoffNorm : Math.sin(2 * Math.PI * cutoffNorm * x) / (Math.PI * x);
    const w =
      0.42 -
      0.5 * Math.cos((2 * Math.PI * i) / (taps - 1)) +
      0.08 * Math.cos((4 * Math.PI * i) / (taps - 1));
    kernel[i] = sinc * w;
    sum += kernel[i];
  }
  if (sum !== 0) {
    for (let i = 0; i < taps; i++) kernel[i] /= sum;
  }
  return kernel;
}

const _kernelCache = new Map();

function getLowpassKernel(cutoffNorm, taps = 31) {
  const key = `${cutoffNorm.toFixed(6)}:${taps}`;
  let k = _kernelCache.get(key);
  if (!k) {
    k = buildLowpassKernel(cutoffNorm, taps);
    _kernelCache.set(key, k);
  }
  return k;
}

function applyFir(samples, kernel) {
  const n = samples.length;
  const taps = kernel.length;
  const half = (taps - 1) >> 1;
  const out = new Float64Array(n);
  for (let i = 0; i < n; i++) {
    let acc = 0;
    for (let j = 0; j < taps; j++) {
      let idx = i + j - half;
      if (idx < 0) idx = 0;
      else if (idx >= n) idx = n - 1;
      acc += samples[idx] * kernel[j];
    }
    out[i] = acc;
  }
  return out;
}

/**
 * Stateful streaming PCM16 mono resampler with Blackman-windowed anti-alias FIR
 * for downsampling and linear interpolation for arbitrary rate ratios.
 */
export class StreamingResampler {
  constructor(inRate, outRate) {
    if (!Number.isFinite(inRate) || !Number.isFinite(outRate) || inRate <= 0 || outRate <= 0) {
      throw new Error(`invalid sample rates: ${inRate} -> ${outRate}`);
    }
    this.inRate = inRate;
    this.outRate = outRate;
    this.ratio = inRate / outRate;
    this.taps = inRate > outRate ? 31 : 0;
    this.half = this.taps ? (this.taps - 1) >> 1 : 0;
    this.kernel = inRate > outRate ? getLowpassKernel(0.45 * (outRate / inRate), this.taps) : null;
    this.tail = new Int16Array(0);
    this.phase = 0;
  }

  reset() {
    this.tail = new Int16Array(0);
    this.phase = 0;
  }

  process(input) {
    if (!input || input.length === 0) return new Int16Array(0);
    if (this.inRate === this.outRate) {
      return Int16Array.from(input);
    }

    // Fast stateless-tail handling with overlap for clean chunk boundaries.
    const pad = this.kernel ? this.half : 1;
    const prevLen = this.tail.length;
    const work = new Int16Array(prevLen + input.length);
    work.set(this.tail, 0);
    work.set(input, prevLen);

    // Need enough samples on the right for FIR + linear interpolation lookahead.
    const usableEnd = work.length - pad - 1;
    if (usableEnd <= this.phase) {
      this.tail = work;
      return new Int16Array(0);
    }

    const filtered = this.kernel ? applyFir(work, this.kernel) : work;
    const estOut = Math.ceil((usableEnd - this.phase) / this.ratio) + 2;
    const out = new Int16Array(estOut);
    let outIdx = 0;
    let pos = this.phase;
    while (pos < usableEnd) {
      const i0 = Math.floor(pos);
      const frac = pos - i0;
      const s0 = filtered[i0];
      const s1 = filtered[i0 + 1];
      out[outIdx++] = clampInt16(s0 + (s1 - s0) * frac);
      pos += this.ratio;
    }

    // Keep just enough tail so next chunk starts seamlessly at pos.
    const drop = Math.max(0, Math.floor(pos) - pad);
    this.phase = pos - drop;
    this.tail = work.slice(drop);
    return out.subarray(0, outIdx);
  }
}

/**
 * Convenience single-shot PCM16 mono resampler.
 */
export function resamplePcm16(samples, inRate, outRate) {
  if (!samples || samples.length === 0) return new Int16Array(0);
  if (inRate === outRate) return Int16Array.from(samples);
  const src = samples.length;
  const filtered = inRate > outRate
    ? applyFir(samples, getLowpassKernel(0.45 * (outRate / inRate), 31))
    : samples;
  const outLen = Math.max(1, Math.round((src * outRate) / inRate));
  const out = new Int16Array(outLen);
  const ratio = inRate / outRate;
  for (let i = 0; i < outLen; i++) {
    const pos = i * ratio;
    const i0 = Math.min(src - 1, Math.floor(pos));
    const i1 = Math.min(src - 1, i0 + 1);
    const frac = pos - i0;
    out[i] = clampInt16(filtered[i0] + (filtered[i1] - filtered[i0]) * frac);
  }
  return out;
}

/**
 * Bounded circular Int16 PCM buffer for jitter smoothing & instant barge-in clear.
 */
export class PcmRingBuffer {
  constructor(capacitySamples) {
    if (!Number.isInteger(capacitySamples) || capacitySamples <= 0) {
      throw new Error(`invalid ring capacity: ${capacitySamples}`);
    }
    this.buf = new Int16Array(capacitySamples);
    this.capacity = capacitySamples;
    this.readPos = 0;
    this.writePos = 0;
    this.count = 0;
    this.droppedSamples = 0;
  }

  get length() {
    return this.count;
  }

  clear() {
    this.readPos = 0;
    this.writePos = 0;
    this.count = 0;
  }

  push(samples) {
    if (!samples || samples.length === 0) return;
    for (let i = 0; i < samples.length; i++) {
      if (this.count === this.capacity) {
        this.readPos = (this.readPos + 1) % this.capacity;
        this.count--;
        this.droppedSamples++;
      }
      this.buf[this.writePos] = samples[i];
      this.writePos = (this.writePos + 1) % this.capacity;
      this.count++;
    }
  }

  readInto(out) {
    const n = out.length;
    const avail = Math.min(n, this.count);
    for (let i = 0; i < avail; i++) {
      out[i] = this.buf[this.readPos];
      this.readPos = (this.readPos + 1) % this.capacity;
    }
    this.count -= avail;
    if (avail < n) {
      out.fill(0, avail);
    }
    return avail;
  }
}

export function int16ToLeBuffer(samples) {
  const buf = Buffer.allocUnsafe(samples.length * 2);
  for (let i = 0; i < samples.length; i++) {
    buf.writeInt16LE(samples[i], i * 2);
  }
  return buf;
}

export function leBufferToInt16(buf) {
  const n = buf.length >> 1;
  const out = new Int16Array(n);
  for (let i = 0; i < n; i++) {
    out[i] = buf.readInt16LE(i * 2);
  }
  return out;
}

export function monoToStereoLeBuffer(samples) {
  const buf = Buffer.allocUnsafe(samples.length * 4);
  for (let i = 0; i < samples.length; i++) {
    const s = samples[i];
    buf.writeInt16LE(s, i * 4);
    buf.writeInt16LE(s, i * 4 + 2);
  }
  return buf;
}

export function computePcmStats(samples) {
  if (!samples || samples.length === 0) {
    return { rms: 0, peak: 0, nonzero: 0 };
  }
  let sumSq = 0;
  let peak = 0;
  let nonzero = 0;
  for (let i = 0; i < samples.length; i++) {
    const s = samples[i];
    if (s !== 0) nonzero++;
    const a = s < 0 ? -s : s;
    if (a > peak) peak = a;
    sumSq += s * s;
  }
  return {
    rms: Math.sqrt(sumSq / samples.length),
    peak,
    nonzero,
  };
}

export function buildSystemInstruction(cfg, extraIdentityText = "") {
  const base = [
    "You are the live phone voice interface for the on-device OpenClaw agent running directly on this phone.",
    "This is a real-time cellular phone call. Keep replies short, natural, and spoken (1-3 sentences unless asked for detail). Avoid markdown, bullet lists, or code blocks.",
    "Match the caller's language (German or English).",
    "When the caller asks about device state, files, tasks, calendar, messages, web lookups, or anything requiring OpenClaw tools or memory, call the `ask_openclaw` tool first and then summarize the result naturally in speech.",
    "Never read out secrets, API keys, passwords, tokens, or raw phone numbers.",
    "When the caller says goodbye or asks to end the call, say a brief goodbye and call `hangup_call`.",
  ];
  if (cfg.systemPromptExtra) {
    base.push(cfg.systemPromptExtra.trim());
  }
  if (extraIdentityText && extraIdentityText.trim()) {
    base.push("Agent identity context (do not quote verbatim):\n" + extraIdentityText.trim().slice(0, 1500));
  }
  return base.join("\n\n");
}

export function buildGeminiSetupMessage(cfg, extraIdentityText = "") {
  return {
    setup: {
      model: cfg.geminiModel,
      generationConfig: {
        responseModalities: ["AUDIO"],
        speechConfig: {
          voiceConfig: {
            prebuiltVoiceConfig: {
              voiceName: cfg.voiceName,
            },
          },
        },
      },
      systemInstruction: {
        parts: [{ text: buildSystemInstruction(cfg, extraIdentityText) }],
      },
      realtimeInputConfig: {
        automaticActivityDetection: {
          disabled: false,
          silenceDurationMs: cfg.silenceDurationMs,
        },
      },
      inputAudioTranscription: {},
      outputAudioTranscription: {},
      tools: [
        {
          functionDeclarations: [
            {
              name: "ask_openclaw",
              description:
                "Delegate a request to the on-device OpenClaw agent (same session, tools, files, and memory) and receive a concise text answer to speak back to the caller.",
              parameters: {
                type: "OBJECT",
                properties: {
                  message: {
                    type: "STRING",
                    description: "Clear instruction or question for the OpenClaw agent.",
                  },
                },
                required: ["message"],
              },
            },
            {
              name: "hangup_call",
              description:
                "End the active phone call after speaking a short goodbye to the caller.",
              parameters: {
                type: "OBJECT",
                properties: {
                  reason: {
                    type: "STRING",
                    description: "Short reason for hanging up, e.g. caller_goodbye.",
                  },
                },
                required: ["reason"],
              },
            },
          ],
        },
      ],
    },
  };
}

export function buildRealtimeAudioChunk(pcm16At16k) {
  return {
    realtimeInput: {
      audio: {
        mimeType: `audio/pcm;rate=${GEMINI_INPUT_RATE}`,
        data: int16ToLeBuffer(pcm16At16k).toString("base64"),
      },
    },
  };
}

export function parseGeminiServerMessage(msg) {
  const out = {
    setupComplete: false,
    audioChunks: [],
    interrupted: false,
    turnComplete: false,
    inputTranscript: "",
    outputTranscript: "",
    toolCalls: [],
    toolCallCancellationIds: [],
    goAway: null,
  };
  if (!msg || typeof msg !== "object") return out;

  if (msg.setupComplete !== undefined) {
    out.setupComplete = true;
  }
  if (msg.goAway) {
    out.goAway = msg.goAway;
  }
  if (msg.toolCall && Array.isArray(msg.toolCall.functionCalls)) {
    for (const fc of msg.toolCall.functionCalls) {
      if (fc && typeof fc.name === "string") {
        out.toolCalls.push({
          id: fc.id || "",
          name: fc.name,
          args: fc.args && typeof fc.args === "object" ? fc.args : {},
        });
      }
    }
  }
  if (msg.toolCallCancellation && Array.isArray(msg.toolCallCancellation.ids)) {
    out.toolCallCancellationIds = msg.toolCallCancellation.ids.map(String);
  }

  const sc = msg.serverContent;
  if (sc && typeof sc === "object") {
    if (sc.interrupted) out.interrupted = true;
    if (sc.turnComplete) out.turnComplete = true;
    if (sc.inputTranscription && typeof sc.inputTranscription.text === "string") {
      out.inputTranscript = sc.inputTranscription.text;
    }
    if (sc.outputTranscription && typeof sc.outputTranscription.text === "string") {
      out.outputTranscript = sc.outputTranscription.text;
    }
    const parts = sc.modelTurn && Array.isArray(sc.modelTurn.parts) ? sc.modelTurn.parts : [];
    for (const p of parts) {
      const id = p && p.inlineData;
      if (!id || typeof id.data !== "string" || typeof id.mimeType !== "string") continue;
      if (!id.mimeType.toLowerCase().startsWith("audio/pcm")) continue;
      const rate = parseSampleRateFromMime(id.mimeType, GEMINI_OUTPUT_RATE);
      const samples = leBufferToInt16(Buffer.from(id.data, "base64"));
      if (samples.length > 0) {
        out.audioChunks.push({ samples, sampleRate: rate });
      }
    }
  }
  return out;
}

export function extractOpenClawReplyText(stdout) {
  const txt = (stdout || "").trim();
  if (!txt) return "OpenClaw returned an empty response.";
  try {
    const j = JSON.parse(txt);
    if (typeof j.reply === "string" && j.reply.trim()) return j.reply.trim();
    if (typeof j.text === "string" && j.text.trim()) return j.text.trim();
    if (typeof j.output === "string" && j.output.trim()) return j.output.trim();
    if (j.result && typeof j.result === "object") {
      if (Array.isArray(j.result.payloads) && j.result.payloads.length > 0) {
        const texts = j.result.payloads
          .map((p) => (p && typeof p.text === "string" ? p.text.trim() : ""))
          .filter(Boolean);
        if (texts.length > 0) return texts.join(" ");
      }
      if (typeof j.result.text === "string" && j.result.text.trim()) {
        return j.result.text.trim();
      }
    }
    if (Array.isArray(j.payloads) && j.payloads.length > 0) {
      const texts = j.payloads
        .map((p) => (p && typeof p.text === "string" ? p.text.trim() : ""))
        .filter(Boolean);
      if (texts.length > 0) return texts.join(" ");
    }
    return JSON.stringify(j).slice(0, 600);
  } catch {
    return txt.slice(0, 600);
  }
}

export function validateConfig(env) {
  const errors = [];
  const allowNoKey = env.PHONE_AGENT_ALLOW_TEST_NO_KEY === "1";
  const geminiApiKey = (env.GEMINI_API_KEY || env.GOOGLE_API_KEY || "").trim();
  if (!geminiApiKey && !allowNoKey) {
    errors.push("missing GEMINI_API_KEY (or GOOGLE_API_KEY)");
  }

  const allowlist = parseAllowlist(env.PHONE_AGENT_ALLOWLIST || "");
  if (allowlist.length === 0) {
    errors.push("missing or invalid PHONE_AGENT_ALLOWLIST (owner phone number required)");
  }

  const wsUrl = (env.GEMINI_LIVE_WS_URL || DEFAULT_GEMINI_LIVE_WS_URL).trim();
  if (!/^wss:\/\//i.test(wsUrl) && !/^ws:\/\/(127\.0\.0\.1|localhost)(:\d+)?(\/|$)/i.test(wsUrl)) {
    errors.push("GEMINI_LIVE_WS_URL must use wss:// (or ws://127.0.0.1|localhost for local tests)");
  }

  const modemRate = Number.parseInt(env.PHONE_AGENT_MODEM_RATE || "16000", 10);
  if (modemRate !== 8000 && modemRate !== 16000) {
    errors.push("PHONE_AGENT_MODEM_RATE must be 8000 or 16000");
  }

  const maxCallS = Number.parseInt(env.PHONE_AGENT_MAX_CALL_S || "600", 10);
  if (!Number.isFinite(maxCallS) || maxCallS < 10 || maxCallS > 7200) {
    errors.push("PHONE_AGENT_MAX_CALL_S must be between 10 and 7200");
  }

  const silenceDurationMs = Number.parseInt(env.PHONE_AGENT_SILENCE_MS || "500", 10);
  if (!Number.isFinite(silenceDurationMs) || silenceDurationMs < 150 || silenceDurationMs > 3000) {
    errors.push("PHONE_AGENT_SILENCE_MS must be between 150 and 3000");
  }

  const openclawTimeoutS = Number.parseInt(env.OPENCLAW_TIMEOUT_S || "45", 10);
  if (!Number.isFinite(openclawTimeoutS) || openclawTimeoutS < 5 || openclawTimeoutS > 180) {
    errors.push("OPENCLAW_TIMEOUT_S must be between 5 and 180");
  }

  const config = {
    geminiApiKey,
    geminiWsUrl: wsUrl,
    geminiModel: (env.GEMINI_LIVE_MODEL || DEFAULT_GEMINI_LIVE_MODEL).trim(),
    voiceName: (env.PHONE_AGENT_VOICE || DEFAULT_VOICE_NAME).trim(),
    allowlist,
    defaultCountryCode: (env.PHONE_AGENT_DEFAULT_CC || "49").trim(),
    modemRate,
    captureDev: (env.PHONE_AGENT_CAPTURE_DEV || "hw:0,10").trim(),
    playbackDev: (env.PHONE_AGENT_PLAYBACK_DEV || "hw:0,1").trim(),
    alsaCard: (env.PHONE_AGENT_ALSA_CARD || "0").trim(),
    speechSock: (env.PHONE_AGENT_SPEECH_SOCK || "/run/kingkong-11-speech/ctl.sock").trim(),
    ctlSock: (env.PHONE_AGENT_CTL_SOCK || "/run/kingkong-11-phone-agent/ctl.sock").trim(),
    mmHelper: (env.PHONE_AGENT_MM_HELPER || "/usr/local/sbin/kingkong-11-phone-agent-mm").trim(),
    greetingPrompt: (
      env.PHONE_AGENT_GREETING_PROMPT ||
      "The owner just called in and the call is connected. Greet them warmly and briefly in one short sentence, then listen."
    ).trim(),
    systemPromptExtra: (env.PHONE_AGENT_SYSTEM_PROMPT_EXTRA || "").trim(),
    maxCallS,
    silenceDurationMs,
    hangupOnWsError: env.PHONE_AGENT_HANGUP_ON_WS_ERROR !== "0",
    allowOutgoingTest: env.PHONE_AGENT_ALLOW_OUTGOING_TEST === "1",
    logTranscripts: env.PHONE_AGENT_LOG_TRANSCRIPTS === "1",
    openclawUser: (env.OPENCLAW_USER || "user").trim(),
    openclawAgent: (env.OPENCLAW_AGENT || "main").trim(),
    openclawSessionKey: (env.OPENCLAW_SESSION_KEY || "agent:main:phone").trim(),
    openclawStateDir: (env.OPENCLAW_STATE_DIR || "/home/user/.openclaw").trim(),
    openclawWorkspace: (env.OPENCLAW_WORKSPACE || "/home/user/.openclaw/workspace").trim(),
    openclawNode: (env.OPENCLAW_NODE || "/home/user/.local/bin/node").trim(),
    openclawBin: (env.OPENCLAW_BIN || "/home/user/.npm-global/bin/openclaw").trim(),
    openclawTimeoutS,
    openclawCmdOverride: (env.OPENCLAW_CMD_OVERRIDE || "").trim(),
    noAlsa: env.PHONE_AGENT_NO_ALSA === "1",
  };

  return { ok: errors.length === 0, errors, config };
}

export function buildWsUrlWithKey(baseUrl, apiKey) {
  if (!apiKey) return baseUrl;
  const u = new URL(baseUrl);
  if (!u.searchParams.has("key") && !u.searchParams.has("access_token")) {
    u.searchParams.set("key", apiKey);
  }
  return u.toString();
}
