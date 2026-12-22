#!/bin/sh
# Builds PWMAngband's server (pwmangband) and its curses client
# (pwmangclient). Linux: run inside alpine:3.22 for fully static binaries,
# ncurses included; macOS: run on the runner, with CC_ARCH set to x86_64 or
# arm64, linking the system ncurses.
#   docker run --rm -v "$PWD":/src -w /src alpine:3.22 sh asciiverse/build.sh
# Leaves pwmangband and pwmangclient in the repository root. Curses only: no
# SDL, SDL2 or X11 frontends, no sound. The data folder is compiled in as
# /usr/share/pwmangband (system packages); both programs first look for a
# lib/ folder beside themselves, which is how av runs them. The player's
# files go to $XDG_DATA_HOME/pwmangband (PATCHES.md).
set -eu
if [ -n "${MSYSTEM:-}" ]; then
  # Windows (MSYS2): the server, the curses client in the Windows console
  # through PDCurses (asciiverse/win-pdcurses.sh) and pwmangband-play.exe
  # (asciiverse/pwmangband-play.c, what pwmangband-play does), linked
  # statically. Upstream's own Windows builds use Borland C++ Builder; this
  # compiles the Unix source lists from src/Makefile.src with upstream's
  # Windows network and scheduler files (net-win.c, sched-win.c).
  sh asciiverse/win-pdcurses.sh
  pdc=$(cygpath -m "$PWD/build/pdcurses")
  cat > build/Makefile.win <<'MK'
include Makefile.src
SRV = $(subst server/sched-unix.o,server/sched-win.o,$(subst common/net-unix.o,common/net-win.o,$(SERVER_ANGFILES) $(SERVER_ZFILES))) server/main.o
CLI = $(subst common/net-unix.o,common/net-win.o,$(CLIENT_ANGFILES) $(CLIENT_ZFILES)) client/main.o client/main-gcu.o
all: pwmangband.exe pwmangclient.exe
pwmangband.exe: $(addprefix ../build/srv/,$(SRV))
	$(CC) -static -o $@ $^ -lws2_32 -lwinmm
pwmangclient.exe: $(addprefix ../build/cli/,$(CLI))
	$(CC) -static -o $@ $^ $(PDC)/pdcurses.a -lws2_32 -lwinmm
../build/srv/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<
../build/cli/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DUSE_GCU -DPDC_WIDE -DPDC_FORCE_UTF8 -I$(PDC) -c -o $@ $<
MK
  make -C src -f ../build/Makefile.win -j"$(nproc)" all CC="${CC:-cc}" PDC="$pdc" \
    CFLAGS="-O2 -std=gnu11 -fsigned-char -I. -Icommon -Iserver -Iclient -DWINDOWS -DWIN32_CONSOLE_MODE -D_WIN32_WINNT=0x0600" >/dev/null
  mv src/pwmangband.exe src/pwmangclient.exe .
  "${CC:-cc}" -O2 -static -o pwmangband-play.exe asciiverse/pwmangband-play.c
  strip pwmangband.exe pwmangclient.exe pwmangband-play.exe
  exit 0
fi
if [ -f /etc/alpine-release ]; then
  apk add --no-cache build-base autoconf automake git ncurses-dev ncurses-static >/dev/null
  ldflags="-static"
  # the build stamps git describe into the version string
  git config --global --add safe.directory "$PWD"
else
  # macOS has the wide-character ncurses under the plain name; configure
  # looks for -lncursesw, so point that name at the system library
  mkdir -p out/maclib
  ln -sf "$(xcrun --show-sdk-path)/usr/lib/libncurses.tbd" out/maclib/libncursesw.tbd
  ldflags="-L$PWD/out/maclib"
fi
cc="cc${CC_ARCH:+ -arch $CC_ARCH}"
# Both Mac architectures build on the Intel runner: the other one is a
# cross build to configure
host=""
if [ "$(uname -s)" = Darwin ] && [ -n "${CC_ARCH:-}" ] && [ "$CC_ARCH" != "$(uname -m)" ]; then
  case $CC_ARCH in arm64) host=--host=aarch64-apple-darwin ;; *) host=--host=$CC_ARCH-apple-darwin ;; esac
fi
./autogen.sh >/dev/null
# Upstream adds -fsigned-char only on 32-bit ARM; the code expects a signed
# char everywhere, and aarch64 Linux makes char unsigned.
./configure $host --prefix=/usr --bindir=/usr/bin --sysconfdir=/usr/share \
  --with-private-dirs --enable-curses --disable-x11 --disable-sdl \
  --disable-sdl2 --disable-sdl-mixer --disable-sdl2-mixer \
  CC="$cc" CFLAGS="-fsigned-char" LDFLAGS="$ldflags" >/dev/null
# (the top-level clean would delete the Windows DLLs in the repository)
make -C src clean >/dev/null 2>&1 || true
make -C src -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)" pwmangband pwmangclient >/dev/null
mv src/pwmangband src/pwmangclient .
strip pwmangband pwmangclient
# autogen.sh rewrites a tracked file; keep the tree clean
git checkout -q -- src/autoconf.h.in 2>/dev/null || true
