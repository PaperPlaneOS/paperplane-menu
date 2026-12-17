#!/bin/sh
# The media helper, pp-media, with a decode-only LGPL ffmpeg and tinyalsa linked in
# statically. Docker image: PaperPlane's musl SDK, set media (scripts/sdk_env.sh), containers pp-menu-*. Nothing is
# pruned.
# ffmpeg is built once into out/ffmpeg (about 5 minutes) and kept while its stamp (scripts/buildstamp.py) matches: a
# changed pin, SDK or scripts/build_media_inner.sh builds it again. pp-media, ffmpeg and tinyalsa each get their stamp.
# PLATFORM=h700 sh scripts/build_media.sh: the RG SP's build (Cortex-A53, the same source and sound), from the
# same pinned archives, into out/ffmpeg-a53, out/tinyalsa-a53 and out/device-h700/pp-media.
set -eu
cd "$(dirname "$0")/.."
PLATFORM=${PLATFORM:-rk3326}
. scripts/sdk_env.sh
IMG=$(sdk_image musl media)
# The version pp-media reports: the commit's hash and -dirty, never a tag name (scripts/build_menu.sh).
ver=${PP_VERSION:-$(git describe --always --dirty --exclude='*' --abbrev=12 2>/dev/null || echo unknown)}
ff=$(python3 -I -c 'import json;print(json.load(open("third_party/pins.json"))["sources"]["ffmpeg"]["archive"])')
ta=$(python3 -I -c 'import json;print(json.load(open("third_party/pins.json"))["sources"]["tinyalsa"]["archive"])')
PAPERPLANE_BASE=$BASE PP_VERSION=$ver python3 -I scripts/buildstamp.py start "media-$PLATFORM"
docker run --rm --name pp-menu-build-media-$PLATFORM --platform linux/arm64 --network none \
  -v "$PWD/out/src":/src:ro -v "$PWD":/w -w /w \
  -e FF_TARBALL="/src/$ff" -e TA_TARBALL="/src/$ta" -e PP_VERSION="$ver" -e PLATFORM="$PLATFORM" \
  "$IMG" sh scripts/build_media_inner.sh
python3 -I scripts/buildstamp.py done "media-$PLATFORM"
if [ "$PLATFORM" = h700 ]; then ls -l out/device-h700/pp-media; else ls -l out/device/pp-media; fi
