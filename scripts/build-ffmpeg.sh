#!/usr/bin/env bash
#
# Build the FFmpeg libraries this project links against.
#
# FFmpeg has no build definition for Meson and none is published for it, so it is built
# here by its own configure and consumed through pkg-config. It is built rather than
# taken from the machine because distributions configure theirs with GPL components
# (x264 among them), and their library versions differ from one release to the next, so
# no one binary could span them.
#
# The configuration is deliberately narrow:
#
#   * No GPL and no non-free components. Nothing GPL-licensed is linked or shipped, so
#     this project's own license stays a free choice.
#   * No codecs at all: no decoder, no encoder, no hardware acceleration. This program
#     ships no implementation of any audio or video codec. Decoding and encoding are
#     done by the platform, behind our own interfaces (pipeline/decoder.hpp and
#     pipeline/encoder.hpp), and audio is copied without being decoded. The build is
#     checked for this below and refused if anything slips in; do not add one back.
#   * Only the container code this tool uses: the MP4 demuxer and muxer, the file
#     protocol, and the image scaler. The parsers and bitstream filters left in are
#     the few the MP4 muxer selects for itself; none of them decodes anything.
#
# Usage: scripts/build-ffmpeg.sh [prefix]
#
# On macOS, set GGO_MACOS_ARCHS to build for more than one architecture, for example
#   GGO_MACOS_ARCHS="arm64 x86_64" scripts/build-ffmpeg.sh
# Each is configured and built separately -- FFmpeg's configure targets one architecture
# at a time -- and the resulting libraries are combined. A universal program needs
# universal libraries to link against, so this is what makes one possible.
#
# Writes to third_party/ffmpeg by default. Pass the resulting prefix to Meson as
# -Dffmpeg_prefix=<prefix>.

set -euo pipefail

readonly VERSION="7.1.1"
readonly SHA256="733984395e0dbbe5c046abda2dc49a5544e7e0e1e2366bba849222ae9e3a03b1"
readonly URL="https://ffmpeg.org/releases/ffmpeg-${VERSION}.tar.xz"

# CDPATH would make cd print the directory it chose, and that output would end up in the
# path. Nothing here relies on it.
unset CDPATH

readonly repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly prefix="${1:-${repo_root}/third_party/ffmpeg}"
readonly work_root="${repo_root}/third_party/build"
readonly tarball="${repo_root}/third_party/cache/ffmpeg-${VERSION}.tar.xz"

log() { printf '\n== %s\n' "$*" >&2; }

# A finished build is marked with the digest of the script that made it. A build left by
# an earlier version of this script is rebuilt rather than reused: it may carry
# components this version refuses, and its checks ran against different rules.
readonly script_digest_file="${prefix}/ggo-build-script.sha256"

# Taken now, while the script's own path still means what it did when it was started:
# building changes directory.
if command -v sha256sum >/dev/null 2>&1; then
    readonly script_digest="$(sha256sum "${BASH_SOURCE[0]}" | grep -Eo '[0-9a-f]{64}' | head -n 1)"
else
    readonly script_digest="$(shasum -a 256 "${BASH_SOURCE[0]}" | grep -Eo '[0-9a-f]{64}' | head -n 1)"
fi

if [ -f "${prefix}/lib/pkgconfig/libavcodec.pc" ] && [ -f "${script_digest_file}" ] &&
    [ "$(cat "${script_digest_file}")" = "${script_digest}" ]; then
    log "already built at ${prefix}"
    exit 0
fi

# Take away what an earlier build installed before installing again. make install only
# adds and overwrites, so libraries this version no longer builds would otherwise stay
# behind in the prefix, where packaging could pick them up. Only FFmpeg's own names are
# removed, since the prefix is whatever the caller named.
for stale in "${prefix}"/lib/libav*.a "${prefix}"/lib/libsw*.a "${prefix}"/lib/libpostproc.a \
    "${prefix}"/lib/pkgconfig/libav*.pc "${prefix}"/lib/pkgconfig/libsw*.pc \
    "${prefix}"/lib/pkgconfig/libpostproc.pc "${prefix}"/include/libav* "${prefix}"/include/libsw* \
    "${prefix}"/include/libpostproc "${prefix}"/share/ffmpeg "${script_digest_file}"; do
    if [ -e "${stale}" ]; then
        rm -rf "${stale}"
    fi
done

mkdir -p "$(dirname "${tarball}")" "${work_root}" "${prefix}"

if [ ! -f "${tarball}" ]; then
    log "downloading FFmpeg ${VERSION}"
    curl --fail --location --silent --show-error --output "${tarball}" "${URL}"
fi

log "verifying"
# The tool that computes a digest is not named the same everywhere, and its checking
# options differ too: the sha256sum macOS 15 ships takes -c but not --check. Only the
# digest itself is asked for, picked out of whatever layout the tool prints it in, and
# compared here.
if command -v sha256sum >/dev/null 2>&1; then
    digest() { sha256sum "$1"; }
elif command -v shasum >/dev/null 2>&1; then
    digest() { shasum -a 256 "$1"; }
