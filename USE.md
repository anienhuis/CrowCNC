# From the bench to a first job

## Wire the serial link

With both devices off and disconnected from power, identify the exact header on each board using the manufacturer's drawing for that revision. [Elecrow reference](https://github.com/Elecrow-RD/CrowPanel-Advance-7-HMI-ESP32-S3-AI-Powered-IPS-Touch-Screen-800x480) · [SainSmart documentation](https://docs.sainsmart.com/)

| CrowPanel Advance V1.5 J11 | Direction | Grbl controller |
|---|:---:|---|
| IO2 (RX) | ← | TX |
| IO8 (TX) | → | RX |
| GND | ↔ | GND |
| Power | **leave disconnected** | **leave disconnected** |

Use a **3.3 V compatible TTL** serial interface at **115200 8N1**. Power the panel independently over USB-C. Verify voltages and pin order, including which side of the plug the drawing shows. Never infer pinout from wire colors. Do not connect 5 V signals, RS-232 or motor wiring directly. If the logic levels differ, stop until you have a verified UART level interface. Check continuity end to end and strain-relieve the connector. Use only one sender. Disconnect competing USB senders and offline pendants.

## First connection

1. Follow the machine manual. Keep the spindle physically disabled, work area clear and emergency stop accessible. Use an empty work area and no cutter for initial checks. Do not leave the machine unattended.
2. Start the panel and controller. Check **Status** for fresh Grbl reports and the expected machine state. **Motion may enable automatically.** If the connection drops or the controller resets, stop and investigate. Reconnect only while stationary. It requests fresh status and cannot resume a lost job.
3. Distinguish **MPos** (machine coordinates) from **WPos** (coordinates relative to the selected work system). A homing indicator is an inference. A panel cannot prove what happened while disconnected. Negative machine coordinates alone do not prove a fault. After a controller reset or lost position, re-establish the reference per the machine manual.
4. **Home all causes motion.** Use only on a machine already configured for homing with verified switches and a clear route. Never bypass an alarm just to enable a button. Confirm directions with the smallest supervised jog in free space, one axis at a time. Stop if direction or distance is unexpected.

![Touchscreen Status page with machine and work coordinates](docs/images/touchscreen.png)

Here the machine reports Idle and the panel shows Home unknown. Confirm the reference independently before relying on machine coordinates.

## Set up the work

On the touchscreen, open **Control → Jog**. The blue selections show the step sizes for XY and Z. Check both step sizes and feed rates before moving. The values shown are examples.

![CrowPanel Jog screen with XY direction pad, Z arrows, step selectors and feed controls](docs/images/touchscreen-jog.png)

In the browser, open **Control → Machine setup**. The XY and Z selectors set independent step sizes. The values shown are examples. Check both before jogging.

![Browser jog controls with XY arrows, separate Z controls and work coordinate selection](docs/images/jog.png)

- **Control → Jog** moves axes. **Work XY0** and **Work Z0** move to existing coordinates. Zeroing changes the offset. Check which operation you are selecting before confirming.
- Match the CAM origin and work system, commonly G54. Establish X/Y at the programmed reference. Z zero may be stock top or another CAM reference. Confirm units and displayed WPos.
- For a conductive touch plate, verify the probe input changes on contact and releases before commanding motion. Measure plate thickness and confirm the saved value, feed, maximum travel and retract under **Probe**. Use the machine's supervised probing procedure with the router disabled. Remove the clip and plate, verify Z and ensure clearance. Abort if contact detection is unreliable.
- A manual router needs its own switch. Spindle buttons and program commands cannot switch a manually powered router. A feed hold can leave it running.

## Select and verify a job

1. Use a Grbl-compatible CAM post. Set units, distance mode and work offset explicitly. Use plain ASCII, LF or CRLF, no byte order mark and at most 126 characters per line. Keep blocks within your controller's own shorter limits too. Avoid `!`, `~` and `?` even in comments. Grbl can interpret these as real-time commands.
2. Put the job in the root of the display microSD or use the dashboard upload while idle. Use `.nc`, `.gcode` or `.tap` and a unique filename of up to 120 characters including extension. Use ASCII letters, digits, spaces, dots, hyphens or underscores. No leading dot. Browser limit is 16 MiB.
3. Open **Files** on the panel or **Display SD** at `http://crowpanel.local/jobs`. Sort and scroll, then tap a row. Confirm the selected name and size. Selection and upload do not start a job. Download a backup before deleting a file.
4. In the browser choose **Check file**. It tests the file stream and characters. It cannot validate every Grbl command, the cutter, clamps or collision clearance. Fix failures in CAM, export under a new name and check again.
5. Review XY bounds and the preview against CAM. The work-zero cross and first programmed XY point can differ. The box represents computed path extents. The optional stock outline uses your dimensions and origin for display only. The preview cannot know every approach from the actual tool position. Check Z separately.
6. **Draw Frame is real XY motion at the current Z.** Keep the spindle disabled. First verify the complete approach to work zero, frame and return path clear all fixtures and stay inside travel. The frame does not lift the tool or account for its radius. Skip framing if bounds, offsets or clearance are uncertain.

The browser example below uses synthetic files. The selected row stays highlighted. The pink cross marks work zero outside the computed rectangle in this example.

