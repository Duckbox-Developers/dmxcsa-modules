# Building and releasing the modules

The modules are built with bitbake inside the oe-alliance build environment, so
every module is compiled against the kernel and with the toolchain of its box.
A release then collects the modules from the deploy folders and publishes them
in the modules repo, where a workflow wraps them into installers.

```
build env (bitbake dmxcsa-ko)  ->  tmp/deploy/images/<machine>/dmxcsa-<box>-<kernel version>.ko
release-modules.sh             ->  release v<version> in the modules repo
package workflow there         ->  ipk per box, deb for the Dream boxes
```

## Recipes

`recipes/` holds the recipes as they are used in the build environment, under
`meta-local/recipes-local/dmxcsa/`:

| file | builds |
|---|---|
| `dmxcsa.inc` | shared part: source, version, module build |
| `dmxcsa-ko_git.bb` | only the stripped module, deployed as `dmxcsa-<box>-<kernel version>.ko`, no packages |

In the build environment the recipe has a `.bbappend` next to it that adds the
tables patch for libdvbcsa (`patchdir=${S}/libdvbcsa`). The patch is not part of
this repository.

The recipes take the current `master` (`AUTOREV`). The package version comes
from the newest git tag through the `gittag` class: tag `v2.0-preview1` gives
`2.0-preview1`, later commits `2.0-preview1-git<count>+<hash>`. The tag is
`DMXCSA_VERSION` from `src/dmxcsa.h` with a `v` in front and `-` for spaces.

Nothing box specific is passed in by the recipes. The module's Makefile reads
it from the kernel configuration:

- bitslice backend: NEON with `CONFIG_KERNEL_MODE_NEON`, the 32-bit word otherwise
- `rebind`/`relink` defaults by driver family (Amlogic, Dreambox, HiSilicon,
  other Broadcom); a single box can be set apart with `rebind-<box>` /
  `relink-<box>` in `src/Makefile` once the recipe passes `DMXCSA_BOX`

## One box

```sh
cd <buildenv>
MACHINE=<box> DISTRO=openatv DISTRO_TYPE=release make init
cd builds/openatv/release/<machine>
source ./env.source
bitbake dmxcsa-ko
```

`<box>` is the box name from `make list`, `<machine>` the build folder `make
init` reports for it. Boxes that share a machine share the folder; their
modules lie side by side in its deploy folder.

## All boxes

```sh
BUILDENV=<buildenv> setsid nohup scripts/build-all.sh > build-all.out 2>&1 < /dev/null &
```

Builds every box of `make list` in turn, which takes hours. In `~/dmxcsa-ko-all/`
(or `$OUT`):

- `progress.log` - the box being built
- `results.tsv` - per box: result, seconds, module path, vermagic, built-in
  `rebind`/`relink`, whether NEON is used
- `log/<box>.log` - the bitbake output

Starting it again continues with the boxes that are not `OK` yet. It stops when
less than `MIN_FREE_GB` (150) is free; a machine takes roughly 2 GB.

Do not push to `master` while it runs: the boxes built afterwards would take
the new commit.

`kparam.py <module> rebind relink` prints the defaults built into a module.

## Release

On a machine with `gh` logged in and ssh access to the build host:

```sh
export BUILD_SSH='ssh user@buildhost' BUILDENV=<buildenv>
scripts/release-modules.sh --dry-run    # list the modules found, nothing else
scripts/release-modules.sh              # create the release as a draft
gh release edit v<version> -R oe-alliance-kernels/dmxcsa-modules --draft=false
```

The script takes every `dmxcsa-*.ko` in the deploy folders, checks that each
carries the version of `src/dmxcsa.h` and uses that version's section of
`CHANGELOG.md` as release notes. `--publish` publishes right away, `--replace`
deletes an existing release of the version first - with all its files.
`--boxes=<file>` takes only the modules of the boxes listed in the file, one
name per line: the build environment knows more boxes than the images are
built for.

Publishing starts the package workflow in the modules repo. It works from the
module files alone: box name from the file name (box names have no `-`),
kernel path from the vermagic, a deb in addition for `dm*`, `dreamone` and
`dreamtwo`.

## When a build stops with `scripts/mod/modpost: No such file or directory`

A build of that machine was interrupted earlier. Clean the kernel scripts and
build again:

```sh
bitbake -c clean make-mod-scripts
```