else
    echo "no tool available to verify the download; refusing to build it unchecked" >&2
    exit 1
fi

actual="$(digest "${tarball}" | grep -Eo '[0-9a-f]{64}' | head -n 1 || true)"
if [ "${actual}" != "${SHA256}" ]; then
    echo "checksum mismatch for ${tarball} (got ${actual:-nothing}); refusing to build it" >&2
    exit 1
fi

# FFmpeg's configure drives the compiler directly, so it has to be told when that
# compiler is not a Unix one.
#
# Expanded as ${name[@]+"${name[@]}"} below, because the bash macOS ships treats an
# empty array as an unset variable and this script refuses to run with those.
toolchain=()
case "${OSTYPE:-}" in
    msys* | cygwin* | win32) toolchain=(--toolchain=msvc) ;;
esac

# Configure, build and install one architecture into its own prefix.
build_one() {
    local into="$1"
    shift
    local work="${work_root}/ffmpeg-${VERSION}-$(basename "${into}")"

    log "unpacking for $(basename "${into}")"
    rm -rf "${work}"
    mkdir -p "${work}"
    tar --extract --file "${tarball}" --directory "${work}" --strip-components=1

    log "configuring $(basename "${into}")"
    cd "${work}"
    ./configure \
        ${toolchain[@]+"${toolchain[@]}"} \
        "$@" \
        --prefix="${into}" \
        --disable-gpl \
        --disable-nonfree \
        --disable-version3 \
        --enable-static \
        --disable-shared \
        --enable-pic \
        --disable-programs \
        --disable-doc \
        --disable-network \
        --disable-autodetect \
        --disable-everything \
        --disable-avdevice \
        --disable-avfilter \
        --disable-swresample \
        --enable-avformat \
        --enable-avcodec \
        --enable-swscale \
        --enable-demuxer=mov \
        --enable-muxer=mp4 \
        --enable-protocol=file

    log "checking the result carries no GPL component"
    if grep -q '^CONFIG_GPL=yes' ffbuild/config.mak; then
        echo "configure produced a GPL build; refusing to continue" >&2
        exit 1
    fi

    log "checking the result carries no codec"
    # Every decoder, encoder and hardware accelerator configure would compile shows up
    # here as CONFIG_<NAME>_<KIND>=yes. Some are switched on by dependencies rather than
    # by name, so the configuration that came out is checked, not the options that
    # went in.
    if grep -E '^CONFIG_[A-Z0-9_]+_(DECODER|ENCODER|HWACCEL)=yes' ffbuild/config.mak; then
        echo "configure enabled the codecs listed above; this program must ship none" >&2
        exit 1
    fi
    # The list of codecs compiled into libavcodec, written by configure. It has to be
    # empty: anything named in it is linked in.
    if grep -q '&ff_' libavcodec/codec_list.c; then
        grep '&ff_' libavcodec/codec_list.c >&2
        echo "libavcodec would carry the codecs listed above; this program must ship none" >&2
        exit 1
    fi

    log "building $(basename "${into}")"
    make -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"

    log "installing to ${into}"
    make install
}

archs="${GGO_MACOS_ARCHS:-}"

if [ -z "${archs}" ] || [ "$(uname -s 2>/dev/null)" != "Darwin" ]; then
    build_one "${prefix}"
else
    # One pass per architecture, then combine. Configure targets one at a time, so a
    # universal library cannot come out of a single pass.
    read -r -a arch_list <<< "${archs}"
    for arch in "${arch_list[@]}"; do
        build_one "${prefix}-${arch}" \
            --arch="${arch}" \
            --enable-cross-compile \
            --cc="clang -arch ${arch}" \
            --cxx="clang++ -arch ${arch}" \
            --extra-ldflags="-arch ${arch}"
    done

    log "combining ${archs} into ${prefix}"
    first="${prefix}-${arch_list[0]}"
    rm -rf "${prefix}"
    mkdir -p "${prefix}/lib/pkgconfig"

    # Headers and package descriptions are the same for every architecture.
    cp -R "${first}/include" "${prefix}/include"
    cp "${first}"/lib/pkgconfig/*.pc "${prefix}/lib/pkgconfig/"
    sed -i.bak "s|${first}|${prefix}|g" "${prefix}"/lib/pkgconfig/*.pc
    rm -f "${prefix}"/lib/pkgconfig/*.bak

    for library in "${first}"/lib/*.a; do
        name="$(basename "${library}")"
        inputs=()
        for arch in "${arch_list[@]}"; do
            inputs+=("${prefix}-${arch}/lib/${name}")
        done
        lipo -create "${inputs[@]}" -output "${prefix}/lib/${name}"
    done

    log "architectures in the result"
    lipo -info "${prefix}/lib/libavcodec.a" >&2
fi

printf '%s\n' "${script_digest}" > "${script_digest_file}"

log "done"
printf '\nConfigure the project with:\n  meson setup build -Dffmpeg_prefix=%s\n\n' "${prefix}" >&2
