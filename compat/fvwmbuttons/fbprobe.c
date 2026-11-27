/*
 * fb-layout-probe: expand the NsCDE FrontPanel configuration with the
 * compatd config engine, then run the vendored FvwmButtons layout code.
 *
 * Usage: fb-layout-probe VENDOR [SCREEN_W SCREEN_H]
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../compatd/config.h"
#include "layout.h"

int main(int argc, char **argv)
{
	struct compat_config cfg;
	const char **lines = NULL;
	const char *vendor = argc > 1 ? argv[1] : "vendor";
	int sw = argc > 2 ? atoi(argv[2]) : 1280;
	int sh = argc > 3 ? atoi(argv[3]) : 720;
	char path[4096];
	size_t n;

	memset(&cfg, 0, sizeof(cfg));
	if (config_load(&cfg, vendor) < 0) {
		fprintf(stderr, "cannot load vendor config from %s\n", vendor);
		return 1;
	}
	snprintf(path, sizeof(path), "%s/nscde/data/fvwm/"
		"FrontPanel.fvwm3.fvwmconf", vendor);
	if (config_load_extra(&cfg, path) < 0) {
		fprintf(stderr, "cannot load %s\n", path);
		return 1;
	}
	n = config_panel_lines(&cfg, &lines);
	printf("collected %zu FrontPanel lines\n", n);
	return fb_layout_run(lines, (int)n, sw, sh);
}
