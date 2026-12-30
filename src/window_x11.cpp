// SPDX-License-Identifier: GPL-2.0-only
// The window on X11 (window_impl.h), for Steam Deck's Game Mode: its gamescope takes X11 windows only (through
// Xwayland), and shows the one in front itself, full screen. Plain Xlib. No presentation times: Xwayland's Present
// completions carry the refresh before the swap (measured: PC and Deck, 5-8 ms before it), not when the picture was
// on the screen, so the on-screen figures stay out. Vsync: swap interval 1 (Mesa waits for the refresh); without, 0
// (Mesa presents at once, async: torn in where gamescope allows tearing).
#include "decode.h" // (ours first: Xlib's macros, None, Status, Bool, are not for our headers)
#include "window_impl.h"

#include <EGL/eglext.h>
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <poll.h>
#include <unistd.h>

#include <bitset>
#include <stdexcept>

namespace fpv {

namespace {

using Impl = Window::Impl;

struct X11 : Host {
  Impl *p;
  Display *d = nullptr;
  ::Window win = 0;
  Atom wm_protocols = 0, wm_delete = 0, net_state = 0, net_fs = 0;
  std::bitset<256> down; // the keys held (X repeats a held key's press: once only, as on Wayland)
  bool gone = false;     // the server: then no more calls to it

