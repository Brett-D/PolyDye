# Message definitions for the PolyDye Klipper MCU link.
#
# gen_dict.py turns this file into the C dispatch tables and the zlib-compressed JSON data dictionary that
# klippy downloads with "identify". Message ids are assigned in list order: responses first, then commands.
# "identify_response" (0) and "identify" (1) have fixed ids in the Klipper protocol.
#
# This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).

IN_SHUTDOWN = 1  # the command is also accepted while the MCU is shut down

# Klipper matches the format of every message it looks up exactly, so never change an existing format: a host
# running an older add-on would fail with "Command format mismatch". Add a new message instead.
RESPONSES = [
    "identify_response offset=%u data=%.*s",
    "config is_config=%c crc=%u is_shutdown=%c move_count=%hu",
    "clock clock=%u",
    "uptime high=%u clock=%u",
    "stats count=%u sum=%u sumsq=%u",
    "shutdown clock=%u static_string_id=%hu",
    "is_shutdown static_string_id=%hu",
    "starting",
    "polydye_status oid=%c flags=%c queued=%c passes=%u late_max=%u faults=%u store_count=%hu store_free=%u",
    "polydye_pass_info oid=%c layer=%hu pass=%hu present=%c columns=%hu cart=%c",
    "polydye_cartridge oid=%c template=%c pulse=%c",
    # line: bus bit of the held line, 255 when none; state as in polydye_set_level, or 3 while the console's
    # `cart level slow` toggles it; remaining: seconds until it goes back to LOW
    "polydye_level oid=%c line=%c state=%c remaining=%hu",
    # stock: the bus clock as in polydye_set_clock (1 the stock firmware's, the only one on board firmware with
    # POLYDYE_STOCK_ONLY; 0 ours and 2 half before); nominal_hz: the rate it should run at; measured_hz: measured from
    # the last column sent (0 before the first)
    "polydye_clock oid=%c stock=%c nominal_hz=%u measured_hz=%u",
    # The last (or current) column run, a pass or a spit test: why it stopped early (fault_static_string_id, a
    # shutdown reason, or "none"), columns sent, warm-up columns not sent, column times it missed with no column
    # ready (underruns) or the bus still busy (overruns), its worst column lateness and its slowest column preparation
    # (render, safety check, DMA setup), both in clock ticks. Board firmware with polydye_query_run.
    "polydye_run oid=%c fault_static_string_id=%hu columns=%u warm_left=%u underruns=%u overruns=%u late_max=%u "
    "fill_max=%u",
    # The last polydye_prewarm burst (board firmware with POLYDYE_PREWARM_WORDS): its state (0 none yet, 1 queued,
    # 2 firing, 3 done, 4 ended early to make way for a pass, a spit test or live ink going off, 5 skipped: live ink
    # off, a spit test, a firmware update, or a pass already queued over its start), the clock its first column was (or
    # is) due, the clock its last column was (or is) due or it ended early, and the columns it fired.
    "polydye_prewarm_state oid=%c state=%c start=%u end=%u columns=%u",
    # The fire gap in bus words (board firmware with POLYDYE_FIRE_GAP_MAX): 0 is the stock timing.
    "polydye_fire_gap oid=%c words=%c",
    # Why the board last reset and since when (board firmware with polydye_query_boot): reason is esp_reset_reason()
    # (ESP-IDF's numbering: 1 power-on, 2 external pin, 3 software, 4 panic, 5 interrupt watchdog, 6 task watchdog,
    # 7 other watchdog, 8 deep sleep, 9 brownout, 10 SDIO, 11 USB, 12 JTAG, 13 eFuse, 14 power glitch, 15 CPU lock-up,
    # 0 unknown); uptime_s since then. From RTC memory, which every reset but a power-on keeps (a brownout may not):
    # boots, this boot's number since power-on (1 after a power-on or when that record was lost), and prev_uptime_s, how
    # long the boot before ran (to within about a second, 0 if unknown). usb_detaches: times the USB connection went
    # down since this boot (unplugged, or the host dropped or reset the port); port_closes: times the host closed the
    # Klipper serial port. Klipper's reset doesn't restart the chip, so none of them change with it: after a lost
    # connection, a long uptime with more usb_detaches means the board stayed up and only USB went.
    "polydye_boot oid=%c reason=%c uptime_s=%u boots=%u prev_uptime_s=%u usb_detaches=%u port_closes=%u",
]

