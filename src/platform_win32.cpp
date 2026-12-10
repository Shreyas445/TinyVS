#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include "platform.h"
#include "icons.h"

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincodec.h>

#include <deque>
#include <mutex>

#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
#define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE 0x00020016
#endif
#ifndef EXTENDED_STARTUPINFO_PRESENT
#define EXTENDED_STARTUPINFO_PRESENT 0x00080000
#endif
#ifndef SM_CXPADDEDBORDER
#define SM_CXPADDEDBORDER 92
#endif
#ifndef BIF_NEWDIALOGSTYLE
#define BIF_NEWDIALOGSTYLE 0x00000040
#endif
#ifndef BIF_USENEWUI
#define BIF_USENEWUI (BIF_NEWDIALOGSTYLE | 0x00000010)
#endif
#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL 0x020E
#endif

namespace tvs {

namespace {

static constexpr UINT WM_TVS_WAKE = WM_APP + 42;

template <typename Fn>
static inline Fn loadDllProc(HMODULE mod, const char* name) {
    return mod ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(mod, name))) : nullptr;
}

static std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return std::wstring();
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], len);
    return out;
}

static std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return std::string();
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &out[0], len, nullptr, nullptr);
    return out;
}

static uint8_t currentKeyMods() {
    uint8_t m = Mod_None;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) m |= Mod_Ctrl;
    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0)   m |= Mod_Shift;
    if ((GetKeyState(VK_MENU) & 0x8000) != 0)    m |= Mod_Alt;
    if ((GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0) m |= Mod_Super;
    return m;
}

static uint16_t translateVK(WPARAM vk) {
    if (vk >= 'A' && vk <= 'Z') return static_cast<uint16_t>(vk);
    if (vk >= '0' && vk <= '9') return static_cast<uint16_t>(vk);
    switch (vk) {
        case VK_RETURN: return Key_Enter;
        case VK_TAB:    return Key_Tab;
        case VK_BACK:   return Key_Backspace;
        case VK_DELETE: return Key_Delete;
        case VK_ESCAPE: return Key_Escape;
        case VK_UP:     return Key_Up;
        case VK_DOWN:   return Key_Down;
        case VK_LEFT:   return Key_Left;
        case VK_RIGHT:  return Key_Right;
        case VK_HOME:   return Key_Home;
        case VK_END:    return Key_End;
        case VK_PRIOR:  return Key_PageUp;
        case VK_NEXT:   return Key_PageDown;
        case VK_INSERT: return Key_Insert;
        case VK_SPACE:  return ' ';
        case VK_OEM_3:      return '`';
        case VK_OEM_MINUS:
        case VK_SUBTRACT:   return '-';
        case VK_OEM_PLUS:
        case VK_ADD:        return '=';
        case VK_NUMPAD0:    return '0';
        case VK_OEM_4:      return '[';
        case VK_OEM_6:      return ']';
        case VK_OEM_5:      return '\\';
        case VK_OEM_1:      return ';';
        case VK_OEM_7:      return '\'';
        case VK_OEM_COMMA:  return ',';
        case VK_OEM_PERIOD: return '.';
        case VK_OEM_2:      return '/';
        default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F12) {
        return static_cast<uint16_t>(Key_F1 + (vk - VK_F1));
    }
    return Key_Unknown;
}

static HICON createRuntimeAppLogoIcon(int size) {
    std::vector<uint8_t> rgba(static_cast<size_t>(size) * size * 4u);
    Icons::renderAppLogoRGBA(size, rgba.data());

    BITMAPV5HEADER bi = {};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = size;
    bi.bV5Height = -size; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    HDC hdc = GetDC(nullptr);
    void* bits = nullptr;
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!hColor || !bits) return nullptr;

    uint32_t* dst = static_cast<uint32_t*>(bits);
    for (int i = 0; i < size * size; ++i) {
        uint8_t r = rgba[i * 4 + 0];
        uint8_t g = rgba[i * 4 + 1];
        uint8_t b = rgba[i * 4 + 2];
        uint8_t a = rgba[i * 4 + 3];
        dst[i] = (static_cast<uint32_t>(a) << 24) |
                 (static_cast<uint32_t>(r) << 16) |
                 (static_cast<uint32_t>(g) << 8)  |
                 static_cast<uint32_t>(b);
    }

    HBITMAP hMask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii = {};
    ii.fIcon = TRUE;
    ii.hbmMask = hMask;
    ii.hbmColor = hColor;
    HICON hIcon = CreateIconIndirect(&ii);
    DeleteObject(hColor);
    DeleteObject(hMask);
    return hIcon;
}

static void trimProcessMemoryGentle() {
    using EmptyWSFn = BOOL(WINAPI*)(HANDLE);
    static EmptyWSFn fn = loadDllProc<EmptyWSFn>(GetModuleHandleW(L"kernel32.dll"), "K32EmptyWorkingSet");
    if (fn) fn(GetCurrentProcess());
}

} // namespace

// ============================================================================
// MappedFile (Zero-copy OS Memory-Mapped File)
// ============================================================================

MappedFile::~MappedFile() {
    close();
}