  X11(Impl &impl, bool fullscreen) : p(&impl) {
    d = XOpenDisplay(nullptr);
    if (!d)
      throw std::runtime_error("no X display (DISPLAY)");
    // The server gone (gamescope ended): closed, as on Wayland. Xlib would exit the program there, in its IO error
    // handler and again in the exit one, before main's cleanup (the MediaTek card back to Wi-Fi)
    XSetIOErrorHandler([](Display *) { return 0; });
    XSetIOErrorExitHandler(d, [](Display *, void *h) { static_cast<X11 *>(h)->hang_up(); }, this);
    const int scr = DefaultScreen(d);
    if (fullscreen) // (gamescope shows it full screen as it is; at the screen's size it needs no scaling)
      p->w = DisplayWidth(d, scr), p->h = DisplayHeight(d, scr);
    XSetWindowAttributes a{};
    a.background_pixel = BlackPixel(d, scr);
    a.event_mask = KeyPressMask | KeyReleaseMask | FocusChangeMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask |
                   StructureNotifyMask;
    win = XCreateWindow(d, RootWindow(d, scr), 0, 0, static_cast<unsigned>(p->w), static_cast<unsigned>(p->h), 0, CopyFromParent,
                        InputOutput, CopyFromParent, CWBackPixel | CWEventMask, &a);
    XStoreName(d, win, "fpvNOW");
    XClassHint cls{const_cast<char *>("fpvnow"), const_cast<char *>("fpvNOW")};
    XSetClassHint(d, win, &cls);
    wm_protocols = XInternAtom(d, "WM_PROTOCOLS", False);
    wm_delete = XInternAtom(d, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(d, win, &wm_delete, 1);
    // (gamescope finds the Steam game a window is by its process, before it is mapped)
    const long pid = getpid();
    XChangeProperty(d, win, XInternAtom(d, "_NET_WM_PID", False), XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char *>(&pid), 1);
    net_state = XInternAtom(d, "_NET_WM_STATE", False);
    net_fs = XInternAtom(d, "_NET_WM_STATE_FULLSCREEN", False);
    if (fullscreen) // (asked before mapping: the window manager starts it so)
      XChangeProperty(d, win, net_state, XA_ATOM, 32, PropModeReplace, reinterpret_cast<const unsigned char *>(&net_fs), 1);
    XkbSetDetectableAutoRepeat(d, True, nullptr); // (no made-up releases between the repeated presses)
    XMapWindow(d, win);
    p->is_fs = fullscreen;
  }
  ~X11() override { // (after the EGL surface and display are gone: Impl's)
    if (gone)
      return;
    XDestroyWindow(d, win);
    XCloseDisplay(d);
  }
  void hang_up() { gone = true, p->closed = true; }

  EGLDisplay egl_display() override { return eglGetPlatformDisplay(EGL_PLATFORM_X11_KHR, d, nullptr); }
  EGLSurface egl_surface(EGLDisplay ed, EGLConfig cfg) override { return eglCreatePlatformWindowSurface(ed, cfg, &win, nullptr); }
  void set_fullscreen(bool on) override { // (EWMH: the window manager's; the state as asked, gamescope says none)
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = win;
    e.xclient.message_type = net_state;
    e.xclient.format = 32;
    e.xclient.data.l[0] = on ? 1 : 0; // (_NET_WM_STATE_ADD / _REMOVE)
    e.xclient.data.l[1] = static_cast<long>(net_fs);
    e.xclient.data.l[3] = 1;
    XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
    p->is_fs = on;
  }
  void set_vsync(bool on) override { eglSwapInterval(p->ed, on ? 1 : 0); }
  double swap(const Shown *) override {
    eglSwapBuffers(p->ed, p->es);
    return now_s();
  }

  void dispatch() {
    while (!gone && XPending(d)) {
      XEvent e;
      XNextEvent(d, &e);
      switch (e.type) {
      case KeyPress:
        if (e.xkey.keycode >= 8 && e.xkey.keycode < 256 && !down[e.xkey.keycode]) { // (X key codes: evdev's + 8)
          down[e.xkey.keycode] = true;
          char typed[16] = {0};
          XLookupString(&e.xkey, typed, sizeof typed - 1, nullptr, nullptr);
          p->key(e.xkey.keycode - 8, e.xkey.state & ShiftMask, typed);
        }
        break;
      case KeyRelease:
        if (e.xkey.keycode < 256)
          down[e.xkey.keycode] = false;
        break;
      case FocusOut: // (a key let go elsewhere: Steam's menu took the keyboard)
        down.reset();
        p->focus(false);
        break;
      case FocusIn:
        p->focus(true);
        break;
      case ButtonPress:
        if (e.xbutton.button == Button1)
          p->press(this, static_cast<float>(e.xbutton.x), static_cast<float>(e.xbutton.y), static_cast<uint32_t>(e.xbutton.time));
        break;
      case ButtonRelease:
        if (e.xbutton.button == Button1)
          p->release(this);
        break;
      case MotionNotify:
        if (e.xmotion.state & Button1Mask)
          p->drag(this, static_cast<float>(e.xmotion.x));
        else
          p->point(static_cast<float>(e.xmotion.x), static_cast<float>(e.xmotion.y));
        break;
      case LeaveNotify:
        p->point(-1, -1);
        break;
      case ConfigureNotify:
        if (e.xconfigure.window == win)
          p->pend_w = e.xconfigure.width, p->pend_h = e.xconfigure.height;
        break;
      case ClientMessage:
        if (e.xclient.message_type == wm_protocols && static_cast<Atom>(e.xclient.data.l[0]) == wm_delete)
          p->closed = true;
        break;
      }
    }
  }
  bool wait(int field_fd, bool want_field, int ms) override {
    dispatch(); // (also what EGL's calls read into Xlib's queue, which poll() would not see; XPending flushes)
    if (gone)
      return false;
    pollfd fds[2] = {{ConnectionNumber(d), POLLIN, 0}, {field_fd, POLLIN, 0}};
    poll(fds, want_field ? 2 : 1, ms);
    if (fds[0].revents & (POLLHUP | POLLERR))
      hang_up();
    else
      dispatch();
    return want_field && (fds[1].revents & POLLIN);
  }
  std::string about() const override { return "X11, no presentation times"; }
  bool presents() const override { return false; }
};

} // namespace

std::unique_ptr<Host> x11_host(Window::Impl &p, bool fullscreen) { return std::make_unique<X11>(p, fullscreen); }

} // namespace fpv