# (format, C handler, flags)
COMMANDS = [
    ("identify offset=%u count=%c", "kl_cmd_identify", IN_SHUTDOWN),
    ("allocate_oids count=%c", "kl_cmd_allocate_oids", 0),
    ("get_config", "kl_cmd_get_config", IN_SHUTDOWN),
    ("finalize_config crc=%u", "kl_cmd_finalize_config", 0),
    ("get_clock", "kl_cmd_get_clock", IN_SHUTDOWN),
    ("get_uptime", "kl_cmd_get_uptime", IN_SHUTDOWN),
    ("emergency_stop", "kl_cmd_emergency_stop", IN_SHUTDOWN),
    ("clear_shutdown", "kl_cmd_clear_shutdown", IN_SHUTDOWN),
    # Resets the board in place (board firmware with POLYDYE_SOFT_RESET): back to the power-up state, unconfigured,
    # without leaving USB. Older firmware restarted the chip, so the board dropped off USB and came back.
    ("reset", "kl_cmd_reset", IN_SHUTDOWN),
    ("config_polydye oid=%c", "kl_cmd_config_polydye", 0),
    ("polydye_query oid=%c", "kl_cmd_polydye_query", IN_SHUTDOWN),
    ("polydye_query_pass oid=%c layer=%hu pass=%hu", "kl_cmd_polydye_query_pass", IN_SHUTDOWN),
    ("polydye_set_mode oid=%c boost=%c live=%c", "kl_cmd_polydye_set_mode", 0),
    # template: 2 black_a, 3 black_b (Sprite_tm's waveform templates), 4 color_b_late (color_b with the stock PolyDye
    # firmware's timing, the default). Board firmware with POLYDYE_STOCK_ONLY refuses the removed 0 color_a, 1 color_b
    # and 5 deskjet (KL_STR_TEMPLATE_REMOVED). Only while idle with live output off (and the boost off before
    # POLYDYE_BOOST_IDLE_S).
    ("polydye_set_template oid=%c template=%c", "kl_cmd_polydye_set_template", 0),
    # F3/F5 fire pulse in bus words, POLYDYE_PULSE_MIN..POLYDYE_PULSE_MAX and at most POLYDYE_PULSE_MAX_NS at the
    # stock bus clock; only while idle with live output off. Pulses shorter than the templates' 6 words end early
    # (POLYDYE_PULSE_MIN 6 on older board firmware).
    ("polydye_set_pulse oid=%c words=%c", "kl_cmd_polydye_set_pulse", 0),
    ("polydye_query_cartridge oid=%c", "kl_cmd_polydye_query_cartridge", IN_SHUTDOWN),
    # Signal check with the cartridge out: holds one non-fire line at a static level for a multimeter.
    # line: cartridge bus bit 0-9 (D1, D2, D3, CSYNC, S2, S4, S1, S5, DCLK, S3; never F3/F5).
    # state: 0 off (always accepted), 1 high, 2 low. Needs the boost on, live output off and nothing queued or
    # printing; back to LOW after POLYDYE_LEVEL_TIMEOUT seconds, and whenever a pass is scheduled or the mode changes.
    ("polydye_set_level oid=%c line=%c state=%c", "kl_cmd_polydye_set_level", 0),
    ("polydye_query_level oid=%c", "kl_cmd_polydye_query_level", IN_SHUTDOWN),
    # Spit test: fires `columns` columns at POLYDYE_SPIT_HZ with no motion (into a paper towel), through the same
    # waveform and safety checks as a pass. pattern: 0 every nozzle, 3 stock (the stock firmware's firing: a random
    # 255/1024 of positions 14-85 of each colour, every column twice; colour templates only; POLYDYE_SPIT_PATTERNS >= 4),
    # 4 random (the stock pattern with the knobs of polydye_set_spit_random; colour templates only;
    # POLYDYE_SPIT_PATTERNS >= 5), 5 bank test (polydye_set_spit_random's first and last position of its colours in
    # turns of `repeat` columns, one position a column, so each fire line pulses at most once a column per selected
    # colour, in that colour's packet; density and per_pulse don't count; colour templates only;
    # POLYDYE_SPIT_PATTERNS >= 6). Board firmware with POLYDYE_STOCK_ONLY
    # refuses the removed 1 mid (positions 14-90) and 2 sparse (KL_STR_SPIT_PATTERN_REMOVED). 1..POLYDYE_SPIT_MAX
    # columns; needs live ink on (armed) and nothing queued or printing. The first column comes at least 100 ms after
    # the boost turned on. Reported as running until done; polydye_cancel stops it.
    ("polydye_spit oid=%c columns=%hu pattern=%c", "kl_cmd_polydye_spit", 0),
    # The spit test with every option (board firmware with POLYDYE_WARM_MAX_NS): polydye_spit with its own column
    # period in us instead of 1 / POLYDYE_SPIT_HZ, and a head
    # warm-up first: warm_columns all-nozzle columns with a warm_words-word pulse (1..POLYDYE_WARM_MAX_WORDS, at most
    # POLYDYE_WARM_MAX_NS at the current clock, and pulse / warm_period_us at most POLYDYE_WARM_MAX_DUTY_PPM) every
    # warm_period_us, the spit's first column a warm period after the last of them. columns may be 0 after a warm-up.
    # Each period must be at least its column on the bus plus 20 us at the current template, pulse and clock; the spit
    # is at most POLYDYE_SPIT_MAX columns at POLYDYE_SPIT_HZ, i.e. 10 s, and the warm-up at most POLYDYE_WARM_MAX_MS
    # (10 s on board firmware without it). Values over 16 bits are refused, not clamped. ext_words must be 0: it was the
    # removed extended spit test's own pulse (KL_STR_SPIT_EXT_REMOVED on board firmware with POLYDYE_STOCK_ONLY).
    ("polydye_spit_run oid=%c columns=%hu pattern=%c ext_words=%c period_us=%hu warm_columns=%hu warm_words=%c "
     "warm_period_us=%hu", "kl_cmd_polydye_spit_run", 0),
    # The random spit pattern's settings (board firmware with POLYDYE_SPIT_PATTERNS >= 5): pattern 4 of polydye_spit and
    # polydye_spit_run is the stock pattern with every knob. density: 0..1024, each position fires with probability
    # density / 1024; repeat: 1..16, each random column sent that many times in a row; colors: 1..7, bit 0 cyan (D1),
    # bit 1 magenta (D2), bit 2 yellow (D3); first..last: Sprite_tm's colour positions 0..111; per_pulse: 0 for
    # density, or 1..12 for exactly that many random heaters (of the selected ones) on every F3 and every F5 pulse.
    # The stock pattern is density 255, repeat 2, colors 7, positions 14..85, per_pulse 0. Kept until Klipper's reset;
    # refused while a spit test runs.
    ("polydye_set_spit_random oid=%c density=%hu repeat=%c colors=%c first=%c last=%c per_pulse=%c",
     "kl_cmd_polydye_set_spit_random", 0),
    # Bus clock: stock 1 is the stock firmware's setup (40 MHz / 1 / 7 on paper; the LCD treats the divider of 1 as 2,
    # so 2.857 MHz), no blank cycles, set once at boot. Board firmware with POLYDYE_STOCK_ONLY has no other clock: it
    # accepts stock=1 (a no-op) and refuses the removed 0 ours and 2 half (KL_STR_CLOCK_REMOVED).
    ("polydye_set_clock oid=%c stock=%c", "kl_cmd_polydye_set_clock", 0),
    ("polydye_query_clock oid=%c", "kl_cmd_polydye_query_clock", IN_SHUTDOWN),
    ("polydye_schedule oid=%c clock=%u period=%u frac=%hu layer=%hu pass=%hu", "kl_cmd_polydye_schedule", 0),
    ("polydye_cancel oid=%c", "kl_cmd_polydye_cancel", IN_SHUTDOWN),
    # Answered with polydye_run, also after a shutdown, so the host can show what stopped a run.
    ("polydye_query_run oid=%c", "kl_cmd_polydye_query_run", IN_SHUTDOWN),
    # A prewarm burst (board firmware with POLYDYE_PREWARM_WORDS), to warm the head during the plastic moves before a
    # layer's ink: `columns` all-nozzle columns of a POLYDYE_PREWARM_WORDS-word pulse, which doesn't eject (so it may
    # fire over the glass bed), every period_us, scheduled like a pass: the first due at `clock` (a late one starts at
    # once), after what's queued before it. It never delays a pass: a pass queued to start before it ends cuts it short,
    # as do a spit test and live ink going off. It needs live ink on; if it can't run (live ink off, a spit test, a
    # firmware update, a pass already queued over its start) it's skipped, not a shutdown: polydye_query_prewarm says
    # what happened. 1..N columns, at most POLYDYE_WARM_MAX_MS, the period fitting the column and within
    # POLYDYE_WARM_MAX_DUTY_PPM (else KL_STR_PREWARM_REFUSED).
    ("polydye_prewarm oid=%c clock=%u columns=%hu period_us=%hu", "kl_cmd_polydye_prewarm", 0),
    ("polydye_query_prewarm oid=%c", "kl_cmd_polydye_query_prewarm", IN_SHUTDOWN),
    # The fire gap (board firmware with POLYDYE_FIRE_GAP_MAX): F5 fires this many bus words later after F3 than the
    # stock timing (0, the default) in passes and spit tests, never in warm-ups or prewarm bursts.
    # 0..POLYDYE_FIRE_GAP_MAX words; only while idle with live output off (else KL_STR_FIRE_GAP_REFUSED), like
    # polydye_set_pulse. Kept until Klipper's reset.
    ("polydye_set_fire_gap oid=%c words=%c", "kl_cmd_polydye_set_fire_gap", 0),
    ("polydye_query_fire_gap oid=%c", "kl_cmd_polydye_query_fire_gap", IN_SHUTDOWN),
    # Answered with polydye_boot, also after a shutdown.
    ("polydye_query_boot oid=%c", "kl_cmd_polydye_query_boot", IN_SHUTDOWN),
]

