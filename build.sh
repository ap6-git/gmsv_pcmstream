#!/bin/sh
# Requires: pip install ziglang, and the Opus source (git clone -b v1.5.2 https://github.com/xiph/opus)
set -e
cd "$(dirname "$0")"
opus=$(cd "${OPUS_DIR:-opus}" && pwd)
root=$PWD
mkdir -p bin

list() {
    sed -e :a -e '/\\$/N; s/\\\n//; ta' "$opus/$1" | grep -E "^($2) *=" | sed 's/^[^=]*=//'
}

sources="$(list opus_sources.mk 'OPUS_SOURCES|OPUS_SOURCES_FLOAT') $(list celt_sources.mk CELT_SOURCES) $(list silk_sources.mk 'SILK_SOURCES|SILK_SOURCES_FLOAT')"
flags="-O2 -fPIC -fvisibility=hidden"
includes="-I$opus/include -I$opus/celt -I$opus/silk -I$opus/silk/float -I$opus"

build() {
    target=$1
    output=$2
    shift 2
    work=$(mktemp -d)

    for source in $sources; do
        python3 -m ziglang cc -target "$target" $flags $includes -DOPUS_BUILD -DVAR_ARRAYS -DHAVE_LRINTF -DHAVE_LRINT \
            -c "$opus/$source" -o "$work/$(echo "$source" | tr / _).o"
    done

    python3 -m ziglang c++ -target "$target" -std=c++17 $flags -shared -s -I"$opus/include" \
        "$root/src/pcmstream.cpp" "$work"/*.o -o "$root/bin/$output" "$@"
    rm -rf "$work"
    echo "built $output"
}

build x86-windows-gnu gmsv_pcmstream_win32.dll
build x86_64-windows-gnu gmsv_pcmstream_win64.dll
build x86-linux-gnu.2.17 gmsv_pcmstream_linux.dll -ldl -Wl,--version-script="$root/src/exports.map"
build x86_64-linux-gnu.2.17 gmsv_pcmstream_linux64.dll -ldl -Wl,--version-script="$root/src/exports.map"
rm -f bin/*.pdb bin/*.lib
