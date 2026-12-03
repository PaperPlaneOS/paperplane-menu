# Sourced (POSIX sh) by the scripts that build or test in a container, from the repository's root: PaperPlane's build
# SDKs (its sdk/ and tools/sdk.py: images made offline from its download cache, named by the hash of their inputs).
#   sdk_tag SDK [SET]      the image's name (nothing is built)
#   sdk_image SDK [SET]    the image's name, the image made first when it is missing
# The menu's: musl, set menu (pp-menu, the unit tests: gcc, musl-dev, linux-headers, make) and set media (pp-media:
# with zlib and xz); glibc, set retroarch (RetroArch, its defaults, the cores and their test harnesses).
# Environment: PAPERPLANE_BASE (the PaperPlane checkout, default ../paperplane beside this one).
BASE=${PAPERPLANE_BASE:-$(cd .. && pwd)/paperplane}
sdk_tag() { python3 -I "$BASE/tools/sdk.py" tag "$@"; }
sdk_image() { python3 -I "$BASE/tools/sdk.py" image "$@"; }
