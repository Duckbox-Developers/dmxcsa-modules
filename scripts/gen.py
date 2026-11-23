#!/usr/bin/env python3
"""dmxcsa dynamic build-matrix generator.

Reads an oe-alliance-core checkout (6.0-next) and emits a buildable matrix:
 - one BUILD per distinct kernel (defconfig scope: MACHINE, or MACHINEBUILD
   where the recipe sets DEFCONFIG/LINUX_VERSION = ${MACHINEBUILD})
 - one PACKAGE per MACHINEBUILD (ipk/deb), wrapping its build's .ko
 - rebind/relink from a tiny driver-family rule table + overrides; everything
   else derived from the metadata; simd from CONFIG_KERNEL_MODE_NEON.

Usage: gen.py <oe-alliance-core-root> [out.json]
"""
import os, re, sys, json, glob
from collections import OrderedDict

ROOT = os.path.abspath(sys.argv[1])
MB = os.path.join(ROOT, "meta-brands")
OUT = sys.argv[2] if len(sys.argv) > 2 else None
BRANCH = "6.0-next"
RAW = f"https://raw.githubusercontent.com/oe-alliance/oe-alliance-core/{BRANCH}"

# ---- the only hand-maintained dmxcsa knowledge ------------------------------
# driver-family -> (rebind, relink); first match wins. keyed on kernel provider
# + SOC_FAMILY (the DVB-driver family, NOT the chip alone).
DRIVER_RULES = [
    (lambda p, s: p == "linux-meson64",  (0, 0),  "amlogic"),
    (lambda p, s: p == "linux-dreambox", (17, 1), "dreamos-bcm"),
    (lambda p, s: s.startswith("hisi"),  (55, 0), "hisilicon"),
    (lambda p, s: s.startswith("bcm"),   (23, 0), "bcm-openatv"),
]
# families HW-confirmed on real hardware -> tested:true (others ship as preview)
TESTED_FAMILIES = {"amlogic", "dreamos-bcm", "hisilicon", "bcm-openatv"}
# per-build overrides discovered by HW tuning: {<scope-name>: (rebind, relink)}
OVERRIDES = {}

VAR = re.compile(r'^([A-Za-z_][\w./+-]*)\s*(:=|\?\?=|\?=|=)\s*"([^"]*)"')
KORG = "https://cdn.kernel.org/pub"

ASSIGN = re.compile(r'^([A-Za-z_][\w.+\[\]:/-]*?)(:append|:prepend)?\s*(\+=|=\+|:=|\?\?=|\?=|=)\s*"(.*)"\s*$', re.S)

def logical_lines(path):
    """yield whole logical lines, joining backslash continuations."""
    buf = ""
    for raw in open(path, errors="replace"):
        line = raw.rstrip("\n")
        if buf:
            buf += " " + line.strip()
        else:
            buf = line
        if buf.rstrip().endswith("\\"):
            buf = buf.rstrip()[:-1]
            continue
        yield buf
        buf = ""
    if buf:
        yield buf

def read_vars(path, acc, seen):
    rp = os.path.realpath(path)
    if not os.path.exists(path) or rp in seen:
        return
    seen.add(rp)
    m = re.search(r"(.*/meta-[^/]+)/", path.replace("\\", "/"))
    layer = m.group(1) if m else os.path.dirname(path)
    for s in logical_lines(path):
        s = s.strip()
        inc = re.match(r"^(require|include)\s+(\S+)", s)
        if inc:
            for base in (os.path.dirname(path), layer, MB, os.path.join(layer, "conf", "machine")):
                p = os.path.normpath(os.path.join(base, inc.group(2)))
                if os.path.exists(p):
                    read_vars(p, acc, seen); break
            continue
        v = ASSIGN.match(s)
        if not v:
            continue
        name, flag, op, val = v.group(1), v.group(2), v.group(3), v.group(4)
        if flag in (":append",) or op == "+=":
            acc[name] = (acc.get(name, "") + " " + val).strip()
        elif flag in (":prepend",) or op == "=+":
            acc[name] = (val + " " + acc.get(name, "")).strip()
        elif name not in acc:                       # =, ?=, := : first wins
            acc[name] = val

