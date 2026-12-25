// clever-gfx WebGL2 GPU-Batched & Instanced Renderer (`WebGL2Renderer`)
//
// Executes CGFX v1 binary command streams on the GPU using instanced quad batching:
//   - Rounded rects & outlines via exact SDF fragment shader with `fwidth` AA
//   - Circles via exact circle SDF
//   - Thick round-capped lines via rotated capsule quads
//   - Textured sprites with UV sub-rects, rotation, FLIP_X/FLIP_Y, and full RGBA tint
//   - Nested `PUSH_CLIP` / `POP_CLIP` via `gl.scissor` intersection stack
//   - `SET_CAMERA` / `RESET_CAMERA` in GPU vertex shader
//   - HiDPI cached glyph/text-run WebGL2 textures composited in exact Z-order

import {
  CGFX_MAGIC,
  CGFX_VERSION,
  CGFX_HEADER_LEN,
  CMD_CLEAR,
  CMD_PUSH_CLIP,
  CMD_POP_CLIP,
  CMD_SET_CAMERA,
  CMD_RESET_CAMERA,
  CMD_RECT,
  CMD_RECT_OUTLINE,
  CMD_CIRCLE,
  CMD_LINE,
  CMD_SPRITE,
  CMD_TEXT,
  CMD_AUDIO_PLAY,
  CMD_AUDIO_STOP,
  ALIGN_CENTER,
  ALIGN_RIGHT,
  FLIP_X,
  FLIP_Y,
  WebAudioEngine,
  createProceduralDemoSpriteMap,
  loadAssetManifest,
} from "./clever_gfx_bridge.mjs";

const textDecoder = new TextDecoder("utf-8");

const FLOATS_PER_INSTANCE = 16;
const MAX_BATCH_INSTANCES = 4096;
const MAX_TEXT_CACHE_ENTRIES = 512;

const SHAPE_RECT = 0.0;
const SHAPE_RECT_OUTLINE = 1.0;
const SHAPE_CIRCLE = 2.0;
const SHAPE_SPRITE = 3.0;

const VERT_SRC = `#version 300 es
precision highp float;

layout(location = 0) in vec2 a_corner;
layout(location = 1) in vec4 a_dst;    // x, y, w, h
layout(location = 2) in vec4 a_uv;     // u0, v0, u1, v1
layout(location = 3) in vec4 a_color;  // r, g, b, a (0..1)
layout(location = 4) in vec4 a_params; // shapeType, radius, thickness, rot

uniform vec2 u_viewport;
uniform vec4 u_camera;    // cx, cy, zoom, rot
uniform float u_useCamera;

out vec2 v_localPos;
out vec2 v_halfSize;
out vec2 v_uv;
out vec4 v_color;
out vec4 v_params;

void main() {
  float shapeType = a_params.x;
  float thickness = a_params.z;
  float rot = a_params.w;

  vec2 halfSize = a_dst.zw * 0.5;
  float pad = 0.0;
  if (shapeType < 2.5) {
    pad = (shapeType > 0.5 && shapeType < 1.5) ? (thickness * 0.5 + 1.5) : 1.5;
  }

  vec2 expandedHalf = halfSize + vec2(pad);
  vec2 localPos = (a_corner * 2.0 - 1.0) * expandedHalf;

  float c = cos(rot);
  float s = sin(rot);
  vec2 rotated = vec2(
    localPos.x * c - localPos.y * s,
    localPos.x * s + localPos.y * c
  );

  vec2 pos = a_dst.xy + halfSize + rotated;

  if (u_useCamera > 0.5) {
    vec2 rel = pos - u_camera.xy;
    float cc = cos(-u_camera.w);
    float cs = sin(-u_camera.w);
    vec2 camRot = vec2(rel.x * cc - rel.y * cs, rel.x * cs + rel.y * cc);
    pos = camRot * u_camera.z + u_viewport * 0.5;
  }

  vec2 ndc = vec2(
    (pos.x / max(u_viewport.x, 1.0)) * 2.0 - 1.0,
    1.0 - (pos.y / max(u_viewport.y, 1.0)) * 2.0
  );

  gl_Position = vec4(ndc, 0.0, 1.0);
  v_localPos = localPos;
  v_halfSize = halfSize;
  v_uv = mix(a_uv.xy, a_uv.zw, a_corner);
  v_color = a_color;
  v_params = a_params;
}
`;

