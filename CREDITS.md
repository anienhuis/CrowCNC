# Credits and redistribution

**CrowCNC is derived from [FluidTouch](https://github.com/jeyeager65/FluidTouch) by Jason Yeager and contributors.** The starting point was [v1.1.0, commit 917adcd](https://github.com/jeyeager65/FluidTouch/commit/917adcd8a0a7397c13cf0fcb546ada31d3023948). See [upstream pin](ports/fluidtouch/UPSTREAM) and [original MIT notice](ports/fluidtouch/LICENSE). The upstream application provided the display and touch drivers, interface, settings, storage and communications foundation.

This adaptation adds the classic Grbl J11 path, sender, browser job dashboard, checks and preview geometry, joystick behavior, startup provisioning and Windows build tooling. [MIT](LICENSE) applies to original CrowCNC contributions and guides. Preserve both MIT notices with copies or substantial portions. Dependencies and font assets retain their own terms. No vendor or upstream endorsement or support is implied.

## Included font subsets

- [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono) by The JetBrains Mono Project Authors, ASCII subset converted for LVGL. [SIL OFL 1.1](LICENSES/JetBrainsMono.txt).
- [Font Awesome Free](https://fontawesome.com/license/free) by Fonticons, Inc. Lock and unlock glyphs converted from the solid desktop font for LVGL. [License and attribution](LICENSES/FontAwesome.txt), including SIL OFL 1.1 for fonts. These subsets arrived through FluidTouch.

## Downloaded by the build

| Component | Role and terms |
|---|---|
| [LVGL 9.5.0](https://github.com/lvgl/lvgl) | UI, MIT. Retain bundled asset terms including [Montserrat](https://github.com/JulietaUla/Montserrat) under OFL. |
| [LovyanGFX 1.2.29](https://github.com/lovyan03/LovyanGFX) | Display driver library by lovyan03. See its [component notices](https://github.com/lovyan03/LovyanGFX/blob/master/license.txt). |
| [ArduinoJson 7.4.3](https://github.com/bblanchon/ArduinoJson) | JSON by Benoît Blanchon and contributors, MIT. |
| [ArduinoWebsockets 0.5.4](https://github.com/gilmaimon/ArduinoWebsockets) | Gil Maimon's WebSocket client used by the inherited communications code. [GPLv3](https://github.com/gilmaimon/ArduinoWebsockets/blob/master/LICENSE). |
| [pioarduino](https://github.com/pioarduino/platform-espressif32) and [PlatformIO](https://github.com/platformio/platformio-core) | Build tools. See [platform and library pins](ports/fluidtouch/platformio.ini). |
| [Arduino-ESP32](https://github.com/espressif/arduino-esp32), [ESP-IDF](https://github.com/espressif/esp-idf) and [esptool](https://github.com/espressif/esptool) | Espressif runtime, framework and USB tool. Check each release and bundled component notices. |

**Before distributing a binary**, review the actual linked libraries and their license obligations. The MIT notice alone does not cover the combined firmware. Treat builds linking ArduinoWebsockets as subject to GPLv3 distribution requirements, including corresponding source, build materials and notices. See the [GNU guidance on linking](https://www.gnu.org/licenses/gpl-faq.html#GPLStaticVsDynamic). This project publishes source only.

## Hardware and design references

- [Grbl](https://github.com/gnea/grbl) by Sonny Jeon and contributors defines the motion protocol. The CNC runs its own firmware.
- [Elecrow](https://github.com/Elecrow-RD/CrowPanel-Advance-7-HMI-ESP32-S3-AI-Powered-IPS-Touch-Screen-800x480) provided the display documentation and schematic. [NULLLAB](https://github.com/nulllaborg/mini-joystick-module) documents the joystick.
- [Better Grbl Support](https://github.com/synman/Octoprint-Bettergrblsupport) by Shell M. Shrader and contributors inspired coordinate, file and framing workflows. [G-code Offline Controller ESP32](https://github.com/AdrianKosey/G-code_Offline_Controller_ESP32) by Adrian Kosey and contributors was evaluated as an alternative. Both are Apache-2.0 projects, referenced separately.
- [FluidNC](https://github.com/bdring/FluidNC) was the upstream controller target and its [WebUI](https://github.com/bdring/fluidnc-wiki-content/blob/main/features/webui.md) informed the browser workflow.