def expand(val, acc, extra=None, ov=()):
    """ov = override tokens (machinebuild, machine, arch...): a ${VAR} resolves
    to VAR:<tok> for the first matching token, else VAR (OE override semantics)."""
    d = dict(acc); d.update(extra or {})
    d.setdefault("KERNELORG_MIRROR", KORG)
    def sub(m):
        name = m.group(1)
        for tok in ov:
            if tok and f"{name}:{tok}" in d:
                return d[f"{name}:{tok}"]
        return d.get(name, m.group(0))
    for _ in range(8):
        n = re.sub(r"\$\{([A-Za-z_][\w./+-]*)\}", sub, val)
        if n == val: break
        val = n
    return val

def tune_arch(t):
    if t.startswith("aarch64"): return ("aarch64", "arm64", "aarch64-linux-gnu-", "gcc-aarch64-linux-gnu")
    if t.startswith(("cortexa", "arm")): return ("arm", "arm", "arm-linux-gnueabi-", "gcc-arm-linux-gnueabi")
    if t.startswith("mips"): return ("mipsel", "mips", "mipsel-linux-gnu-", "gcc-mipsel-linux-gnu")
    return ("?", "?", "?", "?")

def find_recipe(provider, kver):
    best = None
    for bb in glob.glob(f"{MB}/*/recipes*/**/{provider}_*.bb", recursive=True):
        ver = re.search(re.escape(provider) + r"_([\d.]+)\.bb$", bb)
        if not ver: continue
        v = ver.group(1)
        if v == kver or v.startswith(kver) or kver.startswith(v):
            if best is None or len(v) > len(re.search(r"_([\d.]+)\.bb$", best).group(1)):
                best = bb
    return best

def rel(p):
    return p.replace(ROOT + os.sep, "").replace("\\", "/")

def enum_machinebuilds():
    """yield (machinebuild, machine, conf_path, brand)"""
    for conf in sorted(glob.glob(f"{MB}/*/conf/machine/*.conf")):
        machine = os.path.basename(conf)[:-5]
        brand = re.search(r"meta-([^/]+)/conf/machine", conf.replace("\\", "/")).group(1)
        mbs = []
        for l in open(conf, errors="replace"):
            if l.startswith("# MACHINEBUILDS:"):
                mbs = l.split(":", 1)[1].split(); break
        for mb in (mbs or [machine]):
            yield mb, machine, conf, brand

def driver_params(provider, soc):
    for pred, out, fam in DRIVER_RULES:
        if pred(provider, soc):
            return out[0], out[1], fam
    return None, None, "?"

TARBALL = (".tar.xz", ".tar.gz", ".tar.bz2", ".tgz", ".tbz2", ".txz")

def resolve_file_patch(recipe, kver, name):
    """map a recipe-local file://<name> to its raw URL in the oac checkout.
    searches bitbake's usual FILESPATH dirs next to the recipe (<BPN>-<PV>/,
    <BPN>/, files/, the recipe dir itself)."""
    rdir = os.path.dirname(recipe)
    base = os.path.basename(recipe)
    pn = base.split("_", 1)[0]
    pv = base.split("_", 1)[1].rsplit(".bb", 1)[0] if "_" in base else kver
    name = name.lstrip("/")
    for d in (f"{pn}-{pv}", pn, "files", ""):
        cand = os.path.join(rdir, d, name) if d else os.path.join(rdir, name)
        if os.path.isfile(cand):
            return RAW + "/" + rel(cand)
    return None


