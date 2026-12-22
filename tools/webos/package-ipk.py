#!/usr/bin/env python3
"""Pure-Python LG webOS .ipk packager (ar + debian-binary + control.tar.gz + data.tar.gz)."""

import io
import os
import sys
import tarfile
import time


def _ar_entry(name: str, data: bytes, mtime: int) -> bytes:
    header = (
        f"{name:<16}"
        f"{mtime:<12}"
        f"{0:<6}"
        f"{0:<6}"
        f"{'100644':<8}"
        f"{len(data):<10}"
        "`\n"
    ).encode("ascii")
    assert len(header) == 60, f"bad ar header len {len(header)}"
    pad = b"\n" if (len(data) % 2 == 1) else b""
    return header + data + pad


def _add_tree(tar: tarfile.TarFile, src_dir: str, arc_prefix: str, mtime: int) -> None:
    for root, dirs, files in os.walk(src_dir):
        dirs.sort()
        files.sort()
        rel_root = os.path.relpath(root, src_dir)
        arc_dir = arc_prefix if rel_root == "." else f"{arc_prefix}/{rel_root}"
        di = tarfile.TarInfo(arc_dir)
        di.type = tarfile.DIRTYPE
        di.mode = 0o777 if rel_root == "data" or rel_root.startswith("data/") else 0o775
        di.uid = 0
        di.gid = 5000
        di.uname = "root"
        di.gname = ""
        di.mtime = mtime
        tar.addfile(di)
        for fname in files:
            fpath = os.path.join(root, fname)
            arc_path = f"{arc_dir}/{fname}"
            st = os.stat(fpath)
            ti = tarfile.TarInfo(arc_path)
            ti.size = st.st_size
            ti.mode = 0o775 if (st.st_mode & 0o111) else 0o664
            ti.uid = 0
            ti.gid = 5000
            ti.uname = "root"
            ti.gname = ""
            ti.mtime = mtime
            with open(fpath, "rb") as fh:
                tar.addfile(ti, fh)


def build_ipk(app_dir: str, app_id: str, version: str, arch: str, out_path: str) -> None:
    mtime = int(time.time())
    debian_binary = b"2.0\n"

    # Calculate installed size in KiB
    total_bytes = 0
    for root, _, files in os.walk(app_dir):
        for fname in files:
            total_bytes += os.path.getsize(os.path.join(root, fname))
    installed_kb = max(1, (total_bytes + 1023) // 1024)

    control_txt = (
        f"Package: {app_id}\n"
        f"Version: {version}\n"
        "Section: misc\n"
        "Priority: optional\n"
        f"Architecture: {arch}\n"
        f"Installed-Size: {installed_kb}\n"
        "Maintainer: RafaelNGP <rafaelferreira.dev3@gmail.com>\n"
        "Description: PSBox Cloud Gaming & Loft for LG webOS\n"
        f"webOS-Package-Format-Version: 2\n"
        "webOS-Packager-Version: 1.0.0\n"
    ).encode("utf-8")

    ctrl_buf = io.BytesIO()
    with tarfile.open(fileobj=ctrl_buf, mode="w:gz", format=tarfile.USTAR_FORMAT) as tar:
        ci = tarfile.TarInfo("./control")
        ci.size = len(control_txt)
        ci.mode = 0o644
        ci.uid = ci.gid = 0
        ci.uname = ci.gname = "root"
        ci.mtime = mtime
        tar.addfile(ci, io.BytesIO(control_txt))
    control_tgz = ctrl_buf.getvalue()

    data_buf = io.BytesIO()
    with tarfile.open(fileobj=data_buf, mode="w:gz", format=tarfile.USTAR_FORMAT) as tar:
        for prefix in ("./usr", "./usr/palm", "./usr/palm/applications"):
            di = tarfile.TarInfo(prefix)
            di.type = tarfile.DIRTYPE
            di.mode = 0o755
            di.uid = di.gid = 0
            di.uname = di.gname = "root"
            di.mtime = mtime
            tar.addfile(di)
        _add_tree(tar, app_dir, f"./usr/palm/applications/{app_id}", mtime)
    data_tgz = data_buf.getvalue()

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as out:
        out.write(b"!<arch>\n")
        out.write(_ar_entry("debian-binary", debian_binary, mtime))
        out.write(_ar_entry("control.tar.gz", control_tgz, mtime))
        out.write(_ar_entry("data.tar.gz", data_tgz, mtime))

    print(f"IPK written: {out_path} ({os.path.getsize(out_path) / (1024*1024):.1f} MiB, installed {installed_kb / 1024:.1f} MiB)")


def main() -> int:
    if len(sys.argv) != 5:
        print("usage: package-ipk.py <app_dir> <app_id> <version> <out.ipk>", file=sys.stderr)
        return 2
    build_ipk(sys.argv[1], sys.argv[2], sys.argv[3], "arm", sys.argv[4])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