bool MappedFile::open(const std::string& path) {
    close();
    std::wstring wpath = utf8ToWide(path);
    HANDLE hFile = CreateFileW(
        wpath.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (hFile == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER li = {};
    if (!GetFileSizeEx(hFile, &li)) {
        CloseHandle(hFile);
        return false;
    }
    if (li.QuadPart == 0) {
        CloseHandle(hFile);
        static const char emptyByte = 0;
        data_ = &emptyByte;
        size_ = 0;
        return true;
    }

    HANDLE hMap = CreateFileMappingW(hFile, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!hMap) {
        CloseHandle(hFile);
        return false;
    }
    const void* view = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        CloseHandle(hMap);
        CloseHandle(hFile);
        return false;
    }

    osFileHandle_ = hFile;
    osMapHandle_ = hMap;
    data_ = static_cast<const char*>(view);
    size_ = static_cast<size_t>(li.QuadPart);
    return true;
}

void MappedFile::close() {
    if (osMapHandle_ && data_) {
        UnmapViewOfFile(data_);
    }
    if (osMapHandle_) {
        CloseHandle(static_cast<HANDLE>(osMapHandle_));
    }
    if (osFileHandle_) {
        CloseHandle(static_cast<HANDLE>(osFileHandle_));
    }
    data_ = nullptr;
    size_ = 0;
    osMapHandle_ = nullptr;
    osFileHandle_ = nullptr;
}

// ============================================================================
// PtyProcess (Dynamic Win10/11 ConPTY + Automatic Win7/8 Pipe Fallback)
// ============================================================================

namespace {
using HPCON_T = void*;
using CreatePseudoConsoleFn  = HRESULT(WINAPI*)(COORD, HANDLE, HANDLE, DWORD, HPCON_T*);
using ResizePseudoConsoleFn  = HRESULT(WINAPI*)(HPCON_T, COORD);
using ClosePseudoConsoleFn   = void(WINAPI*)(HPCON_T);
using InitAttrListFn         = BOOL(WINAPI*)(void*, DWORD, DWORD, SIZE_T*);
using UpdateAttrFn           = BOOL(WINAPI*)(void*, DWORD, DWORD_PTR, PVOID, SIZE_T, PVOID, PSIZE_T);
using DeleteAttrListFn       = void(WINAPI*)(void*);

struct TvsStartupInfoExW {
    STARTUPINFOW StartupInfo;
    void* lpAttributeList;
};
}

struct PtyProcess::Impl {
    HANDLE hPipeInWrite = nullptr;
    HANDLE hPipeOutRead = nullptr;
    HANDLE hProcess = nullptr;
    HANDLE hThread = nullptr;
    HPCON_T hPC = nullptr;
    CreatePseudoConsoleFn fnCreatePC = nullptr;
    ResizePseudoConsoleFn fnResizePC = nullptr;
    ClosePseudoConsoleFn  fnClosePC  = nullptr;
    InitAttrListFn        fnInitAttr = nullptr;
    UpdateAttrFn          fnUpdAttr  = nullptr;
    DeleteAttrListFn      fnDelAttr  = nullptr;

    Impl() {
        HMODULE hK32 = GetModuleHandleW(L"kernel32.dll");
        if (hK32) {
            fnCreatePC = loadDllProc<CreatePseudoConsoleFn>(hK32, "CreatePseudoConsole");
            fnResizePC = loadDllProc<ResizePseudoConsoleFn>(hK32, "ResizePseudoConsole");
            fnClosePC  = loadDllProc<ClosePseudoConsoleFn>(hK32, "ClosePseudoConsole");
            fnInitAttr = loadDllProc<InitAttrListFn>(hK32, "InitializeProcThreadAttributeList");
            fnUpdAttr  = loadDllProc<UpdateAttrFn>(hK32, "UpdateProcThreadAttribute");
            fnDelAttr  = loadDllProc<DeleteAttrListFn>(hK32, "DeleteProcThreadAttributeList");
        }
    }
};

PtyProcess::PtyProcess() : impl_(new Impl()) {}

PtyProcess::~PtyProcess() {
    stop();
    delete impl_;
}

bool PtyProcess::start(const std::string& shellName, const std::string& workingDir, int cols, int rows) {
    stop();

    std::wstring cmdLine = utf8ToWide(shellName.empty() ? "cmd.exe" : shellName);
    std::wstring wCwd = utf8ToWide(workingDir);
    const wchar_t* cwdPtr = wCwd.empty() ? nullptr : wCwd.c_str();

    // Try modern ConPTY first (Windows 10 1809+ / Windows 11)
    if (impl_->fnCreatePC && impl_->fnClosePC && impl_->fnInitAttr && impl_->fnUpdAttr && impl_->fnDelAttr) {
        HANDLE hPtyInRead = nullptr, hPtyOutWrite = nullptr;
        if (CreatePipe(&hPtyInRead, &impl_->hPipeInWrite, nullptr, 0) &&
            CreatePipe(&impl_->hPipeOutRead, &hPtyOutWrite, nullptr, 0)) {
            COORD sz;
            sz.X = static_cast<SHORT>(std::max(20, cols));
            sz.Y = static_cast<SHORT>(std::max(5, rows));
            if (SUCCEEDED(impl_->fnCreatePC(sz, hPtyInRead, hPtyOutWrite, 0, &impl_->hPC))) {
                CloseHandle(hPtyInRead);
                CloseHandle(hPtyOutWrite);

                TvsStartupInfoExW siEx = {};
                siEx.StartupInfo.cb = sizeof(TvsStartupInfoExW);
                SIZE_T attrSize = 0;
                impl_->fnInitAttr(nullptr, 1, 0, &attrSize);
                std::vector<uint8_t> attrBuf(attrSize);
                siEx.lpAttributeList = attrBuf.data();

                if (impl_->fnInitAttr(siEx.lpAttributeList, 1, 0, &attrSize) &&
                    impl_->fnUpdAttr(
                        siEx.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                        impl_->hPC, sizeof(HPCON_T), nullptr, nullptr)) {
                    PROCESS_INFORMATION pi = {};
                    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
                    mutableCmd.push_back(L'\0');
                    BOOL ok = CreateProcessW(
                        nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                        EXTENDED_STARTUPINFO_PRESENT, nullptr, cwdPtr,
                        &siEx.StartupInfo, &pi
                    );
                    impl_->fnDelAttr(siEx.lpAttributeList);
                    if (ok) {
                        impl_->hProcess = pi.hProcess;
                        impl_->hThread = pi.hThread;
                        return true;
                    }
                }
            } else {
                CloseHandle(hPtyInRead);
                CloseHandle(hPtyOutWrite);
            }
        }
        stop();
    }

    // Fallback: Standard redirected anonymous pipes (works even on legacy Windows 7 Pentium laptops!)
    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hChildStdinRd = nullptr, hChildStdoutWr = nullptr;
    if (!CreatePipe(&hChildStdinRd, &impl_->hPipeInWrite, &sa, 0)) return false;
    SetHandleInformation(impl_->hPipeInWrite, HANDLE_FLAG_INHERIT, 0);

    if (!CreatePipe(&impl_->hPipeOutRead, &hChildStdoutWr, &sa, 0)) {
        CloseHandle(hChildStdinRd);
        stop();
        return false;
    }
    SetHandleInformation(impl_->hPipeOutRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = hChildStdinRd;
    si.hStdOutput = hChildStdoutWr;
    si.hStdError = hChildStdoutWr;

    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');
    BOOL ok = CreateProcessW(
        nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, cwdPtr, &si, &pi
    );
    CloseHandle(hChildStdinRd);
    CloseHandle(hChildStdoutWr);

    if (!ok) {
        stop();
        return false;
    }
    impl_->hProcess = pi.hProcess;
    impl_->hThread = pi.hThread;
    return true;
}

int PtyProcess::readAvailable(char* buf, int maxBytes) {
    if (!impl_->hPipeOutRead || maxBytes <= 0) return -1;
    DWORD avail = 0;
    if (!PeekNamedPipe(impl_->hPipeOutRead, nullptr, 0, nullptr, &avail, nullptr)) {
        return -1;
    }
    if (avail == 0) return 0;
    DWORD toRead = std::min(avail, static_cast<DWORD>(maxBytes));
    DWORD got = 0;
    if (!ReadFile(impl_->hPipeOutRead, buf, toRead, &got, nullptr)) return -1;
    return static_cast<int>(got);
}

bool PtyProcess::writeInput(const char* data, int len) {
    if (!impl_->hPipeInWrite || len <= 0) return false;
    DWORD written = 0;
    return WriteFile(impl_->hPipeInWrite, data, static_cast<DWORD>(len), &written, nullptr) != FALSE;
}

void PtyProcess::resize(int cols, int rows) {
    if (impl_->hPC && impl_->fnResizePC) {
        COORD sz;
        sz.X = static_cast<SHORT>(std::max(20, cols));
        sz.Y = static_cast<SHORT>(std::max(5, rows));
        impl_->fnResizePC(impl_->hPC, sz);
    }
}

bool PtyProcess::isRunning() const {
    if (!impl_->hProcess) return false;
    DWORD code = 0;
    if (!GetExitCodeProcess(impl_->hProcess, &code)) return false;
    return code == STILL_ACTIVE;
}

void PtyProcess::stop() {
    if (impl_->hPC && impl_->fnClosePC) {
        impl_->fnClosePC(impl_->hPC);
        impl_->hPC = nullptr;
    }
    if (impl_->hPipeInWrite) {
        CloseHandle(impl_->hPipeInWrite);
        impl_->hPipeInWrite = nullptr;
    }
    if (impl_->hPipeOutRead) {
        CloseHandle(impl_->hPipeOutRead);
        impl_->hPipeOutRead = nullptr;
    }
    if (impl_->hProcess) {
        TerminateProcess(impl_->hProcess, 0);
        CloseHandle(impl_->hProcess);
        impl_->hProcess = nullptr;
    }
    if (impl_->hThread) {
        CloseHandle(impl_->hThread);
        impl_->hThread = nullptr;
    }
}

// ============================================================================
// Platform::Impl (Win32 Window, Fonts, Glyph Rasterizer, Dialogs, WIC, WinHTTP)
// ============================================================================

struct Platform::Impl {
    HWND hwnd = nullptr;
    float dpiScale = 1.0f;
    int uiScalePercent = 100;
    bool trackingMouse = false;
    bool trackingNonClientMouse = false;
    bool focused = true;
    uint16_t pendingHighSurrogate = 0;

    std::deque<PlatformEvent> events;
    std::function<HitTestZone(int, int)> hitTestCb;
    std::function<void(int, int)> liveRepaintCb;

    HFONT fonts[static_cast<size_t>(FontRole::Count)] = {};
    FontMetrics fontMetrics[static_cast<size_t>(FontRole::Count)] = {};

    // Reusable tiny 128x128 scratch DIB for fast single-glyph alpha rasterization
    HDC glyphDC = nullptr;
    HBITMAP glyphBmp = nullptr;
    uint32_t* glyphPixels = nullptr;
    static constexpr int GLYPH_PAD_SZ = 128;

    HICON iconSmall = nullptr;
    HICON iconBig = nullptr;
    CursorShape currentCursor = CursorShape::Arrow;

    void initGlyphScratch() {
        HDC screen = GetDC(nullptr);
        glyphDC = CreateCompatibleDC(screen);
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = GLYPH_PAD_SZ;
        bi.bmiHeader.biHeight = -GLYPH_PAD_SZ;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        glyphBmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        glyphPixels = static_cast<uint32_t*>(bits);
        SelectObject(glyphDC, glyphBmp);
        SetBkMode(glyphDC, TRANSPARENT);
        SetTextColor(glyphDC, RGB(255, 255, 255));
        ReleaseDC(nullptr, screen);
    }

    void freeFonts() {
        if (glyphDC) SelectObject(glyphDC, GetStockObject(SYSTEM_FONT));
        for (auto& f : fonts) {
            if (f) { DeleteObject(f); f = nullptr; }
        }
    }

    ~Impl() {
        freeFonts();
        if (glyphDC) DeleteDC(glyphDC);
        if (glyphBmp) DeleteObject(glyphBmp);
        if (iconSmall) DestroyIcon(iconSmall);
        if (iconBig) DestroyIcon(iconBig);
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        Impl* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<Impl*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

        switch (msg) {
            case WM_NCCALCSIZE: {
                if (wParam == TRUE) {
                    if (IsZoomed(hwnd)) {
                        auto* ncp = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                        int pad = GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                        ncp->rgrc[0].left   += pad;
                        ncp->rgrc[0].top    += pad;
                        ncp->rgrc[0].right  -= pad;
                        ncp->rgrc[0].bottom -= pad;
                    }
                    return 0; // Frameless client area while retaining Aero Snap & DWM shadow!
                }
                break;
            }
            case WM_NCHITTEST: {
                POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ScreenToClient(hwnd, &pt);
                if (self->hitTestCb) {
                    switch (self->hitTestCb(pt.x, pt.y)) {
                        case HitTestZone::TitleBarCaption:   return HTCAPTION;
                        case HitTestZone::ResizeLeft:        return HTLEFT;
                        case HitTestZone::ResizeRight:       return HTRIGHT;
                        case HitTestZone::ResizeTop:         return HTTOP;
                        case HitTestZone::ResizeBottom:      return HTBOTTOM;
                        case HitTestZone::ResizeTopLeft:     return HTTOPLEFT;
                        case HitTestZone::ResizeTopRight:    return HTTOPRIGHT;
                        case HitTestZone::ResizeBottomLeft:  return HTBOTTOMLEFT;
                        case HitTestZone::ResizeBottomRight: return HTBOTTOMRIGHT;
                        case HitTestZone::MaxButton:         return HTMAXBUTTON;
                        default:                             return HTCLIENT;
                    }
                }
                return HTCLIENT;
            }
            case WM_NCLBUTTONDOWN: {
                if (wParam == HTMAXBUTTON) {
                    ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                    return 0;
                }
                break;
            }
            case WM_SETCURSOR: {
                if (LOWORD(lParam) == HTCLIENT) {
                    LPCWSTR id = IDC_ARROW;
                    switch (self->currentCursor) {
                        case CursorShape::IBeam:  id = IDC_IBEAM; break;
                        case CursorShape::Hand:   id = IDC_HAND; break;
                        case CursorShape::SizeWE: id = IDC_SIZEWE; break;
                        case CursorShape::SizeNS: id = IDC_SIZENS; break;
                        default:                  id = IDC_ARROW; break;
                    }
                    SetCursor(LoadCursorW(nullptr, id));
                    return TRUE;
                }
                break;
            }
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps;
                BeginPaint(hwnd, &ps);
                EndPaint(hwnd, &ps);
                RECT rc;
                GetClientRect(hwnd, &rc);
                if (self->liveRepaintCb && rc.right > 0 && rc.bottom > 0) {
                    self->liveRepaintCb(rc.right - rc.left, rc.bottom - rc.top);
                }
                return 0;
            }
            case WM_SIZE: {
                if (wParam == SIZE_MINIMIZED) {
                    trimProcessMemoryGentle();
                    return 0;
                }
                int w = LOWORD(lParam);
                int h = HIWORD(lParam);
                if (w > 0 && h > 0) {
                    PlatformEvent ev;
                    ev.type = EventType::Resize;
                    ev.width = w;
                    ev.height = h;
                    self->events.push_back(ev);
                    if (self->liveRepaintCb) self->liveRepaintCb(w, h);
                }
                return 0;
            }
            case WM_SETFOCUS:
            case WM_ACTIVATEAPP: {
                bool active = (msg == WM_SETFOCUS) ? true : (wParam != FALSE);
                self->focused = active;
                PlatformEvent ev;
                ev.type = active ? EventType::FocusIn : EventType::FocusOut;
                self->events.push_back(ev);
                return 0;
            }
            case WM_KILLFOCUS: {
                self->focused = false;
                PlatformEvent ev;
                ev.type = EventType::FocusOut;
                self->events.push_back(ev);
                return 0;
            }
            case WM_MOUSEMOVE:
            case WM_NCMOUSEMOVE: {
                bool nonClient = msg == WM_NCMOUSEMOVE;
                bool& tracking = nonClient ? self->trackingNonClientMouse : self->trackingMouse;
                if (!tracking) {
                    DWORD flags = TME_LEAVE;
                    if (nonClient) flags |= TME_NONCLIENT;
                    TRACKMOUSEEVENT tme = {sizeof(tme), flags, hwnd, 0};
                    tracking = TrackMouseEvent(&tme) != FALSE;
                }
                POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                if (nonClient) ScreenToClient(hwnd, &point);
                PlatformEvent ev;
                ev.type = EventType::MouseMove;
                ev.x = point.x;
                ev.y = point.y;
                ev.mods = currentKeyMods();
                self->events.push_back(ev);
                if (nonClient) break;
                return 0;
            }
            case WM_MOUSELEAVE:
            case WM_NCMOUSELEAVE: {
                if (msg == WM_MOUSELEAVE) self->trackingMouse = false;
                else self->trackingNonClientMouse = false;
                PlatformEvent ev;
                ev.type = EventType::MouseLeave;
                self->events.push_back(ev);
                return 0;
            }
            case WM_LBUTTONDOWN:
            case WM_RBUTTONDOWN:
            case WM_MBUTTONDOWN: {
                SetCapture(hwnd);
                PlatformEvent ev;
                ev.type = EventType::MouseDown;
                ev.x = GET_X_LPARAM(lParam);
                ev.y = GET_Y_LPARAM(lParam);
                ev.mods = currentKeyMods();
                ev.button = (msg == WM_LBUTTONDOWN) ? MouseButton::Left :
                            (msg == WM_RBUTTONDOWN) ? MouseButton::Right : MouseButton::Middle;
                self->events.push_back(ev);
                return 0;
            }
            case WM_LBUTTONDBLCLK: {
                PlatformEvent ev;
                ev.type = EventType::MouseDoubleClick;
                ev.x = GET_X_LPARAM(lParam);
                ev.y = GET_Y_LPARAM(lParam);
                ev.mods = currentKeyMods();
                ev.button = MouseButton::Left;
                self->events.push_back(ev);
                return 0;
            }
            case WM_LBUTTONUP:
            case WM_RBUTTONUP:
            case WM_MBUTTONUP: {
                ReleaseCapture();
                PlatformEvent ev;
                ev.type = EventType::MouseUp;
                ev.x = GET_X_LPARAM(lParam);
                ev.y = GET_Y_LPARAM(lParam);
                ev.mods = currentKeyMods();
                ev.button = (msg == WM_LBUTTONUP) ? MouseButton::Left :
                            (msg == WM_RBUTTONUP) ? MouseButton::Right : MouseButton::Middle;
                self->events.push_back(ev);
                return 0;
            }
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL: {
                POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ScreenToClient(hwnd, &pt);
                PlatformEvent ev;
                ev.type = EventType::MouseWheel;
                ev.x = pt.x;
                ev.y = pt.y;
                if (msg == WM_MOUSEWHEEL) ev.wheelDeltaY = GET_WHEEL_DELTA_WPARAM(wParam);
                else ev.wheelDeltaX = GET_WHEEL_DELTA_WPARAM(wParam);
                const WORD state = GET_KEYSTATE_WPARAM(wParam);
                ev.mods = currentKeyMods() & ~(Mod_Ctrl | Mod_Shift);
                if (state & MK_CONTROL) ev.mods |= Mod_Ctrl;
                if (state & MK_SHIFT) ev.mods |= Mod_Shift;
                self->events.push_back(ev);
                return 0;
            }
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN: {
                uint16_t k = translateVK(wParam);
                if (k != Key_Unknown) {
                    PlatformEvent ev;
                    ev.type = EventType::KeyDown;
                    ev.key = k;
                    ev.mods = currentKeyMods();
                    self->events.push_back(ev);
                    if (msg == WM_SYSKEYDOWN && wParam != VK_F4) return 0;
                }
                break;
            }
            case WM_CHAR: {
                uint16_t ch = static_cast<uint16_t>(wParam);
                if (ch >= 0xD800 && ch <= 0xDBFF) {
                    self->pendingHighSurrogate = ch;
                    return 0;
                }
                uint32_t cp = ch;
                if (ch >= 0xDC00 && ch <= 0xDFFF && self->pendingHighSurrogate != 0) {
                    cp = 0x10000u + ((static_cast<uint32_t>(self->pendingHighSurrogate - 0xD800u) << 10) |
                                      static_cast<uint32_t>(ch - 0xDC00u));
                    self->pendingHighSurrogate = 0;
                } else {
                    self->pendingHighSurrogate = 0;
                }
                // Ignore control characters handled via KeyDown
                if (cp >= 32 && cp != 127 && (currentKeyMods() & (Mod_Ctrl | Mod_Alt)) != Mod_Ctrl) {
                    PlatformEvent ev;
                    ev.type = EventType::TextInput;
                    utf8Append(ev.text, cp);
                    self->events.push_back(ev);
                }
                return 0;
            }
            case WM_DROPFILES: {
                HDROP hDrop = reinterpret_cast<HDROP>(wParam);
                UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
                for (UINT i = 0; i < count; ++i) {
                    UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                    std::wstring wpath(len + 1, L'\0');
                    DragQueryFileW(hDrop, i, &wpath[0], len + 1);
                    wpath.resize(len);
                    PlatformEvent ev;
                    ev.type = EventType::DropFile;
                    ev.text = wideToUtf8(wpath);
                    self->events.push_back(ev);
                }
                DragFinish(hDrop);
                return 0;
            }
            case WM_TVS_WAKE: {
                PlatformEvent ev;
                ev.type = EventType::AsyncWake;
                self->events.push_back(ev);
                return 0;
            }
            case WM_CLOSE: {
                PlatformEvent ev;
                ev.type = EventType::Quit;
                self->events.push_back(ev);
                return 0;
            }
            case WM_DESTROY: {
                PostQuitMessage(0);
                return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
};

Platform::Platform() : impl_(new Impl()) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
}

Platform::~Platform() {
    destroyWindow();
    delete impl_;
    CoUninitialize();
}

bool Platform::createWindow(const std::string& title, int width, int height) {
    // Enable Per-Monitor V2 DPI awareness dynamically (works on Win7 through Win11)
    HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
    if (hUser32) {
        using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
        auto fnCtx = loadDllProc<SetDpiCtxFn>(hUser32, "SetProcessDpiAwarenessContext");
        if (!fnCtx || !fnCtx(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)))) {
            using SetDpiAwareFn = BOOL(WINAPI*)();
            auto fnLegacy = loadDllProc<SetDpiAwareFn>(hUser32, "SetProcessDPIAware");
            if (fnLegacy) fnLegacy();
        }
    }

    // Native dark mode for Windows 10/11 file & folder dialogs (uxtheme ordinals 135/136)
    if (HMODULE hUx = LoadLibraryW(L"uxtheme.dll")) {
        using SetAppModeFn = int(WINAPI*)(int);
        using FlushThemesFn = void(WINAPI*)();
        auto fnMode  = loadDllProc<SetAppModeFn>(hUx, MAKEINTRESOURCEA(135));
        auto fnFlush = loadDllProc<FlushThemesFn>(hUx, MAKEINTRESOURCEA(136));
        if (fnMode) fnMode(1);
        if (fnFlush) fnFlush();
    }

    HDC screenDC = GetDC(nullptr);
    int dpiX = GetDeviceCaps(screenDC, LOGPIXELSX);
    ReleaseDC(nullptr, screenDC);
    impl_->dpiScale = (dpiX > 0) ? (static_cast<float>(dpiX) / 96.0f) : 1.0f;

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    const auto loadLogo = [hInst](int size) {
        return static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, LR_SHARED));
    };
    int largeIconSize = GetSystemMetrics(SM_CXICON);
    int smallIconSize = GetSystemMetrics(SM_CXSMICON);
    HICON largeLogo = loadLogo(largeIconSize);
    HICON smallLogo = loadLogo(smallIconSize);
    if (!largeLogo) impl_->iconBig = createRuntimeAppLogoIcon(largeIconSize);
    if (!smallLogo) impl_->iconSmall = createRuntimeAppLogoIcon(smallIconSize);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = Impl::wndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = largeLogo ? largeLogo : impl_->iconBig;
    wc.hIconSm = smallLogo ? smallLogo : impl_->iconSmall;
    wc.lpszClassName = L"TinyVS_MainWindowClass";
    RegisterClassExW(&wc);

    int scaledW = static_cast<int>(width * impl_->dpiScale);
    int scaledH = static_cast<int>(height * impl_->dpiScale);
    RECT workArea = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    int workWidth = std::max<int>(1, workArea.right - workArea.left);
    int workHeight = std::max<int>(1, workArea.bottom - workArea.top);
    scaledW = std::min(scaledW, workWidth);
    scaledH = std::min(scaledH, workHeight);
    int posX = workArea.left + (workWidth - scaledW) / 2;
    int posY = workArea.top + (workHeight - scaledH) / 2;

    std::wstring wtitle = utf8ToWide(title);
    impl_->hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        wc.lpszClassName,
        wtitle.c_str(),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        posX, posY, scaledW, scaledH,
        nullptr, nullptr, hInst, impl_
    );
    if (!impl_->hwnd) return false;

    // Enable Windows 10/11 Dark Mode window border & DWM shadow
    BOOL darkVal = TRUE;
    DwmSetWindowAttribute(impl_->hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &darkVal, sizeof(darkVal));
    MARGINS margins = {0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(impl_->hwnd, &margins);

    DragAcceptFiles(impl_->hwnd, TRUE);
    impl_->initGlyphScratch();
    configureFonts();

    ShowWindow(impl_->hwnd, SW_SHOW);
    UpdateWindow(impl_->hwnd);
    return true;
}

