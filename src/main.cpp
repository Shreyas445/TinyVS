// Tiny VS - Main Entry Point & Zero-Idle Event Loop
// Ultra-Lightweight Native C++ Code Editor (MIT License)

#include "platform.h"
#include "renderer.h"
#include "workbench.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

int runTinyVS(const std::vector<std::string>& args) {
    tvs::Platform platform;
    if (!platform.createWindow("Tiny VS", 1360, 820)) {
        return 1;
    }

    tvs::Renderer renderer(platform);
    tvs::Workbench workbench(platform, renderer);

    platform.setHitTestCallback([&](int x, int y) {
        return workbench.hitTestTitleBar(x, y);
    });
    platform.setLiveRepaintCallback([&](int w, int h) {
        workbench.render(w, h);
    });

    workbench.initialize(args);

    int cw = 0, ch = 0;
    platform.getClientSize(cw, ch);
    workbench.render(cw, ch);

    uint64_t lastBlinkMs = tvs::Platform::monotonicMillis();

    // Zero-Idle Event Loop:
    // - When focused: wakes at most every 530ms for cursor blink, redrawing ONLY the 96x96px cell containing the caret!
    // - When unfocused (e.g. using a browser or other app): sleeps indefinitely (-1) at 0.00% CPU & 0.00% GPU!
    while (!workbench.shouldQuit()) {
        int waitTimeout = workbench.needsCursorBlinkTimer() ? 530 : -1;
        int tooltipTimeout = workbench.tooltipWaitMs();
        if (tooltipTimeout >= 0 && (waitTimeout < 0 || tooltipTimeout < waitTimeout)) waitTimeout = tooltipTimeout;
        platform.waitEvents(waitTimeout);

        tvs::PlatformEvent ev;
        while (platform.pollEvent(ev)) {
            workbench.handleEvent(ev);
            if (workbench.shouldQuit()) break;
        }
        if (workbench.shouldQuit()) break;

        if (workbench.needsCursorBlinkTimer()) {
            uint64_t now = tvs::Platform::monotonicMillis();
            if (now - lastBlinkMs >= 500) {
                workbench.tickCursorBlink();
                lastBlinkMs = now;
            }
        }

        platform.getClientSize(cw, ch);
        workbench.render(cw, ch);
    }

    platform.destroyWindow();
    return 0;
}

} // namespace

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    // Named mutex lets the Inno Setup installer detect running Tiny VS instances
    // and perform clean in-place upgrades (CloseApplications / RestartApplications)
    // while still allowing multiple Tiny VS windows if desired.
    HANDLE hAppMutex = CreateMutexW(nullptr, FALSE, L"TinyVS_SingleInstance_Mutex_v1");

    std::vector<std::string> args;
    int argc = 0;
    LPWSTR* argvW = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argvW) {
        for (int i = 0; i < argc; ++i) {
            int len = WideCharToMultiByte(CP_UTF8, 0, argvW[i], -1, nullptr, 0, nullptr, nullptr);
            if (len > 1) {
                std::string s(static_cast<size_t>(len), '\0');
                WideCharToMultiByte(CP_UTF8, 0, argvW[i], -1, s.data(), len, nullptr, nullptr);
                s.pop_back();
                args.push_back(std::move(s));
            } else {
                args.push_back("");
            }
        }
        LocalFree(argvW);
    }
    int rc = runTinyVS(args);
    if (hAppMutex) CloseHandle(hAppMutex);
    return rc;
}
#else
int main(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) {
        args.emplace_back(argv[i] ? argv[i] : "");
    }
    return runTinyVS(args);
}
#endif
