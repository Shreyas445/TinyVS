#ifndef _WIN32
// Tiny VS - Lightweight Linux & Raspberry Pi Native Platform Backend (X11 + POSIX mmap + openpty)
// MIT License

#include "platform.h"
#include "icons.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <spawn.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <array>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <fstream>
#include <memory>

namespace tvs {

// ============================================================================
// MappedFile (POSIX mmap)
// ============================================================================

MappedFile::~MappedFile() {
    close();
}

bool MappedFile::open(const std::string& path) {
    close();
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;

    struct stat st = {};
    if (fstat(fd, &st) < 0) {
        ::close(fd);
        return false;
    }
    if (st.st_size == 0) {
        ::close(fd);
        static const char emptyByte = 0;
        data_ = &emptyByte;
        size_ = 0;
        return true;
    }

    void* ptr = ::mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (ptr == MAP_FAILED) return false;

    data_ = static_cast<const char*>(ptr);
    size_ = static_cast<size_t>(st.st_size);
    osMapHandle_ = ptr;
    return true;
}

void MappedFile::close() {
    if (osMapHandle_ && size_ > 0) {
        ::munmap(osMapHandle_, size_);
    }
    data_ = nullptr;
    size_ = 0;
    osMapHandle_ = nullptr;
}

// ============================================================================
// PtyProcess (POSIX openpty for Linux & Raspberry Pi)
// ============================================================================

struct PtyProcess::Impl {
    int masterFd = -1;
    pid_t childPid = -1;
};

PtyProcess::PtyProcess() : impl_(new Impl()) {}

PtyProcess::~PtyProcess() {
    stop();
    delete impl_;
}

bool PtyProcess::start(const std::string& shellName, const std::string& workingDir, int cols, int rows) {
    stop();
    struct winsize ws = {};
    ws.ws_col = static_cast<unsigned short>(std::max(20, cols));
    ws.ws_row = static_cast<unsigned short>(std::max(5, rows));

    int master = -1;
    pid_t pid = forkpty(&master, nullptr, nullptr, &ws);
    if (pid < 0) return false;

    if (pid == 0) {
        if (!workingDir.empty()) {
            if (chdir(workingDir.c_str()) != 0) {}
        }
        setenv("TERM", "xterm-256color", 1);
        std::string sh = shellName.empty() ? "/bin/bash" : shellName;
        execlp(sh.c_str(), sh.c_str(), "-i", nullptr);
        execlp("/bin/sh", "/bin/sh", "-i", nullptr);
        _exit(127);
    }

    int flags = fcntl(master, F_GETFL, 0);
    fcntl(master, F_SETFL, flags | O_NONBLOCK);
    impl_->masterFd = master;
    impl_->childPid = pid;
    return true;
}

int PtyProcess::readAvailable(char* buf, int maxBytes) {
    if (impl_->masterFd < 0 || maxBytes <= 0) return -1;
    ssize_t n = ::read(impl_->masterFd, buf, static_cast<size_t>(maxBytes));
    if (n > 0) return static_cast<int>(n);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    return -1;
}

bool PtyProcess::writeInput(const char* data, int len) {
    if (impl_->masterFd < 0 || len <= 0) return false;
    return ::write(impl_->masterFd, data, static_cast<size_t>(len)) > 0;
}

void PtyProcess::resize(int cols, int rows) {
    if (impl_->masterFd >= 0) {
        struct winsize ws = {};
        ws.ws_col = static_cast<unsigned short>(std::max(20, cols));
        ws.ws_row = static_cast<unsigned short>(std::max(5, rows));
        ioctl(impl_->masterFd, TIOCSWINSZ, &ws);
    }
}

bool PtyProcess::isRunning() const {
    if (impl_->childPid <= 0) return false;
    int status = 0;
    pid_t r = waitpid(impl_->childPid, &status, WNOHANG);
    return r == 0;
}

void PtyProcess::stop() {
    if (impl_->masterFd >= 0) {
        ::close(impl_->masterFd);
        impl_->masterFd = -1;
    }
    if (impl_->childPid > 0) {
        kill(impl_->childPid, SIGTERM);
        int status = 0;
        waitpid(impl_->childPid, &status, WNOHANG);
        impl_->childPid = -1;
    }
}

// ============================================================================
// Built-in Compact 8x16 Crisp Bitmap Font Fallback + X11 Window
// ============================================================================

struct Platform::Impl {
    Display* dpy = nullptr;
    int screen = 0;
    Window win = 0;
    GC gc = nullptr;
    Atom wmDelete = None;
    int wakePipe[2] = {-1, -1};
    int width = 1280;
    int height = 800;
    bool maximized = false;
    bool focused = true;

    XFontStruct* xfonts[static_cast<size_t>(FontRole::Count)] = {};
    FontMetrics metrics[static_cast<size_t>(FontRole::Count)] = {};
    int editorFontPx = DEFAULT_CODE_FONT_PX;
    int uiScalePercent = 100;

    double fontScale(FontRole role) const {
        double scale = uiScalePercent / 100.0;
        if (role == FontRole::Editor) scale *= editorFontPx / double(DEFAULT_CODE_FONT_PX);
        return scale;
    }
    Pixmap glyphPix = 0;
    GC glyphGC = nullptr;

    std::deque<PlatformEvent> events;
    std::function<HitTestZone(int, int)> hitTestCb;
    std::function<void(int, int)> liveRepaintCb;
    std::string localClipboard;

