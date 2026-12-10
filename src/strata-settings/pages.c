// SPDX-License-Identifier: GPL-3.0-or-later
/* The fifteen pages, in DESIGN.md §3.9 order; ids match the lens's "#" rows. */
#include "settings.h"

struct page pages[] = {
	{ "network", "NETWORK", "wifi wlan wireless internet ethernet wired hidden airplane ip dns", page_network,
	  network_shown, network_hidden, NULL, NULL },
	{ "bluetooth", "BLUETOOTH", "pair headset mouse keyboard speaker", page_bluetooth, bluetooth_shown,
	  bluetooth_hidden, NULL, NULL },
	{ "display", "DISPLAY", "screen resolution scale monitor projector rotate mirror night light warm blue", page_display, display_shown,
	  NULL, NULL, NULL },
	{ "sound", "SOUND", "volume speaker headphones microphone audio output input", page_sound, sound_shown, NULL,
	  NULL, NULL },
	{ "appearance", "APPEARANCE", "theme accent dark light colour color text size cursor", page_appearance,
	  appearance_shown, NULL, NULL, NULL },
	{ "performance", "PERFORMANCE", "low-end visual mode animations motion lite still full zram logs prefetch speed mitigations",
	  page_performance, performance_shown, NULL, NULL, NULL },
	{ "keyboard", "KEYBOARD & MOUSE", "layout keymap language repeat shortcuts keys touchpad tap scroll pointer caps",
	  page_input, input_shown, NULL, NULL, NULL },
	{ "accessibility", "ACCESSIBILITY", "screen reader orca high contrast text size motion cursor sticky slow keys typing", page_access,
	  access_shown, NULL, NULL, NULL },
	{ "power", "POWER", "battery suspend sleep lid lock power button", page_power, power_shown, NULL, NULL, NULL },
	{ "printers", "PRINTERS", "print printer cups", page_printers, printers_shown, NULL, NULL, NULL },
	{ "users", "USERS", "account password user login people autologin administrator computer name hostname",
	  page_users, users_shown, NULL, NULL, NULL },
	{ "updates", "UPDATES", "update upgrade security packages apt", page_updates, updates_shown, NULL, NULL, NULL },
	{ "software", "SOFTWARE", "install apps flatpak flathub packages", page_software, software_shown, NULL, NULL,
	  NULL },
	{ "datetime", "DATE & TIME", "clock timezone time zone ntp 12h 24h", page_datetime, datetime_shown, NULL, NULL,
	  NULL },
	{ "about", "ABOUT", "system version memory cpu hardware graphics disk", page_about, about_shown, NULL, NULL,
	  NULL },
};

const int npages = sizeof pages / sizeof pages[0];
