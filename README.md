# clever-gfx (`v0.2.0`)

> [!WARNING]
> **Experimental — Not Production-Ready.** This library targets CleverLang `0.4` (beta) and is under active early development. The CGFX binary command format, immediate-mode UI APIs, WebGL2/Canvas2D web bridge, and C11 Raylib/SDL3 host backends have not been battle-tested in production and may undergo breaking changes before `1.0`.

Pure CleverLang (`0.4.3`) zero-FFI 2D game graphics command-buffer renderer, fluent `Frame` facade, themed immediate-mode UI, camera, sprite atlas/animation, and input library — targeting **Web (WebGL2 GPU-batched + Canvas2D fallback + Web Audio)** and **Native Desktop (C11 Raylib & SDL3 host backends)**.

- **Zero `unsafe`**, **zero `extern`**, **zero external packages** (`std` only).
- **100% backwards-compatible `CGFX` v1 binary command stream**: every frame compiles world draws, Z-layered sprites, camera transforms, clipped UI, and audio cues into one compact little-endian `Bytes` buffer.
- **47 custom property-based & specification laws** (`203` total with prelude/std, `0` failed) verified with `clever test src/laws.clvr --n 100`.

## Architecture

```
+------------------------------------------------------------------------+
|  Pure CleverLang Game + clever-gfx v0.2.0 (src/*.clvr)                 |
|  - math2d.clvr : Vec2, Rect, Color, Transform2D, Camera2D              |
|  - input.clvr  : InputState (edge tracking, textChars) + INP1 codec    |
|  - atlas.clvr  : TextureId, SpriteRegion, SpriteAtlas, AnimPlayer      |
|  - cmd.clvr    : DrawList (CGFX v1), DrawQueue (Z-sort), AudioQueue    |
|  - frame.clvr  : Ergonomic Frame facade & fluent draw builders         |
|  - theme.clvr  : UiTheme presets (Dark, Light, RPG) + fluent modifiers |
|  - ui.clvr     : Stateful Ui context & themed immediate-mode widgets   |
+------------------------------------------------------------------------+
          | INP1 binary input packet            | CGFX v1 draw/audio stream
          v                                     v
+-------------------------------+     +----------------------------------+
| Web Host (web/)               |     | Native Desktop Hosts (host/)     |
| - clever_gfx_webgl2.mjs (GPU) |     | - clever_gfx_abi.h  (C11 ABI)    |
| - clever_gfx_bridge.mjs       |     | - clever_gfx_raylib.c (Raylib 5) |
|   (Auto WebGL2 -> Canvas2D,   |     | - clever_gfx_sdl3.c   (SDL3)     |
|    Web Audio, loadManifest)   |     |                                  |
+-------------------------------+     +----------------------------------+
```

## What's New in v0.2.0: Ergonomic `Frame` + Themed `Ui`

### Before (v0.1.0 — manual plumbing)

```clever
var dl = drawListWithCapacity(2048u64)
var queue = drawQueueNew()
var audio = audioQueueNew()
dl.emitClear(rgb(20u8, 28u8, 48u8))
dl.emitSetCamera(cam)
queue.pushSprite(0i32, heroReg, rect(100.0f32, 60.0f32, 64.0f32, 64.0f32), 0.0f32, colorWhite())
queue.flushTo(dl)
dl.emitResetCamera()
uiBar(dl, barRect, 75.0f32, 100.0f32, colorRed(), bgCol, borderCol, "HP 75/100")
audio.play(101u32, 0.85f32, false)
audio.flushTo(dl)
val stream = dl.finish()
```

### After (v0.2.0 — fluent `Frame` + `UiTheme` + stateful `Ui`)

