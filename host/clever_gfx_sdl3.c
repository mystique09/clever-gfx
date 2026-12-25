/*
 * clever_gfx_sdl3.c — Native Desktop SDL3 Host Backend for clever-gfx (C11).
 *
 * Replays every CGFX v1 binary opcode from `clever_gfx_abi.h` onto an SDL3
 * `SDL_Renderer` (using `SDL_RenderGeometry` for crisp camera-transformed rounded
 * rects, outlines, circles, and thick lines, `SDL_RenderTextureRotated` for sprites,
 * and `SDL_SetRenderClipRect` for nested clipping), and packs SDL3 events into
 * binary `INP1` packets for CleverLang.
 *
 * Build example:
 *   cc -std=c11 -O2 host/clever_gfx_sdl3.c your_app.c -Ihost -lSDL3 -lm -o game
 */

#include "clever_gfx_abi.h"
#include <SDL3/SDL.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CGFX_SDL3_MAX_TEXTURES 256
#define CGFX_SDL3_MAX_CLIPS    32
#define CGFX_SDL3_MAX_KEYS     64
#define CGFX_SDL3_MAX_TOUCHES  32
#define CGFX_SDL3_MAX_TEXT     64
#define CGFX_SDL3_PI           3.14159265358979323846f
#define CGFX_SDL3_RAD2DEG      57.29577951308232f

typedef void (*CgfxSdl3TextFn)(
    void *userdata,
    SDL_Renderer *renderer,
    float x,
    float y,
    float font_size,
    uint8_t align,
    CgfxColor color,
    const char *utf8,
    size_t len);

typedef void (*CgfxSdl3AudioPlayFn)(
    void *userdata, uint32_t sound_id, float volume, bool loop_flag);

typedef void (*CgfxSdl3AudioStopFn)(void *userdata, uint32_t sound_id);

typedef struct CgfxSdl3TexSlot {
  uint32_t id;
  bool occupied;
  SDL_Texture *texture;
} CgfxSdl3TexSlot;

typedef struct CgfxSdl3Host {
  SDL_Renderer *renderer;
  int viewport_w;
  int viewport_h;
  bool camera_active;
  float cam_cx;
  float cam_cy;
  float cam_zoom;
  float cam_rot;
  int clip_depth;
  SDL_Rect clip_stack[CGFX_SDL3_MAX_CLIPS];
  CgfxSdl3TexSlot textures[CGFX_SDL3_MAX_TEXTURES];
  CgfxSdl3TextFn draw_text;
  CgfxSdl3AudioPlayFn audio_play;
  CgfxSdl3AudioStopFn audio_stop;
  void *userdata;
} CgfxSdl3Host;

static inline SDL_FColor cgfx_to_sdl_fcolor(uint32_t rgba) {
  CgfxColor c = cgfx_unpack_rgba(rgba);
  SDL_FColor out = {
    (float)c.r / 255.0f,
    (float)c.g / 255.0f,
    (float)c.b / 255.0f,
    (float)c.a / 255.0f
  };
  return out;
}

static inline void cgfx_sdl3_transform_pt(
    const CgfxSdl3Host *host, float wx, float wy, float *sx, float *sy) {
  if (!host->camera_active) {
    *sx = wx;
    *sy = wy;
    return;
  }
  float rx = wx - host->cam_cx;
  float ry = wy - host->cam_cy;
  float c = cosf(-host->cam_rot);
  float s = sinf(-host->cam_rot);
  float tx = rx * c - ry * s;
  float ty = rx * s + ry * c;
  *sx = tx * host->cam_zoom + (float)host->viewport_w * 0.5f;
  *sy = ty * host->cam_zoom + (float)host->viewport_h * 0.5f;
}

static inline SDL_Vertex cgfx_sdl3_vertex(
    const CgfxSdl3Host *host, float wx, float wy, SDL_FColor col) {
  SDL_Vertex v;
  cgfx_sdl3_transform_pt(host, wx, wy, &v.position.x, &v.position.y);
  v.color = col;
  v.tex_coord.x = 0.0f;
  v.tex_coord.y = 0.0f;
  return v;
}

void cgfx_sdl3_init(CgfxSdl3Host *host, SDL_Renderer *renderer, int viewport_w, int viewport_h) {
  if (!host) return;
  memset(host, 0, sizeof(*host));
  host->renderer = renderer;
  host->viewport_w = viewport_w > 0 ? viewport_w : 1;
  host->viewport_h = viewport_h > 0 ? viewport_h : 1;
  host->cam_zoom = 1.0f;
}

