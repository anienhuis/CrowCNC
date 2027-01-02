# Troubleshooting

**If the machine is moving unexpectedly, use the physical emergency stop.** Make the machine safe before investigating. Keep the router disabled and disconnect J11 for firmware work. Avoid resets, uploads and configuration changes during a job.

## Build or USB problems

| Symptom | Next check |
|---|---|
| `py` or Git missing | Reopen PowerShell. Use `py -0p` to find 64-bit Python 3.11. If only `python` is available, check its version before substituting it for `py -3.11`. |
| Python path missing | Start in `C:\CrowCNC`. Repeat the environment and pip commands in [installation](INSTALL.md). In a new terminal redefine `$py`, `$image` and `$port`. |
| Long path, archive or linker error | Use the short checkout path. Keep the script's local cache. Check free space. Let the script finish its retry. If an archive is incomplete, try a fresh short checkout. Avoid moving a virtual environment. |
| Build seems stuck at CMake | The first build downloads additional ESP-IDF components, then compiles many files. Check network and disk activity before interrupting. Check the first error above the summary. |
| Board description says 8 MB | The generic S3 development board name appears in the build. Check the target and actual flash ID. This image needs 16 MB flash. |
| Missing COM port | Use a known USB data cable, the programming port and the driver for that board's USB bridge. Close serial monitors and reconnect. |
| Failed to connect | Verify the display port again. Follow the board's BOOT and RESET procedure to enter the loader. Try 115200 baud. Never bypass protection checks. |
| Blank screen or wrong touch | Stop. Check board revision, power, image type and flash address. Restore the backup to the original board if necessary. |

To **restore your own verified 16 MiB backup**, disconnect the CNC, confirm the display COM port, and set `$backup` to the original private file path. This overwrites the entire panel and restores any old settings including network credentials. Use the same board only.

```powershell
& $py -m esptool --chip esp32s3 --port $port write-flash 0x0 $backup
```

## Network or serial problems

- **No setup network** — A saved profile or offline choice suppresses setup. Restart while safely disconnected and tap **Wi-Fi setup** during the four-second prompt. The temporary password changes every session. Only one setup client can join.
- **Phone leaves setup** — Choose stay connected, temporarily disable automatic network switching, then enter the displayed address using HTTP. The temporary network closing after submission is expected. For a failed join, check the exact 2.4 GHz SSID and passphrase and retry. No password belongs in a source file, issue, screenshot or chat.
- **Dashboard missing** — Rejoin the same network as the display. Use the IP from startup or your router's DHCP list followed by `/jobs`. The default `crowpanel.local` name can change. Client isolation or blocked multicast can prevent discovery. Keep the controller isolated from untrusted devices.
- **Dashboard opens, machine disconnected** — Read `/jobs/state`. A JSON response with `connected: false` confirms the panel is reachable. Verify controller power, common ground, crossed TX/RX, compatible logic levels and no competing sender. Inspect **Connection diagnostics** or `/jobs/diagnostics` locally. Do not post raw logs or backups.
- **Motion disabled** — Check for an alarm, stale status, triggered probe, reset or active operation. Resolve the cause first. Use **Reconnect** only while safely stationary. Wait for fresh Idle. Recheck homing and work zero. Never force an unlock to silence a warning.

## Controller firmware

The dashboard reports the display’s CrowCNC version in the `firmwareVersion` field of `/jobs/state`. The [Terminal build report](USE.md#terminal-and-touchscreen-preferences) comes from the CNC mainboard. Use the display’s firmware updater only for CrowCNC.

For the Genmitsu 4040-PRO, check [SainSmart’s model resources](https://docs.sainsmart.com/article/oq9mdxodpe-genmitsu-4040-pro-resource-page). The USB driver and desktop control software listed there run on the computer. Before flashing the CNC, ask the manufacturer to match the controller build ID and board revision and confirm [fourth-axis support](https://docs.sainsmart.com/article/xyefcb6jxr-4-th-axis-frequently-asked-questions). Save the existing settings first. A generic Grbl image can leave the A axis unavailable.

## Files and jobs

| Symptom | Next check |
|---|---|
| Files missing | With power off reseat the display card. Check FAT32, root directory, filename and extension. Try a known-good spare. |
| Upload rejected | Wait for idle. Rename duplicates and confirm size and filename limits. HTTP 409 can indicate a busy machine or existing name. |
| Failure at the same line | Use **Check file**. Inspect the reported line and byte, including comments. Remove unsupported characters in CAM, shorten lines, export plain ASCII and preflight again. Repeated SD read failures warrant checking the card and power. |
| Frame refused or preview unexpected | Verify units, selected WCS, homing, work zero, machine travel and programmed rapids. Compare with independent CAM simulation. Unsupported geometry or uncertain clearance means skip framing. |
| Joystick disarmed | Check motion availability and centered axes, release every button and repeat the white hold and release. Conflicting inputs, stale samples and timeout can disarm it. A continuous deflection requires recentering after 60 seconds. |
| Grbl reports `error:2` | Grbl expected a number or could not parse one. Inspect the actual rejected line and surrounding commands. A stored message can remain visible after the machine returns to Idle. See [Grbl error codes](https://github.com/gnea/grbl/blob/master/doc/csv/error_codes_en_US.csv). |
| Job stopped | A failed, cancelled or reset job has no safe automatic line resume. Verify machine position and the stock before planning a new run. |

## Limits of the preview

No guaranteed support or compatibility outside the [reference setup](README.md). Keep a private troubleshooting record of the release tag, board revision, exact error, first failing step and whether it occurs with J11 disconnected. Never share credentials, full flash backups or proprietary job files.
