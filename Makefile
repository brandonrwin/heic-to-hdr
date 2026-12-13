PREFIX ?= /usr/local
CFLAGS ?= -O2 -Wall -Wextra
PKGS = libheif libavif

heic-to-hdr: heic-to-hdr.c
	@pkg-config --print-errors --exists $(PKGS)
	@pkg-config --atleast-version=1.2.0 libavif || { echo "libavif >= 1.2.0 needed (gain map API); found $$(pkg-config --modversion libavif 2>/dev/null || echo none)"; exit 1; }
	$(CC) $(CFLAGS) -o $@ $< $$(pkg-config --cflags --libs $(PKGS)) -lm

install: heic-to-hdr
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 heic-to-hdr $(DESTDIR)$(PREFIX)/bin/

clean:
	rm -f heic-to-hdr

.PHONY: install clean
