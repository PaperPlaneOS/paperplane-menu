# Sourced (POSIX sh) by the scripts that build in the shared build environment, from the
# repository's root: PaperPlane's glibc SDK with the set retroarch (scripts/sdk_env.sh; Debian trixie at its snapshot)
# and PaperPlane's pinned Mesa install.
# The menu's scripts that run RetroArch (make_ra_defaults.sh; CHIP=rk3326|h700, the _h700.sh script is CHIP=h700) and
# the test harnesses that run RetroArch and the cores (tests/run_*.sh). RetroArch and the cores themselves are built by
# PaperPlane's tools/pkg.py in the same SDK (its packages/retroarch, packages/libretro-*; scripts/stage_packages.py).
# Environment: PAPERPLANE_BASE (the PaperPlane checkout, default ../paperplane beside this one); MESA_TARBALL,
# GLVND_DIR and GL_BUILD_DIR, PaperPlane's Mesa install tarball and glvnd's two trees, with no default (README.md,
# "Build"): mesa_ready stops when one is unset.
. scripts/sdk_env.sh
TRIXIE_IMG="$(sdk_tag glibc retroarch)"
# One Mesa for both chips: PaperPlane's packages/mesa/pins.json, install.tarball.sha256 (Mesa 26.2.4 with
# PaperPlane's patches, built with glvnd): the Mesa on every chip's root. With glvnd, Mesa installs no
# EGL or OpenGL ES headers, no egl.pc or glesv2.pc and no libEGL or libGLESv2. The builds add glvnd's run-time
# libraries (PaperPlane's
# packages/debian-sets/games-glvnd.json: what the root ships) and glvnd's build files (headers, pkg-config files and
# link names: packages/debian-sets/gl-build-debs.json). Each tree is checked by its listing's SHA-256 (the manifest's
# tree.listing_sha256), and GLVND_MOUNTS mounts its root at /mesa/glvnd or /mesa/gl-build.
MESA_TARBALL=${MESA_TARBALL:-}
MESA_SHA256=be65df5adb1ae8dd8988f23cf608db769cf3e6344c0cc2c3bba38df8a5c0779c
GLVND_DIR=${GLVND_DIR:-}
GLVND_LISTING=cc4fddc54f627a548e7462a1d9692dd9d83bd3335eba6704e455a04bfb35408d
GL_BUILD_DIR=${GL_BUILD_DIR:-}
GL_BUILD_LISTING=43bb79df60dfef912a60532a2a7027e06fe5bf6c4a04e134932ea0092ff341e4
GLVND_MOUNTS="-v $GLVND_DIR/root:/mesa/glvnd:ro -v $GL_BUILD_DIR/root:/mesa/gl-build:ro"
CPU_RK3326=-mcpu=cortex-a35
CPU_H700=-mcpu=cortex-a53

# A tree's listing SHA-256 (its root/ and copyright/), as PaperPlane's tools/fetch_debian_set.sh writes it.
tree_listing() {
  python3 -I - "$1" <<'PY'
import hashlib, os, stat, sys
top, out = sys.argv[1], []
for base, dirs, files in os.walk(top):
    if base == top:
        dirs[:] = [d for d in dirs if d in ("root", "copyright")]
        files = []
    dirs.sort()
    for name in sorted(files + [d for d in dirs if os.path.islink(os.path.join(base, d))]):
        full = os.path.join(base, name)
        st = os.lstat(full)
        rel = os.path.relpath(full, top)
        if stat.S_ISLNK(st.st_mode):
            out.append(f"link {rel} -> {os.readlink(full)}")
        else:
            with open(full, "rb") as fh:
                digest = hashlib.sha256(fh.read()).hexdigest()
            out.append(f"file {rel} {oct(st.st_mode & 0o7777)} {st.st_size} {digest} {int(st.st_mtime)}")
print(hashlib.sha256(("\n".join(out) + "\n").encode()).hexdigest())
PY
}

# built FILE...: every file is there; else a FAIL line for each missing one, and the script stops (exit 1). The tests that
# run a built program check it before they start anything; tests/suites.json ("inputs") has the commands that build them.
built() {
  _built=0
  for _f; do
    [ -e "$_f" ] || { echo "FAIL not built: $_f (tests/suites.json \"inputs\" has the command that builds it)"; _built=1; }
  done
  [ $_built = 0 ] || exit 1
}

# The Mesa and glvnd's two trees, checked (one set for both chips).
mesa_ready() {
  [ -n "$MESA_TARBALL" ] && [ -n "$GLVND_DIR" ] && [ -n "$GL_BUILD_DIR" ] \
    || { echo "set MESA_TARBALL, GLVND_DIR and GL_BUILD_DIR: PaperPlane's Mesa install and glvnd trees (README.md, \"Build\")" >&2; exit 1; }
  [ "$(shasum -a 256 "$MESA_TARBALL" | cut -d' ' -f1)" = "$MESA_SHA256" ] \
    || { echo "$MESA_TARBALL is not the pinned Mesa install ($MESA_SHA256)" >&2; exit 1; }
  case "$GLVND_DIR$GL_BUILD_DIR" in *" "*) echo "GLVND_DIR and GL_BUILD_DIR must have no spaces" >&2; exit 1 ;; esac
  [ -d "$GLVND_DIR/root" ] && [ "$(tree_listing "$GLVND_DIR")" = "$GLVND_LISTING" ] \
    || { echo "$GLVND_DIR is not the pinned glvnd tree ($GLVND_LISTING)" >&2; exit 1; }
  [ -d "$GL_BUILD_DIR/root" ] && [ "$(tree_listing "$GL_BUILD_DIR")" = "$GL_BUILD_LISTING" ] \
    || { echo "$GL_BUILD_DIR is not the pinned glvnd build tree ($GL_BUILD_LISTING)" >&2; exit 1; }
  echo "mesa $MESA_TARBALL $MESA_SHA256"
  echo "glvnd $GLVND_DIR $GLVND_LISTING"
  echo "gl-build $GL_BUILD_DIR $GL_BUILD_LISTING"
}

# The image, made offline if it is missing (never pruned), and the Mesa (mesa_ready).
trixie_ready() {
  sdk_image glibc retroarch >/dev/null
  echo "image $TRIXIE_IMG $(docker image inspect "$TRIXIE_IMG" --format '{{.Id}}')"
  mesa_ready
}
