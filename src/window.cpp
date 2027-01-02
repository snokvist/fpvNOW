// SPDX-License-Identifier: GPL-2.0-only
#include "window.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <linux/input-event-codes.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>

#include "../third_party/fpvdroid-extra/no_signal.h"
#include "decode.h"
#include "h265.h"
#include "menu.h"
#include "osd.h"
#include "painter.h"
#include "propwash.h"
#include "window_impl.h"

namespace fpv {

// ---- what input does: R records, F / F11 / a double click full screen, Esc leaves it (or the menu), Q quits

void Window::Impl::key(uint32_t code, bool shift, const char *typed, bool by_pad) {
  dirty = true;
  if (menu->key(code, shift, typed, steady_s(), by_pad)) { // (the menu's keys first, while it is open)
    host->update_pointer();
    return;
  }
  if (code == KEY_Q)
    closed = true;
  else if (code == KEY_R)
    menu->record();
  else if (code == KEY_F || code == KEY_F11)
    set_fullscreen(!is_fs);
  else if (code == KEY_ESC && is_fs)
    set_fullscreen(false);
  else if (code == KEY_M || code == KEY_ENTER || code == KEY_SPACE) {
    menu->open = !menu->open;
    host->update_pointer();
  }
}

void Window::Impl::focus(bool on) {
  if (on)
    pad.read(steady_s(), false); // (what was pressed until now was for another window)
  active = on;
}

void Window::Impl::press(const void *who, float x, float y, uint32_t ms) {
  dirty = true;
  if (menu->open) {
    dragging = who;
    menu->press(x, y);
    host->update_pointer();
    return;
  }
  // over the picture: one click opens the menu (fpvDROID's tap), two toggle full screen
  if (clicked == who && ms - click_ms < 400) {
    set_fullscreen(!is_fs);
    clicked = nullptr, open_at = 0;
  } else {
    clicked = who, click_ms = ms, open_at = steady_s() + 0.4;
  }
}

void Window::Impl::drag(const void *who, float x) {
  if (dragging == who && menu->open) {
    menu->drag(x);
    dirty = true;
  }
}

void Window::Impl::point(float x, float y) { dirty |= menu->point(x, y); }

void Window::Impl::release(const void *who) {
  dirty = true;
  if (dragging == who)
    dragging = nullptr, menu->release();
}

void Window::Impl::set_fullscreen(bool on) {
  fullscreen = on;
  host->set_fullscreen(on);
  host->update_pointer();
}

// The decoder's buffer as the texture, without a copy
bool Window::Impl::import(std::shared_ptr<GpuFrame> f) {
  static const auto create = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
  static const auto destroy = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
  static const auto target = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(eglGetProcAddress("glEGLImageTargetTexture2DOES"));
  const EGLint attr[] = {EGL_WIDTH, f->width, EGL_HEIGHT, f->height, EGL_LINUX_DRM_FOURCC_EXT, static_cast<EGLint>(f->format),
                         EGL_DMA_BUF_PLANE0_FD_EXT, f->fd, EGL_DMA_BUF_PLANE0_OFFSET_EXT, static_cast<EGLint>(f->offset),
                         EGL_DMA_BUF_PLANE0_PITCH_EXT, static_cast<EGLint>(f->stride),
                         EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, static_cast<EGLint>(f->modifier & 0xffffffff),
                         EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, static_cast<EGLint>(f->modifier >> 32), EGL_NONE};
  const EGLImageKHR img = create && target ? create(ed, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attr) : EGL_NO_IMAGE_KHR;
  if (img == EGL_NO_IMAGE_KHR)
    return false;
  glBindTexture(GL_TEXTURE_2D, gpu_tex);
  target(GL_TEXTURE_2D, img);
  destroy(ed, img); // (the texture keeps what it needs)
  gpu_before = std::move(gpu), gpu = std::move(f);
  return true;
}

// Wayland where there is one (the desktop, the Deck's Desktop Mode), else X11 (the Deck's Game Mode: its gamescope
// takes X11 windows only, and Steam starts games there without WAYLAND_DISPLAY), else the screen itself (a small board with no
// desktop). CMakeLists.txt: which are built in
static std::unique_ptr<Host> display_server([[maybe_unused]] Window::Impl &p, [[maybe_unused]] bool fullscreen) {
#ifdef FPVNOW_WAYLAND
  if (const char *wl = std::getenv("WAYLAND_DISPLAY"); wl && *wl)
    return wayland_host(p, fullscreen);
#endif
#ifdef FPVNOW_KMS
  if (const char *x = std::getenv("DISPLAY"); !x || !*x)
    return kms_host(p);
#endif
#ifdef FPVNOW_X11
  return x11_host(p, fullscreen);
#else
  throw std::runtime_error("no display that this build can use");
#endif
}

Window::Window(Settings &s, bool fullscreen) : _p(new Impl) {
  Impl &p = *_p;
  p.vsync = s.vsync, p.fullscreen = fullscreen, p.s = &s;
  p.menu = std::make_unique<Menu>(s);
  p.host = display_server(p, fullscreen);

  p.ed = p.host->egl_display();
  if (!eglInitialize(p.ed, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_ES_API))
    throw std::runtime_error("EGL: no display");
  const EGLint cfg_attr[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                             EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
  EGLConfig cfgs[64];
  EGLint n = 0;
  if (!eglChooseConfig(p.ed, cfg_attr, cfgs, 64, &n))
    n = 0;
  const EGLConfig *const pick = std::find_if(cfgs, cfgs + n, [&](EGLConfig c) {
    EGLint v = 0;
    return !p.host->visual() || (eglGetConfigAttrib(p.ed, c, EGL_NATIVE_VISUAL_ID, &v) && v == p.host->visual());
  });
  if (pick == cfgs + n)
    throw std::runtime_error("EGL: no OpenGL ES 3 config");
  const EGLConfig cfg = *pick;
  const EGLint ctx_attr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
  p.ctx = eglCreateContext(p.ed, cfg, EGL_NO_CONTEXT, ctx_attr);
  p.es = p.host->egl_surface(p.ed, cfg);
  if (p.ctx == EGL_NO_CONTEXT || p.es == EGL_NO_SURFACE || !eglMakeCurrent(p.ed, p.es, p.es, p.ctx))
    throw std::runtime_error("EGL: no context / surface");
  // Never blocked in the swap on Wayland: vsync is paced there by the compositor's frame callback (as a player is), so
  // that the loop goes on (and ends) when the compositor draws nothing (a screen that is off). X11: by swap interval 1
  eglSwapInterval(p.ed, 0);
  p.host->set_vsync(p.vsync);

  const char *vs = "#version 300 es\n"
                   "out vec2 uv;\n"
                   "void main() { vec2 c = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));\n"
                   "  uv = vec2(c.x, 1.0 - c.y); gl_Position = vec4(c * 2.0 - 1.0, 0.0, 1.0); }\n";
  const char *fs = "#version 300 es\n"
                   "precision mediump float;\n"
                   "in vec2 uv; uniform sampler2D pic; uniform vec3 box; out vec4 o;\n" // box: w, h (px), corner radius
                   "void main() { vec2 q = abs((uv - 0.5) * box.xy) - (0.5 * box.xy - box.z);\n"
                   "  float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - box.z;\n" // (inside: < 0, whole)
                   "  o = vec4(texture(pic, uv).rgb, 1.0) * clamp(0.5 - d, 0.0, 1.0); }\n";
  // The OSD's layer (the goggles' 1280 x 720, a font pixel a texel; each clear or opaque) smoothed to the screen: its
  // outline where the bilinear coverage crosses a half, taken at four points in each screen pixel (anti-aliased at
  // any size, rounded where the font steps), coloured as the layer is there
  const char *osd_fs = "#version 300 es\n"
                       "precision highp float;\n"
                       "in vec2 uv; uniform sampler2D pic; out vec4 o;\n"
                       "void main() { vec2 dx = dFdx(uv) * 0.25, dy = dFdy(uv) * 0.25;\n"
                       "  float a = 0.0; vec3 c = vec3(0.0);\n"
                       "  for (int i = 0; i < 4; i++) {\n"
                       "    vec4 s = texture(pic, uv + (float(i & 1) * 2.0 - 1.0) * dx + (float(i >> 1) * 2.0 - 1.0) * dy);\n"
                       "    float k = smoothstep(0.4, 0.6, s.a); a += k; c += k * s.rgb / max(s.a, 1e-3); }\n"
                       "  a *= 0.25; o = vec4(c * 0.25, a); }\n";
  const auto program = [&](const char *frag) { return link_program(vs, frag); };
  const auto texture = [](GLint filter) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
  };
  p.prog = program(fs);
  p.box = glGetUniformLocation(p.prog, "box");
  p.osd_prog = program(osd_fs);
  glGenVertexArrays(1, &p.vao);
  p.tex = texture(GL_LINEAR);
  p.gpu_tex = texture(GL_LINEAR);
  p.osd_tex = texture(GL_LINEAR);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1280, 720, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr); // (the OSD layer's size)
  p.paint = std::make_unique<Painter>();
  const char *ext = eglQueryString(p.ed, EGL_EXTENSIONS);
  p.ages = ext && std::strstr(ext, "EGL_EXT_buffer_age");
  // The screen's size and rate, where the host sets them: as chosen, for the menu to choose another
  p.screen = std::make_unique<ScreenModes>(
      ScreenMode{s.screen_w, s.screen_h, s.screen_hz}, [&p] { return p.host->modes(); },
      [&p](const ScreenMode &m) {
        const bool ok = p.host->set_mode(m.w, m.h, m.hz);
        p.changed.fill({}), p.dirty = true; // (all of it drawn anew)
        return ok;
      },
      [&s](const ScreenMode &m) { s.screen_w = m.w, s.screen_h = m.h, s.screen_hz = m.hz, s.save(); });
  p.screen->begin();
  p.menu->screen = p.screen.get();
}

