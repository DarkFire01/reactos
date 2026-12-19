"""Build maintenance media from an existing ReactOS LiveCD and a verified BSDNetBoot kit."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import uuid

SOURCE = Path(__file__).resolve().parent
TREE = SOURCE.parents[2]
CHECKS = (
    "amd64/txtsetup.sif",
    "amd64/unattend.inf",
    "amd64/registry.inf",
    "amd64/reactos.cab",
    "amd64/system32/smss.exe",
    "amd64/system32/setuplib.dll",
    "efi/BsdNet/uefildr.efi",
)
MODES = ("probe", "enable", "restore")


def read_list(path):
    result = {}
    for line in path.read_text(encoding="utf-8-sig").splitlines():
        if not line:
            continue
        name, sep, origin = line.partition("=")
        if not sep and Path(name).resolve() == (path.parent / "empty").resolve():
            continue
        name = name.lstrip("/")
        if not sep or not name or ".." in Path(name).parts or ":" in name:
            raise ValueError("Invalid image path")
        result[name] = (path.parent / origin).resolve()
    return result


def menu_change(menu):
    if len(menu) > 65533 or b"\0" in menu:
        raise ValueError("Expected a text FreeLoader menu")
    sections = {}
    current = None
    for raw in menu.splitlines():
        line = raw.strip()
        if not line or line.startswith(b";"):
            continue
        if line.startswith(b"[") and line.endswith(b"]"):
            current = line[1:-1].lower()
            if current in sections:
                raise ValueError("Duplicate menu section")
            sections[current] = {}
            continue
        key, sep, value = line.partition(b"=")
        key = key.strip().lower()
        if not sep or not current or not key or key in sections[current]:
            raise ValueError("Ambiguous FreeLoader menu")
        sections[current][key] = value.strip()
    if sections[b"freeloader"][b"defaultos"] != b"Live":
        raise ValueError("The source menu must default to Live")
    if not all(k in sections[b"operating systems"] for k in (b"live", b"livenet")):
        raise ValueError("Both live choices must be visible")
    live, net = sections[b"live"], sections[b"livenet"]
    if any(s[b"boottype"].lower() != b"windows2003" or
           s[b"systempath"].lower() != rb"ramdisk(0)\reactos" for s in (live, net)):
        raise ValueError("Not a LiveCD RAM disk")
    media = {b"/minint", b"/rdexportascd", rb"/rdpath=efi\bsdnet\liveimg.iso"}
    for entry in (live, net):
        if not media.issubset(entry[b"options"].lower().split()):
            raise ValueError("LiveCD image path mismatch")
    options = net[b"options"].lower().split()
    if b"/debug" not in options or b"/nodebug" in options or b"/debugport=net" not in options:
        raise ValueError("LiveNet needs an existing KDNET profile")
    for field in (b"/host_ip", b"/host_port", b"/encryption_key", b"/debugport", b"/rdpath"):
        matches = [s for s in options if s.startswith(field + b"=")]
        if len(matches) != 1 or not matches[0].partition(b"=")[2]:
            raise ValueError("Incomplete or ambiguous KDNET profile")
    match = list(re.finditer(rb"(?m)^DefaultOS=Live(?=\r?$)", menu))
    if len(match) != 1:
        raise ValueError("Expected one exact Live default")
    offset = match[0].end()
    return offset, menu[:offset] + b"Net" + menu[offset:]


def fingerprint(name, payload):
    digest = hashlib.sha256(payload).digest()
    return '{L' + json.dumps(name.replace("/", "\\")) + ', {' + ','.join(map(str, digest)) + '}}'


def profile(kit, update, run):
    menu = (kit / "freeldr.ini").read_bytes()
    offset, changed = menu_change(menu)
    lines = [f'static const char RunId[] = "{run}";',
             f'static const DWORD MenuSize = {len(menu)}, MenuOffset = {offset};']
    for symbol, data in (("Original", menu), ("Network", changed)):
        lines.append(f'static const LAB_FILE {symbol} = {fingerprint("freeldr.ini", data)};')
    for symbol, name in (("Client", "BsdNetBoot.efi"), ("Boot", "EFI/Boot/bootx64.efi"),
                         ("SetupTag", "EFI/BsdNet/setup.tag")):
        data = (kit / name).read_bytes()
        if not data:
            raise ValueError(f"Empty {name}")
        lines.append(f'static const LAB_FILE {symbol} = {fingerprint(name, data)};')
    lines.append("static const LAB_FILE SetupFiles[] = {")
    for name in CHECKS:
        src = update["reactos/Refresh/Files/" + name]
        if not src.is_relative_to(TREE):
            raise ValueError(f"{name} is outside this checkout")
        lines.append("    " + fingerprint(name, src.read_bytes()) + ",")
    return "\n".join(lines + ["};", ""])


def compile_check(work, mode):
    target = work / (mode + ".exe")
    subprocess.run(["cl.exe", "/nologo", "/O2", "/W4", "/WX", "/MT",
                    f"/DMENU_CHANGE={MODES.index(mode)}", "/I" + str(work),
                    "/Fo" + mode + ".obj", "/Fe" + target.name, SOURCE / "bootcheck.c"],
                   cwd=work, check=True)
    return target


def build_image(build, work, mode, config, run, kit):
    boot = build / "boot"
    entries = read_list(boot / f"livecd.{config}.lst")
    loader = read_list(boot / f"bootcd.{config}.lst")
    for name in ("loader/efisys.bin", "efi/boot/bootx64.efi"):
        entries[name] = loader[name]
    for name, src in list(entries.items()):
        low = name.lower()
        if low.startswith(("reactos/windowsterminal/", "reactos/uwptest/",
                           "reactos/system32/driverstore/filerepository/netwtw",
                           "reactos/system32/driverstore/filerepository/hdxrt.",
                           "reactos/inf/netwtw", "reactos/inf/hdxrt.")):
            del entries[name]
        elif not src.is_relative_to(TREE) or not src.exists():
            raise ValueError(f"Missing or external LiveCD input {name}")
    entries["reactos/system32/setup.exe"] = work / (mode + ".exe")
    entries["reactos/BsdLab.tag"] = work / "BsdLab.tag"
    entries["freeldr.ini"] = work / "standalone.ini"
    entries["reactos/unattend.inf"] = work / "live.inf"
    for file in ("kdnet.dll", "kdstub.dll", "shutdown.exe", "bcrypt.dll"):
        if "reactos/system32/" + file not in {s.lower() for s in entries}:
            raise ValueError(f"Required LiveCD file missing: {file}")
    # This kit loads the NIC extension under the kdstub import name.
    if entries["reactos/system32/kdstub.dll"].read_bytes() != (kit / "amd64/system32/kdstub.dll").read_bytes():
        raise ValueError("LiveCD debugger extension differs from the verified kit")
    manifest = work / (mode + ".lst")
    manifest.write_text("".join(f"{k}={v.as_posix()}\n" for k, v in entries.items()), encoding="utf-8")
    image = work / (mode + ".iso")
    temp = work / (mode + ".building")
    subprocess.run([build / "host-tools/bin/mkisofs.exe", "-quiet", "-o", temp, "-iso-level", "4",
                    "-volid", "ReactOS", "-eltorito-platform", "efi", "-eltorito-boot",
                    "loader/efisys.bin", "-no-emul-boot", "-hide", "boot.catalog",
                    "-duplicates-once", "-no-cache-inodes", "-graft-points", "-path-list", manifest],
                   cwd=boot, check=True)
    if temp.stat().st_size > 0x7FFFF800 or temp.stat().st_size < 34816 or temp.stat().st_size % 2048:
        raise ValueError("Bad BSDNetBoot image size")
    temp.replace(image)
    digest = hashlib.sha256(image.read_bytes()).hexdigest()
    (work / (mode + ".sha256")).write_text(f"{digest}  {image.name}\n", encoding="ascii")
    print(f"{mode} {run} {image.stat().st_size} bytes", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("kit", type=Path)
    parser.add_argument("update", type=Path)
    parser.add_argument("-config", default="Debug")
    parser.add_argument("-output", default="BsdLab")
    args = parser.parse_args()
    build = args.build.resolve()
    work = (build / args.output).resolve()
    if not build.is_relative_to(TREE) or work.parent != build:
        raise ValueError("Use a direct child of this checkout's build directory")
    data = read_list(args.update.resolve())
    run = uuid.uuid4().hex[:12]
    header = profile(args.kit.resolve(), data, run)
    work.mkdir(exist_ok=True)
    (work / "profile.h").write_text(header, encoding="ascii")
    (work / "BsdLab.tag").write_text(run + "\n", encoding="ascii")
    (work / "live.inf").write_text("[Unattend]\nLiveCDAction = run\nUnattendSetupEnabled = no\n",
                                   encoding="ascii")
    (work / "standalone.ini").write_text(
        "[FREELOADER]\nDefaultOS=Live\nTimeOut=0\n[Operating Systems]\nLive=\"BSDNetBoot diagnostics\"\n"
        "[Live]\nBootType=Windows2003\nSystemPath=\\reactos\nOptions=/NODEBUG /SOS /FASTDETECT /MININT\n",
        encoding="ascii")
    for mode in MODES:
        compile_check(work, mode)
        build_image(build, work, mode, args.config, run, args.kit.resolve())


if __name__ == "__main__":
    main()
