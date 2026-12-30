#!/usr/bin/env python3
"""
Split Buildroot target packages into individual opkg .ipk files with
automatic ELF DT_NEEDED -> opkg Depends resolution.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

# Packages already shipped by bcm7429-os or handled by packages/<name>/pkg.sh
SKIP_BR_PREFIXES = (
    "host-",
    "skeleton",
    "toolchain",
)
SKIP_BR_EXACT = {
    "busybox",
    "initscripts",
    "ifupdown-scripts",
    "urandom-scripts",
    "makedevs",
    "mkpasswd",
    "libzlib",
    "zlib",
    "xz",
    "zstd",
    "libopenssl",
    "openssl",
    "ca-certificates",
    "libcurl",
    "libarchive",
    "opkg",
    "e2fsprogs",
    "openssh",
    "ncurses",
    "pcre2",
    "libffi",
    "expat",
    "libxml2",
    "alsa-lib",
    "bzip2",
    "sqlite",
}

# Shared libraries provided by bcm7429-core / base OS / CLI packages
BASE_SONAME_TO_PKG = {
    "libc.so.6": "bcm7429-core",
    "libm.so.6": "bcm7429-core",
    "libdl.so.2": "bcm7429-core",
    "libpthread.so.0": "bcm7429-core",
    "librt.so.1": "bcm7429-core",
    "libutil.so.1": "bcm7429-core",
    "libcrypt.so.1": "bcm7429-core",
    "libresolv.so.2": "bcm7429-core",
    "libgcc_s.so.1": "bcm7429-core",
    "libstdc++.so.6": "bcm7429-core",
    "libatomic.so.1": "bcm7429-core",
    "ld.so.1": "bcm7429-core",
    "libz.so.1": "zlib",
    "liblzma.so.5": "xz",
    "libzstd.so.1": "zstd",
    "libssl.so.3": "openssl",
    "libcrypto.so.3": "openssl",
    "libncursesw.so.6": "ncurses",
    "libncurses.so.6": "ncurses",
    "libtinfow.so.6": "ncurses",
    "libtinfo.so.6": "ncurses",
    "libpcre2-8.so.0": "pcre2",
    "libpcre2-16.so.0": "pcre2",
    "libpcre2-32.so.0": "pcre2",
    "libffi.so.8": "libffi",
    "libexpat.so.1": "expat",
    "libxml2.so.16": "libxml2",
    "libasound.so.2": "alsa-lib",
    "libbz2.so.1.0": "bzip2",
    "libbz2.so.1": "bzip2",
    "libsqlite3.so.0": "sqlite3",
}

GUI_APPS = {
    "openbox",
    "fluxbox",
    "xterm",
    "fonts-dejavu",
    "pcmanfm",
    "feh",
    "mupdf",
    "alsamixergui",
    "adwaita-icon-theme",
    "hicolor-icon-theme",
    "shared-mime-info",
}

MEDIA_PKGS = {
    "vlc",
}

SYSTEM_PKGS = {
    "dbus",
    "eudev",
    "kmod",
    "mcookie",
    "util-linux",
}

XORG_EXACT = {
    "xorg",
    "xorg-server",
    "libice",
    "libsm",
    "libfontenc",
    "xcb-proto",
    "xinit",
    "xauth",
    "xkbcomp",
    "xkeyboard-config",
    "xrandr",
    "xrdb",
    "xsetroot",
    "xmodmap",
    "encodings",
    "font-alias",
    "font-cursor-misc",
    "font-misc-misc",
}


LIBS_EXACT = {
    "at-spi2-core",
    "cairo",
    "expat",
    "fltk",
    "fontconfig",
    "freetype",
    "gdk-pixbuf",
    "gumbo-parser",
    "harfbuzz",
    "imlib2",
    "jbig2dec",
    "jpeg",
    "jpeg-turbo",
    "lcms2",
    "libxml2",
    "menu-cache",
    "mesa3d",
    "mtdev",
    "openjpeg",
    "pango",
    "pixman",
    "qt5base",
    "qt5svg",
    "qt5x11extras",
    "util-linux-libs",
}


def classify_group(opkg_name: str, br_name: str) -> str:
    """Route Buildroot split packages into simple feed groups (gui/xorg, gui, media, libs, system, other)."""
    if opkg_name in GUI_APPS:
        return "gui"
    if opkg_name in MEDIA_PKGS:
        return "media"
    if opkg_name in SYSTEM_PKGS:
        return "system"
    if opkg_name in LIBS_EXACT:
        return "libs"
    if (
        opkg_name in XORG_EXACT
        or opkg_name.startswith(("libx", "xf86-", "xorg-", "xcb-"))
        or br_name.startswith(("xlib_", "xapp_", "xdriver_", "xserver_", "xfont_", "xdata_", "xutil_", "xproto_", "xcb-"))
    ):
        return "gui/xorg"
    if opkg_name.startswith("lib"):
        return "libs"
    return "other"


def normalize_pkg_name(br_name: str) -> str:
    """Convert Buildroot x11r7/media names to clean Arch/Debian-style opkg names."""
    name = br_name
    for prefix in (
        "xlib_",
        "xapp_",
        "xdriver_",
        "xserver_",
        "xfont_",
        "xdata_",
        "xutil_",
        "xproto_",
    ):
        if name.startswith(prefix):
            name = name[len(prefix):]
            break
    if name == "dejavu":
        return "fonts-dejavu"
    if name == "ffmpeg":
        # Side-by-side FFmpeg 6 runtime libs for VLC (avoids clashing with standalone ffmpeg 7.x)
        return "libffmpeg6"
    return name.lower().replace("_", "-")


def parse_files_list(list_path: Path, br_name: str) -> list[str]:
    prefix = f"{br_name},."
    files: list[str] = []
    with list_path.open("r", encoding="utf-8", errors="replace") as fh:
        for line in fh:
            line = line.rstrip("\n")
            if line.startswith(prefix):
                rel = line[len(prefix):]
                if rel.startswith("/"):
                    files.append(rel)
    return sorted(set(files))


def is_elf(path: Path) -> bool:
    if path.is_symlink() or not path.is_file():
        return False
    try:
        with path.open("rb") as fh:
            return fh.read(4) == b"\x7fELF"
    except OSError:
        return False


def get_elf_needed_and_soname(path: Path, readelf: str) -> tuple[list[str], str | None]:
    needed: list[str] = []
    soname: str | None = None
    try:
        out = subprocess.check_output(
            [readelf, "-d", str(path)],
            stderr=subprocess.DEVNULL,
            text=True,
        )
    except subprocess.CalledProcessError:
        return needed, soname
    for line in out.splitlines():
        m_need = re.search(r"\(NEEDED\)\s+Shared library:\s+\[([^\]]+)\]", line)
        if m_need:
            needed.append(m_need.group(1))
        m_so = re.search(r"\(SONAME\)\s+Library soname:\s+\[([^\]]+)\]", line)
        if m_so:
            soname = m_so.group(1)
    return needed, soname


def copy_entry(src: Path, dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.exists() or dst.is_symlink():
        if dst.is_dir() and not dst.is_symlink():
            return
        dst.unlink()
    if src.is_symlink():
        os.symlink(os.readlink(src), dst)
    elif src.is_file():
        shutil.copy2(src, dst)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--br-out", required=True, type=Path)
    ap.add_argument("--feed-dir", required=True, type=Path)
    ap.add_argument("--extra-fbdev-conf", type=Path)
    ap.add_argument("--arch", default="mips32el")
    ap.add_argument("--readelf", default="mipsel-linux-readelf")
    ap.add_argument("--strip", default="mipsel-linux-strip")
    args = ap.parse_args()

    build_dir = args.br_out / "build"
    target_dir = args.br_out / "target"
    args.feed_dir.mkdir(parents=True, exist_ok=True)

    # 1. Discover all non-base Buildroot target packages
    packages: dict[str, dict] = {}
    for list_file in sorted(build_dir.glob("*/.files-list.txt")):
        dir_name = list_file.parent.name
        if any(dir_name.startswith(p) for p in SKIP_BR_PREFIXES):
            continue
        # Extract exact Buildroot package name from first line of .files-list.txt
        br_name = None
        with list_file.open("r", encoding="utf-8", errors="replace") as fh:
            for line in fh:
                if "," in line:
                    br_name = line.split(",", 1)[0]
                    break
        if not br_name or br_name in SKIP_BR_EXACT:
            continue
        if any(br_name.startswith(p) for p in SKIP_BR_PREFIXES):
            continue

        version = dir_name[len(br_name) + 1:] if dir_name.startswith(br_name + "-") else "1.0"
        # opkg versions must start with a digit
        if not version or not version[0].isdigit():
            version = f"0.{version}"
        version = re.sub(r"[^0-9A-Za-z.+~:-]", ".", version)

        files = parse_files_list(list_file, br_name)
        # Keep only versioned lib*.so.* from Buildroot's FFmpeg 6 so libffmpeg6
        # coexists cleanly alongside standalone ffmpeg 7.x with zero file overlap.
        if br_name == "ffmpeg":
            files = [f for f in files if re.match(r"^/usr/lib/lib[^/]+\.so\.\d+", f)]
        existing_files = [
            f for f in files
            if (target_dir / f.lstrip("/")).exists() or (target_dir / f.lstrip("/")).is_symlink()
        ]
        if not existing_files:
            continue

        opkg_name = normalize_pkg_name(br_name)
        packages[opkg_name] = {
            "br_name": br_name,
            "version": version,
            "files": existing_files,
            "needed": set(),
            "conffiles": [],
        }

    # Capture cache files created during Buildroot TARGET_FINALIZE_HOOKS
    # (generated after per-package .files-list.txt manifests are written)
    FINALIZE_FILES = {
        "libglib2": ["/usr/share/glib-2.0/schemas/gschemas.compiled"],
        "gdk-pixbuf": ["/usr/lib/gdk-pixbuf-2.0/2.10.0/loaders.cache"],
        "adwaita-icon-theme": ["/usr/share/icons/Adwaita/icon-theme.cache"],
        "hicolor-icon-theme": ["/usr/share/icons/hicolor/icon-theme.cache"],
    }
    for pkg_name, extra_paths in FINALIZE_FILES.items():
        if pkg_name not in packages:
            continue
        for rel in extra_paths:
            if (target_dir / rel.lstrip("/")).exists() and rel not in packages[pkg_name]["files"]:
                packages[pkg_name]["files"].append(rel)

    # Deduplicate overlapping files between Buildroot packages (e.g. libfm-extra vs libfm
    # both install /usr/lib/libfm-extra.so.4* from the same upstream tarball).
    # Prefer the more specific / standalone library package (e.g. libfm-extra before libfm).
    seen_files: dict[str, str] = {}
    dedup_order = sorted(
        packages.keys(),
        key=lambda k: (0 if k == "libfm-extra" else 1, k),
    )
    for opkg_name in dedup_order:
        kept: list[str] = []
        for rel in packages[opkg_name]["files"]:
            p = target_dir / rel.lstrip("/")
            if p.is_dir() and not p.is_symlink():
                kept.append(rel)
                continue
            prev_owner = seen_files.get(rel)
            if prev_owner is not None:
                print(f">>> Deduplicating {rel}: keeping in {prev_owner}, skipping in {opkg_name}")
                continue
            seen_files[rel] = opkg_name
            kept.append(rel)
        packages[opkg_name]["files"] = kept

    # 2. Build SONAME -> opkg package ownership map & collect DT_NEEDED
    soname_map = dict(BASE_SONAME_TO_PKG)
    for opkg_name, info in packages.items():
        for rel in info["files"]:
            p = target_dir / rel.lstrip("/")
            base = p.name
            if ".so" in base:
                soname_map.setdefault(base, opkg_name)
            if is_elf(p):
                needed, soname = get_elf_needed_and_soname(p, args.readelf)
                if soname:
                    soname_map[soname] = opkg_name
                info["needed"].update(needed)

    # Extra runtime (non-ELF) dependencies for X.Org / GTK3 / Qt5 / VLC usability
    EXTRA_RUNTIME_DEPS = {
        "xorg-server": ["xkbcomp", "xkeyboard-config"],
        "xinit": ["xorg-server", "xauth"],
        "xf86-video-fbdev": ["xorg-server"],
        "xf86-input-evdev": ["xorg-server", "eudev"],
        "openbox": ["fonts-dejavu"],
        "fluxbox": ["fonts-dejavu", "xmodmap"],
        "xterm": ["fonts-dejavu", "ncurses"],
        "mupdf": ["fonts-dejavu"],
        "alsamixergui": ["alsa-lib", "fonts-dejavu"],
        "libgtk3": ["hicolor-icon-theme", "shared-mime-info", "gdk-pixbuf", "fonts-dejavu"],
        "pcmanfm": ["adwaita-icon-theme", "hicolor-icon-theme", "shared-mime-info", "fonts-dejavu", "dbus"],
        "qt5base": ["fonts-dejavu", "xkeyboard-config"],
        "vlc": ["fonts-dejavu", "alsa-lib", "qt5base", "qt5svg", "dbus"],
    }
    STANDALONE_EXTRA_PKGS = {"ncurses", "alsa-lib", "bzip2", "sqlite3"}

    POSTINST_SCRIPTS = {
        "dbus": (
            "#!/bin/sh\n"
            "set -e\n"
            "grep -q '^dbus:' /etc/group || echo 'dbus:x:81:' >> /etc/group\n"
            "grep -q '^dbus:' /etc/passwd || echo 'dbus:x:81:81:DBus messagebus user:/run/dbus:/bin/false' >> /etc/passwd\n"
            "mkdir -p /run/dbus /tmp/dbus\n"
            "chown 81:81 /run/dbus /tmp/dbus 2>/dev/null || true\n"
            "[ -f /usr/libexec/dbus-daemon-launch-helper ] && "
            "chown 0:81 /usr/libexec/dbus-daemon-launch-helper && "
            "chmod 4750 /usr/libexec/dbus-daemon-launch-helper 2>/dev/null || true\n"
        ),
        "vlc": (
            "#!/bin/sh\n"
            "[ -x /usr/lib/vlc/vlc-cache-gen ] && /usr/lib/vlc/vlc-cache-gen /usr/lib/vlc/plugins 2>/dev/null || true\n"
        ),
    }

    # 3. Pack each individual package as its own .ipk
    packed: list[str] = []
    for opkg_name, info in sorted(packages.items()):
        deps = {"bcm7429-core"}
        for lib in info["needed"]:
            owner = soname_map.get(lib)
            if owner and owner != opkg_name:
                deps.add(owner)
        for extra in EXTRA_RUNTIME_DEPS.get(opkg_name, []):
            if extra in packages or extra in STANDALONE_EXTRA_PKGS:
                deps.add(extra)

        with tempfile.TemporaryDirectory(prefix=f"ipk-{opkg_name}-") as tmp:
            pkgdir = Path(tmp) / "pkg"
            pkgdir.mkdir()
            for rel in info["files"]:
                src = target_dir / rel.lstrip("/")
                dst = pkgdir / rel.lstrip("/")
                if src.is_dir() and not src.is_symlink():
                    dst.mkdir(parents=True, exist_ok=True)
                else:
                    copy_entry(src, dst)
                    if is_elf(dst):
                        subprocess.run(
                            [args.strip, "--strip-unneeded", str(dst)],
                            stderr=subprocess.DEVNULL,
                            check=False,
                        )

            # Inject BCM7429 fbdev xorg.conf.d drop-in into xf86-video-fbdev
            if opkg_name == "xf86-video-fbdev" and args.extra_fbdev_conf and args.extra_fbdev_conf.is_file():
                conf_dst = pkgdir / "etc/X11/xorg.conf.d/10-bcm7429-fbdev.conf"
                conf_dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(args.extra_fbdev_conf, conf_dst)
                info["conffiles"].append("/etc/X11/xorg.conf.d/10-bcm7429-fbdev.conf")

            ctrl_dir = pkgdir / "CONTROL"
            ctrl_dir.mkdir()
            group = classify_group(opkg_name, info["br_name"])
            section = {"media": "media", "libs": "libs", "system": "system"}.get(group, "x11")
            full_ver = f"{info['version']}-1"
            (ctrl_dir / "control").write_text(
                f"Package: {opkg_name}\n"
                f"Version: {full_ver}\n"
                f"Architecture: {args.arch}\n"
                f"Section: {section}\n"
                f"Priority: optional\n"
                f"Maintainer: BCM7429 Linux <https://github.com/lehuymanhtan/bcm7429-packages>\n"
                f"Depends: {', '.join(sorted(deps))}\n"
                f"Description: {opkg_name} (split X11/desktop package for BCM7429)\n",
                encoding="utf-8",
            )
            if info["conffiles"]:
                (ctrl_dir / "conffiles").write_text(
                    "\n".join(info["conffiles"]) + "\n", encoding="utf-8"
                )
            if opkg_name in POSTINST_SCRIPTS:
                postinst_path = ctrl_dir / "postinst"
                postinst_path.write_text(POSTINST_SCRIPTS[opkg_name], encoding="utf-8")
                postinst_path.chmod(0o755)

            pkg_out_dir = args.feed_dir / group / opkg_name
            pkg_out_dir.mkdir(parents=True, exist_ok=True)
            same_ver = pkg_out_dir / f"{opkg_name}_{full_ver}_{args.arch}.ipk"
            if same_ver.exists():
                same_ver.unlink()
            subprocess.run(
                ["opkg-build", "-o", "0", "-g", "0", str(pkgdir), str(pkg_out_dir)],
                check=True,
            )
            packed.append(opkg_name)

    # 4. Pack Arch-style `xorg` meta-package pulling the working X11 stack
    meta_deps = [
        p for p in (
            "xorg-server",
            "xf86-video-fbdev",
            "xf86-input-evdev",
            "eudev",
            "xinit",
            "xauth",
            "xrandr",
            "xrdb",
            "xsetroot",
            "xkbcomp",
            "xkeyboard-config",
            "fonts-dejavu",
        )
        if p in packages
    ]
    with tempfile.TemporaryDirectory(prefix="ipk-xorg-meta-") as tmp:
        pkgdir = Path(tmp) / "pkg"
        ctrl_dir = pkgdir / "CONTROL"
        ctrl_dir.mkdir(parents=True)
        (ctrl_dir / "control").write_text(
            f"Package: xorg\n"
            f"Version: 1.0-1\n"
            f"Architecture: all\n"
            f"Section: x11\n"
            f"Priority: optional\n"
            f"Maintainer: BCM7429 Linux <https://github.com/lehuymanhtan/bcm7429-packages>\n"
            f"Depends: {', '.join(meta_deps)}\n"
            f"Description: Meta-package for modular X.Org X11 display stack on BCM7429\n",
            encoding="utf-8",
        )
        xorg_meta_dir = args.feed_dir / "gui/xorg/xorg"
        xorg_meta_dir.mkdir(parents=True, exist_ok=True)
        same_ver = xorg_meta_dir / "xorg_1.0-1_all.ipk"
        if same_ver.exists():
            same_ver.unlink()
        subprocess.run(
            ["opkg-build", "-o", "0", "-g", "0", str(pkgdir), str(xorg_meta_dir)],
            check=True,
        )

    # 5. Pack `bcm7429-desktop` full X11 desktop bundle (Fluxbox + PCManFM + apps, no web browser)
    desktop_deps = ["xorg"] + [
        p for p in (
            "fluxbox",
            "openbox",
            "pcmanfm",
            "xterm",
            "feh",
            "mupdf",
            "alsamixergui",
            "vlc",
            "dbus",
            "adwaita-icon-theme",
            "hicolor-icon-theme",
            "shared-mime-info",
            "fonts-dejavu",
        )
        if p in packages
    ] + ["alsa-utils"]
    with tempfile.TemporaryDirectory(prefix="ipk-bcm7429-desktop-") as tmp:
        pkgdir = Path(tmp) / "pkg"
        (pkgdir / "etc/X11/fluxbox").mkdir(parents=True)
        (pkgdir / "etc/init.d").mkdir(parents=True)
        (pkgdir / "usr/bin").mkdir(parents=True)

        xinitrc = pkgdir / "etc/X11/bcm7429-xinitrc"
        xinitrc.write_text(
            "#!/bin/sh\n"
            "# Default BCM7429 X11 Desktop session (Fluxbox + PCManFM desktop + D-Bus)\n"
            "xsetroot -solid '#1e2430' 2>/dev/null || true\n"
            "mkdir -p \"$HOME/.fluxbox\"\n"
            "if [ ! -f \"$HOME/.fluxbox/menu\" ] && [ -f /etc/X11/fluxbox/bcm7429-menu ]; then\n"
            "    cp /etc/X11/fluxbox/bcm7429-menu \"$HOME/.fluxbox/menu\"\n"
            "fi\n"
            "if command -v dbus-run-session >/dev/null 2>&1; then\n"
            "    exec dbus-run-session -- sh -c 'pcmanfm --desktop & exec startfluxbox'\n"
            "fi\n"
            "pcmanfm --desktop &\n"
            "exec startfluxbox\n",
            encoding="utf-8",
        )
        xinitrc.chmod(0o755)

        fb_menu = pkgdir / "etc/X11/fluxbox/bcm7429-menu"
        fb_menu.write_text(
            "[begin] (BCM7429 Desktop)\n"
            "  [exec] (Terminal) {xterm -fa 'DejaVu Sans Mono' -fs 11}\n"
            "  [exec] (File Manager) {pcmanfm}\n"
            "  [exec] (VLC Media Player) {vlc -V xcb_x11}\n"
            "  [exec] (Audio Mixer) {alsamixergui}\n"
            "  [exec] (Image Viewer) {feh}\n"
            "  [exec] (PDF Viewer) {mupdf-x11}\n"
            "  [separator]\n"
            "  [exec] (Top / System) {xterm -fa 'DejaVu Sans Mono' -fs 11 -e top}\n"
            "  [submenu] (Window Manager)\n"
            "    [workspaces] (Workspaces)\n"
            "    [reconfig] (Reload Config)\n"
            "    [restart] (Restart Fluxbox)\n"
            "    [exit] (Exit X11)\n"
            "  [end]\n"
            "  [separator]\n"
            "  [exec] (Reboot Box) {reboot}\n"
            "  [exec] (Power Off) {poweroff}\n"
            "[end]\n",
            encoding="utf-8",
        )

        launcher = pkgdir / "usr/bin/bcm7429-desktop"
        launcher.write_text(
            "#!/bin/sh\n"
            "exec startx /etc/X11/bcm7429-xinitrc \"$@\"\n",
            encoding="utf-8",
        )
        launcher.chmod(0o755)

        init_script = pkgdir / "etc/init.d/S90desktop"
        init_script.write_text(
            "#!/bin/sh\n"
            "# Optional X11 desktop auto-start: `touch /etc/bcm7429-desktop.autostart` to enable at boot\n"
            "case \"$1\" in\n"
            "  start)\n"
            "    if [ \"$2\" = \"--force\" ] || [ -f /etc/bcm7429-desktop.autostart ]; then\n"
            "      echo \"Starting BCM7429 X11 Desktop...\"\n"
            "      HOME=/root /usr/bin/bcm7429-desktop >/var/log/xorg-desktop.log 2>&1 &\n"
            "    fi\n"
            "    ;;\n"
            "  stop)\n"
            "    echo \"Stopping BCM7429 X11 Desktop...\"\n"
            "    killall Xorg startfluxbox openbox 2>/dev/null || true\n"
            "    ;;\n"
            "  restart)\n"
            "    \"$0\" stop\n"
            "    sleep 1\n"
            "    \"$0\" start --force\n"
            "    ;;\n"
            "  *)\n"
            "    echo \"Usage: $0 {start [--force]|stop|restart}\"\n"
            "    exit 1\n"
            "    ;;\n"
            "esac\n",
            encoding="utf-8",
        )
        init_script.chmod(0o755)

        ctrl_dir = pkgdir / "CONTROL"
        ctrl_dir.mkdir(parents=True)
        (ctrl_dir / "control").write_text(
            f"Package: bcm7429-desktop\n"
            f"Version: 1.0-1\n"
            f"Architecture: all\n"
            f"Section: x11\n"
            f"Priority: optional\n"
            f"Maintainer: BCM7429 Linux <https://github.com/lehuymanhtan/bcm7429-packages>\n"
            f"Depends: {', '.join(desktop_deps)}\n"
            f"Description: Full lightweight X11 desktop bundle for BCM7429 (Fluxbox + PCManFM + VLC + Feh + MuPDF + AlsaMixerGUI)\n",
            encoding="utf-8",
        )
        (ctrl_dir / "conffiles").write_text(
            "/etc/X11/bcm7429-xinitrc\n"
            "/etc/X11/fluxbox/bcm7429-menu\n",
            encoding="utf-8",
        )
        postinst = ctrl_dir / "postinst"
        postinst.write_text(
            "#!/bin/sh\n"
            "if [ ! -f /root/.xinitrc ] && [ -f /etc/X11/bcm7429-xinitrc ]; then\n"
            "    cp /etc/X11/bcm7429-xinitrc /root/.xinitrc\n"
            "    chmod 0755 /root/.xinitrc\n"
            "fi\n",
            encoding="utf-8",
        )
        postinst.chmod(0o755)

        desktop_meta_dir = args.feed_dir / "gui/bcm7429-desktop"
        desktop_meta_dir.mkdir(parents=True, exist_ok=True)
        same_ver = desktop_meta_dir / "bcm7429-desktop_1.0-1_all.ipk"
        if same_ver.exists():
            same_ver.unlink()
        subprocess.run(
            ["opkg-build", "-o", "0", "-g", "0", str(pkgdir), str(desktop_meta_dir)],
            check=True,
        )

    print(f">>> Packed {len(packed)} individual X11/desktop .ipk packages + xorg & bcm7429-desktop meta-packages!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
