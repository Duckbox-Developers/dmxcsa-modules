#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Blank the names of an ELF object's local symbols, in place.

A linked kernel module keeps a symbol table so the loader can resolve the
undefined (external) symbols it calls against the kernel, and so it can export
its own. The names of its *local* symbols - every static function and file-
scope variable, plus the source file names - are needed by none of that; they
survive only because strip is conservative about relocations. On dmxcsa that
leaves the whole internal design spelled out in the clear (worker_fn,
node_late, shadow_set, restamp, ...), a free map for anyone reversing the .ko.

This keeps the symbol *entries* (so relocation indices stay valid) but drops
the readable names: for every local symbol the st_name is pointed at the empty
string, and the now-unreferenced bytes in the string table are zeroed, so even
`strings` no longer finds them. Global and undefined symbols (the external
kernel API, init/cleanup) keep their names - they are the same in every module
and some are needed to load. Run it after strip; the file size does not change.

A side effect: an oops in this module shows offsets, not local names. The
status page and the kernel log carry the diagnostics instead.
"""
import struct
import sys

SHT_SYMTAB = 2
STB_LOCAL = 0
SHN_UNDEF = 0


def blank(path):
	with open(path, "rb") as f:
		data = bytearray(f.read())

	if data[:4] != b"\x7fELF":
		sys.exit("%s: not an ELF file" % path)
	is64 = data[4] == 2
	le = data[5] == 1
	en = "<" if le else ">"

	if is64:
		# e_shoff @0x28 (8), e_shentsize @0x3a (2), e_shnum @0x3c (2)
		e_shoff = struct.unpack_from(en + "Q", data, 0x28)[0]
		e_shentsize = struct.unpack_from(en + "H", data, 0x3a)[0]
		e_shnum = struct.unpack_from(en + "H", data, 0x3c)[0]
	else:
		e_shoff = struct.unpack_from(en + "I", data, 0x20)[0]
		e_shentsize = struct.unpack_from(en + "H", data, 0x2e)[0]
		e_shnum = struct.unpack_from(en + "H", data, 0x30)[0]

	# read section headers: need type, offset, size, link, entsize
	def sh(i):
		o = e_shoff + i * e_shentsize
		if is64:
			sh_type = struct.unpack_from(en + "I", data, o + 4)[0]
			sh_offset = struct.unpack_from(en + "Q", data, o + 0x18)[0]
			sh_size = struct.unpack_from(en + "Q", data, o + 0x20)[0]
			sh_link = struct.unpack_from(en + "I", data, o + 0x28)[0]
			sh_entsize = struct.unpack_from(en + "Q", data, o + 0x38)[0]
		else:
			sh_type = struct.unpack_from(en + "I", data, o + 4)[0]
			sh_offset = struct.unpack_from(en + "I", data, o + 0x10)[0]
			sh_size = struct.unpack_from(en + "I", data, o + 0x14)[0]
			sh_link = struct.unpack_from(en + "I", data, o + 0x18)[0]
			sh_entsize = struct.unpack_from(en + "I", data, o + 0x24)[0]
		return sh_type, sh_offset, sh_size, sh_link, sh_entsize

	symtab = next((i for i in range(e_shnum) if sh(i)[0] == SHT_SYMTAB), None)
	if symtab is None:
		return 0  # already fully stripped, nothing to do
	_, sym_off, sym_size, strndx, sym_ent = sh(symtab)
	if not sym_ent:
		sym_ent = 24 if is64 else 16
	_, str_off, str_size, _, _ = sh(strndx)

	# Elf32_Sym: name(I) value(I) size(I) info(B) other(B) shndx(H)
	# Elf64_Sym: name(I) info(B) other(B) shndx(H) value(Q) size(Q)
	keep_ranges = []  # (start, end_inclusive_nul) in the string table
	blanked = 0
	for s in range(sym_size // sym_ent):
		eo = sym_off + s * sym_ent
		st_name = struct.unpack_from(en + "I", data, eo)[0]
		if is64:
			st_info = data[eo + 4]
			st_shndx = struct.unpack_from(en + "H", data, eo + 6)[0]
		else:
			st_info = data[eo + 12]
			st_shndx = struct.unpack_from(en + "H", data, eo + 14)[0]
		if st_name == 0:
			continue
		bind = st_info >> 4
		keep = bind != STB_LOCAL or st_shndx == SHN_UNDEF
		if keep:
			end = data.index(0, str_off + st_name)
			keep_ranges.append((str_off + st_name, end))
		else:
			struct.pack_into(en + "I", data, eo, 0)  # st_name = 0
			blanked += 1

	# zero every string-table byte that no kept symbol points at (byte 0 stays)
	keep = bytearray(str_size)
	keep[0] = 1
	for a, end in keep_ranges:
		for i in range(a - str_off, end - str_off + 1):
			keep[i] = 1
	for i in range(1, str_size):
		if not keep[i]:
			data[str_off + i] = 0

	with open(path, "wb") as f:
		f.write(data)
	return blanked


if __name__ == "__main__":
	if len(sys.argv) < 2:
		sys.exit("usage: obfsym.py <module.ko> ...")
	for p in sys.argv[1:]:
		n = blank(p)
		print("%s: blanked %d local symbol names" % (p, n))
