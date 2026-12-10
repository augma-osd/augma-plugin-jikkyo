CC ?= cc
PKG_CONFIG ?= pkg-config
PREFIX ?= /usr
DATADIR ?= $(PREFIX)/share/augma
PKGS = gtk+-3.0 gtk-layer-shell-0 libsoup-3.0 json-c pangocairo wayland-client
CFLAGS += -D_GNU_SOURCE -std=c11 -O2 -Wall -Wextra $(shell $(PKG_CONFIG) --cflags $(PKGS)) -DJIKKO_DATADIR=\"$(DATADIR)/jikko\"
LDLIBS += $(shell $(PKG_CONFIG) --libs $(PKGS)) -lm

.PHONY: all install
all: augma-plugin-jikkyo

augma-plugin-jikkyo: main.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS) $(LDLIBS)

install: augma-plugin-jikkyo
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(DATADIR)/plugins $(DESTDIR)$(DATADIR)/jikko
	install -m 755 augma-plugin-jikkyo $(DESTDIR)$(PREFIX)/bin/augma-plugin-jikkyo
	sed 's|@PREFIX@|$(PREFIX)|g' jikko.json > $(DESTDIR)$(DATADIR)/plugins/jikko.json
	install -m 644 channels.json $(DESTDIR)$(DATADIR)/jikko/
