#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 RafaelNGP
# Turn a built xCloud PS4 ELF into eboot.bin and an installable PS4 .pkg using the
# OpenOrbis tools (create-fself, create-gp4, PkgTool.Core).
#
#   tools/ps4/package.sh <build-dir> [out-dir]
set -euo pipefail

BUILD_DIR_ARG="${1:?usage: package.sh <build-dir> [out-dir]}"
BUILD_DIR="$(cd "$BUILD_DIR_ARG" && pwd)"
OUT_DIR="${2:-$BUILD_DIR/pkg}"
mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"
REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

if [ -z "${OO_PS4_TOOLCHAIN:-}" ]; then
    if [ -d "$REPO_DIR/ps4-toolchain" ]; then
        export OO_PS4_TOOLCHAIN="$REPO_DIR/ps4-toolchain"
    else
        echo "error: OO_PS4_TOOLCHAIN not set and ps4-toolchain not found" >&2
        exit 1
    fi
fi

case "$(uname -s)" in
    Linux)  TOOLS="$OO_PS4_TOOLCHAIN/bin/linux" ;;
    Darwin) TOOLS="$OO_PS4_TOOLCHAIN/bin/macos" ;;
    *)      echo "unsupported host $(uname -s)" >&2; exit 1 ;;
esac

export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1
if [ -n "${XC_PS4_LIBSSL11_DIR:-}" ]; then
    export LD_LIBRARY_PATH="${XC_PS4_LIBSSL11_DIR}${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
elif [ "$(uname -s)" = "Linux" ] && ! ldconfig -p 2>/dev/null | grep -q "libssl\.so\.1\.1"; then
    _shim="${TMPDIR:-/tmp}/xcloud-openssl11-shim"
    if [ ! -f "$_shim/libssl.so.1.1" ]; then
        mkdir -p "$_shim"
        cat > "$_shim/shim.c" <<'SHIM_C'
extern void ERR_new(void);
extern void ERR_set_debug(const char *file, int line, const char *func);
extern void ERR_set_error(int lib, int reason, const char *fmt, ...);
void ERR_put_error(int lib, int func, int reason, const char *file, int line);
void ERR_put_error(int lib, int func, int reason, const char *file, int line) {
    (void)func; ERR_new(); ERR_set_debug(file, line, 0); ERR_set_error(lib, reason, 0);
}
SHIM_C
        cat > "$_shim/tramp.s" <<'SHIM_S'
.text
.globl EVP_MD_size
.type EVP_MD_size, @function
EVP_MD_size:
    jmp EVP_MD_get_size@PLT
.size EVP_MD_size, .-EVP_MD_size
.globl SSL_get_peer_certificate
.type SSL_get_peer_certificate, @function
SSL_get_peer_certificate:
    jmp SSL_get1_peer_certificate@PLT
.size SSL_get_peer_certificate, .-SSL_get_peer_certificate
.section .note.GNU-stack,"",@progbits
SHIM_S
        if ! ( cc -shared -fPIC -O2 -o "$_shim/libssl.so.1.1" \
                  "$_shim/shim.c" "$_shim/tramp.s" -Wl,-soname,libssl.so.1.1 \
                  -Wl,--no-as-needed -l:libssl.so.3 -l:libcrypto.so.3 && \
               cc -shared -fPIC -O2 -o "$_shim/libcrypto.so.1.1" \
                  "$_shim/shim.c" "$_shim/tramp.s" -Wl,-soname,libcrypto.so.1.1 \
                  -Wl,--no-as-needed -l:libcrypto.so.3 ) 2>/dev/null; then
            echo "note: could not build the OpenSSL 1.1 shim; set XC_PS4_LIBSSL11_DIR if PkgTool fails" >&2
        fi
    fi
    [ -f "$_shim/libssl.so.1.1" ] && export LD_LIBRARY_PATH="$_shim${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi

