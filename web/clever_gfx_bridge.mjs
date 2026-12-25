// clever-gfx Web Host Bridge v0.2.0
// (WebGL2 GPU-batched primary renderer + Canvas2D fallback + Web Audio + Manifest Preloader
//  + INP1 Input Capture + CleverLang WASM/JS Module Loaders)
// Wire format matches src/cmd.clvr (CGFX v1) and src/input.clvr (INP1) byte-for-byte.

import { WebGL2Renderer } from "./clever_gfx_webgl2.mjs";

export { WebGL2Renderer };

export const CGFX_MAGIC = 0x58464743; // "CGFX" little-endian
export const CGFX_VERSION = 1;
export const CGFX_HEADER_LEN = 12;

export const INP_MAGIC = 0x31504E49; // "INP1" little-endian
export const INP_HEADER_LEN = 24;

export const CMD_CLEAR = 1;
export const CMD_PUSH_CLIP = 2;
export const CMD_POP_CLIP = 3;
export const CMD_SET_CAMERA = 4;
export const CMD_RESET_CAMERA = 5;
export const CMD_RECT = 6;
export const CMD_RECT_OUTLINE = 7;
export const CMD_CIRCLE = 8;
export const CMD_LINE = 9;
export const CMD_SPRITE = 10;
export const CMD_TEXT = 11;
export const CMD_AUDIO_PLAY = 12;
export const CMD_AUDIO_STOP = 13;

export const ALIGN_LEFT = 0;
export const ALIGN_CENTER = 1;
export const ALIGN_RIGHT = 2;

export const FLIP_X = 1;
export const FLIP_Y = 2;

export const MOUSE_BIT_LEFT = 1;
export const MOUSE_BIT_MIDDLE = 2;
export const MOUSE_BIT_RIGHT = 4;

export const TOUCH_DOWN = 1;
export const TOUCH_MOVE = 2;
export const TOUCH_UP = 3;
export const TOUCH_CANCEL = 4;

const textDecoder = new TextDecoder("utf-8");
const f32Scratch = new ArrayBuffer(4);
const f32View = new Float32Array(f32Scratch);
const u32View = new Uint32Array(f32Scratch);

export function f32ToU32Bits(v) {
  f32View[0] = v;
  return u32View[0] >>> 0;
}

export function rgbaU32ToCss(rgba) {
  const r = (rgba >>> 24) & 0xff;
  const g = (rgba >>> 16) & 0xff;
  const b = (rgba >>> 8) & 0xff;
  const a = (rgba & 0xff) / 255;
  return `rgba(${r},${g},${b},${a.toFixed(4)})`;
}

// ---- Shared Web Audio Engine (used by both WebGL2Renderer and CleverGfxRenderer) ----------

export class WebAudioEngine {
  constructor() {
    this.sounds = new Map();        // soundId:number -> AudioBuffer
    this.activeSources = new Map(); // soundId:number -> AudioBufferSourceNode
    this.audioCtx = null;
  }

  ensureAudioContext() {
    if (!this.audioCtx && typeof AudioContext !== "undefined") {
      this.audioCtx = new AudioContext();
    }
    if (this.audioCtx && this.audioCtx.state === "suspended") {
      this.audioCtx.resume().catch(() => {});
    }
    return this.audioCtx;
  }

  async loadSound(soundId, url) {
    const actx = this.ensureAudioContext();
    if (!actx) return null;
    const resp = await fetch(url);
    if (!resp.ok) throw new Error(`clever-gfx: failed to load sound ${url} (${resp.status})`);
    const arr = await resp.arrayBuffer();
    const buf = await actx.decodeAudioData(arr);
    this.sounds.set(soundId >>> 0, buf);
    return buf;
  }

