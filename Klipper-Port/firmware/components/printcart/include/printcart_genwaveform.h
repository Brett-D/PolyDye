/*
These are routines that manage the waveforms for firing all the nozzles of the cartridge once,
to essentially fire a 'row' of ink drops. You use this by allocating an uint8_t-sized buffer of
PRINTCART_NOZDATA_SZ to contain the nozzle data. Clear it by setting all elements to 0, then 
use printcart_fire_nozzle_color or printcart_fire_nozzle_mono to enable firing a nozzle. 
Finally, feed the nozzle data to printcart_generate_waveform to generate the actual waveform that
needs to be sent to the cartridge.
*/

/*
 * ----------------------------------------------------------------------------
 * "THE BEER-WARE LICENSE" (Revision 42):
 * Jeroen Domburg <jeroen@spritesmods.com> wrote this file. As long as you retain 
 * this notice you can do whatever you want with this stuff. If we meet some day, 
 * and you think this stuff is worth it, you can buy me a beer in return. 
 * ----------------------------------------------------------------------------
 */
// SPDX-License-Identifier: Beerware AND LicenseRef-NCL-1.0. Sprite_tm's code is under the Beer-ware licence above; PolyDye's changes and additions are under NCL-1.0 (see NOTICE.md).

// Ported to PolyDye from Spritetm/printercart_simple, components/printcart/printcart_genwaveform.h.
// See printcart_genwaveform.c for the list of changes.

#pragma once

#include <stdint.h>

//Size of the nozzle data, in bytes
#define PRINTCART_NOZDATA_SZ (14*3)

//Colors, for printcart_fire_nozzle_color
#define PRINTCART_COLOR_C 0
#define PRINTCART_COLOR_M 1
#define PRINTCART_COLOR_Y 2

//Nozzle counts: 3 colour rows of 84 nozzles (Sprite's example uses rows 14..97 of the 112 addressable
//positions), and 2 black rows of 168 positions (the first and last 2 of each row are not connected).
#define PRINTCART_COLOR_POSITIONS 112
#define PRINTCART_BLACK_POSITIONS 168

//Bus bits (LCD_CAM data line n = bit n). These match the PolyDye wiring (board_pins.h).
#define PRINTCART_OUT_D1 (1<<0)
#define PRINTCART_OUT_D2 (1<<1)
#define PRINTCART_OUT_D3 (1<<2)
#define PRINTCART_OUT_CSYNC (1<<3)
#define PRINTCART_OUT_S2 (1<<4)
#define PRINTCART_OUT_S4 (1<<5)
#define PRINTCART_OUT_S1 (1<<6)
#define PRINTCART_OUT_S5 (1<<7)
#define PRINTCART_OUT_DCLK (1<<8)
#define PRINTCART_OUT_S3 (1<<9)
#define PRINTCART_OUT_F3 (1<<10)
#define PRINTCART_OUT_F5 (1<<11)

//Template bits that differ from the output bits.
#define PRINTCART_TP_BIT_TOGGLE1 (1<<0)
#define PRINTCART_TP_BIT_TOGGLE2 (1<<1)
#define PRINTCART_TP_CSYNC_LAST (1<<14)
#define PRINTCART_TP_CSYNC_NORM (1<<15)

/*
In the nozzle data array `l`, this enables the `p`'th nozzle from the top of the row of nozzles with color 
`color` to fire.
*/
void printcart_fire_nozzle_color(uint8_t *l, int p, int color);

/*
In the nozzle data array `l` , this function sets the enable bit for the `p`'th nozzle from the top 
of the inkjet nozzles in row `row`. The black cartridge has two rows, the 2nd one is slightly offset in the X 
direction and interleaved with the 1st (offset by half a nozzle). Note that the 2 first and last nozzles 
of each 168-nozzle row are not connected (giving a total of 324 nozzles in the combined two rows).
*/
void printcart_fire_nozzle_black(uint8_t *l, int p, int row);

/*
Use the nozzle data in `nozdata` combined with the waveform template `tp` which has a length of `l` 16-bit 
elements, generate the waveform to send to the printer cartridge and put it in the buffer `w`. Returns the 
amount of elements used in buffer `w`, which is always 14*(l+8) words: 14 packets of `l` template words
followed by 8 idle (zero) words. Make sure `w` is sized accordingly.

PolyDye port: `w` is written in output order, ready for the ESP32-S3 LCD_CAM 16-bit i80 bus.
*/
int printcart_generate_waveform(uint16_t *w, const uint16_t *tp, const uint8_t *nozdata, int l);

//Number of words printcart_generate_waveform() writes for a template of `l` words.
#define PRINTCART_WAVEFORM_WORDS(l) (14*((l)+8))
