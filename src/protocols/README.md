# Wayland protocol definitions

| File | Origin | Licence |
|---|---|---|
| `strata-shell-v1.xml` | STRATA's private compositor ↔ shell protocol | GPL-3.0-or-later |
| `wlr-layer-shell-unstable-v1.xml` | Unmodified copy from Debian's `wlroots_0.18.2.orig.tar.bz2` (`protocol/`), SHA-256 of the tarball `a28061f7778f28f7be377fd4d6f0ebd58cb2a63b52460e9fde28e2ab43e80cab`, checked against the signed trixie `Sources` index | MIT-style (in the file) |

All other protocols come from the `wayland-protocols` package at build time.
wlroots 0.18 does not install the layer-shell XML, but its public header
`wlr_layer_shell_v1.h` includes the generated header, so every compositor that
uses it ships the XML.