    Impl() {
        if (pipe(wakePipe) == 0) {
            fcntl(wakePipe[0], F_SETFL, O_NONBLOCK);
            fcntl(wakePipe[1], F_SETFL, O_NONBLOCK);
        }
    }

    ~Impl() {
        if (wakePipe[0] >= 0) ::close(wakePipe[0]);
        if (wakePipe[1] >= 0) ::close(wakePipe[1]);
    }
};

Platform::Platform() : impl_(new Impl()) {}

Platform::~Platform() {
    destroyWindow();
    delete impl_;
}

bool Platform::createWindow(const std::string& title, int width, int height) {
    impl_->dpy = XOpenDisplay(nullptr);
    if (!impl_->dpy) return false;
    impl_->screen = DefaultScreen(impl_->dpy);
    int screenWidth = DisplayWidth(impl_->dpy, impl_->screen);
    int screenHeight = DisplayHeight(impl_->dpy, impl_->screen);
    width = std::min(width, screenWidth);
    height = std::min(height, screenHeight);
    impl_->width = width;
    impl_->height = height;

    impl_->win = XCreateSimpleWindow(
        impl_->dpy, RootWindow(impl_->dpy, impl_->screen),
        (screenWidth - width) / 2, (screenHeight - height) / 2,
        static_cast<unsigned int>(width), static_cast<unsigned int>(height),
        0, 0x181818, 0x181818
    );

    // Request borderless window decorations via _MOTIF_WM_HINTS so Tiny VS draws its own VS Code Title Bar
    struct MotifHints {
        unsigned long flags, functions, decorations;
        long inputMode;
        unsigned long status;
    } hints = {2, 0, 0, 0, 0};
    Atom motifAtom = XInternAtom(impl_->dpy, "_MOTIF_WM_HINTS", False);
    XChangeProperty(impl_->dpy, impl_->win, motifAtom, motifAtom, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&hints), 5);

    impl_->wmDelete = XInternAtom(impl_->dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(impl_->dpy, impl_->win, &impl_->wmDelete, 1);

    XSelectInput(impl_->dpy, impl_->win,
                 ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask |
                 PointerMotionMask | LeaveWindowMask | StructureNotifyMask | FocusChangeMask);

    XStoreName(impl_->dpy, impl_->win, title.c_str());
    char appName[] = "tinyvs";
    char appClass[] = "TinyVS";
    XClassHint classHint{appName, appClass};
    XSetClassHint(impl_->dpy, impl_->win, &classHint);

    constexpr int iconSize = 32;
    std::array<uint8_t, iconSize * iconSize * 4> rgba{};
    Icons::renderAppLogoRGBA(iconSize, rgba.data());
    std::array<unsigned long, 2 + iconSize * iconSize> icon{iconSize, iconSize};
    for (size_t i = 0; i < rgba.size() / 4; ++i) {
        icon[i + 2] = Color(rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2], rgba[i * 4 + 3]).toBGRA();
    }
    Atom netWmIcon = XInternAtom(impl_->dpy, "_NET_WM_ICON", False);
    XChangeProperty(impl_->dpy, impl_->win, netWmIcon, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(icon.data()), static_cast<int>(icon.size()));

    impl_->gc = XCreateGC(impl_->dpy, impl_->win, 0, nullptr);
    impl_->glyphPix = XCreatePixmap(impl_->dpy, impl_->win, 64, 64, 1);
    impl_->glyphGC = XCreateGC(impl_->dpy, impl_->glyphPix, 0, nullptr);

    configureFonts();
    XMapWindow(impl_->dpy, impl_->win);
    XFlush(impl_->dpy);
    return true;
}

void Platform::destroyWindow() {
    if (!impl_->dpy) return;
    for (auto& xf : impl_->xfonts) {
        if (xf) { XFreeFont(impl_->dpy, xf); xf = nullptr; }
    }
    if (impl_->glyphGC) XFreeGC(impl_->dpy, impl_->glyphGC);
    if (impl_->glyphPix) XFreePixmap(impl_->dpy, impl_->glyphPix);
    if (impl_->gc) XFreeGC(impl_->dpy, impl_->gc);
    if (impl_->win) XDestroyWindow(impl_->dpy, impl_->win);
    XCloseDisplay(impl_->dpy);
    impl_->dpy = nullptr;
}

void Platform::setWindowTitle(const std::string& title) {
    if (impl_->dpy && impl_->win) XStoreName(impl_->dpy, impl_->win, title.c_str());
}

void Platform::setHitTestCallback(std::function<HitTestZone(int x, int y)> cb) { impl_->hitTestCb = std::move(cb); }
void Platform::setLiveRepaintCallback(std::function<void(int w, int h)> cb) { impl_->liveRepaintCb = std::move(cb); }

void Platform::minimizeWindow() {
    if (impl_->dpy && impl_->win) XIconifyWindow(impl_->dpy, impl_->win, impl_->screen);
}