TITLE="${XC_PS4_TITLE:-PSBox Cloud Gaming - PS4}"
VERSION="${XC_PS4_VERSION:-01.55}"
# PS5 backward-compatibility checks every PS4 PKG against Sony's Category1 whitelist.
# Using a whitelisted Title ID (like CUSA00100) allows the PS4 PKG to run on PS5 backward compatibility.
TITLE_ID="${XC_PS4_TITLE_ID:-PSBX00001}"
CONTENT_ID="${XC_PS4_CONTENT_ID:-IV0000-${TITLE_ID}_00-PSBOXCLOUDGAME00}"
FSELF_PAID="${XC_PS4_FSELF_PAID:-0x3800000000000011}"

ELF="$BUILD_DIR/xcloud_ps4.elf"
[ -f "$ELF" ] || { echo "error: $ELF not found (build with cmake/ps4.toolchain.cmake first)" >&2; exit 1; }

# An unoptimised build runs at a few fps on a PS4 (v1.5.5 for PS4 shipped like that),
# and a build without ps4/patches has no working WebRTC: refuse to package either.
# XC_PS4_ALLOW_DEBUG=1 packages a debug build anyway, for local tests only.
BUILD_TYPE="$(sed -n 's/^CMAKE_BUILD_TYPE:[A-Z]*=//p' "$BUILD_DIR/CMakeCache.txt" 2>/dev/null)"
case "$BUILD_TYPE" in
    Release|RelWithDebInfo|MinSizeRel) ;;
    *)
        if [ "${XC_PS4_ALLOW_DEBUG:-0}" != 1 ]; then
            echo "error: $BUILD_DIR is a '${BUILD_TYPE:-no build type}' build (-O0)." >&2
            echo "       Reconfigure with -DCMAKE_BUILD_TYPE=Release, or set XC_PS4_ALLOW_DEBUG=1 for a local test." >&2
            exit 1
        fi
        echo "warning: packaging an unoptimised '${BUILD_TYPE:-no build type}' build" >&2 ;;
esac
for _p in \
    "deps/libdatachannel/deps/libjuice:libjuice" \
    "deps/libdatachannel:libdatachannel" \
    "deps/libdatachannel:libdatachannel-dtls-recv"; do
    if ! git -C "$REPO_DIR/${_p%%:*}" apply --reverse --check "$REPO_DIR/ps4/patches/${_p##*:}.patch" 2>/dev/null; then
        echo "error: ps4/patches/${_p##*:}.patch is not applied to ${_p%%:*} (configure the PS4 build again)" >&2
        exit 1
    fi
done

STAGE_DIR="$BUILD_DIR/pkg_stage"
rm -rf -- "$STAGE_DIR" "$OUT_DIR"
mkdir -p "$STAGE_DIR/sce_sys" "$STAGE_DIR/sce_module" "$STAGE_DIR/assets" "$OUT_DIR"

echo "==> eboot.bin"
if [ -n "${XC_PS4_FSELF_AUTH_INFO:-}" ]; then
    "$TOOLS/create-fself" -in="$ELF" -out="$STAGE_DIR/temp.oelf" --eboot "$STAGE_DIR/eboot.bin" --paid "$FSELF_PAID" --authinfo "$XC_PS4_FSELF_AUTH_INFO"
else
    "$TOOLS/create-fself" -in="$ELF" -out="$STAGE_DIR/temp.oelf" --eboot "$STAGE_DIR/eboot.bin" --paid "$FSELF_PAID"
fi
rm -f "$STAGE_DIR/temp.oelf"

echo "==> verifying eboot.bin segment layout, PT_TLS, RELA/JMPREL, BSS and PROCPARAM"
python3 - "$STAGE_DIR/eboot.bin" "$ELF" <<'PY'
import struct, sys

