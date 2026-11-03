#!/bin/sh
# Reproducible native Windows backend for the playlist converter.
# Invoke using w64devkit's sh.exe from a writable directory WITHOUT spaces.
# Expected unmodified sources beside this script's working directory:
#   FFmpeg-n7.1/  from ffmpeg-n7.1.tar.gz (SHA in docs/PLAYLIST_CONVERTER.md)
#   lame-3.100/   from the upstream 3.100 release
# This is an LGPL-only FFmpeg audio build. No GPL/nonfree feature is enabled.
set -eu

toolchain=${FNX_W64DEVKIT:-C:/w64devkit/bin}
export PATH="$toolchain"
export PATH_SEPARATOR=';'
export ac_executable_extensions=.exe
export CC=gcc.exe AWK=awk.exe GREP=grep.exe
export EGREP='grep.exe -E' FGREP='grep.exe -F'
export CONFIG_SHELL="$toolchain/sh.exe"
build_root=$(pwd)
prefix="$build_root/install"

cd "$build_root/lame-3.100"
sh.exe ./configure --build=x86_64-w64-mingw32 --host=x86_64-w64-mingw32 \
    --prefix="$prefix" --disable-shared --enable-static \
    --disable-frontend --disable-decoder CFLAGS='-O2'
make -j2
make install

cd "$build_root/FFmpeg-n7.1"
sh.exe ./configure --arch=x86_64 --target-os=mingw32 --enable-cross-compile \
    --cc=gcc.exe --cxx=g++.exe --ar=ar.exe --ranlib=ranlib.exe \
    --nm=nm.exe --strip=strip.exe --pkg-config=pkg-config.exe \
    --disable-autodetect --disable-network --disable-doc --disable-debug \
    --disable-x86asm --disable-everything --disable-swscale \
    --disable-avdevice --disable-postproc --disable-ffplay \
    --enable-avcodec --enable-avformat --enable-avfilter --enable-swresample \
    --enable-ffmpeg --enable-ffprobe --enable-demuxers --enable-parsers \
    --enable-protocol=file,pipe --enable-libmp3lame \
    --enable-decoder='aac,aac_fixed,aac_latm,ac3,ac3_fixed,alac,amrnb,amrwb,ape,atrac1,atrac3,atrac3p,cook,dca,eac3,flac,g723_1,g729,mlp,mp1,mp1float,mp2,mp2float,mp3,mp3adufloat,mp3float,mp3on4,mp3on4float,opus,pcm_*,qdm2,ra_144,ra_288,ralf,shorten,speex,tak,truehd,tta,vorbis,wavpack,wmalossless,wmapro,wmav1,wmav2,wmavoice' \
    --enable-encoder=libmp3lame,pcm_s16le --enable-muxer=mp3,null \
    --enable-filter=aresample,aformat,anull \
    --extra-cflags="-I$prefix/include" --extra-ldflags="-L$prefix/lib"
make -j2 V=1
./ffmpeg.exe -version
./ffmpeg.exe -L
