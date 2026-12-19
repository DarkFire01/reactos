"""Run the BSDNetBoot maintenance cycle for one already connected lab machine."""

import argparse
import hashlib
from pathlib import Path
import re
import subprocess
import sys
import time

STEPS = {"started", "debugger-connected", "media-matched", "menu-livenet",
         "setup-files-match", "probe-passed", "requesting-restart"}


def fingerprint(path, run):
    digest = hashlib.sha256()
    found = False
    marker = run.encode("ascii")
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
            found = found or marker in block
    if not found:
        raise RuntimeError(f"{path.name} belongs to a different build")
    return digest.hexdigest()


def markers(data, run):
    prefix = rb"BsdLab " + re.escape(run.encode("ascii")) + rb" ([a-z-]+)"
    return [m.decode("ascii") for m in re.findall(prefix, data.replace(b"\x00", b""))]


def confirmed(lines, mode):
    if not lines or len(set(lines)) != len(lines) or lines[0] != "started":
        return False
    if lines[-1] != "requesting-restart":
        return False
    if mode == "restore":
        return {"media-matched", "original-verified"}.issubset(lines) and "menu-change-failed" not in lines
    return set(lines) == STEPS


def validate_info(reply, device):
    fields = reply.splitlines()
    for exact in ("id=" + device, "os=uefi", "cap=liveiso1"):
        if fields.count(exact) != 1:
            raise RuntimeError("The selected UEFI client is not ready")
    if sum(line.startswith("id=") for line in fields) != 1:
        raise RuntimeError("Ambiguous client identification")


class Session:
    def __init__(self, args):
        self.args = args
        self.device = args.device
        self.run = (args.media / "BsdLab.tag").read_text(encoding="ascii").strip()
        if not re.fullmatch("[a-f0-9]{12}", self.run):
            raise ValueError("Invalid media identifier")

    def control(self, *command):
        result = subprocess.run([self.args.control, "--admin", self.args.socket, *command],
                                capture_output=True, text=True, timeout=420 if command[0] == "deploy" else 12)
        if result.returncode or any(s.startswith("error") for s in result.stdout.splitlines()):
            raise RuntimeError(f"Controller command failed: {command[0]}")
        return result.stdout

    def connected(self):
        return bool(re.search(r"(?<![0-9a-f])" + self.device + r"(?![0-9a-f])", self.control("list"), re.I))

    def ready(self):
        if not self.connected():
            raise RuntimeError("Client offline. No request queued.")
        validate_info(self.control("info", self.device), self.device)

    def wait_for_return(self):
        end = time.monotonic() + self.args.wait
        left = False
        while time.monotonic() < end:
            if not self.connected():
                left = True
            elif left:
                time.sleep(5)
                self.ready()
                return
            time.sleep(3)
        raise RuntimeError("No confirmed return to firmware. Check the console before retrying.")

    def check_image(self, mode):
        image = self.args.media / (mode + ".iso")
        stamp = image.with_suffix(".sha256").read_text(encoding="ascii").split()
        if stamp != [fingerprint(image, self.run), image.name]:
            raise RuntimeError(f"{mode} image verification failed")
        return image.resolve()

    def cycle(self, mode):
        image = self.check_image(mode)
        self.ready()
        log = self.args.log
        start = log.stat()
        print(f"Sending {mode} to {self.device}. Run {self.run}.", flush=True)
        result = self.control("deploy", self.device, image)
        if not re.search(r"(?m)^ok status=0x0\b", result):
            raise RuntimeError("Unconfirmed image transfer")
        print("FreeLoader accepted the image. Waiting for the client to return.", flush=True)
        self.wait_for_return()
        current = log.stat()
        if current.st_ino != start.st_ino or current.st_size < start.st_size:
            raise RuntimeError("Debugger log changed files during the boot")
        with log.open("rb") as stream:
            stream.seek(start.st_size)
            events = markers(stream.read(), self.run)
        print(f"{mode} debugger reports: {', '.join(events) or 'none'}", flush=True)
        if mode == "enable":
            if events and ("livenet-verified" not in events or "menu-change-failed" in events):
                raise RuntimeError("Menu switch did not complete")
            return
        if not confirmed(events, mode):
            raise RuntimeError(f"Could not verify {mode}. Setup remains idle.")

    def execute(self):
        self.ready()
        if self.args.action == "status":
            print(f"Lab client {self.device} is in firmware. No action sent.")
            return
        if not self.args.log or not self.args.log.is_file():
            raise ValueError("Supply the active KD log for this client")
        if self.args.action == "enable":
            self.check_image("probe")
            self.cycle("enable")
            self.cycle("probe")
        else:
            self.cycle(self.args.action)
        print("Verified. The client is back in firmware. Setup remains idle.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("status", "enable", "probe", "restore"))
    parser.add_argument("media", type=Path)
    parser.add_argument("device", type=str.lower)
    parser.add_argument("-control", type=Path, required=True)
    parser.add_argument("-socket", type=Path, required=True)
    parser.add_argument("-log", type=Path)
    parser.add_argument("-wait", type=int, default=720)
    args = parser.parse_args()
    if not re.fullmatch("[0-9a-f]{12}", args.device):
        parser.error("Specify the exact twelve digit client ID")
    try:
        Session(args).execute()
    except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