```clever
var frame = frameBegin(w, h, rgb(20u8, 28u8, 48u8))

frame.setCamera(cam)
frame.circle(-160.0f32, -80.0f32, 44.0f32).fill(colorGold()).layer(-20i32).draw(frame)
frame.sprite(heroReg).at(100.0f32, 60.0f32).size(64.0f32, 64.0f32).flip(false, false).layer(0i32).draw(frame)
frame.text("Sir Clever").at(132.0f32, 48.0f32).size(14.0f32).align(ALIGN_CENTER).color(colorGold()).layer(5i32).draw(frame)
frame.resetCamera() // automatically flushes Z-sorted world draws before resetting camera!

val theme = uiThemeDark().withAccent(colorCyan()).withFontSize(15.0f32)
var ui = uiWithTheme(frame.viewport(), inp, theme)

ui.panel(frame, rect(16.0f32, 16.0f32, 280.0f32, 320.0f32), "Controls")
val nameRes = ui.textInput(frame, 1u32, rect(28.0f32, 56.0f32, 256.0f32, 32.0f32), heroName, "Hero name...")
val zoom    = ui.slider(frame, 2u32, rect(28.0f32, 100.0f32, 256.0f32, 22.0f32), camZoom, 0.5f32, 2.0f32)
val gridOn  = ui.checkbox(frame, 3u32, 28.0f32, 134.0f32, "Show Grid", showGrid)
ui.progressBarBuilder(rect(28.0f32, 166.0f32, 256.0f32, 22.0f32), hp, maxHp, "HP")
  .fillColor(colorRed())
  .draw(frame)

val scroll = ui.scrollArea(frame, 4u32, rect(28.0f32, 200.0f32, 256.0f32, 96.0f32), 260.0f32, scrollY)
ui.label(frame, scroll.contentRect.x + 8.0f32, scroll.contentRect.y + 18.0f32, "Clipped log line...")
ui.endScrollArea(frame)

if (ui.button(frame, 5u32, rect(28.0f32, 304.0f32, 120.0f32, 28.0f32), "Cast Heal")) {
  frame.playSound(101u32, 0.85f32, false)
}

val stream = frame.finish() // flushes layers + audio into one CGFX v1 Bytes packet
```

### Built-in Themes & Widgets

- **Themes (`src/theme.clvr`)**: `uiThemeDark()`, `uiThemeLight()`, `uiThemeRpg()` (also `uiDefaultTheme()`), plus `.withAccent(...)`, `.withPanelBg(...)`, `.withBorder(...)`, `.withFontSize(...)`, `.withCornerRadius(...)`, `.withTextColor(...)`.
- **Widgets (`src/ui.clvr`)**: `ui.panel`, `ui.label` / `ui.labelStyled` + `LabelStyle`, `ui.progressBar` / `ui.progressBarBuilder(...).fillColor(...)`, `ui.button`, `ui.checkbox`, `ui.slider`, `ui.textInput` (`TextInputResult`), `ui.scrollArea` / `ui.endScrollArea` (`ScrollAreaResult`), `ui.grid` / `ui.gridDetailed` (plus backwards-compatible `uiSlotGrid`), `ui.modal`, and `ui.tooltip` / `ui.tooltipTitled`.

## CGFX v1 Binary Command Format

Every `DrawList.finish()` / `Frame.finish()` stream starts with a **12-byte little-endian header**:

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

## Web Host: WebGL2 GPU-Batched Renderer & Canvas2D Fallback

`web/clever_gfx_bridge.mjs` exposes `createRenderer(canvas, { renderer })`:

- `renderer: "auto"` *(default)* — initializes [`WebGL2Renderer`](web/clever_gfx_webgl2.mjs) (instanced GPU quad batching, SDF rounded rects/outlines/circles with `fwidth` AA, GPU camera transforms, `gl.scissor` clip stack, and HiDPI texture-cached text in exact Z-order) and automatically falls back to `CleverGfxRenderer` (Canvas2D) if WebGL2 is unavailable.
- `renderer: "webgl2"` — force WebGL2.
- `renderer: "canvas2d"` — force Canvas2D.
- **Manifest Asset Preloader**: `await renderer.loadManifest("./assets/manifest.json")` (or pass a JSON object `{ baseUrl, textures: { "1": "hero.png" }, sounds: { "101": "heal.ogg" } }`) preloads PNG/WebP textures and MP3/OGG Web Audio buffers in parallel.
- `web/index.html` includes a **live WebGL2 / Canvas2D toggle** and per-frame command + draw-call telemetry.

```powershell
# Option A: Compile to WebAssembly
clever wasm examples/hud_demo.clvr -o web/hud_demo.wasm

# Option B: Compile to wasm32-ready C source
clever wasm-c examples/hud_demo.clvr -o build/hud_demo_wasm.c

# Option C: Compile directly to zero-dependency ES module
clever js examples/hud_demo.clvr -o web/hud_demo.mjs
clever js examples/showcase_demo.clvr -o web/showcase_demo.mjs
```

