/*
 * clever_gfx_raylib.c — Native Desktop Raylib 5.x Host Backend for clever-gfx (C11).
 *
 * Replays every CGFX v1 binary opcode from `clever_gfx_abi.h` onto Raylib and
 * packs desktop keyboard/mouse/wheel/text input into binary `INP1` packets.
 *
 * Build example (with a CleverLang game compiled via `clever c examples/hud_demo.clvr -o build/hud_demo.c`):
 *   cc -std=c11 -O2 host/clever_gfx_raylib.c your_app.c -Ihost -lraylib -lm -o game
 */

#include "clever_gfx_abi.h"
#include "raylib.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CGFX_RAYLIB_MAX_TEXTURES 256
#define CGFX_RAYLIB_MAX_SOUNDS   128
#define CGFX_RAYLIB_MAX_CLIPS    32
#define CGFX_RAYLIB_RAD2DEG      57.29577951308232f

typedef struct CgfxRaylibTexSlot {
  uint32_t id;
  bool occupied;
  Texture2D texture;
} CgfxRaylibTexSlot;

typedef struct CgfxRaylibSoundSlot {
  uint32_t id;
  bool occupied;
  Sound sound;
} CgfxRaylibSoundSlot;

typedef struct CgfxRaylibHost {
  int viewport_w;
  int viewport_h;
  Font font;
  bool has_custom_font;
  bool camera_active;
  int clip_depth;
  Rectangle clip_stack[CGFX_RAYLIB_MAX_CLIPS];
  CgfxRaylibTexSlot textures[CGFX_RAYLIB_MAX_TEXTURES];
  CgfxRaylibSoundSlot sounds[CGFX_RAYLIB_MAX_SOUNDS];
} CgfxRaylibHost;

static inline Color cgfx_to_rl_color(uint32_t rgba) {
  CgfxColor c = cgfx_unpack_rgba(rgba);
  Color out = { c.r, c.g, c.b, c.a };
  return out;
}

