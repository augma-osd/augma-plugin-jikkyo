CC ?= cc
PKG_CONFIG ?= pkg-config
PREFIX ?= /usr
DATADIR ?= $(PREFIX)/share/augma
LOCALEDIR ?= $(PREFIX)/share/locale
LINGUAS = ja en zh_Hans zh_Hant
CATALOGS = $(addprefix po/,$(addsuffix .mo,$(LINGUAS)))
PKGS = gtk+-3.0 gtk-layer-shell-0 libsoup-3.0 json-c pangocairo wayland-client
CFLAGS += -D_GNU_SOURCE -std=c11 -O2 -Wall -Wextra $(shell $(PKG_CONFIG) --cflags $(PKGS)) -DJIKKO_DATADIR=\"$(DATADIR)/jikko\" -DJIKKO_LOCALEDIR=\"$(LOCALEDIR)\"
LDLIBS += $(shell $(PKG_CONFIG) --libs $(PKGS)) -lm

.PHONY: all install update-pot update-po
all: augma-plugin-jikkyo $(CATALOGS)

po/%.mo: po/%.po
	msgfmt --check -o $@ $<

update-pot:
	xgettext --from-code=UTF-8 --keyword=N_ --output=po/augma-plugin-jikkyo.pot main.c

update-po: update-pot
	set -e; for lang in $(LINGUAS); do msgmerge --update po/$$lang.po po/augma-plugin-jikkyo.pot; done

augma-plugin-jikkyo: main.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS) $(LDLIBS)

install: all
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(DATADIR)/plugins $(DESTDIR)$(DATADIR)/jikko
	install -m 755 augma-plugin-jikkyo $(DESTDIR)$(PREFIX)/bin/augma-plugin-jikkyo
	sed 's|@PREFIX@|$(PREFIX)|g' jikko.json > $(DESTDIR)$(DATADIR)/plugins/jikko.json
	install -m 644 channels.json $(DESTDIR)$(DATADIR)/jikko/
	set -e; for lang in $(LINGUAS); do install -d $(DESTDIR)$(LOCALEDIR)/$$lang/LC_MESSAGES; install -m 644 po/$$lang.mo $(DESTDIR)$(LOCALEDIR)/$$lang/LC_MESSAGES/augma-plugin-jikkyo.mo; done
