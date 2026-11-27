#!/usr/bin/env python3
"""make_sprx.py - turn a base-0 shared ELF into a loadable PS3 PRX.

This PSL1GHT install has no PRX build rules, so the route is:

  ppu-ld -shared (prx.ld)  ->  this script  ->  fself

The script rebuilds the ELF with exactly the shape the lv2 PRX
loader consumes (cross-checked against RPCS3's ppu_load_prx and
two reference plugins pulled from Rich's console):

  - ELF64 big-endian, e_type 0xFFA4 (ET_SCE_PPURELEXEC),
    EI_OSABI 102 (CELLLV2), entry 0, no section headers.
  - Program headers: LOAD (RX), LOAD (RW), PT_SCE_PPURELA
    (0x700000a4). The first LOAD's p_paddr is the file offset of
    the module info, which is how the loader locates it.
  - Relocations are converted from the linker's .rela.dyn
    (R_PPC64_RELATIVE / ADDR32 / ADDR64) to SCE PPURELA entries:
    24-byte records {u64 offset-in-target-segment, u16 zero,
    u8 value-segment-index, u8 target-segment-index, u32 type,
    u64 value-offset-in-value-segment}. The loader computes
    value = load_base[value_segment] + value_offset and stores it
    at load_base[target_segment] + offset with the PPC64
    relocation type given (1 = ADDR32, 38 = ADDR64 here).
  - The 32-bit start/stop descriptors and the module info TOC
    word (both emitted as zeros by prx_glue.S) are patched from
    the compiled functions' own 64-bit descriptors, with matching
    PPURELA entries added so they relocate like everything else.

--verify FILE checks a finished PRX (raw ELF or fself .sprx) the
way the loader reads it, including a simulated relocation pass at
a fake load base.
"""
import struct
import sys

ET_SCE_PPURELEXEC = 0xFFA4
ELFOSABI_CELLLV2 = 102
PT_LOAD = 1
PT_SCE_PPURELA = 0x700000A4

R_PPC64_NONE = 0
R_PPC64_ADDR32 = 1
R_PPC64_ADDR64 = 38
R_PPC64_RELATIVE = 22

FNID_START = 0xBC9A0086
FNID_STOP = 0xAB779874
FNID_THREAD_CREATE_EX = 0x24A1EA07

SHT_NOBITS = 8
SHF_WRITE = 0x1
SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4

PPURELA_TYPES_OK = {1, 4, 5, 6, 10, 11, 38, 44, 57}


def u16(b, o):
    return struct.unpack_from(">H", b, o)[0]


def u32(b, o):
    return struct.unpack_from(">I", b, o)[0]


def u64(b, o):
    return struct.unpack_from(">Q", b, o)[0]


