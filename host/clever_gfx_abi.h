/*
 * clever_gfx_abi.h — Native C99/C11 ABI specification for clever-gfx binary streams.
 *
 * Exact byte-for-byte mirror of:
 *   - src/cmd.clvr   (CGFX v1 little-endian draw & audio command stream)
 *   - src/input.clvr (INP1 little-endian per-frame input packet)
 *
 * Designed for zero-copy replay on desktop hosts such as Raylib or SDL3.
 */

#ifndef CLEVER_GFX_ABI_H
#define CLEVER_GFX_ABI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Stream & Input Packet Magics ------------------------------------------------------- */

#define CGFX_MAGIC      UINT32_C(0x58464743) /* "CGFX" little-endian */
#define CGFX_VERSION    UINT16_C(1)
#define CGFX_HEADER_LEN ((size_t)12)

#define CGFX_INP_MAGIC      UINT32_C(0x31504E49) /* "INP1" little-endian */
#define CGFX_INP_HEADER_LEN ((size_t)24)

/* ---- Opcodes (src/cmd.clvr) ------------------------------------------------------------- */

typedef enum CgfxOpcode {
  CGFX_CMD_CLEAR        = 1,  /* rgba:u32                                                   */
  CGFX_CMD_PUSH_CLIP    = 2,  /* x:f32 y:f32 w:f32 h:f32                                    */
  CGFX_CMD_POP_CLIP     = 3,  /* (no payload)                                               */
  CGFX_CMD_SET_CAMERA   = 4,  /* cx:f32 cy:f32 zoom:f32 rot:f32                             */
  CGFX_CMD_RESET_CAMERA = 5,  /* (no payload)                                               */
  CGFX_CMD_RECT         = 6,  /* x:f32 y:f32 w:f32 h:f32 rgba:u32 radius:f32                */
  CGFX_CMD_RECT_OUTLINE = 7,  /* x:f32 y:f32 w:f32 h:f32 thickness:f32 rgba:u32 radius:f32  */
  CGFX_CMD_CIRCLE       = 8,  /* cx:f32 cy:f32 r:f32 rgba:u32                               */
  CGFX_CMD_LINE         = 9,  /* x1:f32 y1:f32 x2:f32 y2:f32 thickness:f32 rgba:u32         */
  CGFX_CMD_SPRITE       = 10, /* tex:u32 src[4] dst[4] rot:f32 flip:u8 tint:u32             */
  CGFX_CMD_TEXT         = 11, /* x:f32 y:f32 size:f32 align:u8 rgba:u32 len:u16 utf8[len]   */
  CGFX_CMD_AUDIO_PLAY   = 12, /* soundId:u32 volume:f32 loopFlag:u8                         */
  CGFX_CMD_AUDIO_STOP   = 13  /* soundId:u32                                                */
} CgfxOpcode;

/* ---- Enums & Flag Bits ------------------------------------------------------------------ */

typedef enum CgfxAlign {
  CGFX_ALIGN_LEFT   = 0,
  CGFX_ALIGN_CENTER = 1,
  CGFX_ALIGN_RIGHT  = 2
} CgfxAlign;

typedef enum CgfxFlipFlags {
  CGFX_FLIP_NONE = 0,
  CGFX_FLIP_X    = 1,
  CGFX_FLIP_Y    = 2,
  CGFX_FLIP_XY   = 3
} CgfxFlipFlags;

typedef enum CgfxMouseBits {
  CGFX_MOUSE_BIT_LEFT   = 1,
  CGFX_MOUSE_BIT_MIDDLE = 2,
  CGFX_MOUSE_BIT_RIGHT  = 4
} CgfxMouseBits;

typedef enum CgfxTouchPhase {
  CGFX_TOUCH_DOWN   = 1,
  CGFX_TOUCH_MOVE   = 2,
  CGFX_TOUCH_UP     = 3,
  CGFX_TOUCH_CANCEL = 4
} CgfxTouchPhase;

/* Key codes aligned with src/input.clvr (DOM keyCode / ASCII) */
typedef enum CgfxKeyCode {
  CGFX_KEY_NONE      = 0,
  CGFX_KEY_BACKSPACE = 8,
  CGFX_KEY_TAB       = 9,
  CGFX_KEY_ENTER     = 13,
  CGFX_KEY_SHIFT     = 16,
  CGFX_KEY_CTRL      = 17,
  CGFX_KEY_ALT       = 18,
  CGFX_KEY_ESCAPE    = 27,
  CGFX_KEY_SPACE     = 32,
  CGFX_KEY_LEFT      = 37,
  CGFX_KEY_UP        = 38,
  CGFX_KEY_RIGHT     = 39,
  CGFX_KEY_DOWN      = 40,
  CGFX_KEY_0         = 48,
  CGFX_KEY_9         = 57,
  CGFX_KEY_A         = 65,
  CGFX_KEY_Z         = 90,
  CGFX_KEY_F1        = 112,
  CGFX_KEY_F12       = 123
} CgfxKeyCode;