void Platform::destroyWindow() {
    if (impl_->hwnd) {
        DestroyWindow(impl_->hwnd);
        impl_->hwnd = nullptr;
    }
}

void Platform::setWindowTitle(const std::string& title) {
    if (impl_->hwnd) {
        std::wstring wt = utf8ToWide(title);
        SetWindowTextW(impl_->hwnd, wt.c_str());
    }
}

void Platform::setHitTestCallback(std::function<HitTestZone(int x, int y)> cb) {
    impl_->hitTestCb = std::move(cb);
}

void Platform::setLiveRepaintCallback(std::function<void(int w, int h)> cb) {
    impl_->liveRepaintCb = std::move(cb);
}

void Platform::minimizeWindow() {
    if (impl_->hwnd) ShowWindow(impl_->hwnd, SW_MINIMIZE);
}

void Platform::toggleMaximizeWindow() {
    if (impl_->hwnd) {
        ShowWindow(impl_->hwnd, IsZoomed(impl_->hwnd) ? SW_RESTORE : SW_MAXIMIZE);
    }
}

void Platform::closeWindow() {
    if (impl_->hwnd) PostMessageW(impl_->hwnd, WM_CLOSE, 0, 0);
}

bool Platform::isMaximized() const {
    return impl_->hwnd && (IsZoomed(impl_->hwnd) != FALSE);
}