Serve `web/` with any static HTTP server (e.g., `python -m http.server -d web 8080`) and open `http://localhost:8080/`.

## Native Desktop C Backends (Raylib & SDL3)

Both backends consume [`host/clever_gfx_abi.h`](host/clever_gfx_abi.h), replay all 13 `CGFX` v1 opcodes, and pack native desktop events into `INP1` binary packets:

### Raylib 5.x (`host/clever_gfx_raylib.c`)

```bash
# 1. Compile your CleverLang game to C
clever c examples/hud_demo.clvr -o build/hud_demo.c

# 2. Link your main loop with clever_gfx_raylib.c and Raylib
clang -std=c11 -O2 -Ihost host/clever_gfx_raylib.c build/hud_demo.c main_raylib.c -lraylib -lm -o game
```

Key entry points: `cgfx_raylib_init`, `cgfx_raylib_register_texture`, `cgfx_raylib_register_sound`, `cgfx_raylib_set_font`, `cgfx_raylib_replay`, and `cgfx_raylib_pack_input`.

### SDL3 (`host/clever_gfx_sdl3.c`)

```bash
# 1. Compile your CleverLang game to C
clever c examples/showcase_demo.clvr -o build/showcase_demo.c

# 2. Link your main loop with clever_gfx_sdl3.c and SDL3
clang -std=c11 -O2 -Ihost host/clever_gfx_sdl3.c build/showcase_demo.c main_sdl3.c -lSDL3 -lm -o game
```

Key entry points: `cgfx_sdl3_init`, `cgfx_sdl3_register_texture`, `cgfx_sdl3_set_callbacks` (plug in `SDL_ttf` / bitmap text + `SDL_mixer` / `miniaudio`), `cgfx_sdl3_replay`, `cgfx_sdl3_handle_event`, and `cgfx_sdl3_pack_input`.

## Building & Verification

```powershell
# Type-check modules, laws, and demos (zero external dependencies; std only)
clever check src/frame.clvr
clever check src/theme.clvr
clever check src/ui.clvr
clever check src/laws.clvr
clever check examples/hud_demo.clvr
clever check examples/showcase_demo.clvr

# Run all 47 custom laws (203 total with prelude/std)
clever test src/laws.clvr --n 100

# Verify both demo frames end-to-end via native C backend
clever run examples/hud_demo.clvr verifyDemoFrame 1280.0 720.0 640.0 670.0 true 1.25 --target c
clever run examples/showcase_demo.clvr verifyShowcaseFrame 1280.0 720.0 150.0 120.0 true 1.25 --target c
```

## Module Layout

| File | Responsibility |
| --- | --- |
| `src/clever_gfx.clvr` | Root package header & module overview |
| `src/math2d.clvr` | `Vec2`, `Rect`, `Color`, `Transform2D`, `Camera2D` (projection, culling, smooth follow) |
| `src/input.clvr` | `InputState` (edge tracking, text queue) & `INP1` binary packet decoder |
| `src/atlas.clvr` | `TextureId`, `SpriteRegion`, `SpriteAtlas`, `AnimClip`, `AnimPlayer` |
| `src/cmd.clvr` | `DrawList` (`CGFX` v1 encoder/decoder), Z-sorted `DrawQueue`, `AudioQueue` |
| `src/frame.clvr` | Fluent `Frame` facade & shape/sprite/text draw builders |
| `src/theme.clvr` | `UiTheme` presets (`Dark`, `Light`, `RPG`) & fluent modifiers |
| `src/ui.clvr` | Stateful immediate-mode `Ui` widgets & legacy compatibility helpers |
| `src/laws.clvr` | 47 custom property-based & binary-format specification laws |
| `examples/hud_demo.clvr` | Exported 2D RPG HUD & camera/sprite scene demo |
| `examples/showcase_demo.clvr` | Interactive v0.2.0 widget & theme switcher showcase demo |
| `web/` | `clever_gfx_webgl2.mjs` (GPU-batched WebGL2), `clever_gfx_bridge.mjs` (Canvas2D fallback, Web Audio, asset manifest, `INP1`, WASM/JS loaders), and `index.html` |
| `host/` | C11 `clever_gfx_abi.h`, Raylib 5 (`clever_gfx_raylib.c`), and SDL3 (`clever_gfx_sdl3.c`) desktop host backends |

## License

Licensed under the [MIT License](LICENSE).
