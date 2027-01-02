# CrowCNC · 0.1.0-preview.1

A touchscreen G-code sender for the **Elecrow CrowPanel Advance 7″ V1.5** and **Genmitsu 4040-PRO running Grbl 1.1h**. The panel reads jobs from its own microSD card and sends them over J11. The Genmitsu still runs Grbl. An optional browser dashboard manages files, previews paths and controls jobs.

| Front · status screen and joystick | Rear · tilt stand and GX12 hood |
|---|---|
| [![CrowPanel on its stand with the status screen, joystick and four buttons](enclosure/guide/Front.png)](enclosure/) | [![Rear of the enclosure with hinge rails, dust plugs and the separate Genmitsu adapter](enclosure/guide/Rear.png)](enclosure/) |

These renderings show the controller with the CrowCNC status screen and joystick installed. The small box mounts separately near the CNC.

**[Enclosure files and assembly guide](enclosure/)** · [Printable STLs](enclosure/stl/) · [FreeCAD and STEP models](enclosure/cad/)

Built on **[FluidTouch 1.1.0 by Jason Yeager and contributors](https://github.com/jeyeager65/FluidTouch)**. Independent community adaptation. See [credits and licenses](CREDITS.md).

**Start with the CNC disconnected.** This experimental firmware can move real machinery. Motion controls can become available automatically after a valid controller report. Keep an independent physical emergency stop within reach. Never depend on the screen, browser, or Wi-Fi to stop the machine.

| What you want to do | Read this |
|---|---|
| Print the enclosure, stand, dust plugs and GX12 adapter | [Enclosure files and assembly](enclosure/) |
| Check your hardware, build on Windows, back up and flash the panel | [Installation](INSTALL.md) |
| Wire the serial link, check coordinates and run your first job | [Operator guide](USE.md) |
| Fix a failed build, blank display, missing files or motion lockout | [Troubleshooting](TROUBLESHOOTING.md) |
| Run offline checks and verify a fresh display | [Preview checks](TESTING.md) |
| Customize your own fork with ChatGPT or Codex | [Step-by-step development guide](DEVELOP_WITH_CHATGPT.md) |
| Modify or redistribute the project | [Provenance and license boundaries](CREDITS.md) |

## Interface tour

**Touchscreen** on a connected Genmitsu at rest. The left column shows work coordinates and the middle column shows machine coordinates. Idle and homing status are separate.

![CrowPanel touchscreen showing Idle, Home unknown and G54 coordinates](docs/images/touchscreen.png)

**Control → Jog** on the touchscreen has separate step sizes and feed rates for XY and Z.

![CrowPanel Jog screen with XY direction pad, Z arrows, step selectors and feed controls](docs/images/touchscreen-jog.png)

The browser screenshots use the actual dashboard with simulated files and telemetry. No machine was run for these examples.

**Control** offers separate XY and Z jog distances, directional buttons and moves to work zero.

![Browser jog controls with XY arrows, separate Z controls and work coordinate selection](docs/images/jog.png)

**Files** keeps the selected job and its preview visible as you browse the card.

![Browser file manager with a selected sample job, preflight and XY toolpath](docs/images/files.png)

**Status** shows elapsed time, estimated completion, live location and controls during a job.

![Running job dashboard with progress, feed, position and toolpath](docs/images/running.png)

## What you get

- Touchscreen status, jogging, work offsets, Z probing, SD streaming and job controls.
- Browser file selection, sorting, upload, deletion, preflight, XY preview, framing and progress estimates.
- Optional NULLLAB I²C joystick. The touchscreen works without it.
- Offline startup. Optional **unauthenticated** LAN controls require an isolated network. USB updates by default. See [optional owner builds](OWNER_BUILD.md) for authenticated local updates and legacy Wi-Fi compatibility.

## Before you invest time

This is a source-only preview for builders comfortable checking wiring and recovering an ESP32 over USB. The development setup used this combination of hardware. The public variant has separate networking and update behavior and still needs a fresh-board test. Optional A-axis controls require compatible four-coordinate Grbl hardware. See [operation and limitations](USE.md#optional-a-axis). Other display revisions, Basic, P4 and other CNC boards are outside this preview. The optional [enclosure](enclosure/) is included. Grbl firmware is separate.

**Self-service project.** No installation service, individual troubleshooting, response time or scheduled updates. Issues and Discussions are disabled. Fork the tagged source if you need changes. Keep a known-good backup.

Original contributions and guides are [MIT licensed](LICENSE). Third-party components retain their terms. In particular, review the GPL dependency before sharing firmware binaries.

See [Contributing](CONTRIBUTING.md) for the branch, testing and pull request workflow.
