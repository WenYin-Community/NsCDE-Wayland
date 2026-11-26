#
# NsCDE Wayland - independent build
#
# Generates the configuration files from the .in templates and installs
# the session, configs, icons, palettes and the Python panel.
#

PREFIX ?= /usr/local
DATADIR = $(PREFIX)/share/nscde-wayland
LIBDIR = $(PREFIX)/lib/nscde-wayland
BINDIR = $(PREFIX)/bin
THEMEDIR = $(PREFIX)/share/themes/NsCDE
SESSIONDIR ?= /usr/share/wayland-sessions
DESTDIR ?=
VERSION ?= 0.1.0

SED_SUBST = sed \
	-e 's|@PREFIX@|$(PREFIX)|g' \
	-e 's|@DATADIR@|$(DATADIR)|g' \
	-e 's|@LIBDIR@|$(LIBDIR)|g' \
	-e 's|@BINDIR@|$(BINDIR)|g' \
	-e 's|@VERSION@|$(VERSION)|g'

BIN_PLAIN = nscde-app-menu nscde-exit nscde-colorpicker
BIN_TEMPLATE = nscde-wayland nscde-theme nscde-verify

.PHONY: all build install uninstall clean

all: build

build:
	rm -rf build
	mkdir -p build/bin build/labwc build/sfwbar build/theme build/session build/py
	$(SED_SUBST) wayland/bin/nscde-wayland.in > build/bin/nscde-wayland
	$(SED_SUBST) wayland/bin/nscde-theme > build/bin/nscde-theme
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
	$(SED_SUBST) wayland/sfwbar/sfwbar.config.in > build/sfwbar/sfwbar.config
	cp wayland/sfwbar/panel.css build/sfwbar/panel.css
	cp wayland/theme/NsCDE/openbox-3/themerc.in build/theme/themerc
	$(SED_SUBST) wayland/xdg/wayland-sessions/nscde-wayland.desktop.in > build/session/nscde-wayland.desktop
	@for f in lib/nscde_wayland/*.py; do \
		$(SED_SUBST) $$f > build/py/$$(basename $$f); \
	done

install: build
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 build/bin/* $(DESTDIR)$(BINDIR)/
	install -d $(DESTDIR)$(LIBDIR)
	install -m 644 build/py/*.py $(DESTDIR)$(LIBDIR)/
	install -d $(DESTDIR)$(DATADIR)/labwc
	install -m 644 build/labwc/rc.xml build/labwc/menu.xml \
		build/labwc/environment $(DESTDIR)$(DATADIR)/labwc/
	install -m 755 build/labwc/autostart $(DESTDIR)$(DATADIR)/labwc/
	install -d $(DESTDIR)$(DATADIR)/sfwbar
	install -m 644 build/sfwbar/sfwbar.config build/sfwbar/panel.css \
		$(DESTDIR)$(DATADIR)/sfwbar/
	install -m 644 wayland/swaylock.conf $(DESTDIR)$(DATADIR)/
	install -d $(DESTDIR)$(THEMEDIR)/openbox-3
	install -m 644 build/theme/themerc $(DESTDIR)$(THEMEDIR)/openbox-3/
	install -d $(DESTDIR)$(SESSIONDIR)
	install -m 644 build/session/nscde-wayland.desktop $(DESTDIR)$(SESSIONDIR)/
	cp -a wayland/icons $(DESTDIR)$(DATADIR)/
	cp -a wayland/backdrops $(DESTDIR)$(DATADIR)/
	cp -a palettes $(DESTDIR)$(DATADIR)/
	cp -a defaults $(DESTDIR)$(DATADIR)/
	cp -a icons-src $(DESTDIR)$(DATADIR)/
	cp -a backdrops-src $(DESTDIR)$(DATADIR)/
	@echo "Installed to $(DESTDIR)$(PREFIX)"

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/nscde-wayland
	rm -f $(DESTDIR)$(BINDIR)/nscde-app-menu
	rm -f $(DESTDIR)$(BINDIR)/nscde-theme
	rm -f $(DESTDIR)$(BINDIR)/nscde-exit
	rm -f $(DESTDIR)$(BINDIR)/nscde-colorpicker
	rm -f $(DESTDIR)$(BINDIR)/nscde-verify
	rm -rf $(DESTDIR)$(LIBDIR)
	rm -rf $(DESTDIR)$(DATADIR)
	rm -f $(DESTDIR)$(THEMEDIR)/openbox-3/themerc
	rmdir $(DESTDIR)$(THEMEDIR)/openbox-3 2>/dev/null || true
	rmdir $(DESTDIR)$(THEMEDIR) 2>/dev/null || true
	rm -f $(DESTDIR)$(SESSIONDIR)/nscde-wayland.desktop

clean:
	rm -rf build
