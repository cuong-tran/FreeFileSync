#Target platform for the FreeFileSync and RealTimeSync makefiles (docs/PORTING_PLAN.md, "Build system"), included by both right
#after CXX is set. The Linux build stays as upstream wrote it; this file only decides which platform block the makefiles use.
#
#   TARGET_OS  "linux" or "mac" (default: the build host's, from uname -s), or "win": Windows x64, cross-compiled on an x86_64 Linux host
#              with llvm-mingw. macOS needs Apple's SDK, so it is built on a Mac.
#   ARCH       macOS only: "arm64" or "x86_64" (default: the host's). The other one is cross-compiled with -arch on the same Mac.
#
#Windows (TARGET_OS=win) also takes:
#   FFS_LLVM_MINGW   the toolchain (default: where .github/build/fetch-llvm-mingw.sh puts it). Its compiler is used whatever CXX says
#   FFS_CXX_LAUNCHER a program that runs the compiler, e.g. ccache
#   FFS_DEPS_PREFIX  the static libraries built by .github/build/build.sh with FFS_TARGET=win-x86_64 (default: <repo>/.build/deps/win-x86_64)
#The apps are FreeFileSync/Build/Bin/FreeFileSync_x64.exe and RealTimeSync_x64.exe; .github/build/package-windows.sh makes the package
#
#macOS (TARGET_OS=mac) also takes:
#   FFS_DEPS_PREFIX  the static libraries built by .github/build/build.sh with FFS_TARGET=macos-<arch>
#                    (default: <repo>/.build/deps/macos-<arch>); wx-config and pkg-config look only there, never at Homebrew
#and needs GNU make 4 or newer (Homebrew's "gmake"): /usr/bin/make 3.81 has no .SHELLFLAGS.

platformMkDir := $(dir $(lastword $(MAKEFILE_LIST)))
hostOs := $(shell uname -s)

#"make clean" works anywhere: it needs no compiler and no libraries
platformOnlyClean := $(if $(filter-out clean,$(or $(MAKECMDGOALS),all)),,yes)

ifeq ($(hostOs),Darwin)
    TARGET_OS ?= mac
else
    TARGET_OS ?= linux
endif

ifeq ($(filter Linux Darwin,$(hostOs))$(platformOnlyClean),)
    $(error unsupported build host "$(hostOs)": the makefiles build on Linux and on macOS (Darwin); Windows builds (TARGET_OS=win) are cross-compiled on an x86_64 Linux host)
endif

ifeq ($(TARGET_OS),linux)
    ifeq ($(filter Linux,$(hostOs))$(platformOnlyClean),)
        $(error TARGET_OS=linux: building for Linux needs a Linux host (this is $(hostOs)))
    endif
