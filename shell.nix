{ pkgs ? import <nixpkgs> {} }:
pkgs.mkShell {
  nativeBuildInputs = with pkgs; [ pkg-config ];
  buildInputs = with pkgs; [ gtk3 gtk-layer-shell libsoup_3 json_c pango wayland ];
}
