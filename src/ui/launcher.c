// SPDX-License-Identifier: GPL-3.0-or-later
#include "launcher.h"
#include "chrome.h"
#include "fonts.h"
#include "gfx.h"
#include "icons.h"
#include "inbox.h"
#include "route.h"
#include "ui.h"

// ---- apps: pages of 3 x 3 tiles and a dock of four ----
typedef struct { const char *name; uint8_t icon; color_t color; uint8_t id; } app_t;
static const app_t apps[] = {
	{ "DIGITAL", IC_P25, C_PURPLE, A_DV }, { "SCOPE", IC_SCOPE, C_GREEN, A_SCOPE }, { "SCAN", IC_SCAN, C_RED, A_SCAN },
	{ "CONTACTS", IC_CONTACTS, C_BLUE, A_CONTACTS }, { "ZONES", IC_ZONES, C_TEAL, A_ZONES },
	{ "CHANNELS", IC_CHANNELS, C_GREEN, A_CHANNELS }, { "RECENT", IC_RECENT, C_ORANGE, A_RECENT },
	{ "APRS", IC_APRS, C_GREEN, A_APRS }, { "SAT", IC_SAT, C_ORANGE, A_SAT },
	{ "WEATHER", IC_WEATHER, C_CYAN, A_WEATHER }, { "REPEATERS", IC_REPEAT, C_TEAL, A_REPEAT }, { "FM", IC_FM, C_PINK, A_FM },	// 1.7: the word whole ("REPEAT")
	{ "PAGER", IC_PAGER, C_PURPLE, A_PAGER }, { "DUAL", IC_DUAL, C_ORANGE, A_DUAL }, { "CLOCK", IC_RECENT, C_BLUE, A_CLOCK },
	{ "SIGNALS", IC_PAGER, C_ORANGE, A_SIGNALS }, { "HUNT", IC_SCAN, C_RED, A_HUNT }, { "GAMES", IC_GAME, C_GREEN, A_GAME }, { "TOOLS", IC_TOOLS, C_GRAY, A_TOOLS }, { "GPS", IC_GPS, C_BLUE, A_GPS }, { "CB", IC_RADIO, C_ORANGE, A_CB },
	{ "IMAGES", IC_IMAGE, C_TEAL, A_IMAGES },	// last, so the website's hide mask keeps its bits (EA7JRS, PR #123: SSTV and SSDV)
	{ "MESSAGES", IC_MAIL, C_GREEN, A_MSGS },	// EA7JRS: the inbox, APRS messages, the Pager, Text (after SSTV: the bits before keep theirs)
	{ "RSONDE", IC_SONDE403, C_CYAN, A_SONDE },
	{ "ISM433", IC_ISM433, C_ORANGE, A_ISM433 },
};
static const app_t dock[] = {
	{ "CALL", IC_PHONE, C_GREEN, A_CALL }, { "TEXT", IC_CHAT, C_PURPLE, A_TEXT }, { "RADIO", IC_RADIO, C_BLUE, A_NONE },
	{ "SETUP", IC_SETTINGS, C_GRAY, A_NONE },
};
#define NAPPS ((int)(sizeof apps / sizeof apps[0]))
// The website's builder can leave apps off the app screen: it finds "WXAPPS" in the image and sets the mask after it
// (bit i hides apps[i]). Hidden apps still work from their keys; they are only left off the grid.
static const volatile struct { char magic[8]; uint32_t hide; } appmask = { "WXAPPS", 0 };
static struct {
	int selected, last_page, visible_count;
	uint8_t visible[NAPPS];
} launcher = { .last_page = -1, .visible_count = -1 };
static void vis_init(void) { launcher.visible_count = 0; for (int i = 0; i < NAPPS; i++) if (!(appmask.hide >> i & 1)) launcher.visible[launcher.visible_count++] = (uint8_t)i; if (!launcher.visible_count) { for (int i = 0; i < NAPPS; i++) launcher.visible[i] = (uint8_t)i; launcher.visible_count = NAPPS; } }
#define NV (launcher.visible_count < 0 ? (vis_init(), launcher.visible_count) : launcher.visible_count)
#define APP(i) apps[launcher.visible[i]]
#define PAGE 9
#define NPAGES ((NV + PAGE - 1) / PAGE)

