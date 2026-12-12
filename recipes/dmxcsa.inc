SUMMARY = "dmxcsa - in-kernel CSA-ALT descrambler"
DESCRIPTION = "Kernel module that descrambles CSA-ALT directly in the demux path, \
the successor of the userspace descrambler."
LICENSE = "GPL-2.0-or-later"
LIC_FILES_CHKSUM = "file://../LICENSE;md5=570a9b3749dd0463a1778803b12a6dce"

inherit module gittag

SRC_URI = "gitsm://github.com/oe-alliance-kernels/dmxcsa-modules;protocol=https;branch=master"
SRCREV = "${AUTOREV}"
PV = "git"
PKGV = "${GITPKGVTAG}"

S = "${UNPACKDIR}/${BP}/src"

DEPENDS = "virtual/kernel"

MAKE_TARGETS = "modules"
MODULES_INSTALL_TARGET = "modules_install"
MODULE_NAME = "dmxcsa"

EXTRA_OEMAKE += "KERNELDIR=${STAGING_KERNEL_DIR}"
# the box name and the machine it is built for, for the per-box exceptions in
# src/Makefile
EXTRA_OEMAKE += "DMXCSA_BOX=${MACHINEBUILD} DMXCSA_MACHINE=${MACHINE}"

export KCFLAGS = "-std=gnu17"
