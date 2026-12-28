.PHONY: all run arenavis stringvis test release macos windows linux clean

NPROC ?= $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)

# The apps, as named by basevis_app() in CMakeLists.txt. `make run` runs
# APP: make run APP=stringvis, or the shortcuts make arenavis / stringvis.
APPS = arenavis stringvis
APP ?= arenavis

# The version a release build carries, e.g. make macos VERSION=1.2.0
# (CI passes the tag without its "v").
VERSION ?= 0.0.0
RELEASE_FLAGS = -DCMAKE_BUILD_TYPE=Release -DAPP_VERSION=$(VERSION)

all: build
	@cmake --build build --parallel $(NPROC)

build:
	@cmake -B build

run: all
	@if [ -d build/$(APP).app ]; then ./build/$(APP).app/Contents/MacOS/$(APP); else ./build/$(APP); fi

arenavis stringvis:
	@$(MAKE) --no-print-directory run APP=$@

test: all
	@ctest --test-dir build --output-on-failure

# Native release build for this machine, in build-release/
release:
	@cmake -B build-release $(RELEASE_FLAGS)
	@cmake --build build-release --parallel $(NPROC)

# macOS: a universal (Apple Silicon + Intel) release, packaged as
# build-release/<Name>-macOS.dmg. Ad-hoc signed only, not notarized.
macos:
	@cmake -B build-release $(RELEASE_FLAGS) \
		-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0
	@cmake --build build-release --parallel $(NPROC)
	@for app in $(APPS); do codesign --force --deep --sign - build-release/$$app.app; done
	@cd build-release && cpack

# Windows, cross-compiled with MinGW-w64 (brew install mingw-w64, or apt
# install gcc-mingw-w64-x86-64), packaged as build-windows/<Name>-Windows.zip.
windows:
	@cmake -B build-windows -DCMAKE_TOOLCHAIN_FILE=deps/CUI/cmake/mingw-w64.cmake $(RELEASE_FLAGS)
	@cmake --build build-windows --parallel $(NPROC)
	@cd build-windows && cpack

# Linux, packaged as build-release/<Name>-Linux.tar.gz. Needs libx11-dev.
linux: release
	@cd build-release && cpack

clean:
	@rm -rf build build-release build-windows