Window::~Window() {
  Impl &p = *_p;
  p.paint.reset();
  p.hud.reset(), p.line.reset();
  p.fine.reset();
  eglMakeCurrent(p.ed, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglDestroySurface(p.ed, p.es);
  eglDestroyContext(p.ed, p.ctx);
  eglTerminate(p.ed);
  p.host.reset(); // (its window and connection, after EGL is done with them)
  delete _p;
}

void Window::show_menu(int tab) {
  _p->menu->show(tab);
  _p->host->update_pointer();
}

bool Window::closed() const { return _p->closed; }

bool Window::strips() const { return _p->host->strips(); }
bool Window::desktop() const { return _p->host->desktop(); }
PictureLayer *Window::layer() const { return _p->host->layer(); }

bool Window::presentation_times() const { return _p->host->presents(); }

std::string Window::describe() const {
  std::string s = _p->host->about() + ", OpenGL ES ";
  s += reinterpret_cast<const char *>(glGetString(GL_VERSION));
  s += _p->vsync ? ", vsync" : ", no vsync";
  return s;
}

namespace {

constexpr float kNoticePropDp = 52.5f, kNoticeDp = 15.5f;

// The sticks and the notice over a window w wide and h high whose picture is at (px, py, pw, ph) (the figures:
// OSD characters, osd.h, or the HUD's, hud.h)
void lay_out(Painter &pt, const Overlay &ov, bool hud, int w, int h, int px, int py, int pw, int ph, float dp, double now) {
  const int em_px = static_cast<int>(std::lround(12.5f * dp));
  const float em = static_cast<float>(em_px);
  const float m = std::round(em * 0.9f);
  const Rgba shade{skin::kPanel.r, skin::kPanel.g, skin::kPanel.b, 0.6f};
  if (ov.sticks[0] >= 0) { // its sticks: two gimbals side by side at the picture's foot
    const float g = std::round(em * 3.6f), gap = em, dot = std::round(em * 0.7f);
    const float y = static_cast<float>(py + ph) - m - g, x0 = static_cast<float>(px) + static_cast<float>(pw) / 2 - g - gap / 2;
    const auto gimbal = [&](float x, int across, int up) {
      pt.rect(x, y, g, g, shade, em * 0.5f);
      pt.outline(x, y, g, g, skin::kStroke, em * 0.5f, std::max(1.f, em / 12));
      const float u = std::clamp(static_cast<float>(across) / 1023.f, 0.f, 1.f), v = std::clamp(static_cast<float>(up) / 1023.f, 0.f, 1.f);
      pt.rect(x + u * (g - dot), y + (1 - v) * (g - dot), dot, dot, skin::kText, dot / 2);
    };
    gimbal(x0, ov.sticks[3], ov.sticks[2]);
    gimbal(x0 + g + gap, ov.sticks[0], ov.sticks[1]);
  }
  // How far right a notice may go: clear of the link's figures (in the screen's 16:9 middle) and of the recording's clock
  const float osd_w = static_cast<float>(std::min(w, h * 16 / 9));
  float free = hud || ov.osd.empty() ? static_cast<float>(w) * 0.75f : (static_cast<float>(w) - osd_w) / 2 + osd_w * 0.6f;
  if (!ov.recording.empty()) {
    const float dot = std::round(em * 0.8f), tw = pt.width(ov.recording, em_px), all = dot + em * 0.5f + tw, x = std::round((static_cast<float>(w) - all) / 2), y = m + em;
    free = std::min(free, (static_cast<float>(w) - std::max(pt.width("00:00", em_px), tw)) / 2 - em * 1.9f); // (as it grows, the lines stay)
    pt.rect(x - em * 0.6f, y - em * 1.1f, all + em * 1.2f, em * 1.55f, shade, em * 0.75f);
    pt.rect(x, y - em * 0.33f - dot / 2, dot, dot, skin::kRecord, dot / 2);
    pt.text(x + dot + em * 0.5f, y, ov.recording, em_px, skin::kText);
  }
  if (const Figure &b = ov.own_battery; hud && !b.text.empty()) { // this computer's own battery, low: top right, level with the clock
    const bool bad = b.level == 2;
    const Rgba c = bad ? Rgba{1, 1, 1, 1} : skin::kWarn;
    const float bw = std::round(em * 1.5f), bh = std::round(em * 0.8f), tw = pt.width(b.text, em_px), all = bw + em * 0.6f + tw, x = std::round(static_cast<float>(w) - m - em * 0.6f - all), y = m + em;
    const float top = std::round(y - em * 0.33f - bh / 2), line = std::max(1.f, std::round(em / 10));
    pt.rect(x - em * 0.6f, y - em * 1.1f, all + em * 1.2f, em * 1.55f, bad ? skin::kRecord : shade, em * 0.75f);
    pt.outline(x, top, bw, bh, c, em * 0.15f, line);
    pt.rect(x + bw, top + bh * 0.3f, line * 1.5f, bh * 0.4f, c);
    pt.rect(x + 2 * line, top + 2 * line, (bw - 4 * line) * (bad ? 0.12f : 0.25f), bh - 4 * line, c);
    pt.text(x + bw + em * 0.6f, y, b.text, em_px, c);
  }
  if (!ov.status.empty()) { // what is to be said, beside the prop
    using Face = Painter::Face;
    const int prop = static_cast<int>(std::lround(kNoticePropDp * dp)), size = static_cast<int>(std::lround(kNoticeDp * dp));
    const float x = m + static_cast<float>(prop) + std::round(9 * dp), step = std::round(static_cast<float>(size) * 1.25f);
    const float least = 8 * static_cast<float>(size); // (a narrow window: under the clock)
    const float top = !ov.recording.empty() && free - x < least ? m + em * 1.9f : m;
    const std::vector<std::string> lines = pt.wrap(ov.status, size, std::max(free - x, least), Face::Bold);
    // (the lines about the prop's middle; more than it is high: from its top)
    const float over = static_cast<float>(prop) - step * static_cast<float>(lines.size());
    const float y = top + std::max(0.f, over / 2) + step / 2 + static_cast<float>(size) * 0.36f;
    spinning_prop(pt, m, top, prop, now);
    for (const auto &[face, colour] : {std::pair(Face::Edge, Rgba{0, 0, 0, 1}), std::pair(Face::Bold, Rgba{1, 1, 1, 1})})
      for (size_t i = 0; i < lines.size(); i++)
        pt.text(x, y + step * static_cast<float>(i), lines[i], size, colour, face);
  }
}

} // namespace

void Window::run(MenuActions actions, int field_fd, const std::function<bool(Field &)> &take, const std::function<bool()> &stop,
                 const std::function<void(const Shown &)> &shown, const std::function<Overlay()> &overlay, const StickLine *line) {
  Impl &p = *_p;
  const std::function<void()> picture_set = actions.picture;
  actions.fullscreen = [&p] { p.set_fullscreen(!p.is_fs); };
  p.menu->tell(std::move(actions));
  if (std::exchange(p.last_mode, p.s->mode()) != p.s->mode())
    p.pad.read(steady_s(), false); // (what was pressed during the switch: for a menu that has changed)
  p.shown = &shown;
  p.gpu.reset(), p.gpu_before.reset(), p.fine.reset(); // (the last run's picture)
  p.under = p.unseen = false, p.shape_w = p.shape_h = 0, p.host->layer_at(0, 0, 0, 0);
  Field f;
  Overlay ov;
  bool have_field = false, card = false, full_upload = true, dirty = true;
  double last_field = 0, changed = 0, next_overlay = 0, next_figures = 0, last_draw = 0;
  std::vector<uint8_t> card_px;
  std::string card_words;
  // The last picture stays this long after it, the notice saying so and for how long; then the no-signal card
  constexpr double kHoldS = 30, kFrozenS = 0.5;
  // What moves goes by itself where no fields come: this long between two draws. With vsync longer than a refresh (at
  // 50 Hz too): a draw still waiting for the display when the picture comes would hold back every one after it
  const auto move_s = [&p] { return p.vsync || !p.menu->open ? 0.021 : 0.012; };
  double moved = 0; // (the last draw where no fields came)
  const auto alone = [&](double at) { return at - last_field > (p.menu->open ? 0.1 : kFrozenS); }; // (no fields come: what moves is drawn by itself)
  // So the first field after such a draw leaves its place to the next one; it is drawn itself where none comes in this
  // time, longer than from one field to the next
  constexpr double kNextFieldS = 0.025;
  bool held = false; // (one is waiting so)
  Window::Impl::Rows fresh{1 << 30, 0}; // the picture's rows that came since the last draw
  std::array<int, 7> laid{};            // where things were in it
  // The stick line: it goes on with each new picture, and stays through the strips of one
  std::vector<StickLine::Head> heads;
  uint64_t line_of = 0;
  const auto lined = [&] { return line && p.s->line && !p.menu->open; };
  const auto follow = [&](double at) { // (true: it is another now)
    const bool had = !heads.empty();
    if (!lined() || !have_field || card || at - last_field > kFrozenS)
      return heads.clear(), had;
    const uint64_t of = f.field ? f.field : f.seq;
    if (of == line_of)
      return false;
    heads = line->heads(at, {static_cast<float>(p.s->line_tilt), static_cast<float>(p.s->line_rate), static_cast<float>(p.s->line_hover) / 100}), line_of = of;
    return had || !heads.empty();
  };

  // One frame: the picture (the field, or the card) and the figures; with the field's record for shown()
  const auto draw = [&](bool field) {
    const double at = steady_s();
    if (p.pend_w > 0 && (p.pend_w != p.w || p.pend_h != p.h)) {
      p.w = p.pend_w, p.h = p.pend_h;
      p.host->resize();
    }
    // the camera's shape (4:3 or 16:9), as large as fits, black beside it
    // (a digital picture's own)
    const int aw = p.shape_w ? p.shape_w : p.s->wide ? 16 : 4, ah = p.shape_w ? p.shape_h : p.s->wide ? 9 : 3;
    int pw = p.w, ph = p.h;
    if (pw * ah > ph * aw)
      pw = ph * aw / ah;
    else
      ph = pw * ah / aw;
    const int px = (p.w - pw) / 2, py = (p.h - ph) / 2;
    // the picture texture into (x, y, w, h), window pixels from the top
    // a texture into (x, y, w, h) by a program; blend: premultiplied over what is there
    const auto quad = [&](GLuint prog, GLuint tex, float x, float y, float w, float h, bool blend) {
      glViewport(static_cast<int>(x), p.h - static_cast<int>(y + h), static_cast<int>(w), static_cast<int>(h));
      glUseProgram(prog);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, tex);
      glBindVertexArray(p.vao);
      if (blend) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
      }
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
      glDisable(GL_BLEND);
    };
    // Only what has changed since the buffer in hand was shown is drawn again: the rows that came, and the HUD's when it leans.
    // Anything else that is new: all of it
    std::array<Window::Impl::Rows, 3 * Window::Impl::kAges> band; // (from the top, apart from each other)
    int bands = 1;
    bool whole = true;
    const auto line_was = StickLinePainter::rows(heads, py, pw, ph);
    const bool line_new = follow(at);
    {
      using Rows = Window::Impl::Rows;
      const bool hud = p.s->hud && p.hud && !p.menu->open;
      const bool leans = hud && p.hud->lean(ov, at);
      const std::array<int, 7> now_laid{p.w, p.h, pw, ph, p.s->hud, p.menu->open, card};
      const bool part = p.ages && field && have_field && !dirty && !p.gpu && !p.menu->open && ov.status.empty() && (hud || !p.s->hud) && now_laid == laid && fresh.from < fresh.to;
      laid = now_laid;
      std::rotate(p.changed.begin(), p.changed.end() - 1, p.changed.end());
      p.changed[0] = {};
      if (part) { // (a row's pixels, and those that are smoothed with it)
        const int near = ph / f.height + 3;
        p.changed[0].picture = {std::max(0, py + fresh.from * ph / f.height - near), std::min(p.h, py + (fresh.to * ph + f.height - 1) / f.height + near)};
        p.changed[0].hud = leans ? Rows{p.h - p.hud->rows(p.w, p.h), p.h} : Rows{0, 0};
        if (const auto is = StickLinePainter::rows(heads, py, pw, ph); line_new) // (where it was, and where it is)
          p.changed[0].line = is.second == 0 ? Rows{line_was.first, line_was.second} : line_was.second == 0 ? Rows{is.first, is.second} : Rows{std::min(is.first, line_was.first), std::max(is.second, line_was.second)};
      }
      fresh = {1 << 30, 0};
      EGLint age = 0;
      if (p.ages && !(eglQuerySurface(p.ed, p.es, EGL_BUFFER_AGE_EXT, &age)))
        age = 0;
      if (age > 0 && age <= Window::Impl::kAges) {
        bands = 0;
        const auto add = [&](Rows r) { // (with those it meets)
          if (r.from >= r.to)
            return;
          for (int i = 0; i < bands;)
            if (band[i].from <= r.to && r.from <= band[i].to)
              r = {std::min(r.from, band[i].from), std::max(r.to, band[i].to)}, band[i] = band[--bands], i = 0;
            else
              i++;
          band[bands++] = r;
        };
        for (int i = 0; i < age; i++)
          add(p.changed[static_cast<size_t>(i)].picture), add(p.changed[static_cast<size_t>(i)].hud), add(p.changed[static_cast<size_t>(i)].line);
        whole = band[0].from <= 0 && band[0].to >= p.h;
      }
    }
    const auto picture = [&](float x, float y, float w, float h, float radius) { // (rounded: the corners show the menu)
      if (p.under) { // (a hole in its place: the layer is behind it)
        p.host->layer_at(static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h));
        if (radius <= 0) {
          glEnable(GL_SCISSOR_TEST);
          glScissor(static_cast<int>(x), p.h - static_cast<int>(y + h), static_cast<int>(w), static_cast<int>(h));
          glClearColor(0, 0, 0, 0);
          glClear(GL_COLOR_BUFFER_BIT);
          glDisable(GL_SCISSOR_TEST);
          return;
        }
        glViewport(static_cast<int>(x), p.h - static_cast<int>(y + h), static_cast<int>(w), static_cast<int>(h));
        glUseProgram(p.prog);
        glUniform3f(p.box, w, h, radius);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, p.tex);
        glBindVertexArray(p.vao);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glDisable(GL_BLEND);
        return;
      }
      glUseProgram(p.prog);
      glUniform3f(p.box, w, h, radius);
      quad(p.prog, p.gpu ? p.gpu_tex : p.tex, x, y, w, h, radius > 0);
    };
    for (int n = 0; n < bands; n++) {
      const int foot_row = p.h - band[n].to, rows = band[n].to - band[n].from; // (as OpenGL counts them, from the foot)
      if (!whole)
        glEnable(GL_SCISSOR_TEST), glScissor(0, foot_row, p.w, rows);
      glViewport(0, 0, p.w, p.h);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
      glClearColor(0, 0, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, p.under); // (the window stays opaque: blending keeps its alpha at 1)
      p.menu->fullscreen = p.is_fs;
      if (p.menu->open) { // the menu, the picture small in its preview
        const Rect pv = p.menu->draw(*p.paint, p.w, p.h, ov.menu, at);
        p.paint->draw(p.w, p.h);
        if (have_field || card)
          picture(pv.x, pv.y, pv.w, pv.h, p.menu->preview_radius());
        p.menu->over(*p.paint, ov.menu);
        p.paint->draw(p.w, p.h);
      } else {
        p.menu->not_drawn();
        if (have_field || card)
          picture(static_cast<float>(px), static_cast<float>(py), static_cast<float>(pw), static_cast<float>(ph), 0);
        if (!heads.empty()) { // (under the figures)
          if (!p.line)
            p.line = std::make_unique<StickLinePainter>();
          p.line->draw(heads, px, py, pw, ph, p.h);
          glViewport(0, 0, p.w, p.h);
        }
        // fpvDROID's sizes by a dp that fits its 470 dp menu to the window
        const float dp = std::clamp(static_cast<float>(p.h) / 560.f, 0.8f, 3.f);
        lay_out(*p.paint, ov, p.s->hud, p.w, p.h, px, py, pw, ph, dp, at);
        p.paint->draw(p.w, p.h);
        if (p.s->hud) { // the figures as the HUD's panels
          if (!p.hud)
            p.hud = std::make_unique<Hud>();
          if (whole || band[n].to > p.h - p.hud->rows(p.w, p.h)) // (else none of it is in there)
            p.hud->draw(ov, p.w, p.h, at);
        } else { // ... as OSD characters, over the screen's 16:9 middle (the goggles' screen), last
          constexpr int kW = kp::OsdPainter::kScreenW; // (the layer: the goggles' screen, smoothed to this one by the shader)
          const int sw = std::min(p.w, p.h * 16 / 9), sh = sw * 9 / 16;
          if (auto layer = p.osd_layer.update(osd::painter(), p.osd_grid)) {
            glBindTexture(GL_TEXTURE_2D, p.osd_tex);
            if (layer != p.osd_shown) // (a new layer: all of it)
              p.osd_shown = layer, p.osd_seen = 0;
            layer->changes(p.osd_seen, [&](int lo, int hi, const uint8_t *px) {
              glTexSubImage2D(GL_TEXTURE_2D, 0, 0, lo, kW, hi - lo, GL_RGBA, GL_UNSIGNED_BYTE, px);
            });
            // (only where there are characters: the shader over all of it was over half of the graphics chip's time)
            const float x = static_cast<float>(p.w - sw) / 2, y = static_cast<float>(p.h - sh) / 2;
            const int left = static_cast<int>(x), foot = p.h - static_cast<int>(y + static_cast<float>(sh)), kH = kp::OsdPainter::kScreenH;
            glEnable(GL_SCISSOR_TEST);
            for (const osd::Box &b : p.osd_boxes) { // (its pixels: each one it touches)
              const int x0 = b.x0 * sw / kW, x1 = (b.x1 * sw + kW - 1) / kW, y0 = b.y0 * sh / kH, y1 = (b.y1 * sh + kH - 1) / kH;
              const int lo = whole ? foot + sh - y1 : std::max(foot + sh - y1, foot_row), hi = whole ? foot + sh - y0 : std::min(foot + sh - y0, foot_row + rows);
              if (hi <= lo)
                continue;
              glScissor(left + x0, lo, x1 - x0, hi - lo);
              quad(p.osd_prog, p.osd_tex, x, y, static_cast<float>(sw), static_cast<float>(sh), true);
            }
            glDisable(GL_SCISSOR_TEST);
          }
        }
      }
    }
    if (!whole)
      glDisable(GL_SCISSOR_TEST);
    const Shown rec{f.seq, f.t_first, f.t_last, f.t_decoded, 0, 0, false, false};
    const double t_swapped = p.host->swap(field ? &rec : nullptr);
    last_draw = steady_s(), dirty = held = false; // (t_swapped: on the system clock, as the capture times)
    if (field) // (the swap's own record: t_presented -1; the compositor's comes later)
      shown(Shown{f.seq, f.t_first, f.t_last, f.t_decoded, t_swapped, -1, false, false});
  };

  // Analog/Digital/Simulator switched in the menu: this one goes on until the menu shows it, moved and at rest. The window stands
  // still from the end of the one until the other has its adapter open, a second or two
  const int mode = p.s->mode();
  double shown_by = 0;
  const auto shows_switch = [&] {
    if (p.s->mode() == mode || !p.menu->open)
      return shown_by = 0, false;
    if (shown_by == 0)
      shown_by = steady_s() + 0.5;
    return (dirty || p.menu->moving()) && steady_s() < shown_by;
  };
  // The newest picture; one in a buffer of its own straight to the display where that takes it (put)
  bool put = false;
  const auto take_one = [&] {
    put = false;
    if (!take(f))
      return false;
    if (!f.gpu)
      return true;
    if (const int w = f.gpu->square ? f.gpu->width : 0, h = f.gpu->square ? f.gpu->height : 0; w != p.shape_w || h != p.shape_h)
      p.shape_w = w, p.shape_h = h, dirty = true;
    put = p.host->layer_put(f.gpu, {f.seq, f.t_first, f.t_last, f.t_decoded, now_s(), 0, false, false});
    const bool nobody = !put && f.gpu->uv_stride; // (the window's texture is of one plane)
    if (nobody && !p.unseen)
      std::fprintf(stderr, "no layer of this display takes the decoder's pictures (%.4s, %dx%d): they are not shown\n", reinterpret_cast<const char *>(&f.gpu->format), f.gpu->width, f.gpu->height);
    p.unseen = nobody;
    if (put || p.unseen)
      f.gpu.reset();
    return !p.unseen;
  };
  while (!p.closed && (shows_switch() || !stop())) { // (asked each time: it forgets a switch taken back)
    // the server's events, or the decoders' fd (vsync: only once the server has taken the last present; their newest
    // field waits)
    const bool can_draw = !(p.vsync && p.waiting);
    // (the logo moves with the picture, a draw for each field; by itself only where none come. In the menu as it changes,
    // beside a notice all the time)
    const auto moves = [&](double at) { return (p.menu->open ? p.menu->moving() : !ov.status.empty() || (p.s->hud && p.hud && p.hud->moving())) && alone(at); };
    double next = next_overlay;
    if (can_draw && moves(steady_s()))
      next = std::min(next, last_draw + move_s());
    if (can_draw && held)
      next = std::min(next, last_field + kNextFieldS);
    const int wait_ms = static_cast<int>(std::clamp(std::ceil((next - steady_s()) * 1e3), 0.0, 50.0)); // (the figures' tick too)
    const bool field_in = p.host->wait(field_fd, can_draw, wait_ms);
    if (p.closed)
      break;
    const double now = steady_s();
    if (p.s->vsync != p.vsync) { // (the menu's Vsync switch)
      p.vsync = p.s->vsync, p.waiting = false;
      p.host->set_vsync(p.vsync);
    }
    if (p.open_at > 0 && now >= p.open_at) { // (one click on the picture, no second: the menu)
      p.open_at = 0, p.menu->open = true;
      p.host->update_pointer();
      dirty = true;
    }
    for (const unsigned k : p.pad.read(now, p.active))
      p.key(k, false, "", true);
    const bool input = p.dirty; // (a click or a key: drawn at once)
    if (p.dirty)
      p.dirty = false, dirty = true;
    if (now >= next_overlay) {
      // On a steady grid: the sticks 40 a second (packets come at up to 250 Hz), the figures every fourth tick
      const double step = ov.sticks[0] >= 0 || ov.lean[0] >= 0 || p.s->stick_link >= 0 || lined() ? 0.025 : 0.1;
      next_overlay = next_overlay + step > now ? next_overlay + step : now + step;
      Overlay o = overlay();
      o.own_battery = p.battery.low(now);
      if (!p.s->hud && !o.own_battery.text.empty()) // (characters: under the link's)
        o.osd.push_back(o.own_battery);
      const std::optional<Nav> nav = std::exchange(o.nav, {});
      if ((nav && p.menu->nav(*nav, now, true)) || p.menu->idle(now))
        dirty = true, p.host->update_pointer();
      if (have_field && now - last_field > kFrozenS)
        o.status = "PICTURE FROZEN " + std::to_string(static_cast<int>(now - last_field)) + " s" + (o.status.empty() ? "" : ": " + o.status);
      if (p.unseen)
        o.status = "No layer of this display takes the decoder's pictures" + (o.status.empty() ? "" : ": " + o.status);
      if (now < next_figures - 0.005) { // (the figures: 10 a second, as a flight controller's OSD; in between only the sticks)
        const auto sticks = o.sticks, lean = o.lean;
        o = ov, o.sticks = sticks, o.lean = lean;
      } else {
        next_figures = next_figures + 0.1 > now ? next_figures + 0.1 : now + 0.1; // (on the same grid)
      }
      if (!(o == ov))
        ov = std::move(o), dirty = true;
      p.menu->tick(ov.menu, now);
      if (p.host->modes_new) // (a screen plugged in or switched on later)
        p.host->modes_new = false, p.screen->again(), dirty = true;
      if (p.screen->tick(now) || p.screen->trial()) // (its seconds are counted down in the menu)
        dirty = true;
      const hdz::Osd g = osd::grid(ov, now);
      if (std::memcmp(g.cell, p.osd_grid.cell, sizeof g.cell) != 0) // (blinking too)
        p.osd_grid = g, p.osd_boxes = osd::boxes(g), dirty = true;
      if (ov.card != card_words) // (another channel: the card names it)
        card_words = ov.card, card = false, changed = now;
    }
    if (p.pend_w > 0 && (p.pend_w != p.w || p.pend_h != p.h))
      dirty = true;
    if (can_draw && field_in && take_one()) {
      if (f.layered || put) { // (on its way already: the window is drawn with it only when that has changed)
        if (!put)
          p.host->layer_show();
        const double swapped = now_s();
        shown(Shown{f.seq, f.t_first, f.t_last, f.t_decoded, swapped, -1, false, false});
        if (!p.under)
          p.under = dirty = true;
        have_field = true, card = false, full_upload = true, last_field = now;
        const bool line_new = follow(now);
        if (dirty || line_new || p.menu->moving() || (p.s->hud && !p.menu->open && p.hud && p.hud->moving()))
          draw(false);
        continue;
      }
      if (p.under)
        p.under = false, p.host->layer_at(0, 0, 0, 0), dirty = full_upload = true;
      glBindTexture(GL_TEXTURE_2D, p.tex);
      if (f.gpu) {
        const bool own = f.gpu->square; // (our decoder's; a game's are another program's, and no reason to end)
        if (!p.import(std::move(f.gpu))) {
          if (own)
            throw std::runtime_error("the graphics driver does not take the decoder's pictures");
          if (!std::exchange(p.game_told, true))
            std::fprintf(stderr, "neither the display nor the graphics driver takes the game's pictures: they are not shown\n");
          continue;
        }
      } else if (f.width != p.tex_w || f.height != p.tex_h) {
        p.tex_w = f.width, p.tex_h = f.height;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, f.width, f.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, f.px.data());
      } else if (full_upload) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, f.width, f.height, GL_RGBA, GL_UNSIGNED_BYTE, f.px.data());
      } else if (f.y1 > f.y0) { // (the rows that are new: a whole field, or the strips since the last draw)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, f.y0, f.width, f.y1 - f.y0, GL_RGBA, GL_UNSIGNED_BYTE,
                        f.px.data() + static_cast<size_t>(f.y0) * f.width * 4);
      }
      if (p.s->fine_lines && p.s->smooth_lines && !f.gpu) {
        try {
          if (!p.fine)
            p.fine = std::make_unique<FineLines>(), dirty = true; // (it writes the rows above anew)
          p.fine->put(p.tex, f.px.data(), f.q.data(), f.width, f.height, f.y0, f.y1, f.done, f.field, f.upper);
        } catch (const std::exception &e) { // (the picture goes on without)
          std::fprintf(stderr, "Fine lines: %s\n", e.what());
          p.s->fine_lines = false;
          picture_set(); // (as the menu's switch does: the picture can go into the display's layer again)
        }
      }
      if (card || full_upload || !have_field)
        dirty = true;
      fresh.from = std::min(fresh.from, f.y0 - (p.fine ? 4 : 0)), fresh.to = std::max(fresh.to, f.y1);
      have_field = true, card = false, full_upload = false, last_field = now;
      if (p.vsync && now - moved < move_s()) { // (the display may still have that draw)
        held = true;
        continue;
      }
      draw(true);
      continue;
    }
    // (the last channel's picture does not stay: one that comes just after the change can still be its)
    if (!card && (!have_field || now - last_field > (last_field < changed + 1 ? kFrozenS : kHoldS))) { // no picture: fpvDROID's card, with the channel
      card_px.assign(720 * 576 * 4, 0);
      kp::no_signal_card(card_px, 720, 576, card_words);
      glBindTexture(GL_TEXTURE_2D, p.tex);
      p.tex_w = 720, p.tex_h = 576;
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 720, 576, 0, GL_RGBA, GL_UNSIGNED_BYTE, card_px.data());
      p.gpu.reset(), p.gpu_before.reset(), p.shape_w = p.shape_h = 0;
      p.under = false, p.host->layer_at(0, 0, 0, 0);
      card = true, have_field = false, full_upload = true, dirty = true;
    }
    // (the figures and a new size go up with the next field; without fields, by themselves)
    // (new figures wait for the next field, unless none comes: a present between two fields would hold the next one
    // back by up to a refresh where the display's refresh follows the presents)
    const bool move = moves(now) && now - last_draw >= move_s();
    if (can_draw && (move || (held ? input || now - last_field >= kNextFieldS : dirty && (card || input || now - last_draw > 0.1)))) {
      draw(held);
      if (alone(now))
        moved = last_draw;
    }
  }
}

} // namespace fpv
