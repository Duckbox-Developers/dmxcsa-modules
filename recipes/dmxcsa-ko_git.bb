require dmxcsa.inc

SUMMARY = "dmxcsa - stripped kernel module for the dmxcsa-modules release"
DESCRIPTION = "Builds only the stripped dmxcsa.ko against the machine kernel and deploys it \
as dmxcsa-<MACHINEBUILD>-<kernel version>.ko - no packages."

inherit deploy nopackages

# kernel version for the file name where the source does not carry it;
# set by a conf passed with bitbake -R, together with the kernel to use
DMXCSA_KVER ?= ""

# Boxes whose kernel gained kernel mode NEON while older images of them run
# without it. The kernel version is the same, so a module without NEON comes
# along as dmxcsa-<box>-<kernel version>-noneon.ko.
DMXCSA_NONEON = "${@'1' if d.getVar('MACHINEBUILD') in ('dm900', 'dm920') else ''}"

do_compile:prepend() {
	rm -rf ${WORKDIR}/noneon
	[ -z "${DMXCSA_NONEON}" ] || cp -r ${S} ${WORKDIR}/noneon
}

do_compile:append() {
	if [ -n "${DMXCSA_NONEON}" ]; then
		cd ${WORKDIR}/noneon
		DMXCSA_SIMD=uint32 module_do_compile
	fi
}

# strip debug and anything the loader does not need, drop the .comment/ident
# string, then blank the local symbol names (scripts/obfsym.py): a reverser
# should not get the module's whole internal design handed over in the clear.
dmxcsa_strip() {
	${KERNEL_STRIP} --strip-debug --strip-unneeded -R .comment -R .note.GNU-stack \
		-o "$2" "$1"
	python3 ${S}/../scripts/obfsym.py "$2"
}

do_deploy() {
	install -d ${DEPLOYDIR}
	kv="${DMXCSA_KVER}"
	[ -n "$kv" ] || kv=$(make -s -C ${STAGING_KERNEL_DIR} kernelversion)
	dmxcsa_strip ${B}/dmxcsa.ko ${DEPLOYDIR}/dmxcsa-${MACHINEBUILD}-${kv}.ko
	if [ -n "${DMXCSA_NONEON}" ]; then
		dmxcsa_strip ${WORKDIR}/noneon/dmxcsa.ko \
			${DEPLOYDIR}/dmxcsa-${MACHINEBUILD}-${kv}-noneon.ko
	fi
}
addtask deploy after do_compile before do_build

# Boxes sharing a machine, and the kernels of one box, would otherwise remove
# each other's module from the shared deploy dir. Not the bare box name: that
# is a package arch, and bitbake would drop the module of one kernel as stale
# sstate when the box is built for the other.
do_deploy[stamp-extra-info] = "dmxcsa-${MACHINEBUILD}${DMXCSA_KVER}"

# a module already in the deploy dir, from a build before, is replaced
SSTATE_ALLOW_OVERLAP_FILES += "${DEPLOY_DIR_IMAGE}/dmxcsa-"