const FRAG_SRC = `#version 300 es
precision highp float;

in vec2 v_localPos;
in vec2 v_halfSize;
in vec2 v_uv;
in vec4 v_color;
in vec4 v_params;

uniform sampler2D u_tex;

out vec4 outColor;

float sdRoundedBox(vec2 p, vec2 b, float r) {
  float cr = clamp(r, 0.0, min(b.x, b.y));
  vec2 q = abs(p) - b + vec2(cr);
  return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - cr;
}

void main() {
  float shapeType = v_params.x;
  vec4 col = v_color;

  if (shapeType < 0.5) {
    // Filled rounded rect (or rotated capsule line)
    float d = sdRoundedBox(v_localPos, v_halfSize, v_params.y);
    float aa = max(fwidth(d), 0.75);
    float alpha = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, d);
    col.a *= alpha;
  } else if (shapeType < 1.5) {
    // Rounded rect outline
    float d = sdRoundedBox(v_localPos, v_halfSize, v_params.y);
    float halfThick = max(v_params.z * 0.5, 0.5);
    float ring = abs(d) - halfThick;
    float aa = max(fwidth(ring), 0.75);
    float alpha = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, ring);
    col.a *= alpha;
  } else if (shapeType < 2.5) {
    // Filled circle SDF
    float d = length(v_localPos) - v_params.y;
    float aa = max(fwidth(d), 0.75);
    float alpha = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, d);
    col.a *= alpha;
  } else {
    // Textured sprite / cached HiDPI text quad
    vec4 texel = texture(u_tex, v_uv);
    col = texel * v_color;
  }

  if (col.a <= 0.001) {
    discard;
  }
  outColor = col;
}
`;

function compileShader(gl, type, src) {
  const sh = gl.createShader(type);
  if (!sh) throw new Error("clever-gfx webgl2: failed to create shader");
  gl.shaderSource(sh, src);
  gl.compileShader(sh);
  if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) {
    const info = gl.getShaderInfoLog(sh) || "unknown error";
    gl.deleteShader(sh);
    throw new Error(`clever-gfx webgl2 shader compile error: ${info}`);
  }
  return sh;
}

function createProgram(gl, vertSrc, fragSrc) {
  const vs = compileShader(gl, gl.VERTEX_SHADER, vertSrc);
  const fs = compileShader(gl, gl.FRAGMENT_SHADER, fragSrc);
  const prog = gl.createProgram();
  gl.attachShader(prog, vs);
  gl.attachShader(prog, fs);
  gl.linkProgram(prog);
  gl.deleteShader(vs);
  gl.deleteShader(fs);
  if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) {
    const info = gl.getProgramInfoLog(prog) || "unknown link error";
    gl.deleteProgram(prog);
    throw new Error(`clever-gfx webgl2 program link error: ${info}`);
  }
  return prog;
}