  playSound(soundId, volume, loopFlag) {
    const actx = this.ensureAudioContext();
    if (!actx) return;
    const clampedVol = Math.max(0, Math.min(1, volume));
    const buf = this.sounds.get(soundId >>> 0);
    if (buf) {
      this.stopSound(soundId);
      const src = actx.createBufferSource();
      src.buffer = buf;
      src.loop = Boolean(loopFlag);
      const gain = actx.createGain();
      gain.gain.value = clampedVol;
      src.connect(gain);
      gain.connect(actx.destination);
      src.start();
      this.activeSources.set(soundId >>> 0, src);
      return;
    }
    // Lightweight Web Audio synth cue fallback when no audio asset is loaded for `soundId`
    const osc = actx.createOscillator();
    const gain = actx.createGain();
    const now = actx.currentTime;
    osc.type = soundId === 101 ? "triangle" : "sine";
    osc.frequency.setValueAtTime(soundId === 101 ? 523.25 : 440, now);
    osc.frequency.exponentialRampToValueAtTime(soundId === 101 ? 880 : 660, now + 0.14);
    gain.gain.setValueAtTime(clampedVol * 0.25, now);
    gain.gain.exponentialRampToValueAtTime(0.0001, now + 0.18);
    osc.connect(gain);
    gain.connect(actx.destination);
    osc.start(now);
    osc.stop(now + 0.19);
  }

  stopSound(soundId) {
    const prev = this.activeSources.get(soundId >>> 0);
    if (prev) {
      try { prev.stop(); } catch (_) {}
      this.activeSources.delete(soundId >>> 0);
    }
  }
}

// ---- Shared Procedural Pixel-Art Demo Sprite Generator ------------------------------------

export function createProceduralDemoSpriteMap() {
  const map = new Map();

  // texId 1: 4-frame Hero knight strip (128x32)
  const hero = document.createElement("canvas");
  hero.width = 128;
  hero.height = 32;
  const hctx = hero.getContext("2d");
  for (let f = 0; f < 4; f++) {
    const ox = f * 32;
    const bob = f % 2 === 1 ? -1 : 0;
    hctx.fillStyle = "#4b382a";
    hctx.fillRect(ox + 10, 26, 4, 6);
    hctx.fillRect(ox + 18, 26, 4, 6);
    hctx.fillStyle = "#3498db";
    hctx.fillRect(ox + 9, 14 + bob, 14, 12);
    hctx.fillStyle = "#bdc3c7";
    hctx.fillRect(ox + 10, 15 + bob, 12, 5);
    hctx.fillStyle = "#ecf0f1";
    hctx.fillRect(ox + 9, 4 + bob, 14, 10);
    hctx.fillStyle = "#2c3e50";
    hctx.fillRect(ox + 13, 8 + bob, 8, 3);
    hctx.fillStyle = "#e74c3c";
    hctx.fillRect(ox + 12, 1 + bob, 7, 3);
    hctx.fillStyle = "#f1c40f";
    hctx.fillRect(ox + 23, 18 + bob, 3, 4);
    hctx.fillStyle = "#dfe6e9";
    hctx.fillRect(ox + 24, 6 + bob, 2, 12);
  }
  map.set(1, hero);

  // texId 2: 4-frame Slime King strip (128x32)
  const slime = document.createElement("canvas");
  slime.width = 128;
  slime.height = 32;
  const sctx = slime.getContext("2d");
  for (let f = 0; f < 4; f++) {
    const ox = f * 32;
    const squash = f === 1 || f === 3 ? 2 : 0;
    sctx.fillStyle = "#2ecc71";
    sctx.beginPath();
    sctx.ellipse(ox + 16, 21 + squash * 0.5, 13 + squash, 10 - squash * 0.5, 0, 0, Math.PI * 2);
    sctx.fill();
    sctx.fillStyle = "#f1c40f";
    sctx.fillRect(ox + 10, 7 + squash, 12, 4);
    sctx.fillRect(ox + 10, 4 + squash, 3, 3);
    sctx.fillRect(ox + 15, 3 + squash, 3, 4);
    sctx.fillRect(ox + 19, 4 + squash, 3, 3);
    sctx.fillStyle = "#111";
    sctx.fillRect(ox + 11, 18 + squash, 3, 4);
    sctx.fillRect(ox + 18, 18 + squash, 3, 4);
  }
  map.set(2, slime);

  // texId 3: 32x32 grass/earth tile
  const tile = document.createElement("canvas");
  tile.width = 32;
  tile.height = 32;
  const tctx = tile.getContext("2d");
  tctx.fillStyle = "#5c3d28";
  tctx.fillRect(0, 0, 32, 32);
  tctx.fillStyle = "#4a301f";
  tctx.fillRect(4, 14, 6, 6);
  tctx.fillRect(20, 20, 7, 5);
  tctx.fillStyle = "#48b058";
  tctx.fillRect(0, 0, 32, 8);
  tctx.fillStyle = "#68d070";
  tctx.fillRect(0, 0, 32, 3);
  map.set(3, tile);

  return map;
}