void Platform::toggleMaximizeWindow() {
    if (!impl_->dpy || !impl_->win) return;
    Atom wmState = XInternAtom(impl_->dpy, "_NET_WM_STATE", False);
    Atom maxH = XInternAtom(impl_->dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
    Atom maxV = XInternAtom(impl_->dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    XEvent xev = {};
    xev.type = ClientMessage;
    xev.xclient.window = impl_->win;
    xev.xclient.message_type = wmState;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = 2; // _NET_WM_STATE_TOGGLE
    xev.xclient.data.l[1] = static_cast<long>(maxH);
    xev.xclient.data.l[2] = static_cast<long>(maxV);
    XSendEvent(impl_->dpy, DefaultRootWindow(impl_->dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &xev);
    impl_->maximized = !impl_->maximized;
}

void Platform::closeWindow() {
    PlatformEvent ev;
    ev.type = EventType::Quit;
    impl_->events.push_back(ev);
}

bool Platform::isMaximized() const { return impl_->maximized; }
bool Platform::isFocused() const { return impl_->focused; }
float Platform::dpiScale() const { return 1.0f; }
void Platform::getClientSize(int& w, int& h) const { w = impl_->width; h = impl_->height; }
void Platform::setCursor(CursorShape) {}

void Platform::waitEvents(int timeoutMs) {
    if (!impl_->dpy || !impl_->events.empty()) return;
    if (XPending(impl_->dpy) == 0) {
        struct pollfd fds[2];
        fds[0].fd = ConnectionNumber(impl_->dpy);
        fds[0].events = POLLIN;
        fds[1].fd = impl_->wakePipe[0];
        fds[1].events = POLLIN;
        poll(fds, 2, timeoutMs);
        if (fds[1].revents & POLLIN) {
            char drain[64];
            if (::read(impl_->wakePipe[0], drain, sizeof(drain)) > 0) {}
            PlatformEvent wake;
            wake.type = EventType::AsyncWake;
            impl_->events.push_back(wake);
        }
    }
}

bool Platform::pollEvent(PlatformEvent& outEvent) {
    while (impl_->dpy && XPending(impl_->dpy) > 0) {
        XEvent xe;
        XNextEvent(impl_->dpy, &xe);
        auto getMods = [](unsigned int state) -> uint8_t {
            uint8_t m = Mod_None;
            if (state & ControlMask) m |= Mod_Ctrl;
            if (state & ShiftMask)   m |= Mod_Shift;
            if (state & Mod1Mask)    m |= Mod_Alt;
            if (state & Mod4Mask)    m |= Mod_Super;
            return m;
        };

        switch (xe.type) {
            case ConfigureNotify: {
                if (xe.xconfigure.width != impl_->width || xe.xconfigure.height != impl_->height) {
                    impl_->width = xe.xconfigure.width;
                    impl_->height = xe.xconfigure.height;
                    PlatformEvent ev;
                    ev.type = EventType::Resize;
                    ev.width = impl_->width;
                    ev.height = impl_->height;
                    impl_->events.push_back(ev);
                }
                break;
            }
            case Expose: {
                if (xe.xexpose.count == 0 && impl_->liveRepaintCb) {
                    impl_->liveRepaintCb(impl_->width, impl_->height);
                }
                break;
            }
            case FocusIn:  impl_->focused = true;  impl_->events.push_back({EventType::FocusIn}); break;
            case FocusOut: impl_->focused = false; impl_->events.push_back({EventType::FocusOut}); break;
            case LeaveNotify: impl_->events.push_back({EventType::MouseLeave}); break;
            case MotionNotify: {
                PlatformEvent ev;
                ev.type = EventType::MouseMove;
                ev.x = xe.xmotion.x;
                ev.y = xe.xmotion.y;
                ev.mods = getMods(xe.xmotion.state);
                impl_->events.push_back(ev);
                break;
            }
            case ButtonPress: {
                if (xe.xbutton.button >= Button4 && xe.xbutton.button <= 7) {
                    PlatformEvent ev;
                    ev.type = EventType::MouseWheel;
                    ev.x = xe.xbutton.x;
                    ev.y = xe.xbutton.y;
                    if (xe.xbutton.button <= Button5) ev.wheelDeltaY = xe.xbutton.button == Button4 ? 120 : -120;
                    else ev.wheelDeltaX = xe.xbutton.button == 6 ? -120 : 120;
                    ev.mods = getMods(xe.xbutton.state);
                    impl_->events.push_back(ev);
                } else {
                    PlatformEvent ev;
                    ev.type = EventType::MouseDown;
                    ev.x = xe.xbutton.x;
                    ev.y = xe.xbutton.y;
                    ev.mods = getMods(xe.xbutton.state);
                    ev.button = (xe.xbutton.button == Button1) ? MouseButton::Left :
                                (xe.xbutton.button == Button3) ? MouseButton::Right : MouseButton::Middle;
                    impl_->events.push_back(ev);
                }
                break;
            }
            case ButtonRelease: {
                if (xe.xbutton.button <= Button3) {
                    PlatformEvent ev;
                    ev.type = EventType::MouseUp;
                    ev.x = xe.xbutton.x;
                    ev.y = xe.xbutton.y;
                    ev.mods = getMods(xe.xbutton.state);
                    ev.button = (xe.xbutton.button == Button1) ? MouseButton::Left :
                                (xe.xbutton.button == Button3) ? MouseButton::Right : MouseButton::Middle;
                    impl_->events.push_back(ev);
                }
                break;
            }
            case KeyPress: {
                char str[32] = {};
                KeySym ks = NoSymbol;
                int len = XLookupString(&xe.xkey, str, sizeof(str) - 1, &ks, nullptr);
                uint8_t mods = getMods(xe.xkey.state);
                uint16_t k = Key_Unknown;
                if (ks >= XK_a && ks <= XK_z) k = static_cast<uint16_t>('A' + (ks - XK_a));
                else if (ks >= XK_A && ks <= XK_Z) k = static_cast<uint16_t>(ks);
                else if (ks >= XK_0 && ks <= XK_9) k = static_cast<uint16_t>(ks);
                else if (ks >= XK_F1 && ks <= XK_F12) k = static_cast<uint16_t>(Key_F1 + (ks - XK_F1));
                else {
                    switch (ks) {
                        case XK_Return: case XK_KP_Enter: k = Key_Enter; break;
                        case XK_Tab: case XK_ISO_Left_Tab: k = Key_Tab; break;
                        case XK_BackSpace: k = Key_Backspace; break;
                        case XK_Delete: k = Key_Delete; break;
                        case XK_Escape: k = Key_Escape; break;
                        case XK_Up: k = Key_Up; break;
                        case XK_Down: k = Key_Down; break;
                        case XK_Left: k = Key_Left; break;
                        case XK_Right: k = Key_Right; break;
                        case XK_Home: k = Key_Home; break;
                        case XK_End: k = Key_End; break;
                        case XK_Page_Up: k = Key_PageUp; break;
                        case XK_Page_Down: k = Key_PageDown; break;
                        case XK_Insert: k = Key_Insert; break;
                        case XK_grave: k = '`'; break;
                        case XK_minus: case XK_KP_Subtract: k = '-'; break;
                        case XK_equal: case XK_plus: case XK_KP_Add: k = '='; break;
                        case XK_KP_0: k = '0'; break;
                        case XK_bracketleft: k = '['; break;
                        case XK_bracketright: k = ']'; break;
                        case XK_backslash: k = '\\'; break;
                        case XK_semicolon: k = ';'; break;
                        case XK_apostrophe: k = '\''; break;
                        case XK_comma: k = ','; break;
                        case XK_period: k = '.'; break;
                        case XK_slash: k = '/'; break;
                        case XK_space: k = ' '; break;
                        default: break;
                    }
                }
                if (k != Key_Unknown) {
                    PlatformEvent kd;
                    kd.type = EventType::KeyDown;
                    kd.key = k;
                    kd.mods = mods;
                    impl_->events.push_back(kd);
                }
                if (len > 0 && static_cast<unsigned char>(str[0]) >= 32 && str[0] != 127 && !(mods & Mod_Ctrl)) {
                    PlatformEvent ti;
                    ti.type = EventType::TextInput;
                    ti.text.assign(str, static_cast<size_t>(len));
                    impl_->events.push_back(ti);
                }
                break;
            }
            case ClientMessage: {
                if (static_cast<Atom>(xe.xclient.data.l[0]) == impl_->wmDelete) {
                    impl_->events.push_back({EventType::Quit});
                }
                break;
            }
        }
    }
    if (impl_->events.empty()) return false;
    outEvent = std::move(impl_->events.front());
    impl_->events.pop_front();
    return true;
}

void Platform::wakeEventLoop() {
    if (impl_->wakePipe[1] >= 0) {
        char b = 1;
        if (::write(impl_->wakePipe[1], &b, 1) > 0) {}
    }
}

void Platform::presentDirtyRects(const uint32_t* bgraPixels, int bufW, int bufH, const std::vector<Rect>& dirtyRects) {
    if (!impl_->dpy || !impl_->win || !bgraPixels) return;
    Visual* vis = DefaultVisual(impl_->dpy, impl_->screen);
    int depth = DefaultDepth(impl_->dpy, impl_->screen);

    for (const Rect& r : dirtyRects) {
        Rect c = r.intersect(Rect(0, 0, bufW, bufH));
        if (c.isEmpty()) continue;
        XImage* ximg = XCreateImage(
            impl_->dpy, vis, static_cast<unsigned int>(depth), ZPixmap, 0,
            reinterpret_cast<char*>(const_cast<uint32_t*>(bgraPixels)),
            static_cast<unsigned int>(bufW), static_cast<unsigned int>(bufH), 32, bufW * 4
        );
        if (ximg) {
            XPutImage(impl_->dpy, impl_->win, impl_->gc, ximg, c.x, c.y, c.x, c.y,
                      static_cast<unsigned int>(c.w), static_cast<unsigned int>(c.h));
            ximg->data = nullptr;
            XDestroyImage(ximg);
        }
    }
    XFlush(impl_->dpy);
}

void Platform::configureFonts(int uiScalePercent) {
    impl_->uiScalePercent = uiScalePercent;
    if (!impl_->dpy || impl_->xfonts[0]) return;
    const char* candidates[] = {"9x15", "8x13", "fixed", nullptr};
    XFontStruct* loaded = nullptr;
    for (int i = 0; candidates[i]; ++i) {
        loaded = XLoadQueryFont(impl_->dpy, candidates[i]);
        if (loaded) break;
    }
    for (size_t i = 0; i < static_cast<size_t>(FontRole::Editor); ++i) {
        impl_->xfonts[i] = (i == 0) ? loaded : (loaded ? XLoadQueryFont(impl_->dpy, "fixed") : nullptr);
        XFontStruct* f = impl_->xfonts[i] ? impl_->xfonts[i] : loaded;
        if (f) {
            impl_->metrics[i].ascent = f->ascent;
            impl_->metrics[i].descent = f->descent;
            impl_->metrics[i].height = f->ascent + f->descent;
            impl_->metrics[i].aveCharWidth = std::max(6, static_cast<int>(f->max_bounds.width));
        }
    }
}

void Platform::configureEditorFont(int fontPx) {
    impl_->editorFontPx = fontPx;
}

FontMetrics Platform::getFontMetrics(FontRole role) const {
    auto baseRole = role == FontRole::Editor ? FontRole::Code : role;
    FontMetrics fm = impl_->metrics[static_cast<size_t>(baseRole)];
    double factor = impl_->fontScale(role);
    if (factor == 1.0) return fm;
    fm.ascent = static_cast<int>(std::lround(fm.ascent * factor));
    fm.descent = static_cast<int>(std::lround(fm.descent * factor));
    fm.height = fm.ascent + fm.descent;
    fm.aveCharWidth = std::max(1, static_cast<int>(std::lround(fm.aveCharWidth * factor)));
    return fm;
}

GlyphBitmap Platform::rasterizeGlyph(FontRole role, uint32_t cp) {
    auto baseRole = role == FontRole::Editor ? FontRole::Code : role;
    size_t idx = static_cast<size_t>(baseRole);
    const FontMetrics& fm = impl_->metrics[idx];
    double factor = impl_->fontScale(role);
    auto scale = [factor](int px) { return static_cast<int>(std::lround(px * factor)); };
    GlyphBitmap out;
    out.advance = std::max(1, scale(fm.aveCharWidth));
    if (!impl_->dpy || !impl_->xfonts[idx] || cp == ' ') return out;

    XFontStruct* xf = impl_->xfonts[idx];
    char ch = (cp < 128) ? static_cast<char>(cp) : '?';
    out.advance = std::max(1, scale(XTextWidth(xf, &ch, 1)));

    XSetForeground(impl_->dpy, impl_->glyphGC, 0);
    XFillRectangle(impl_->dpy, impl_->glyphPix, impl_->glyphGC, 0, 0, 64, 64);
    XSetFont(impl_->dpy, impl_->glyphGC, xf->fid);
    XSetForeground(impl_->dpy, impl_->glyphGC, 1);
    XDrawString(impl_->dpy, impl_->glyphPix, impl_->glyphGC, 2, 2 + fm.ascent, &ch, 1);

    XImage* xi = XGetImage(impl_->dpy, impl_->glyphPix, 0, 0, 32, 32, 1, XYPixmap);
    if (!xi) return out;

    int minX = 32, minY = 32, maxX = -1, maxY = -1;
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            if (XGetPixel(xi, x, y) != 0) {
                minX = std::min(minX, x); maxX = std::max(maxX, x);
                minY = std::min(minY, y); maxY = std::max(maxY, y);
            }
        }
    }
    if (maxX >= minX) {
        out.width = maxX - minX + 1;
        out.height = maxY - minY + 1;
        out.bearingX = minX - 2;
        out.bearingY = (2 + fm.ascent) - minY;
        out.alpha.resize(static_cast<size_t>(out.width) * out.height, 0);
        for (int y = minY; y <= maxY; ++y) {
            for (int x = minX; x <= maxX; ++x) {
                out.alpha[static_cast<size_t>(y - minY) * out.width + (x - minX)] = XGetPixel(xi, x, y) ? 255 : 0;
            }
        }
    }
    XDestroyImage(xi);
    if (factor == 1.0 || out.alpha.empty()) return out;

    GlyphBitmap scaled;
    scaled.advance = out.advance;
    scaled.bearingX = scale(out.bearingX);
    scaled.bearingY = scale(out.bearingY);
    scaled.width = std::max(1, scale(out.width));
    scaled.height = std::max(1, scale(out.height));
    scaled.alpha.resize(static_cast<size_t>(scaled.width) * scaled.height);
    for (int y = 0; y < scaled.height; ++y) {
        int sourceRow = (y * out.height / scaled.height) * out.width;
        for (int x = 0; x < scaled.width; ++x) {
            scaled.alpha[y * scaled.width + x] = out.alpha[sourceRow + x * out.width / scaled.width];
        }
    }
    return scaled;
}

std::string Platform::getClipboardText() { return impl_->localClipboard; }
void Platform::setClipboardText(const std::string& t) { impl_->localClipboard = t; }
std::string Platform::openFileDialog(const std::string&) { return ""; }
std::string Platform::saveFileDialog(const std::string&) { return ""; }
std::string Platform::openFolderDialog(const std::string&) { return ""; }

bool Platform::listDirectory(const std::string& dirPath, std::vector<DirEntry>& outEntries) {
    outEntries.clear();
    DIR* dir = opendir(dirPath.c_str());
    if (!dir) return false;
    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        DirEntry e;
        e.name = ent->d_name;
        std::string full = joinPath(dirPath, e.name);
        struct stat st = {};
        if (stat(full.c_str(), &st) == 0) {
            e.isDir = S_ISDIR(st.st_mode);
            e.size = static_cast<uint64_t>(st.st_size);
        }
        outEntries.push_back(std::move(e));
    }
    closedir(dir);
    std::sort(outEntries.begin(), outEntries.end(), [](const DirEntry& a, const DirEntry& b) {
        if (a.isDir != b.isDir) return a.isDir > b.isDir;
        return toLowerAscii(a.name) < toLowerAscii(b.name);
    });
    return true;
}

