#!/bin/sh
# r11s: the panel is mounted upside down relative to what wlroots assumes, and
# phoc has no transform option, so force the output transform from the session.
# Verify: wlr-randr --output DSI-1 | grep Transform   -> should print "normal"
[ -n "$WAYLAND_DISPLAY" ] || exit 0
for i in 1 2 3 4 5 6; do
	wlr-randr --output DSI-1 --on --transform normal 2>/dev/null && \
		wlr-randr --output DSI-1 2>/dev/null | grep -q 'Transform: normal' && exit 0
	sleep 1
done