bool Platform::isFocused() const {
    return impl_->focused;
}

float Platform::dpiScale() const {
    return impl_->dpiScale;
}

void Platform::getClientSize(int& w, int& h) const {
    if (!impl_->hwnd) { w = h = 0; return; }
    RECT rc = {};
    GetClientRect(impl_->hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
}

void Platform::setCursor(CursorShape shape) {
    if (impl_->currentCursor == shape) return;
    impl_->currentCursor = shape;
    LPCWSTR id = IDC_ARROW;
    switch (shape) {
        case CursorShape::IBeam:  id = IDC_IBEAM; break;
        case CursorShape::Hand:   id = IDC_HAND; break;
        case CursorShape::SizeWE: id = IDC_SIZEWE; break;
        case CursorShape::SizeNS: id = IDC_SIZENS; break;
        default:                  id = IDC_ARROW; break;
    }
    SetCursor(LoadCursorW(nullptr, id));
}

void Platform::waitEvents(int timeoutMs) {
    if (!impl_->events.empty()) return;
    MSG msg;
    if (timeoutMs < 0) {
        // Strict 0.00% CPU kernel wait until OS input or wakeEventLoop()!
        if (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        } else {
            PlatformEvent q;
            q.type = EventType::Quit;
            impl_->events.push_back(q);
        }
    } else if (timeoutMs > 0) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(timeoutMs), QS_ALLINPUT);
    }
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            PlatformEvent q;
            q.type = EventType::Quit;
            impl_->events.push_back(q);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

bool Platform::pollEvent(PlatformEvent& outEvent) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            PlatformEvent q;
            q.type = EventType::Quit;
            impl_->events.push_back(q);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (impl_->events.empty()) return false;
    outEvent = std::move(impl_->events.front());
    impl_->events.pop_front();
    return true;
}

void Platform::wakeEventLoop() {
    if (impl_->hwnd) {
        PostMessageW(impl_->hwnd, WM_TVS_WAKE, 0, 0);
    }
}

void Platform::presentDirtyRects(const uint32_t* bgraPixels, int bufW, int bufH, const std::vector<Rect>& dirtyRects) {
    if (!impl_->hwnd || !bgraPixels || dirtyRects.empty()) return;
    HDC hdc = GetDC(impl_->hwnd);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = bufW;
    bi.bmiHeader.biHeight = -bufH; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    for (const Rect& r : dirtyRects) {
        Rect c = r.intersect(Rect(0, 0, bufW, bufH));
        if (c.isEmpty()) continue;
        // SetDIBitsToDevice uses bottom-up ySrc when biHeight < 0:
        int ySrc = bufH - (c.y + c.h);
        SetDIBitsToDevice(
            hdc,
            c.x, c.y,
            static_cast<DWORD>(c.w), static_cast<DWORD>(c.h),
            c.x, ySrc,
            0, static_cast<UINT>(bufH),
            bgraPixels, &bi, DIB_RGB_COLORS
        );
    }
    ReleaseDC(impl_->hwnd, hdc);
}

void Platform::configureFonts(int uiScalePercent) {
    impl_->freeFonts();
    impl_->uiScalePercent = uiScalePercent;
    float s = impl_->dpiScale * uiScalePercent / 100.0f;
    int uiH    = -static_cast<int>(std::round(13 * s));
    int uiSmH  = -static_cast<int>(std::round(11 * s));
    int codeH  = -static_cast<int>(std::round(DEFAULT_CODE_FONT_PX * s));

    auto makeFont = [&](int h, int weight, const wchar_t* face, DWORD pitch) -> HFONT {
        return CreateFontW(
            h, 0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
             CLEARTYPE_QUALITY, pitch, face
        );
    };

    impl_->fonts[static_cast<size_t>(FontRole::UI)]       = makeFont(uiH,   FW_NORMAL,   L"Segoe UI", VARIABLE_PITCH | FF_SWISS);
    impl_->fonts[static_cast<size_t>(FontRole::UIBold)]   = makeFont(uiH,   FW_SEMIBOLD, L"Segoe UI", VARIABLE_PITCH | FF_SWISS);
    impl_->fonts[static_cast<size_t>(FontRole::UISmall)]  = makeFont(uiSmH, FW_SEMIBOLD, L"Segoe UI", VARIABLE_PITCH | FF_SWISS);
    impl_->fonts[static_cast<size_t>(FontRole::Code)]     = makeFont(codeH, FW_NORMAL,   L"Consolas", FIXED_PITCH | FF_MODERN);
    impl_->fonts[static_cast<size_t>(FontRole::CodeBold)] = makeFont(codeH, FW_BOLD,     L"Consolas", FIXED_PITCH | FF_MODERN);

    for (size_t i = 0; i < static_cast<size_t>(FontRole::Editor); ++i) {
        SelectObject(impl_->glyphDC, impl_->fonts[i]);
        TEXTMETRICW tm = {};
        GetTextMetricsW(impl_->glyphDC, &tm);
        impl_->fontMetrics[i].height = tm.tmHeight;
        impl_->fontMetrics[i].ascent = tm.tmAscent;
        impl_->fontMetrics[i].descent = tm.tmDescent;
        impl_->fontMetrics[i].aveCharWidth = std::max<int>(6, tm.tmAveCharWidth);
    }
    impl_->fontMetrics[static_cast<size_t>(FontRole::Editor)] = getFontMetrics(FontRole::Code);
}