bool Platform::fileExists(const std::string& path) {
    struct stat st = {};
    return stat(path.c_str(), &st) == 0;
}

bool Platform::isDirectory(const std::string& path) {
    struct stat st = {};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool Platform::createDirectories(const std::string& path) {
    if (path.empty() || isDirectory(path)) return true;
    std::string p = getParentPath(path);
    if (!p.empty() && p != path) createDirectories(p);
    return mkdir(path.c_str(), 0755) == 0 || errno == EEXIST;
}

bool Platform::removeDirectoryRecursive(const std::string& path) {
    if (path.empty() || !fileExists(path)) return true;
    if (!isDirectory(path)) return unlink(path.c_str()) == 0;
    std::vector<DirEntry> entries;
    if (listDirectory(path, entries)) {
        for (const DirEntry& e : entries) {
            removeDirectoryRecursive(joinPath(path, e.name));
        }
    }
    return rmdir(path.c_str()) == 0;
}

uint64_t Platform::getFileSize(const std::string& path) {
    struct stat st = {};
    return stat(path.c_str(), &st) == 0 ? static_cast<uint64_t>(st.st_size) : 0;
}

std::string Platform::getAppConfigDir() {
    const char* home = std::getenv("HOME");
    std::string dir = joinPath(home ? home : ".", ".config/tinyvs");
    createDirectories(dir);
    return dir;
}

std::string Platform::getUserHomeDir() {
    const char* home = std::getenv("HOME");
    return home ? std::string(home) : ".";
}

std::string Platform::findExecutableInPath(const std::string& exeName) {
    if (exeName.empty()) return "";
    if (exeName.find('/') != std::string::npos) {
        return access(exeName.c_str(), X_OK) == 0 ? exeName : "";
    }
    std::vector<std::string> dirs;
    const char* pathEnv = std::getenv("PATH");
    if (pathEnv) {
        std::string p(pathEnv);
        size_t s = 0;
        while (s <= p.size()) {
            size_t c = p.find(':', s);
            std::string d = (c == std::string::npos) ? p.substr(s) : p.substr(s, c - s);
            if (!d.empty()) dirs.push_back(d);
            if (c == std::string::npos) break;
            s = c + 1;
        }
    }
    std::string home = getUserHomeDir();
    dirs.push_back(joinPath(home, ".local/bin"));
    dirs.push_back(joinPath(home, ".npm-global/bin"));
    dirs.push_back(joinPath(home, ".cargo/bin"));
    dirs.push_back("/usr/local/bin");

    for (const std::string& d : dirs) {
        std::string cand = joinPath(d, exeName);
        if (access(cand.c_str(), X_OK) == 0 && !isDirectory(cand)) return cand;
    }
    return "";
}

std::string Platform::absolutePath(const std::string& path) {
    if (path.empty()) return {};
    char* resolved = realpath(path.c_str(), nullptr);
    if (!resolved) return {};
    std::string full(resolved);
    std::free(resolved);
    return full;
}

std::string Platform::getCurrentWorkingDir() {
    char buf[4096];
    return getcwd(buf, sizeof(buf)) ? std::string(buf) : ".";
}

std::string Platform::getExecutableDir() {
    char buf[4096] = {};
    ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) return getParentPath(std::string(buf, static_cast<size_t>(len)));
    return ".";
}