static void tile(int i)
{
	int sel = i == launcher.selected;
	if (i >= NV) {
		// Eric (#93): the tiles 5 px in from the dock's sides, as at the top and bottom; the selected one keeps its
		// colour and white icon, with a ring round it in the theme's ring colour (C_RING: yellow on Outdoor)
		int k = i - NV, cx = 30 + k * 160 / 3, y = 266;
		color_t c = dock[k].color;
		gfx_tile(cx - 19, y - 1, 38, 38, 10, sel ? 3 : 1, sel ? C_RING : C_GROUP, c, C_GROUP, icons_small[dock[k].icon], 9, 9, ICON_SMALL, C_WHITE);
		return;
	}
	int page = i / PAGE, k = i - page * PAGE;
	int cx = 37 + (k % 3) * 73, y = 27 + (k / 3) * 73;	// rows 73 apart: the page dots get their own line
	color_t under = C_BG, c = APP(i).color, ring = sel ? C_RING : under, row[60];
	int t = sel ? 3 : 1, nb = APP(i).id == A_MSGS ? inbox_unread() : 0;	// EA7JRS: the new messages, a red badge on the corner
	char b[4] = { (char)(nb > 9 ? '9' : '0' + nb), (char)(nb > 9 ? '+' : 0), 0, 0 };
	gfx_item_t bi = { &f_tiny, (int16_t)(cx + 23 - gfx_text_w(&f_tiny, b) / 2), (int16_t)(y - 2), C_WHITE, b };
	const uint8_t *m = icons[APP(i).icon];
	// the tile, its ring (Eric, #93), its icon and the badge, a row at a time made in RAM and written once: the page
	// turned, each tile is written over the other page's (no clear first, no icon or badge drawn over it after: no blink)
	for (int j = -4; j < 54; j++) {		// rows from the badge's top (y - 5) to the tile's bottom (y + 53)
		for (int q = 0; q < 60; q++) row[q] = under;
		if (j >= 0) {
			int e = j < 14 ? j : 53 - j < 14 ? 53 - j : 14;
			gfx_round_row_over(row, 54, 14, e, ring);
			if (j >= t && j < 54 - t) { int ei = j - t < 14 - t ? j - t : 53 - t - j < 14 - t ? 53 - t - j : 14 - t; gfx_round_row_over(row + t, 54 - 2 * t, 14 - t, ei, c); }
			if (j >= 12 && j < 12 + ICON_SIZE)
				for (int q = 0; q < ICON_SIZE; q++) {
					uint8_t v = m[(j - 12) * ((ICON_SIZE + 1) / 2) + q / 2], al = (q & 1) ? (v & 15) : (v >> 4);
					if (al) row[12 + q] = gfx_blend(C_WHITE, c, al);
				}
		}
		if (nb && j < 14) {
			int e = j + 4 < 9 ? j + 4 : 13 - j < 9 ? 13 - j : 9;
			gfx_round_row_over(row + 41, 18, 9, e, C_RED);
			gfx_text_row(row, cx - 27, y - 1 + j, 60, &bi, 1);
		}
		gfx_row(cx - 27, y - 1 + j, row, 60);
	}
	// the name in a box as wide as the slot, painted whole: turning the page writes it over the other page's name
	gfx_text_box(&f_tiny, cx - 36, y + 54, 73, f_tiny.h, 36 - gfx_text_w(&f_tiny, APP(i).name) / 2, 0, APP(i).name, sel ? C_TEXT : C_DIM, under);

}

static void dock_draw(void)
{
	gfx_round(7, 261, 206, 46, 14, C_GROUP, C_BG);	// tile radius 9 + the 5px gap
	for (int k = 0; k < 4; k++) tile(NV + k);
}

// a page of tiles and its dots, each tile painted whole over the page before (an empty slot cleared): turning the page
// leaves the top bar and the dock alone and doesn't clear the screen first (it blinked whole)
static void apps_page(int page)
{
	for (int k = 0; k < PAGE; k++) {
		int i = page * PAGE + k;
		if (i < NV) tile(i);
		else gfx_fill(37 + (k % 3) * 73 - 36, 27 + (k / 3) * 73 - 5, 73, 59 + f_tiny.h, C_BG);
	}
	for (int p = 0; p < NPAGES; p++)
		gfx_round(SAFE_W / 2 - NPAGES * 6 + p * 12 + 3, 250, 6, 6, 3, p == page ? C_TEXT : C_SEP, C_BG);
}
void apps_draw(void)
{
	int page = launcher.selected < NV ? launcher.selected / PAGE : (launcher.last_page < 0 ? 0 : launcher.last_page);
	gfx_fill(0, 0, SAFE_W, SAFE_H, C_BG);
	status_bar();
	apps_page(page);
	dock_draw();
}


