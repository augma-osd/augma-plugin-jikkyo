# augma-plugin-jikkyo

Optional native live-comment overlay for Augma. The host discovers the installed
manifest, starts the process with `--network-id` and `--service-id`, and stops it
when the live service changes. NX-Jikkyo supplies its own comments and relayed
Niconico comments.

Comments use a television-sized default (56 px at 1080p), with distinct small
and large styles. Text is rendered once per comment and moved using cached
surfaces; the overlay remains idle when no comments are visible.
Run `augma-plugin-jikkyo --mock` to display a repeating sample stream for visual and
performance checks without a live comment connection.

Build with `nix-shell --run 'make'`, then install with `make install`. Debian
runtime dependencies are GTK 3, gtk-layer-shell, libsoup 3, json-c and Pango;
the Augma package supplies the Japanese font.
