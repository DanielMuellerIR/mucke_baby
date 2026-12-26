#!/bin/bash
# Eigenständige Windows-Werkzeuge für Exporte und Dateianalyse, ohne externe Codecs.
set -euo pipefail
cd "$(dirname "$0")/../.."
repo=$PWD
revision=aa9f7a5289e6f597d472ac07999080a699975ce7
toolchain=llvm-mingw-20261215-ucrt-macos-universal
tools="$repo/build/windows-tools"
sources="$repo/build/windows-sources/ffmpeg"
out="$repo/build/windows-audio"
mkdir -p "$tools" "$sources" "$out/bin"
fetch() {
    if [[ ! -f $1 ]]; then
        curl --fail --location --retry 3 --proto '=https' "$2" -o "$1.part"
        mv "$1.part" "$1"
    fi
    echo "$3  $1" | shasum -a 256 -c -
}
fetch "$tools/$toolchain.tar.xz" "https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/$toolchain.tar.xz" \
    b4351e7d29b9b0a706802a29e9006b0c617e06608d8d781d521d463c783bf46c
fetch "$sources/FFmpeg-$revision.tar.gz" "https://codeload.github.com/FFmpeg/FFmpeg/tar.gz/$revision" \
    1a0e8576391ed5aa46b8071355d331c86e3b1236ba4dc462d6e443612c09ce9a
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
tar -xf "$tools/$toolchain.tar.xz"
tar -xf "$sources/FFmpeg-$revision.tar.gz"
export PATH="$work/$toolchain/bin:$PATH" LC_ALL=C SOURCE_DATE_EPOCH=1798156800
cd "FFmpeg-$revision"
./configure --enable-cross-compile --target-os=mingw32 --arch=x86_64 \
    --cross-prefix=x86_64-w64-mingw32- --cc=x86_64-w64-mingw32-clang \
    --cxx=x86_64-w64-mingw32-clang++ --disable-autodetect --disable-network \
    --disable-x86asm --disable-doc --disable-debug --disable-ffplay --disable-gpl \
    --disable-nonfree --disable-vulkan --disable-cuda-llvm --extra-ldflags=-Wl,--no-insert-timestamp
make -j "${JOBS:-8}" ffmpeg.exe ffprobe.exe
cp ffmpeg.exe ffprobe.exe "$out/bin/"
cp COPYING.LGPLv2.1 "$out/LICENSE.txt"
cp "$work/$toolchain/LICENSE.TXT" "$out/LLVM-MinGW.txt"
cp "$work/$toolchain/x86_64-w64-mingw32/share/mingw32/"COPYING.*.txt "$out/"
cd "$out"
shasum -a 256 bin/*.exe *.txt
