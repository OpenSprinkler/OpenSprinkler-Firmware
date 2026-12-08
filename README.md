# ViriDrop Firmware

Firmware for the **ViriDrop 16** 16-zone sprinkler controller (ESP32-C6).

ViriDrop is an open-source fork of the
[OpenSprinkler Unified Firmware](https://github.com/OpenSprinkler/OpenSprinkler-Firmware)
by Ray Wang and the OpenSprinkler contributors, and is released under the same
GNU General Public License v3 (see `LICENSE.txt`). The original copyright and
license notices in the source files are kept as the GPL requires.

## Building

ViriDrop builds with [PlatformIO](https://platformio.org/) in VS Code.

| Environment       | Hardware                                 |
|-------------------|------------------------------------------|
| `os4_esp32c6_n8`  | ViriDrop with the ESP32-C6 (main target) |
| `os3x_esp8266`    | NodeMCU / ESP8266 bench testing          |

After editing anything in `html/`, run `node compress_htmls.mjs` to regenerate
`html/htmls.h`.

## Documentation

The upstream OpenSprinkler documentation still applies to most features:
https://opensprinkler.github.io/OpenSprinkler-Firmware/
