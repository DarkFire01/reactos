# BSDNetBoot maintenance

Build the recovery images in an x64 Visual Studio developer shell after building
BootCD and LiveCD. Run from the root of this ReactOS checkout.

```powershell
python -B sdk/tools/bsdnetboot/build.py output-VS-amd64 $VerifiedKit $RefreshList
python -B sdk/tools/bsdnetboot/test_bootcheck.py
```

`$VerifiedKit` is the known working BSDNetBoot media directory. It contains
the original FreeLoader menu with both Live and LiveNet, the firmware client,
and the paired network debugger extension. `$RefreshList` is the graft list
from the installer refresh image. Keep the files it references unchanged.
The builder reads the original menu to calculate fingerprints and the position
of the default entry. Neither the original menu nor its debugger settings go
into the images. Keep the images with their matching checksums and run ID.

## Running a check

Start the existing BSDNetBoot server and the paired KDNET debugger with file
logging. Use a debugger that continues on initial connection. An initial break
will pause the guest until you continue execution. In a waiting KD console,
[Ctrl+K followed by Enter](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/ctrl-k--change-post-reboot-break-state-)
cycles the next boot's break setting. Read its reply before making another
change. Keep this log dedicated to the test PC. Pass the controller executable,
admin socket and log as paths.

```powershell
$media = 'output-VS-amd64/BsdLab'
$connection = @('-control', $Controller, '-socket', $Socket, '-log', $Log)
python -B sdk/tools/bsdnetboot/run.py status $media $DeviceId @connection
python -B sdk/tools/bsdnetboot/run.py enable $media $DeviceId @connection
```

Use the exact 12 digit client ID from the paired firmware. The runner checks
that client before each transfer. A disconnected client receives no queued
request. These commands never start Setup, select a partition or force a reset.

* `status` checks whether the client is in UEFI and supports LiveCD transfer.
* `enable` switches the matched stick from Live to LiveNet. It preserves the
  original in `freeldr.pre-net`, verifies the replacement and requests a normal
  restart. After a disconnect and reconnect the runner sends the read-only probe.
* `probe` checks the network debugger, menu, setup tag, and seven staged files.
  It flags a remaining `ArbStage\amd64` directory. It reports results to KD
  and requests a restart. A pass requires fresh output from this boot and a
  return to firmware. An incomplete stage, unknown menu or missing debugger
  blocks a pass.
* `restore` puts the verified original menu back. Invoke it while LiveNet is
  active so KD can report the result.

The seven file checks cover the OS cabinet, answer file, setup file list,
registry, Setup executable, Setup library and EFI loader. A pass does not prove
the entire USB contents match or authorize an install. Inspect any reported
mismatch before deciding whether to restage.

## RTX lab microphone

For the paired ROS-LAB installer, call `lab_audio.stage(setup, directory)` in
the x64 Visual Studio developer shell after preparing the lab answer file
and before hashing the setup files. Use a separate staging directory.
The helper requires the SingleMarkedInternal target and runs once at first
sign-in for the lab Administrator account.

It enables desktop microphone access only when the account has no choice
and no policy or parent setting blocks the change. It selects a single
active QuadCast for calls when there is no saved voice choice. Browser
site permissions remain separate. Keep this step out of public images.

## Recovery limits

The stick chooses the first boot's debug transport before the ISO starts.
A crash during that boot can leave the client unreachable. If the firmware
does not return, check the console through an independent management channel
or at the PC. Avoid power cycling during active storage writes.

When the original menu has changed, the helper refuses to overwrite it.
Preserve the changed file and inspect the USB before rebuilding the profile.
The images target the existing lab installation workflow. Keep them separate
from media intended for other testers.