/* ---- Color Unpack Helper (packed 0xRRGGBBAA) -------------------------------------------- */

typedef struct CgfxColor {
  uint8_t r;
  uint8_t g;
  uint8_t b;
  uint8_t a;
} CgfxColor;

static inline CgfxColor cgfx_unpack_rgba(uint32_t packed) {
  CgfxColor c;
  c.r = (uint8_t)((packed >> 24) & 0xFFu);
  c.g = (uint8_t)((packed >> 16) & 0xFFu);
  c.b = (uint8_t)((packed >> 8) & 0xFFu);
  c.a = (uint8_t)(packed & 0xFFu);
  return c;
}

/* ---- Decoded Command Union -------------------------------------------------------------- */

typedef struct CgfxCmd {
  uint8_t opcode;
  union {
    struct { uint32_t rgba; } clear;
    struct { float x, y, w, h; } clip;
    struct { float cx, cy, zoom, rot; } camera;
    struct { float x, y, w, h; uint32_t rgba; float radius; } rect;
    struct { float x, y, w, h, thickness; uint32_t rgba; float radius; } rect_outline;
    struct { float cx, cy, r; uint32_t rgba; } circle;
    struct { float x1, y1, x2, y2, thickness; uint32_t rgba; } line;
    struct {
      uint32_t tex_id;
      float sx, sy, sw, sh;
      float dx, dy, dw, dh;
      float rot;
      uint8_t flip_flags;
      uint32_t tint_rgba;
    } sprite;
    struct {
      float x, y, font_size;
      uint8_t align;
      uint32_t rgba;
      uint16_t text_len;
      const uint8_t *utf8_ptr; /* non-owning slice inside stream buffer (not NUL-terminated) */
    } text;
    struct { uint32_t sound_id; float volume; bool loop_flag; } audio_play;
    struct { uint32_t sound_id; } audio_stop;
  } payload;
} CgfxCmd;

/* ---- Little-Endian Unaligned Safe Readers ----------------------------------------------- */

