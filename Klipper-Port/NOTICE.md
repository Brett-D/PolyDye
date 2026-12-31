# Licences and notices

Copyright © 2026 Brett-D (https://github.com/Brett-D), for this project's own work.

## Which licence covers what

| Path | Licence |
|---|---|
| `firmware/` (the board firmware, its components, the host tests and the board simulator), except as below | Noncommercial Copyleft License 1.0 ([`LICENSE`](LICENSE), `LicenseRef-NCL-1.0`) |
| `firmware/components/printcart/printcart_genwaveform.c`, `include/printcart_genwaveform.h`, `printcart_templates.c`, `include/printcart_templates.h` | Sprite_tm's (Jeroen Domburg's) code under the Beer-ware licence, whose notice is in each file; PolyDye's changes and additions under NCL-1.0 |
| `firmware/test/klippy/` | GPL-3.0-only ([`LICENSES/GPL-3.0.txt`](LICENSES/GPL-3.0.txt)): it imports the Klipper add-on and drives Klipper |
| `hardware/` (schematics and KiCad projects, notes, photos, the mount, the hardware tools) | NCL-1.0 |
| `tools/la_check.py`, `tools/test_la_check.py`, `tools/arduino_probe/` | NCL-1.0 |
| `tools/polydye_link_check.py` | GPL-3.0-only: it imports Klipper's `msgproto` (klippy) and the add-on's uploader |
| `tools/sigrok-decoder/polydye/` (`pd.py`, `__init__.py`) | GPL-3.0-or-later: a sigrok protocol decoder (it imports `sigrokdecode`) |
| `tools/sigrok-decoder/polydye/reference.py` | Generated data: GPL-3.0-or-later OR NCL-1.0. The cartridge template words in it are Sprite_tm's, under the Beer-ware licence (notice in the file) |
| `docs/`, `README.md` and the other documentation | NCL-1.0 |

The Klipper add-on, [polydye-klipper](https://github.com/Brett-D/polydye-klipper), is a separate work with its own
licences (mostly GPLv3, because it runs inside Klipper and Moonraker).

## The NCL text and its copyright holder

[`LICENSE`](LICENSE) is the Noncommercial Copyleft License 1.0 exactly as CMY Labs published it with PolyDye
([cooljjj33/PolyDye](https://github.com/cooljjj33/PolyDye), `SourceCode/App/LICENSE`). Its text names CMY Labs PTY LTD
as the copyright holder and defines "CMY Labs Material". For this project's own work, read those as **Brett-D** and
**this project's own material**: Brett-D is its copyright holder and licenses it on the same terms. Commercial use of it
needs Brett-D's written permission. This repository contains no CMY Labs Material: nothing was copied from PolyDye's
firmware, web UI or published source.

## Third-party material

- **Sprite_tm's printercart_simple** ([Spritetm/printercart_simple](https://github.com/Spritetm/printercart_simple)),
  Beer-ware licence, Revision 42: "Jeroen Domburg <jeroen@spritesmods.com> wrote this file. As long as you retain this
  notice you can do whatever you want with this stuff. If we meet some day, and you think this stuff is worth it, you
  can buy me a beer in return." Ported in the four files listed above, which keep the notice.
- **Klipper's protocol.** The Klipper link implements the serial protocol described in Klipper's documentation
  (`docs/Protocol.md`, `docs/MCU_Commands.md`). Its protocol core is an independent rewrite by AI coding agents; a
  comparison with Klipper's source found no copied or ported code, within the limits given in
  [`firmware/components/klipperlink/PROVENANCE.md`](firmware/components/klipperlink/PROVENANCE.md).
- **Build dependencies, not in this repository.** A firmware image built from this repository contains them, under
  their own licences:
  - ESP-IDF, Espressif's IoT Development Framework, including Espressif's Wi-Fi and PHY libraries (Apache-2.0);
  - Espressif's `esp_tinyusb` (Apache-2.0), with TinyUSB inside it (MIT), and `mdns` (Apache-2.0) components;
  - from ESP-IDF's third-party components: FreeRTOS (MIT), lwIP (BSD-3-Clause), wpa_supplicant and FreeBSD net80211
    (BSD), Mbed TLS (Apache-2.0), FatFs (BSD-style), newlib (BSD-style), argtable3 (BSD-3-Clause) and
    linenoise (BSD-2-Clause).

  ESP-IDF's "Copyrights and Licenses" page lists each component's copyright holders and licence.

## Earlier GPLv3 copies

Until 2026-12-31 this project was licensed GPLv3. Copies published under GPLv3 before then stay available under GPLv3 to
anyone who received them; the change applies to new versions only.