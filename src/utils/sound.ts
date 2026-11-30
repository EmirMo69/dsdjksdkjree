// Real .wav sound player using preloaded HTMLAudioElement pools (100% local in public/sounds)
let soundEnabled = true;

const audioCache = new Map<string, HTMLAudioElement>();

const ALL_SOUNDS = [
  "checker-bearoff-1.wav",
  "checker-drop-1.wav",
  "checker-drop-2.wav",
  "checker-hit-1.wav",
  "checker-hit-2.wav",
  "checker-lift-1.wav",
  "checker-lift-2.wav",
  "cube-drop-1.wav",
  "cube-offer-1.wav",
  "cube-take-1.wav",
  "dice-land-1.wav",
  "dice-land-2.wav",
  "dice-land-3.wav",
  "dice-shake-1.wav",
  "dice-shake-2.wav",
  "game-lose-1.wav",
  "game-win-1.wav",
  "match-lose-1.wav",
  "match-win-1.wav",
  "move-illegal-1.wav",
  "move-undo-1.wav",
  "turn-start-1.wav",
];

if (typeof window !== "undefined") {
  for (const file of ALL_SOUNDS) {
    const audio = new Audio(`/sounds/${file}`);
    audio.preload = "auto";
    audioCache.set(file, audio);
  }
}

export function setSoundEnabled(enabled: boolean) {
  soundEnabled = enabled;
}

function playFile(file: string, volume = 0.75) {
  if (!soundEnabled || typeof window === "undefined") return;
  try {
    const base = audioCache.get(file);
    const node = base ? (base.cloneNode(true) as HTMLAudioElement) : new Audio(`/sounds/${file}`);
    node.volume = volume;
    node.play().catch(() => {});
  } catch {
    // Ignore autoplay/device errors
  }
}

function pickRandom(files: string[]): string {
  return files[Math.floor(Math.random() * files.length)];
}

export function playDiceSound() {
  playFile(pickRandom(["dice-shake-1.wav", "dice-shake-2.wav"]), 0.62);
  const land1 = pickRandom(["dice-land-1.wav", "dice-land-2.wav", "dice-land-3.wav"]);
  const land2 = pickRandom(["dice-land-1.wav", "dice-land-2.wav", "dice-land-3.wav"]);
  setTimeout(() => {
    playFile(land1, 0.82);
  }, 105);
  setTimeout(() => {
    playFile(land2, 0.68);
  }, 185);
}

export function playLiftSound() {
  playFile(pickRandom(["checker-lift-1.wav", "checker-lift-2.wav"]), 0.65);
}

export function playMoveSound(isBearOff = false) {
  if (isBearOff) {
    playFile("checker-bearoff-1.wav", 0.8);
  } else {
    playFile(pickRandom(["checker-drop-1.wav", "checker-drop-2.wav"]), 0.8);
  }
}

export function playHitSound() {
  playFile(pickRandom(["checker-hit-1.wav", "checker-hit-2.wav"]), 0.85);
}

export function playUndoSound() {
  playFile("move-undo-1.wav", 0.75);
}

export function playBlockedSound() {
  playFile("move-illegal-1.wav", 0.85);
}

export function playCubeOfferSound() {
  playFile("cube-offer-1.wav", 0.8);
}

export function playCubeTakeSound() {
  playFile("cube-take-1.wav", 0.8);
}

export function playCubeDropSound() {
  playFile("cube-drop-1.wav", 0.8);
}

export function playTurnStartSound() {
  playFile("turn-start-1.wav", 0.55);
}

export function playGameEndSound(won: boolean, isMatchOver: boolean) {
  if (isMatchOver) {
    playFile(won ? "match-win-1.wav" : "match-lose-1.wav", 0.85);
  } else {
    playFile(won ? "game-win-1.wav" : "game-lose-1.wav", 0.85);
  }
}
