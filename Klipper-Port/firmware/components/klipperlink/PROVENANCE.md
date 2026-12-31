# Provenance of the Klipper protocol core

`kl_core.c`, `gen_dict.py`, `include/kl_types.h` and `test/` in this folder (December 2026) replace an earlier core
that had been ported from Klipper's GPLv3 MCU code. They are an independent rewrite, done by AI coding agents (Claude
Opus 5.5, model `claude-opus-5.5`, in GitHub Copilot) working for Brett-D:

- **The specification.** One agent, working from the old code, wrote a behaviour specification of the wire
  protocol: framing, CRC and VLQ as mathematical definitions, receive rules, dispatch, the standard commands,
  shutdown, stats, the generator's inputs and outputs, and byte transcripts. It contains no code. The coordinating
  agent, which had worked on the old code, added an addendum and chose the inputs listed next.
- **The new files.** A second agent, in a separate context, wrote them. It was given only that specification and
  addendum (`SPEC.md`, `ADDENDUM.md`, which the comments cite but which aren't in this repository), our API header
  `klipperlink.h`, the message list `kl_messages.py`, the component's `CMakeLists.txt`, and Klipper's
  `docs/Protocol.md` and `docs/MCU_Commands.md`. It wasn't given the old code or Klipper's source, and it was told
  not to read them or use the web. Its tools weren't otherwise restricted; its recorded tool calls read only those
  inputs and its own output.
- **Training data.** The model may have seen Klipper's public source in training, so the separation alone doesn't
  show that no Klipper code was reproduced. The comparison below is the evidence for that.
- **The comparison.** A third agent, of the same model, compared the new files with Klipper at commit 29d4ec2: all of
  `src/`, `scripts/buildcommands.py`, `klippy/msgproto.py`, `serialhdl.py`, `mcu.py`, `clocksync.py` and
  `klippy/chelper/`, and for comments and strings also `docs/`. It used scripts for exact token runs of 12 or more,
  identifier-blind runs (names, numbers and strings replaced) of 24 and of 16 tokens or more, whole lines, comments of
  4 or more words, strings of 8 or more characters, 8-word runs of comment and string text, and `#define` and enum
  names with our `KL_` prefix removed. Then it read the main Klipper files side by side with ours. It found no copied
  or translated text and no ported structure: only protocol strings, include lists, generic syntax and one 28-token
  identifier-blind run, the usual VLQ decoding loop. The same checks on the old core and its types header found 4
  copied and 6 ported items.
- **Its limits.** It covers that one Klipper commit, not other versions or forks. It doesn't detect runs shorter than
  those windows, or structural likeness that the side-by-side reading missed. It shows that these files don't
  reproduce Klipper's code at those thresholds; it doesn't prove how they were written.
- **What the core shares with Klipper** is what interoperating with klippy needs: message formats and ids, constants,
  framing, CRC and VLQ, and observable behaviour such as ACK/NAK, resync, `is_shutdown` and the stats units. The
  specification also kept a few undocumented behaviours of the old core, such as NAK suppression after a framing
  error and the stats sum-of-squares tiers, as behaviour, not code.
- **The other files** here (`klipperlink.h`, `kl_messages.py`, `kl_polydye.c`), `main/klipper_link.c` and the host
  simulator `test/host/kl_sim.c` were kept from before. The same agent compared them the same way (token runs, lines
  and a side-by-side reading) and found no Klipper text or ported structure, after five shutdown texts that matched
  Klipper's were reworded.
- The only Klipper text kept is the shutdown reason "Command request". klippy's `extras/error_mcu.py` matches on it
  to explain an emergency stop.