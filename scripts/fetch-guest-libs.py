#!/usr/bin/env python3
"""
fetch-guest-libs.py — ambil pustaka guest x86_64 (glibc ABI) untuk CK2 dari paket Ubuntu focal.

Hasil: app/src/main/assets/rootfs/lib/*.so*  (flat, symlink di-resolve jadi file biasa)
Dipakai box64 sebagai BOX64_LD_LIBRARY_PATH / LD_LIBRARY_PATH.

Kenapa focal (glibc 2.31): box64 v0.4.4 paling teruji dengan glibc 2.2x-2.3x; CK2 sendiri
dibangun untuk glibc >= 2.17.

Pakai: python3 scripts/fetch-guest-libs.py [--out DIR]
Butuh: curl, dpkg-deb (CI ubuntu) ATAU python3 + tar/xz (fallback sandbox Alpine).
"""
import argparse, gzip, hashlib, io, os, re, shutil, subprocess, sys, tarfile, urllib.request

MIRROR = "http://archive.ubuntu.com/ubuntu"
SUITE = "focal"
ARCH = "amd64"
COMPONENTS = ("main", "universe")

# Pustaka inti + X11 client + GL (placeholder mesa) + audio (placeholder)
PACKAGES = [
    # glibc
    "libc6", "libstdc++6", "libgcc-s1",
    # util
    "zlib1g", "libuuid1",
    # libtbb.so.2: depot CK2 menyertakan versi 32-bit (i386) — ck2 x86_64 butuh yang 64-bit
    "libtbb2",
    # X11 client
    "libx11-6", "libxcb1", "libxau6", "libxdmcp6", "libbsd0", "libmd0",
    "libxext6", "libxrender1", "libxfixes3", "libxrandr2", "libxinerama1",
    "libxcursor1", "libxxf86vm1", "libxi6", "libxtst6", "libxss1",
    "libxcomposite1", "libxdamage1", "libx11-xcb1",
    # GL (placeholder: nanti diganti gl4es)
    "libglu1-mesa", "libgl1", "libglx0", "libglvnd0", "libglx-mesa0", "libglapi-mesa",
    # audio (placeholder: nanti di-stub ke AAudio/OpenSL)
    "libasound2", "libpulse0", "libdbus-1-3", "libsystemd0", "libwrap0", "libasyncns0",
    "libsndfile1", "libflac8", "libvorbis0a", "libvorbisenc2", "libogg0", "libopus0", "libmpg123-0", "libmp3lame0", "liblzma5", "liblz4-1", "libgcrypt20", "libgpg-error0",
    # deps mesa glx (libGLX_mesa di-dlopen saat runtime)
    "libdrm2", "libxcb-glx0", "libxcb-dri2-0", "libxcb-dri3-0", "libxcb-present0",
    "libxcb-sync1", "libxshmfence1", "libexpat1",
]

# lib di subdir paket (mis. pulseaudio/libpulsecommon-13.99.so) yang tetap harus diambil
ALLOW_VERSIONED = ("libpulsecommon-",)

# Hanya nama SONAME yang dipakai loader: libX.so, libX.so.N, plus ld-linux.
# Buang duplikat berversi (libc-2.31.so, libstdc++.so.6.0.28), libnss_* lain, libthread_db, dll.
SONAME_RE = re.compile(r"^(ld-linux-x86-64\.so\.2|lib[a-zA-Z0-9_+.-]+\.so(\.\d+)?)$")
DROP = ("libpcprofile.so", "libmemusage.so", "libthread_db.so.1", "libBrokenLocale.so.1",
        "libnss_compat.so.2", "libnss_db.so.2", "libnss_hesiod.so.2", "libnss_nis.so.2",
        "libnss_nisplus.so.2", "libanl.so.1", "libnss_myhostname.so.2", "libnss_mdns.so.2")
KEEP_NSS = ("libnss_dns.so.2", "libnss_files.so.2")


def fetch(url, path):
    if os.path.exists(path) and os.path.getsize(path) > 0:
        return path
    os.makedirs(os.path.dirname(path), exist_ok=True)
    print(f"    unduh {url.rsplit('/', 1)[-1]}")
    for attempt in range(3):
        try:
            urllib.request.urlretrieve(url, path)
            return path
        except Exception as e:  # noqa
            print(f"      gagal ({e}), coba lagi…")
    raise SystemExit(f"gagal mengunduh {url}")


