##
## PolyDye cartridge bus decoder for sigrok (sigrok-cli, PulseView), DSView and ATK-Logic.
## Part of polydye-firmware. SPDX-License-Identifier: GPL-3.0-or-later (see NOTICE.md).
##

'''
The PolyDye board drives an HP 63/302/123/803 inkjet cartridge with 12 bus lines: DCLK, the S1-S5 selects, CSYNC,
the D1-D3 nozzle data (active LOW) and the F3/F5 fire triggers, at the stock firmware's bus clock (2.857 MHz). Each
column is 14 packets, each sent from a waveform template (color_b_late, black_a, black_b) with a fire pulse of 6-12
bus words.
On the daughter board, each F3/F5 trigger switches the high rail onto the cartridge's PWRA/PWRB: a pulse that rises
with the trigger and lasts as long as the pulse limiter and the load let it.

This decoder splits the bus into packets at DCLK, measures the bus word period from DCLK, decodes the nozzle
data of each packet, shows the CSYNC and fire pulses, and flags every edge that isn't where the selected template
puts it (Timing annotations), F3/F5 triggers of the wrong length or over the 2.9 us live-ink limit, PWRA/PWRB
pulses that don't rise with their trigger or last longer than the fire window, and columns that don't have 14
packets.

Only DCLK is required. tools/la_check.py in polydye-firmware identifies unknown channels from a CSV export.
'''

from .pd import Decoder