![File selection, XY limits and toolpath legend](docs/images/files.png)

## Preview a rotary file

Open **Files** on the LAN dashboard and select a job. The reader ignores comments and detects numeric A words even after an unsupported line. Rotary files skip planar bounds and Draw Frame. Use **3D rotary** or try the built-in handle demo without running a job. Check the stock size, origin and cutter dimensions before interpreting the preview.

The viewer assumes rotation around X, initial A0 and centered Y0. It interprets absolute metric linear paths (G21, G90, G0/G1). Material removal is approximate. Warnings do not establish toolholder clearance, travel limits, workholding or safe machining. Stop if the parser rejects the file or the setup differs.

## Run and supervise

Prove the program with your machine's established supervised dry-run procedure before cutting. Recheck tool, offsets, spindle procedure, stock security, travel, feed and clearance. Confirm the exact filename, connected Idle state and released probe before choosing **Start**. Stay at the machine.

**Hold** requests a controlled pause. Wait for a confirmed stop. **Resume** is for a known, safely held job only. **Cancel** ends the job and can require reset and rehoming. Use the independent emergency stop for danger. A browser disconnect does not necessarily stop the panel. A serial disconnect does not clear already buffered moves. After an error, investigate physical state and coordinates before planning recovery. Never restart blindly from a displayed line or percentage.

The dashboard shows progress, elapsed time and estimates. Short moves and acceleration affect ETA. A momentary Grbl Idle report between moves does not mean the entire job finished. Wait for job completion and stationary Idle. White indicates no recorded run, green an uninterrupted completion, yellow an interrupted or held run. Colors do not certify a cut.

In this simulated run the sender has accepted 54.3% of the file while estimated cutting progress is 47.8%. Lines can take different amounts of time.

![Job monitor with a live position marker and separate progress estimates](docs/images/running.png)

## Optional joystick

Try the touchscreen **Control → Joystick** first. Drag from center to jog and release to stop. Verify stopping at low speed before further use.

The separate [NULLLAB Mini Joystick](https://github.com/nulllaborg/mini-joystick-module) uses I²C address `0x5A`. Verify 3.3 V compatibility, SDA, SCL, supply and ground against both drawings before connecting with power off. Check touch and readings first with J11 disconnected. Center should read near 128/128. Leave it disconnected if readings are unstable.

On the Joystick page with the machine ready, center the stick, hold **white**, then release when prompted. Confirm **ARMED**. White again disarms. Idle timeout is 20 or 30 seconds in jog settings. Continuous deflection requires recentering after 60 seconds. Return to center to stop. Blue cycles speed. A single stick click toggles precision. Hold yellow for Z+ or red for Z−. Verify one control at a time with tools clear.

| Mode | XY limit, mm/min | Z limit, mm/min |
|---|---:|---:|
| Precision | 30 | 10 |
| Slow | 200 | 40 |
| Medium | 400 | 80 |
| Fast | 600 | 120 |
| Turbo | 800 | 120 |

For controller semantics see [Grbl commands](https://github.com/gnea/grbl/wiki/Grbl-v1.1-Commands) and [jogging](https://github.com/gnea/grbl/wiki/Grbl-v1.1-Jogging).

## Optional A axis

Only enable A for compatible four-coordinate Grbl hardware. In Settings enable the A display, restart to refresh the controls and check the jog presets. Empty and original factory lists migrate to 0.1, 1, 5, 10, 45 and 90 degrees. Custom lists are preserved. Verify the selected step and direction before touching a button. One tap requests one move immediately.

Both jog screens use the same checks. Wait for a fresh stationary four-axis Idle report, a disarmed pad, clear inputs, reported spindle off and a loaded A rate limit. Feed is in degrees per minute, from 50 up to the lesser of $113 and 5000. A manual router must be switched off independently. Keep clear of the entire rotating setup.

## Terminal and touchscreen preferences

The dashboard Terminal accepts ?, $$, $G and $I plus single numeric setting assignments. It rejects motion commands. Record existing settings before editing. Browser writes require confirmation, persist on the CNC and are followed by readback. If the connection drops, query settings before retrying. Changing settings can affect travel, direction, limits and subsequent motion.

To identify the CNC firmware, wait for Idle and send `$I` in **Terminal**. Look for the controller’s `[VER:…]` line and keep the `[OPT:…]` line with it. Updating CrowCNC changes the display firmware. The CNC mainboard runs its own firmware.

Use `$$` to read the current settings. Some controllers print generic linear units or misspell axis names. On a 4040-PRO configured for a rotary A axis, read `$103` as steps per degree, `$113` as degrees per minute, `$123` as degrees per second squared and `$133` as degrees of travel. Check `$20` before relying on software travel limits. See [controller firmware checks](TROUBLESHOOTING.md#controller-firmware).

Under Settings, reload preferences before editing, save one group at a time and restart before reusing touchscreen forms. Wait for idle and disarm the joystick. Export replaces the settings backup on the display SD card. Restart and Clear All require firmware administrator authentication and are unavailable in the standard build. Clear All resets panel preferences.

Ordinary dashboard commands, including settings writes and jogs, are accessible to LAN clients without a login. Keep the panel on an isolated network. Offline tests do not verify physical jogs or real setting changes.
