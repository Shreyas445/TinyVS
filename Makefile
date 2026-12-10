# Tiny VS - Cross-Platform Makefile (Linux x86_64, Raspberry Pi ARM64/ARMhf, Windows MinGW)

CXX      ?= g++
PYTHON   ?= python3
CXXFLAGS ?= -std=c++17 -O2 -ffunction-sections -fdata-sections -Wall -Wextra -Wno-unused-parameter

ifeq ($(OS),Windows_NT)
    TARGET   := dist/tinyvs.exe
    PLATFORM := src/platform_win32.cpp
    CXXFLAGS += -DUNICODE -D_UNICODE
    LDFLAGS  := -mwindows -static-libgcc -static-libstdc++ -Wl,--gc-sections -s
    LIBS     := -lgdi32 -luser32 -lcomdlg32 -lshell32 -lole32 -luuid -ldwmapi
    WINDRES  ?= windres
    WIN_RESOURCE := build/tinyvs_res.o
else
    TARGET   := dist/tinyvs
    PLATFORM := src/platform_linux.cpp
    LDFLAGS  := -Wl,--gc-sections -s
    LIBS     := -lX11 -lpthread -ldl -lutil
endif

SRCS := src/main.cpp \
        src/icons.cpp \
        src/renderer.cpp \
        $(PLATFORM) \
        src/piecetree.cpp \
        src/syntax.cpp \
        src/workspace.cpp \
        src/terminal.cpp \
        src/agent.cpp \
        src/cli_agent.cpp \
        src/extensions.cpp \
        src/workbench.cpp

.PHONY: all clean icon deb

all: $(TARGET)

icon:
	$(PYTHON) tools/gen_icon.py

ifeq ($(OS),Windows_NT)
$(WIN_RESOURCE): resources/tinyvs.rc resources/tinyvs.ico resources/tinyvs.manifest
	@mkdir -p build
	$(WINDRES) -I resources $< -O coff -o $@
endif

$(TARGET): $(SRCS) src/tv_logo_render.h $(WIN_RESOURCE)
	@mkdir -p dist
	$(CXX) $(CXXFLAGS) $(SRCS) $(WIN_RESOURCE) -o $(TARGET) $(LDFLAGS) $(LIBS)
	@echo "[Tiny VS] Built $(TARGET)"

deb: $(TARGET)
	bash installer/build_deb.sh

clean:
	rm -rf build dist