static inline uint16_t cgfx_read_u16_le(const uint8_t *p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t cgfx_read_u32_le(const uint8_t *p) {
  return (uint32_t)p[0] |
         ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static inline float cgfx_read_f32_le(const uint8_t *p) {
  uint32_t bits = cgfx_read_u32_le(p);
  float v = 0.0f;
  memcpy(&v, &bits, sizeof(float));
  return v;
}

static inline void cgfx_write_u16_le(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void cgfx_write_u32_le(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
  p[2] = (uint8_t)((v >> 16) & 0xFFu);
  p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline void cgfx_write_f32_le(uint8_t *p, float v) {
  uint32_t bits = 0;
  memcpy(&bits, &v, sizeof(uint32_t));
  cgfx_write_u32_le(p, bits);
}

/* ---- Streaming CGFX Reader -------------------------------------------------------------- */

typedef struct CgfxReader {
  const uint8_t *buf;
  size_t len;
  size_t pos;
  uint32_t cmd_count;
  uint32_t decoded;
} CgfxReader;

static inline bool cgfx_reader_init(CgfxReader *r, const uint8_t *buf, size_t len) {
  if (!r || !buf || len < CGFX_HEADER_LEN) return false;
  if (cgfx_read_u32_le(buf) != CGFX_MAGIC) return false;
  if (cgfx_read_u16_le(buf + 4) != CGFX_VERSION) return false;
  r->buf = buf;
  r->len = len;
  r->pos = CGFX_HEADER_LEN;
  r->cmd_count = cgfx_read_u32_le(buf + 8);
  r->decoded = 0;
  return true;
}

/*
 * Returns:
 *   1 if a command was decoded into `*out`
 *   0 if end-of-stream was reached cleanly
 *  -1 on malformed/truncated stream or unknown opcode
 */
static inline int cgfx_reader_next(CgfxReader *r, CgfxCmd *out) {
  if (!r || !out) return -1;
  if (r->pos >= r->len) return (r->decoded == r->cmd_count) ? 0 : -1;

  uint8_t op = r->buf[r->pos++];
  size_t rem = r->len - r->pos;
  const uint8_t *p = r->buf + r->pos;
  out->opcode = op;

  switch (op) {
    case CGFX_CMD_CLEAR:
      if (rem < 4) return -1;
      out->payload.clear.rgba = cgfx_read_u32_le(p);
      r->pos += 4;
      break;

    case CGFX_CMD_PUSH_CLIP:
      if (rem < 16) return -1;
      out->payload.clip.x = cgfx_read_f32_le(p);
      out->payload.clip.y = cgfx_read_f32_le(p + 4);
      out->payload.clip.w = cgfx_read_f32_le(p + 8);
      out->payload.clip.h = cgfx_read_f32_le(p + 12);
      r->pos += 16;
      break;

    case CGFX_CMD_POP_CLIP:
      break;

    case CGFX_CMD_SET_CAMERA:
      if (rem < 16) return -1;
      out->payload.camera.cx   = cgfx_read_f32_le(p);
      out->payload.camera.cy   = cgfx_read_f32_le(p + 4);
      out->payload.camera.zoom = cgfx_read_f32_le(p + 8);
      out->payload.camera.rot  = cgfx_read_f32_le(p + 12);
      r->pos += 16;
      break;

    case CGFX_CMD_RESET_CAMERA:
      break;

    case CGFX_CMD_RECT:
      if (rem < 24) return -1;
      out->payload.rect.x      = cgfx_read_f32_le(p);
      out->payload.rect.y      = cgfx_read_f32_le(p + 4);
      out->payload.rect.w      = cgfx_read_f32_le(p + 8);
      out->payload.rect.h      = cgfx_read_f32_le(p + 12);
      out->payload.rect.rgba   = cgfx_read_u32_le(p + 16);
      out->payload.rect.radius = cgfx_read_f32_le(p + 20);
      r->pos += 24;
      break;

    case CGFX_CMD_RECT_OUTLINE:
      if (rem < 28) return -1;
      out->payload.rect_outline.x         = cgfx_read_f32_le(p);
      out->payload.rect_outline.y         = cgfx_read_f32_le(p + 4);
      out->payload.rect_outline.w         = cgfx_read_f32_le(p + 8);
      out->payload.rect_outline.h         = cgfx_read_f32_le(p + 12);
      out->payload.rect_outline.thickness = cgfx_read_f32_le(p + 16);
      out->payload.rect_outline.rgba      = cgfx_read_u32_le(p + 20);
      out->payload.rect_outline.radius    = cgfx_read_f32_le(p + 24);
      r->pos += 28;
      break;

    case CGFX_CMD_CIRCLE:
      if (rem < 16) return -1;
      out->payload.circle.cx   = cgfx_read_f32_le(p);
      out->payload.circle.cy   = cgfx_read_f32_le(p + 4);
      out->payload.circle.r    = cgfx_read_f32_le(p + 8);
      out->payload.circle.rgba = cgfx_read_u32_le(p + 12);
      r->pos += 16;
      break;

    case CGFX_CMD_LINE:
      if (rem < 24) return -1;
      out->payload.line.x1        = cgfx_read_f32_le(p);
      out->payload.line.y1        = cgfx_read_f32_le(p + 4);
      out->payload.line.x2        = cgfx_read_f32_le(p + 8);
      out->payload.line.y2        = cgfx_read_f32_le(p + 12);
      out->payload.line.thickness = cgfx_read_f32_le(p + 16);
      out->payload.line.rgba      = cgfx_read_u32_le(p + 20);
      r->pos += 24;
      break;

    case CGFX_CMD_SPRITE:
      if (rem < 45) return -1;
      out->payload.sprite.tex_id     = cgfx_read_u32_le(p);
      out->payload.sprite.sx         = cgfx_read_f32_le(p + 4);
      out->payload.sprite.sy         = cgfx_read_f32_le(p + 8);
      out->payload.sprite.sw         = cgfx_read_f32_le(p + 12);
      out->payload.sprite.sh         = cgfx_read_f32_le(p + 16);
      out->payload.sprite.dx         = cgfx_read_f32_le(p + 20);
      out->payload.sprite.dy         = cgfx_read_f32_le(p + 24);
      out->payload.sprite.dw         = cgfx_read_f32_le(p + 28);
      out->payload.sprite.dh         = cgfx_read_f32_le(p + 32);
      out->payload.sprite.rot        = cgfx_read_f32_le(p + 36);
      out->payload.sprite.flip_flags = p[40];
      out->payload.sprite.tint_rgba  = cgfx_read_u32_le(p + 41);
      r->pos += 45;
      break;

    case CGFX_CMD_TEXT: {
      if (rem < 19) return -1;
      uint16_t tlen = cgfx_read_u16_le(p + 17);
      if (rem < (size_t)19 + (size_t)tlen) return -1;
      out->payload.text.x         = cgfx_read_f32_le(p);
      out->payload.text.y         = cgfx_read_f32_le(p + 4);
      out->payload.text.font_size = cgfx_read_f32_le(p + 8);
      out->payload.text.align     = p[12];
      out->payload.text.rgba      = cgfx_read_u32_le(p + 13);
      out->payload.text.text_len  = tlen;
      out->payload.text.utf8_ptr  = p + 19;
      r->pos += (size_t)19 + (size_t)tlen;
      break;
    }

    case CGFX_CMD_AUDIO_PLAY:
      if (rem < 9) return -1;
      out->payload.audio_play.sound_id  = cgfx_read_u32_le(p);
      out->payload.audio_play.volume    = cgfx_read_f32_le(p + 4);
      out->payload.audio_play.loop_flag = (p[8] != 0);
      r->pos += 9;
      break;

    case CGFX_CMD_AUDIO_STOP:
      if (rem < 4) return -1;
      out->payload.audio_stop.sound_id = cgfx_read_u32_le(p);
      r->pos += 4;
      break;

    default:
      return -1;
  }

  r->decoded++;
  return 1;
}

/* ---- INP1 Input Packet Header Writer (for C hosts feeding CleverLang) ------------------- */

static inline size_t cgfx_inp_packet_size(uint8_t key_count, uint8_t touch_count, uint8_t text_count) {
  return CGFX_INP_HEADER_LEN +
         (size_t)key_count * 2u +
         (size_t)touch_count * 13u +
         (size_t)text_count * 4u;
}

static inline void cgfx_inp_write_header(
    uint8_t *dst,
    float mouse_x,
    float mouse_y,
    float wheel_x,
    float wheel_y,
    uint8_t mouse_buttons,
    uint8_t key_count,
    uint8_t touch_count,
    uint8_t text_count) {
  cgfx_write_u32_le(dst + 0,  CGFX_INP_MAGIC);
  cgfx_write_f32_le(dst + 4,  mouse_x);
  cgfx_write_f32_le(dst + 8,  mouse_y);
  cgfx_write_f32_le(dst + 12, wheel_x);
  cgfx_write_f32_le(dst + 16, wheel_y);
  dst[20] = mouse_buttons;
  dst[21] = key_count;
  dst[22] = touch_count;
  dst[23] = text_count;
}

static inline void cgfx_inp_write_key(uint8_t *dst, uint16_t keycode) {
  cgfx_write_u16_le(dst, keycode);
}

static inline void cgfx_inp_write_touch(
    uint8_t *dst, uint32_t id, float x, float y, uint8_t phase) {
  cgfx_write_u32_le(dst + 0, id);
  cgfx_write_f32_le(dst + 4, x);
  cgfx_write_f32_le(dst + 8, y);
  dst[12] = phase;
}

static inline void cgfx_inp_write_text(uint8_t *dst, uint32_t codepoint) {
  cgfx_write_u32_le(dst, codepoint);
}

/*
 * Raylib / SDL3 Replay Mapping:
 *   CGFX_CMD_CLEAR        -> ClearBackground(c)               / SDL_SetRenderDrawColor + SDL_RenderClear
 *   CGFX_CMD_PUSH_CLIP    -> BeginScissorMode(x, y, w, h)     / SDL_SetRenderClipRect (with host stack)
 *   CGFX_CMD_POP_CLIP     -> EndScissorMode()                 / pop clip stack
 *   CGFX_CMD_SET_CAMERA   -> BeginMode2D(Camera2D{...})       / host 2D camera transform matrix
 *   CGFX_CMD_RESET_CAMERA -> EndMode2D()                      / identity transform
 *   CGFX_CMD_RECT         -> DrawRectangleRounded(...)        / SDL_RenderFillRect / SDL_RenderGeometry
 *   CGFX_CMD_RECT_OUTLINE -> DrawRectangleRoundedLinesEx(...) / SDL_RenderRect
 *   CGFX_CMD_CIRCLE       -> DrawCircleV({cx,cy}, r, c)       / triangulated circle via SDL_RenderGeometry
 *   CGFX_CMD_LINE         -> DrawLineEx({x1,y1},{x2,y2},t,c)  / thick quad via SDL_RenderGeometry
 *   CGFX_CMD_SPRITE       -> DrawTexturePro(tex,src,dst,...)  / SDL_RenderTextureRotated(...)
 *   CGFX_CMD_TEXT         -> DrawTextEx(font, str, ...)       / SDL_ttf / bitmap font atlas
 *   CGFX_CMD_AUDIO_PLAY   -> SetSoundVolume + PlaySound(...)  / SDL_mixer / miniaudio
 *   CGFX_CMD_AUDIO_STOP   -> StopSound(...)                   / SDL_mixer / miniaudio
 */

#ifdef __cplusplus
}
#endif

#endif /* CLEVER_GFX_ABI_H */
