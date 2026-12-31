// Waveform templates for HP 63/302/123/803 cartridges.

/*
 * ----------------------------------------------------------------------------
 * "THE BEER-WARE LICENSE" (Revision 42):
 * Jeroen Domburg <jeroen@spritesmods.com> wrote this file. As long as you retain 
 * this notice you can do whatever you want with this stuff. If we meet some day, 
 * and you think this stuff is worth it, you can buy me a beer in return. 
 * ----------------------------------------------------------------------------
 */
// SPDX-License-Identifier: Beerware AND LicenseRef-NCL-1.0. Sprite_tm's code is under the Beer-ware licence above; PolyDye's changes and additions are under NCL-1.0 (see NOTICE.md).

// The template data is from Spritetm/printercart_simple, components/printcart/printcart_buffer_filler.c.
// To decode or change these waveforms, see tools/waveform_editor.html in that repository.
// One template word is one bus clock (300 ns at 3.333 MHz). F3 and F5 are each high for 6 words (1.8 us).

#include "printcart_templates.h"

static const uint16_t waveform_tpl_color_b[]={
	0x0,0xc000,0xc101,0xc141,0x42,0x2,0x4101,0x4111,0x12,0x4002,0x4101,0x4301,0x602,0x4402,0x4501,0x4521,0x422,0x402,0x4000,0x4000,0x4080,0x880,0x800,0x800,0x800,0x800,0x800
};
static const uint16_t waveform_tpl_black_a[]={
	0x0,0xc001,0xc101,0xc142,0x42,0xc001,0xc101,0xc112,0x12,0x4001,0x4101,0x4302,0x602,0x401,0x501,0x522,0x422,0x402,0x4000,0x4000,0x4080,0x880,0x800,0x800,0x800,0x800,0x800
};
static const uint16_t waveform_tpl_black_b[]={
	0x0,0xc000,0xc101,0xc141,0x42,0x2,0xc101,0xc111,0x12,0x4002,0x4101,0x4301,0x602,0x402,0x501,0x521,0x422,0x402,0x4002,0x4000,0x4080,0x880,0x800,0x800,0x800,0x800,0x800
};

// Sprite's notes: color_a is old and duplicates lines on the 2nd colour cartridge, color_b works on it;
// black_a is old and works on the b/w cartridge, black_b is for the new b/w cartridge.
// PolyDye: color_a and PolyDye's deskjet were removed (stock baseline). color_b is kept as the base color_b_late is
// derived from, not to be selected itself (printcart_template_selectable()).
const printcart_template_t printcart_templates[PRINTCART_TEMPLATE_COUNT]={
	[PRINTCART_TPL_COLOR_A]={"color_a", 0, 0},
	[PRINTCART_TPL_COLOR_B]={"color_b", waveform_tpl_color_b, sizeof(waveform_tpl_color_b)/2},
	[PRINTCART_TPL_BLACK_A]={"black_a", waveform_tpl_black_a, sizeof(waveform_tpl_black_a)/2},
	[PRINTCART_TPL_BLACK_B]={"black_b", waveform_tpl_black_b, sizeof(waveform_tpl_black_b)/2},
	// PolyDye: derived from color_b at build time (printcart_template.c), so no words here.
	[PRINTCART_TPL_COLOR_B_LATE]={"color_b_late", 0, 0},
	[PRINTCART_TPL_DESKJET]={"deskjet", 0, 0},
};

bool printcart_template_selectable(printcart_template_id_t id)
{
	return id==PRINTCART_TPL_COLOR_B_LATE || id==PRINTCART_TPL_BLACK_A || id==PRINTCART_TPL_BLACK_B;
}
