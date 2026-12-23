"""Stage first sign-in audio settings for the paired RTX lab installer."""

from pathlib import Path
import re
import subprocess

SOURCE = Path(__file__).resolve().with_suffix(".c")
PAYLOAD = "amd64/LabAudio.exe"
COPY = '"LabAudio.exe" = 1,,,,,,,2,,,,1'
FIRST_LOGON = r"%SystemRoot%\system32\LabAudio.exe /QuadCast"


def insert_once(text, anchor, entry):
    lines = text.splitlines()
    matches = [i for i, line in enumerate(lines) if line.strip().lower() == anchor.lower()]
    if len(matches) != 1:
        raise ValueError(f"Expected one {anchor}")
    pos = matches[0] + 1
    mentions = [i for i, line in enumerate(lines) if "labaudio.exe" in line.lower()]
    if mentions:
        if mentions != [pos] or lines[pos] != entry:
            raise ValueError("Conflicting lab audio directive")
    else:
        lines.insert(pos, entry)
    return "\n".join(lines) + "\n"


def configure(sif, answer):
    if not re.search(r"(?im)^ComputerName\s*=\s*ROS-LAB\s*$", answer):
        raise ValueError("Expected the ROS-LAB answer file")
    if not re.search(r"(?im)^DestinationDiskNumber\s*=\s*SingleMarkedInternal\s*$", answer):
        raise ValueError("Expected the marked lab target")
    if not re.search(r"(?im)^2\s*=\s*system32\s*$", sif):
        raise ValueError("Missing System32 directory")
    return (insert_once(sif, '"glprobe.exe" = 1,,,,,,,2,,,,1,2', COPY),
            insert_once(answer, "[GuiRunOnce]", FIRST_LOGON))


def stage(setup, directory):
    """Call with the lab manifest before hashing or creating a USB delta."""
    directory = Path(directory).resolve()
    inputs = ("amd64/txtsetup.sif", "amd64/unattend.inf")
    sif, answer = configure(*(setup[name].read_text("ascii") for name in inputs))
    if PAYLOAD in setup and setup[PAYLOAD] != directory / "LabAudio.exe":
        raise ValueError("Conflicting lab audio executable")
    subprocess.run(["cl.exe", "/nologo", "/W4", "/WX", "/O2", "/MT", "/DUNICODE",
                    "/D_UNICODE", "/FeLabAudio.exe", str(SOURCE), "advapi32.lib",
                    "user32.lib", "/link", "/SUBSYSTEM:WINDOWS"], cwd=directory, check=True)
    program = directory / "LabAudio.exe"
    with program.open("rb") as binary:
        binary.seek(0x3c)
        binary.seek(int.from_bytes(binary.read(4), "little"))
        if binary.read(6) != b"PE\0\0\x64\x86":
            raise ValueError("Use the x64 Visual Studio developer environment")
    for key, filename, content in zip(inputs, ("txtsetup.sif", "answer.inf"), (sif, answer)):
        target = directory / filename
        target.write_text(content, "ascii")
        setup[key] = target
    setup[PAYLOAD] = program