void Platform::openExternalUrl(const std::string& url) {
    if (url.empty() || url.size() > 2048) return;
    for (unsigned char c : url) {
        if (c < 0x20 || c == 0x7F) return;
    }
    bool allowed = false;
    if (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0) {
        allowed = true;
    } else if (isDirectory(url)) {
        allowed = true;
    } else if (fileExists(url)) {
        std::string ext = getExtensionLower(url);
        if (ext == "html" || ext == "htm") allowed = true;
    }
    if (!allowed) return;

    // Use posix_spawnp directly (NEVER std::system) to eliminate shell command injection!
    pid_t child = -1;
    char exe[] = "xdg-open";
    std::vector<char> argBuf(url.begin(), url.end());
    argBuf.push_back('\0');
    char* argv[] = {exe, argBuf.data(), nullptr};
    posix_spawnp(&child, exe, nullptr, nullptr, argv, environ);
}

uint64_t Platform::monotonicMillis() {
    struct timespec ts = {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL + static_cast<uint64_t>(ts.tv_nsec) / 1000000ULL;
}

uint64_t Platform::processRamBytes() {
    std::ifstream f("/proc/self/statm");
    unsigned long totalPages = 0, rssPages = 0;
    if (f >> totalPages >> rssPages) {
        return static_cast<uint64_t>(rssPages) * static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
    }
    return 0;
}

void Platform::setBackgroundThreadPriority() {
    setpriority(PRIO_PROCESS, 0, 10);
}

bool Platform::loadImageFile(const std::string& path, DecodedImage& outImg) {
    outImg = DecodedImage{};
    outImg.fileBytes = getFileSize(path);
    if (outImg.fileBytes < 54 || outImg.fileBytes > 64ULL * 1024ULL * 1024ULL) return false;
    // Built-in uncompressed 24/32-bit BMP reader on Linux/Raspberry Pi (bounds & overflow hardened)
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    uint8_t hdr[54] = {};
    f.read(reinterpret_cast<char*>(hdr), 54);
    if (f.gcount() < 54 || hdr[0] != 'B' || hdr[1] != 'M') return false;
    uint32_t dataOff = 0;
    int32_t w = 0, h = 0;
    uint16_t bpp = 0;
    std::memcpy(&dataOff, &hdr[10], sizeof(dataOff));
    std::memcpy(&w, &hdr[18], sizeof(w));
    std::memcpy(&h, &hdr[22], sizeof(h));
    std::memcpy(&bpp, &hdr[28], sizeof(bpp));
    if (w <= 0 || w > 8192 || h == 0 || h == INT32_MIN) return false;
    int64_t absH64 = (h < 0) ? -static_cast<int64_t>(h) : static_cast<int64_t>(h);
    if (absH64 <= 0 || absH64 > 8192 || (bpp != 24 && bpp != 32)) return false;
    if (static_cast<uint64_t>(dataOff) >= outImg.fileBytes) return false;

    int absH = static_cast<int>(absH64);
    int bytesPerPx = bpp / 8;
    uint64_t rowStride64 = ((static_cast<uint64_t>(w) * static_cast<uint64_t>(bytesPerPx) + 3ULL) / 4ULL) * 4ULL;
    if (rowStride64 > 65536ULL || static_cast<uint64_t>(dataOff) + rowStride64 * static_cast<uint64_t>(absH) > outImg.fileBytes) {
        return false;
    }

    outImg.width = w;
    outImg.height = absH;
    outImg.pixelsBGRA.resize(static_cast<size_t>(w) * static_cast<size_t>(absH), 0xFF000000u);
    f.seekg(static_cast<std::streamoff>(dataOff));
    size_t rowStride = static_cast<size_t>(rowStride64);
    std::vector<uint8_t> row(rowStride);
    for (int y = 0; y < absH; ++y) {
        f.read(reinterpret_cast<char*>(row.data()), static_cast<std::streamsize>(rowStride));
        if (static_cast<size_t>(f.gcount()) < rowStride) return false;
        int dstY = (h > 0) ? (absH - 1 - y) : y;
        for (int x = 0; x < w; ++x) {
            size_t pxOff = static_cast<size_t>(x) * static_cast<size_t>(bytesPerPx);
            uint8_t b = row[pxOff + 0];
            uint8_t g = row[pxOff + 1];
            uint8_t r = row[pxOff + 2];
            uint8_t a = (bpp == 32) ? row[pxOff + 3] : 255;
            outImg.pixelsBGRA[static_cast<size_t>(dstY) * static_cast<size_t>(w) + static_cast<size_t>(x)] =
                (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) |
                (static_cast<uint32_t>(g) << 8) | b;
        }
    }
    return true;
}

bool Platform::httpsPostStream(
    const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& jsonBody,
    const std::function<bool(const char* data, size_t len)>& onChunk,
    std::string& outError
) {
    // Feed the request to curl over stdin so credentials stay out of process arguments.
    std::string request = "silent\nshow-error\nno-buffer\nrequest = POST\n";
    auto addOption = [&](const char* name, const std::string& value) {
        request += name;
        request += " = \"";
        for (char ch : value) {
            switch (ch) {
                case '\\': case '"': request += '\\'; request += ch; break;
                case '\t': request += "\\t"; break;
                case '\r': request += "\\r"; break;
                case '\n': request += "\\n"; break;
                case '\v': request += "\\v"; break;
                default: request += ch; break;
            }
        }
        request += "\"\n";
    };
    addOption("url", url);
    for (const auto& [name, value] : headers) {
        if (value.find_first_of("\r\n") != std::string::npos || value.find('\0') != std::string::npos) {
            outError = "Invalid HTTP header value.";
            return false;
        }
        addOption("header", name + ": " + value);
    }
    addOption("data-binary", jsonBody);

    std::unique_ptr<FILE, decltype(&std::fclose)> config(std::tmpfile(), std::fclose);
    if (!config) {
        outError = "Could not create a private curl request stream.";
        return false;
    }
    int configFd = fileno(config.get());
    if (fcntl(configFd, F_SETFD, FD_CLOEXEC) < 0 ||
        std::fwrite(request.data(), 1, request.size(), config.get()) != request.size() ||
        std::fseek(config.get(), 0, SEEK_SET) != 0) {
        outError = "Could not prepare the curl request.";
        return false;
    }

    int output[2];
    if (pipe2(output, O_CLOEXEC) != 0) {
        outError = "Could not open the curl response pipe.";
        return false;
    }

    pid_t child = -1;
    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    if (error == 0) {
        error = posix_spawn_file_actions_adddup2(&actions, configFd, STDIN_FILENO);
        if (error == 0) error = posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO);
        if (error == 0) {
            char executable[] = "curl";
            char disableConfig[] = "--disable";
            char configOption[] = "--config";
            char input[] = "-";
            char* args[] = {executable, disableConfig, configOption, input, nullptr};
            error = posix_spawnp(&child, executable, &actions, nullptr, args, environ);
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    ::close(output[1]);
    config.reset();
    if (error != 0) {
        ::close(output[0]);
        outError = "Failed to invoke curl for HTTPS request.";
        return false;
    }

    char buf[2048];
    bool canceled = false;
    ssize_t bytes;
    do {
        bytes = ::read(output[0], buf, sizeof(buf));
        if (bytes > 0 && !onChunk(buf, static_cast<size_t>(bytes))) {
            canceled = true;
            break;
        }
    } while (bytes > 0 || (bytes < 0 && errno == EINTR));
    ::close(output[0]);
    if (canceled || bytes < 0) kill(child, SIGTERM);

    int status = 0;
    pid_t waited;
    do {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (canceled) return true;
    if (bytes < 0 || waited < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        outError = "HTTPS request failed (ensure curl is installed and endpoint is reachable).";
        return false;
    }
    return true;
}

bool Platform::httpsGetStream(
    const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::function<bool(const char* data, size_t len)>& onChunk,
    std::string& outError
) {
    if (url.rfind("https://", 0) != 0) {
        outError = "Security Block: Only https:// URLs are permitted for downloads.";
        return false;
    }
    std::string request = "silent\nshow-error\nlocation\nfail\n";
    auto addOption = [&](const char* key, const std::string& value) {
        request += key;
        request += " = \"";
        for (char ch : value) {
            if (ch == '\\' || ch == '"') request.push_back('\\');
            request.push_back(ch);
        }
        request += "\"\n";
    };
    addOption("url", url);
    for (const auto& [name, value] : headers) {
        if (value.find_first_of("\r\n") != std::string::npos || value.find('\0') != std::string::npos) {
            outError = "Invalid HTTP header value.";
            return false;
        }
        addOption("header", name + ": " + value);
    }

    std::unique_ptr<FILE, decltype(&std::fclose)> config(std::tmpfile(), std::fclose);
    if (!config) {
        outError = "Could not create a private curl request stream.";
        return false;
    }
    int configFd = fileno(config.get());
    if (fcntl(configFd, F_SETFD, FD_CLOEXEC) < 0 ||
        std::fwrite(request.data(), 1, request.size(), config.get()) != request.size() ||
        std::fseek(config.get(), 0, SEEK_SET) != 0) {
        outError = "Could not prepare the curl GET request.";
        return false;
    }

    int output[2];
    if (pipe2(output, O_CLOEXEC) != 0) {
        outError = "Could not open curl pipe.";
        return false;
    }

    pid_t child = -1;
    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    if (error == 0) {
        error = posix_spawn_file_actions_adddup2(&actions, configFd, STDIN_FILENO);
        if (error == 0) error = posix_spawn_file_actions_adddup2(&actions, output[1], STDOUT_FILENO);
        if (error == 0) {
            char executable[] = "curl";
            char disableConfig[] = "--disable";
            char configOption[] = "--config";
            char input[] = "-";
            char* args[] = {executable, disableConfig, configOption, input, nullptr};
            error = posix_spawnp(&child, executable, &actions, nullptr, args, environ);
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    ::close(output[1]);
    config.reset();
    if (error != 0) {
        ::close(output[0]);
        outError = "Failed to invoke curl for HTTPS GET.";
        return false;
    }

    char buf[8192];
    bool canceled = false;
    ssize_t bytes;
    do {
        bytes = ::read(output[0], buf, sizeof(buf));
        if (bytes > 0 && !onChunk(buf, static_cast<size_t>(bytes))) {
            canceled = true;
            break;
        }
    } while (bytes > 0 || (bytes < 0 && errno == EINTR));
    ::close(output[0]);
    if (canceled || bytes < 0) kill(child, SIGTERM);

    int status = 0;
    pid_t waited;
    do {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (canceled) return true;
    if (bytes < 0 || waited < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        outError = "HTTPS GET request failed.";
        return false;
    }
    return true;
}

bool Platform::runProcessStream(
    const std::string& commandLine,
    const std::string& workingDir,
    const std::string& stdinData,
    const std::function<bool(const char* data, size_t len)>& onChunk,
    int& outExitCode,
    std::string& outError
) {
    outExitCode = -1;
    if (commandLine.empty()) {
        outError = "Empty command line.";
        return false;
    }

    int inPipe[2], outPipe[2];
    if (pipe2(inPipe, O_CLOEXEC) != 0) {
        outError = "Failed to open stdin pipe.";
        return false;
    }
    if (pipe2(outPipe, O_CLOEXEC) != 0) {
        ::close(inPipe[0]); ::close(inPipe[1]);
        outError = "Failed to open stdout pipe.";
        return false;
    }

    pid_t pid = fork();
    if (pid < 0) {
        ::close(inPipe[0]); ::close(inPipe[1]);
        ::close(outPipe[0]); ::close(outPipe[1]);
        outError = "Failed to fork CLI process.";
        return false;
    }
    if (pid == 0) {
        dup2(inPipe[0], STDIN_FILENO);
        dup2(outPipe[1], STDOUT_FILENO);
        dup2(outPipe[1], STDERR_FILENO);
        ::close(inPipe[0]); ::close(inPipe[1]);
        ::close(outPipe[0]); ::close(outPipe[1]);
        if (!workingDir.empty()) {
            if (chdir(workingDir.c_str()) != 0) {}
        }
        execl("/bin/sh", "sh", "-c", commandLine.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }

    ::close(inPipe[0]);
    ::close(outPipe[1]);
    if (!stdinData.empty()) {
        size_t sent = 0;
        while (sent < stdinData.size()) {
            ssize_t w = ::write(inPipe[1], stdinData.data() + sent, stdinData.size() - sent);
            if (w <= 0) break;
            sent += static_cast<size_t>(w);
        }
    }
    ::close(inPipe[1]);

    char buf[4096];
    bool canceled = false;
    while (true) {
        struct pollfd pfd = {};
        pfd.fd = outPipe[0];
        pfd.events = POLLIN;
        int pr = poll(&pfd, 1, 25);
        if (pr > 0 && (pfd.revents & (POLLIN | POLLHUP))) {
            ssize_t n = ::read(outPipe[0], buf, sizeof(buf));
            if (n > 0) {
                if (!onChunk(buf, static_cast<size_t>(n))) {
                    canceled = true;
                    break;
                }
            } else if (n == 0) {
                break;
            }
        } else if (pr == 0) {
            if (!onChunk("", 0)) {
                canceled = true;
                break;
            }
        } else if (errno != EINTR) {
            break;
        }
    }
    ::close(outPipe[0]);

    if (canceled) kill(pid, SIGTERM);
    int status = 0;
    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited > 0 && WIFEXITED(status)) outExitCode = WEXITSTATUS(status);
    return !canceled;
}

} // namespace tvs
#endif // !_WIN32
