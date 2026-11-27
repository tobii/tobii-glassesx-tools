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
#   * No encoders. Encoding is done by the platform, behind our own interface.
#   * Only the demuxer, muxer, decoders and parsers this tool actually uses. A smaller
#     build is faster, smaller to ship, and has less surface to account for in the
#     license notice.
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

readonly repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly prefix="${1:-${repo_root}/third_party/ffmpeg}"
readonly work_root="${repo_root}/third_party/build"
readonly tarball="${repo_root}/third_party/cache/ffmpeg-${VERSION}.tar.xz"

log() { printf '\n== %s\n' "$*" >&2; }

if [ -f "${prefix}/lib/pkgconfig/libavcodec.pc" ]; then
    log "already built at ${prefix}"
    exit 0
fi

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

    # Upstream gating bug: h2645_sei.o is compiled for H.264 and references the AOM film
    # grain helpers, but aom_film_grain.o is only compiled when the HEVC decoder is
    # enabled. An H.264-only build therefore cannot link. Correct the gating rather than
    # enabling a decoder we do not use.
    log "correcting object gating for an H.264-only build"
    cd "${work}"
    if ! grep -q 'CONFIG_H264_SEI).*aom_film_grain' libavcodec/Makefile; then
        sed -i.bak 's|^\(OBJS-$(CONFIG_H264_SEI) *+= *h264_sei.o h2645_sei.o\)$|\1 aom_film_grain.o|' \
            libavcodec/Makefile
        grep -q 'CONFIG_H264_SEI).*aom_film_grain' libavcodec/Makefile || {
            echo "failed to correct libavcodec/Makefile; the upstream text may have changed" >&2
            exit 1
        }
    fi

    log "configuring $(basename "${into}")"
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
        --enable-avformat \
        --enable-avcodec \
        --enable-swscale \
        --enable-demuxer=mov \
        --enable-muxer=mp4 \
        --enable-decoder=h264 \
        --enable-decoder=aac \
        --enable-parser=h264 \
        --enable-parser=aac \
        --enable-bsf=h264_mp4toannexb \
        --enable-bsf=extract_extradata \
        --enable-protocol=file

    log "checking the result carries no GPL component"
    if grep -q '^CONFIG_GPL=yes' ffbuild/config.mak; then
        echo "configure produced a GPL build; refusing to continue" >&2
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

log "done"
printf '\nConfigure the project with:\n  meson setup build -Dffmpeg_prefix=%s\n\n' "${prefix}" >&2
