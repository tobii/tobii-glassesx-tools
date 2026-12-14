#!/usr/bin/env bash
#
# Check that a built program, or a library, carries no audio or video codec.
#
# This program ships no codec implementation: decoding and encoding are the platform's,
# and audio is copied without being decoded. scripts/build-ffmpeg.sh configures FFmpeg
# that way and refuses a configuration that says otherwise. This checks the result
# instead of the configuration, so a build that picked up codecs some other way -- a
# stale FFmpeg prefix, a change to the build -- fails here before it can be shipped.
#
# Two checks, because neither works everywhere:
#
#   * Symbols. FFmpeg names each codec ff_<name>_decoder or ff_<name>_encoder, and an
#     unstripped Linux or macOS program keeps those names, readable by that platform's
#     own nm. Windows programs keep none.
#   * Text. Messages that only a decoder prints, which survive stripping on every
#     platform. They cover the codecs this program has carried before and could carry
#     again by mistake: the H.264 and AAC decoders.
#
# Usage: scripts/check-no-codecs.sh FILE...

set -euo pipefail

if [ "$#" -eq 0 ]; then
    echo "usage: $0 FILE..." >&2
    exit 2
fi

# Each of these appears in FFmpeg's sources only inside a decoder.
readonly decoder_messages=(
    "Invalid mix of IDR and non-IDR slices" # libavcodec/h264_slice.c
    "Prediction is not allowed in AAC-LC."  # libavcodec/aac/aacdec.c
)

failed=0

for file in "$@"; do
    if [ ! -f "${file}" ]; then
        echo "${file}: no such file" >&2
        failed=1
        continue
    fi

    if command -v nm >/dev/null 2>&1; then
        # A codec is a constant structure, so only data symbols count: functions such as
        # ff_find_decoder, which looks codecs up, are not codecs. Mach-O prefixes every C
        # name with an underscore; ELF does not.
        codecs="$(nm "${file}" 2>/dev/null |
            grep -E ' [BbCDdRrSsVv] _?ff_[a-z0-9_]+_(decoder|encoder)$' |
            awk '{print $NF}' | sort -u || true)"
        if [ -n "${codecs}" ]; then
            echo "${file}: carries these codecs:" >&2
            printf '  %s\n' ${codecs} >&2
            failed=1
        fi
    fi

    for message in "${decoder_messages[@]}"; do
        if LC_ALL=C grep -a -q -F "${message}" "${file}"; then
            echo "${file}: carries a decoder (it contains \"${message}\")" >&2
            failed=1
        fi
    done
done

if [ "${failed}" -ne 0 ]; then
    echo "this program must ship no codec; see scripts/build-ffmpeg.sh" >&2
    exit 1
fi

echo "no codec found in: $*"