void Platform::configureEditorFont(int fontPx) {
    auto idx = static_cast<size_t>(FontRole::Editor);
    HFONT& font = impl_->fonts[idx];
    SelectObject(impl_->glyphDC, GetStockObject(SYSTEM_FONT));
    if (font) DeleteObject(font);
    font = nullptr;
    impl_->fontMetrics[idx] = getFontMetrics(FontRole::Code);
    if (fontPx == DEFAULT_CODE_FONT_PX) return;

    int height = -static_cast<int>(std::round(fontPx * impl_->dpiScale * impl_->uiScalePercent / 100.0f));
    font = CreateFontW(height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    if (!font) return;

    SelectObject(impl_->glyphDC, font);
    TEXTMETRICW tm = {};
    GetTextMetricsW(impl_->glyphDC, &tm);
    impl_->fontMetrics[idx] = {static_cast<int>(tm.tmHeight), static_cast<int>(tm.tmAscent),
                               static_cast<int>(tm.tmDescent), std::max<int>(1, tm.tmAveCharWidth)};
}

FontMetrics Platform::getFontMetrics(FontRole role) const {
    return impl_->fontMetrics[static_cast<size_t>(role)];
}

GlyphBitmap Platform::rasterizeGlyph(FontRole role, uint32_t codepoint) {
    if (role == FontRole::Editor && !impl_->fonts[static_cast<size_t>(role)]) role = FontRole::Code;
    GlyphBitmap out;
    size_t rIdx = static_cast<size_t>(role);
    HFONT hFont = impl_->fonts[rIdx];
    const FontMetrics& fm = impl_->fontMetrics[rIdx];
    if (!hFont || !impl_->glyphDC || !impl_->glyphPixels) {
        out.advance = fm.aveCharWidth;
        return out;
    }

    SelectObject(impl_->glyphDC, hFont);
    wchar_t wbuf[3] = {};
    int wlen = 0;
    if (codepoint <= 0xFFFFu) {
        wbuf[0] = static_cast<wchar_t>(codepoint);
        wlen = 1;
    } else {
        uint32_t u = codepoint - 0x10000u;
        wbuf[0] = static_cast<wchar_t>(0xD800u | (u >> 10));
        wbuf[1] = static_cast<wchar_t>(0xDC00u | (u & 0x3FFu));
        wlen = 2;
    }

    SIZE sz = {};
    GetTextExtentPoint32W(impl_->glyphDC, wbuf, wlen, &sz);
    out.advance = std::max<int>(1, sz.cx);

    if (codepoint == ' ') return out;

    int padW = std::min<int>(Impl::GLYPH_PAD_SZ, sz.cx + 12);
    int padH = std::min<int>(Impl::GLYPH_PAD_SZ, fm.height + 8);
    for (int y = 0; y < padH; ++y) {
        std::memset(impl_->glyphPixels + y * Impl::GLYPH_PAD_SZ, 0, static_cast<size_t>(padW) * 4u);
    }

    int drawX = 4;
    int drawY = 2;
    ExtTextOutW(impl_->glyphDC, drawX, drawY, 0, nullptr, wbuf, static_cast<UINT>(wlen), nullptr);
    GdiFlush();

    int minX = padW, minY = padH, maxX = -1, maxY = -1;
    for (int y = 0; y < padH; ++y) {
        const uint32_t* row = impl_->glyphPixels + y * Impl::GLYPH_PAD_SZ;
        for (int x = 0; x < padW; ++x) {
            uint32_t px = row[x];
            if ((px & 0x00FFFFFFu) != 0) {
                if (x < minX) minX = x;
                if (x > maxX) maxX = x;
                if (y < minY) minY = y;
                if (y > maxY) maxY = y;
            }
        }
    }

    if (maxX < minX || maxY < minY) return out;

    out.width = maxX - minX + 1;
    out.height = maxY - minY + 1;
    out.bearingX = minX - drawX;
    out.bearingY = (drawY + fm.ascent) - minY;
    out.alpha.resize(static_cast<size_t>(out.width) * static_cast<size_t>(out.height));

    for (int y = minY; y <= maxY; ++y) {
        const uint32_t* row = impl_->glyphPixels + y * Impl::GLYPH_PAD_SZ;
        uint8_t* dst = out.alpha.data() + static_cast<size_t>(y - minY) * out.width;
        for (int x = minX; x <= maxX; ++x) {
            uint32_t px = row[x];
            // Perceptual luminance of ClearType RGB channels into smooth grayscale coverage
            uint32_t r = (px >> 16) & 0xFFu;
            uint32_t g = (px >> 8) & 0xFFu;
            uint32_t b = px & 0xFFu;
            dst[x - minX] = static_cast<uint8_t>((r * 77u + g * 150u + b * 29u) >> 8);
        }
    }
    return out;
}

std::string Platform::getClipboardText() {
    if (!OpenClipboard(impl_->hwnd)) return "";
    std::string res;
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData) {
        const wchar_t* wstr = static_cast<const wchar_t*>(GlobalLock(hData));
        if (wstr) {
            res = wideToUtf8(wstr);
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
    return res;
}

void Platform::setClipboardText(const std::string& text) {
    if (!OpenClipboard(impl_->hwnd)) return;
    EmptyClipboard();
    std::wstring w = utf8ToWide(text);
    size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem) {
        void* dst = GlobalLock(hMem);
        if (dst) {
            std::memcpy(dst, w.c_str(), bytes);
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        }
    }
    CloseClipboard();
}

std::string Platform::openFileDialog(const std::string& initialDir) {
    wchar_t fileBuf[MAX_PATH * 4] = {};
    std::wstring wInit = utf8ToWide(initialDir);
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = impl_->hwnd;
    ofn.lpstrFilter = L"All Files (*.*)\0*.*\0Code Files\0*.py;*.html;*.css;*.js;*.jsx;*.ts;*.tsx;*.cpp;*.c;*.h;*.md;*.json\0\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH * 4;
    ofn.lpstrInitialDir = wInit.empty() ? nullptr : wInit.c_str();
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) return wideToUtf8(fileBuf);
    return "";
}

std::string Platform::saveFileDialog(const std::string& initialPath) {
    wchar_t fileBuf[MAX_PATH * 4] = {};
    std::wstring wInit = utf8ToWide(initialPath);
    if (wInit.size() < MAX_PATH * 4 - 1) {
        std::memcpy(fileBuf, wInit.c_str(), (wInit.size() + 1) * sizeof(wchar_t));
    }
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = impl_->hwnd;
    ofn.lpstrFilter = L"All Files (*.*)\0*.*\0\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH * 4;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn)) return wideToUtf8(fileBuf);
    return "";
}

std::string Platform::openFolderDialog(const std::string& initialDir) {
    // Explorer-style folder picker with the standard address bar and locations.
    static const GUID kCLSID_FileOpenDialog = {0xDC1C5A9C, 0xE88A, 0x4DDE, {0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7}};
    static const GUID kIID_IFileOpenDialog  = {0xD57C7288, 0xD4AD, 0x4768, {0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60}};
    static const GUID kIID_IShellItem       = {0x43826D1E, 0xE718, 0x42EE, {0xBC, 0x55, 0xA1, 0xE2, 0x61, 0xC3, 0x7B, 0xFE}};

    IFileOpenDialog* dlg = nullptr;
    HRESULT hr = CoCreateInstance(kCLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, kIID_IFileOpenDialog, reinterpret_cast<void**>(&dlg));
    if (SUCCEEDED(hr) && dlg) {
        DWORD opts = 0;
        if (SUCCEEDED(dlg->GetOptions(&opts))) {
            dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
        }
        dlg->SetTitle(L"Open Folder");
        dlg->SetOkButtonLabel(L"Open Folder");
        if (!initialDir.empty()) {
            using CreateItemFn = HRESULT(WINAPI*)(PCWSTR, IBindCtx*, REFIID, void**);
            static auto fnCreateItem = loadDllProc<CreateItemFn>(GetModuleHandleW(L"shell32.dll"), "SHCreateItemFromParsingName");
            if (fnCreateItem) {
                IShellItem* initItem = nullptr;
                std::wstring wInit = utf8ToWide(initialDir);
                if (SUCCEEDED(fnCreateItem(wInit.c_str(), nullptr, kIID_IShellItem, reinterpret_cast<void**>(&initItem))) && initItem) {
                    dlg->SetDefaultFolder(initItem);
                    initItem->Release();
                }
            }
        }
        std::string picked;
        if (SUCCEEDED(dlg->Show(impl_->hwnd))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                PWSTR psz = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz) {
                    picked = wideToUtf8(psz);
                    CoTaskMemFree(psz);
                }
                item->Release();
            }
        }
        dlg->Release();
        return picked;
    }

    // Legacy fallback
    BROWSEINFOW bi = {};
    bi.hwndOwner = impl_->hwnd;
    bi.lpszTitle = L"Select Workspace Folder - Tiny VS";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return "";
    wchar_t path[MAX_PATH * 2] = {};
    std::string result;
    if (SHGetPathFromIDListW(pidl, path)) {
        result = wideToUtf8(path);
    }
    CoTaskMemFree(pidl);
    return result;
}