path, elf_path = sys.argv[1], sys.argv[2]
d = open(path, "rb").read()
magic, ver, mode, end, attr, keyt, hdr_sz, meta_sz, file_sz, nseg, flags, pad = struct.unpack_from("<IBBBBIHHQHHI", d, 0)
if magic != 0x1D3D154F:
    sys.exit(f"error: {path}: unexpected SELF magic {magic:#x}")
elf_off = 0x20 + nseg * 32
if d[elf_off:elf_off + 4] != b"\x7fELF":
    sys.exit(f"error: {path}: missing embedded ELF header at {elf_off:#x}")
e_phoff = struct.unpack_from("<Q", d, elf_off + 32)[0]
e_phentsize, e_phnum = struct.unpack_from("<HH", d, elf_off + 54)

self_segs = []
for i in range(nseg):
    s_flags, s_off, s_filesz, s_memsz = struct.unpack_from("<QQQQ", d, 0x20 + i * 32)
    ph_idx = (s_flags >> 20) & 0xfff
    is_blocked = bool(s_flags & 0x800)
    self_segs.append((ph_idx, is_blocked, s_off, s_filesz, s_memsz))

LOAD_TYPES = {0x1: "PT_LOAD", 0x61000010: "PT_SCE_RELRO"}
phs = []
segs = []
for i in range(e_phnum):
    ph = struct.unpack_from("<IIQQQQQQ", d, elf_off + e_phoff + i * e_phentsize)
    p_type, p_flags, p_off, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = ph
    phs.append(ph)
    if p_type not in LOAD_TYPES:
        continue
    name = LOAD_TYPES[p_type]
    if p_vaddr % 0x4000 != 0 or p_off % 0x4000 != 0:
        sys.exit(f"error: {path}: ph[{i}] ({name}) not 16 KiB aligned (vaddr={p_vaddr:#x}, off={p_off:#x})")
    segs.append((p_vaddr, p_vaddr + p_memsz, i, name))
segs.sort()
for (s0, e0, i0, n0), (s1, e1, i1, n1) in zip(segs, segs[1:]):
    if e0 > s1:
        sys.exit(f"error: {path}: ph[{i0}] ({n0} {s0:#x}..{e0:#x}) overlaps ph[{i1}] ({n1} {s1:#x}..{e1:#x})")

def read_ph_bytes(target_idx):
    for ph_idx, is_blocked, s_off, s_filesz, _ in self_segs:
        if ph_idx == target_idx and is_blocked:
            return d[s_off:s_off + s_filesz]
    _, _, t_off, _, _, t_filesz, _, _ = phs[target_idx]
    for ph_idx, is_blocked, s_off, s_filesz, _ in self_segs:
        if not is_blocked or ph_idx >= len(phs):
            continue
        _, _, c_off, _, _, c_filesz, _, _ = phs[ph_idx]
        if c_off <= t_off and t_off + t_filesz <= c_off + c_filesz:
            rel = t_off - c_off
            return d[s_off + rel:s_off + rel + t_filesz]
    return None

rw_loads = [ph for ph in phs if ph[0] == 0x1 and (ph[1] & 2)]
if len(rw_loads) != 1:
    sys.exit(f"error: {path}: expected exactly 1 RW PT_LOAD segment, found {len(rw_loads)}")
rw = rw_loads[0]
rw_start, rw_file_end, rw_mem_end = rw[3], rw[3] + rw[5], rw[3] + rw[6]

rx_loads = [ph for ph in phs if ph[0] == 0x1 and (ph[1] & 1)]
if len(rx_loads) != 1:
    sys.exit(f"error: {path}: expected exactly 1 RX PT_LOAD segment, found {len(rx_loads)}")
rx = rx_loads[0]
rx_start, rx_file_end = rx[3], rx[3] + rx[5]

relro_list = [ph for ph in phs if ph[0] == 0x61000010]
if len(relro_list) != 1:
    sys.exit(f"error: {path}: expected exactly 1 PT_SCE_RELRO segment, found {len(relro_list)}")