# Shutdown reasons, sent as static_string_id and shown by Klipper. (C name, text) klippy itself keys only on
# "Command request" (an emergency stop); the others are our own wording.
STATIC_STRINGS = [
    ("KL_STR_COMMAND_REQUEST", "Command request"),
    ("KL_STR_INVALID_COMMAND", "polydye: unknown command from the host"),
    ("KL_STR_PARSER_ERROR", "polydye: malformed command from the host"),
    ("KL_STR_OIDS_ALLOCATED", "polydye: object ids already set up"),
    ("KL_STR_BAD_OID", "polydye: object id out of range"),
    ("KL_STR_CLEAR_NOT_SHUTDOWN", "polydye: clear_shutdown while not shut down"),
    ("KL_STR_HOST_LOST", "polydye: lost contact with the host during a print"),
    ("KL_STR_NO_OBJECT", "polydye: not configured"),
    ("KL_STR_PASS_MISSING", "polydye: pass data has not been uploaded"),
    ("KL_STR_PASS_LATE", "polydye: pass scheduled too late"),
    ("KL_STR_PASS_FAR", "polydye: pass scheduled too far ahead"),
    ("KL_STR_PASS_QUEUE_FULL", "polydye: too many passes queued"),
    ("KL_STR_PASS_ORDER", "polydye: passes scheduled out of order or overlapping"),
    ("KL_STR_PASS_NOT_READY", "polydye: pass was not ready at its start time"),
    ("KL_STR_PASS_PERIOD", "polydye: column period too short for the cartridge"),
    ("KL_STR_CART_MISMATCH", "polydye: pass data is for a different cartridge type"),
    ("KL_STR_PLAYER_FAULT", "polydye: cartridge driver fault"),
    ("KL_STR_LIVE_REFUSED", "polydye: live output refused (boost off, disarmed on the board, or driver not ready)"),
    ("KL_STR_UPDATING", "polydye: board firmware update in progress"),
    ("KL_STR_TEMPLATE_REFUSED", "polydye: cartridge template can only change while PolyDye is off and idle"),
    ("KL_STR_PULSE_REFUSED", "polydye: fire pulse must be 3-12 words and can only change while PolyDye is off and "
                             "idle"),
    ("KL_STR_LEVEL_REFUSED", "polydye: signal check needs a non-fire line, the boost on, live output off, and "
                             "nothing printing or queued"),
    ("KL_STR_SPIT_REFUSED", "polydye: spit test needs live ink on, nothing printing or queued, and at most 10 s"),
    ("KL_STR_SPIT_RUNNING", "polydye: pass scheduled during a spit test"),
    ("KL_STR_CLOCK_REFUSED", "polydye: bus clock can only change while PolyDye is off and idle"),
    ("KL_STR_BOOST_SETTLING", "polydye: live ink less than 100 ms after the boost turned on"),
    ("KL_STR_PULSE_TOO_LONG", "polydye: fire pulse would be longer than 2.9 us at this bus clock"),
    ("KL_STR_BOARD_RESTART", "polydye: the board is restarting"),
    ("KL_STR_SPIT_PERIOD_REFUSED", "polydye: spit column period shorter than the column needs, or the spit too long"),
    ("KL_STR_SPIT_WARM_REFUSED", "polydye: warm-up needs a pulse of at most 2.9 us, at most 0.58 % heater duty, a "
                                 "period its column fits and at most 30 s"),
    # Why the cartridge driver stopped a run (KL_STR_PLAYER_FAULT before these, and still for a pass that ended early).
    ("KL_STR_NO_FAULT", "none"),
    ("KL_STR_FAULT_NOT_READY", "polydye: cartridge driver fault: a column wasn't ready at its time (columns prepared "
                               "too slowly)"),
    ("KL_STR_FAULT_BUS_BUSY", "polydye: cartridge driver fault: a column was due while the bus was still sending the "
                              "previous one"),
    ("KL_STR_FAULT_BUS_STUCK", "polydye: cartridge driver fault: bus stuck, a column never finished sending"),
    ("KL_STR_FAULT_DISARMED", "polydye: cartridge driver fault: live output no longer armed"),
    ("KL_STR_FAULT_LATE", "polydye: cartridge driver fault: a column started too late"),
    ("KL_STR_FAULT_CHECK", "polydye: cartridge driver fault: a column failed the waveform safety check"),
    ("KL_STR_FAULT_DMA", "polydye: cartridge driver fault: DMA setup of a column failed"),
    ("KL_STR_FAULT_ATTACH", "polydye: cartridge driver fault: the cartridge bus couldn't be attached"),
    ("KL_STR_SPIT_RANDOM_REFUSED", "polydye: random spit pattern settings out of range, or set during a spit test"),
    ("KL_STR_BUS_CLOCK_WRONG", "polydye: the cartridge bus clock measured more than 5 % off its setting; nothing "
                               "fired (polydye_query_clock has the measurement)"),
    ("KL_STR_FAULT_CLOCK", "polydye: cartridge driver fault: a live column's time on the bus didn't match its clock "
                           "setting"),
    # Settings removed in the stock-only cleanup (board firmware with POLYDYE_STOCK_ONLY); the add-on refuses them first.
    ("KL_STR_TEMPLATE_REMOVED", "polydye: cartridge template removed: only color_b_late, black_a and black_b are left "
                                "(update the add-on)"),
    ("KL_STR_CLOCK_REMOVED", "polydye: bus clock removed: only the stock clock is left (update the add-on)"),
    ("KL_STR_SPIT_PATTERN_REMOVED", "polydye: spit pattern removed: only all, stock and random are left (update the "
                                    "add-on)"),
    ("KL_STR_SPIT_EXT_REMOVED", "polydye: the extended spit test was removed (update the add-on)"),
    ("KL_STR_PREWARM_REFUSED", "polydye: prewarm burst needs a column or more, at most 30 s, a period its column fits "
                               "and at most 0.58 % heater duty"),
    ("KL_STR_FIRE_GAP_REFUSED", "polydye: fire gap must be 0-48 words and can only change while PolyDye is off and "
                                "idle"),
]