def parse_src(recipe, racc, kver, arch_tune, machine, mb):
    """return (fetch, url, branch, patches[]); patches=[url].
    No sha: the URL is version/date-pinned (same as oe-alliance fetches) and the
    vermagic match on the box is the real correctness gate."""
    raw = racc.get("SRC_URI", "")
    env = {"PV": kver, "P": f"{os.path.basename(recipe).split('_')[0]}-{kver}",
           "PN": os.path.basename(recipe).split("_")[0], "ARCH": arch_tune,
           "MACHINE": machine, "MACHINEBUILD": mb}
    ov = [mb, machine, arch_tune, {"mips": "mipsel", "arm": "arm", "arm64": "aarch64"}.get(arch_tune, arch_tune)]
    entries = [e for e in expand(raw, racc, env, ov).split() if "://" in e]
    fetch = "tar"; url = ""; branch = ""; patches = []
    for e in entries:
        parts = e.split(";")
        u = parts[0]
        opts = dict(p.split("=", 1) for p in parts[1:] if "=" in p)
        name = opts.get("name", "")
        low = u.lower()
        if low.startswith(("git://", "gitsm://")) or low.endswith(".git"):
            # only the kernel git counts; skip secondary gits (wireguard etc.)
            if name in ("", "kernel") and not url:
                fetch = "git"
                url = re.sub(r"^git(sm)?://", "https://", u)
                branch = opts.get("branch", "")
            continue
        is_patch = low.endswith((".patch", ".patch.xz", ".patch.bz2", ".patch.gz", ".diff", ".diff.gz")) \
            or "patch-" in os.path.basename(low) or name.endswith("patch")
        if name == "kernel" or (not url and not is_patch and
                                low.endswith(TARBALL) and "patch" not in low):
            url = u
        elif is_patch and low.startswith("http"):
            patches.append(u)
        elif is_patch and low.startswith("file://"):
            # recipe-local patches (the FP .set-hardfloat fixups for old kernels,
            # gcc/binutils build fixes) live next to the recipe; emit their raw URL
            pf = resolve_file_patch(recipe, kver, u[len("file://"):])
            if pf:
                patches.append(pf)
    return fetch, url, branch, patches

builds = OrderedDict()      # unit-key -> build dict
packages = []               # per machinebuild
report = {"unresolved_src": [], "no_defconfig": [], "no_recipe": []}