relro_start, relro_end = relro_list[0][3], relro_list[0][3] + relro_list[0][6]
tls_list = [ph for ph in phs if ph[0] == 0x7]
procparam_list = [ph for ph in phs if ph[0] == 0x61000001]
ehframe_list = [i for i, ph in enumerate(phs) if ph[0] == 0x6474e550]

if not procparam_list:
    sys.exit(f"error: {path}: missing PT_SCE_PROCPARAM")
pp = procparam_list[0]
if not (rw_start <= pp[3] and pp[3] + pp[5] <= rw_file_end and pp[3] + pp[6] <= rw_mem_end):
    sys.exit(
        f"error: {path}: PT_SCE_PROCPARAM ({pp[3]:#x}..{pp[3]+pp[6]:#x}) not inside RW PT_LOAD "
        f"({rw_start:#x}..file {rw_file_end:#x} / mem {rw_mem_end:#x})"
    )

# Verify PT_GNU_EH_FRAME is inside RX PT_LOAD and has a valid .eh_frame_hdr table
if not ehframe_list:
    sys.exit(f"error: {path}: missing PT_GNU_EH_FRAME")
eh_idx = ehframe_list[0]
eh = phs[eh_idx]
if not (rx_start <= eh[3] and eh[3] + eh[5] <= rx_file_end) or eh[5] < 12:
    sys.exit(f"error: {path}: PT_GNU_EH_FRAME ({eh[3]:#x}..{eh[3]+eh[5]:#x}) invalid or outside RX PT_LOAD")
eh_bytes = read_ph_bytes(eh_idx)
if eh_bytes is None or len(eh_bytes) < 12:
    sys.exit(f"error: {path}: could not locate PT_GNU_EH_FRAME bytes in SELF")
eh_ver, eh_ptr_enc, eh_cnt_enc, eh_tbl_enc = struct.unpack_from("<BBBB", eh_bytes, 0)
_, eh_fde_cnt = struct.unpack_from("<ii", eh_bytes, 4)
if eh_ver != 1 or eh_fde_cnt <= 0 or (12 + eh_fde_cnt * 8) != eh[5]:
    sys.exit(
        f"error: {path}: corrupt PT_GNU_EH_FRAME (ver={eh_ver}, fde_cnt={eh_fde_cnt}, "
        f"expected_sz={12 + eh_fde_cnt * 8:#x}, actual_sz={eh[5]:#x})"
    )

# Parse input ELF section headers for e_shnum and .tdata/.data/.bss coverage checks
ed = open(elf_path, "rb").read()
if ed[:4] != b"\x7fELF":
    sys.exit(f"error: {elf_path}: invalid ELF header")
ee_shoff = struct.unpack_from("<Q", ed, 40)[0]
ee_shentsize, ee_shnum, ee_shstrndx = struct.unpack_from("<HHH", ed, 58)
if ee_shnum == 0 or ee_shnum >= 100:
    sys.exit(f"error: {elf_path}: excessive/invalid section count e_shnum={ee_shnum} (expected 1..99)")
shstr_off = struct.unpack_from("<Q", ed, ee_shoff + ee_shstrndx * ee_shentsize + 24)[0]
elf_secs = {}
for i in range(ee_shnum):
    sh_name, sh_type, sh_flags, sh_addr, sh_off, sh_size, _, _, sh_addralign, _ = struct.unpack_from(
        "<IIQQQQIIQQ", ed, ee_shoff + i * ee_shentsize
    )
    end = ed.find(b"\x00", shstr_off + sh_name)
    nm = ed[shstr_off + sh_name:end].decode("utf-8", "replace")
    elf_secs[nm] = (sh_addr, sh_size, sh_addralign)

