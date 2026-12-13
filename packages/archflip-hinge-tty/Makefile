CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= /usr
SYSCONFDIR ?= /etc
UNITDIR ?= $(PREFIX)/lib/systemd/system

.PHONY: all check install clean
all: archflip-hinge-tty

archflip-hinge-tty: archflip-hinge-tty.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $<

check: archflip-hinge-tty
	test "$$(./archflip-hinge-tty --dry-run --simulate 0 2>&1)" = 'dry-run unfold tty1 DSI-2=off DSI-1=on hook=(none)'
	test "$$(./archflip-hinge-tty --dry-run --simulate 1 2>&1)" = 'dry-run fold tty2 DSI-1=off DSI-2=on hook=(none)'
	! ./archflip-hinge-tty --simulate 2

install: archflip-hinge-tty
	install -Dm755 $< $(DESTDIR)$(PREFIX)/bin/$<
	install -Dm644 archflip-hinge-tty.service $(DESTDIR)$(UNITDIR)/archflip-hinge-tty.service
	install -Dm644 hinge.conf $(DESTDIR)$(SYSCONFDIR)/archflip/hinge.conf

clean:
	$(RM) archflip-hinge-tty