bool Platform::listDirectory(const std::string& dirPath, std::vector<DirEntry>& outEntries) {
    outEntries.clear();
    std::string pattern = joinPath(dirPath, "*");
    std::wstring wpat = utf8ToWide(pattern);

    WIN32_FIND_DATAW fd = {};
    HANDLE hFind = FindFirstFileExW(wpat.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (hFind == INVALID_HANDLE_VALUE) return false;

    do {
        if (fd.cFileName[0] == L'.' &&
            (fd.cFileName[1] == L'\0' || (fd.cFileName[1] == L'.' && fd.cFileName[2] == L'\0'))) {
            continue;
        }
        DirEntry e;
        e.name = wideToUtf8(fd.cFileName);
        e.isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e.size = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        outEntries.push_back(std::move(e));
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);
    std::sort(outEntries.begin(), outEntries.end(), [](const DirEntry& a, const DirEntry& b) {
        if (a.isDir != b.isDir) return a.isDir > b.isDir;
        return toLowerAscii(a.name) < toLowerAscii(b.name);
    });
    return true;
}

bool Platform::fileExists(const std::string& path) {
    DWORD attr = GetFileAttributesW(utf8ToWide(path).c_str());
    return attr != INVALID_FILE_ATTRIBUTES;
}

bool Platform::isDirectory(const std::string& path) {
    DWORD attr = GetFileAttributesW(utf8ToWide(path).c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
}

bool Platform::createDirectories(const std::string& path) {
    if (path.empty() || isDirectory(path)) return true;
    std::string parent = getParentPath(path);
    if (!parent.empty() && parent != path) createDirectories(parent);
    std::wstring wp = utf8ToWide(path);
    return CreateDirectoryW(wp.c_str(), nullptr) != FALSE || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool Platform::removeDirectoryRecursive(const std::string& path) {
    if (path.empty() || !fileExists(path)) return true;
    if (!isDirectory(path)) {
        return DeleteFileW(utf8ToWide(path).c_str()) != FALSE;
    }
    std::vector<DirEntry> entries;
    if (listDirectory(path, entries)) {
        for (const DirEntry& e : entries) {
            removeDirectoryRecursive(joinPath(path, e.name));
        }
    }
    return RemoveDirectoryW(utf8ToWide(path).c_str()) != FALSE;
}

uint64_t Platform::getFileSize(const std::string& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    if (!GetFileAttributesExW(utf8ToWide(path).c_str(), GetFileExInfoStandard, &fad)) return 0;
    return (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
}

std::string Platform::getAppConfigDir() {
    wchar_t buf[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, buf))) {
        std::string dir = joinPath(wideToUtf8(buf), "TinyVS");
        createDirectories(dir);
        return dir;
    }
    return ".";
}

std::string Platform::getUserHomeDir() {
    wchar_t buf[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, 0, buf))) {
        return wideToUtf8(buf);
    }
    const char* up = std::getenv("USERPROFILE");
    return up ? std::string(up) : ".";
}

std::string Platform::findExecutableInPath(const std::string& exeName) {
    if (exeName.empty()) return "";
    if (exeName.find('\\') != std::string::npos || exeName.find('/') != std::string::npos) {
        return fileExists(exeName) && !isDirectory(exeName) ? exeName : "";
    }

    std::wstring wName = utf8ToWide(exeName);
    const wchar_t* exts[4] = {L".exe", L".cmd", L".bat", nullptr};
    wchar_t found[MAX_PATH * 2] = {};
    for (int i = 0; i < 4; ++i) {
        DWORD n = SearchPathW(nullptr, wName.c_str(), exts[i], MAX_PATH * 2, found, nullptr);
        if (n > 0 && n < MAX_PATH * 2) {
            return wideToUtf8(std::wstring(found, n));
        }
    }

    // Also inspect common global npm / pip / cargo CLI bin directories even if not yet in PATH
    std::vector<std::string> extraDirs;
    wchar_t appData[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        extraDirs.push_back(joinPath(wideToUtf8(appData), "npm"));
    }
    std::string home = getUserHomeDir();
    if (!home.empty() && home != ".") {
        extraDirs.push_back(joinPath(joinPath(home, ".local"), "bin"));
        extraDirs.push_back(joinPath(joinPath(home, ".cargo"), "bin"));
        extraDirs.push_back(joinPath(joinPath(home, ".bun"), "bin"));
    }
    const char* extStrs[3] = {".exe", ".cmd", ".bat"};
    for (const std::string& dir : extraDirs) {
        for (const char* ext : extStrs) {
            std::string cand = joinPath(dir, exeName + ext);
            if (fileExists(cand) && !isDirectory(cand)) return cand;
        }
    }
    return "";
}

std::string Platform::absolutePath(const std::string& path) {
    if (path.empty()) return {};
    std::wstring input = utf8ToWide(path);
    DWORD size = GetFullPathNameW(input.c_str(), 0, nullptr, nullptr);
    if (!size) return {};
    std::wstring full(size, L'\0');
    DWORD len = GetFullPathNameW(input.c_str(), size, full.data(), nullptr);
    if (!len || len >= size) return {};
    return wideToUtf8(full.c_str());
}

std::string Platform::getCurrentWorkingDir() {
    DWORD len = GetCurrentDirectoryW(0, nullptr);
    if (len == 0) return ".";
    std::wstring w(len, L'\0');
    GetCurrentDirectoryW(len, &w[0]);
    if (!w.empty() && w.back() == L'\0') w.pop_back();
    return wideToUtf8(w);
}

std::string Platform::getExecutableDir() {
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    if (len == 0) return ".";
    return getParentPath(wideToUtf8(std::wstring(buf, len)));
}

void Platform::openExternalUrl(const std::string& url) {
    if (url.empty() || url.size() > 2048) return;
    for (unsigned char c : url) {
        if (c < 0x20 || c == 0x7F) return; // Reject control chars / CRLF
    }
    bool allowed = false;
    if (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0) {
        allowed = true;
    } else if (url.rfind("\\\\", 0) != 0 && url.rfind("//", 0) != 0) {
        // Allow opening existing local folders (e.g. Open Extension Folder) or local .html preview only
        if (isDirectory(url)) {
            allowed = true;
        } else if (fileExists(url)) {
            std::string ext = getExtensionLower(url);
            if (ext == "html" || ext == "htm") allowed = true;
        }
    }
    if (!allowed) return;
    std::wstring wurl = utf8ToWide(url);
    ShellExecuteW(nullptr, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

uint64_t Platform::monotonicMillis() {
    return GetTickCount64();
}

uint64_t Platform::processRamBytes() {
    struct ProcMemCounters {
        DWORD cb;
        DWORD PageFaultCount;
        SIZE_T PeakWorkingSetSize;
        SIZE_T WorkingSetSize;
        SIZE_T QuotaPeakPagedPoolUsage;
        SIZE_T QuotaPagedPoolUsage;
        SIZE_T QuotaPeakNonPagedPoolUsage;
        SIZE_T QuotaNonPagedPoolUsage;
        SIZE_T PagefileUsage;
        SIZE_T PeakPagefileUsage;
        SIZE_T PrivateUsage;
    };
    using GetMemFn = BOOL(WINAPI*)(HANDLE, ProcMemCounters*, DWORD);
    static GetMemFn fn = loadDllProc<GetMemFn>(GetModuleHandleW(L"kernel32.dll"), "K32GetProcessMemoryInfo");
    if (fn) {
        ProcMemCounters pmc = {};
        pmc.cb = sizeof(pmc);
        if (fn(GetCurrentProcess(), &pmc, sizeof(pmc))) {
            return static_cast<uint64_t>(pmc.PrivateUsage > 0 ? pmc.PrivateUsage : pmc.WorkingSetSize);
        }
    }
    return 0;
}

void Platform::setBackgroundThreadPriority() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
}

// Zero-bloat WIC image decoder (PNG, JPG, WEBP, BMP, GIF, ICO built into Windows!)
bool Platform::loadImageFile(const std::string& path, DecodedImage& outImg) {
    outImg = DecodedImage{};
    outImg.fileBytes = getFileSize(path);
    if (outImg.fileBytes == 0) return false;

    static const GUID kCLSID_WICFactory2 = {0x317d06e8, 0x5f24, 0x433d, {0xbd, 0xf7, 0x79, 0xce, 0x68, 0xd8, 0xab, 0xc2}};
    static const GUID kCLSID_WICFactory1 = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
    static const GUID kIID_IWICFactory   = {0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
    static const GUID kFmt32bppRGBA      = {0xf5c7ad2d, 0x6a8d, 0x43dd, {0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9}};

    IWICImagingFactory* factory = nullptr;
    HRESULT hr = CoCreateInstance(kCLSID_WICFactory2, nullptr, CLSCTX_INPROC_SERVER, kIID_IWICFactory, reinterpret_cast<void**>(&factory));
    if (FAILED(hr) || !factory) {
        hr = CoCreateInstance(kCLSID_WICFactory1, nullptr, CLSCTX_INPROC_SERVER, kIID_IWICFactory, reinterpret_cast<void**>(&factory));
    }
    if (FAILED(hr) || !factory) return false;

    std::wstring wpath = utf8ToWide(path);
    IWICBitmapDecoder* decoder = nullptr;
    hr = factory->CreateDecoderFromFilename(wpath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr) || !decoder) {
        factory->Release();
        return false;
    }

    IWICBitmapFrameDecode* frame = nullptr;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr) || !frame) {
        decoder->Release();
        factory->Release();
        return false;
    }

    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (w == 0 || h == 0 || w > 8192 || h > 8192) {
        frame->Release();
        decoder->Release();
        factory->Release();
        return false;
    }

    IWICFormatConverter* conv = nullptr;
    hr = factory->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr) && conv) {
        hr = conv->Initialize(frame, kFmt32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(hr)) {
            std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4u);
            hr = conv->CopyPixels(nullptr, w * 4u, static_cast<UINT>(rgba.size()), rgba.data());
            if (SUCCEEDED(hr)) {
                outImg.width = static_cast<int>(w);
                outImg.height = static_cast<int>(h);
                outImg.pixelsBGRA.resize(static_cast<size_t>(w) * h);
                for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) {
                    uint8_t r = rgba[i * 4 + 0];
                    uint8_t g = rgba[i * 4 + 1];
                    uint8_t b = rgba[i * 4 + 2];
                    uint8_t a = rgba[i * 4 + 3];
                    outImg.pixelsBGRA[i] = (static_cast<uint32_t>(a) << 24) |
                                           (static_cast<uint32_t>(r) << 16) |
                                           (static_cast<uint32_t>(g) << 8)  |
                                           static_cast<uint32_t>(b);
                }
            }
        }
        conv->Release();
    }

    frame->Release();
    decoder->Release();
    factory->Release();
    return !outImg.pixelsBGRA.empty();
}

