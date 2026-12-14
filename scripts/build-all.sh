#!/bin/bash
# Build dmxcsa-ko for every box of a build environment, one after the other.
# Runs on the build host. The modules stay in each build dir's deploy folder;
# results.tsv lists per box whether the build worked and what the module carries.
# Starting it again resumes: boxes already OK in results.tsv are skipped.
#
# The boxes in FIRST go first, then the list in two halves side by side, cut
# where the build dir changes so the two never share one; last the second
# kernels, and once more whatever failed.
#
#   BUILDENV=/path/to/buildenv [OUT=~/dmxcsa-ko-all] [FIRST="box ..."] scripts/build-all.sh
#
# Meant to run detached, it takes hours:
#   setsid nohup scripts/build-all.sh > build-all.out 2>&1 < /dev/null &
: "${BUILDENV:?set BUILDENV to the build environment}"
O=${OUT:-$HOME/dmxcsa-ko-all}
MIN_FREE_GB=${MIN_FREE_GB:-150}
here=$(cd "$(dirname "$0")" && pwd)

# boxes that also run a second kernel: "box machine arch kernel-version", built
# with meta-local/recipes-local/dmxcsa/kernel-<kernel-version>.conf
EXTRA_KERNELS="
dreamone dms922x aarch64 4.9.113
dreamtwo dms922x aarch64 4.9.113
pulse4k abmv200 arm 4.4.35
pulse4kmini abmv200 arm 4.4.35
zgemmah102h h10 arm 4.4.35
zgemmah102s h10 arm 4.4.35
zgemmah10combo h10 arm 4.4.35
zgemmah8se h8se arm 4.4.35
zgemmah92h h9 arm 4.4.35
zgemmah92s h9 arm 4.4.35
zgemmah9s h9 arm 4.4.35
zgemmah9splus h9 arm 4.4.35
zgemmah9t h9 arm 4.4.35
zgemmah9combo h9combo arm 4.4.35
zgemmah9twin h9combo arm 4.4.35
zgemmah9combose h9combose arm 4.4.35
zgemmah9twinse h9combose arm 4.4.35
zgemmah92hse h9se arm 4.4.35
zgemmah9sse h9se arm 4.4.35
zgemmai55plus i55plus arm 4.4.35
zgemmai55se i55se arm 4.4.35
ax60 hd60 arm 4.4.35
mutant60 hd60 arm 4.4.35
ax61 hd61 arm 4.4.35
mutant66se hd66se arm 4.4.35
anadolmulti multibox arm 4.4.35
anadolmultitwin multibox arm 4.4.35
axmulticombo multibox arm 4.4.35
axmultitwin multibox arm 4.4.35
maxytecmulti multibox arm 4.4.35
novaler4k multibox arm 4.4.35
novaler4kpro multiboxpro arm 4.4.35
anadolmultiboxse multiboxse arm 4.4.35
axmultiboxse multiboxse arm 4.4.35
maxytecmultise multiboxse arm 4.4.35
novaler4kse multiboxse arm 4.4.35
"

mkdir -p "$O/log"
cd "$BUILDENV"
make list 2>/dev/null | awk '$1 ~ /^[0-9]+$/ {print $2, $3, $5}' > "$O/boxes.txt"
[ -s "$O/results.tsv" ] || printf "box\tdir\tarch\tresult\tsecs\tko\tvermagic\tparams\tneon\n" > "$O/results.tsv"
while pgrep -f "bin/bitbake .*dmxcsa-ko" >/dev/null; do sleep 5; done

