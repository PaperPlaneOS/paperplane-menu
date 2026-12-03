#!/bin/sh
# The menu's test suites by tier, through PaperPlane's runner (tools/run_suites.py there; the jobs are in
# tests/suites.json here). PAPERPLANE_BASE: the PaperPlane checkout, default ../paperplane beside this one.
#   sh tests/run_suites.sh --tier fast     every change
#   sh tests/run_suites.sh --tier full     before a commit
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
base=${PAPERPLANE_BASE:-$here/../paperplane}
case " $* " in
*" --tier full "* | *" --tier=full "*)
	for v in MESA_TARBALL GLVND_DIR GL_BUILD_DIR GAMES_LIBS MESA_INSTALL; do
		eval "[ -n \"\${$v:-}\" ]" || { echo "the full tier needs $v (README.md, \"Build\")" >&2; exit 2; }
	done ;;
esac
exec python3 -I "$base/tools/run_suites.py" --repo "$here" "$@"