void cgfx_sdl3_set_viewport(CgfxSdl3Host *host, int viewport_w, int viewport_h) {
  if (!host) return;
  host->viewport_w = viewport_w > 0 ? viewport_w : 1;
  host->viewport_h = viewport_h > 0 ? viewport_h : 1;
}

void cgfx_sdl3_set_callbacks(
    CgfxSdl3Host *host,
    CgfxSdl3TextFn draw_text,
    CgfxSdl3AudioPlayFn audio_play,
    CgfxSdl3AudioStopFn audio_stop,
    void *userdata) {
  if (!host) return;
  host->draw_text = draw_text;
  host->audio_play = audio_play;
  host->audio_stop = audio_stop;
  host->userdata = userdata;
}

bool cgfx_sdl3_register_texture(CgfxSdl3Host *host, uint32_t tex_id, SDL_Texture *tex) {
  if (!host) return false;
  int free_idx = -1;
  for (int i = 0; i < CGFX_SDL3_MAX_TEXTURES; i++) {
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

static SDL_Texture *cgfx_sdl3_find_texture(const CgfxSdl3Host *host, uint32_t tex_id) {
  for (int i = 0; i < CGFX_SDL3_MAX_TEXTURES; i++) {
    if (host->textures[i].occupied && host->textures[i].id == tex_id) {
      return host->textures[i].texture;
    }
  }
  return NULL;
}

static void cgfx_sdl3_draw_quad(
    const CgfxSdl3Host *host,
    float x0, float y0,
    float x1, float y1,
    float x2, float y2,
    float x3, float y3,
    SDL_FColor col) {
  SDL_Vertex verts[4];
  verts[0] = cgfx_sdl3_vertex(host, x0, y0, col);
  verts[1] = cgfx_sdl3_vertex(host, x1, y1, col);
  verts[2] = cgfx_sdl3_vertex(host, x2, y2, col);
  verts[3] = cgfx_sdl3_vertex(host, x3, y3, col);
  int indices[6] = { 0, 1, 2, 0, 2, 3 };
  SDL_RenderGeometry(host->renderer, NULL, verts, 4, indices, 6);
}

static void cgfx_sdl3_draw_filled_rect(
    const CgfxSdl3Host *host, float x, float y, float w, float h, float radius, uint32_t rgba) {
  if (w <= 0.0f || h <= 0.0f) return;
  SDL_FColor col = cgfx_to_sdl_fcolor(rgba);
  float max_r = (w < h ? w : h) * 0.5f;
  float r = radius;
  if (r < 0.0f) r = 0.0f;
  if (r > max_r) r = max_r;

  if (r <= 0.5f) {
    cgfx_sdl3_draw_quad(host, x, y, x + w, y, x + w, y + h, x, y + h, col);
    return;
  }

  /* Triangle fan around rect center with 5 arc segments per rounded corner (24 perimeter pts) */
  const int segs = 5;
  const int total_pts = (segs + 1) * 4;
  SDL_Vertex verts[1 + 24];
  int indices[24 * 3];

  verts[0] = cgfx_sdl3_vertex(host, x + w * 0.5f, y + h * 0.5f, col);
  const float cx[4] = { x + w - r, x + r, x + r, x + w - r };
  const float cy[4] = { y + h - r, y + h - r, y + r, y + r };
  const float a0[4] = { 0.0f, CGFX_SDL3_PI * 0.5f, CGFX_SDL3_PI, CGFX_SDL3_PI * 1.5f };

  int v = 1;
  for (int corner = 0; corner < 4; corner++) {
    for (int s = 0; s <= segs; s++) {
      float ang = a0[corner] + ((float)s / (float)segs) * (CGFX_SDL3_PI * 0.5f);
      verts[v++] = cgfx_sdl3_vertex(host, cx[corner] + cosf(ang) * r, cy[corner] + sinf(ang) * r, col);
    }
  }
  for (int i = 0; i < total_pts; i++) {
    indices[i * 3 + 0] = 0;
    indices[i * 3 + 1] = 1 + i;
    indices[i * 3 + 2] = 1 + ((i + 1) % total_pts);
  }
  SDL_RenderGeometry(host->renderer, NULL, verts, 1 + total_pts, indices, total_pts * 3);
}

static void cgfx_sdl3_draw_line_segment(
    const CgfxSdl3Host *host,
    float x1, float y1,
    float x2, float y2,
    float thickness,
    SDL_FColor col) {
  float dx = x2 - x1;
  float dy = y2 - y1;
  float len = sqrtf(dx * dx + dy * dy);
  float half = thickness > 0.5f ? thickness * 0.5f : 0.5f;
  float nx = len > 0.0001f ? (-dy / len) * half : 0.0f;
  float ny = len > 0.0001f ? (dx / len) * half : half;
  cgfx_sdl3_draw_quad(
      host,
      x1 + nx, y1 + ny,
      x2 + nx, y2 + ny,
      x2 - nx, y2 - ny,
      x1 - nx, y1 - ny,
      col);
}

static void cgfx_sdl3_draw_rect_outline(
    const CgfxSdl3Host *host,
    float x, float y, float w, float h,
    float thickness,
    float radius,
    uint32_t rgba) {
  if (w <= 0.0f || h <= 0.0f || thickness <= 0.0f) return;
  SDL_FColor col = cgfx_to_sdl_fcolor(rgba);
  float max_r = (w < h ? w : h) * 0.5f;
  float r = radius;
  if (r < 0.0f) r = 0.0f;
  if (r > max_r) r = max_r;

  if (r <= 0.5f) {
    float t = thickness;
    cgfx_sdl3_draw_quad(host, x, y, x + w, y, x + w, y + t, x, y + t, col);
    cgfx_sdl3_draw_quad(host, x, y + h - t, x + w, y + h - t, x + w, y + h, x, y + h, col);
    cgfx_sdl3_draw_quad(host, x, y + t, x + t, y + t, x + t, y + h - t, x, y + h - t, col);
    cgfx_sdl3_draw_quad(host, x + w - t, y + t, x + w, y + t, x + w, y + h - t, x + w - t, y + h - t, col);
    return;
  }

  /* Stroke rounded perimeter via thick line segments */
  const int segs = 5;
  const int total_pts = (segs + 1) * 4;
  float px[24];
  float py[24];
  const float cx[4] = { x + w - r, x + r, x + r, x + w - r };
  const float cy[4] = { y + h - r, y + h - r, y + r, y + r };
  const float a0[4] = { 0.0f, CGFX_SDL3_PI * 0.5f, CGFX_SDL3_PI, CGFX_SDL3_PI * 1.5f };

  int k = 0;
  for (int corner = 0; corner < 4; corner++) {
    for (int s = 0; s <= segs; s++) {
      float ang = a0[corner] + ((float)s / (float)segs) * (CGFX_SDL3_PI * 0.5f);
      px[k] = cx[corner] + cosf(ang) * r;
      py[k] = cy[corner] + sinf(ang) * r;
      k++;
    }
  }
  for (int i = 0; i < total_pts; i++) {
    int next = (i + 1) % total_pts;
    cgfx_sdl3_draw_line_segment(host, px[i], py[i], px[next], py[next], thickness, col);
  }
}

static void cgfx_sdl3_draw_circle(
    const CgfxSdl3Host *host, float cx, float cy, float r, uint32_t rgba) {
  if (r <= 0.0f) return;
  const int segs = 32;
  SDL_FColor col = cgfx_to_sdl_fcolor(rgba);
  SDL_Vertex verts[33];
  int indices[32 * 3];

  verts[0] = cgfx_sdl3_vertex(host, cx, cy, col);
  for (int i = 0; i < segs; i++) {
    float ang = ((float)i / (float)segs) * (2.0f * CGFX_SDL3_PI);
    verts[1 + i] = cgfx_sdl3_vertex(host, cx + cosf(ang) * r, cy + sinf(ang) * r, col);
  }
  for (int i = 0; i < segs; i++) {
    indices[i * 3 + 0] = 0;
    indices[i * 3 + 1] = 1 + i;
    indices[i * 3 + 2] = 1 + ((i + 1) % segs);
  }
  SDL_RenderGeometry(host->renderer, NULL, verts, segs + 1, indices, segs * 3);
}

static void cgfx_sdl3_apply_clip(const CgfxSdl3Host *host) {
  if (host->clip_depth <= 0) {
    SDL_SetRenderClipRect(host->renderer, NULL);
    return;
  }
  SDL_SetRenderClipRect(host->renderer, &host->clip_stack[host->clip_depth - 1]);
}

int cgfx_sdl3_replay(CgfxSdl3Host *host, const uint8_t *stream, size_t len) {
  if (!host || !host->renderer || !stream) return -1;

  CgfxReader reader;
  if (!cgfx_reader_init(&reader, stream, len)) {
    return -1;
  }

  host->camera_active = false;
  host->clip_depth = 0;
  SDL_SetRenderDrawBlendMode(host->renderer, SDL_BLENDMODE_BLEND);
  SDL_SetRenderClipRect(host->renderer, NULL);

  CgfxCmd cmd;
  int status = 0;
  int executed = 0;

  while ((status = cgfx_reader_next(&reader, &cmd)) == 1) {
    executed++;
    switch (cmd.opcode) {
      case CGFX_CMD_CLEAR: {
        CgfxColor c = cgfx_unpack_rgba(cmd.payload.clear.rgba);
        SDL_SetRenderDrawColor(host->renderer, c.r, c.g, c.b, c.a);
        SDL_RenderClear(host->renderer);
        break;
      }

      case CGFX_CMD_PUSH_CLIP: {
        SDL_Rect r;
        r.x = (int)floorf(cmd.payload.clip.x);
        r.y = (int)floorf(cmd.payload.clip.y);
        r.w = (int)ceilf(cmd.payload.clip.w);
        r.h = (int)ceilf(cmd.payload.clip.h);
        if (r.w < 0) r.w = 0;
        if (r.h < 0) r.h = 0;
        if (host->clip_depth > 0) {
          SDL_Rect p = host->clip_stack[host->clip_depth - 1];
          int x0 = r.x > p.x ? r.x : p.x;
          int y0 = r.y > p.y ? r.y : p.y;
          int x1 = (r.x + r.w) < (p.x + p.w) ? (r.x + r.w) : (p.x + p.w);
          int y1 = (r.y + r.h) < (p.y + p.h) ? (r.y + r.h) : (p.y + p.h);
          r.x = x0;
          r.y = y0;
          r.w = x1 > x0 ? (x1 - x0) : 0;
          r.h = y1 > y0 ? (y1 - y0) : 0;
        }
        if (host->clip_depth < CGFX_SDL3_MAX_CLIPS) {
          host->clip_stack[host->clip_depth++] = r;
          cgfx_sdl3_apply_clip(host);
        }
        break;
      }

      case CGFX_CMD_POP_CLIP:
        if (host->clip_depth > 0) {
          host->clip_depth--;
          cgfx_sdl3_apply_clip(host);
        }
        break;

      case CGFX_CMD_SET_CAMERA:
        host->cam_cx = cmd.payload.camera.cx;
        host->cam_cy = cmd.payload.camera.cy;
        host->cam_zoom = cmd.payload.camera.zoom > 0.0001f ? cmd.payload.camera.zoom : 1.0f;
        host->cam_rot = cmd.payload.camera.rot;
        host->camera_active = true;
        break;

      case CGFX_CMD_RESET_CAMERA:
        host->camera_active = false;
        break;

      case CGFX_CMD_RECT:
        cgfx_sdl3_draw_filled_rect(
            host,
            cmd.payload.rect.x,
            cmd.payload.rect.y,
            cmd.payload.rect.w,
            cmd.payload.rect.h,
            cmd.payload.rect.radius,
            cmd.payload.rect.rgba);
        break;

      case CGFX_CMD_RECT_OUTLINE:
        cgfx_sdl3_draw_rect_outline(
            host,
            cmd.payload.rect_outline.x,
            cmd.payload.rect_outline.y,
            cmd.payload.rect_outline.w,
            cmd.payload.rect_outline.h,
            cmd.payload.rect_outline.thickness,
            cmd.payload.rect_outline.radius,
            cmd.payload.rect_outline.rgba);
        break;

      case CGFX_CMD_CIRCLE:
        cgfx_sdl3_draw_circle(
            host,
            cmd.payload.circle.cx,
            cmd.payload.circle.cy,
            cmd.payload.circle.r,
            cmd.payload.circle.rgba);
        break;

      case CGFX_CMD_LINE:
        cgfx_sdl3_draw_line_segment(
            host,
            cmd.payload.line.x1,
            cmd.payload.line.y1,
            cmd.payload.line.x2,
            cmd.payload.line.y2,
            cmd.payload.line.thickness,
            cgfx_to_sdl_fcolor(cmd.payload.line.rgba));
        break;

      case CGFX_CMD_SPRITE: {
        SDL_Texture *tex = cgfx_sdl3_find_texture(host, cmd.payload.sprite.tex_id);
        if (tex) {
          CgfxColor tint = cgfx_unpack_rgba(cmd.payload.sprite.tint_rgba);
          SDL_SetTextureColorMod(tex, tint.r, tint.g, tint.b);
          SDL_SetTextureAlphaMod(tex, tint.a);

          SDL_FRect src = {
            cmd.payload.sprite.sx,
            cmd.payload.sprite.sy,
            cmd.payload.sprite.sw,
            cmd.payload.sprite.sh
          };
          float mid_wx = cmd.payload.sprite.dx + cmd.payload.sprite.dw * 0.5f;
          float mid_wy = cmd.payload.sprite.dy + cmd.payload.sprite.dh * 0.5f;
          float mid_sx = mid_wx;
          float mid_sy = mid_wy;
          cgfx_sdl3_transform_pt(host, mid_wx, mid_wy, &mid_sx, &mid_sy);
          float scale = host->camera_active ? host->cam_zoom : 1.0f;
          float sw = cmd.payload.sprite.dw * scale;
          float sh = cmd.payload.sprite.dh * scale;
          SDL_FRect dst = { mid_sx - sw * 0.5f, mid_sy - sh * 0.5f, sw, sh };

          double angle_deg = (double)(cmd.payload.sprite.rot - (host->camera_active ? host->cam_rot : 0.0f))
              * (double)CGFX_SDL3_RAD2DEG;
          SDL_FlipMode flip = SDL_FLIP_NONE;
          if (cmd.payload.sprite.flip_flags & CGFX_FLIP_X) flip = (SDL_FlipMode)(flip | SDL_FLIP_HORIZONTAL);
          if (cmd.payload.sprite.flip_flags & CGFX_FLIP_Y) flip = (SDL_FlipMode)(flip | SDL_FLIP_VERTICAL);

          SDL_RenderTextureRotated(host->renderer, tex, &src, &dst, angle_deg, NULL, flip);
        } else {
          uint32_t ph = cmd.payload.sprite.tint_rgba == 0xFFFFFFFFu
              ? 0x9B59B6FFu
              : cmd.payload.sprite.tint_rgba;
          cgfx_sdl3_draw_filled_rect(
              host,
              cmd.payload.sprite.dx,
              cmd.payload.sprite.dy,
              cmd.payload.sprite.dw,
              cmd.payload.sprite.dh,
              0.0f,
              ph);
        }
        break;
      }

      case CGFX_CMD_TEXT: {
        if (host->draw_text && cmd.payload.text.text_len > 0) {
          float sx = cmd.payload.text.x;
          float sy = cmd.payload.text.y;
          cgfx_sdl3_transform_pt(host, cmd.payload.text.x, cmd.payload.text.y, &sx, &sy);
          float fs = cmd.payload.text.font_size * (host->camera_active ? host->cam_zoom : 1.0f);
          host->draw_text(
              host->userdata,
              host->renderer,
              sx,
              sy,
              fs,
              cmd.payload.text.align,
              cgfx_unpack_rgba(cmd.payload.text.rgba),
              (const char *)cmd.payload.text.utf8_ptr,
              cmd.payload.text.text_len);
        }
        break;
      }

      case CGFX_CMD_AUDIO_PLAY:
        if (host->audio_play) {
          host->audio_play(
              host->userdata,
              cmd.payload.audio_play.sound_id,
              cmd.payload.audio_play.volume,
              cmd.payload.audio_play.loop_flag);
        }
        break;

      case CGFX_CMD_AUDIO_STOP:
        if (host->audio_stop) {
          host->audio_stop(host->userdata, cmd.payload.audio_stop.sound_id);
        }
        break;

      default:
        SDL_SetRenderClipRect(host->renderer, NULL);
        host->clip_depth = 0;
        host->camera_active = false;
        return -1;
    }
  }

  SDL_SetRenderClipRect(host->renderer, NULL);
  host->clip_depth = 0;
  host->camera_active = false;
  return status == 0 ? executed : -1;
}

/* ---- SDL3 Event Collector -> Binary INP1 Packet Serializer ------------------------------ */

typedef struct CgfxSdl3Touch {
  uint32_t id;
  float x;
  float y;
  uint8_t phase;
} CgfxSdl3Touch;

typedef struct CgfxSdl3Input {
  float mouse_x;
  float mouse_y;
  float wheel_x;
  float wheel_y;
  uint8_t mouse_buttons;
  uint8_t key_count;
  uint16_t keys[CGFX_SDL3_MAX_KEYS];
  uint8_t touch_count;
  CgfxSdl3Touch touches[CGFX_SDL3_MAX_TOUCHES];
  uint8_t text_count;
  uint32_t text_chars[CGFX_SDL3_MAX_TEXT];
} CgfxSdl3Input;

void cgfx_sdl3_input_init(CgfxSdl3Input *inp) {
  if (!inp) return;
  memset(inp, 0, sizeof(*inp));
}

static uint16_t cgfx_sdl3_map_keycode(SDL_Keycode key) {
  if (key >= SDLK_A && key <= SDLK_Z) return (uint16_t)(CGFX_KEY_A + (key - SDLK_A));
  if (key >= SDLK_0 && key <= SDLK_9) return (uint16_t)(CGFX_KEY_0 + (key - SDLK_0));
  if (key >= SDLK_F1 && key <= SDLK_F12) return (uint16_t)(CGFX_KEY_F1 + (key - SDLK_F1));
  switch (key) {
    case SDLK_BACKSPACE: return CGFX_KEY_BACKSPACE;
    case SDLK_TAB:       return CGFX_KEY_TAB;
    case SDLK_RETURN:    return CGFX_KEY_ENTER;
    case SDLK_LSHIFT:
    case SDLK_RSHIFT:    return CGFX_KEY_SHIFT;
    case SDLK_LCTRL:
    case SDLK_RCTRL:     return CGFX_KEY_CTRL;
    case SDLK_LALT:
    case SDLK_RALT:      return CGFX_KEY_ALT;
    case SDLK_ESCAPE:    return CGFX_KEY_ESCAPE;
    case SDLK_SPACE:     return CGFX_KEY_SPACE;
    case SDLK_LEFT:      return CGFX_KEY_LEFT;
    case SDLK_UP:        return CGFX_KEY_UP;
    case SDLK_RIGHT:     return CGFX_KEY_RIGHT;
    case SDLK_DOWN:      return CGFX_KEY_DOWN;
    default:             return CGFX_KEY_NONE;
  }
}

static void cgfx_sdl3_push_utf8(CgfxSdl3Input *inp, const char *s) {
  if (!s) return;
  const uint8_t *p = (const uint8_t *)s;
  while (*p && inp->text_count < CGFX_SDL3_MAX_TEXT) {
    uint32_t cp = 0;
    if ((p[0] & 0x80u) == 0) {
      cp = p[0];
      p += 1;
    } else if ((p[0] & 0xE0u) == 0xC0u && p[1]) {
      cp = ((uint32_t)(p[0] & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
      p += 2;
    } else if ((p[0] & 0xF0u) == 0xE0u && p[1] && p[2]) {
      cp = ((uint32_t)(p[0] & 0x0Fu) << 12) |
           ((uint32_t)(p[1] & 0x3Fu) << 6) |
           (uint32_t)(p[2] & 0x3Fu);
      p += 3;
    } else if ((p[0] & 0xF8u) == 0xF0u && p[1] && p[2] && p[3]) {
      cp = ((uint32_t)(p[0] & 0x07u) << 18) |
           ((uint32_t)(p[1] & 0x3Fu) << 12) |
           ((uint32_t)(p[2] & 0x3Fu) << 6) |
           (uint32_t)(p[3] & 0x3Fu);
      p += 4;
    } else {
      p += 1;
      continue;
    }
    inp->text_chars[inp->text_count++] = cp;
  }
}

void cgfx_sdl3_handle_event(CgfxSdl3Input *inp, const SDL_Event *ev, float viewport_w, float viewport_h) {
  if (!inp || !ev) return;

  switch (ev->type) {
    case SDL_EVENT_KEY_DOWN: {
      uint16_t code = cgfx_sdl3_map_keycode(ev->key.key);
      if (code != CGFX_KEY_NONE && inp->key_count < CGFX_SDL3_MAX_KEYS) {
        bool exists = false;
        for (uint8_t i = 0; i < inp->key_count; i++) {
          if (inp->keys[i] == code) { exists = true; break; }
        }
        if (!exists) inp->keys[inp->key_count++] = code;
      }
      break;
    }
    case SDL_EVENT_KEY_UP: {
      uint16_t code = cgfx_sdl3_map_keycode(ev->key.key);
      for (uint8_t i = 0; i < inp->key_count; i++) {
        if (inp->keys[i] == code) {
          inp->keys[i] = inp->keys[--inp->key_count];
          break;
        }
      }
      break;
    }
    case SDL_EVENT_MOUSE_MOTION:
      inp->mouse_x = ev->motion.x;
      inp->mouse_y = ev->motion.y;
      break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
      inp->mouse_x = ev->button.x;
      inp->mouse_y = ev->button.y;
      if (ev->button.button == SDL_BUTTON_LEFT)   inp->mouse_buttons |= CGFX_MOUSE_BIT_LEFT;
      if (ev->button.button == SDL_BUTTON_MIDDLE) inp->mouse_buttons |= CGFX_MOUSE_BIT_MIDDLE;
      if (ev->button.button == SDL_BUTTON_RIGHT)  inp->mouse_buttons |= CGFX_MOUSE_BIT_RIGHT;
      break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
      inp->mouse_x = ev->button.x;
      inp->mouse_y = ev->button.y;
      if (ev->button.button == SDL_BUTTON_LEFT)   inp->mouse_buttons &= (uint8_t)~CGFX_MOUSE_BIT_LEFT;
      if (ev->button.button == SDL_BUTTON_MIDDLE) inp->mouse_buttons &= (uint8_t)~CGFX_MOUSE_BIT_MIDDLE;
      if (ev->button.button == SDL_BUTTON_RIGHT)  inp->mouse_buttons &= (uint8_t)~CGFX_MOUSE_BIT_RIGHT;
      break;
    case SDL_EVENT_MOUSE_WHEEL:
      inp->wheel_x += ev->wheel.x * 32.0f;
      inp->wheel_y += -ev->wheel.y * 32.0f;
      break;
    case SDL_EVENT_TEXT_INPUT:
      cgfx_sdl3_push_utf8(inp, ev->text.text);
      break;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
      if (inp->touch_count < CGFX_SDL3_MAX_TOUCHES) {
        uint8_t phase = CGFX_TOUCH_MOVE;
        if (ev->type == SDL_EVENT_FINGER_DOWN) phase = CGFX_TOUCH_DOWN;
        else if (ev->type == SDL_EVENT_FINGER_UP) phase = CGFX_TOUCH_UP;
        else if (ev->type == SDL_EVENT_FINGER_CANCELED) phase = CGFX_TOUCH_CANCEL;
        CgfxSdl3Touch *t = &inp->touches[inp->touch_count++];
        t->id = (uint32_t)(ev->tfinger.fingerID & 0xFFFFFFFFu);
        t->x = ev->tfinger.x * viewport_w;
        t->y = ev->tfinger.y * viewport_h;
        t->phase = phase;
      }
      break;
    default:
      break;
  }
}

size_t cgfx_sdl3_pack_input(CgfxSdl3Input *inp, uint8_t *dst, size_t dst_cap) {
  if (!inp || !dst) return 0;
  size_t need = cgfx_inp_packet_size(inp->key_count, inp->touch_count, inp->text_count);
  if (dst_cap < need) return 0;

  cgfx_inp_write_header(
      dst,
      inp->mouse_x,
      inp->mouse_y,
      inp->wheel_x,
      inp->wheel_y,
      inp->mouse_buttons,
      inp->key_count,
      inp->touch_count,
      inp->text_count);

  size_t off = CGFX_INP_HEADER_LEN;
  for (uint8_t i = 0; i < inp->key_count; i++) {
    cgfx_inp_write_key(dst + off, inp->keys[i]);
    off += 2;
  }
  for (uint8_t i = 0; i < inp->touch_count; i++) {
    cgfx_inp_write_touch(
        dst + off,
        inp->touches[i].id,
        inp->touches[i].x,
        inp->touches[i].y,
        inp->touches[i].phase);
    off += 13;
  }
  for (uint8_t i = 0; i < inp->text_count; i++) {
    cgfx_inp_write_text(dst + off, inp->text_chars[i]);
    off += 4;
  }

  /* Reset per-frame accumulators */
  inp->wheel_x = 0.0f;
  inp->wheel_y = 0.0f;
  inp->touch_count = 0;
  inp->text_count = 0;
  return need;
}
