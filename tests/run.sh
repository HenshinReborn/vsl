#!/bin/sh
# Builds the app for this PC with a pretend console around it, and runs it against a pretend computer.
# Needs libopus-dev, libmbedtls-dev and libfreetype-dev. Pass "thread" to look for data races.
# BITS=-m32 builds for 32 bits, which is what the Vita has. That needs gcc-multilib and the :i386 libraries.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
kind=${1:-address,undefined}
out=${OUT:-$(mktemp -d)}
libs=${LIBS:-$root/third_party}
ihs=$libs/ihslib
rm -rf "$out/run"
mkdir -p "$out/run/ux0:data"
cat > "$out/flags" <<END
-g -O1 ${BITS:-} -fsanitize=$kind -fno-omit-frame-pointer -pthread -D_GNU_SOURCE
'-DDATA_DIR="ux0:data/vsl"'
-I$root/tests/include -I$root/tests -I$root/src -I$ihs/include -I$ihs/src -I$ihs/protobuf -I$libs/protobuf-c -I$libs
$(pkg-config --cflags freetype2)
END
library=$(find "$ihs/src/" -name '*.c' | grep -v '/hid/sdl/\|/platforms/\|impl_openssl')
cd "$out"
build() { # flags, files
    extra=$1; shift
    for file in "$@"; do
        echo "${CC:-gcc} @flags $extra -c '$file' -o $(echo "$file" | tr '/' '_').o"
    done
}
{
    build "-w -Wno-incompatible-pointer-types" $library "$libs/protobuf-c/protobuf-c/protobuf-c.c" "$ihs/src/platforms/ihs_ip_posix.c"
    build "-w -U_FORTIFY_SOURCE -Dsendto=TestSendTo -Drecvfrom=TestRecvFrom" "$ihs/src/platforms/ihs_udp_posix.c"
    build "-Wall -Wextra -Wno-unknown-pragmas" "$root"/src/link.c "$root"/src/play.c "$root"/src/menus.c "$root"/src/ui.c "$root"/src/sound.c \
        "$root"/src/store.c "$root"/src/actions.c "$root"/src/journal.c "$root"/src/wifi.c "$root"/src/ihs/thread.c "$root"/src/ihs/pad.c \
        "$root"/tests/fake_console.c "$root"/tests/fake_host.c "$root"/tests/test_app.c
    build "-Wall -Wextra -Wno-unknown-pragmas -Dmain=AppMain" "$root/src/main.c"
} | xargs -P "$(nproc)" -d '\n' -I{} sh -c '{}'
${CC:-gcc} ${BITS:-} -fsanitize="$kind" -pthread ./*.o -o test_app -lopus -lmbedcrypto -lm $(pkg-config --libs freetype2)
${CC:-gcc} @flags -Wall -Wextra "$root/tests/test_h264.c" "$root/src/h264.c" -o test_h264
./test_h264
cd run
TSAN_OPTIONS=halt_on_error=0 ../test_app