// Zero-bloat Dynamically-Loaded WinHTTP HTTPS SSE Client (Zero header collisions, 100% static-link safe!)
bool Platform::httpsPostStream(
    const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& jsonBody,
    const std::function<bool(const char* data, size_t len)>& onChunk,
    std::string& outError
) {
    bool isHttps = true;
    std::string rest = url;
    if (rest.rfind("https://", 0) == 0) {
        isHttps = true;
        rest = rest.substr(8);
    } else if (rest.rfind("http://", 0) == 0) {
        isHttps = false;
        rest = rest.substr(7);
    } else {
        outError = "URL must start with https:// or http://";
        return false;
    }

    size_t slash = rest.find('/');
    std::string hostPort = (slash == std::string::npos) ? rest : rest.substr(0, slash);
    std::string urlPath  = (slash == std::string::npos) ? "/"  : rest.substr(slash);
    std::string host = hostPort;
    WORD port = isHttps ? 443 : 80;
    size_t colon = hostPort.find(':');
    if (colon != std::string::npos) {
        host = hostPort.substr(0, colon);
        int p = std::atoi(hostPort.substr(colon + 1).c_str());
        if (p > 0 && p <= 65535) port = static_cast<WORD>(p);
    }
    if (host.empty()) {
        outError = "Invalid host in API URL.";
        return false;
    }

    static HMODULE hWinHttp = LoadLibraryW(L"winhttp.dll");
    if (!hWinHttp) {
        outError = "Could not load system winhttp.dll.";
        return false;
    }

    using HINET = void*;
    using FnOpen      = HINET(WINAPI*)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
    using FnConnect   = HINET(WINAPI*)(HINET, LPCWSTR, WORD, DWORD);
    using FnOpenReq   = HINET(WINAPI*)(HINET, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR*, DWORD);
    using FnAddHdr    = BOOL(WINAPI*)(HINET, LPCWSTR, DWORD, DWORD);
    using FnSend      = BOOL(WINAPI*)(HINET, LPCWSTR, DWORD, LPVOID, DWORD, DWORD, DWORD_PTR);
    using FnRecv      = BOOL(WINAPI*)(HINET, LPVOID);
    using FnQueryHdr  = BOOL(WINAPI*)(HINET, DWORD, LPCWSTR, LPVOID, LPDWORD, LPDWORD);
    using FnDataAvail = BOOL(WINAPI*)(HINET, LPDWORD);
    using FnRead      = BOOL(WINAPI*)(HINET, LPVOID, DWORD, LPDWORD);
    using FnClose     = BOOL(WINAPI*)(HINET);

    static auto fnOpen      = loadDllProc<FnOpen>(hWinHttp, "WinHttpOpen");
    static auto fnConnect   = loadDllProc<FnConnect>(hWinHttp, "WinHttpConnect");
    static auto fnOpenReq   = loadDllProc<FnOpenReq>(hWinHttp, "WinHttpOpenRequest");
    static auto fnAddHdr    = loadDllProc<FnAddHdr>(hWinHttp, "WinHttpAddRequestHeaders");
    static auto fnSend      = loadDllProc<FnSend>(hWinHttp, "WinHttpSendRequest");
    static auto fnRecv      = loadDllProc<FnRecv>(hWinHttp, "WinHttpReceiveResponse");
    static auto fnQueryHdr  = loadDllProc<FnQueryHdr>(hWinHttp, "WinHttpQueryHeaders");
    static auto fnDataAvail = loadDllProc<FnDataAvail>(hWinHttp, "WinHttpQueryDataAvailable");
    static auto fnRead      = loadDllProc<FnRead>(hWinHttp, "WinHttpReadData");
    static auto fnClose     = loadDllProc<FnClose>(hWinHttp, "WinHttpCloseHandle");

    if (!fnOpen || !fnConnect || !fnOpenReq || !fnAddHdr || !fnSend || !fnRecv || !fnQueryHdr || !fnDataAvail || !fnRead || !fnClose) {
        outError = "Missing WinHTTP entry points.";
        return false;
    }

    HINET hSession = fnOpen(L"TinyVS/1.0", 0 /* DEFAULT_PROXY */, nullptr, nullptr, 0);
    if (!hSession) {
        outError = "Failed to open WinHTTP session.";
        return false;
    }

    std::wstring wHost = utf8ToWide(host);
    HINET hConnect = fnConnect(hSession, wHost.c_str(), port, 0);
    if (!hConnect) {
        fnClose(hSession);
        outError = "Failed to connect to API host: " + host;
        return false;
    }

    std::wstring wPath = utf8ToWide(urlPath);
    DWORD reqFlags = isHttps ? 0x00800000u /* WINHTTP_FLAG_SECURE */ : 0u;
    HINET hRequest = fnOpenReq(hConnect, L"POST", wPath.c_str(), nullptr, nullptr, nullptr, reqFlags);
    if (!hRequest) {
        fnClose(hConnect);
        fnClose(hSession);
        outError = "Failed to create HTTP request.";
        return false;
    }

    for (const auto& kv : headers) {
        if (kv.first.find_first_of("\r\n:") != std::string::npos ||
            kv.second.find_first_of("\r\n") != std::string::npos ||
            kv.first.find('\0') != std::string::npos ||
            kv.second.find('\0') != std::string::npos) {
            fnClose(hRequest);
            fnClose(hConnect);
            fnClose(hSession);
            outError = "Invalid HTTP header characters rejected.";
            return false;
        }
        std::wstring hdr = utf8ToWide(kv.first + ": " + kv.second + "\r\n");
        fnAddHdr(hRequest, hdr.c_str(), static_cast<DWORD>(hdr.size()), 0xA0000000u /* ADD | REPLACE */);
    }

    BOOL sent = fnSend(
        hRequest, nullptr, 0,
        const_cast<char*>(jsonBody.data()),
        static_cast<DWORD>(jsonBody.size()),
        static_cast<DWORD>(jsonBody.size()), 0
    );

    if (!sent || !fnRecv(hRequest, nullptr)) {
        fnClose(hRequest);
        fnClose(hConnect);
        fnClose(hSession);
        outError = "Network request failed (verify internet or Ollama server).";
        return false;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    // WINHTTP_QUERY_STATUS_CODE (19) | WINHTTP_QUERY_FLAG_NUMBER (0x20000000)
    fnQueryHdr(hRequest, 19u | 0x20000000u, nullptr, &statusCode, &statusSize, nullptr);

    std::string errBody;
    char buf[4096];
    DWORD avail = 0;
    while (fnDataAvail(hRequest, &avail) && avail > 0) {
        DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
        DWORD got = 0;
        if (!fnRead(hRequest, buf, toRead, &got) || got == 0) break;
        if (statusCode >= 400) {
            errBody.append(buf, got);
        } else {
            if (!onChunk(buf, got)) break;
        }
    }

    fnClose(hRequest);
    fnClose(hConnect);
    fnClose(hSession);

    if (statusCode >= 400) {
        outError = "HTTP " + std::to_string(statusCode) + ": " + errBody.substr(0, 400);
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
    // Strictly enforce HTTPS on GET downloads (prevents MITM downgrade on OpenVSX / GitHub Releases)
    bool isHttps = true;
    std::string rest = url;
    if (rest.rfind("https://", 0) == 0) {
        isHttps = true;
        rest = rest.substr(8);
    } else {
        outError = "Security Block: Only https:// URLs are permitted for downloads.";
        return false;
    }

    size_t slash = rest.find('/');
    std::string hostPort = (slash == std::string::npos) ? rest : rest.substr(0, slash);
    std::string urlPath  = (slash == std::string::npos) ? "/"  : rest.substr(slash);
    std::string host = hostPort;
    WORD port = isHttps ? 443 : 80;
    size_t colon = hostPort.find(':');
    if (colon != std::string::npos) {
        host = hostPort.substr(0, colon);
        int p = std::atoi(hostPort.substr(colon + 1).c_str());
        if (p > 0 && p <= 65535) port = static_cast<WORD>(p);
    }
    if (host.empty()) {
        outError = "Invalid host in URL.";
        return false;
    }

    static HMODULE hWinHttp = LoadLibraryW(L"winhttp.dll");
    if (!hWinHttp) {
        outError = "Could not load system winhttp.dll.";
        return false;
    }

    using HINET = void*;
    using FnOpen       = HINET(WINAPI*)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
    using FnConnect    = HINET(WINAPI*)(HINET, LPCWSTR, WORD, DWORD);
    using FnOpenReq    = HINET(WINAPI*)(HINET, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR*, DWORD);
    using FnSetOpt     = BOOL(WINAPI*)(HINET, DWORD, LPVOID, DWORD);
    using FnAddHdr     = BOOL(WINAPI*)(HINET, LPCWSTR, DWORD, DWORD);
    using FnSend       = BOOL(WINAPI*)(HINET, LPCWSTR, DWORD, LPVOID, DWORD, DWORD, DWORD_PTR);
    using FnRecv       = BOOL(WINAPI*)(HINET, LPVOID);
    using FnQueryHdr   = BOOL(WINAPI*)(HINET, DWORD, LPCWSTR, LPVOID, LPDWORD, LPDWORD);
    using FnDataAvail  = BOOL(WINAPI*)(HINET, LPDWORD);
    using FnRead       = BOOL(WINAPI*)(HINET, LPVOID, DWORD, LPDWORD);
    using FnClose      = BOOL(WINAPI*)(HINET);

    static auto fnOpen      = loadDllProc<FnOpen>(hWinHttp, "WinHttpOpen");
    static auto fnConnect   = loadDllProc<FnConnect>(hWinHttp, "WinHttpConnect");
    static auto fnOpenReq   = loadDllProc<FnOpenReq>(hWinHttp, "WinHttpOpenRequest");
    static auto fnSetOpt    = loadDllProc<FnSetOpt>(hWinHttp, "WinHttpSetOption");
    static auto fnAddHdr    = loadDllProc<FnAddHdr>(hWinHttp, "WinHttpAddRequestHeaders");
    static auto fnSend      = loadDllProc<FnSend>(hWinHttp, "WinHttpSendRequest");
    static auto fnRecv      = loadDllProc<FnRecv>(hWinHttp, "WinHttpReceiveResponse");
    static auto fnQueryHdr  = loadDllProc<FnQueryHdr>(hWinHttp, "WinHttpQueryHeaders");
    static auto fnDataAvail = loadDllProc<FnDataAvail>(hWinHttp, "WinHttpQueryDataAvailable");
    static auto fnRead      = loadDllProc<FnRead>(hWinHttp, "WinHttpReadData");
    static auto fnClose     = loadDllProc<FnClose>(hWinHttp, "WinHttpCloseHandle");

    if (!fnOpen || !fnConnect || !fnOpenReq || !fnAddHdr || !fnSend || !fnRecv || !fnQueryHdr || !fnDataAvail || !fnRead || !fnClose) {
        outError = "Missing WinHTTP entry points.";
        return false;
    }

    HINET hSession = fnOpen(L"TinyVS/1.0", 0, nullptr, nullptr, 0);
    if (!hSession) {
        outError = "Failed to open WinHTTP session.";
        return false;
    }

    std::wstring wHost = utf8ToWide(host);
    HINET hConnect = fnConnect(hSession, wHost.c_str(), port, 0);
    if (!hConnect) {
        fnClose(hSession);
        outError = "Failed to connect to host: " + host;
        return false;
    }

    std::wstring wPath = utf8ToWide(urlPath);
    DWORD reqFlags = isHttps ? 0x00800000u : 0u;
    HINET hRequest = fnOpenReq(hConnect, L"GET", wPath.c_str(), nullptr, nullptr, nullptr, reqFlags);
    if (!hRequest) {
        fnClose(hConnect);
        fnClose(hSession);
        outError = "Failed to create HTTP GET request.";
        return false;
    }

    if (fnSetOpt) {
        // WINHTTP_OPTION_REDIRECT_POLICY (88) = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP (1)
        DWORD policy = 1u;
        fnSetOpt(hRequest, 88u, &policy, sizeof(policy));
    }

    for (const auto& kv : headers) {
        if (kv.first.find_first_of("\r\n:") != std::string::npos ||
            kv.second.find_first_of("\r\n") != std::string::npos ||
            kv.first.find('\0') != std::string::npos ||
            kv.second.find('\0') != std::string::npos) {
            fnClose(hRequest);
            fnClose(hConnect);
            fnClose(hSession);
            outError = "Invalid HTTP header characters rejected.";
            return false;
        }
        std::wstring hdr = utf8ToWide(kv.first + ": " + kv.second + "\r\n");
        fnAddHdr(hRequest, hdr.c_str(), static_cast<DWORD>(hdr.size()), 0xA0000000u);
    }

    BOOL sent = fnSend(hRequest, nullptr, 0, nullptr, 0, 0, 0);
    if (!sent || !fnRecv(hRequest, nullptr)) {
        fnClose(hRequest);
        fnClose(hConnect);
        fnClose(hSession);
        outError = "Network GET request failed (check internet connection).";
        return false;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    fnQueryHdr(hRequest, 19u | 0x20000000u, nullptr, &statusCode, &statusSize, nullptr);

    std::string errBody;
    char buf[8192];
    DWORD avail = 0;
    while (fnDataAvail(hRequest, &avail) && avail > 0) {
        DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
        DWORD got = 0;
        if (!fnRead(hRequest, buf, toRead, &got) || got == 0) break;
        if (statusCode >= 400) {
            if (errBody.size() < 400) errBody.append(buf, got);
        } else {
            if (!onChunk(buf, got)) break;
        }
    }

    fnClose(hRequest);
    fnClose(hConnect);
    fnClose(hSession);

    if (statusCode >= 400) {
        outError = "HTTP " + std::to_string(statusCode) + ": " + errBody.substr(0, 300);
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

    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hStdinRd = nullptr, hStdinWr = nullptr;
    HANDLE hStdoutRd = nullptr, hStdoutWr = nullptr;
    if (!CreatePipe(&hStdinRd, &hStdinWr, &sa, 0)) {
        outError = "Failed to create stdin pipe.";
        return false;
    }
    SetHandleInformation(hStdinWr, HANDLE_FLAG_INHERIT, 0);

    if (!CreatePipe(&hStdoutRd, &hStdoutWr, &sa, 0)) {
        CloseHandle(hStdinRd);
        CloseHandle(hStdinWr);
        outError = "Failed to create stdout pipe.";
        return false;
    }
    SetHandleInformation(hStdoutRd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = hStdinRd;
    si.hStdOutput = hStdoutWr;
    si.hStdError = hStdoutWr;

    PROCESS_INFORMATION pi = {};
    std::wstring wCmd = utf8ToWide(commandLine);
    std::vector<wchar_t> mutableCmd(wCmd.begin(), wCmd.end());
    mutableCmd.push_back(L'\0');
    std::wstring wCwd = utf8ToWide(workingDir);
    const wchar_t* cwdPtr = wCwd.empty() ? nullptr : wCwd.c_str();

    BOOL ok = CreateProcessW(
        nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, cwdPtr, &si, &pi
    );
    CloseHandle(hStdinRd);
    CloseHandle(hStdoutWr);

    if (!ok) {
        CloseHandle(hStdinWr);
        CloseHandle(hStdoutRd);
        outError = "Failed to launch process (check CLI installation).";
        return false;
    }

    if (!stdinData.empty()) {
        size_t sent = 0;
        while (sent < stdinData.size()) {
            DWORD chunk = static_cast<DWORD>(std::min<size_t>(4096, stdinData.size() - sent));
            DWORD written = 0;
            if (!WriteFile(hStdinWr, stdinData.data() + sent, chunk, &written, nullptr) || written == 0) break;
            sent += written;
        }
    }
    CloseHandle(hStdinWr);

    char buf[4096];
    bool canceled = false;
    while (true) {
        DWORD avail = 0;
        bool pipeAlive = (PeekNamedPipe(hStdoutRd, nullptr, 0, nullptr, &avail, nullptr) != FALSE);
        if (pipeAlive && avail > 0) {
            DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
            DWORD got = 0;
            if (ReadFile(hStdoutRd, buf, toRead, &got, nullptr) && got > 0) {
                if (!onChunk(buf, got)) {
                    canceled = true;
                    break;
                }
            }
            continue;
        }
        // Poll cancellation even while waiting for slow CLI startup
        if (!onChunk("", 0)) {
            canceled = true;
            break;
        }
        if (!pipeAlive) break;
        DWORD wr = WaitForSingleObject(pi.hProcess, 20);
        if (wr == WAIT_OBJECT_0) {
            // Drain any remaining buffered bytes after exit
            while (PeekNamedPipe(hStdoutRd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
                DWORD got = 0;
                if (!ReadFile(hStdoutRd, buf, toRead, &got, nullptr) || got == 0) break;
                if (!onChunk(buf, got)) { canceled = true; break; }
            }
            break;
        }
    }

    if (canceled) {
        TerminateProcess(pi.hProcess, 1);
    }
    DWORD ec = 0;
    if (GetExitCodeProcess(pi.hProcess, &ec)) outExitCode = static_cast<int>(ec);

    CloseHandle(hStdoutRd);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return !canceled;
}

} // namespace tvs
#endif // _WIN32
