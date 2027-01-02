# Optional owner build

The standard Windows build uses USB updates. Use owner mode only for a panel you administer on an isolated, trusted network. It enables the authenticated browser updater and read-only fallback to an older pendant Wi-Fi profile. No credentials are distributed.

## Prepare locally

1. Follow [Installation](INSTALL.md) through toolchain setup. Keep the same board and partition layout. Back up the existing panel and verify the USB recovery path first.
2. For an existing owner panel, retain the same local credential file in the new checkout at `.pio/crowpanel-ota-password.txt`. Keep it outside version control. Do not paste it into a terminal command, chat or pull request. For a new device, use a password manager to create a unique random string of 24–128 ASCII letters, digits, hyphens or underscores. Store one line in that file.
3. From the checkout root, run the following command in PowerShell.

```powershell
& .\.pio\fluidtouch-core\penv\Scripts\python.exe tools\build_fluidtouch.py --owner
```

The owner application is `ports/fluidtouch/.pio/build-xip/crowcnc-owner/firmware.bin`. Keep the generated header, build tree, logs, backups and firmware private. The binary contains the credential. The default target ignores the generated header even after an owner build. Losing the credential may require USB recovery.

## Update and verify

Use USB for the first installation. For an existing compatible owner installation, finish all jobs and operations, isolate the machine from motion, and confirm the panel is idle. On the trusted LAN open **Settings → Firmware update** or `/firmware`. Authenticate as `admin` with the currently installed credential. Upload only the matching owner application. Keep power stable and check the reboot, version, network and settings. A standard USB-only image disables browser updates. Never use the merged factory image for a browser update.

An existing CrowCNC network profile takes precedence. Only the owner target consults the older pendant profile if no current preference exists. Offline mode suppresses fallback. A successful replacement saves a new profile separately. Do not assume an old profile has been erased.

The firmware login does not secure ordinary dashboard controls. HTTP does not encrypt traffic. Do not forward ports or use an untrusted network. The installed image must be trusted separately from the transport.

Owner mode preserves an existing machine profile in slot zero, including probe and jog preferences. Check your saved values before use. Run `python tools/test_wifi.py` with g++ or `python tools/test_wifi.py zig c++` for offline checks of standard and owner provisioning.

If the registry cannot retrieve pinned libraries for the second target, reuse the same verified versions from a successful standard build. Copy only the corresponding library directories under `ports/fluidtouch/.pio/libdeps/crowpanel-grbl-bench/` to `crowcnc-owner/` beside it. Never copy an entire build tree or substitute an unverified dependency.
