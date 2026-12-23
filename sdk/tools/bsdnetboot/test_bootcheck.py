"""Host tests for menu validation, image selection and firmware handoff."""

from contextlib import redirect_stdout
import hashlib
import io
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import build
import lab_audio
import run

ID = "0123456789ab"
DEVICE = "001122334455"
INFO = f"id={DEVICE}\nos=uefi\ncap=liveiso1\n"
TRACE = ["started", "debugger-connected", "media-matched", "menu-livenet",
         "setup-files-match", "probe-passed", "requesting-restart"]


class LabAudioTests(unittest.TestCase):
    def test_copy_from_setup_root(self):
        sif = '[WinntDirectories]\n2 = system32\n[SourceDisksFiles.amd64]\n"glprobe.exe" = 1,,,,,,,2,,,,1,2\n'
        answer = "ComputerName = ROS-LAB\nDestinationDiskNumber = SingleMarkedInternal\n[GuiRunOnce]\n"
        files, first_boot = lab_audio.configure(sif, answer)
        self.assertEqual((files, first_boot), lab_audio.configure(files, first_boot))
        entry, = (line for line in files.splitlines() if "LabAudio.exe" in line)
        name, fields = entry.split(" = ")
        columns = fields.split(",")
        self.assertEqual(columns[7], "2")
        self.assertEqual(columns[1], "")
        self.assertLess(len(columns), 13)
        self.assertEqual(lab_audio.PAYLOAD, "amd64/" + name.strip('"'))
        self.assertEqual(first_boot.splitlines().count(lab_audio.FIRST_LOGON), 1)


def trace(events, token=ID):
    return "".join(f"BsdLab {token} {event}\n" for event in events).encode()


def sample_menu():
    common = (
        "BootType=Windows2003\n"
        "SystemPath=ramdisk(0)\\reactos\n"
        "Options=/MININT /RDPATH=EFI\\BsdNet\\liveimg.iso /RDEXPORTASCD "
    )
    return (
        "[FREELOADER]\nDefaultOS=Live\nTimeOut=5\n"
        "[Operating Systems]\nLive=Live\nLiveNet=Debug\n"
        f"[Live]\n{common}/NODEBUG\n"
        f"[LiveNet]\n{common}/DEBUG /DEBUGPORT=NET /HOST_IP=192.0.2.1 "
        "/HOST_PORT=50000 /ENCRYPTION_KEY=fixture-only\n"
    ).encode()


class MenuChecks(unittest.TestCase):
    def test_only_default_changes(self):
        for newline in (b"\n", b"\r\n"):
            menu = sample_menu().replace(b"\n", newline)
            offset, changed = build.menu_change(menu)
            self.assertEqual(changed, menu.replace(b"DefaultOS=Live", b"DefaultOS=LiveNet"))
            self.assertEqual(changed[:offset] + changed[offset + 3:], menu)

    def test_reject_ambiguous_or_unusable_menus(self):
        m = sample_menu()
        for invalid in (m.replace(b"DefaultOS=Live", b"DefaultOS=Setup"),
                        m.replace(b"TimeOut=5", b"defaultos=Live"),
                        m.replace(b"/DEBUGPORT=NET", b"/DEBUGPORT=COM1"),
                        m.replace(b"/HOST_PORT=50000", b""),
                        m.replace(b"/DEBUG ", b"/NODEBUG /DEBUG "),
                        m.replace(b"liveimg.iso", b"other.iso"),
                        m + b"[LiveNet]\n", m + b"\x00"):
            with self.assertRaises(ValueError):
                build.menu_change(invalid)


class SessionChecks(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        work = Path(tmp.name)
        log = work / "kd.log"
        log.write_bytes(trace(TRACE))
        (work / "BsdLab.tag").write_text(ID)
        for mode in build.MODES:
            data = (mode + ID).encode()
            (work / f"{mode}.iso").write_bytes(data)
            (work / f"{mode}.sha256").write_text(hashlib.sha256(data).hexdigest() + f"  {mode}.iso")
        args = SimpleNamespace(media=work, log=log, device=DEVICE, action="enable", wait=60)
        self.session = run.Session(args)
        self.calls = []
        self.events = TRACE
        self.session.control = self.control

    def control(self, command, *args):
        if command == "info":
            return INFO
        if command == "deploy":
            self.assertEqual(args[0], DEVICE)
            mode = args[1].stem
            self.calls.append(mode)
            if mode == "probe":
                with self.session.args.log.open("ab") as stream:
                    stream.write(trace(self.events))
            return "ok status=0x0 LiveCD ready, starting FreeLoader\n"
        self.fail(command)

    def execute(self, online):
        with patch.object(self.session, "connected", side_effect=online), \
             patch.object(run.time, "sleep"), redirect_stdout(io.StringIO()):
            self.session.execute()

    def test_reconnect_before_probe(self):
        self.execute([True, True, False, True, True, True, False, True, True])
        self.assertEqual(self.calls, ["enable", "probe"])

    def test_offline_never_queues(self):
        with self.assertRaises(RuntimeError):
            self.execute([False])
        self.assertFalse(self.calls)

    def test_old_log_does_not_pass(self):
        self.events = []
        with self.assertRaises(RuntimeError):
            self.execute([True, True, False, True, True, True, False, True, True])
        self.assertEqual(self.calls, ["enable", "probe"])

    def test_verify_both_images_first(self):
        (self.session.args.media / "probe.iso").write_bytes(b"invalid")
        with self.assertRaises(RuntimeError):
            self.execute([True])
        self.assertFalse(self.calls)

    def test_client_identification(self):
        for data in (INFO.replace(DEVICE, "ffeeddccbbaa"), INFO.replace("uefi", "live"),
                     INFO.replace("liveiso1", "unknown"), INFO + "id=other\n"):
            with self.assertRaises(RuntimeError):
                run.validate_info(data, DEVICE)

    def test_incomplete_handoff(self):
        for event in TRACE:
            self.assertFalse(run.confirmed([s for s in TRACE if s != event], "probe"))
        self.assertFalse(run.confirmed(TRACE * 2, "probe"))
        self.assertFalse(run.confirmed(TRACE + ["restart-failed"], "probe"))
        self.assertFalse(run.confirmed(run.markers(trace(TRACE, "bad"), ID), "probe"))
        self.assertTrue(run.confirmed(run.markers(trace(TRACE), ID), "probe"))

    def test_requires_a_disconnect(self):
        with patch.object(run.time, "monotonic", side_effect=[0, 1, 100]), self.assertRaises(RuntimeError):
            self.execute([True, True, True])
        self.assertEqual(self.calls, ["enable"])


if __name__ == "__main__":
    unittest.main()
