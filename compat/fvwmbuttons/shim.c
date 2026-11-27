/* Phase 6: minimal platform shims for the vendored FvwmButtons layout code. */
#include "config.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/Xlib.h>
#include "libs/fvwmlib.h"
#include "libs/Flocale.h"
#include "libs/Colorset.h"
#include "libs/FScreen.h"
#include "libs/Module.h"
#include "FvwmButtons.h"

Display *Dpy;
Window Root, MyWindow;
char *MyName;
button_info *UberButton, *CurrentButton, *ActiveButton;
Bool is_pointer_in_current_button;
char *imagePath;
int fd[2];
int new_desk;
GC NormalGC = (GC)1;
GC ShadowGC = (GC)2;
FlocaleWinString *FwinString;
char windowname[128];
int screen, dpw, dph, Width, Height;
int FShapesSupported = 0;
int button_width = 0, button_height = 0;
char *config_file;
int w = 0, h = 0;
int has_button_geometry = 0;
colorset_t *Colorset;
int nColorsets = 0;

static char **cfg_lines;
static int cfg_n, cfg_pos;

void fb_set_config_lines(char **lines, int n)
{
	cfg_lines = lines;
	cfg_n = n;
	cfg_pos = 0;
}

void InitGetConfigLine(int *f, char *match)
{
	(void)f;
	(void)match;
	cfg_pos = 0;
}

void GetConfigLine(int *f, char **line)
{
	(void)f;
	*line = cfg_pos < cfg_n ? cfg_lines[cfg_pos++] : NULL;
}

Pixel GetColor(const char *name)
{
	(void)name;
	return 0;
}

Pixel GetHilite(Pixel p)
{
	return p;
}

Pixel GetShadow(Pixel p)
{
	return p;
}

/*
 * Geometry parser with XParseGeometry semantics
 * ([=][WxH][+X+Y|-X-Y]); this is what FvwmButtons' button geometry
 * parser consumes, so it must set the value/negative flags correctly.
 */
int XParseGeometry(const char *str, int *x, int *y, unsigned int *w,
	unsigned int *h)
{
	const char *p = str;
	int flags = 0;
	unsigned int wr = 0;
	unsigned int hr = 0;
	int xr = 0;
	int yr = 0;
	char *end = NULL;

	if (p == NULL) {
		return 0;
	}
	while (*p == ' ') {
		p++;
	}
	if (*p == '=') {
		p++;
	}
	if (*p >= '0' && *p <= '9') {
		wr = (unsigned int)strtoul(p, &end, 10);
		p = end;
		flags |= WidthValue;
		if (*p == 'x' || *p == 'X') {
			p++;
			if (*p >= '0' && *p <= '9') {
				hr = (unsigned int)strtoul(p, &end, 10);
				p = end;
				flags |= HeightValue;
			}
		}
	}
	if (*p == '+' || *p == '-') {
		int neg = *p == '-';

		p++;
		xr = (int)strtol(p, &end, 10);
		if (end != p) {
			p = end;
			flags |= XValue;
			if (neg) {
				flags |= XNegative;
			}
		}
	}
	if (*p == '+' || *p == '-') {
		int neg = *p == '-';

		p++;
		yr = (int)strtol(p, &end, 10);
		if (end != p) {
			flags |= YValue;
			if (neg) {
				flags |= YNegative;
			}
		}
	}
	if ((flags & WidthValue) && w != NULL) {
		*w = wr;
	}
	if ((flags & HeightValue) && h != NULL) {
		*h = hr;
	}
	if ((flags & XValue) && x != NULL) {
		*x = xr;
	}
	if ((flags & YValue) && y != NULL) {
		*y = yr;
	}
	return flags;
}

Bool XTranslateCoordinates(Display *d, Window src, Window dst, int sx, int sy,
	int *dx, int *dy, Window *child)
{
	(void)d;
	(void)src;
	(void)dst;
	if (dx != NULL) *dx = sx;
	if (dy != NULL) *dy = sy;
	if (child != NULL) *child = 0;
	return True;
}

int FScreenParseGeometry(char *parsestring, int *x_return, int *y_return,
	unsigned int *width_return, unsigned int *height_return)
{
	return XParseGeometry(parsestring, x_return, y_return,
		width_return, height_return);
}

char *module_expand_action(Display *dpy, int scr, char *action,
	rectangle *r, char *fore, char *back)
{
	(void)dpy;
	(void)scr;
	(void)r;
	(void)fore;
	(void)back;
	return action != NULL ? strdup(action) : NULL;
}

void log_set_fd(int f)
{
	(void)f;
}

void SendText(int *f, const char *text, unsigned long ctx)
{
	(void)f;
	(void)text;
	(void)ctx;
}

void exec_swallow(char *action, button_info *b)
{
	(void)action;
	(void)b;
}

void AddButtonAction(button_info *b, int n, char *action)
{
	(void)b;
	(void)n;
	(void)action;
}

int xasprintf(char **strp, const char *fmt, ...)
{
	va_list ap;
	int rc;

	va_start(ap, fmt);
	rc = vasprintf(strp, fmt, ap);
	va_end(ap);
	return rc;
}

int LoadColorset(char *line)
{
	(void)line;
	return 0;
}
void unused_loadcolorset_marker(XColor *colors)
{
	(void)colors;
}