export class WebGL2Renderer {
  constructor(canvas, options = {}) {
    this.canvas = canvas;
    this.backendName = "webgl2";
    const gl = canvas.getContext("webgl2", {
      alpha: false,
      antialias: false,
      depth: false,
      stencil: false,
      premultipliedAlpha: false,
      preserveDrawingBuffer: false,
      ...options.contextAttributes,
    });
    if (!gl) {
      throw new Error("clever-gfx: WebGL2 context unavailable");
    }
    this.gl = gl;
    this.audio = new WebAudioEngine();
    this.textures = new Map(); // texId -> { glTex, width, height }
    this.textCache = new Map(); // key -> { glTex, width, height, baseline }
    this.textCanvas = document.createElement("canvas");
    this.textCtx = this.textCanvas.getContext("2d");
    this.dpr = Math.min(typeof window !== "undefined" ? (window.devicePixelRatio || 1) : 1, 2);

    this.program = createProgram(gl, VERT_SRC, FRAG_SRC);
    this.uViewport = gl.getUniformLocation(this.program, "u_viewport");
    this.uCamera = gl.getUniformLocation(this.program, "u_camera");
    this.uUseCamera = gl.getUniformLocation(this.program, "u_useCamera");
    this.uTex = gl.getUniformLocation(this.program, "u_tex");

    // 1x1 solid white fallback texture for untextured / missing sprite draws
    this.whiteTex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, this.whiteTex);
    gl.texImage2D(
      gl.TEXTURE_2D,
      0,
      gl.RGBA,
      1,
      1,
      0,
      gl.RGBA,
      gl.UNSIGNED_BYTE,
      new Uint8Array([255, 255, 255, 255])
    );
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);

    // Instanced VAO: static unit quad + dynamic instance buffer
    this.vao = gl.createVertexArray();
    gl.bindVertexArray(this.vao);

    this.quadVbo = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, this.quadVbo);
    gl.bufferData(
      gl.ARRAY_BUFFER,
      new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]),
      gl.STATIC_DRAW
    );
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);

    this.instanceData = new Float32Array(MAX_BATCH_INSTANCES * FLOATS_PER_INSTANCE);
    this.instanceCount = 0;
    this.instanceVbo = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, this.instanceVbo);
    gl.bufferData(gl.ARRAY_BUFFER, this.instanceData.byteLength, gl.DYNAMIC_DRAW);

    const stride = FLOATS_PER_INSTANCE * 4;
    for (let i = 0; i < 4; i++) {
      const loc = i + 1;
      gl.enableVertexAttribArray(loc);
      gl.vertexAttribPointer(loc, 4, gl.FLOAT, false, stride, i * 16);
      gl.vertexAttribDivisor(loc, 1);
    }

    gl.bindVertexArray(null);

    this.boundGlTex = this.whiteTex;
    this.cameraActive = false;
    this.camera = { cx: 0, cy: 0, zoom: 1, rot: 0 };
    this.clipStack = [];
    this.frameDrawCalls = 0;
    this.frameInstances = 0;
  }

  ensureAudioContext() {
    return this.audio.ensureAudioContext();
  }

  playSound(soundId, volume, loopFlag) {
    this.audio.playSound(soundId, volume, loopFlag);
  }

  stopSound(soundId) {
    this.audio.stopSound(soundId);
  }

  async loadSound(soundId, url) {
    return this.audio.loadSound(soundId, url);
  }

  registerTexture(texId, imageSource, options = {}) {
    const gl = this.gl;
    const key = texId >>> 0;
    const prev = this.textures.get(key);
    if (prev && prev.glTex) {
      gl.deleteTexture(prev.glTex);
    }
    const glTex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, glTex);
    gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, imageSource);
    const filter = options.smooth ? gl.LINEAR : gl.NEAREST;
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    const width = imageSource.width || imageSource.naturalWidth || 1;
    const height = imageSource.height || imageSource.naturalHeight || 1;
    this.textures.set(key, { glTex, width, height });
  }

  async loadTexture(texId, url, options = {}) {
    const resp = await fetch(url);
    if (!resp.ok) throw new Error(`clever-gfx: failed to load texture ${url} (${resp.status})`);
    const blob = await resp.blob();
    const bmp = await createImageBitmap(blob);
    this.registerTexture(texId, bmp, options);
    return bmp;
  }

  async loadManifest(manifestOrUrl) {
    return loadAssetManifest(this, manifestOrUrl);
  }

  registerProceduralDemoSprites() {
    const sprites = createProceduralDemoSpriteMap();
    for (const [id, canvas] of sprites.entries()) {
      this.registerTexture(id, canvas, { smooth: false });
    }
  }

  _flushBatch() {
    if (this.instanceCount === 0) return;
    const gl = this.gl;
    gl.bindTexture(gl.TEXTURE_2D, this.boundGlTex || this.whiteTex);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.instanceVbo);
    gl.bufferSubData(
      gl.ARRAY_BUFFER,
      0,
      this.instanceData.subarray(0, this.instanceCount * FLOATS_PER_INSTANCE)
    );
    gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, this.instanceCount);
    this.frameDrawCalls++;
    this.frameInstances += this.instanceCount;
    this.instanceCount = 0;
  }

  _ensureTextureForSprite(glTex) {
    if (this.boundGlTex !== glTex) {
      this._flushBatch();
      this.boundGlTex = glTex;
    }
  }

  _pushInstance(x, y, w, h, u0, v0, u1, v1, rgba, shapeType, radius, thickness, rot) {
    if (this.instanceCount >= MAX_BATCH_INSTANCES) {
      this._flushBatch();
    }
    const base = this.instanceCount * FLOATS_PER_INSTANCE;
    const buf = this.instanceData;
    buf[base + 0] = x;
    buf[base + 1] = y;
    buf[base + 2] = w;
    buf[base + 3] = h;
    buf[base + 4] = u0;
    buf[base + 5] = v0;
    buf[base + 6] = u1;
    buf[base + 7] = v1;
    buf[base + 8] = ((rgba >>> 24) & 0xff) / 255;
    buf[base + 9] = ((rgba >>> 16) & 0xff) / 255;
    buf[base + 10] = ((rgba >>> 8) & 0xff) / 255;
    buf[base + 11] = (rgba & 0xff) / 255;
    buf[base + 12] = shapeType;
    buf[base + 13] = radius;
    buf[base + 14] = thickness;
    buf[base + 15] = rot;
    this.instanceCount++;
  }

  _syncCameraUniforms() {
    const gl = this.gl;
    gl.uniform4f(this.uCamera, this.camera.cx, this.camera.cy, this.camera.zoom, this.camera.rot);
    gl.uniform1f(this.uUseCamera, this.cameraActive ? 1.0 : 0.0);
  }

  _applyScissor() {
    const gl = this.gl;
    const vh = this.canvas.height;
    if (this.clipStack.length === 0) {
      gl.disable(gl.SCISSOR_TEST);
      return;
    }
    const c = this.clipStack[this.clipStack.length - 1];
    const sx = Math.max(0, Math.floor(c.x));
    const sy = Math.max(0, Math.floor(vh - (c.y + c.h)));
    const sw = Math.max(0, Math.ceil(c.w));
    const sh = Math.max(0, Math.ceil(c.h));
    gl.enable(gl.SCISSOR_TEST);
    gl.scissor(sx, sy, sw, sh);
  }

  _worldToScreen(px, py) {
    if (!this.cameraActive) return { x: px, y: py };
    const rx = px - this.camera.cx;
    const ry = py - this.camera.cy;
    const c = Math.cos(-this.camera.rot);
    const s = Math.sin(-this.camera.rot);
    const tx = rx * c - ry * s;
    const ty = rx * s + ry * c;
    return {
      x: tx * this.camera.zoom + this.canvas.width * 0.5,
      y: ty * this.camera.zoom + this.canvas.height * 0.5,
    };
  }

  _getTextTexture(str, fontSize) {
    const clampedSize = Math.max(8, fontSize);
    const key = `${Math.round(clampedSize * 4)}|${str}`;
    const cached = this.textCache.get(key);
    if (cached) return cached;

    const gl = this.gl;
    const scale = this.dpr;
    const fontStr = `600 ${clampedSize * scale}px ui-sans-serif, system-ui, -apple-system, sans-serif`;
    const tctx = this.textCtx;
    tctx.font = fontStr;
    const metrics = tctx.measureText(str);
    const padX = Math.ceil(4 * scale);
    const ascent = Math.ceil(metrics.actualBoundingBoxAscent || clampedSize * 0.85 * scale);
    const descent = Math.ceil(metrics.actualBoundingBoxDescent || clampedSize * 0.25 * scale);
    const pixW = Math.max(2, Math.ceil(metrics.width) + padX * 2);
    const pixH = Math.max(2, ascent + descent + Math.ceil(4 * scale));

    this.textCanvas.width = pixW;
    this.textCanvas.height = pixH;
    tctx.clearRect(0, 0, pixW, pixH);
    tctx.font = fontStr;
    tctx.fillStyle = "#ffffff";
    tctx.textAlign = "left";
    tctx.textBaseline = "alphabetic";
    const baselinePx = ascent + Math.ceil(2 * scale);
    tctx.fillText(str, padX, baselinePx);

    // LRU eviction when cache fills
    if (this.textCache.size >= MAX_TEXT_CACHE_ENTRIES) {
      const oldestKey = this.textCache.keys().next().value;
      const oldest = this.textCache.get(oldestKey);
      if (oldest && oldest.glTex) gl.deleteTexture(oldest.glTex);
      this.textCache.delete(oldestKey);
    }

    const glTex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, glTex);
    gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, this.textCanvas);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);

    const entry = {
      glTex,
      width: pixW / scale,
      height: pixH / scale,
      padX: padX / scale,
      baseline: baselinePx / scale,
      textWidth: metrics.width / scale,
    };
    this.textCache.set(key, entry);
    return entry;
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

    const gl = this.gl;
    const vw = this.canvas.width;
    const vh = this.canvas.height;

    this.instanceCount = 0;
    this.frameDrawCalls = 0;
    this.frameInstances = 0;
    this.cameraActive = false;
    this.camera = { cx: 0, cy: 0, zoom: 1, rot: 0 };
    this.clipStack.length = 0;
    this.boundGlTex = this.whiteTex;

    gl.viewport(0, 0, vw, vh);
    gl.disable(gl.DEPTH_TEST);
    gl.disable(gl.CULL_FACE);
    gl.disable(gl.SCISSOR_TEST);
    gl.enable(gl.BLEND);
    gl.blendFuncSeparate(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);

    gl.useProgram(this.program);
    gl.bindVertexArray(this.vao);
    gl.activeTexture(gl.TEXTURE0);
    gl.uniform1i(this.uTex, 0);
    gl.uniform2f(this.uViewport, vw, vh);
    this._syncCameraUniforms();

    let pos = CGFX_HEADER_LEN;
    let executed = 0;

    while (pos < bytes.byteLength) {
      const op = view.getUint8(pos);
      pos += 1;
      executed += 1;

      switch (op) {
        case CMD_CLEAR: {
          const rgba = view.getUint32(pos, true);
          pos += 4;
          this._flushBatch();
          const r = ((rgba >>> 24) & 0xff) / 255;
          const g = ((rgba >>> 16) & 0xff) / 255;
          const b = ((rgba >>> 8) & 0xff) / 255;
          const a = (rgba & 0xff) / 255;
          gl.disable(gl.SCISSOR_TEST);
          gl.clearColor(r, g, b, a);
          gl.clear(gl.COLOR_BUFFER_BIT);
          this._applyScissor();
          break;
        }
        case CMD_PUSH_CLIP: {
          const x = view.getFloat32(pos, true);
          const y = view.getFloat32(pos + 4, true);
          const w = view.getFloat32(pos + 8, true);
          const h = view.getFloat32(pos + 12, true);
          pos += 16;
          this._flushBatch();

          let nx = x, ny = y, nw = w, nh = h;
          if (this.cameraActive) {
            const p0 = this._worldToScreen(x, y);
            const p1 = this._worldToScreen(x + w, y);
            const p2 = this._worldToScreen(x, y + h);
            const p3 = this._worldToScreen(x + w, y + h);
            const minX = Math.min(p0.x, p1.x, p2.x, p3.x);
            const maxX = Math.max(p0.x, p1.x, p2.x, p3.x);
            const minY = Math.min(p0.y, p1.y, p2.y, p3.y);
            const maxY = Math.max(p0.y, p1.y, p2.y, p3.y);
            nx = minX;
            ny = minY;
            nw = maxX - minX;
            nh = maxY - minY;
          }
          if (this.clipStack.length > 0) {
            const parent = this.clipStack[this.clipStack.length - 1];
            const ix0 = Math.max(parent.x, nx);
            const iy0 = Math.max(parent.y, ny);
            const ix1 = Math.min(parent.x + parent.w, nx + nw);
            const iy1 = Math.min(parent.y + parent.h, ny + nh);
            nx = ix0;
            ny = iy0;
            nw = Math.max(0, ix1 - ix0);
            nh = Math.max(0, iy1 - iy0);
          }
          this.clipStack.push({ x: nx, y: ny, w: nw, h: nh });
          this._applyScissor();
          break;
        }
        case CMD_POP_CLIP: {
          this._flushBatch();
          if (this.clipStack.length > 0) {
            this.clipStack.pop();
          }
          this._applyScissor();
          break;
        }
        case CMD_SET_CAMERA: {
          const cx = view.getFloat32(pos, true);
          const cy = view.getFloat32(pos + 4, true);
          const zoom = view.getFloat32(pos + 8, true);
          const rot = view.getFloat32(pos + 12, true);
          pos += 16;
          this._flushBatch();
          this.camera = { cx, cy, zoom, rot };
          this.cameraActive = true;
          this._syncCameraUniforms();
          break;
        }
        case CMD_RESET_CAMERA: {
          this._flushBatch();
          this.cameraActive = false;
          this._syncCameraUniforms();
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
          if (w > 0 && h > 0) {
            this._pushInstance(x, y, w, h, 0, 0, 1, 1, rgba, SHAPE_RECT, radius, 0, 0);
          }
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
          if (w > 0 && h > 0 && thickness > 0) {
            this._pushInstance(x, y, w, h, 0, 0, 1, 1, rgba, SHAPE_RECT_OUTLINE, radius, thickness, 0);
          }
          break;
        }
        case CMD_CIRCLE: {
          const cx = view.getFloat32(pos, true);
          const cy = view.getFloat32(pos + 4, true);
          const r = view.getFloat32(pos + 8, true);
          const rgba = view.getUint32(pos + 12, true);
          pos += 16;
          if (r > 0) {
            this._pushInstance(cx - r, cy - r, r * 2, r * 2, 0, 0, 1, 1, rgba, SHAPE_CIRCLE, r, 0, 0);
          }
          break;
        }
        case CMD_LINE: {
          const x1 = view.getFloat32(pos, true);
          const y1 = view.getFloat32(pos + 4, true);
          const x2 = view.getFloat32(pos + 8, true);
          const y2 = view.getFloat32(pos + 12, true);
          const thickness = Math.max(0.5, view.getFloat32(pos + 16, true));
          const rgba = view.getUint32(pos + 20, true);
          pos += 24;
          const dx = x2 - x1;
          const dy = y2 - y1;
          const len = Math.hypot(dx, dy);
          const angle = Math.atan2(dy, dx);
          const midX = (x1 + x2) * 0.5;
          const midY = (y1 + y2) * 0.5;
          const totalLen = len + thickness;
          this._pushInstance(
            midX - totalLen * 0.5,
            midY - thickness * 0.5,
            totalLen,
            thickness,
            0, 0, 1, 1,
            rgba,
            SHAPE_RECT,
            thickness * 0.5,
            0,
            angle
          );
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

          const tex = this.textures.get(texId);
          if (tex) {
            this._ensureTextureForSprite(tex.glTex);
            let u0 = sx / tex.width;
            let v0 = sy / tex.height;
            let u1 = (sx + sw) / tex.width;
            let v1 = (sy + sh) / tex.height;
            if (flipFlags & FLIP_X) {
              const tmp = u0; u0 = u1; u1 = tmp;
            }
            if (flipFlags & FLIP_Y) {
              const tmp = v0; v0 = v1; v1 = tmp;
            }
            this._pushInstance(dx, dy, dw, dh, u0, v0, u1, v1, tintRgba, SHAPE_SPRITE, 0, 0, rot);
          } else {
            const fallbackColor = tintRgba === 0xffffffff ? 0x9b59b6ff : tintRgba;
            this._pushInstance(dx, dy, dw, dh, 0, 0, 1, 1, fallbackColor, SHAPE_RECT, 0, 0, rot);
          }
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

          if (textLen > 0) {
            const str = textDecoder.decode(textBytes);
            const entry = this._getTextTexture(str, fontSize);
            this._ensureTextureForSprite(entry.glTex);
            let drawX = x - entry.padX;
            if (align === ALIGN_CENTER) {
              drawX = x - entry.textWidth * 0.5 - entry.padX;
            } else if (align === ALIGN_RIGHT) {
              drawX = x - entry.textWidth - entry.padX;
            }
            const drawY = y - entry.baseline;
            this._pushInstance(
              drawX,
              drawY,
              entry.width,
              entry.height,
              0, 0, 1, 1,
              rgba,
              SHAPE_SPRITE,
              0, 0, 0
            );
          }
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
          this._flushBatch();
          gl.bindVertexArray(null);
          throw new Error(`clever-gfx: unknown opcode ${op} at offset ${pos - 1}`);
      }
    }

    this._flushBatch();
    gl.disable(gl.SCISSOR_TEST);
    gl.bindVertexArray(null);
    return {
      cmdCount,
      executed,
      byteLength: bytes.byteLength,
      drawCalls: this.frameDrawCalls,
      instances: this.frameInstances,
      renderer: "webgl2",
    };
  }

  dispose() {
    const gl = this.gl;
    for (const t of this.textures.values()) {
      if (t.glTex) gl.deleteTexture(t.glTex);
    }
    this.textures.clear();
    for (const t of this.textCache.values()) {
      if (t.glTex) gl.deleteTexture(t.glTex);
    }
    this.textCache.clear();
    if (this.whiteTex) gl.deleteTexture(this.whiteTex);
    if (this.quadVbo) gl.deleteBuffer(this.quadVbo);
    if (this.instanceVbo) gl.deleteBuffer(this.instanceVbo);
    if (this.vao) gl.deleteVertexArray(this.vao);
    if (this.program) gl.deleteProgram(this.program);
  }
}
