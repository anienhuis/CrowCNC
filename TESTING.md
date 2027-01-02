# Preview checks

## Offline checks for contributors

With Python 3.11 and a C++17 compiler in PATH, use `python tools/test_host.py` for g++ or `python tools/test_host.py zig c++` for Zig. These nine suites run without hardware or a serial port. They cover geometry and framing, homing observations, job state, simulated streaming, preflight, action guards, panel names, joystick events and the GRBL terminal. The inherited ESP-NOW and XModem tests are outside this target.

Run the [Windows build](INSTALL.md) separately. A successful compile cannot demonstrate electrical compatibility, touch behavior, controller readiness or safe motion.

## Rotary file checks

Install Node.js 20 or newer alongside the host compiler. The host runner also executes `node ports/fluidtouch/sim/tools/test_rotary_preview.js`. The synthetic handle checks twelve flutes, two rings and reset. Verify on an isolated display that selecting a file containing a numeric A word suppresses planar framing, including after unsupported earlier lines.

## First-board acceptance checklist

Do these checks with J11 unplugged and the CNC off. Keep network details and backups private.

- [ ] Start an erased V1.5 display with the factory image. Verify touch, readable setup password, matching setup SSID and browser address. No SD card should be required.
- [ ] Join from one client. Confirm `/jobs` and `/jobs/state` are unavailable on the setup network. Wait five minutes and confirm the network closes. Reboot to retry.
- [ ] Choose **Work offline**. Verify the normal interface loads, the controller is disconnected and the next boot skips the hotspot.
- [ ] Select **Wi-Fi setup** at boot. Try a wrong passphrase on an isolated test network. Verify the panel continues offline, then repeat with the right passphrase. Confirm the hotspot closes and a LAN address appears.
- [ ] From that LAN, read `/jobs/state`. Verify `firmwareVersion`, disconnected status, and no credentials. Confirm `/firmware` rejects updates. Restart and check the saved connection.
- [ ] With an expendable FAT32 card, upload a known small file, select it, check it, compare the preview with CAM and download it for byte comparison. Verify a duplicate is rejected. Delete only the test copy.
- [ ] Choose **Forget and stay offline**, then restart. Verify the panel does not rejoin the LAN.
- [ ] Restore the private backup if returning the display to its previous use.

These are manual checks, not recorded passes. Live machine commissioning is a separate supervised decision described in the [operator guide](USE.md).

Run the two dashboard checks with Node.js from the repository root.

```sh
node ports/fluidtouch/sim/tools/test_web_terminal.js
node ports/fluidtouch/sim/tools/test_web_rotary_jog.js
```

These use simulated replies and exercise write confirmation, command history, signed jog steps, busy states and duplicate taps. A physical retest of the latest A controls and numeric setting edits remains outstanding.
