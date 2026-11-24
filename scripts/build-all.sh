#!/bin/bash
# Build dmxcsa-ko for every box of a build environment, one after the other.
# Runs on the build host. The modules stay in each build dir's deploy folder;
# results.tsv lists per box whether the build worked and what the module carries.
# Starting it again resumes: boxes already OK in results.tsv are skipped.
#
#   BUILDENV=/path/to/buildenv [OUT=~/dmxcsa-ko-all] scripts/build-all.sh
#
# Meant to run detached, it takes hours:
#   setsid nohup scripts/build-all.sh > build-all.out 2>&1 < /dev/null &
: "${BUILDENV:?set BUILDENV to the build environment}"
O=${OUT:-$HOME/dmxcsa-ko-all}
MIN_FREE_GB=${MIN_FREE_GB:-150}
here=$(cd "$(dirname "$0")" && pwd)

mkdir -p "$O/log"
cd "$BUILDENV"
make list 2>/dev/null | awk '$1 ~ /^[0-9]+$/ {print $2, $3, $5}' > "$O/boxes.txt"
[ -s "$O/results.tsv" ] || printf "box\tdir\tarch\tresult\tsecs\tko\tvermagic\tparams\tneon\n" > "$O/results.tsv"
while pgrep -f "bitbake .*dmxcsa-ko" >/dev/null; do sleep 5; done

# build one box
build() {
	m=$1 oem=$2 arch=$3
	label=$m
	grep -qP "^$label\t[^\t]*\t[^\t]*\tOK\t" "$O/results.tsv" && return 0
	free=$(df --output=avail -BG "$BUILDENV" | tail -1 | tr -dc 0-9)
	if [ "$free" -lt "$MIN_FREE_GB" ]; then
		echo "STOP before $label: only ${free}G free" >> "$O/progress.log"
		return 1
	fi
	echo "$pos $label ($oem) start $(date +%H:%M:%S) free=${free}G" >> "$O/progress.log"
	t0=$(date +%s)
	cd "$BUILDENV"
	MACHINE=$m DISTRO=openatv DISTRO_TYPE=release make init > "$O/log/$label.init.log" 2>&1 < /dev/null
	dir=$BUILDENV/builds/openatv/release/$oem
	if ! grep -qE "MACHINEBUILD=\"?$m\"?[[:space:]]*$" "$dir/env.source" 2>/dev/null; then
		printf "%s\t%s\t%s\tINIT-FAIL\t0\t\t\t\t\n" "$label" "$oem" "$arch" >> "$O/results.tsv"
		return 0
	fi
	( cd "$dir" && source ./env.source >/dev/null 2>&1 &&
	  bitbake dmxcsa-ko > "$O/log/$label.log" 2>&1 < /dev/null )
	rc=$?
	secs=$(( $(date +%s) - t0 ))
	# the module just deployed
	k=$(ls -t "$dir"/tmp/deploy/images/*/dmxcsa-"$m"-*.ko 2>/dev/null | head -1)
	if [ $rc -eq 0 ] && [ -n "$k" ]; then
		vm=$(strings "$k" | grep -m1 -E '^vermagic=' | cut -d= -f2-)
		pa=$(python3 "$here/kparam.py" "$k" rebind relink 2>/dev/null)
		ne=$(readelf -sW "$k" | grep -c 'kernel_neon_begin')
		printf "%s\t%s\t%s\tOK\t%s\t%s\t%s\t%s\t%s\n" "$label" "$oem" "$arch" "$secs" "$k" "$vm" "$pa" "$ne" >> "$O/results.tsv"
	else
		err=$(grep -m1 -E '^ERROR' "$O/log/$label.log" | cut -c1-200 | tr '\t' ' ')
		printf "%s\t%s\t%s\tFAIL(%s)\t%s\t\t\t%s\t\n" "$label" "$oem" "$arch" "$rc" "$secs" "$err" >> "$O/results.tsv"
	fi
	return 0
}

n=0
total=$(wc -l < "$O/boxes.txt")
while read -r m oem arch; do
	n=$((n+1))
	pos="[$n/$total]"
	build "$m" "$oem" "$arch" < /dev/null || break
done < "$O/boxes.txt"

echo "DONE $(date +%H:%M:%S)" >> "$O/progress.log"
touch "$O/DONE"
