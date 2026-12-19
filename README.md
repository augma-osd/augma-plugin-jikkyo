# augma-plugin-jikkyo

The plugin owns the `augma-plugin-jikkyo` gettext domain. Augma supplies the UI
language in `AUGMA_LOCALE`; Japanese is the source language. Extract with
`make update-pot` and merge catalogs with `make update-po`. Translation files
are installed with the plugin. Broadcast comments are never translated.

Optional native live-comment overlay for Augma. The host discovers the installed
manifest, starts the process with `--network-id` and `--service-id`, and stops it
when the live service changes. NX-Jikkyo supplies its own comments and relayed
Niconico comments.

The plugin is enabled by default and exposes its toggle in TOOLS. A saved user
choice remains in effect across restarts.
The host stops the overlay while an OSD screen or data-broadcast application is
open and resumes it on return to video, without changing the saved toggle.

Comments use a television-sized default (56 px at 1080p), with distinct small
and large styles. Text is rendered once per comment and moved using cached
surfaces; the overlay remains idle when no comments are visible.
Motion commits are paced by compositor frame callbacks and combine damage by
lane so a slow display does not accumulate unpresented animation frames.
Run `augma-plugin-jikkyo --mock` to display a repeating sample stream for visual and
performance checks without a live comment connection.

Build with `nix-shell --run 'make'`, then install with `make install`. Debian
runtime dependencies are GTK 3, gtk-layer-shell, libsoup 3, json-c and Pango;
the Augma package supplies the Japanese font.
