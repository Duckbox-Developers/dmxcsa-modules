# Box surveys

`dmxcsa-boxinfo.sh` is a **read-only** survey. It changes nothing on the box:
no files are written, no module is loaded, no service is restarted. It reads no
passwords and no reader data. Its purpose is to let the per-target and
per-architecture choices in the module (bitslice backend, rebind value, shadow
source, kernel quirks) be traced back to what the hardware actually reports.

The survey output files are kept locally, outside this repository; only the
script lives here.

## What it reports

System and kernel, CPU features (NEON, arch), the relevant kernel config
(`MODVERSIONS`, `KERNEL_MODE_NEON`, `ARM64`/`CPU_V7`/`MIPS`, endianness, `HZ`,
DVB core), loaded modules and their vermagic, the DVB nodes, which driver
serves the demux/ca/video/audio nodes, which processes hold the DVB nodes, and
the installed kernel and libdvbcsa versions.

## Run it on the box

```sh
sh dmxcsa-boxinfo.sh > dmxcsa-boxinfo-$(hostname).txt 2>&1
```

`$(hostname)` names the file after the box. Then copy the file back.
