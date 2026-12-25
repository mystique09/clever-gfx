# clever-gfx

Pure CleverLang (`0.4.3`) zero-FFI 2D game graphics command-buffer renderer, immediate-mode HUD UI, camera, sprite atlas/animation, and input library — built for 2D RPG / MMO games targeting both **Web (WASM/JS + Canvas2D/Web Audio)** and **Native Desktop (C + Raylib / SDL3)**.

- **Zero `unsafe`**, **zero `extern`**, **zero external packages** (`std` only).
- **Deterministic binary command streams (`CGFX` v1)**: every frame compiles game logic, Z-layered sprites, camera transforms, immediate-mode UI, and audio cues into one compact little-endian `Bytes` buffer.
- **Lossless roundtrip decoder**: `decodeDrawCmd` / `decodeDrawStream` verify every opcode in pure CleverLang property-based laws.

## Architecture

```
+-------------------------------------------------------------------+
|  Pure CleverLang Game + clever-gfx (src/*.clvr)                   |
|  - math2d.clvr  : Vec2, Rect, Color, Transform2D, Camera2D        |
|  - input.clvr   : InputState (edge tracking) + INP1 codec         |
|  - atlas.clvr   : TextureId, SpriteRegion, SpriteAtlas, AnimPlayer|
|  - cmd.clvr     : DrawList, DrawQueue (stable Z-sort), AudioQueue |
|  - ui.clvr      : Immediate-mode RPG HUD (panel, bars, buttons,   |
|                   inventory/hotbar slot grid, clamped tooltips)   |
+-------------------------------------------------------------------+
         | INP1 binary input packet          | CGFX v1 draw/audio stream
         v                                   v
+------------------------+         +--------------------------------+
| Web Host (web/)        |         | Native Desktop Host (host/)    |
| clever_gfx_bridge.mjs  |         | clever_gfx_abi.h (C99/C11)     |
| Canvas2D + Web Audio   |         | Raylib or SDL3 command replay  |
+------------------------+         +--------------------------------+
```

## CGFX v1 Binary Command Format

Every `DrawList.finish()` stream starts with a **12-byte little-endian header**:

| Offset | Type | Field | Value |
|---:|---|---|---|
| `0` | `U32` | `magic` | `0x58464743` (`"CGFX"`) |
| `4` | `U16` | `version` | `1` |
| `6` | `U16` | `reserved` | `0` |
| `8` | `U32` | `cmdCount` | Number of commands following |

Followed by `cmdCount` tightly-packed commands (all multi-byte numbers little-endian, colors packed as `0xRRGGBBAA`):

| Opcode | Name | Payload Layout | Payload Bytes |
|---:|---|---|---:|
| `1` | `CMD_CLEAR` | `rgba: U32` | 4 |
| `2` | `CMD_PUSH_CLIP` | `x: F32, y: F32, w: F32, h: F32` | 16 |
| `3` | `CMD_POP_CLIP` | *(none)* | 0 |
| `4` | `CMD_SET_CAMERA` | `cx: F32, cy: F32, zoom: F32, rot: F32` | 16 |
| `5` | `CMD_RESET_CAMERA` | *(none)* | 0 |
| `6` | `CMD_RECT` | `x, y, w, h: F32, rgba: U32, radius: F32` | 24 |
| `7` | `CMD_RECT_OUTLINE` | `x, y, w, h, thickness: F32, rgba: U32, radius: F32` | 28 |
| `8` | `CMD_CIRCLE` | `cx, cy, r: F32, rgba: U32` | 16 |
| `9` | `CMD_LINE` | `x1, y1, x2, y2, thickness: F32, rgba: U32` | 24 |
| `10` | `CMD_SPRITE` | `texId: U32, src(x,y,w,h): F32[4], dst(x,y,w,h): F32[4], rot: F32, flipFlags: U8, tintRgba: U32` | 45 |
| `11` | `CMD_TEXT` | `x, y, fontSize: F32, align: U8, rgba: U32, textLen: U16, utf8[textLen]` | `19 + textLen` |
| `12` | `CMD_AUDIO_PLAY` | `soundId: U32, volume: F32, loopFlag: U8` | 9 |
| `13` | `CMD_AUDIO_STOP` | `soundId: U32` | 4 |

- **Text alignment (`align`)**: `0` = left, `1` = center, `2` = right.
- **Sprite flip flags (`flipFlags`)**: bit `0` = `FLIP_X` (`1`), bit `1` = `FLIP_Y` (`2`).

### INP1 Binary Input Packet (`src/input.clvr`)

Hosts serialize per-frame input into one buffer decoded by `decodeInputPacket(prevState, bytes)`:

- Header (24 bytes): `magic: U32 ("INP1" = 0x31504E49)`, `mouseX: F32`, `mouseY: F32`, `wheelX: F32`, `wheelY: F32`, `mouseButtons: U8`, `keyCount: U8`, `touchCount: U8`, `textCount: U8`.
- Body: `keys[keyCount]` (`U16` LE), `touches[touchCount]` (`id: U32, x: F32, y: F32, phase: U8`), `text[textCount]` (`U32` LE Unicode codepoints).

## Building & Verification

```powershell
# Type-check core modules, laws, and demo
clever check src/ui.clvr
clever check src/laws.clvr
clever check examples/hud_demo.clvr

# Run all property-based and specification laws
clever test src/laws.clvr --n 100

# Verify demo frame generation + lossless stream decode via native C backend
clever run examples/hud_demo.clvr verifyDemoFrame 1280.0 720.0 640.0 670.0 true 1.25 --target c
```

### Web Host (WASM or ES Module)

```powershell
# Option A: Compile to WebAssembly (requires clang with wasm32 target)
clever wasm examples/hud_demo.clvr -o web/hud_demo.wasm

# Option B: Compile to wasm32-ready C source (for custom emcc / clang --target=wasm32 builds)
clever wasm-c examples/hud_demo.clvr -o build/hud_demo_wasm.c

# Option C: Compile directly to zero-dependency ES module (works without clang/wasm32)
clever js examples/hud_demo.clvr -o web/hud_demo.mjs
```

Then serve `web/` over any local static HTTP server (e.g., `python -m http.server -d web 8080`) and open `http://localhost:8080/`. `web/index.html` automatically loads `web/hud_demo.wasm` (or falls back to `web/hud_demo.mjs`), renders the procedural pixel-art sprites and RPG HUD on Canvas2D, and routes `CMD_AUDIO_PLAY` to Web Audio.

### Native Desktop Host (Raylib / SDL3)

1. Compile your game entry point to C:
   ```powershell
   clever c examples/hud_demo.clvr -o build/hud_demo.c
   ```
2. Include [`host/clever_gfx_abi.h`](host/clever_gfx_abi.h) in your C/C++ Raylib or SDL3 host.
3. Each frame, read the `Bytes` command stream returned by your CleverLang export, initialize `CgfxReader` via `cgfx_reader_init(&reader, ptr, len)`, and dispatch each `CgfxCmd` from `cgfx_reader_next(&reader, &cmd)` directly to Raylib (`DrawTexturePro`, `DrawRectangleRounded`, `BeginMode2D`, `BeginScissorMode`, `PlaySound`) or SDL3 (`SDL_RenderTextureRotated`, `SDL_RenderGeometry`, `SDL_SetRenderClipRect`).
4. Pack keyboard/mouse/touch state each frame using `cgfx_inp_write_header(...)` and pass it back to `decodeInputPacket`.

## License

MIT