cache = {}  # machine -> resolved acc/recipe
for mb, machine, conf, brand in enum_machinebuilds():
    if machine not in cache:
        acc = {}; read_vars(conf, acc, set())
        soc = acc.get("SOC_FAMILY", "")
        provider = expand(acc.get("PREFERRED_PROVIDER_virtual/kernel", "?"), acc)
        kver = ""
        for k, v in acc.items():
            if k.startswith("PREFERRED_VERSION_linux"):
                kver = expand(v, acc).rstrip("%").rstrip("."); break
        recipe = find_recipe(provider, kver) if provider != "?" else None
        if recipe:
            rv = re.search(r"_([\d.]+)\.bb$", recipe)
            if rv: kver = rv.group(1)      # real kernel version from the recipe file
        racc = {}
        if recipe: read_vars(recipe, racc, set())
        cache[machine] = (acc, soc, provider, kver, recipe, racc)
    acc, soc, provider, kver, recipe, racc = cache[machine]
    arch_tune = acc.get("DEFAULTTUNE", "")
    archv, karch, cross, pkg = tune_arch(arch_tune)

    # defconfig scope: per-box defconfig (-> own kernel) beats machine-level
    # beats a flat shared defconfig. candidate file dirs cover the usual layouts.
    scope = None; dc_path = None
    if recipe:
        rbase = os.path.basename(recipe).split("_")[0]           # linux-meson64
        rd = os.path.dirname(recipe)
        fdirs = [os.path.join(rd, f"{rbase}-{kver}"), os.path.join(rd, rbase), rd]
        for who in (mb, machine):                                 # per-box / per-machine
            for fd in fdirs:
                p = os.path.join(fd, who, "defconfig")
                if os.path.exists(p):
                    scope, dc_path = who, p; break
            if dc_path: break
        if not dc_path:                                           # flat, shared -> per machine
            for fd in fdirs:
                p = os.path.join(fd, "defconfig")
                if os.path.exists(p):
                    scope, dc_path = machine, p; break
    if scope is None:
        scope = mb
    unit = scope  # .ko named dmxcsa-<unit>-<kver>.ko

    rebind, relink, fam = driver_params(provider, soc)
    if unit in OVERRIDES:
        rebind, relink = OVERRIDES[unit]
    tested = fam in TESTED_FAMILIES
    autoload = "vuplus" if brand == "vuplus" else "modules-load"
    deb = brand == "dream"

    # build (one per unit)
    key = (unit, kver)
    if key not in builds:
        simd = "neon"
        modversions = False
        if dc_path:
            txt = open(dc_path, errors="replace").read()
            simd = "neon" if (karch == "arm64" or "CONFIG_KERNEL_MODE_NEON=y" in txt) else ("uint32" if karch in ("arm", "mips") else "neon")
            modversions = "CONFIG_MODVERSIONS=y" in txt
        fetch, url, branch, patches = ("tar", "", "", [])
        if recipe:
            fetch, url, branch, patches = parse_src(recipe, racc, kver, karch, machine, mb)
        if not recipe: report["no_recipe"].append(unit)
        if recipe and not url: report["unresolved_src"].append(f"{unit} ({provider}_{kver})")
        if not dc_path: report["no_defconfig"].append(f"{unit} ({machine})")
        # zero_sublevel: a kernel.org stable patch bumps SUBLEVEL but LINUX_VERSION uses PV base
        has_stable = any("patch-" in os.path.basename(p) for p in patches)
        ko = f"dmxcsa-{unit}-{kver}.ko"
        defurl = ""
        if dc_path:
            defurl = RAW + "/" + rel(dc_path)
        builds[key] = dict(
            unit=unit, ko=ko, kver=kver, machine=machine, brand="meta-" + brand,
            provider=provider, soc=soc or "?", arch=karch, cross=cross, pkg=pkg,
            simd=simd, modversions=modversions, rebind=rebind, relink=relink,
            tested=tested, family=fam, zero_sublevel=has_stable,
            fetch=fetch, url=url, branch=branch, patches=patches, defconfig=defurl)
    packages.append(dict(machinebuild=mb, unit=unit, kver=kver, arch=karch,
                         deb=deb, autoload=autoload, tested=tested))

blist = list(builds.values())
print(f"MACHINEBUILDs (packages): {len(packages)}")
print(f"distinct BUILDS (.ko):    {len(blist)}")
print(f"  of which per-MACHINEBUILD scope: {sum(1 for b in blist if b['unit'] not in {p['machinebuild'] for p in packages if p['machinebuild']!=b['unit']} and any(p['unit']==b['unit'] and p['machinebuild']!=b['unit'] for p in packages))}")
from collections import Counter
print("rebind buckets:", dict(Counter((b['rebind'], b['relink']) for b in blist)))
print("tested builds:", sum(1 for b in blist if b['tested']), "/", len(blist))
print("\n=== known boxes check ===")
want = {"dm900","dm920","dm520","sf8008","sf8008m","gbquad4kpro","gb7252","vuuno4k","dms922x","dreamone"}
seen=set()
for b in blist:
    if b['unit'] in want and b['unit'] not in seen:
        seen.add(b['unit'])
        print(f"  {b['ko']:28} reb={b['rebind']} rel={b['relink']} simd={b['simd']} mv={b['modversions']} "
              f"zsub={b['zero_sublevel']} src={'ok' if b['url'] else 'MISSING'} patches={len(b['patches'])} tested={b['tested']}")
print("\n=== resolution gaps ===")
for k,v in report.items():
    print(f"  {k}: {len(v)}  {v[:6]}")

if OUT:
    json.dump({"builds": blist, "packages": packages}, open(OUT,"w"), indent=1)
    print("\nwrote", OUT)
