#!/bin/sh
# See smoke_h700_frontend.sh. Usage: run_smoke_h700_frontend.sh [FOLDER] (default out/frontend-h700).
# Environment: PAPERPLANE_BASE (PaperPlane checkout, default ../paperplane beside this one), RES (where the
# logs go, default out/smoke-h700-frontend); GAMES_LIBS, MESA_INSTALL and GLVND_DIR, PaperPlane's games library set,
# Mesa install tree and glvnd's run-time set, with no default (README.md, "Build"). The image is the shared build
# environment (scripts/trixie_env.sh).
set -eu
cd "$(dirname "$0")/.."
[ -f "${1:-out/frontend-h700}/frontend.json" ] || { echo "FAIL not built: ${1:-out/frontend-h700}/frontend.json (PLATFORM=h700 sh scripts/frontend.sh build quick)"; exit 1; }
FOLDER=$(cd "${1:-out/frontend-h700}" && pwd)
BASE=${PAPERPLANE_BASE:-$(cd .. && pwd)/paperplane}
RES=${RES:-out/smoke-h700-frontend}
for v in GAMES_LIBS MESA_INSTALL GLVND_DIR; do
  eval "[ -n \"\${$v:-}\" ]" || { echo "set $v: PaperPlane's games library set, Mesa install tree and glvnd run-time set (README.md, \"Build\")" >&2; exit 2; }
done
. scripts/trixie_env.sh
IMG=$TRIXIE_IMG
docker image inspect "$IMG" >/dev/null 2>&1 || { echo "no $IMG: scripts/make_ra_defaults.sh makes it"; exit 1; }
ROMS=$(mktemp -d "${TMPDIR:-/tmp}/pp-h700-roms-XXXXXX")
python3 -I tests/make_test_roms.py "$ROMS"
STAGE=$(mktemp -d "${TMPDIR:-/tmp}/pp-h700-stage-XXXXXX")
python3 -I - "$FOLDER" "$STAGE" <<'PY'
import json, os, shutil, sys, zipfile
folder, stage = sys.argv[1:3]
spec = json.load(open(os.path.join(folder, "frontend.json")))
home = os.path.join(stage, spec["root_path"].lstrip("/"))
with zipfile.ZipFile(os.path.join(folder, spec["release"]["cache_path"])) as z:
    for name in spec["files"]:
        info = z.getinfo(spec["zip_prefix"] + name)
        dst = os.path.join(home, name)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "wb") as fh:
            fh.write(z.read(info))
        os.chmod(dst, (info.external_attr >> 16) & 0o777)
shutil.copytree(os.path.join(folder, spec["overlay"]), stage, dirs_exist_ok=True)
print(len(spec["files"]), "packed files staged")
PY
mkdir -p "$RES"
rc=0
docker run --rm --name "pp-menu-smoke-h700-$$" --platform linux/arm64 --pull=never --network none \
  -v "$STAGE":/stage:ro -v "$GAMES_LIBS":/ref/libs:ro -v "$MESA_INSTALL":/ref/mesa:ro \
  -v "$GLVND_DIR/root":/ref/glvnd:ro \
  -v "$ROMS":/roms:ro -v "$PWD/$RES":/res -v "$PWD/tests/smoke_h700_frontend.sh":/smoke.sh:ro \
  "$IMG" sh /smoke.sh || rc=$?
rm -rf "$ROMS" "$STAGE"
exit $rc