// ---- Manifest Asset Preloader (PNG/WebP images & MP3/OGG Web Audio buffers) ---------------

export async function loadAssetManifest(renderer, manifestOrUrl) {
  let manifest = manifestOrUrl;
  if (typeof manifestOrUrl === "string") {
    const resp = await fetch(manifestOrUrl);
    if (!resp.ok) throw new Error(`clever-gfx: failed to fetch manifest ${manifestOrUrl} (${resp.status})`);
    manifest = await resp.json();
  }
  if (!manifest || typeof manifest !== "object") {
    return { texturesLoaded: 0, soundsLoaded: 0 };
  }

  const baseUrl = typeof manifest.baseUrl === "string" ? manifest.baseUrl : "";
  const resolveUrl = (u) => (baseUrl && !/^https?:\/\/|^\//.test(u) ? `${baseUrl}${u}` : u);

  const texTasks = [];
  const sndTasks = [];

  if (Array.isArray(manifest.textures)) {
    for (const entry of manifest.textures) {
      texTasks.push(renderer.loadTexture(Number(entry.id), resolveUrl(entry.url), entry));
    }
  } else if (manifest.textures && typeof manifest.textures === "object") {
    for (const [idStr, spec] of Object.entries(manifest.textures)) {
      const url = typeof spec === "string" ? spec : spec.url;
      const opts = typeof spec === "object" && spec ? spec : {};
      texTasks.push(renderer.loadTexture(Number(idStr), resolveUrl(url), opts));
    }
  }

  if (Array.isArray(manifest.sounds)) {
    for (const entry of manifest.sounds) {
      sndTasks.push(renderer.loadSound(Number(entry.id), resolveUrl(entry.url)));
    }
  } else if (manifest.sounds && typeof manifest.sounds === "object") {
    for (const [idStr, spec] of Object.entries(manifest.sounds)) {
      const url = typeof spec === "string" ? spec : spec.url;
      sndTasks.push(renderer.loadSound(Number(idStr), resolveUrl(url)));
    }
  }

  await Promise.all([...texTasks, ...sndTasks]);
  return { texturesLoaded: texTasks.length, soundsLoaded: sndTasks.length };
}

export const loadManifest = loadAssetManifest;

function traceRoundedRect(ctx, x, y, w, h, radius) {
  const r = Math.max(0, Math.min(radius, w * 0.5, h * 0.5));
  ctx.beginPath();
  if (r <= 0.01) {
    ctx.rect(x, y, w, h);
    return;
  }
  if (typeof ctx.roundRect === "function") {
    ctx.roundRect(x, y, w, h, r);
    return;
  }
  ctx.moveTo(x + r, y);
  ctx.lineTo(x + w - r, y);
  ctx.quadraticCurveTo(x + w, y, x + w, y + r);
  ctx.lineTo(x + w, y + h - r);
  ctx.quadraticCurveTo(x + w, y + h, x + w - r, y + h);
  ctx.lineTo(x + r, y + h);
  ctx.quadraticCurveTo(x, y + h, x, y + h - r);
  ctx.lineTo(x, y + r);
  ctx.quadraticCurveTo(x, y, x + r, y);
  ctx.closePath();
}

// ---- Canvas2D + Web Audio Command Buffer Executor (Fallback & Reference) ------------------

export class CleverGfxRenderer {
  constructor(canvas) {
    this.canvas = canvas;
    this.backendName = "canvas2d";
    this.ctx = canvas.getContext("2d");
    this.textures = new Map(); // texId:number -> CanvasImageSource
    this.audio = new WebAudioEngine();
    this.cameraActive = false;
    this.clipDepth = 0;
  }

  ensureAudioContext() {
    return this.audio.ensureAudioContext();
  }

  registerTexture(texId, imageSource) {
    this.textures.set(texId >>> 0, imageSource);
  }

  async loadTexture(texId, url) {
    const resp = await fetch(url);
    if (!resp.ok) throw new Error(`clever-gfx: failed to load texture ${url} (${resp.status})`);
    const blob = await resp.blob();
    const bmp = await createImageBitmap(blob);
    this.textures.set(texId >>> 0, bmp);
    return bmp;
  }

  async loadSound(soundId, url) {
    return this.audio.loadSound(soundId, url);
  }

  async loadManifest(manifestOrUrl) {
    return loadAssetManifest(this, manifestOrUrl);
  }

  playSound(soundId, volume, loopFlag) {
    this.audio.playSound(soundId, volume, loopFlag);
  }

  stopSound(soundId) {
    this.audio.stopSound(soundId);
  }

  registerProceduralDemoSprites() {
    const sprites = createProceduralDemoSpriteMap();
    for (const [id, canvas] of sprites.entries()) {
      this.registerTexture(id, canvas);
    }
  }

  execute(bytes) {
    if (!bytes || bytes.byteLength < CGFX_HEADER_LEN) {
      throw new Error("clever-gfx: truncated CGFX stream");
    }
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const magic = view.getUint32(0, true);
    if (magic !== CGFX_MAGIC) {
      throw new Error(`clever-gfx: invalid magic 0x${magic.toString(16)}`);
    }
    const version = view.getUint16(4, true);
    if (version !== CGFX_VERSION) {
      throw new Error(`clever-gfx: unsupported version ${version}`);
    }
    const cmdCount = view.getUint32(8, true);

    const ctx = this.ctx;
    const vw = this.canvas.width;
    const vh = this.canvas.height;
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.imageSmoothingEnabled = false;
    this.cameraActive = false;
    this.clipDepth = 0;

    let pos = CGFX_HEADER_LEN;
    let executed = 0;

    const resetAllTransforms = () => {
      while (this.clipDepth > 0) {
        ctx.restore();
        this.clipDepth--;
      }
      if (this.cameraActive) {
        ctx.restore();
        this.cameraActive = false;
      }
    };

    while (pos < bytes.byteLength) {
      const op = view.getUint8(pos);
      pos += 1;
      executed += 1;

      switch (op) {
        case CMD_CLEAR: {
          const rgba = view.getUint32(pos, true);
          pos += 4;
          ctx.save();
          ctx.setTransform(1, 0, 0, 1, 0, 0);
          ctx.fillStyle = rgbaU32ToCss(rgba);
          ctx.fillRect(0, 0, vw, vh);
          ctx.restore();
          break;
        }
        case CMD_PUSH_CLIP: {
          const x = view.getFloat32(pos, true);
          const y = view.getFloat32(pos + 4, true);
          const w = view.getFloat32(pos + 8, true);
          const h = view.getFloat32(pos + 12, true);
          pos += 16;
          ctx.save();
          ctx.beginPath();
          ctx.rect(x, y, w, h);
          ctx.clip();
          this.clipDepth++;
          break;
        }
        case CMD_POP_CLIP: {
          if (this.clipDepth > 0) {
            ctx.restore();
            this.clipDepth--;
          }
          break;
        }
        case CMD_SET_CAMERA: {
          const cx = view.getFloat32(pos, true);
          const cy = view.getFloat32(pos + 4, true);
          const zoom = view.getFloat32(pos + 8, true);
          const rot = view.getFloat32(pos + 12, true);
          pos += 16;
          if (this.cameraActive) {
            ctx.restore();
          }
          ctx.save();
          ctx.translate(vw * 0.5, vh * 0.5);
          ctx.scale(zoom, zoom);
          ctx.rotate(-rot);
          ctx.translate(-cx, -cy);
          this.cameraActive = true;
          break;
        }
        case CMD_RESET_CAMERA: {
          if (this.cameraActive) {
            ctx.restore();
            this.cameraActive = false;
          }
          break;
        }
        case CMD_RECT: {
          const x = view.getFloat32(pos, true);
          const y = view.getFloat32(pos + 4, true);
          const w = view.getFloat32(pos + 8, true);
          const h = view.getFloat32(pos + 12, true);
          const rgba = view.getUint32(pos + 16, true);
          const radius = view.getFloat32(pos + 20, true);
          pos += 24;
          traceRoundedRect(ctx, x, y, w, h, radius);
          ctx.fillStyle = rgbaU32ToCss(rgba);
          ctx.fill();
          break;
        }
        case CMD_RECT_OUTLINE: {
          const x = view.getFloat32(pos, true);
          const y = view.getFloat32(pos + 4, true);
          const w = view.getFloat32(pos + 8, true);
          const h = view.getFloat32(pos + 12, true);
          const thickness = view.getFloat32(pos + 16, true);
          const rgba = view.getUint32(pos + 20, true);
          const radius = view.getFloat32(pos + 24, true);
          pos += 28;
          traceRoundedRect(ctx, x, y, w, h, radius);
          ctx.strokeStyle = rgbaU32ToCss(rgba);
          ctx.lineWidth = thickness;
          ctx.stroke();
          break;
        }
        case CMD_CIRCLE: {
          const cx = view.getFloat32(pos, true);
          const cy = view.getFloat32(pos + 4, true);
          const r = view.getFloat32(pos + 8, true);
          const rgba = view.getUint32(pos + 12, true);
          pos += 16;
          ctx.beginPath();
          ctx.arc(cx, cy, Math.max(0, r), 0, Math.PI * 2);
          ctx.fillStyle = rgbaU32ToCss(rgba);
          ctx.fill();
          break;
        }
        case CMD_LINE: {
          const x1 = view.getFloat32(pos, true);
          const y1 = view.getFloat32(pos + 4, true);
          const x2 = view.getFloat32(pos + 8, true);
          const y2 = view.getFloat32(pos + 12, true);
          const thickness = view.getFloat32(pos + 16, true);
          const rgba = view.getUint32(pos + 20, true);
          pos += 24;
          ctx.beginPath();
          ctx.moveTo(x1, y1);
          ctx.lineTo(x2, y2);
          ctx.strokeStyle = rgbaU32ToCss(rgba);
          ctx.lineWidth = thickness;
          ctx.lineCap = "round";
          ctx.stroke();
          break;
        }
        case CMD_SPRITE: {
          const texId = view.getUint32(pos, true);
          const sx = view.getFloat32(pos + 4, true);
          const sy = view.getFloat32(pos + 8, true);
          const sw = view.getFloat32(pos + 12, true);
          const sh = view.getFloat32(pos + 16, true);
          const dx = view.getFloat32(pos + 20, true);
          const dy = view.getFloat32(pos + 24, true);
          const dw = view.getFloat32(pos + 28, true);
          const dh = view.getFloat32(pos + 32, true);
          const rot = view.getFloat32(pos + 36, true);
          const flipFlags = view.getUint8(pos + 40);
          const tintRgba = view.getUint32(pos + 41, true);
          pos += 45;

          const img = this.textures.get(texId);
          ctx.save();
          ctx.translate(dx + dw * 0.5, dy + dh * 0.5);
          if (rot !== 0) ctx.rotate(rot);
          const fx = (flipFlags & FLIP_X) ? -1 : 1;
          const fy = (flipFlags & FLIP_Y) ? -1 : 1;
          if (fx !== 1 || fy !== 1) ctx.scale(fx, fy);

          const alpha = (tintRgba & 0xff) / 255;
          ctx.globalAlpha *= alpha;

          if (img) {
            ctx.drawImage(img, sx, sy, sw, sh, -dw * 0.5, -dh * 0.5, dw, dh);
          } else {
            ctx.fillStyle = rgbaU32ToCss(tintRgba === 0xffffffff ? 0x9b59b6ff : tintRgba);
            ctx.fillRect(-dw * 0.5, -dh * 0.5, dw, dh);
          }
          ctx.restore();
          break;
        }
        case CMD_TEXT: {
          const x = view.getFloat32(pos, true);
          const y = view.getFloat32(pos + 4, true);
          const fontSize = view.getFloat32(pos + 8, true);
          const align = view.getUint8(pos + 12);
          const rgba = view.getUint32(pos + 13, true);
          const textLen = view.getUint16(pos + 17, true);
          const textBytes = bytes.subarray(pos + 19, pos + 19 + textLen);
          pos += 19 + textLen;
          const str = textDecoder.decode(textBytes);

          ctx.font = `600 ${Math.max(8, fontSize)}px ui-sans-serif, system-ui, -apple-system, sans-serif`;
          ctx.fillStyle = rgbaU32ToCss(rgba);
          ctx.textAlign = align === ALIGN_CENTER ? "center" : align === ALIGN_RIGHT ? "right" : "left";
          ctx.textBaseline = "alphabetic";
          ctx.fillText(str, x, y);
          break;
        }
        case CMD_AUDIO_PLAY: {
          const soundId = view.getUint32(pos, true);
          const volume = view.getFloat32(pos + 4, true);
          const loopFlag = view.getUint8(pos + 8) !== 0;
          pos += 9;
          this.playSound(soundId, volume, loopFlag);
          break;
        }
        case CMD_AUDIO_STOP: {
          const soundId = view.getUint32(pos, true);
          pos += 4;
          this.stopSound(soundId);
          break;
        }
        default:
          resetAllTransforms();
          throw new Error(`clever-gfx: unknown opcode ${op} at offset ${pos - 1}`);
      }
    }

    resetAllTransforms();
    return {
      cmdCount,
      executed,
      byteLength: bytes.byteLength,
      drawCalls: executed,
      instances: executed,
      renderer: "canvas2d",
    };
  }

  dispose() {
    this.textures.clear();
  }
}

// ---- Auto-Selecting Renderer Factory (`"auto" | "webgl2" | "canvas2d"`) -------------------

export function createRenderer(canvas, options = {}) {
  const mode = options.renderer || "auto";
  if (mode === "canvas2d") {
    return new CleverGfxRenderer(canvas);
  }
  if (mode === "webgl2") {
    return new WebGL2Renderer(canvas, options);
  }
  // "auto": prefer GPU-batched WebGL2 with seamless Canvas2D fallback
  try {
    return new WebGL2Renderer(canvas, options);
  } catch (err) {
    console.warn("clever-gfx: WebGL2 unavailable, falling back to Canvas2D:", err);
    return new CleverGfxRenderer(canvas);
  }
}

// ---- Browser Input Capture -> Binary INP1 Packet Encoder ----------------------------------

export class InputCapture {
  constructor(canvas) {
    this.canvas = null;
    this.keysDown = new Set();
    this.mouseX = 0;
    this.mouseY = 0;
    this.mouseButtons = 0;
    this.wheelX = 0;
    this.wheelY = 0;
    this.touches = [];
    this.textQueue = [];

    this._onKeyDown = (e) => {
      if (e.keyCode) this.keysDown.add(e.keyCode & 0xffff);
      if (e.key && e.key.length === 1) {
        const cp = e.key.codePointAt(0);
        if (cp !== undefined) this.textQueue.push(cp >>> 0);
      }
    };
    this._onKeyUp = (e) => {
      if (e.keyCode) this.keysDown.delete(e.keyCode & 0xffff);
    };
    this._onMouseMove = (e) => {
      if (!this.canvas) return;
      const rect = this.canvas.getBoundingClientRect();
      this.mouseX = (e.clientX - rect.left) * (this.canvas.width / Math.max(1, rect.width));
      this.mouseY = (e.clientY - rect.top) * (this.canvas.height / Math.max(1, rect.height));
    };
    this._onMouseDown = (e) => {
      this._onMouseMove(e);
      if (e.button === 0) this.mouseButtons |= MOUSE_BIT_LEFT;
      if (e.button === 1) this.mouseButtons |= MOUSE_BIT_MIDDLE;
      if (e.button === 2) this.mouseButtons |= MOUSE_BIT_RIGHT;
    };
    this._onMouseUp = (e) => {
      if (e.button === 0) this.mouseButtons &= ~MOUSE_BIT_LEFT;
      if (e.button === 1) this.mouseButtons &= ~MOUSE_BIT_MIDDLE;
      if (e.button === 2) this.mouseButtons &= ~MOUSE_BIT_RIGHT;
    };
    this._onWheel = (e) => {
      this.wheelX += e.deltaX;
      this.wheelY += e.deltaY;
    };
    this._onTouch = (phase) => (e) => {
      if (!this.canvas) return;
      const rect = this.canvas.getBoundingClientRect();
      for (const t of e.changedTouches) {
        const x = (t.clientX - rect.left) * (this.canvas.width / Math.max(1, rect.width));
        const y = (t.clientY - rect.top) * (this.canvas.height / Math.max(1, rect.height));
        this.touches.push({ id: t.identifier >>> 0, x, y, phase });
        if (phase === TOUCH_DOWN || phase === TOUCH_MOVE) {
          this.mouseX = x;
          this.mouseY = y;
        }
      }
    };

    this._onTouchStart = this._onTouch(TOUCH_DOWN);
    this._onTouchMove = this._onTouch(TOUCH_MOVE);
    this._onTouchEnd = this._onTouch(TOUCH_UP);
    this._onTouchCancel = this._onTouch(TOUCH_CANCEL);

    window.addEventListener("keydown", this._onKeyDown);
    window.addEventListener("keyup", this._onKeyUp);
    window.addEventListener("mouseup", this._onMouseUp);
    this.attachCanvas(canvas);
  }

  attachCanvas(canvas) {
    if (this.canvas) {
      this.canvas.removeEventListener("mousemove", this._onMouseMove);
      this.canvas.removeEventListener("mousedown", this._onMouseDown);
      this.canvas.removeEventListener("wheel", this._onWheel);
      this.canvas.removeEventListener("touchstart", this._onTouchStart);
      this.canvas.removeEventListener("touchmove", this._onTouchMove);
      this.canvas.removeEventListener("touchend", this._onTouchEnd);
      this.canvas.removeEventListener("touchcancel", this._onTouchCancel);
    }
    this.canvas = canvas;
    if (canvas) {
      canvas.addEventListener("mousemove", this._onMouseMove);
      canvas.addEventListener("mousedown", this._onMouseDown);
      canvas.addEventListener("wheel", this._onWheel, { passive: true });
      canvas.addEventListener("touchstart", this._onTouchStart, { passive: true });
      canvas.addEventListener("touchmove", this._onTouchMove, { passive: true });
      canvas.addEventListener("touchend", this._onTouchEnd, { passive: true });
      canvas.addEventListener("touchcancel", this._onTouchCancel, { passive: true });
    }
  }

  encodeInputPacket() {
    const keys = Array.from(this.keysDown).slice(0, 255);
    const touches = this.touches.slice(0, 255);
    const text = this.textQueue.slice(0, 255);
    const total = INP_HEADER_LEN + keys.length * 2 + touches.length * 13 + text.length * 4;
    const buf = new Uint8Array(total);
    const view = new DataView(buf.buffer);

    view.setUint32(0, INP_MAGIC, true);
    view.setFloat32(4, this.mouseX, true);
    view.setFloat32(8, this.mouseY, true);
    view.setFloat32(12, this.wheelX, true);
    view.setFloat32(16, this.wheelY, true);
    view.setUint8(20, this.mouseButtons & 0xff);
    view.setUint8(21, keys.length);
    view.setUint8(22, touches.length);
    view.setUint8(23, text.length);

    let p = INP_HEADER_LEN;
    for (const k of keys) {
      view.setUint16(p, k, true);
      p += 2;
    }
    for (const t of touches) {
      view.setUint32(p, t.id, true);
      view.setFloat32(p + 4, t.x, true);
      view.setFloat32(p + 8, t.y, true);
      view.setUint8(p + 12, t.phase);
      p += 13;
    }
    for (const cp of text) {
      view.setUint32(p, cp, true);
      p += 4;
    }

    this.wheelX = 0;
    this.wheelY = 0;
    this.touches.length = 0;
    this.textQueue.length = 0;
    return buf;
  }
}

// ---- CleverLang 0.4.3 WASM & JS Module Loaders --------------------------------------------

export async function loadCleverGfxWasm(wasmUrl, imports = {}) {
  const resp = await fetch(wasmUrl);
  if (!resp.ok) throw new Error(`HTTP ${resp.status} loading ${wasmUrl}`);
  const bytes = await resp.arrayBuffer();
  const { instance } = await WebAssembly.instantiate(bytes, imports);
  const exp = instance.exports;

  const readAndDropBytes = (handle) => {
    const ptr = exp.clv_bytes_data(handle) >>> 0;
    const len = Number(exp.clv_bytes_len(handle));
    const out = new Uint8Array(exp.memory.buffer, ptr, len).slice();
    exp.clv_drop(handle);
    return out;
  };

  const allocBytes = (u8) => {
    const h = exp.clv_bytes_new(BigInt(u8.byteLength));
    const ptr = exp.clv_bytes_data(h) >>> 0;
    new Uint8Array(exp.memory.buffer, ptr, u8.byteLength).set(u8);
    return h;
  };

  const renderFn = exp.renderDemoFrame || exp.renderShowcaseFrame;

  return {
    backend: "wasm",
    exports: exp,
    allocBytes,
    dropHandle: (h) => exp.clv_drop(h),
    renderDemoFrame(width, height, mouseX, mouseY, mouseDown, dt) {
      const h = renderFn(
        f32ToU32Bits(width),
        f32ToU32Bits(height),
        f32ToU32Bits(mouseX),
        f32ToU32Bits(mouseY),
        mouseDown ? 1 : 0,
        f32ToU32Bits(dt)
      );
      return readAndDropBytes(h);
    },
  };
}

export async function loadCleverGfxJs(jsModuleUrl) {
  const mod = await import(jsModuleUrl);
  const inst = mod.instantiate ? mod.instantiate() : mod.default();
  const renderFn = inst.api.renderDemoFrame || inst.api.renderShowcaseFrame;
  return {
    backend: "js",
    exports: inst.exports,
    renderDemoFrame(width, height, mouseX, mouseY, mouseDown, dt) {
      return renderFn(width, height, mouseX, mouseY, Boolean(mouseDown), dt);
    },
  };
}
