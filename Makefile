#
# NsCDE Wayland - independent build
#
# Generates the configuration files from the .in templates and installs
# the session, configs, icons, palettes and helper scripts.
#

PREFIX ?= /usr/local
DATADIR = $(PREFIX)/share/nscde-wayland
BINDIR = $(PREFIX)/bin
THEMEDIR = $(PREFIX)/share/themes/NsCDE
SESSIONDIR ?= /usr/share/wayland-sessions
DESTDIR ?=
VERSION ?= 0.1.0

SED_SUBST = sed \
	-e 's|@PREFIX@|$(PREFIX)|g' \
	-e 's|@DATADIR@|$(DATADIR)|g' \
	-e 's|@BINDIR@|$(BINDIR)|g' \
	-e 's|@VERSION@|$(VERSION)|g'

BIN_PLAIN = nscde-app-menu nscde-exit nscde-colorpicker
BIN_TEMPLATE = nscde-wayland nscde-verify

# Compatibility layer binaries (built by `make compat`).
COMPAT_BINARIES = \
	compat/build/compatd/compatd \
	compat/build/libfvwmscript/fvwmscript-wl \
	compat/build/panel/nscde-paneld \
	compat/build/tools/nscde-wallpaper

.PHONY: all build install uninstall clean compat test-compat

all: build

build:
	rm -rf build
	mkdir -p build/bin build/labwc build/theme build/session
	$(SED_SUBST) wayland/bin/nscde-wayland.in > build/bin/nscde-wayland
	$(SED_SUBST) wayland/bin/nscde-verify > build/bin/nscde-verify
	@for f in $(BIN_PLAIN); do \
		cp wayland/bin/$$f build/bin/$$f; \
	done
	chmod 755 build/bin/*
	cp wayland/labwc/rc.xml.in build/labwc/rc.xml
	cp wayland/labwc/menu.xml.in build/labwc/menu.xml
	cp wayland/labwc/environment.in build/labwc/environment
	$(SED_SUBST) wayland/labwc/autostart.in > build/labwc/autostart
	chmod 755 build/labwc/autostart
	cp wayland/theme/NsCDE/openbox-3/themerc.in build/theme/themerc
	$(SED_SUBST) wayland/xdg/wayland-sessions/nscde-wayland.desktop.in > build/session/nscde-wayland.desktop

install: build compat
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 build/bin/* $(DESTDIR)$(BINDIR)/
	@for b in $(COMPAT_BINARIES); do \
		[ -x "$$b" ] || { echo "missing $$b; run make compat"; exit 1; }; \
		install -m 755 "$$b" $(DESTDIR)$(BINDIR)/; \
	done
	install -d $(DESTDIR)$(DATADIR)/labwc
	install -m 644 build/labwc/rc.xml build/labwc/menu.xml \
		build/labwc/environment $(DESTDIR)$(DATADIR)/labwc/
	install -m 755 build/labwc/autostart $(DESTDIR)$(DATADIR)/labwc/
	install -m 644 wayland/swaylock.conf $(DESTDIR)$(DATADIR)/
	install -d $(DESTDIR)$(THEMEDIR)/openbox-3
	install -m 644 build/theme/themerc $(DESTDIR)$(THEMEDIR)/openbox-3/
	install -d $(DESTDIR)$(SESSIONDIR)
	install -m 644 build/session/nscde-wayland.desktop $(DESTDIR)$(SESSIONDIR)/
	cp -a wayland/icons $(DESTDIR)$(DATADIR)/
	cp -a wayland/backdrops $(DESTDIR)$(DATADIR)/
	cp -a vendor/nscde/data/palettes $(DESTDIR)$(DATADIR)/
	cp -a vendor/nscde/data/defaults $(DESTDIR)$(DATADIR)/
	cp -a vendor/nscde/data/icons $(DESTDIR)$(DATADIR)/icons-src
	cp -a vendor/nscde/data/backdrops $(DESTDIR)$(DATADIR)/backdrops-src
	install -d $(DESTDIR)$(DATADIR)/vendor
	cp -a vendor/nscde $(DESTDIR)$(DATADIR)/vendor/
	@echo "Installed to $(DESTDIR)$(PREFIX)"

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/nscde-wayland
	rm -f $(DESTDIR)$(BINDIR)/nscde-app-menu
	rm -f $(DESTDIR)$(BINDIR)/nscde-exit
	rm -f $(DESTDIR)$(BINDIR)/nscde-colorpicker
	rm -f $(DESTDIR)$(BINDIR)/nscde-verify
	rm -f $(DESTDIR)$(BINDIR)/compatd
	rm -f $(DESTDIR)$(BINDIR)/fvwmscript-wl
	rm -f $(DESTDIR)$(BINDIR)/nscde-paneld
	rm -f $(DESTDIR)$(BINDIR)/nscde-wallpaper
	rm -rf $(DESTDIR)$(DATADIR)
	rm -f $(DESTDIR)$(THEMEDIR)/openbox-3/themerc
	rmdir $(DESTDIR)$(THEMEDIR)/openbox-3 2>/dev/null || true
	rmdir $(DESTDIR)$(THEMEDIR) 2>/dev/null || true
	rm -f $(DESTDIR)$(SESSIONDIR)/nscde-wayland.desktop

clean:
	rm -rf build
	rm -rf compat/build

# Compatibility layer (Phase 0 PoC): compatd + fvwmscript-wl + tools.
compat:
	@command -v meson >/dev/null 2>&1 || { echo "meson is required"; exit 1; }
	@test -d compat/build || meson setup compat/build compat
	ninja -C compat/build

test-compat: compat
	compat/test/phase0.sh
	compat/test/p1-1-actionform.sh
	compat/test/p1-2-actionform-init.sh
	compat/test/p1-6-autoheight.sh
	compat/test/p1-8-icon.sh
	compat/test/p1-9-events.sh
	compat/test/p1-10-attrs.sh
	compat/test/p1-11-textfield.sh
	compat/test/p1-12-schedule.sh
	compat/test/p1-15-checkbox.sh
	compat/test/p1-16-arithmetic.sh
	compat/test/p1-17-expansion.sh
	compat/test/inputform-gate.sh
	compat/test/execdialog-gate.sh
	compat/test/p2-1-parser.sh
	compat/test/p2-2-dual-parse.sh
	compat/test/scripts-smoke.sh
	compat/test/p3-1-panel.sh
	compat/test/p3-2-applets.sh
	compat/test/p3-3-loopwhile.sh
	compat/test/p3-4-ipc.sh
	compat/test/p3-5-gettext.sh
	compat/test/p3-6-popupmenu.sh
	compat/test/p4-1-workspace.sh
	compat/test/p4-2-frontpanel.sh
	compat/test/p4-3-toplevel.sh
	compat/test/p4-4-sni.sh
	compat/test/p4-5-wallpaper.sh
	compat/test/p4-6-applet-click.sh
	compat/test/p6-1-fvwmbuttons.sh
	compat/test/p5-1-commands.sh
	compat/test/p5-2-session.sh
	compat/test/scripts-interact.sh
