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
# --replace       bring an existing release of this version up to these modules:
#                 new and changed ones go up, those no longer built go, the notes
#                 are renewed; the release itself stays
# --add           add the modules the existing release of this version lacks and
#                 build its installers again; a module it has stays as it is
# --overwrite     with --add: replace the modules it has as well, where they differ
#
# A replaced asset starts its download count from zero again, so a module that
# is the same as the one in the release is never uploaded again; the installer
# workflow does the same with the installers.
# --boxes=<file>  only the modules of the boxes listed there, one name per line;
#                 <box>-<kernel version> takes just that one of its modules
#
# A test version, <version>-next<n>, becomes a prerelease: the latest release
# stays what it is, and the installers are built from the branch master-next.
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
	[ -z "$boxes" ] || tr -d '\r' < "$boxes" | grep -qxF -e "${b%%-*}" -e "${b%.ko}"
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
ref=master
pre=()
case $ver in *-next*) ref=master-next; pre=(--prerelease --latest=false) ;; esac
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

# name<TAB>sha256 of the assets of the release
digests() {
	gh api "repos/$REPO/releases/tags/$tag" --jq '.assets[] | [.name, (.digest // "" | ltrimstr("sha256:"))] | @tsv'
}
# drop the modules that are in the release as they are; with $1 = keep, those
# it has under the same name with other content stay
same() {
	local have=$1 keep=${2:-} k n d
	for k in "$work"/*.ko; do
		[ -e "$k" ] || continue
		n=$(basename "$k")
		d=$(awk -F'\t' -v n="$n" '$1 == n { print $2 }' <<< "$have")
		[ -n "$d" ] || continue
		if [ "$d" = "$(sha256sum < "$k" | cut -d' ' -f1)" ]; then
			echo "unchanged: $n"
			rm -f "$k"
		elif [ "$keep" = keep ]; then
			echo "in the release already: $n"
			rm -f "$k"
		else
			echo "replacing: $n"
		fi
	done
}

# a release may be filled up later - a new box, a new kernel. What it has stays
# as it is unless --overwrite: a box that installed the package of this version
# does not get a module replaced under the same name
if [ $add = 1 ]; then
	if [ $overwrite = 1 ]; then
		same "$(digests)"
	else
		same "$(digests)" keep
	fi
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
	gh workflow run package.yml -R "$REPO" --ref "$ref" -f tag="$tag"
	echo "added; the installers are being built again: gh run list -R $REPO -w package.yml"
	exit 0
fi

if gh release view "$tag" -R "$REPO" >/dev/null 2>&1; then
	[ $replace = 1 ] || { echo "release $tag exists in $REPO; pass --replace to replace it" >&2; exit 1; }
	# the release stays, so its unchanged assets keep their download counts
	have=$(digests)
	built=$(ls "$work")
	same "$have"
	cd "$work"
	set -- $(ls *.ko 2>/dev/null)
	if [ $# -gt 0 ]; then
		echo "uploading $# modules"
		gh release upload "$tag" -R "$REPO" --clobber "$@"
	fi
	{ cut -f1 <<< "$have" | grep -E '^dmxcsa-.*\.ko$' || true; } | while read -r n; do
		grep -qxF "$n" <<< "$built" && continue
		echo "gone: $n"
		gh release delete-asset "$tag" "$n" -R "$REPO" --yes
	done
	# the badge line the workflow puts on top stays
	badge=$(gh release view "$tag" -R "$REPO" --json body -q .body | grep -m1 '^!\[Downloads\]' || true)
	gh release edit "$tag" -R "$REPO" --title "$tag" --notes "${badge:+$badge$'\n\n'}$notes"
	[ $publish = 0 ] || gh release edit "$tag" -R "$REPO" --draft=false
	# a release that is not published anew does not start the installers
	gh workflow run package.yml -R "$REPO" --ref "$ref" -f tag="$tag"
	echo "replaced; the installers are being built again: gh run list -R $REPO -w package.yml"
	exit 0
fi
flags=(--title "$tag" --notes "$notes" ${pre[@]+"${pre[@]}"})
[ $publish = 1 ] || flags+=(--draft)
cd "$work"
# the tag sits on the "src: <version>" commit and has to be pushed first;
# without it gh would tag the head of master instead
gh release create "$tag" -R "$REPO" --verify-tag "${flags[@]}" *.ko
[ $publish = 1 ] || echo "draft created; publish it with: gh release edit $tag -R $REPO --draft=false"