for sec_name, check_file in ((".tdata", True), (".data", True), (".bss", False)):
    if sec_name not in elf_secs:
        continue
    s_addr, s_size, _ = elf_secs[sec_name]
    if s_size == 0:
        continue
    s_end = s_addr + s_size
    limit = rw_file_end if check_file else rw_mem_end
    kind = "filesz" if check_file else "memsz"
    if not (rw_start <= s_addr and s_end <= limit):
        sys.exit(
            f"error: {path}: input ELF {sec_name} ({s_addr:#x}..{s_end:#x}) exceeds RW PT_LOAD {kind} "
            f"({rw_start:#x}..{limit:#x})"
        )

# Verify PT_TLS alignment, placement inside RW PT_LOAD, non-overlap with PT_SCE_RELRO and RELA/JMPREL
if (".tdata" in elf_secs and elf_secs[".tdata"][1] > 0) or (".tbss" in elf_secs and elf_secs[".tbss"][1] > 0):
    if not tls_list:
        sys.exit(f"error: {path}: input ELF has TLS sections but eboot.bin has no PT_TLS")

rela_checked = 0
jmprel_checked = 0
if tls_list:
    tls = tls_list[0]
    tls_start, tls_file_end, tls_mem_end, tls_align = tls[3], tls[3] + tls[5], tls[3] + tls[6], tls[7]
    tdata_align = elf_secs[".tdata"][2] if ".tdata" in elf_secs else 0
    tbss_align = elf_secs[".tbss"][2] if ".tbss" in elf_secs else 0
    req_align = max(tls_align, 0x20, tdata_align, tbss_align)
    if tls_align < 0x20 or (tls_start % req_align) != 0:
        sys.exit(
            f"error: {path}: PT_TLS misaligned (vaddr={tls_start:#x}, p_align={tls_align:#x}, "
            f"req_align={req_align:#x})"
        )
    if not (rw_start <= tls_start and tls_file_end <= rw_file_end and tls_mem_end <= rw_mem_end):
        sys.exit(
            f"error: {path}: PT_TLS ({tls_start:#x}..file {tls_file_end:#x}/mem {tls_mem_end:#x}) "
            f"not inside RW PT_LOAD ({rw_start:#x}..file {rw_file_end:#x}/mem {rw_mem_end:#x})"
        )
    for relro in relro_list:
        r_start, r_end = relro[3], relro[3] + relro[6]
        if tls_start < r_end and tls_mem_end > r_start:
            sys.exit(
                f"error: {path}: PT_TLS ({tls_start:#x}..{tls_mem_end:#x}) overlaps PT_SCE_RELRO "
                f"({r_start:#x}..{r_end:#x})"
            )

    dyn_indices = [i for i, ph in enumerate(phs) if ph[0] == 0x2]
    dynlib_indices = [i for i, ph in enumerate(phs) if ph[0] == 0x61000000]
    if not dyn_indices or not dynlib_indices:
        sys.exit(f"error: {path}: missing PT_DYNAMIC or PT_SCE_DYNLIBDATA for relocation audit")
    dyn_bytes = read_ph_bytes(dyn_indices[0])
    dynlib_bytes = read_ph_bytes(dynlib_indices[0])
    if dyn_bytes is None or dynlib_bytes is None:
        sys.exit(f"error: {path}: could not locate PT_DYNAMIC/PT_SCE_DYNLIBDATA bytes in SELF")

    tags = {}
    for off in range(0, len(dyn_bytes) - 15, 16):
        d_tag, d_val = struct.unpack_from("<QQ", dyn_bytes, off)
        if d_tag == 0:
            break
        tags[d_tag] = d_val

    for label, off_tag, sz_tag in (
        ("DT_SCE_RELA", 0x6100002f, 0x61000031),
        ("DT_SCE_JMPREL", 0x61000029, 0x6100002d),
    ):
        if off_tag in tags and sz_tag in tags:
            t_off, t_sz = tags[off_tag], tags[sz_tag]
            if t_off + t_sz > len(dynlib_bytes):
                sys.exit(f"error: {path}: {label} ({t_off:#x}+{t_sz:#x}) out of PT_SCE_DYNLIBDATA bounds ({len(dynlib_bytes):#x})")
            cnt = t_sz // 24
            if label == "DT_SCE_RELA":
                rela_checked = cnt
            else:
                jmprel_checked = cnt
            for k in range(cnt):
                r_offset, r_info, _ = struct.unpack_from("<QQq", dynlib_bytes, t_off + k * 24)
                if r_offset < tls_mem_end and (r_offset + 8) > tls_start:
                    sys.exit(
                        f"error: {path}: {label}[{k}] r_offset={r_offset:#x} (type={r_info & 0xffffffff:#x}) "
                        f"overlaps PT_TLS ({tls_start:#x}..{tls_mem_end:#x})"
                    )
                in_relro = (relro_start <= r_offset and (r_offset + 8) <= relro_end)
                in_rw = (rw_start <= r_offset and (r_offset + 8) <= rw_file_end)
                if not (in_relro or in_rw):
                    sys.exit(
                        f"error: {path}: {label}[{k}] r_offset={r_offset:#x} (type={r_info & 0xffffffff:#x}) "
                        f"outside PT_SCE_RELRO ({relro_start:#x}..{relro_end:#x}) and RW PT_LOAD ({rw_start:#x}..{rw_file_end:#x})"
                    )

