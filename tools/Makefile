CC      ?= cc
CFLAGS  ?= -O2 -Wall -Wextra
PREFIX  ?= /usr/local

all: ve_probe

ve_probe: ve_probe.c
	$(CC) $(CFLAGS) -o $@ $<

install: ve_probe
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 0755 ve_probe $(DESTDIR)$(PREFIX)/bin/ve_probe

clean:
	rm -f ve_probe

.PHONY: all install clean