void ui_demo_open(int i)
{
	if (i == 999) { ui_open_about(); return; }	// tests: the About screen (EA7JRS)
	if (i == 998) { ui_open_settings_root(); return; }	// tests: Settings
	if (i >= 200 && i < 200 + A_NONE) { open_app(i - 200); return; }	// any app by its number (tests)
	if (i >= 100) {			// a tool: 100 graph, 101 tone scan, 102 Morse, 103 S-meter, 104 waypoints, 105 DTMF, 106 WIRES-X, 107 network, 108 reference, 109 radio check, 110 DMR check
		static const uint8_t t[] = { A_RSSI, A_TONE, A_MORSE, A_SMETER, A_WAYPT, A_DTMF, A_WIRESX, A_NET, A_REF, A_RADIOCHK, A_DMRCHK };
		if (i - 100 < (int)sizeof t) open_app(t[i - 100]);
		return;
	}
	if (i < 0 || i == NAPPS + 2) { ui_open_home(); return; }
	if (i >= NAPPS + 4) return;
	launcher.selected = i;
	if (i == NAPPS + 3) { ui_open_settings_root(); }
	else open_app(i < NAPPS ? apps[i].id : dock[i - NAPPS].id);
}
void apps_key(int k)
{
	int old = launcher.selected, page = launcher.selected < NV ? launcher.selected / PAGE : (launcher.last_page < 0 ? 0 : launcher.last_page);
	if (k == K_BACK) { ui_open_home(); return; }
	if (k == K_OK) {
		if (launcher.selected == NV + 3) { ui_open_settings_root(); }
		else if (launcher.selected == NV + 2) { ui_open_home(); }	// RADIO: back home
		else open_app(launcher.selected < NV ? APP(launcher.selected).id : dock[launcher.selected - NV].id);
		return;
	}
	if (k >= K_1 && k <= K_9) {
		int i = page * PAGE + (k - K_1);
		if (i < NV) { launcher.selected = i; open_app(APP(i).id); return; }
	} else if (k == K_0) launcher.selected = page + 1 >= NPAGES ? 0 : (page + 1) * PAGE;
	// UV-32 moves: P1 / P2 left and right through the tiles and the dock; Up / Down a row (the top row's Up and the
	// dock's Down turn the page)
	else if (k == K_P2) launcher.selected = (launcher.selected + 1) % (NV + 4);
	else if (k == K_P1) launcher.selected = (launcher.selected + NV + 3) % (NV + 4);
	else if (k == K_DOWN && launcher.selected < NV) {
		int pg = launcher.selected / PAGE, col = (launcher.selected - pg * PAGE) % 3;
		launcher.selected = launcher.selected + 3 < NV && (launcher.selected + 3) / PAGE == pg ? launcher.selected + 3 : NV + (col > 3 ? 3 : col);
	} else if (k == K_DOWN) launcher.selected = page + 1 >= NPAGES ? 0 : (page + 1) * PAGE;
	else if (k == K_UP && launcher.selected >= NV) {
		int pg = page, c = launcher.selected - NV > 2 ? 2 : launcher.selected - NV, t = pg * PAGE + 6 + c;
		while (t >= NV && t >= pg * PAGE + 3) t -= 3;
		if (t < NV) launcher.selected = t;
	} else if (k == K_UP) {
		int pg = launcher.selected / PAGE;
		if (launcher.selected - pg * PAGE >= 3) launcher.selected -= 3;
		else launcher.selected = pg ? (pg - 1) * PAGE : ((NV - 1) / PAGE) * PAGE;
	}
	int npage = launcher.selected < NV ? launcher.selected / PAGE : page;
	if (launcher.selected < NV) launcher.last_page = npage;
	if (npage != page && launcher.selected < NV) { apps_page(npage); if (old >= NV) tile(old); return; }	// (the tiles only, and the dock's ring if it left it)
	if (old != launcher.selected) { tile(old); tile(launcher.selected); }	// (#93: a tile is drawn whole, its ring or none, so the dock stays)
}


void launcher_reset_selection(void) { launcher.selected = 0; }
