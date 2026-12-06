#!/bin/sh
# Run from an empty build directory with an unpacked FFmpeg 7.1.3 source tree.
set -eu
case "$1" in
    x86) triplet=i686-w64-mingw32; architecture=x86; cpu=i686 ;;
    x64) triplet=x86_64-w64-mingw32; architecture=x86_64; cpu=x86-64 ;;
    *) echo "Usage: build-recorder.sh x86|x64 /path/to/ffmpeg-source"; exit 2 ;;
esac
root=$(CDPATH='' cd -- "$(dirname "$0")" && pwd)
"$triplet-windres" -I "$root" "$root/recorder.rc" -o kadr-manifest.o
"$2/configure" --target-os=mingw32 --arch="$architecture" --cpu="$cpu" --cross-prefix="$triplet-" \
    --enable-cross-compile --disable-autodetect --disable-everything --disable-network --disable-doc \
    --disable-debug --disable-ffplay --disable-ffprobe --enable-ffmpeg --enable-small \
    --enable-w32threads --enable-mediafoundation --enable-indev=gdigrab,dshow \
    --enable-encoder=mpeg4,mjpeg,h264_mf,aac,bmp,pcm_s16le --enable-decoder=rawvideo,bmp,mjpeg,mpeg4,h264,aac,pcm_s16le,pcm_s24le,pcm_s32le,pcm_f32le \
    --enable-muxer=mp4,mov,segment,image2,wav --enable-demuxer=rawvideo,mov,concat --enable-protocol=file,pipe \
    --enable-filter=scale,format,fps,aresample,aformat --enable-swscale --enable-swresample \
    --extra-ldflags="-static $PWD/kadr-manifest.o"
make -j"${JOBS:-2}" ffmpeg.exe
"$triplet-strip" ffmpeg.exe
