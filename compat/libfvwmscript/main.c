/*
 * fvwmscript-wl executable: the runtime lives in libfvwmscript-core so
 * nscde-paneld can embed applets in-process (C1).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "fvwmscript-core.h"

int main(int argc, char **argv)
{
	return fvwm_module_main(argc, argv);
}
