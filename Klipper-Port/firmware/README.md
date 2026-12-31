# PolyDye firmware (ESP-IDF)

Firmware for the PolyDye ESP32-S3 main board, an independent implementation (see the top-level README, 'Where it comes from'). Built with **ESP-IDF v5.5.6**, target `esp32s3`.

| Path | Contents |
|---|---|
| `main/` | `app_main`, serial console, SD card, `config.txt` loading, Wi-Fi, Klipper link and data port tasks, firmware updates over USB |
| `components/board/` | Pin map (`board_pins.h`) and safe pin setup, boost enable, LEDs |
| `components/appconfig/` | `config.txt` parser (plain C, unit-tested on the PC) |
| `components/printcart/` | Cartridge driver: waveform generator, templates, safety check, LCD_CAM/GDMA bus, column player, self-test |
| `components/pdclock/` | The board clock: a free-running 10 MHz timer shared by the Klipper link and the column player |
| `components/klipperlink/` | Klipper MCU protocol (plain C, unit-tested and run against real klippy on the PC) |
| `components/passstore/` | Uploaded pass data in PSRAM |
| `components/usbdev/` | J7 as a USB device with two serial ports (TinyUSB) |
| `bootloader_components/safe_gpio/` | Bootloader hook that drives all 12 cartridge lines LOW before the app loads |
| `sdcard/config.example.txt` | Template for the SD card's `config.txt` |
| `test/host/` | Host unit tests (CMake + any C compiler) and `kl_sim`, a simulated PolyDye MCU on a pseudo-terminal |
| `test/klippy/` | Integration test: real klippy with the [Klipper add-on](https://github.com/Brett-D/polydye-klipper) against `kl_sim` |

## Safety behaviour

- The bootloader drives all 12 cartridge lines LOW, and `app_main` keeps them LOW before doing anything else. This covers F3/F5 (nozzle fire, IO48/IO17).
- The boost enable (IO1) is **off** at boot. Only the `boost on` console command turns it on, and `boost off` stops any cartridge run first.
- The cartridge bus is detached (all lines plain GPIO, LOW) except while a run or the self-test is sending, and it detaches again on stop or on any fault.
- Every column waveform passes a safety check before it may be sent:
  - each F3/F5 pulse is no longer than the configured pulse length;
  - F3 and F5 are never high together;
  - at most 14 pulses per line per column;
  - no unused bus bits are set;
  - the column ends with every line LOW.
- Live output (real F3/F5 pulses) needs the boost on and arming:
  - From the console, `cart arm` with a one-time token. Arming lasts 5 minutes.
  - From Klipper, `POLYDYE_ENABLE LIVE=1`. It stays armed until `POLYDYE_DISABLE`, a Klipper shutdown or the host going away.
  - Any fault or configuration change clears it.
- A Klipper shutdown (including M112 and lost contact during a print) stops the player, drops queued passes, disarms and turns the boost off. If the host goes quiet while idle, the boost and live output are turned off.
- A pass that Klipper scheduled is printed on time or not at all: a column more than a quarter period late stops the pass and shuts Klipper down.
- Bring-up is done with the cartridge **removed**.
- Wi-Fi credentials are only read from the SD card. Credentials the stock firmware left in NVS are never read.

## Build

PowerShell, after installing ESP-IDF v5.5.6 to `C:\esp\v5.5.6\esp-idf`:

```
. C:\esp\v5.5.6\esp-idf\export.ps1
cd firmware
idf.py build
```

Host unit tests (Linux, WSL, or any machine with gcc and CMake):

```
cmake -S firmware/test/host -B build-host && cmake --build build-host && ctest --test-dir build-host
```

Klipper integration test (Linux/WSL; needs a Klipper checkout, a Python environment with Klipper's
`scripts/klippy-requirements.txt`, and a [polydye-klipper](https://github.com/Brett-D/polydye-klipper) checkout, by
default next to this repository):

```
python3 firmware/test/klippy/run_test.py --klipper ~/klipper --python ~/klippy-env/bin/python --sim build-host/kl_sim \
    [--addon ../polydye-klipper]
```

It starts two `kl_sim` MCUs and klippy with `kinematics: none`, then checks that klippy connects and configures the
board, schedules passes along Y and X, runs the signal check, fire and spit tests (warm-up, the automatic warm-up before a cold head's live pass, and the knobs included), refuses
the settings removed in the stock-only cleanup before they reach the board, reports MCU errors, and propagates M112 and
FIRMWARE_RESTART. It needs the add-on from the same cleanup (its source names `POLYDYE_STOCK_ONLY`) and refuses an
older one. It also unplugs the board (its simulator exits) and checks the following:
- Klipper shuts down once, and the status poll stops without logging errors.
- Two FIRMWARE_RESTARTs without the board close the API connections cleanly.
- Klipper comes back when the board does.

Both simulators run on the host's raw monotonic clock, so the test also measures the end-to-end scheduling error
(typically 10–30 µs under WSL on a desktop, about 1 ms on a busy CI runner). CI runs it against a pinned Klipper
commit and a pinned polydye-klipper commit.

## Flash and monitor (FT232 on J1, COM7)

This replaces the stock firmware. To go back, restore the full backup:
`python -m esptool --chip esp32s3 --port COM7 --baud 460800 write-flash 0 polydye_stock_8MB.bin`

```
idf.py -p COM7 -b 460800 flash
idf.py -p COM7 monitor
```

`idf.py monitor` handles the DTR/RTS reset lines itself. Leave it with Ctrl+]. With a plain terminal, open the port with both lines released, or the chip is held in reset:
`python -m serial.tools.miniterm COM7 115200 --dtr 0 --rts 0`

## Firmware updates over USB (J7)

After one FT232 flash of this firmware (bootloader included), the board updates over its J7 cable: from the
PolyDye page in Mainsail (the firmware bundled with polydye-klipper, or a chosen `.bin`), or with
`polydye_upload.py firmware build/polydye.bin` from polydye-klipper's `scripts/`.

- The host streams the image over the data port into the spare app slot (`ota_0`/`ota_1`), in 4 kB blocks with a
  CRC each; the board checks the SHA-256, the image format and that it is a PolyDye image, then selects it.
- On `REBOOT` the board waits up to 2 s for the host to close the data port, unplugs itself from USB cleanly, waits
  500 ms so the host sees an orderly unplug, and restarts into the new image, which must be confirmed by the host
  within 120 s (`FW_CONFIRM`). Otherwise, or if it resets first, the bootloader goes back to the previous image
  (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`), and `HELLO` reports the version it rolled back from.
- Updates are refused while Klipper is using the board (passes queued, boost or live output on), and the Klipper
  link refuses passes while an update runs.
- A lost block or reply is resent; the board recognises a resent block it already wrote. The transfer is paced to
  about 48 kB/s (about 25 s for an image): at full USB speed a Raspberry Pi 3 lost data and twice locked up when
  the board restarted.
- Leaving and rejoining USB has frozen a Raspberry Pi 3, so the add-on writes everything pending to the SD card and
  stops Klipper before an update, and starts it again afterwards; its command-line updater refuses while Klipper has
  the board's Klipper port open. The console's `reboot` also switches the cartridge output and the boost off and leaves USB cleanly first.
- To flash firmware without the Pi seeing the board restart at all, use the FT232 (above) with the J7 USB unplugged
  from the Pi, then plug it back in and restart the Klipper service.

The frames are described in `main/data_port.h`, the update logic in `main/fw_update.h`. Changing the rollback
setting needs the bootloader reflashed with the FT232.

## SD card

FAT32 card. Optional `config.txt` in the root, copied from `sdcard/config.example.txt`:

| Key | Meaning |
|---|---|
| `wifi_ssid` | 2.4 GHz network name. If missing, Wi-Fi stays off |
| `wifi_password` | Network password (empty for an open network) |
| `hostname` | DHCP and mDNS name, default `polydye` (`polydye.local`) |

Boot never waits for Wi-Fi. It connects in the background and retries with a backoff of up to 30 s.

## Console commands (UART0, 115200 baud)

| Command | Does |
|---|---|
| `help` | Lists commands |
| `info` | Firmware version, chip, MAC, free memory, uptime, reset reason, boost state |
| `gpio` | Level of every cartridge line, IO1, card detect and the LED candidates |
| `boost [on\|off]` | Shows or switches IO1, the boost enable for both daughter-board rails |
| `led <38\|40> <on\|off\|blink>` | Drives LED D6 (IO38) or D8 (IO40) |
| `sd [mount\|unmount]` | Card-detect level, mount state and card info |
| `ls [path]` | Lists a directory on the card |
| `wifi [connect\|scan]` | Wi-Fi status with a readable failure reason; `connect` re-reads `config.txt` and reconnects; `scan` lists nearby 2.4 GHz networks |
| `ping <ip or hostname>` | Pings from the board (4 packets) |
| `cart ...` | Cartridge driver, see below |
| `klipper` | Klipper link status: USB ports, connection, shutdown reason, passes printed/queued, worst column lateness |
| `passes [list\|clear\|delete <layer> <pass>\|make <layer> <pass> <pattern> <columns>]` | Pass store. `make` creates a test pass from a `cart` pattern, so Klipper can be tested without the upload tool |
| `reboot` | Restarts the board |

## Cartridge driver (`cart`)

**The stock PolyDye firmware's setup is the baseline.** After power-up (and Klipper's reset) the driver uses `color_b_late` with a 6-word pulse (2.10 µs) at the stock bus clock (40 MHz crystal, divider 1, pixel divider 7: 2.857 MHz), which the bus sets up once at boot and never changes (only the console's slow mode sets another rate, for the Uno probe). Drive strengths (1 on the logic lines, 3 on F3/F5) and the nozzle byte order (Sprite_tm's `bo[3][14]`) are stock's. black_a and black_b, other pulse lengths, the all-nozzle pattern, the stock pattern's knobs and the warm-up are opt-in. The stock-only cleanup removed the dead ends of earlier testing: the color_a, color_b and deskjet templates, our 3.333 MHz and the half 1.667 MHz bus clocks with runtime clock switching, the `mid` and `sparse` patterns, the extended spit test and `polydye_check_clock` (they are in the git history). Firmware before the stock baseline started with color_b at 3.333 MHz.

The driver is built on Sprite_tm's Beer-ware licensed [printercart_simple](https://github.com/Spritetm/printercart_simple).
- His waveform generator and templates are ported in `printcart_genwaveform.c` and `printcart_templates.c`, with the licence notice kept.
- The ESP32 I2S output is replaced by the ESP32-S3 LCD_CAM 16-bit i80 bus, fed by GDMA.
- Each column is one DMA transfer, started from an alarm ISR on the 10 MHz board clock (`pdclock`), so column timing comes from the crystal rather than from task scheduling. Column times are absolute (start + k × period, with a 1/65536-tick fractional period), so rounding never accumulates.
- A task on the second core prepares the columns ahead (six DMA buffers): it renders each one and runs the safety check on it. That has to keep up with the bus at the shortest period, so the generator, the check and the spit patterns are built with `-O2` (the project is `-Og`): about 0.8 of the column's time on the bus, where `-Og` took about 1.8 and a run at a short period ran out of prepared columns (a warm-up at 151 or 300 µs, the stock pattern at 254 µs). A spit's warm-up columns are all the same, so that one is rendered and checked once when the run starts and copied. `cart status` and `polydye_query_run` report the slowest preparation of the last run.

| Command | Does |
|---|---|
| `cart` | Status: template, pulse length, output mode, column length, armed/boost state, last run's counters |
| `cart type <color\|black\|color_b_late\|black_a\|black_b>` | Cartridge waveform template (`color` = color_b_late, the stock firmware's; `black` = black_b) |
| `cart pulse <3..20>` | F3/F5 fire-pulse length in bus words (350 ns each at the stock clock; 6 = 2.1 µs, the stock firmware's value). Fewer than 6 words end the pulse early and leave every other edge where it was. The safety check's limit follows it |
| `cart gap <0..48>` | Fire gap: F5 fires this many bus words (350 ns each at the stock clock) later after F3 in passes and spits; 0 is the stock timing (see the Klipper link's fire gap) |
| `cart mode <sim\|nofire\|slow\|live>` | `sim`: generate and check only, nothing leaves the chip. `nofire`: full-speed bus with F3/F5 forced off. `slow`: slowed bus for the Uno probe, F3/F5 off. `live`: real fire pulses |
| `cart clock <hz>` | Bus clock in `slow` mode (2500–100000); the other modes run at the stock clock |
| `cart arm [token]` / `cart disarm` | Arming for `live` |
| `cart run <pattern> [columns] [period_us]` | Free-running: one column every period |
| `cart pass <pattern> [columns] [period_us]` then `cart trigger` | Triggered pass: the first column goes out at the trigger, then one per period (kept for a trigger-wire fallback) |
| `cart step <pattern> [columns]` then `cart tick [n]` | External clock: one column per tick |
| `cart stop` / `cart wait [ms]` | Stops a run / waits for it to end |
| `cart dump [pattern]` | Prints one column's nozzle data and live waveform |
| `cart level <line> <high\|low\|slow>` / `cart level off` | Holds one non-fire line HIGH, LOW or toggling at 1 Hz, for the multimeter on the daughter board (boost on). Never F3/F5; back to LOW after 5 minutes |
| `cart selftest [fire]` | On-chip read-back test (see below) |

Patterns: `all`, `none`, `walk` (one nozzle per column, moving down), `checker`, `nozzle:<n>`.

**`cart selftest`** (cartridge removed) checks the bus with no external equipment:
1. **Bus map:** at 10 kHz it drives each non-fire bit on its own and reads all 12 pads back. This checks the pin mapping, byte order and that the bus idles LOW.
2. **Edge counts:** it sends a mixed-data column at the stock clock and counts the rising edges on every line with PCNT, comparing them with the generated buffer.
3. **`fire` only** (requires `cart arm`): F3/F5 are live in step 2, and RMT measures every F3/F5 pulse width against `cart pulse`.

With an Arduino Uno as an external probe, see [`tools/arduino_probe`](../tools/arduino_probe/README.md).

## Klipper link (phase 3)

J7 runs as a USB device with two serial ports. The Pi sees them as
`/dev/serial/by-id/usb-PolyDye_PolyDye_ink_controller_<MAC>-if00` and `-if02`.

- **Port 0 (`-if00`), the Klipper link.** Klipper uses the board as a secondary MCU (`[mcu polydye]`), so its clock is synchronised with the printer's. The `[polydye]` add-on (from [polydye-klipper](https://github.com/Brett-D/polydye-klipper)) sends `polydye_schedule` with the board-clock time of a pass's first column and the column period. The scheduler hands each pass to the player 50 ms before it starts, and the player fires the first column at exactly that clock count.
- **Port 1 (`-if02`), the data port.** Uploads pass nozzle data into PSRAM (`scripts/polydye_upload.py` in polydye-klipper; the add-on's `POLYDYE_UPLOAD_TEST_PASS` speaks it too). The protocol is described in `main/data_port.h`.

The protocol core (`components/klipperlink`) implements the MCU side of Klipper's documented protocol: message blocks with CRC, sequence numbers and ack/nak, VLQ integers, and the zlib JSON data dictionary. `kl_messages.py` lists every command, response, shutdown reason and constant. `gen_dict.py` turns it into the C dispatch tables and the dictionary at build time.

What the board does when Klipper is involved:
- **Errors stop the print.** Problems that would print a pass wrongly shut Klipper down with a readable reason:
  - pass data not uploaded or for another cartridge type;
  - scheduled too late, out of order, or too fast for the cartridge;
  - a column late or a driver fault.
  - **The reason says which fault.** A cartridge driver fault shuts Klipper down with what stopped the run ("polydye: cartridge driver fault: a column wasn't ready at its time (columns prepared too slowly)", "... bus stuck ...", "... failed the waveform safety check", and so on), and `polydye_query_run` (answered after a shutdown too) reports that run's columns sent, warm-up columns not sent, column times missed with no column ready (underruns) or the bus still busy (overruns), its worst column lateness and its slowest column preparation. The add-on shows them. Older firmware shut down with just "polydye: cartridge driver fault".
- **FIRMWARE_RESTART resets the board in place.** Klipper's `reset` (also sent by klippy on its own when the board's configuration no longer matches, e.g. after an add-on update) stops everything, turns the boost off and puts the Klipper link, the template, pulse, clock and output, the arming and the counters back as after power-up, then answers as an unconfigured MCU. The board stays on USB: a Raspberry Pi 3 has frozen when it dropped off and came back (the Pi's `dwc_otg` driver, [raspberrypi/linux#6172](https://github.com/raspberrypi/linux/issues/6172)). The pass store is kept; its passes came over the data port. Only if the cartridge driver can't be stopped does it restart the chip instead, leaving USB cleanly first. The dictionary constant `POLYDYE_SOFT_RESET` tells the add-on; older firmware restarted the chip on every reset.
- **The boost may stay on between tests** (dictionary constant `POLYDYE_BOOST_IDLE_S`), the way the stock firmware turns it on at boot and leaves it on: the template, pulse and clock can change with the boost on as long as live output is off and nothing runs (older firmware wanted the boost off too), so the add-on leaves it on, live output off, after a spit or fire test. Unused like that for 30 minutes (`POLYDYE_BOOST_IDLE_S` = 1800) it goes off. A shutdown and the host going away turn it off at once, stopping any run; `polydye_set_mode` 0 turns it off once the current pass or spit test (warm-up included) has finished, like every mode change during a run. F3/F5 stay LOW whenever live output is off (the pins are detached from the bus and held LOW between runs).
- **Klipper can set the cartridge template, the fire pulse and the fire gap.**
  - `polydye_set_template` selects color_b_late (4, the default), black_a (2) or black_b (3) (the add-on's `cartridge_template` option). Board firmware with the dictionary constant `POLYDYE_STOCK_ONLY` shuts down with "cartridge template removed" for the removed color_a (0), color_b (1) and deskjet (5); the add-on refuses them first.
  - `polydye_set_pulse` sets the F3/F5 fire pulse in bus words (the add-on's `pulse_words`), like `cart pulse`. The safety check's pulse limit follows it.
  - **Live ink is limited to 2.9 µs per pulse** (`PRINTCART_MAX_FIRE_NS`, dictionary constant `POLYDYE_PULSE_MAX_NS`), whatever the bus clock: 100 % of the heater energy of Sprite_tm's 1.8 µs at the cartridge's 16 V, at the 12.6 V the PolyDye high rail measures. That is 8 words (2.8 µs) at the stock clock's 2.857 MHz. The limit is checked in ns (`printcart_pulse_within_limit()`), not in words. `polydye_set_pulse` refuses a pulse over it, and so does every live run (a pass, the spit test, `cart run` or `cart selftest fire`).
  - `polydye_set_pulse` accepts 3–12 words (`POLYDYE_PULSE_MIN` 3; older board firmware has 6). A pulse shorter than the templates' 6 words ends early: the fire bit is cleared from the last words of each fire run, and the data, CSYNC, select and DCLK edges keep their timing. 3–5 words (1.05–1.75 µs) are less energy than the stock firmware's 2.1 µs.
  - **Fire gap** (`polydye_set_fire_gap`, board firmware with the dictionary constant `POLYDYE_FIRE_GAP_MAX`; the add-on's `fire_gap_us`), opt-in: F5 fires 0–48 bus words (up to 16.8 µs at the stock clock) later after F3 than the stock timing, in passes and spit tests. Warm-ups and prewarm bursts keep the stock timing.
    - Why: F3 and F5 share the 12.6 V rail. With the stock timing F5 starts only 0.7 µs (2 words) after F3 ends, against 7.35 µs from F5's end to the next packet's F3. With 4 heaters on F3, 3 or 4 on F5 printed streaky where either line alone printed solid at 4 (paper ladder, 2026-11-25).
    - How (`printcart_template_add_gap()`): a word between the F3 and F5 pulses is held `gap` words longer, the first one DCLK doesn't change into, so every clock edge keeps the data that follows it. No line gets an edge more or less, no data bit moves, F3 keeps its place and every pulse its length; S5, F5 and the last packet's CSYNC come later. For color_b_late at the stock 6 words the held word has every line LOW. Each packet, so the column, gets `gap` words longer: with the longest pulse (12 words) and the longest gap a column still fits the stock pass period (504 µs, 847 dpi at 59.5 mm/s) with the 20 µs margin. Pass and spit periods are checked against the column with the gap.
    - The safety check is unchanged: F3 and F5 are never high together and no pulse is longer than set.
  - All three are accepted only while nothing is queued or printing and live output is off, or when the value is already current. Otherwise Klipper shuts down with a readable reason.
  - `polydye_query_cartridge` reports the template and pulse, `polydye_query_fire_gap` the gap. None is kept across a board restart; the add-on sends them on every connect.
  - Message formats never change once released, because Klipper rejects a dictionary whose formats differ from what the add-on expects. New features add new messages instead, so an older add-on keeps working with newer firmware.
- **Klipper can run two diagnostics.**
  - **Signal check:** `polydye_set_level` holds one non-fire line HIGH or LOW for a multimeter (the add-on's `POLYDYE_LEVEL` and the page's Signal check), with the same driver as `cart level`.
    - Accepted only with the boost on, live output off and nothing queued or printing; F3/F5 are never held.
    - The line goes back to LOW after 5 minutes, when a pass is scheduled, when the boost turns off or live turns on, on a shutdown and when the host goes quiet.
    - While a line is held, `polydye_status` sets flag bit 3 (a new bit, same format), and `polydye_query_level` reports the line, its state and the seconds left.
  - **Spit test:** `polydye_spit` fires 1–10000 columns at 1 kHz with no motion (the add-on's `POLYDYE_SPIT`): every nozzle (`all`, pattern 0), `stock` (3), `random` (4) or `bank test` (5). Board firmware with `POLYDYE_STOCK_ONLY` shuts down with "spit pattern removed" for the removed `mid` (1, positions 14–90) and `sparse` (2, one nozzle per fire pulse).
    - `stock` (pattern 3; `POLYDYE_SPIT_PATTERNS` = 4) fires like the stock PolyDye firmware (from a behavioural reverse-engineering report; nothing copied): each of positions 14–85 of each colour fires with probability 255/1024 (24.9 %, its random dither at full ink), and every column goes out twice in a row (`printcart_pattern_stock()`, stateless: column k is random column k / 2). Colour templates only; a black one is refused. With all 14 packets that is about 2.2 heaters per F3/F5 pulse on average and at most 9, where `all` puts 12 on every pulse.
    - `random` (pattern 4; `POLYDYE_SPIT_PATTERNS` = 5) is the stock pattern with every knob, set beforehand with **`polydye_set_spit_random`** (kept until Klipper's reset, refused during a spit test): `density` (each position fires with probability density / 1024), `repeat` (each random column sent 1–16 times in a row), `colors` (any of cyan D1, magenta D2, yellow D3), positions `first`..`last` (0–111), and `per_pulse` (exactly that many random heaters, 1–12, on every F3 and every F5 pulse instead of the density). The stock settings (255, 2, all, 14–85, 0) give exactly the stock pattern's columns, and one colour on its own fires exactly its share of them (`printcart_pattern_random()`). Colour templates only. It is for finding what makes a cartridge eject: on 7601ba6 only the stock pattern did, which was the only one with both few heaters per fire pulse (2.2 on average; `all` has 12, the removed `mid` 8.25) and every nozzle firing twice in a row (the removed `sparse` had 1 heater per pulse but fired a nozzle again only 12 columns later).
    - `bank test` (pattern 5; `POLYDYE_SPIT_PATTERNS` = 6; the add-on's `POLYDYE_BANKTEST`) fires `polydye_set_spit_random`'s position `first`, then `last`, of its `colors`, in turns of `repeat` columns (`first` = `last`: that one every column); density and per_pulse don't count (`printcart_pattern_pair()`). One position a column of each selected colour, so each fire line pulses at most once a column per selected colour, in that colour's packet for the position (with one colour, as the add-on's `POLYDYE_BANKTEST` sends: one pulse a column): positions 0–55 (bits 0–3) fire on F3 (PWRA), 56–111 (bits 4–7) on F5 (PWRB), and `p` and `p + 56` share a packet and data line (30 and 86: packet 4 for cyan, 7 magenta, 10 yellow). For comparing the two fire banks on a scope. Colour templates only; the normal limits; the board logs the positions, fire lines, template, pulse and clock.
    - Only with live ink on (armed) and nothing queued or printing.
    - It uses the same waveform, pulse limit and safety check as a pass. At the default 1 kHz its column rate is no higher than a pass at 600 dpi and 50 mm/s.
    - **`polydye_spit_run`** (board firmware with the dictionary constant `POLYDYE_WARM_MAX_NS`) is `polydye_spit` with two more options. Counts and periods over 16 bits are refused, not clamped. `ext_words` must be 0: it was the removed extended spit test's own pulse ("the extended spit test was removed").
      - **Column period** in µs instead of 1 ms, e.g. 508 µs like the stock firmware's ping-pong buffers, or 254 µs. The period must be at least the column's time on the bus plus 20 µs (`printcart_min_period_us()` for the spit's template, pulse and clock: 192 µs for color_b_late, 6 words at the stock clock). The column limit stays (10000 columns) as a time limit of 10 s: so at 508 µs a spit is at most 5.08 s. That bounds the total number of pulses, not the rate: **a shorter period raises the heater duty**, e.g. about 3.9 times at 254 µs instead of 1 ms (5.2 times at the 192 µs minimum). Otherwise it shuts down with "spit column period shorter than the column needs, or the spit too long". The gaps between columns stay all LOW: the stock firmware's ping-pong buffers clock all-zero words there, which drives the same levels with no edges.
      - **Head warm-up** (`warm_columns`, `warm_words`, `warm_period_us`): before the spit, in the same run, `warm_columns` all-nozzle columns with a pulse of `warm_words` every `warm_period_us`. The pulse is 1–12 words (`POLYDYE_WARM_MAX_WORDS`) and at most a live pulse, 2.9 µs at the current clock (`POLYDYE_WARM_MAX_NS`); the heater duty, pulse / period, is at most 0.58 % (`POLYDYE_WARM_MAX_DUTY_PPM`: 2.9 µs every 500 µs, or 2 kHz); the warm-up lasts at most 30 s (`POLYDYE_WARM_MAX_MS`). With 12 heaters on every fire pulse an all-nozzle column heats the head rather than spits at the PolyDye's 12.6 V: on 7601ba6, 21 s of all-nozzle 2.7 µs columns every 508 µs never ejected, but brought out magenta and yellow afterwards, where a cold head gave cyan only; on 13c5d27, 10 s of all-nozzle 2.8 µs columns (8 words) every 508 µs, then the stock pattern, printed clean three-colour lines and a moving stripe where a cold head printed nothing. Pulses of 1–2 words (0.3–0.7 µs) are too short to boil ink anyway, the way HP's printers warm the head. A 1–2-word warm-up template is the spit's with each F3/F5 pulse cut to its first words, so its column, and its shortest period, is the template's own (192 µs for color_b_late at the stock clock); from 3 words on it is the template with that pulse (`printcart_template_build_warm()`). The warm-up column is rendered and checked once and copied. The spit's first column comes one warm-up period after the last warm-up column, with no gap; `columns` may be 0 for a warm-up alone. Otherwise it shuts down with "warm-up needs a pulse of at most 2.9 us, at most 0.58 % heater duty, a period its column fits and at most 30 s". Board firmware before these constants allowed 1–2 words, at most 0.75 µs and 10 s.
    - Status reports it as running; `polydye_cancel` and a shutdown stop it, and a pass scheduled meanwhile is refused.
    - A spit has no position to keep, so unlike a pass a late column, or a column time missed with no column ready or the bus still busy, doesn't stop it: that column goes at the next column time and the miss is counted (`polydye_query_run`). Each column comes a whole period after the previous column's alarm actually fired, so tolerating a late column never brings columns closer together than the period: a spit's columns can come a few µs slower than asked, never faster. A bus stuck for three column times in a row still stops it, and so does any other driver fault.
- **Board resets** (`polydye_query_boot`, answered with `polydye_boot`, also after a shutdown): `esp_reset_reason()` of this boot, the uptime, and from RTC memory (`boot_info.c`, `RTC_NOINIT_ATTR`, kept by every reset but a power-on; a brownout may lose it) the boot number since power-on and how long the boot before ran (its uptime is stamped there every second); plus TinyUSB detaches since boot (`usbdev_detach_count()`) and Klipper port closes. Klipper's `reset` doesn't restart the chip, so after a lost connection these tell a USB-only drop (long uptime, more detaches) from a reset and its cause. The console's `info` shows them too.
- **Prewarm bursts** (`polydye_prewarm`, board firmware with the dictionary constant `POLYDYE_PREWARM_WORDS`; the add-on's `POLYDYE_PREWARM`) warm the head in the background while the moves go on, so the next pass finds it hot: the head warms in about 10 s and is too cold to eject again in under 30 s (2026-11-25). The add-on's prints no longer use them during the plastic: on owl #2 (2026-11-26: an ink layer every ~17 s, so the head never cooled) their 1-word pulses put a patch of ink on the glass bed where the cartridge hangs while the nozzle prints, ~65 mm right of the part. Each ink layer now warms standing still with the cartridge over its own plastic (a `polydye_spit_run` warm-up), or with its prime at the sponge.
  - A burst is `columns` all-nozzle columns every `period_us`, scheduled like a pass: the first is due at `clock` (one that arrives late starts at once), after whatever is queued before it. Its pulse is fixed in the firmware at `POLYDYE_PREWARM_WORDS`, 1 word (0.35 µs): a burst fires wherever the cartridge is, over the glass bed too, and 1 word left no mark even on a hot head (60 s over paper) where 2 words (0.70 µs) left a dot, but a head kept hot through a long print did eject some (owl #2). The host can't ask for more. The same limits as a spit's warm-up apply (heater duty, the period fitting the 1-word column, at most 30 s, all in whole µs); otherwise it shuts down with "prewarm burst needs a column or more, at most 30 s, a period its column fits and at most 0.58 % heater duty".
  - **It never delays a pass.** A pass (or another burst) queued to start before it ends cuts it short in time (70 ms before it's handed over), and one already queued when it comes up makes it shorter from the start. A spit test or warm-up, live ink going off, `polydye_cancel`, a shutdown, and the boost or the host going away end it too.
  - It needs live ink on. If it can't run (live ink off, a spit test, a firmware update, a pass already queued over its start) it's skipped, never a shutdown.
  - It isn't reported as running or queued in `polydye_status`, and doesn't count as a print for the host-loss check: nothing has to wait for it. `polydye_query_prewarm` reports the last burst: queued, firing, done, ended early ("made way") or skipped, its start and end clocks and the columns it fired; the add-on uses that to skip a pass's own warm-up after a burst. `klipper` on the console shows it too.
- **The stock PolyDye firmware's timing** (from a behavioural comparison with the stock firmware; nothing copied from it):
  - **`color_b_late`** (`polydye_set_template` 4, `cart type color_b_late`): color_b with the data-toggle bits, the normal CSYNC select and F3 one word later, and the last-packet CSYNC select two words later, derived by rule from Sprite_tm's color_b (`printcart_template_delay()`). The data and CSYNC edges then follow the DCLK edges by a word instead of coming with them.
  - **Stock bus clock**, the only one, set once at boot (`polydye_set_clock` 1 is accepted and changes nothing; board firmware with `POLYDYE_STOCK_ONLY` shuts down with "bus clock removed" for the removed ours 0 and half 2): 40 MHz crystal, integer divider 1, pixel divider 7, written to the LCD_CAM clock register directly because ESP-IDF only allows dividers of 2 and up; no blank cycles around a transfer. On paper 5.714 MHz, but the LCD treats the divider of 1 as 2: the board measured 2.82–2.83 MHz (2026-11-20), so timing, pulse lengths and `polydye_clock nominal_hz` use 2.857 MHz.
  - **Measured bus rate:** every column's DMA transfer is timed on the board clock; `polydye_query_clock`, `cart status` and the add-on report the last one, a few µs of start latency included.
  - **Bus clock check.** On 2026-11-25 the stock clock measured 16.8–18.5 MHz instead of 2.857 MHz after some our-clock spits, intermittently on a switch from our clock to the stock one, and stayed wrong until a USB power cycle (`FIRMWARE_RESTART` didn't clear it); no ink came out at it. That is the crystal's 40 MHz / 2 without the pixel divider of 7 (start latency makes it measure low): our clock sets the LCD clock equal to its source (`lcd_clk_equ_sysclk`), and the stock setting's field-by-field writes evidently didn't always take over that. Now:
    - the clock is set once at boot, and runtime clock switching is gone (the stock-only cleanup); every clock setting (at boot, and around the console's slow mode) resets the LCD_CAM peripheral and writes the whole clock register at once from the clock alone (`printcart_lcd_clock_for_hz()`, `printcart_lcd_clock_stock()`, host-tested), then reads it back, so no setting depends on the one before;
    - before every live run (a pass, a spit test, `cart run`) the board sends 512 zero words with the cartridge pins detached and measures their rate; if it is more than 5 % fast or 8 % slow (dictionary constants `POLYDYE_BUS_HZ_FAST_PCT` / `POLYDYE_BUS_HZ_SLOW_PCT`; start latency makes good runs measure 1.4–2.5 % slow) it sets the clock up again and measures again, up to three set-ups in all, and if it is still off nothing fires: Klipper shuts down with "the cartridge bus clock measured more than 5 % off its setting; nothing fired", and `polydye_query_clock` has the measurement;
    - every live column's time on the bus is checked against the same bounds. Its end is stamped in an interrupt, so other interrupts can make single columns look 16–20 % slow (seen on hardware with a5bfdac, which stopped runs for it): such a column is only counted (`cart status`, and a warning in the log at the end of the run). Three in a row outside the bounds, or one 1.5 times too fast or more (a column no longer than two thirds of its time) (only a wrong clock does that, as the 18.49 MHz failure did), stop the run with "a live column's time on the bus didn't match its clock setting" (`printcart_column_clock()`, host-tested);
    - `cart status` shows the clock checks since power-up: probes, set-ups redone and refusals.
  - **Drive strength:** like stock, level 1 on the ten logic lines and level 3 on F3/F5 (ESP-IDF's default is level 2).
  - **Boost settle:** the first live column must come at least 100 ms after the boost turned on. A pass scheduled sooner shuts Klipper down with a readable reason; the spit test waits by itself.
- **J7 and J4 together are fine.** J7's VBUS is isolated from the board's 5 V in both directions (checklist B5, 2026-11-16): J7 doesn't power the board, and the powered board only leaks a weak ~2.5 V (about 1 kΩ source, most likely the D+ pull-up through J7's protection chip) onto J7's VBUS, which the Pi's 5 V blocks. So the board runs from J4 while J7 goes to the Pi or a PC. If you use a different board, check B5 again: the stock firmware ran J7 as a USB host.

## Bring-up reports

- 2026-11-22, logic analyzer at the cartridge cable: [`docs/bringup/2026-11-22-logic-analyzer`](../docs/bringup/2026-11-22-logic-analyzer/README.md). With no cartridge fitted, every line at the far end of the flat cable matches the firmware's waveform; the cartridge side and the boost rails under load are still open.

## Phase 2 bench results (2026-11-15, cartridge removed, ribbon unplugged)

- **On-chip self-test:**
  - `cart selftest`: all 10 non-fire bits land on the right pins and the bus idles LOW; edge counts on all 12 lines match.
  - `cart selftest fire`: F3/F5 give 14 pulses per column at exactly 1800 ns (6 words), and 3000 ns with `cart pulse 10`.
- **Runs:**
  - free-run: 2000 full-speed columns at 1 kHz;
  - triggered pass: 300 columns at 500 µs;
  - external-clock steps: 5 ticks, 5 columns;
  - slow mode: 20 columns at 20 kHz;
  - all with 0 underruns and 0 overruns.
- **Uno probe:**
  - word-for-word match on all 10 non-fire lines;
  - nozzle data decoded from the external capture matches;
  - column period jitter ±0.2 µs;
  - F3/F5 at 14 pulses per column, 10.5 µs apart.
  - Details: [`tools/arduino_probe/README.md`](../tools/arduino_probe/README.md#results-2026-11-15-firmware-on-firmware-phase2-cartridge).
- **J6 rail:** pin 1 read 12.60 V while live columns ran, unloaded (daughter board not connected). The under-load measurement is part of the first-ink test.

## Phase 1 bench checks (cartridge removed)

1. Boot log shows `cartridge lines LOW, boost off`, the SD mount result and the console prompt.
2. `gpio`: all cartridge lines and `BOOST_EN` read 0.
3. `boost on`, then measure J6 pins 1 and 2 to GND (pin 3). Measured 2026-11-15: 12.6 V and 7.6 V, up from 5 V when off. `boost off` to finish. (Checklist B4 ✅)
4. `led 38 blink` and `led 40 blink`: IO38 drives D6 and IO40 drives D8, both active-high. (A8 ✅)
5. `sd` with and without a card inserted: card detect reads 0 with a card and 1 without (active-low). The card mounts in 4-bit mode. (A9 ✅)
6. With a `config.txt` on the card: `wifi` shows the IP, and `ping polydye.local` answers. If it doesn't connect, `wifi scan` shows whether the network is visible on 2.4 GHz.
