#!/usr/bin/env bash
#
# Build the archives a release publishes, from a build directory that has already been
# compiled.
#
#   scripts/package-release.sh <platform-label> <build-dir> <output-dir>
#
# Produces, in the output directory:
#
#   tobii-glassesx-tools-<version>-<platform>.{tar.gz,zip}   what a user downloads
#   tobii-glassesx-tools-<version>-<platform>-relinking.tar.gz   what the LGPL requires
#   SHA256SUMS-<platform>
#
# The archives, and the folder inside each, are named after the repository, which is
# meant to hold more than one program.
#
# The relinking archive is not optional. FFmpeg is under the LGPL and is linked into the
# program, and that permits distribution only if someone can replace their copy of FFmpeg
# with their own and rebuild the program around it. Shipping the parts and the exact
# command that assembled them is what makes that possible.

set -euo pipefail

if [ $# -ne 3 ]; then
    sed -n '3,10p' "$0" >&2
    exit 2
fi

platform="$1"
build="$2"
output="$3"

# CDPATH makes cd announce where it went, which would end up in the variable.
root="$(CDPATH="" cd -- "$(dirname -- "$0")/.." && pwd)"
version="$(meson introspect "$build" --projectinfo | python3 -c 'import json,sys; print(json.load(sys.stdin)["version"])')"
name="tobii-glassesx-tools-${version}-${platform}"

mkdir -p "$output"

# Made absolute before anything changes directory. The archives are written from inside
# a staging directory, and a relative destination would land there and be swept away
# with it.
output="$(CDPATH="" cd -- "$output" && pwd)"

staging="$(mktemp -d)"
trap 'rm -rf "$staging"' EXIT

# --- what a user downloads -------------------------------------------------------------

payload="$staging/tobii-glassesx-tools"
mkdir -p "$payload"

# Every program goes into the one archive. The names the build system knows them by
# carry the suffix on Windows; the overlay's is also the one the link command is read for
# below, since it is the only program that links FFmpeg.
suffix=""
if [ -f "$build/glasses-gaze-overlay.exe" ]; then
    suffix=".exe"
fi
program="glasses-gaze-overlay$suffix"

for each in glasses-gaze-overlay glasses-data-convert; do
    if [ ! -f "$build/$each$suffix" ]; then
        echo "$build/$each$suffix was not built; a release carries every program" >&2
        exit 1
    fi
    cp "$build/$each$suffix" "$payload/"
    chmod +x "$payload/$each$suffix" 2>/dev/null || true
done
cp "$root/LICENSE" "$root/NOTICE" "$root/README.md" "$payload/"

if [ "$suffix" = ".exe" ]; then
    # zip on Windows, where tar is present but not what people expect to double-click.
    (CDPATH="" cd "$staging" && python3 -c '
import shutil, sys
shutil.make_archive(sys.argv[1], "zip", ".", "tobii-glassesx-tools")
' "$output/$name")
else
    tar -czf "$output/$name.tar.gz" -C "$staging" tobii-glassesx-tools
fi

# --- what the LGPL requires -------------------------------------------------------------

relink="$staging/relinking"
mkdir -p "$relink/objects"

# The command that produced the program, taken from the build rather than written out
# here, so it cannot describe a link that is no longer performed.
ninja -C "$build" -t commands "$program" | tail -1 > "$relink/link-command.txt"

# Everything the link consumes that is ours, which is everything but FFmpeg: its source
# is published beside this archive and is built by the script included here.
carry() {
    local piece="$1"
    [ -f "$build/$piece" ] || return 0
    local target="$relink/objects/$piece"
    mkdir -p "$(dirname "$target")"
    cp "$build/$piece" "$target"
}

# A static library here is usually a thin one: it records where its objects are rather
# than containing them, and the paths it records mean nothing once the build directory is
# gone. Each is rebuilt as an ordinary archive holding its objects, so what ships stands
# on its own. A library that is already ordinary lists bare names, none of which resolve
# to a file, and is copied as it is.
repack() {
    local piece="$1"
    local target="$relink/objects/$piece"
    local members=()
    local member base

    while read -r member; do
        for base in "$root" "$build" "$build/.."; do
            if [ -f "$base/$member" ]; then
                members+=("$base/$member")
                break
            fi
        done
    done < <(ar t "$build/$piece" 2>/dev/null || true)

    mkdir -p "$(dirname "$target")"
    if [ ${#members[@]} -gt 0 ]; then
        rm -f "$target"
        ar rcs "$target" "${members[@]}"
    else
        cp "$build/$piece" "$target"
    fi
}

while read -r piece; do
    case "$piece" in
        *ffmpeg*) continue ;;
    esac
    [ -f "$build/$piece" ] || continue

    case "$piece" in
        *.a) repack "$piece" ;;
        *)   carry "$piece" ;;
    esac
done < <(tr ' ' '\n' < "$relink/link-command.txt" | tr -d '"' | grep -E '\.(o|a|obj|lib)$' || true)
# Quotes are stripped because one linker writes its inputs quoted and the other does
# not. Matched with them attached, every library on that platform is missed and what
# ships is an archive with nothing in it to link.

# A relinking archive without the libraries is not compliance, it is decoration, and it
# fails quietly: the archive is produced, it is just useless. So it is checked.
carried=$(find "$relink/objects" -name '*.a' -o -name '*.lib' | wc -l)
if [ "$carried" -lt 2 ]; then
    echo "only $carried libraries went into the relinking archive; the link command was not read properly" >&2
    exit 1
fi

cp "$root/scripts/build-ffmpeg.sh" "$relink/"
cp "$root/LICENSE" "$root/NOTICE" "$relink/"

cat > "$relink/RELINKING.md" <<EOF
# Relinking glasses-gaze-overlay against your own FFmpeg

glasses-gaze-overlay links FFmpeg, which is under the LGPL. That license permits it only if you
can replace FFmpeg with a version of your own and rebuild the program around it. Here is
everything needed to do that.

    objects/           every compiled part of the program except FFmpeg
    link-command.txt   the exact command that produced the released executable
    build-ffmpeg.sh    builds FFmpeg the way the release did, from the pinned version

Version: ${version}
Platform: ${platform}

## Steps

1. Build your FFmpeg, however you have modified it. \`build-ffmpeg.sh\` produces the
   configuration the release used; change it or substitute your own build.
2. Edit \`link-command.txt\` so the FFmpeg library paths point at yours.
3. Run it from the \`objects\` directory.

The result is glasses-gaze-overlay, linked against your FFmpeg instead of ours. The
other programs in the release do not use FFmpeg.

The FFmpeg source the release was built from is published as a separate file beside the
release archives, at the exact revision \`build-ffmpeg.sh\` pins.
EOF

tar -czf "$output/$name-relinking.tar.gz" -C "$staging" relinking

# --- checksums ---------------------------------------------------------------------------

(
    CDPATH="" cd "$output"
    files=("$name".* "$name"-relinking.tar.gz)
    # shasum first: it writes the layout `sha256sum --check` reads on every platform,
    # where the sha256sum macOS ships is a different program that is only nearly the
    # same as the one the release checks these with.
    if command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "${files[@]}"
    else
        sha256sum "${files[@]}"
    fi
) | sort -u > "$output/SHA256SUMS-$platform"

echo "packaged $name:"
ls -1sh "$output" | sed 's/^/  /'
