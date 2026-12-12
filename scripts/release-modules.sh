#!/bin/bash
# Collect every dmxcsa-*.ko from the deploy folders of a build environment and
# publish them as a release in the modules repo. Publishing the release starts
# the installer packaging there. NEUTRINO_OUT names the folders build-neutrino.sh
# filled on the same host, their modules come along.
#
#   BUILD_SSH='ssh user@buildhost' BUILDENV=/path/to/buildenv \
#       [NEUTRINO_OUT='/path/to/out-ni /path/to/out-ddt'] \
#       scripts/release-modules.sh [--dry-run] [--publish] [--replace] [--add [--overwrite]] [--boxes=<file>]
#
# --dry-run       only lists the modules found, nothing is fetched or uploaded
# --publish       publish right away instead of creating a draft
# --replace       replace an existing release of this version
# --add           add the modules the existing release of this version lacks and
#                 build its installers again; a module it has stays as it is
# --overwrite     with --add: replace the modules it has as well
# --boxes=<file>  only the modules of the boxes listed there, one name per line
set -euo pipefail

REPO=${MODULES_REPO:-oe-alliance-kernels/dmxcsa-modules}
: "${BUILD_SSH:?set BUILD_SSH, e.g. 'ssh user@buildhost'}"
: "${BUILDENV:?set BUILDENV to the build environment on the build host}"
glob='builds/*/*/*/tmp/deploy/images/*/dmxcsa-*.ko'
# the Neutrino modules: dmxcsa-ni_<box>-… and dmxcsa-ddt_<box>-…
nglob=
for d in ${NEUTRINO_OUT:-}; do
	nglob="$nglob $d/dmxcsa-*.ko"
done

dry=0
publish=0
replace=0
add=0
overwrite=0
boxes=
for a in "$@"; do
	case $a in
	--dry-run) dry=1 ;;
	--publish) publish=1 ;;
	--replace) replace=1 ;;
	--add) add=1 ;;
	--overwrite) overwrite=1 ;;
	--boxes=*) boxes=${a#--boxes=}; [ -r "$boxes" ] || { echo "cannot read $boxes" >&2; exit 2; } ;;
	*) echo "unknown option: $a" >&2; exit 2 ;;
	esac
done
[ $add = 0 ] || [ $replace = 0 ] || { echo "--add and --replace exclude each other" >&2; exit 2; }
[ $overwrite = 0 ] || [ $add = 1 ] || { echo "--overwrite goes with --add" >&2; exit 2; }

# the box of a module: dmxcsa-<box>-<kernel version>[-<variant>].ko
listed() {
	local b=${1#dmxcsa-}
	[ -z "$boxes" ] || tr -d '\r' < "$boxes" | grep -qx "${b%%-*}"
}

if [ $dry = 1 ]; then
	$BUILD_SSH "cd '$BUILDENV' && ls $glob $nglob" | sed 's|.*/||' | sort |
		while read -r k; do listed "$k" && echo "$k"; done |
		tee /dev/stderr | wc -l | sed 's/^/modules: /'
	exit 0
fi

top=$(cd "$(dirname "$0")/.." && pwd)
ver=$(sed -n 's/.*DMXCSA_VERSION[^"]*"\([^"]*\)".*/\1/p' "$top/src/dmxcsa.h" | head -1)
tag="$ver"
if [ $add = 1 ]; then
	gh release view "$tag" -R "$REPO" >/dev/null 2>&1 || { echo "no release $tag in $REPO to add to" >&2; exit 1; }
else
	notes=$(awk -v h="## $ver" 'index($0,h)==1{f=1;next} /^## /{f=0} f' "$top/CHANGELOG.md")
	[ -n "$notes" ] || { echo "no CHANGELOG section '## $ver'" >&2; exit 1; }
fi

# gh uploads from here, so the modules pass through a folder that is removed again
work=$(mktemp -d)
trap 'cd /; rm -rf "$work"' EXIT
$BUILD_SSH "cd '$BUILDENV' && tar -cP --transform='s|.*/||' $glob $nglob" | tar -x -C "$work"
for k in "$work"/*.ko; do
	listed "$(basename "$k")" || { rm -f "$k"; continue; }
	grep -a -q "version=$ver" "$k" || { echo "$(basename "$k") is not version '$ver'" >&2; exit 1; }
done

# a release may be filled up later - a new box, a new kernel. What it has stays
# as it is unless --overwrite: a box that installed the package of this version
# does not get a module replaced under the same name
if [ $add = 1 ]; then
	have=$(gh release view "$tag" -R "$REPO" --json assets -q '.assets[].name')
	for k in "$work"/*.ko; do
		[ -e "$k" ] || continue
		if echo "$have" | grep -qxF "$(basename "$k")"; then
			if [ $overwrite = 1 ]; then
				echo "replacing: $(basename "$k")"
			else
				echo "in the release already: $(basename "$k")"
				rm -f "$k"
			fi
		fi
	done
	# bare names from inside the folder: 400 full paths go beyond what a
	# Windows command line takes
	cd "$work"
	set -- *.ko
	[ -e "$1" ] || { echo "nothing to add"; exit 0; }
	echo "uploading $# modules:"; ls "$work" | sed 's/^/  /'
	if [ $overwrite = 1 ]; then
		gh release upload "$tag" -R "$REPO" --clobber "$@"
	else
		gh release upload "$tag" -R "$REPO" "$@"
	fi
	# the installers carry all modules of a box, so they are built again
	gh workflow run package.yml -R "$REPO" -f tag="$tag"
	echo "added; the installers are being built again: gh run list -R $REPO -w package.yml"
	exit 0
fi

if gh release view "$tag" -R "$REPO" >/dev/null 2>&1; then
	[ $replace = 1 ] || { echo "release $tag exists in $REPO; pass --replace to replace it" >&2; exit 1; }
	gh release delete "$tag" -R "$REPO" --yes
fi
flags=(--title "$tag" --notes "$notes")
[ $publish = 1 ] || flags+=(--draft)
cd "$work"
# the tag sits on the "src: <version>" commit and has to be pushed first;
# without it gh would tag the head of master instead
gh release create "$tag" -R "$REPO" --verify-tag "${flags[@]}" *.ko
[ $publish = 1 ] || echo "draft created; publish it with: gh release edit $tag -R $REPO --draft=false"