tls_msg = (
    f"PT_TLS={tls_list[0][3]:#x}..{tls_list[0][3]+tls_list[0][6]:#x} (align={tls_list[0][7]:#x})"
    if tls_list else "no PT_TLS"
)
bss_end = elf_secs[".bss"][0] + elf_secs[".bss"][1] if ".bss" in elf_secs else 0
print(
    f"    OK: {len(segs)} LOAD/RELRO 16 KiB aligned/disjoint; {tls_msg} inside RW PT_LOAD; "
    f"0/{rela_checked} RELA & 0/{jmprel_checked} JMPREL overlap; "
    f"RW mem_end={rw_mem_end:#x} >= .bss_end={bss_end:#x}; EH_FRAME={eh_fde_cnt} FDEs; PROCPARAM ok; e_shnum={ee_shnum}"
)
PY

echo "==> sce_sys"
cp "$REPO_DIR/ps4/sce_sys/icon0.png" "$STAGE_DIR/sce_sys/icon0.png"
if [ -f "$REPO_DIR/ps4/sce_sys/pic1.png" ]; then
    cp "$REPO_DIR/ps4/sce_sys/pic1.png" "$STAGE_DIR/sce_sys/pic1.png"
fi
if [ -f "$REPO_DIR/ps4/sce_sys/keystone" ]; then
    cp "$REPO_DIR/ps4/sce_sys/keystone" "$STAGE_DIR/sce_sys/keystone"
fi

if [ -f "$OO_PS4_TOOLCHAIN/samples/hello_world/sce_sys/about/right.sprx" ]; then
    mkdir -p "$STAGE_DIR/sce_sys/about"
    cp "$OO_PS4_TOOLCHAIN/samples/hello_world/sce_sys/about/right.sprx" "$STAGE_DIR/sce_sys/about/right.sprx"
fi

# OpenOrbis runtime requires stub modules in sce_module/ to satisfy system loader verification
for m in libc.prx libSceFios2.prx; do
    if [ -f "$REPO_DIR/ps4/sce_module/$m" ]; then
        cp "$REPO_DIR/ps4/sce_module/$m" "$STAGE_DIR/sce_module/$m"
    elif [ -f "$OO_PS4_TOOLCHAIN/samples/hello_world/sce_module/$m" ]; then
        cp "$OO_PS4_TOOLCHAIN/samples/hello_world/sce_module/$m" "$STAGE_DIR/sce_module/$m"
    fi
done