def load_index(cache, comp):
    p = os.path.join(cache, f"Packages-{SUITE}-{comp}-{ARCH}.gz")
    fetch(f"{MIRROR}/dists/{SUITE}/{comp}/binary-{ARCH}/Packages.gz", p)
    text = gzip.open(p, "rt", errors="replace").read()
    out = {}
    for stanza in text.split("\n\n"):
        d = {}
        for line in stanza.split("\n"):
            if ": " in line:
                k, v = line.split(": ", 1)
                d[k] = v.strip()
        if "Package" in d and d.get("Architecture") == ARCH:
            out[d["Package"]] = d
    return out


def extract_deb(deb, dest):
    os.makedirs(dest, exist_ok=True)
    if shutil.which("dpkg-deb"):
        subprocess.run(["dpkg-deb", "-x", deb, dest], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return
    # fallback: .deb = ar archive (debian-binary, control.tar.*, data.tar.*)
    data = open(deb, "rb").read()
    if not data.startswith(b"!<arch>\n"):
        raise SystemExit(f"{deb}: bukan ar archive")
    pos = 8
    while pos + 60 <= len(data):
        name = data[pos:pos + 16].decode().strip()
        size = int(data[pos + 48:pos + 58].decode().strip())
        body = data[pos + 60:pos + 60 + size]
        pos += 60 + size + (size & 1)
        if name.startswith("data.tar"):
            mode = "r:zst" if name.endswith(".zst") else "r:*"
            with tarfile.open(fileobj=io.BytesIO(body), mode=mode) as tf:
                tf.extractall(dest)
            return
    raise SystemExit(f"{deb}: data.tar tidak ditemukan")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="app/src/main/assets/rootfs/lib")
    ap.add_argument("--cache", default=".deps-cache/guest-libs")
    args = ap.parse_args()

    os.makedirs(args.cache, exist_ok=True)
    index = {}
    for comp in COMPONENTS:
        index.update(load_index(args.cache, comp))

    os.makedirs(args.out, exist_ok=True)
    total = 0
    for pkg in PACKAGES:
        if pkg not in index:
            raise SystemExit(f"paket tidak ada di indeks: {pkg}")
        fn = index[pkg]["Filename"]
        deb = fetch(f"{MIRROR}/{fn}", os.path.join(args.cache, os.path.basename(fn)))
        ex = os.path.join(args.cache, "x", pkg)
        if not os.path.isdir(ex):
            extract_deb(deb, ex)
        # ambil lib/x86_64-linux-gnu/* (dan ld-linux dari /usr/lib64, /lib64) + subdir lib (pulseaudio)
        for base in ("lib/x86_64-linux-gnu", "usr/lib/x86_64-linux-gnu", "lib/x86_64-linux-gnu/pulseaudio",
                     "lib64", "usr/lib64", "usr/lib/x86_64-linux-gnu/pulseaudio"):
            d = os.path.join(ex, base)
            if not os.path.isdir(d):
                continue
            for f in sorted(os.listdir(d)):
                if ".so" not in f:
                    continue
                src = os.path.join(d, f)
                if not os.path.exists(src):
                    continue
                real = os.path.realpath(src)
                if not os.path.isfile(real):
                    continue
                if base in ("lib64", "usr/lib64") and not f.startswith("ld-linux"):
                    continue
                if not f.startswith(ALLOW_VERSIONED) and (not SONAME_RE.match(f) or re.search(r"-\d+(\.\d+)*\.so$", f)):
                    continue   # buang duplikat berversi (libc-2.31.so, libBrokenLocale-2.31.so)
                if f in ("libSegFault.so",):
                    continue
                if f in DROP or (f.startswith("libnss_") and f not in KEEP_NSS):
                    continue
                dst = os.path.join(args.out, f)
                if os.path.exists(dst):
                    continue
                shutil.copyfile(real, dst)
                total += os.path.getsize(dst)
    # buang libs yang tidak perlu (libnss, gconv dsb sudah tersaring)
    files = sorted(os.listdir(args.out))
    size = sum(os.path.getsize(os.path.join(args.out, f)) for f in files)
    print(f"==> {len(files)} berkas, {size/1048576:.2f} MiB di {args.out}")
    for f in files:
        print(f"    {f}")


if __name__ == "__main__":
    main()
