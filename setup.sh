#!/bin/bash
# Downloads the libraries into third_party/ and applies the changes from patches/.
set -euo pipefail

IHSLIB_COMMIT=1881b9a05f2033a9e9c41252515e96b8af8185cf
TAILSCALE_COMMIT=88a992c28a7a904b100d62f54877654bf973862a
PROTOBUF_C_TAG=v1.5.2

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LIBS="$ROOT/third_party"

for tool in git patch; do
    command -v "$tool" >/dev/null || { echo "Please install $tool first." >&2; exit 1; }
done
if [ -e "$LIBS" ]; then
    echo "$LIBS already exists. Delete it to start again." >&2
    exit 1
fi

fetch() { # url, commit or tag, name
    echo "$3..."
    git init -q "$LIBS/$3"
    git -C "$LIBS/$3" fetch -q --depth 1 "$1" "$2"
    git -C "$LIBS/$3" -c advice.detachedHead=false checkout -q FETCH_HEAD
}
fetch https://github.com/mariotaku/ihslib "$IHSLIB_COMMIT" ihslib
fetch https://github.com/koalabuttz/tailscale-vita "$TAILSCALE_COMMIT" tailscale-vita
fetch https://github.com/protobuf-c/protobuf-c "refs/tags/$PROTOBUF_C_TAG" protobuf-c

patch -s -p1 -d "$LIBS/ihslib" < "$ROOT/patches/ihslib-1881b9a.patch"
patch -s -p1 -d "$LIBS/tailscale-vita" < "$ROOT/patches/tailscale-vita-88a992c.patch"
echo "Ready. Now run ./build.sh"