SFO="$STAGE_DIR/sce_sys/param.sfo"
"$TOOLS/PkgTool.Core" sfo_new "$SFO"
"$TOOLS/PkgTool.Core" sfo_setentry "$SFO" APP_TYPE --type Integer --maxsize 4 --value 1
"$TOOLS/PkgTool.Core" sfo_setentry "$SFO" APP_VER --type Utf8 --maxsize 8 --value "$VERSION"
"$TOOLS/PkgTool.Core" sfo_setentry "$SFO" ATTRIBUTE --type Integer --maxsize 4 --value 0
"$TOOLS/PkgTool.Core" sfo_setentry "$SFO" CATEGORY --type Utf8 --maxsize 4 --value 'gd'
"$TOOLS/PkgTool.Core" sfo_setentry "$SFO" CONTENT_ID --type Utf8 --maxsize 48 --value "$CONTENT_ID"
"$TOOLS/PkgTool.Core" sfo_setentry "$SFO" DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
"$TOOLS/PkgTool.Core" sfo_setentry "$SFO" SYSTEM_VER --type Integer --maxsize 4 --value 0
"$TOOLS/PkgTool.Core" sfo_setentry "$SFO" TITLE --type Utf8 --maxsize 128 --value "$TITLE"
"$TOOLS/PkgTool.Core" sfo_setentry "$SFO" TITLE_ID --type Utf8 --maxsize 12 --value "$TITLE_ID"
"$TOOLS/PkgTool.Core" sfo_setentry "$SFO" VERSION --type Utf8 --maxsize 8 --value "$VERSION"

echo "==> runtime assets"
cp -r "$REPO_DIR/assets/." "$STAGE_DIR/assets/"
rm -rf "$STAGE_DIR/assets/media_showcase"

mkdir -p "$STAGE_DIR/licenses"
cp "$REPO_DIR/LICENSE" "$STAGE_DIR/LICENSE"
cp "$REPO_DIR/THIRD_PARTY_NOTICES.md" "$STAGE_DIR/licenses/"
cp "$REPO_DIR/assets/fonts/OFL.txt" "$STAGE_DIR/licenses/Inter-OFL.txt"
cp "$REPO_DIR/deps/mbedtls/LICENSE" "$STAGE_DIR/licenses/mbedtls-LICENSE.txt"
cp "$REPO_DIR/deps/libdatachannel/LICENSE" "$STAGE_DIR/licenses/libdatachannel-MPL-2.0.txt"
cp "$REPO_DIR/deps/ffmpeg/COPYING.LGPLv2.1" "$STAGE_DIR/licenses/FFmpeg-LGPL-2.1.txt"
cp "$REPO_DIR/extern/stb/LICENSE" "$STAGE_DIR/licenses/stb-LICENSE.txt"
cp "$REPO_DIR/extern/nanosvg/LICENSE.txt" "$STAGE_DIR/licenses/nanosvg-LICENSE.txt"

# Development only: XC_INCLUDE_ACCOUNT=1 ships the account.json
if [[ ${XC_INCLUDE_ACCOUNT:-0} == 1 && -f "$REPO_DIR/build-host/data/account.json" ]]; then
    cp "$REPO_DIR/build-host/data/account.json" "$STAGE_DIR/account.json"
fi

echo "==> building PKG"
( cd "$STAGE_DIR" && \
  FILES="$(find . -type f ! -name '*.gp4' ! -name '*.pkg' ! -name '*.oelf' ! -name '*.elf' | sed 's#^\./##' | tr '\n' ' ')" && \
  "$TOOLS/create-gp4" -out pkg.gp4 --content-id="$CONTENT_ID" --files "$FILES" && \
  python3 "$REPO_DIR/tools/ps4/gp4_rootdir.py" pkg.gp4 . && \
  "$TOOLS/PkgTool.Core" pkg_build pkg.gp4 "$OUT_DIR" )

mv -f "$OUT_DIR/${CONTENT_ID}.pkg" "$OUT_DIR/PSBox Cloud Gaming - PS4.pkg"

echo
echo "Package generated in: $OUT_DIR"
ls -lh "$OUT_DIR"
