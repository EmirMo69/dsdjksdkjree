// Lightweight Web Audio API sound synthesizer (100% offline, zero external audio assets)
let audioCtx: AudioContext | null = null;
let soundEnabled = true;

export function setSoundEnabled(enabled: boolean) {
  soundEnabled = enabled;
}

function getCtx(): AudioContext | null {
  if (!soundEnabled || typeof window === "undefined") return null;
  if (!audioCtx) {
    const Ctx = window.AudioContext || (window as unknown as { webkitAudioContext?: typeof AudioContext }).webkitAudioContext;
    if (Ctx) {
      audioCtx = new Ctx();
    }
  }
  if (audioCtx && audioCtx.state === "suspended") {
    audioCtx.resume().catch(() => {});
  }
  return audioCtx;
}

function playTone(freq: number, durationMs: number, type: OscillatorType, gainVal: number, delayMs = 0) {
  const ctx = getCtx();
  if (!ctx) return;
  const now = ctx.currentTime + delayMs / 1000;
  const osc = ctx.createOscillator();
  const gain = ctx.createGain();
  osc.type = type;
  osc.frequency.setValueAtTime(freq, now);
  gain.gain.setValueAtTime(gainVal, now);
  gain.gain.exponentialRampToValueAtTime(0.001, now + durationMs / 1000);
  osc.connect(gain);
  gain.connect(ctx.destination);
  osc.start(now);
  osc.stop(now + durationMs / 1000);
}

export function playDiceSound() {
  playTone(420, 45, "triangle", 0.08, 0);
  playTone(540, 45, "triangle", 0.07, 45);
  playTone(480, 55, "triangle", 0.06, 95);
}

export function playMoveSound() {
  playTone(220, 65, "sine", 0.14, 0);
  playTone(160, 45, "triangle", 0.06, 15);
}

export function playHitSound() {
  playTone(180, 90, "sawtooth", 0.12, 0);
  playTone(320, 75, "triangle", 0.12, 40);
}

export function playBlockedSound() {
  // Distinct two-tone low alert when a player is fanned / blocked on the BAR
  playTone(260, 140, "triangle", 0.16, 0);
  playTone(185, 220, "triangle", 0.18, 150);
}