static inline float cgfx_rl_clampf(float v, float lo, float hi) {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

void cgfx_raylib_init(CgfxRaylibHost *host, int viewport_w, int viewport_h) {
  if (!host) return;
  memset(host, 0, sizeof(*host));
  host->viewport_w = viewport_w > 0 ? viewport_w : 1;
  host->viewport_h = viewport_h > 0 ? viewport_h : 1;
}

void cgfx_raylib_set_viewport(CgfxRaylibHost *host, int viewport_w, int viewport_h) {
  if (!host) return;
  host->viewport_w = viewport_w > 0 ? viewport_w : 1;
  host->viewport_h = viewport_h > 0 ? viewport_h : 1;
}

void cgfx_raylib_set_font(CgfxRaylibHost *host, Font font) {
  if (!host) return;
  host->font = font;
  host->has_custom_font = true;
}

bool cgfx_raylib_register_texture(CgfxRaylibHost *host, uint32_t tex_id, Texture2D tex) {
  if (!host) return false;
  int free_idx = -1;
  for (int i = 0; i < CGFX_RAYLIB_MAX_TEXTURES; i++) {
    if (host->textures[i].occupied && host->textures[i].id == tex_id) {
      host->textures[i].texture = tex;
      return true;
    }
    if (!host->textures[i].occupied && free_idx < 0) {
      free_idx = i;
    }
  }
  if (free_idx < 0) return false;
  host->textures[free_idx].id = tex_id;
  host->textures[free_idx].occupied = true;
  host->textures[free_idx].texture = tex;
  return true;
}

bool cgfx_raylib_register_sound(CgfxRaylibHost *host, uint32_t sound_id, Sound snd) {
  if (!host) return false;
  int free_idx = -1;
  for (int i = 0; i < CGFX_RAYLIB_MAX_SOUNDS; i++) {
    if (host->sounds[i].occupied && host->sounds[i].id == sound_id) {
      host->sounds[i].sound = snd;
      return true;
    }
    if (!host->sounds[i].occupied && free_idx < 0) {
      free_idx = i;
    }
  }
  if (free_idx < 0) return false;
  host->sounds[free_idx].id = sound_id;
  host->sounds[free_idx].occupied = true;
  host->sounds[free_idx].sound = snd;
  return true;
}

static const Texture2D *cgfx_raylib_find_texture(const CgfxRaylibHost *host, uint32_t tex_id) {
  for (int i = 0; i < CGFX_RAYLIB_MAX_TEXTURES; i++) {
    if (host->textures[i].occupied && host->textures[i].id == tex_id) {
      return &host->textures[i].texture;
    }
  }
  return NULL;
}

static const Sound *cgfx_raylib_find_sound(const CgfxRaylibHost *host, uint32_t sound_id) {
  for (int i = 0; i < CGFX_RAYLIB_MAX_SOUNDS; i++) {
    if (host->sounds[i].occupied && host->sounds[i].id == sound_id) {
      return &host->sounds[i].sound;
    }
  }
  return NULL;
}

static void cgfx_raylib_apply_clip(const CgfxRaylibHost *host) {
  if (host->clip_depth <= 0) {
    EndScissorMode();
    return;
  }
  Rectangle c = host->clip_stack[host->clip_depth - 1];
  int x = (int)floorf(c.x);
  int y = (int)floorf(c.y);
  int w = (int)ceilf(c.width);
  int h = (int)ceilf(c.height);
  if (w < 0) w = 0;
  if (h < 0) h = 0;
  BeginScissorMode(x, y, w, h);
}

static void cgfx_raylib_cleanup_state(CgfxRaylibHost *host) {
  if (host->clip_depth > 0) {
    EndScissorMode();
    host->clip_depth = 0;
  }
  if (host->camera_active) {
    EndMode2D();
    host->camera_active = false;
  }
}

/*
 * Replays a complete CGFX v1 binary stream inside an active BeginDrawing()..EndDrawing() block.
 * Returns the number of commands executed, or -1 if the stream is malformed.
 */
int cgfx_raylib_replay(CgfxRaylibHost *host, const uint8_t *stream, size_t len) {
  if (!host || !stream) return -1;

  CgfxReader reader;
  if (!cgfx_reader_init(&reader, stream, len)) {
    return -1;
  }

  host->camera_active = false;
  host->clip_depth = 0;

  CgfxCmd cmd;
  int status = 0;
  int executed = 0;

  while ((status = cgfx_reader_next(&reader, &cmd)) == 1) {
    executed++;
    switch (cmd.opcode) {
      case CGFX_CMD_CLEAR:
        ClearBackground(cgfx_to_rl_color(cmd.payload.clear.rgba));
        break;

      case CGFX_CMD_PUSH_CLIP: {
        Rectangle r = {
          cmd.payload.clip.x,
          cmd.payload.clip.y,
          cmd.payload.clip.w,
          cmd.payload.clip.h
        };
        if (host->clip_depth > 0) {
          Rectangle p = host->clip_stack[host->clip_depth - 1];
          float x0 = r.x > p.x ? r.x : p.x;
          float y0 = r.y > p.y ? r.y : p.y;
          float x1 = (r.x + r.width) < (p.x + p.width) ? (r.x + r.width) : (p.x + p.width);
          float y1 = (r.y + r.height) < (p.y + p.height) ? (r.y + r.height) : (p.y + p.height);
          r.x = x0;
          r.y = y0;
          r.width = x1 > x0 ? (x1 - x0) : 0.0f;
          r.height = y1 > y0 ? (y1 - y0) : 0.0f;
        }
        if (host->clip_depth < CGFX_RAYLIB_MAX_CLIPS) {
          host->clip_stack[host->clip_depth++] = r;
          cgfx_raylib_apply_clip(host);
        }
        break;
      }

      case CGFX_CMD_POP_CLIP:
        if (host->clip_depth > 0) {
          host->clip_depth--;
          cgfx_raylib_apply_clip(host);
        }
        break;

      case CGFX_CMD_SET_CAMERA: {
        if (host->camera_active) {
          EndMode2D();
        }
        Camera2D cam;
        cam.offset.x = (float)host->viewport_w * 0.5f;
        cam.offset.y = (float)host->viewport_h * 0.5f;
        cam.target.x = cmd.payload.camera.cx;
        cam.target.y = cmd.payload.camera.cy;
        cam.rotation = -cmd.payload.camera.rot * CGFX_RAYLIB_RAD2DEG;
        cam.zoom = cmd.payload.camera.zoom > 0.0001f ? cmd.payload.camera.zoom : 1.0f;
        BeginMode2D(cam);
        host->camera_active = true;
        break;
      }

      case CGFX_CMD_RESET_CAMERA:
        if (host->camera_active) {
          EndMode2D();
          host->camera_active = false;
        }
        break;

      case CGFX_CMD_RECT: {
        Rectangle r = {
          cmd.payload.rect.x,
          cmd.payload.rect.y,
          cmd.payload.rect.w,
          cmd.payload.rect.h
        };
        Color c = cgfx_to_rl_color(cmd.payload.rect.rgba);
        float min_dim = r.width < r.height ? r.width : r.height;
        if (cmd.payload.rect.radius > 0.5f && min_dim > 0.0f) {
          float roundness = cgfx_rl_clampf((cmd.payload.rect.radius * 2.0f) / min_dim, 0.0f, 1.0f);
          DrawRectangleRounded(r, roundness, 8, c);
        } else {
          DrawRectangleRec(r, c);
        }
        break;
      }

      case CGFX_CMD_RECT_OUTLINE: {
        Rectangle r = {
          cmd.payload.rect_outline.x,
          cmd.payload.rect_outline.y,
          cmd.payload.rect_outline.w,
          cmd.payload.rect_outline.h
        };
        Color c = cgfx_to_rl_color(cmd.payload.rect_outline.rgba);
        float min_dim = r.width < r.height ? r.width : r.height;
        if (cmd.payload.rect_outline.radius > 0.5f && min_dim > 0.0f) {
          float roundness = cgfx_rl_clampf((cmd.payload.rect_outline.radius * 2.0f) / min_dim, 0.0f, 1.0f);
          DrawRectangleRoundedLinesEx(r, roundness, 8, cmd.payload.rect_outline.thickness, c);
        } else {
          DrawRectangleLinesEx(r, cmd.payload.rect_outline.thickness, c);
        }
        break;
      }

      case CGFX_CMD_CIRCLE: {
        Vector2 center = { cmd.payload.circle.cx, cmd.payload.circle.cy };
        DrawCircleV(center, cmd.payload.circle.r, cgfx_to_rl_color(cmd.payload.circle.rgba));
        break;
      }

      case CGFX_CMD_LINE: {
        Vector2 a = { cmd.payload.line.x1, cmd.payload.line.y1 };
        Vector2 b = { cmd.payload.line.x2, cmd.payload.line.y2 };
        DrawLineEx(a, b, cmd.payload.line.thickness, cgfx_to_rl_color(cmd.payload.line.rgba));
        break;
      }

      case CGFX_CMD_SPRITE: {
        const Texture2D *tex = cgfx_raylib_find_texture(host, cmd.payload.sprite.tex_id);
        Color tint = cgfx_to_rl_color(cmd.payload.sprite.tint_rgba);
        if (tex) {
          Rectangle src = {
            cmd.payload.sprite.sx,
            cmd.payload.sprite.sy,
            (cmd.payload.sprite.flip_flags & CGFX_FLIP_X) ? -cmd.payload.sprite.sw : cmd.payload.sprite.sw,
            (cmd.payload.sprite.flip_flags & CGFX_FLIP_Y) ? -cmd.payload.sprite.sh : cmd.payload.sprite.sh
          };
          Rectangle dst = {
            cmd.payload.sprite.dx + cmd.payload.sprite.dw * 0.5f,
            cmd.payload.sprite.dy + cmd.payload.sprite.dh * 0.5f,
            cmd.payload.sprite.dw,
            cmd.payload.sprite.dh
          };
          Vector2 origin = { cmd.payload.sprite.dw * 0.5f, cmd.payload.sprite.dh * 0.5f };
          float rot_deg = cmd.payload.sprite.rot * CGFX_RAYLIB_RAD2DEG;
          DrawTexturePro(*tex, src, dst, origin, rot_deg, tint);
        } else {
          Rectangle fallback = {
            cmd.payload.sprite.dx,
            cmd.payload.sprite.dy,
            cmd.payload.sprite.dw,
            cmd.payload.sprite.dh
          };
          Color ph = cmd.payload.sprite.tint_rgba == 0xFFFFFFFFu
              ? cgfx_to_rl_color(0x9B59B6FFu)
              : tint;
          DrawRectangleRec(fallback, ph);
        }
        break;
      }

      case CGFX_CMD_TEXT: {
        uint16_t tlen = cmd.payload.text.text_len;
        if (tlen == 0) break;
        char stack_buf[512];
        char *buf = stack_buf;
        if ((size_t)tlen >= sizeof(stack_buf)) {
          buf = (char *)malloc((size_t)tlen + 1u);
          if (!buf) break;
        }
        memcpy(buf, cmd.payload.text.utf8_ptr, tlen);
        buf[tlen] = '\0';

        Font f = host->has_custom_font ? host->font : GetFontDefault();
        float fsize = cmd.payload.text.font_size > 1.0f ? cmd.payload.text.font_size : 12.0f;
        float spacing = fsize * 0.08f;
        Vector2 sz = MeasureTextEx(f, buf, fsize, spacing);

        float draw_x = cmd.payload.text.x;
        if (cmd.payload.text.align == CGFX_ALIGN_CENTER) {
          draw_x -= sz.x * 0.5f;
        } else if (cmd.payload.text.align == CGFX_ALIGN_RIGHT) {
          draw_x -= sz.x;
        }
        /* CGFX text y is alphabetic baseline; Raylib DrawTextEx uses top-left */
        float draw_y = cmd.payload.text.y - fsize * 0.82f;
        Vector2 pos = { draw_x, draw_y };
        DrawTextEx(f, buf, pos, fsize, spacing, cgfx_to_rl_color(cmd.payload.text.rgba));

        if (buf != stack_buf) {
          free(buf);
        }
        break;
      }

      case CGFX_CMD_AUDIO_PLAY: {
        const Sound *snd = cgfx_raylib_find_sound(host, cmd.payload.audio_play.sound_id);
        if (snd) {
          SetSoundVolume(*snd, cgfx_rl_clampf(cmd.payload.audio_play.volume, 0.0f, 1.0f));
          PlaySound(*snd);
        }
        break;
      }

      case CGFX_CMD_AUDIO_STOP: {
        const Sound *snd = cgfx_raylib_find_sound(host, cmd.payload.audio_stop.sound_id);
        if (snd) {
          StopSound(*snd);
        }
        break;
      }

      default:
        cgfx_raylib_cleanup_state(host);
        return -1;
    }
  }

  cgfx_raylib_cleanup_state(host);
  return status == 0 ? executed : -1;
}

/* ---- Desktop Input -> INP1 Packet Serializer -------------------------------------------- */

typedef struct CgfxRaylibKeyMap {
  int rl_key;
  uint16_t cgfx_key;
} CgfxRaylibKeyMap;

static const CgfxRaylibKeyMap CGFX_RL_SPECIAL_KEYS[] = {
  { KEY_BACKSPACE,     CGFX_KEY_BACKSPACE },
  { KEY_TAB,           CGFX_KEY_TAB       },
  { KEY_ENTER,         CGFX_KEY_ENTER     },
  { KEY_LEFT_SHIFT,    CGFX_KEY_SHIFT     },
  { KEY_RIGHT_SHIFT,   CGFX_KEY_SHIFT     },
  { KEY_LEFT_CONTROL,  CGFX_KEY_CTRL      },
  { KEY_RIGHT_CONTROL, CGFX_KEY_CTRL      },
  { KEY_LEFT_ALT,      CGFX_KEY_ALT       },
  { KEY_RIGHT_ALT,     CGFX_KEY_ALT       },
  { KEY_ESCAPE,        CGFX_KEY_ESCAPE    },
  { KEY_SPACE,         CGFX_KEY_SPACE     },
  { KEY_LEFT,          CGFX_KEY_LEFT      },
  { KEY_UP,            CGFX_KEY_UP        },
  { KEY_RIGHT,         CGFX_KEY_RIGHT     },
  { KEY_DOWN,          CGFX_KEY_DOWN      }
};

/*
 * Polls Raylib keyboard/mouse/wheel/text state and writes an `INP1` binary packet into `dst`.
 * Returns exact byte length written, or 0 if `dst` is NULL or `dst_cap` is too small.
 */
size_t cgfx_raylib_pack_input(uint8_t *dst, size_t dst_cap) {
  if (!dst) return 0;

  uint16_t keys[255];
  uint8_t key_count = 0;

  for (size_t i = 0; i < sizeof(CGFX_RL_SPECIAL_KEYS) / sizeof(CGFX_RL_SPECIAL_KEYS[0]); i++) {
    if (IsKeyDown(CGFX_RL_SPECIAL_KEYS[i].rl_key) && key_count < 255) {
      uint16_t code = CGFX_RL_SPECIAL_KEYS[i].cgfx_key;
      bool dup = false;
      for (uint8_t j = 0; j < key_count; j++) {
        if (keys[j] == code) { dup = true; break; }
      }
      if (!dup) keys[key_count++] = code;
    }
  }
  for (int k = KEY_ZERO; k <= KEY_NINE && key_count < 255; k++) {
    if (IsKeyDown(k)) keys[key_count++] = (uint16_t)(CGFX_KEY_0 + (k - KEY_ZERO));
  }
  for (int k = KEY_A; k <= KEY_Z && key_count < 255; k++) {
    if (IsKeyDown(k)) keys[key_count++] = (uint16_t)(CGFX_KEY_A + (k - KEY_A));
  }
  for (int k = KEY_F1; k <= KEY_F12 && key_count < 255; k++) {
    if (IsKeyDown(k)) keys[key_count++] = (uint16_t)(CGFX_KEY_F1 + (k - KEY_F1));
  }

  uint32_t text_chars[255];
  uint8_t text_count = 0;
  int cp = 0;
  while ((cp = GetCharPressed()) > 0 && text_count < 255) {
    text_chars[text_count++] = (uint32_t)cp;
  }

  size_t need = cgfx_inp_packet_size(key_count, 0, text_count);
  if (dst_cap < need) return 0;

  Vector2 mpos = GetMousePosition();
  Vector2 wheel = GetMouseWheelMoveV();
  uint8_t buttons = 0;
  if (IsMouseButtonDown(MOUSE_BUTTON_LEFT))   buttons |= CGFX_MOUSE_BIT_LEFT;
  if (IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) buttons |= CGFX_MOUSE_BIT_MIDDLE;
  if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT))  buttons |= CGFX_MOUSE_BIT_RIGHT;

  /* Convert Raylib wheel notches (+up) to screen scroll pixels (+down) */
  cgfx_inp_write_header(
      dst,
      mpos.x,
      mpos.y,
      wheel.x * 32.0f,
      -wheel.y * 32.0f,
      buttons,
      key_count,
      0,
      text_count);

  size_t off = CGFX_INP_HEADER_LEN;
  for (uint8_t i = 0; i < key_count; i++) {
    cgfx_inp_write_key(dst + off, keys[i]);
    off += 2;
  }
  for (uint8_t i = 0; i < text_count; i++) {
    cgfx_inp_write_text(dst + off, text_chars[i]);
    off += 4;
  }
  return need;
}
