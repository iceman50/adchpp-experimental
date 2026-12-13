#!/usr/bin/env bash
# Copyright (C) 2026 iceman50
# Licensed under GPL-3.0-or-later.
# Package the x86-64 Linux build with Lua and all five bundled plugins.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
bin=${1:-"$root/build/experimental/release-default-x64/bin"}
out=${2:-"$root/build/experimental"}
name=ADCHPP-Experimental-Linux-x64
mkdir -p "$out"
stage=$(mktemp -d "$out/.adchpp-package.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
dest="$stage/$name"
mkdir -p "$dest"/{docs,examples,Scripts,socket,mime,lua/socket}

# An operator may already be running from the build directory. Only copy
# the known build products. Read scripts and templates from the source tree.
install -m 755 "$bin/adchppd" "$root/linux/setup.sh" "$dest/"
install -m 644 "$bin"/{libadchpp,libalua,Bloom,HBRI,BBS0,RTF0,Script,luadchpp,luadchppbloom,lfs}.so "$dest/"
for module in socket mime; do
    install -m 644 "$bin/$module/core.so" "$dest/$module/"
done
install -m 644 "$bin"/lua/{ltn12,mime,socket}.lua "$dest/lua/"
install -m 644 "$bin"/lua/socket/{ftp,http,smtp,tp,url}.lua "$dest/lua/socket/"
install -m 644 "$root"/plugins/Script/examples/*.lua "$dest/Scripts/"
install -m 644 "$root"/etc/{adchpp,BBS0,HBRI,RTF0,Script}.xml "$dest/examples/"
install -m 644 "$root"/{LICENSE,License.txt,ThirdPartyLicenses.txt,README.md} "$dest/"
cp -R "$root/docs/user_guide" "$dest/docs/"
"$dest/adchppd" -v > "$dest/VERSION.txt"

tar --owner=0 --group=0 -C "$stage" -czf "$stage/$name.tar.gz" "$name"
(cd "$stage" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
mv -f "$stage/$name.tar.gz" "$stage/$name.tar.gz.sha256" "$out/"
printf 'Created %s/%s.tar.gz and SHA-256 checksum\n' "$out" "$name"