CONSTANTS = {
    "MCU": "esp32s3-polydye",
    "CLOCK_FREQ": 10000000,
    "STATS_SUMSQ_BASE": 256,
    "POLYDYE_NOZDATA_SIZE": 42,
    # Sprite_tm's bus rate, the removed "ours" clock: kept for add-ons that read it. Runs use the stock clock
    # (2.857 MHz) only.
    "POLYDYE_BUS_HZ": 3333333,
    "POLYDYE_PULSE_MIN": 3,        # polydye_set_pulse range (PRINTCART_MIN_FIRE_WORDS; 6 on older board firmware)
    "POLYDYE_PULSE_MAX": 12,
    "POLYDYE_PULSE_MAX_NS": 2900,  # longest fire pulse for live ink, whatever the bus clock
    "POLYDYE_WARM_MAX_WORDS": 12,  # polydye_spit_run's warm-up pulse: 1..N words (2 before the warm-up took any pulse)
    "POLYDYE_WARM_MAX_NS": 2900,   # and at most this long at the current clock (750 before)
    "POLYDYE_WARM_MAX_DUTY_PPM": 5800,  # and warm-up pulse / warm-up period at most this many millionths (no limit
                                        # before, with pulses of at most 0.75 us)
    "POLYDYE_WARM_MAX_MS": 30000,  # a warm-up lasts at most this long (10 s before, without the constant)
    # The stock baseline only: the stock bus clock, set once at boot, and templates color_b_late, black_a and black_b.
    # The ours and half clocks, runtime clock switching, the color_a, color_b and deskjet templates, the mid and sparse
    # spit patterns, the extended spit test (polydye_spit_ext) and polydye_check_clock were removed; older board
    # firmware had them (POLYDYE_BUS_CLOCKS, POLYDYE_TEMPLATES, POLYDYE_PULSE_MAX_EXT_NS, POLYDYE_SPIT_EXT_MAX).
    "POLYDYE_STOCK_ONLY": 1,
    "POLYDYE_SOFT_RESET": 1,       # `reset` keeps the board on USB; older board firmware restarted the chip
    "POLYDYE_LEVEL_TIMEOUT": 300,  # seconds a polydye_set_level line stays held
    "POLYDYE_SPIT_HZ": 1000,       # polydye_spit column rate
    "POLYDYE_SPIT_MAX": 10000,     # polydye_spit columns at most (10 s)
    "POLYDYE_SPIT_PATTERNS": 6,    # polydye_spit pattern numbers 0..N-1 (1 and 2 refused with POLYDYE_STOCK_ONLY);
                                   # older board firmware has 5 (no bank test), 4 (2 without the constant)
    # Before every live run the board measures the bus clock it just set and fires nothing (KL_STR_BUS_CLOCK_WRONG)
    # if it is more than FAST_PCT % fast or SLOW_PCT % slow; each live column is held to the same bounds
    # (KL_STR_FAULT_CLOCK). Older board firmware has no such check and no constants.
    "POLYDYE_BUS_HZ_FAST_PCT": 5,
    "POLYDYE_BUS_HZ_SLOW_PCT": 8,
    # Board firmware with this constant takes polydye_set_template, polydye_set_pulse and polydye_set_clock with the
    # boost on (only live output must be off; older firmware wanted the boost off too), so the add-on can keep the boost
    # on between tests as the stock firmware keeps it on from boot. A boost left on with live output off and nothing
    # running goes off after this many seconds; a shutdown or the host going away turns it off at once.
    "POLYDYE_BOOST_IDLE_S": 1800,
    # polydye_prewarm's pulse, fixed in the firmware: every nozzle at 1 word (0.35 us at the stock clock) left no mark
    # even on a hot head, 2 words (0.70 us) did. Board firmware without polydye_prewarm has no constant.
    "POLYDYE_PREWARM_WORDS": 1,
    # polydye_set_fire_gap's range, 0..N words (16.8 us at the stock clock): F3 and F5 share the boost rail, and the
    # stock timing starts F5 0.7 us after F3 ends. With the longest pulse and gap a column still fits the stock pass
    # period. Board firmware without polydye_set_fire_gap has no constant.
    "POLYDYE_FIRE_GAP_MAX": 48,
}