class Elf:
    """Minimal ELF64-BE reader for the linker output."""

    def __init__(self, data):
        if data[:4] != b"\x7fELF":
            raise ValueError("not an ELF file")
        if data[4] != 2 or data[5] != 2:
            raise ValueError("need ELF64 big-endian")
        self.data = data
        self.e_type = u16(data, 16)
        self.e_machine = u16(data, 18)
        self.e_entry = u64(data, 24)
        self.e_phoff = u64(data, 32)
        self.e_shoff = u64(data, 40)
        self.e_phentsize = u16(data, 54)
        self.e_phnum = u16(data, 56)
        self.e_shentsize = u16(data, 58)
        self.e_shnum = u16(data, 60)
        self.e_shstrndx = u16(data, 62)
        self.phdrs = []
        for i in range(self.e_phnum):
            o = self.e_phoff + i * self.e_phentsize
            p_type, p_flags = struct.unpack_from(">II", data, o)
            p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = \
                struct.unpack_from(">QQQQQQ", data, o + 8)
            self.phdrs.append(dict(type=p_type, flags=p_flags,
                                   offset=p_offset, vaddr=p_vaddr,
                                   paddr=p_paddr, filesz=p_filesz,
                                   memsz=p_memsz, align=p_align))
        self.sections = []
        raw = []
        for i in range(self.e_shnum):
            o = self.e_shoff + i * self.e_shentsize
            name, sh_type, sh_flags, sh_addr, sh_offset, sh_size = \
                struct.unpack_from(">IIQQQQ", data, o)
            raw.append(dict(nameoff=name, type=sh_type, flags=sh_flags,
                            addr=sh_addr, offset=sh_offset, size=sh_size))
        strtab = b""
        if 0 <= self.e_shstrndx < len(raw):
            s = raw[self.e_shstrndx]
            strtab = data[s["offset"]:s["offset"] + s["size"]]
        for s in raw:
            end = strtab.find(b"\0", s["nameoff"])
            s["name"] = strtab[s["nameoff"]:end].decode("latin-1")
            self.sections.append(s)
        self.symbols = {}
        for s in self.sections:
            if s["name"] in (".symtab",):
                strsec = None
                for t in self.sections:
                    if t["name"] == ".strtab":
                        strsec = t
                strs = data[strsec["offset"]:strsec["offset"] + strsec["size"]]
                n = s["size"] // 24
                for i in range(n):
                    o = s["offset"] + i * 24
                    nm, info, other, shndx, value, size = \
                        struct.unpack_from(">IBBHQQ", data, o)
                    end = strs.find(b"\0", nm)
                    name = strs[nm:end].decode("latin-1")
                    if name:
                        self.symbols[name] = dict(value=value, size=size,
                                                  shndx=shndx)
        # .rela.dyn symbol indices refer to .dynsym, NOT .symtab.
        self.dynsym_values = []
        for s in self.sections:
            if s["name"] == ".dynsym":
                for i in range(s["size"] // 24):
                    o = s["offset"] + i * 24
                    _nm, _info, _other, _shndx, value, _size = \
                        struct.unpack_from(">IBBHQQ", data, o)
                    self.dynsym_values.append(value)

    def section(self, name):
        for s in self.sections:
            if s["name"] == name:
                return s
        return None

    def bytes_at(self, vaddr, size):
        """Read file-backed bytes at a virtual address."""
        for s in self.sections:
            if s["type"] == SHT_NOBITS or not (s["flags"] & SHF_ALLOC):
                continue
            if s["addr"] <= vaddr < s["addr"] + s["size"]:
                o = s["offset"] + (vaddr - s["addr"])
                return self.data[o:o + size]
        raise ValueError("no file bytes at vaddr 0x%x" % vaddr)


def seg_index_for(segs, vaddr):
    for i, sg in enumerate(segs):
        if sg["vaddr"] <= vaddr < sg["vaddr"] + sg["memsz"]:
            return i
    return None


def seg_index_for_value(segs, vaddr):
    """Segment that owns a relocation VALUE. Genuine pointers are
    contained; the one legitimate exception is the PPC64 TOC base
    (.TOC. = .toc start + 0x8000), which can sit past the end of a
    small data segment - it is never dereferenced itself, only used
    as the base for +-32K TOC accesses, so it belongs to the
    segment holding the TOC even when it overshoots its memsz."""
    i = seg_index_for(segs, vaddr)
    if i is not None:
        return i
    best = None
    for j, sg in enumerate(segs):
        if sg["vaddr"] <= vaddr and \
                vaddr - (sg["vaddr"] + sg["memsz"]) <= 0x8000:
            if best is None or sg["vaddr"] > segs[best]["vaddr"]:
                best = j
    return best


def convert(inp_path, out_path):
    data = open(inp_path, "rb").read()
    elf = Elf(data)
    if elf.e_machine != 0x15:
        raise ValueError("not a PPC64 ELF")

    # ---- assign allocated sections to LOAD segments (by ld's phdrs)
    loads = [p for p in elf.phdrs if p["type"] == PT_LOAD]
    if len(loads) != 2:
        raise ValueError("expected exactly 2 LOAD segments, got %d" % len(loads))
    segs = []
    for ld in loads:
        secs = [s for s in elf.sections
                if (s["flags"] & SHF_ALLOC) and s["size"] >= 0
                and ld["vaddr"] <= s["addr"] < ld["vaddr"] + ld["memsz"]]
        secs.sort(key=lambda s: s["addr"])
        vaddr = ld["vaddr"]
        file_end = vaddr
        mem_end = vaddr
        for s in secs:
            mem_end = max(mem_end, s["addr"] + s["size"])
            if s["type"] != SHT_NOBITS:
                file_end = max(file_end, s["addr"] + s["size"])
        segs.append(dict(vaddr=vaddr, flags=ld["flags"], secs=secs,
                         filesz=file_end - vaddr, memsz=mem_end - vaddr))
    if segs[0]["vaddr"] != 0:
        raise ValueError("first segment must be linked at vaddr 0")

    # ---- build mutable segment images (base-0 contents)
    images = []
    for sg in segs:
        img = bytearray(sg["filesz"])
        for s in sg["secs"]:
            if s["type"] == SHT_NOBITS or s["size"] == 0:
                continue
            src = elf.data[s["offset"]:s["offset"] + s["size"]]
            dst = s["addr"] - sg["vaddr"]
            img[dst:dst + s["size"]] = src
        images.append(img)

    def img_read(vaddr, size):
        i = seg_index_for(segs, vaddr)
        if i is None:
            raise ValueError("read outside segments: 0x%x" % vaddr)
        o = vaddr - segs[i]["vaddr"]
        blob = bytes(images[i][o:o + size])
        return blob + b"\0" * (size - len(blob))  # BSS tail reads as zero

    def img_write(vaddr, blob):
        i = seg_index_for(segs, vaddr)
        if i is None:
            raise ValueError("write outside segments: 0x%x" % vaddr)
        o = vaddr - segs[i]["vaddr"]
        images[i][o:o + len(blob)] = blob

    relas = []  # (target_vaddr, field_size_bytes, value_vaddr)

    # ---- patch the 32-bit start/stop descriptors + module info TOC
    def func_opd(name):
        sym = elf.symbols.get(name)
        if not sym:
            raise ValueError("missing symbol " + name)
        raw = img_read(sym["value"], 16)
        return u64(raw, 0), u64(raw, 8)  # code, toc

    toc_seen = None
    for cname, gname in (("sabertemp_start", "__st_opd32_start"),
                         ("sabertemp_stop", "__st_opd32_stop")):
        code, toc = func_opd(cname)
        if toc_seen is None:
            toc_seen = toc
        elif toc != toc_seen:
            raise ValueError("start/stop TOC mismatch")
        if code > 0xFFFFFFFF or toc > 0xFFFFFFFF:
            raise ValueError("code/toc do not fit 32 bits")
        gsym = elf.symbols.get(gname)
        if not gsym:
            raise ValueError("missing glue symbol " + gname)
        img_write(gsym["value"], struct.pack(">II", code, toc))
        relas.append((gsym["value"], R_PPC64_ADDR32, code))
        relas.append((gsym["value"] + 4, R_PPC64_ADDR32, toc))
        print("patch %s: code=0x%x toc=0x%x -> opd32 at 0x%x"
              % (cname, code, toc, gsym["value"]))
    minfo = elf.symbols.get("__st_module_info")
    if not minfo:
        raise ValueError("missing __st_module_info")
    img_write(minfo["value"] + 0x20, struct.pack(">I", toc_seen))
    relas.append((minfo["value"] + 0x20, R_PPC64_ADDR32, toc_seen))
    print("patch module_info.toc = 0x%x" % toc_seen)

    # ---- convert .rela.dyn / .rela.plt
    n_rela_in = 0
    for secname in (".rela.dyn", ".rela.plt"):
        sec = elf.section(secname)
        if not sec:
            continue
        for i in range(sec["size"] // 24):
            o = sec["offset"] + i * 24
            r_offset, r_info, r_addend = struct.unpack_from(">QQq", data, o)
            r_type = r_info & 0xFFFFFFFF
            r_sym = r_info >> 32
            if r_type == R_PPC64_NONE:
                continue
            n_rela_in += 1
            if r_type == R_PPC64_RELATIVE:
                target = r_addend
                stored64 = u64(img_read(r_offset, 8), 0) \
                    if seg_index_for(segs, r_offset + 7) is not None else None
                stored32 = u32(img_read(r_offset, 4), 0)
                if stored64 is not None and stored64 == target:
                    field = 8
                elif stored32 == target & 0xFFFFFFFF:
                    field = 4
                else:
                    raise ValueError(
                        "RELATIVE at 0x%x: stored value does not match "
                        "addend 0x%x (64:%s 32:0x%x)"
                        % (r_offset, target,
                           hex(stored64) if stored64 is not None else "?",
                           stored32))
            elif r_type in (R_PPC64_ADDR32, R_PPC64_ADDR64,
                            4, 5, 6, 57):  # ADDR16_LO/HI/HA/LO_DS
                # absolute relocations against a symbol: the PRX
                # loader applies these natively, so the PPURELA
                # record keeps the original PPC64 type. Symbol
                # indices in .rela.dyn refer to .dynsym.
                if r_sym >= len(elf.dynsym_values):
                    raise ValueError(
                        "reloc at 0x%x: dynsym index %d out of range"
                        % (r_offset, r_sym))
                svalue = elf.dynsym_values[r_sym]
                target = (svalue + r_addend) & 0xFFFFFFFFFFFFFFFF
                if seg_index_for_value(segs, target) is None:
                    raise ValueError(
                        "ADDR reloc at 0x%x targets 0x%x outside segments "
                        "(undefined symbol?)" % (r_offset, target))
                relas.append((r_offset, r_type, target))
                continue
            else:
                raise ValueError("unsupported relocation type %d at 0x%x"
                                 % (r_type, r_offset))
            if seg_index_for(segs, r_offset) is None:
                raise ValueError("reloc site 0x%x outside segments" % r_offset)
            if seg_index_for_value(segs, target) is None:
                raise ValueError("reloc target 0x%x outside segments" % target)
            relas.append((r_offset,
                          R_PPC64_ADDR32 if field == 4 else R_PPC64_ADDR64,
                          target))
    print("converted %d linker relocations + %d patch relocations"
          % (n_rela_in, len(relas) - n_rela_in))

    # ---- sprxlinker fixups, replicated. The SDK runs sprxlinker on
    # every normal app link; a hand-built PRX needs the same passes.
    relmap = {}
    for site, rtype, target in relas:
        relmap[site] = (rtype, target)

    def eff32(vaddr):
        if vaddr in relmap:
            return relmap[vaddr][1] & 0xFFFFFFFF
        return u32(img_read(vaddr, 4), 0)

    def eff64(vaddr):
        if vaddr in relmap:
            return relmap[vaddr][1]
        return u64(img_read(vaddr, 8), 0)

    # 1. Stub import counts: libexport.c leaves the header's imports
    # field (offset 6) zero; sprxlinker counts each library's FNID
    # table span - up to the next library's table start or the end
    # of .rodata.sceFNID - and writes the count there.
    stub_sec = elf.section(".lib.stub")
    fnid_sec = elf.section(".rodata.sceFNID")
    if stub_sec and fnid_sec and stub_sec["size"]:
        fnid_end = fnid_sec["addr"] + fnid_sec["size"]
        entries = []
        for off in range(0, stub_sec["size"], 0x2C):
            ent = stub_sec["addr"] + off
            entries.append((ent, eff32(ent + 20)))
        for idx, (ent, fnid_ptr) in enumerate(entries):
            end = fnid_end
            for j, (_e2, fp2) in enumerate(entries):
                if j != idx and fnid_ptr <= fp2 < end:
                    end = fp2
            count = (end - fnid_ptr) // 4
            img_write(ent + 6, struct.pack(">H", count))
            print("stub fixup: lib.stub entry at 0x%x imports=%d"
                  % (ent, count))

    # 2. OPD pack: sprxlinker writes a 32-bit {func, rtoc} pair into
    # the third word of every 24-byte .opd entry (the form the
    # firmware's descriptor readers use). The pair holds addresses,
    # so it gets PPURELA entries of its own here.
    opd_sec = elf.section(".opd")
    if opd_sec and opd_sec["size"]:
        for off in range(0, opd_sec["size"], 24):
            ent = opd_sec["addr"] + off
            func = eff64(ent)
            rtoc = eff64(ent + 8)
            img_write(ent + 16, struct.pack(">II", func & 0xFFFFFFFF,
                                            rtoc & 0xFFFFFFFF))
            relas.append((ent + 16, R_PPC64_ADDR32, func))
            relas.append((ent + 20, R_PPC64_ADDR32, rtoc))
        print("opd pack: %d entries" % (opd_sec["size"] // 24))

    # ---- emit PPURELA records
    records = []
    for site, rtype, target in relas:
        ia = seg_index_for(segs, site)
        iv = seg_index_for_value(segs, target)
        records.append(struct.pack(
            ">QHBBIQ",
            site - segs[ia]["vaddr"], 0, iv, ia, rtype,
            target - segs[iv]["vaddr"]))
    records.sort()
    rela_blob = b"".join(records)

    # ---- assemble the output file
    ehdr_size = 64
    phdr_size = 56 * 3
    off0 = (ehdr_size + phdr_size + 0xF) & ~0xF
    off1 = (off0 + segs[0]["filesz"] + 0xF) & ~0xF
    offr = (off1 + segs[1]["filesz"] + 0xF) & ~0xF
    minfo_file_off = off0 + (minfo["value"] - segs[0]["vaddr"])

    ehdr = bytearray(data[:64])
    struct.pack_into(">H", ehdr, 16, ET_SCE_PPURELEXEC)
    ehdr[7] = ELFOSABI_CELLLV2
    struct.pack_into(">Q", ehdr, 24, 0)          # entry
    struct.pack_into(">Q", ehdr, 32, 64)         # phoff
    struct.pack_into(">Q", ehdr, 40, 0)          # shoff
    struct.pack_into(">H", ehdr, 52, 64)         # ehsize
    struct.pack_into(">H", ehdr, 54, 56)         # phentsize
    struct.pack_into(">H", ehdr, 56, 3)          # phnum
    struct.pack_into(">H", ehdr, 58, 0)          # shentsize
    struct.pack_into(">H", ehdr, 60, 0)          # shnum
    struct.pack_into(">H", ehdr, 62, 0)          # shstrndx

    def phdr(p_type, off, vaddr, paddr, filesz, memsz, flags):
        return struct.pack(">IIQQQQQQ", p_type, flags, off, vaddr, paddr,
                           filesz, memsz, 0x10)

    out = bytearray()
    out += ehdr
    out += phdr(PT_LOAD, off0, segs[0]["vaddr"], minfo_file_off,
                segs[0]["filesz"], segs[0]["memsz"], 5)
    out += phdr(PT_LOAD, off1, segs[1]["vaddr"], 0,
                segs[1]["filesz"], segs[1]["memsz"], 6)
    out += phdr(PT_SCE_PPURELA, offr, 0, 0, len(rela_blob), 0, 0)
    out += b"\0" * (off0 - len(out))
    out += images[0]
    out += b"\0" * (off1 - len(out))
    out += images[1]
    out += b"\0" * (offr - len(out))
    out += rela_blob
    open(out_path, "wb").write(bytes(out))
    print("wrote %s: %d bytes (seg0 %d/%d, seg1 %d/%d, %d PPURELA entries)"
          % (out_path, len(out), segs[0]["filesz"], segs[0]["memsz"],
             segs[1]["filesz"], segs[1]["memsz"], len(records)))


# ---------------------------------------------------------------- verify

def load_prx_bytes(path):
    data = open(path, "rb").read()
    if data[:3] == b"SCE":
        idx = data.find(b"\x7fELF")
        if idx < 0:
            raise ValueError("SELF without embedded ELF header")
        # SELF segment data is stored via its section table, so only
        # the header + program headers are readable this way; the
        # caller (build script) verifies the pre-fself PRX instead.
        raise ValueError("verify the PRX before fself wrapping")
    return data


def verify(path):
    data = load_prx_bytes(path)
    ok = True

    def check(cond, msg):
        nonlocal ok
        print(("  ok  " if cond else "FAIL  ") + msg)
        if not cond:
            ok = False

    check(u16(data, 16) == ET_SCE_PPURELEXEC, "e_type == 0xFFA4 (PRX)")
    check(data[7] == ELFOSABI_CELLLV2, "EI_OSABI == 102 (CELLLV2)")
    check(u16(data, 18) == 0x15, "e_machine == PPC64")
    check(u64(data, 24) == 0, "e_entry == 0")
    phoff = u64(data, 32)
    phnum = u16(data, 56)
    phdrs = []
    for i in range(phnum):
        o = phoff + i * 56
        t, fl = struct.unpack_from(">II", data, o)
        off, va, pa, fs, ms, al = struct.unpack_from(">QQQQQQ", data, o + 8)
        phdrs.append(dict(type=t, flags=fl, offset=off, vaddr=va, paddr=pa,
                          filesz=fs, memsz=ms, align=al))
    loads = [p for p in phdrs if p["type"] == PT_LOAD]
    relas = [p for p in phdrs if p["type"] == PT_SCE_PPURELA]
    check(len(loads) == 2, "exactly 2 LOAD segments")
    check(len(relas) == 1, "exactly 1 PT_SCE_PPURELA segment")

    # map segments into a fake address space at BASE
    BASE = 0x30000000
    mem = {}

    def mwrite(addr, blob):
        for i, by in enumerate(blob):
            mem[addr + i] = by

    def mread(addr, size):
        return bytes(mem.get(addr + i, 0) for i in range(size))

    def mr32(addr):
        return struct.unpack(">I", mread(addr, 4))[0]

    def mr64(addr):
        return struct.unpack(">Q", mread(addr, 8))[0]

    for p in loads:
        mwrite(BASE + p["vaddr"], data[p["offset"]:p["offset"] + p["filesz"]])

    # apply PPURELA relocations like the loader
    rp = relas[0]
    n = rp["filesz"] // 24
    types_seen = {}
    for i in range(n):
        o = rp["offset"] + i * 24
        off, unk, iv, ia, rtype, ptr = struct.unpack_from(">QHBBIQ", data, o)
        types_seen[rtype] = types_seen.get(rtype, 0) + 1
        if rtype not in PPURELA_TYPES_OK:
            check(False, "reloc %d: illegal type %d" % (i, rtype))
            continue
        if ia >= len(loads) or (iv != 0xFF and iv >= len(loads)):
            check(False, "reloc %d: bad segment index" % i)
            continue
        if off >= loads[ia]["memsz"]:
            check(False, "reloc %d: offset outside segment" % i)
            continue
        value = (0 if iv == 0xFF else BASE + loads[iv]["vaddr"]) + ptr
        site = BASE + loads[ia]["vaddr"] + off
        if rtype == 1:      # ADDR32
            mwrite(site, struct.pack(">I", value & 0xFFFFFFFF))
        elif rtype == 38:   # ADDR64
            mwrite(site, struct.pack(">Q", value))
        elif rtype == 4:    # ADDR16_LO
            mwrite(site, struct.pack(">H", value & 0xFFFF))
        elif rtype == 5:    # ADDR16_HI
            mwrite(site, struct.pack(">H", (value >> 16) & 0xFFFF))
        elif rtype == 6:    # ADDR16_HA
            mwrite(site, struct.pack(">H", ((value + 0x8000) >> 16) & 0xFFFF))
        elif rtype == 57:   # ADDR16_LO_DS
            mwrite(site, struct.pack(">H", value & 0xFFFC))
        else:
            check(False, "reloc %d: unexpected type %d for this module"
                  % (i, rtype))
    print("  info PPURELA entries: %d, types %s" % (n, types_seen))

    # module info via p_paddr of first LOAD
    p0 = loads[0]
    mi_addr = BASE + p0["vaddr"] + (p0["paddr"] - p0["offset"])
    attr = struct.unpack(">H", mread(mi_addr, 2))[0]
    ver = mread(mi_addr + 2, 2)
    name = mread(mi_addr + 4, 28).split(b"\0")[0]
    toc, es, ee, is_, ie = struct.unpack(">IIIII", mread(mi_addr + 0x20, 20))
    check(name == b"sabertemp", "module name == 'sabertemp' (got %r)" % name)
    check(ver == b"\x01\x00", "module version == 1.0")
    check(BASE <= toc < BASE + 0x100000, "module info TOC relocated: 0x%x" % toc)
    check(es < ee, "exports range non-empty")
    check(is_ < ie, "imports range non-empty")

    # management entry at exports_start (already a relocated
    # absolute address, like every pointer read back below)
    ent = es
    check(mread(ent, 1)[0] == 0x2C, "export entry size == 0x2C")
    eattr = struct.unpack(">H", mread(ent + 4, 2))[0]
    nfunc = struct.unpack(">H", mread(ent + 6, 2))[0]
    check(eattr == 0x8000, "export entry attributes == 0x8000 (management)")
    check(nfunc == 2, "management entry num_func == 2")
    nids = mr32(ent + 20)
    addrs = mr32(ent + 24)
    fnids = [mr32(nids), mr32(nids + 4)]
    check(fnids == [FNID_START, FNID_STOP],
          "management FNIDs == start/stop ids (%s)"
          % ", ".join(hex(x) for x in fnids))
    for j, label in ((0, "start"), (1, "stop")):
        opd = mr32(addrs + 4 * j)
        code = mr32(opd)
        rtoc = mr32(opd + 4)
        word = mr32(code)
        check(BASE + p0["vaddr"] <= code < BASE + p0["vaddr"] + p0["memsz"]
              and word != 0,
              "%s descriptor: code 0x%x (instr 0x%08x), toc 0x%x"
              % (label, code, word, rtoc))
        check(rtoc == toc, "%s descriptor TOC == module TOC" % label)

    # import stubs walk (imports_start/end are relocated absolutes)
    found_create = False
    addr = is_
    end = ie
    libs = 0
    while addr < end:
        size = mread(addr, 1)[0] or 0x2C
        lname_p = mr32(addr + 16)
        lnids = mr32(addr + 20)
        lfstubs = mr32(addr + 24)
        lnfunc = struct.unpack(">H", mread(addr + 6, 2))[0]
        lname = mread(lname_p, 32).split(b"\0")[0]
        print("  info import library %r: %d functions" % (lname, lnfunc))
        for k in range(lnfunc):
            if mr32(lnids + 4 * k) == FNID_THREAD_CREATE_EX:
                found_create = True
        libs += 1
        addr += size
    check(libs >= 1, "at least one import library")
    check(found_create, "sysThreadCreateEx (0x24a1ea07) is imported")
    print("VERIFY %s: %s" % (path, "PASS" if ok else "FAIL"))
    return 0 if ok else 1


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--verify":
        return verify(sys.argv[2])
    if len(sys.argv) == 3:
        convert(sys.argv[1], sys.argv[2])
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