# build one box; with a kernel version as 4th argument against that kernel
build() {
	m=$1 oem=$2 arch=$3 kver=$4
	label=$m${kver:+@$kver}
	grep -qP "^$label\t[^\t]*\t[^\t]*\tOK\t" "$O/results.tsv" && return 0
	free=$(df --output=avail -BG "$BUILDENV" | tail -1 | tr -dc 0-9)
	if [ "$free" -lt "$MIN_FREE_GB" ]; then
		echo "STOP before $label: only ${free}G free" >> "$O/progress.log"
		return 1
	fi
	echo "$pos $label ($oem) start $(date +%H:%M:%S) free=${free}G" >> "$O/progress.log"
	t0=$(date +%s)
	conf=
	if [ -n "$kver" ]; then
		conf=$BUILDENV/meta-local/recipes-local/dmxcsa/kernel-$kver.conf
		if [ ! -f "$conf" ]; then
			printf "%s\t%s\t%s\tNO-CONF\t0\t\t\t%s\t\n" "$label" "$oem" "$arch" "$conf" >> "$O/results.tsv"
			return 0
		fi
	fi
	cd "$BUILDENV"
	MACHINE=$m DISTRO=openatv DISTRO_TYPE=release make init > "$O/log/$label.init.log" 2>&1 < /dev/null
	dir=$BUILDENV/builds/openatv/release/$oem
	if ! grep -qE "MACHINEBUILD=\"?$m\"?[[:space:]]*$" "$dir/env.source" 2>/dev/null; then
		printf "%s\t%s\t%s\tINIT-FAIL\t0\t\t\t\t\n" "$label" "$oem" "$arch" >> "$O/results.tsv"
		return 0
	fi
	( cd "$dir" && source ./env.source >/dev/null 2>&1 &&
	  bitbake ${conf:+-R "$conf"} dmxcsa-ko > "$O/log/$label.log" 2>&1 < /dev/null )
	rc=$?
	secs=$(( $(date +%s) - t0 ))
	# the module just deployed: by name for a given kernel, else the newest
	k=$(ls -t "$dir"/tmp/deploy/images/*/dmxcsa-"$m"-${kver:-*}.ko 2>/dev/null | head -1)
	if [ $rc -eq 0 ] && [ -n "$k" ]; then
		vm=$(strings "$k" | grep -m1 -E '^vermagic=' | cut -d= -f2-)
		pa=$(python3 "$here/kparam.py" "$k" rebind relink 2>/dev/null)
		ne=$(readelf -sW "$k" | grep -c 'kernel_neon_begin')
		readelf -sW "$k" | grep -q dmxcsa_neon_ops && ne=dual
		printf "%s\t%s\t%s\tOK\t%s\t%s\t%s\t%s\t%s\n" "$label" "$oem" "$arch" "$secs" "$k" "$vm" "$pa" "$ne" >> "$O/results.tsv"
	else
		err=$(grep -m1 -E '^ERROR' "$O/log/$label.log" | cut -c1-200 | tr '\t' ' ')
		printf "%s\t%s\t%s\tFAIL(%s)\t%s\t\t\t%s\t\n" "$label" "$oem" "$arch" "$rc" "$secs" "$err" >> "$O/results.tsv"
	fi
	return 0
}

# boxes wanted first, e.g. the ones at hand for testing; box@kernel-version for a
# second kernel: FIRST="vuuno4k dm520 dreamone@4.9.113"
for f in $FIRST; do
	m=${f%@*} kver=
	[ "$f" = "$m" ] || kver=${f#*@}
	if [ -n "$kver" ]; then
		e=$(echo "$EXTRA_KERNELS" | awk -v m="$m" -v k="$kver" '$1 == m && $4 == k')
	else
		e=$(awk -v m="$m" '$1 == m' "$O/boxes.txt")
	fi
	[ -n "$e" ] || { echo "FIRST: $f unknown" >> "$O/progress.log"; continue; }
	pos="[first]"
	build $e < /dev/null || exit 1
done

# the boxes of lines $1 to $2, tagged $3 in the progress log
run_part() {
	n=0
	sed -n "$1,$2p" "$O/boxes.txt" | while read -r m oem arch; do
		n=$((n+1))
		pos="[$3 $n/$(($2 - $1 + 1))]"
		build "$m" "$oem" "$arch" < /dev/null || break
	done
}

# the second kernels
run_extra() {
	echo "$EXTRA_KERNELS" | while read -r m oem arch kver; do
		[ -n "$m" ] || continue
		pos="[$1]"
		build "$m" "$oem" "$arch" "$kver" < /dev/null || break
	done
}

# the list cut in the middle, moved on to where the build dir changes
total=$(wc -l < "$O/boxes.txt")
cut=$(awk -v h=$(( (total + 1) / 2 )) 'NR >= h && prev != "" && $2 != prev { print NR - 1; exit } { prev = $2 }' "$O/boxes.txt")
[ -n "$cut" ] || cut=$total
run_part 1 "$cut" a &
[ "$cut" -lt "$total" ] && run_part $((cut + 1)) "$total" b &
wait

run_extra extra
# once more, for whatever failed: build() skips the boxes that are OK
pos="[retry]"
run_part 1 "$total" retry
run_extra retry

echo "DONE $(date +%H:%M:%S)" >> "$O/progress.log"
touch "$O/DONE"
