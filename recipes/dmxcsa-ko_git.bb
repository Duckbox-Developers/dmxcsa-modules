require dmxcsa.inc

SUMMARY = "dmxcsa - stripped kernel module for the dmxcsa-modules release"
DESCRIPTION = "Builds only the stripped dmxcsa.ko against the machine kernel and deploys it \
as dmxcsa-<MACHINEBUILD>-<kernel version>.ko - no packages."

inherit deploy nopackages

do_deploy() {
	install -d ${DEPLOYDIR}
	kv=$(make -s -C ${STAGING_KERNEL_DIR} kernelversion)
	${KERNEL_STRIP} --strip-debug --strip-unneeded \
		-o ${DEPLOYDIR}/dmxcsa-${MACHINEBUILD}-${kv}.ko ${B}/dmxcsa.ko
}
addtask deploy after do_compile before do_build

# Boxes sharing a machine would otherwise remove each other's module from the
# shared deploy dir. Not the bare box name: that is a package arch, and bitbake
# could drop the module as stale sstate.
do_deploy[stamp-extra-info] = "dmxcsa-${MACHINEBUILD}"

# a module already in the deploy dir, from a build before, is replaced
SSTATE_ALLOW_OVERLAP_FILES += "${DEPLOY_DIR_IMAGE}/dmxcsa-"
