#include "display_check.hpp"

#include <cstdlib>
#include <cstring>
#include <iostream>

#if defined(__linux__)
#include <dlfcn.h> // dlopen/dlsym: probe libX11 without a link-time dependency
#endif

bool canOpenDisplay() {
#if defined(__linux__)
    const char* display = std::getenv("DISPLAY");
    if (!display || !*display) {
        std::cerr << "[Apocalypse] Cannot open a window: DISPLAY is not set.\n"
                     "[Apocalypse] Start the game from a graphical session.\n";
        return false;
    }

    // libX11 is loaded with dlopen so the build needs no extra link dependency;
    // if the probe cannot be established we return true and let SFML report it
    // its own way (never worse than today's abort).
    void* x11 = ::dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (!x11)
        return true; // cannot probe (no libX11) — let SFML report it its way

    using XOpenDisplayFn  = void* (*)(const char*);
    using XCloseDisplayFn = int (*)(void*);
    void* pOpen  = ::dlsym(x11, "XOpenDisplay");
    void* pClose = ::dlsym(x11, "XCloseDisplay");
    if (!pOpen || !pClose) {
        ::dlclose(x11);
        return true; // unexpected libX11 — cannot probe, do not block startup
    }
    XOpenDisplayFn  openDisplay  = nullptr;
    XCloseDisplayFn closeDisplay = nullptr;
    static_assert(sizeof(openDisplay) == sizeof(pOpen));
    std::memcpy(&openDisplay, &pOpen, sizeof(pOpen));
    std::memcpy(&closeDisplay, &pClose, sizeof(pClose));

    if (void* dpy = openDisplay(nullptr)) { // nullptr ⇒ uses $DISPLAY, as SFML does
        closeDisplay(dpy);
        ::dlclose(x11);
        return true;
    }
    ::dlclose(x11);
    std::cerr << "[Apocalypse] Cannot open X display '" << display << "'.\n"
                 "[Apocalypse] The X server / X11 socket is unreachable. If the game runs\n"
                 "[Apocalypse] inside a sandbox, make sure /tmp (which holds\n"
                 "[Apocalypse] /tmp/.X11-unix) is visible to it.\n";
    return false;
#else
    return true;
#endif
}