else ifeq ($(TARGET_OS),mac)
    ifeq ($(filter Darwin,$(hostOs))$(platformOnlyClean),)
        $(error TARGET_OS=mac: building for macOS needs a Mac with Xcode (Apple's SDK cannot be used elsewhere); this is $(hostOs))
    endif
    ARCH ?= $(shell uname -m)
    ifeq ($(filter arm64 x86_64,$(ARCH)),)
        $(error ARCH must be "arm64" or "x86_64", not "$(ARCH)")
    endif

    #oldest macOS the apps support: one value for libraries, apps and tests
    macDeploymentTarget := $(shell sed -nE 's/^FFS_MACOS_DEPLOYMENT_TARGET=([0-9.]+).*/\1/p' $(platformMkDir)../../.github/build/common.sh)
    ifeq ($(macDeploymentTarget),)
        $(error no FFS_MACOS_DEPLOYMENT_TARGET in .github/build/common.sh)
    endif
    macTargetFlags := -arch $(ARCH) -mmacosx-version-min=$(macDeploymentTarget)
    #source paths in the apps (__FILE__ of asserts in the library headers under FFS_DEPS_PREFIX, debug info) relative to the
    #repository instead of absolute: no path of the build machine (e.g. its home folder) ends up in the shipped executables
    macPathFlags := -ffile-prefix-map=$(abspath $(platformMkDir)../..)=.

    FFS_DEPS_PREFIX ?= $(abspath $(platformMkDir)../../.build/deps/macos-$(ARCH))
    ifeq ($(wildcard $(FFS_DEPS_PREFIX)/bin/wx-config),)
        ifneq ($(platformOnlyClean),yes)
            $(error TARGET_OS=mac: no wxWidgets in $(FFS_DEPS_PREFIX); build the libraries with "FFS_TARGET=macos-$(ARCH) .github/build/build.sh" or set FFS_DEPS_PREFIX)
        endif
    endif
    macWxConfig  := $(FFS_DEPS_PREFIX)/bin/wx-config
    #$(call macWxLibs,<wx libraries>): "wx-config --libs" for the prefix's static wxWidgets. build-wxwidgets.sh configures it with
    #--host, so its libraries are installed as lib<name>-3.4-<host>.a; but wx-config adds the "-<host>" only when configure decided
    #it was cross-compiling, which it doesn't where the target's test programs run (arm64 natively, x86_64 under Rosetta 2).
    #A library file (or -l name) that doesn't exist is mapped to the one installed with the host suffix; anything else is kept.
    macWxLibFile = $(if $(wildcard $1),$1,$(or $(wildcard $(1:.a=)-*-apple-darwin*.a),$1))
    macWxLibName = $(if $(wildcard $(FFS_DEPS_PREFIX)/lib/lib$(1:-l%=%).a),$1,$(or $(wildcard $(FFS_DEPS_PREFIX)/lib/lib$(1:-l%=%)-*-apple-darwin*.a),$1))
    macWxLibs    = $(foreach f,$(shell $(macWxConfig) --libs $1 --debug=no),$(if $(filter %.a,$f),$(call macWxLibFile,$f),$(if $(filter -lwx%,$f),$(call macWxLibName,$f),$f)))
    #the prefix's .pc files only (Homebrew's describe libraries for the host architecture), plus one for the SDK's zlib, which
    #the prefix's libcurl and libssh2 require (without it, pkg-config fails for them and prints nothing on stdout)
    macPkgConfig := PKG_CONFIG_LIBDIR=$(FFS_DEPS_PREFIX)/lib/pkgconfig:$(abspath $(platformMkDir)../../.github/build/pkgconfig-macos) pkg-config
else ifeq ($(TARGET_OS),win)
    ifeq ($(filter Linux,$(hostOs))$(platformOnlyClean),)
        $(error TARGET_OS=win: Windows builds are cross-compiled on an x86_64 Linux host (this is $(hostOs)))
    endif
    ifneq ($(platformOnlyClean),yes)
        winToolchainVersion := $(shell sed -nE 's/^FFS_LLVM_MINGW_VERSION=([0-9]+).*/\1/p' $(platformMkDir)../../.github/build/common.sh)
        FFS_LLVM_MINGW ?= $(abspath $(platformMkDir)../../.build)/toolchains/llvm-mingw-$(winToolchainVersion)-ucrt-ubuntu-22.04-x86_64
        ifeq ($(wildcard $(FFS_LLVM_MINGW)/bin/x86_64-w64-mingw32-clang++),)
            $(error TARGET_OS=win: no llvm-mingw in $(FFS_LLVM_MINGW); run .github/build/fetch-llvm-mingw.sh or set FFS_LLVM_MINGW)
        endif
        override CXX := $(strip $(FFS_CXX_LAUNCHER) $(FFS_LLVM_MINGW)/bin/x86_64-w64-mingw32-clang++)
        override AR  := $(FFS_LLVM_MINGW)/bin/x86_64-w64-mingw32-ar
        winWindres   := $(FFS_LLVM_MINGW)/bin/x86_64-w64-mingw32-windres

        FFS_DEPS_PREFIX ?= $(abspath $(platformMkDir)../../.build/deps/win-x86_64)
        ifeq ($(wildcard $(FFS_DEPS_PREFIX)/bin/wx-config),)
            $(error TARGET_OS=win: no wxWidgets in $(FFS_DEPS_PREFIX); build the libraries with "FFS_TARGET=win-x86_64 .github/build/build.sh" or set FFS_DEPS_PREFIX)
        endif
    endif
    winWxConfig  := $(FFS_DEPS_PREFIX)/bin/wx-config
    winPkgConfig := PKG_CONFIG_LIBDIR=$(FFS_DEPS_PREFIX)/lib/pkgconfig pkg-config
    #as for macOS: no path of the build machine in the executables
    winPathFlags := -ffile-prefix-map=$(abspath $(platformMkDir)../..)=.
    exeSuffix := .exe

    #resources of an app (win/app.rc): $(call winResCommand,<app name>,<output>[,launcher]), with icon, manifest and version
    winAppVersion := $(shell sed -nE 's/^.*ffsVersion\[\] = "([0-9.]+)".*/\1/p' $(platformMkDir)version/version.h)
    winResDir     := $(platformMkDir)win
    winResFiles   := $(winResDir)/app.rc $(winResDir)/app.manifest $(winResDir)/FreeFileSync.ico $(winResDir)/RealTimeSync.ico $(platformMkDir)version/version.h
    winResCommand  = $(winWindres) -O coff -I $(winResDir) $(filter -I%,$(shell $(winWxConfig) --cxxflags)) \
                     -D APP_NAME=$(1) -D APP_FILE_NAME=$(1)$(if $(3),,_x64).exe $(if $(3),-D APP_IS_LAUNCHER) $(if $(filter RealTimeSync,$(1)),-D APP_IS_REALTIMESYNC) -D APP_VERSION=$(winAppVersion) \
                     -D APP_VERSION_MAJOR=$(word 1,$(subst ., ,$(winAppVersion))) -D APP_VERSION_MINOR=$(word 2,$(subst ., ,$(winAppVersion))) \
                     $(winResDir)/app.rc -o $(2)

    #the launcher in the top folder of the package: $(call winLauncherCommand,<app name>,<resources>,<output>); -s: no symbols
    winLauncherCommand = $(CXX) $(winTargetFlags) $(winPathFlags) -std=c++20 -Os -Wall -Wextra -DLAUNCHED_APP='L"$(1)_x64.exe"' $(winResDir)/launcher.cpp $(2) \
                         -static -municode -mwindows -s -o $(3)
else
    $(error TARGET_OS must be "linux", "mac" or "win", not "$(TARGET_OS)")
endif

#Windows: the macros every Windows compile needs before any system header is read: the Windows 10 API level (mingw-w64 defaults to Windows 7), the Unicode ("W") Win32 functions, no
#min/max macros from windows.h. Defined once, here: Tests/zen/run.sh and .github/build/windows-report.sh read this line.
winTargetFlags := -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DNTDDI_VERSION=0x0A000000 -DUNICODE -D_UNICODE -DNOMINMAX
