/*
 * fvwmscript-wl — Wayland-native FvwmScript frontend (Phase 0 PoC).
 *
 * Speaks the classic fvwm module protocol on the inherited pipe fds so
 * compatd can drive it exactly like FVWM drove the original module.
 * Renders its window natively with wayland-client + cairo + Pango.
 *
 * PoC scope (Phase 0 acceptance):
 *   - module handshake: SET_MASK, Send_ConfigInfo "*FvwmScript",
 *     Send_WindowList, M_END_CONFIG_INFO, NOP FINISHED STARTUP
 *   - script subset: WindowTitle/WindowSize/Colorset, Widget N with
 *     Position/Size/Type PushButton/Title, SingleClic -> Do {command}
 *   - pointer click sends the Do{} command back to compatd
 *   - NSCDE_POC_AUTOCLICK=1 auto-fires the command once (headless tests)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _GNU_SOURCE

#include <cairo/cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <xkbcommon/xkbcommon.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <linux/memfd.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "compat-proto.h"
#include "types.h"
#include "libs/FGettext.h"
#include "fvwmscript-core.h"
#include "xdg-shell-client-protocol.h"

#define MAX_WIDGETS 128
#define MAX_CASES 16
#define MAX_CASE_COMMANDS 8
#define COMMAND_MAX 512
#define MAX_VARS 256
#define MAX_TABARGS 16
#define MAX_ICON_CACHE 16
#define MAX_KEY_BINDINGS 32

struct colorset {
	int defined;
	unsigned long fg;
	unsigned long bg;
	unsigned long hilite;
	unsigned long shadow;
};

enum widget_type {
	WT_UNKNOWN = 0,
	WT_ITEMDRAW,
	WT_PUSHBUTTON,
	WT_RECTANGLE,
	WT_CHECKBOX,
	WT_RADIOBUTTON,
	WT_TEXTFIELD,
	WT_LIST,
	WT_MENU,
	WT_POPUPMENU,
	WT_HSCROLLBAR,
	WT_VSCROLLBAR,
	WT_MINISCROLL,
	WT_SWALLOWEXEC,
	WT_HDIPSTICK,
	WT_VDIPSTICK,
	WT_TYPE_COUNT
};

enum text_align {
	ALIGN_NONE = 0,
	ALIGN_LEFT,
	ALIGN_CENTER,
	ALIGN_RIGHT
};

struct event_case {
	int signal; /* -1 = SingleClic, -2 = DoubleClic, > 0 numeric */
	int statements; /* non-Do instruction count (dump only) */
	char commands[MAX_CASE_COMMANDS][COMMAND_MAX]; /* raw Do bodies */
	int ncommands;
	char **lines; /* full statement lines, executed on dispatch */
	int nlines;
	int cap_lines;
};

struct key_binding {
	unsigned int keysym;
	unsigned int mods; /* MOD_* flags */
	int widget_id;
	int signal;
	char last_string[256];
};

#define MOD_ANY 1u
#define MOD_NONE 2u
#define MOD_CTRL 4u
#define MOD_SHIFT 8u
#define MOD_ALT 16u

struct widget {
	int id;
	int type;
	int x;
	int y;
	int w;
	int h;
	char title[256];
	char locale_title[256];
	char icon[256];
	char font[128];
	int align;
	int no_relief_string;
	int no_focus;
	int hidden;
	int colorset; /* -1 = inherit window colorset */
	int value; /* TextField caret byte offset / CheckBox state */
	int value_min;
	int value_max;
	struct event_case cases[MAX_CASES];
	const Bloc *case_bloc_array; /* fvwm3 TabIObj[i] (native dispatch) */
	int ncases;
};

struct script_var {
	char name[64];
	char value[1024];
};

struct script {
	char title[256];
	char window_title[256]; /* runtime override (ChangeWindowTitle) */
	int width;
	int height;
	int colorset;
	struct widget widgets[MAX_WIDGETS];
	int nwidgets;
	char **init_lines; /* Init block statements (outer Begin/End stripped) */
	int ninit_lines;
	int cap_init_lines;
	char **periodic_lines; /* PeriodicTasks statements */
	int nperiodic_lines;
	int cap_periodic_lines;
	const Bloc *init_bloc;     /* fvwm3 initbloc (native dispatch) */
	const Bloc *periodic_bloc; /* fvwm3 periodictasks */
	int native_ok;
	int use_gettext;
	int unknown_lines;
	int pressed_widget; /* widget id, -1 = none */
	struct script_var vars[MAX_VARS];
	int nvars;
	char *tabarg[MAX_TABARGS]; /* script arguments, 1-based like FvwmScript */
	struct key_binding keys[MAX_KEY_BINDINGS];
	int nkeys;
	char last_string[256];
};

struct icon_entry {
	char *path;
	cairo_surface_t *surface;
	int width;
	int height;
};

struct state {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;

	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;

	struct wl_buffer *buffer;
	void *pixels;
	size_t pixels_size;
	int width;
	int height;
	int configured;
	int running;

	/* module side */
	int to_fvwm;
	int from_fvwm;
	unsigned long window_context;
	struct script script;
	struct colorset colorsets[256];
	int default_colorset;
	char default_font[256];
	char image_path[4096];

	/* input */
	double pointer_x;
	double pointer_y;
	int focused_widget; /* widget id, -1 = none */
	struct wl_surface *pointer_surface;
	uint32_t last_serial;

	/* popup menu (xdg_popup) */
	struct wl_surface *popup_surface;
	struct xdg_surface *popup_xdg_surface;
	struct xdg_popup *popup;
	struct wl_buffer *popup_buffer;
	void *popup_pixels;
	size_t popup_size;
	int popup_open;
	int popup_configured;
	int popup_widget_id;
	int popup_w;
	int popup_h;
	int popup_hover;
	int popup_autopick_row;
	int autopopup_id;
	int autopopup_row;
	long popup_opened_ms;

	/* icon cache */
	struct icon_entry icons[MAX_ICON_CACHE];
	int n_icons;

	/* keyboard */
	struct xkb_context *xkb_context;
	struct xkb_keymap *xkb_keymap;
	struct xkb_state *xkb_state;

	/* autotrigger (headless tests) */
	int autotrigger_ms;
	int autoexit_ms;
	int autowidget_id; /* -1 = first widget */
	char autokey[64];
	int test_mods_active;
	unsigned int test_mods;
	long started_ms;
	long last_periodic_ms;
	time_t start_time;
};

/* Evaluator entry points used by both the Init interpreter and the
 * event dispatcher (definitions live in the Init execution section). */
static char *eval_expr(struct state *s, const char *expr);
static int eval_int(struct state *s, const char *expr);

/* --- small utilities -------------------------------------------------- */

static void log_msg(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "fvwmscript-wl: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static char *trim(char *s)
{
	char *end;

	while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
		s++;
	}
	end = s + strlen(s);
	while (end > s && (end[-1] == ' ' || end[-1] == '\t' ||
	    end[-1] == '\r' || end[-1] == '\n')) {
		*--end = '\0';
	}
	return s;
}

static void set_color(cairo_t *cr, unsigned long rgb)
{
	cairo_set_source_rgb(cr,
		((rgb >> 16) & 0xff) / 255.0,
		((rgb >> 8) & 0xff) / 255.0,
		(rgb & 0xff) / 255.0);
}

/* --- script parsing --------------------------------------------------- */

static int extract_braced(const char *start, const char *end_marker,
	char *out, size_t outsz)
{
	const char *open = strchr(start, '{');
	const char *close;
	size_t len;

	if (open == NULL || (end_marker != NULL && open > end_marker)) {
		return -1;
	}
	close = strchr(open, '}');
	if (close == NULL) {
		return -1;
	}
	len = (size_t)(close - open - 1);
	if (len >= outsz) {
		len = outsz - 1;
	}
	memcpy(out, open + 1, len);
	out[len] = '\0';
	return 0;
}

static const char *widget_type_name(int type)
{
	switch (type) {
	case WT_ITEMDRAW: return "ItemDraw";
	case WT_PUSHBUTTON: return "PushButton";
	case WT_RECTANGLE: return "Rectangle";
	case WT_CHECKBOX: return "CheckBox";
	case WT_RADIOBUTTON: return "RadioButton";
	case WT_TEXTFIELD: return "TextField";
	case WT_LIST: return "List";
	case WT_MENU: return "Menu";
	case WT_POPUPMENU: return "PopupMenu";
	case WT_HSCROLLBAR: return "HScrollBar";
	case WT_VSCROLLBAR: return "VScrollBar";
	case WT_MINISCROLL: return "MiniScroll";
	case WT_SWALLOWEXEC: return "SwallowExec";
	case WT_HDIPSTICK: return "HDipstick";
	case WT_VDIPSTICK: return "VDipstick";
	default: return "Unknown";
	}
}

static int widget_type_from_name(const char *name)
{
	static const struct {
		const char *name;
		int type;
	} table[] = {
		{ "ItemDraw", WT_ITEMDRAW },
		{ "PushButton", WT_PUSHBUTTON },
		{ "Rectangle", WT_RECTANGLE },
		{ "CheckBox", WT_CHECKBOX },
		{ "RadioButton", WT_RADIOBUTTON },
		{ "TextField", WT_TEXTFIELD },
		{ "List", WT_LIST },
		{ "Menu", WT_MENU },
		{ "PopupMenu", WT_POPUPMENU },
		{ "HScrollBar", WT_HSCROLLBAR },
		{ "VScrollBar", WT_VSCROLLBAR },
		{ "MiniScroll", WT_MINISCROLL },
		{ "SwallowExec", WT_SWALLOWEXEC },
		{ "HDipstick", WT_HDIPSTICK },
		{ "VDipstick", WT_VDIPSTICK },
	};
	size_t i;

	for (i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
		if (strcasecmp(name, table[i].name) == 0) {
			return table[i].type;
		}
	}
	return WT_UNKNOWN;
}

static void copy_value(const char *src, char *dst, size_t dstsz)
{
	char tmp[1024];
	char *t;
	size_t len;

	snprintf(tmp, sizeof(tmp), "%s", src);
	t = trim(tmp);
	len = strlen(t);
	if (len >= 2 && ((t[0] == '{' && t[len - 1] == '}') ||
	    (t[0] == '"' && t[len - 1] == '"'))) {
		t++;
		len -= 2;
		t[len] = '\0';
	}
	snprintf(dst, dstsz, "%s", t);
}

static int parse_case_label(const char *line, int *signal)
{
	char buf[128];
	char *t;
	char *end;
	size_t len = strlen(line);
	long value;

	if (len < 2 || len >= sizeof(buf) || line[len - 1] != ':') {
		return 0;
	}
	memcpy(buf, line, len - 1);
	buf[len - 1] = '\0';
	t = trim(buf);
	if (*t == '\0') {
		return 0;
	}
	if (strcasecmp(t, "SingleClic") == 0) {
		*signal = -1;
		return 1;
	}
	if (strcasecmp(t, "DoubleClic") == 0) {
		*signal = -2;
		return 1;
	}
	value = strtol(t, &end, 10);
	if (end != t && *end == '\0') {
		*signal = (int)value;
		return 1;
	}
	return 0;
}

static void add_case_command(struct event_case *c, const char *command)
{
	char tmp[COMMAND_MAX];
	char *t;

	if (c == NULL || c->ncommands >= MAX_CASE_COMMANDS) {
		return;
	}
	snprintf(tmp, sizeof(tmp), "%s", command);
	t = trim(tmp);
	if (*t == '\0') {
		return;
	}
	snprintf(c->commands[c->ncommands], COMMAND_MAX, "%s", t);
	c->ncommands++;
}

static void add_event_line(struct event_case *c, const char *line)
{
	if (c->nlines >= c->cap_lines) {
		int cap = c->cap_lines == 0 ? 16 : c->cap_lines * 2;

		c->lines = realloc(c->lines, (size_t)cap * sizeof(char *));
		c->cap_lines = cap;
	}
	c->lines[c->nlines++] = strdup(line);
}

static void add_init_line(struct script *sc, const char *line)
{
	if (sc->ninit_lines >= sc->cap_init_lines) {
		int cap = sc->cap_init_lines == 0 ? 32 : sc->cap_init_lines * 2;

		sc->init_lines = realloc(sc->init_lines,
			(size_t)cap * sizeof(char *));
		sc->cap_init_lines = cap;
	}
	sc->init_lines[sc->ninit_lines++] = strdup(line);
}

static void add_periodic_line(struct script *sc, const char *line)
{
	if (sc->nperiodic_lines >= sc->cap_periodic_lines) {
		int cap = sc->cap_periodic_lines == 0 ? 32 :
			sc->cap_periodic_lines * 2;

		sc->periodic_lines = realloc(sc->periodic_lines,
			(size_t)cap * sizeof(char *));
		sc->cap_periodic_lines = cap;
	}
	sc->periodic_lines[sc->nperiodic_lines++] = strdup(line);
}

static void parse_widget_flags(struct widget *w, char *args)
{
	char *token;
	char *save = NULL;

	for (token = strtok_r(args, " \t", &save); token != NULL;
	    token = strtok_r(NULL, " \t", &save)) {
		if (strcasecmp(token, "NoReliefString") == 0) {
			w->no_relief_string = 1;
		} else if (strcasecmp(token, "NoFocus") == 0) {
			w->no_focus = 1;
		} else if (strcasecmp(token, "Hidden") == 0) {
			w->hidden = 1;
		} else if (strcasecmp(token, "Left") == 0) {
			w->align = ALIGN_LEFT;
		} else if (strcasecmp(token, "Center") == 0) {
			w->align = ALIGN_CENTER;
		} else if (strcasecmp(token, "Right") == 0) {
			w->align = ALIGN_RIGHT;
		}
	}
}

enum parse_section {
	SEC_TOP = 0,
	SEC_INIT,
	SEC_PERIODIC,
	SEC_PROPS,
	SEC_MAIN
};

static void parse_script(const char *path, struct script *sc)
{
	FILE *fp;
	char line[4096];
	enum parse_section sec = SEC_TOP;
	int init_depth = 0;
	int widget_index = -1;
	int case_depth = 0;
	int current_case = -1;
	int pending_do = 0;
	char do_buf[COMMAND_MAX];
	size_t do_len = 0;

	memset(sc, 0, sizeof(*sc));
	sc->width = 200;
	sc->height = 80;
	sc->colorset = -1;
	sc->pressed_widget = -1;

	fp = fopen(path, "r");
	if (fp == NULL) {
		log_msg("cannot open script %s: %s", path, strerror(errno));
		return;
	}
	while (fgets(line, sizeof(line), fp) != NULL) {
		char *p = trim(line);
		struct widget *w;
		int signal;

		if (*p == '\0' || *p == '#') {
			continue;
		}

		/* Multi-line Do { ... } accumulation. */
		if (pending_do) {
			const char *close = strchr(p, '}');
			size_t chunk = close != NULL ?
				(size_t)(close - p) : strlen(p);

			if (do_len + chunk + 2 < sizeof(do_buf)) {
				if (do_len > 0) {
					do_buf[do_len++] = '\n';
				}
				memcpy(do_buf + do_len, p, chunk);
				do_len += chunk;
				do_buf[do_len] = '\0';
			}
			if (close != NULL) {
				if (widget_index >= 0 && current_case >= 0) {
					add_case_command(
						&sc->widgets[widget_index]
						.cases[current_case], do_buf);
				}
				pending_do = 0;
				do_len = 0;
			}
			continue;
		}

		switch (sec) {
		case SEC_TOP:
			if (strncasecmp(p, "UseGettext", 10) == 0) {
				sc->use_gettext = 1;
				FGettextSetLocalePath(trim(p + 10));
			} else if (strncasecmp(p, "WindowTitle", 11) == 0 &&
			    isspace((unsigned char)p[11])) {
				copy_value(p + 11, sc->title,
					sizeof(sc->title));
			} else if (strncasecmp(p, "WindowLocaleTitle", 17) == 0 &&
			    isspace((unsigned char)p[17])) {
				copy_value(p + 17, sc->title,
					sizeof(sc->title));
			} else if (strncasecmp(p, "WindowSize", 10) == 0) {
				sscanf(p + 10, "%d %d", &sc->width,
					&sc->height);
			} else if (strncasecmp(p, "Colorset", 8) == 0 &&
			    isspace((unsigned char)p[8])) {
				int value;

				if (sscanf(p + 8, "%d", &value) == 1) {
					sc->colorset = value;
				}
			} else if (strcasecmp(p, "Init") == 0) {
				sec = SEC_INIT;
				init_depth = 0;
			} else if (strcasecmp(p, "PeriodicTasks") == 0) {
				sec = SEC_PERIODIC;
				init_depth = 0;
			} else if (strncasecmp(p, "Widget", 6) == 0 &&
			    isspace((unsigned char)p[6])) {
				if (sc->nwidgets < MAX_WIDGETS) {
					widget_index = sc->nwidgets++;
					w = &sc->widgets[widget_index];
					memset(w, 0, sizeof(*w));
					w->id = atoi(p + 6);
					w->type = WT_UNKNOWN;
					w->x = 8;
					w->y = 8;
					w->w = sc->width - 16;
					w->h = sc->height - 16;
					w->align = ALIGN_CENTER;
					w->colorset = -1;
				} else {
					widget_index = -1;
				}
				sec = SEC_PROPS;
			} else {
				sc->unknown_lines++;
			}
			break;
		case SEC_INIT:
			if (strcasecmp(p, "Begin") == 0) {
				if (init_depth > 0) {
					add_init_line(sc, p);
				}
				init_depth++;
			} else if (strcasecmp(p, "End") == 0) {
				if (init_depth > 1) {
					init_depth--;
					add_init_line(sc, p);
				} else if (init_depth == 1) {
					init_depth = 0;
					sec = SEC_TOP;
				}
			} else {
				add_init_line(sc, p);
			}
			break;
		case SEC_PERIODIC:
			if (strcasecmp(p, "Begin") == 0) {
				if (init_depth > 0) {
					add_periodic_line(sc, p);
				}
				init_depth++;
			} else if (strcasecmp(p, "End") == 0) {
				if (init_depth > 1) {
					init_depth--;
					add_periodic_line(sc, p);
				} else if (init_depth == 1) {
					init_depth = 0;
					sec = SEC_TOP;
				}
			} else {
				add_periodic_line(sc, p);
			}
			break;
		case SEC_PROPS:
			if (widget_index < 0) {
				if (strcasecmp(p, "End") == 0) {
					sec = SEC_TOP;
				}
				break;
			}
			w = &sc->widgets[widget_index];
			if (strcasecmp(p, "Property") == 0) {
				/* marker only */
			} else if (strcasecmp(p, "Main") == 0) {
				sec = SEC_MAIN;
				current_case = -1;
				case_depth = 0;
			} else if (strcasecmp(p, "End") == 0) {
				sec = SEC_TOP;
				widget_index = -1;
			} else if (strncasecmp(p, "Position", 8) == 0) {
				sscanf(p + 8, "%d %d", &w->x, &w->y);
			} else if (strncasecmp(p, "Size", 4) == 0) {
				sscanf(p + 4, "%d %d", &w->w, &w->h);
			} else if (strncasecmp(p, "Type", 4) == 0) {
				char type_name[64] = "";

				sscanf(trim(p + 4), "%63s", type_name);
				w->type = widget_type_from_name(type_name);
			} else if (strncasecmp(p, "LocaleTitle", 11) == 0) {
				copy_value(p + 11, w->locale_title,
					sizeof(w->locale_title));
			} else if (strncasecmp(p, "Title", 5) == 0) {
				copy_value(p + 5, w->title,
					sizeof(w->title));
			} else if (strncasecmp(p, "Icon", 4) == 0) {
				copy_value(p + 4, w->icon,
					sizeof(w->icon));
			} else if (strncasecmp(p, "Font", 4) == 0) {
				copy_value(p + 4, w->font,
					sizeof(w->font));
			} else if (strncasecmp(p, "Value", 5) == 0 &&
			    isspace((unsigned char)p[5])) {
				int value;

				if (sscanf(p + 5, "%d", &value) == 1) {
					w->value = value;
				}
			} else if (strncasecmp(p, "Colorset", 8) == 0 &&
			    isspace((unsigned char)p[8])) {
				int value;

				if (sscanf(p + 8, "%d", &value) == 1) {
					w->colorset = value;
				}
			} else if (strncasecmp(p, "Flags", 5) == 0) {
				parse_widget_flags(w, trim(p + 5));
			} else {
				sc->unknown_lines++;
			}
			break;
		case SEC_MAIN:
			if (widget_index < 0) {
				sec = SEC_TOP;
				break;
			}
			w = &sc->widgets[widget_index];
			if (strncasecmp(p, "Case", 4) == 0 &&
			    isspace((unsigned char)p[4])) {
				current_case = -1;
				case_depth = 0;
			} else if (parse_case_label(p, &signal)) {
				if (w->ncases < MAX_CASES) {
					current_case = w->ncases++;
					memset(&w->cases[current_case], 0,
						sizeof(w->cases[0]));
					w->cases[current_case].signal = signal;
				} else {
					current_case = -1;
				}
				case_depth = 0;
			} else if (strcasecmp(p, "Begin") == 0) {
				if (current_case >= 0) {
					add_event_line(
						&w->cases[current_case], p);
					case_depth++;
				}
			} else if (strcasecmp(p, "End") == 0) {
				if (case_depth > 0) {
					case_depth--;
					if (current_case >= 0) {
						add_event_line(
							&w->cases[current_case],
							p);
					}
				} else {
					sec = SEC_TOP;
					widget_index = -1;
					current_case = -1;
				}
			} else if (current_case >= 0) {
				struct event_case *c = &w->cases[current_case];

				add_event_line(c, p);
				if (strncasecmp(p, "Do", 2) == 0 &&
				    (isspace((unsigned char)p[2]) ||
				    p[2] == '{')) {
					char *expr = trim(p + 2);

					if (*expr == '{') {
						const char *close =
							strchr(expr, '}');
						if (close != NULL) {
							char inner[COMMAND_MAX];

							extract_braced(expr,
								NULL, inner,
								sizeof(inner));
							add_case_command(c,
								inner);
						} else {
							pending_do = 1;
							do_len = 0;
							do_buf[0] = '\0';
							snprintf(do_buf,
								sizeof(do_buf),
								"%s",
								trim(expr + 1));
							do_len = strlen(do_buf);
						}
					} else {
						add_case_command(c, expr);
					}
				} else {
					c->statements++;
				}
			}
			break;
		}
	}
	fclose(fp);

	if (sc->width <= 0) {
		sc->width = 200;
	}
	if (sc->height <= 0) {
		sc->height = 80;
	}
	for (int i = 0; i < sc->nwidgets; i++) {
		struct widget *w = &sc->widgets[i];

		/* FvwmScript clamps zero sizes before widgets auto-grow. */
		if (w->w == 0) {
			w->w = 1;
		}
		if (w->h == 0) {
			w->h = 1;
		}
	}
}

static void dump_parse(const struct script *sc)
{
	int counts[WT_TYPE_COUNT] = { 0 };
	int total_commands = 0;
	int i;
	int j;

	if (getenv("NSCDE_WLV_DUMP") == NULL) {
		return;
	}
	for (i = 0; i < sc->nwidgets; i++) {
		counts[sc->widgets[i].type]++;
		for (j = 0; j < sc->widgets[i].ncases; j++) {
			total_commands += sc->widgets[i].cases[j].ncommands;
		}
	}
	log_msg("dump: title='%s' size=%dx%d colorset=%d gettext=%d "
		"init_lines=%d unknown_lines=%d",
		sc->title, sc->width, sc->height, sc->colorset,
		sc->use_gettext, sc->ninit_lines, sc->unknown_lines);
	log_msg("dump: widgets=%d ItemDraw=%d PushButton=%d Rectangle=%d "
		"other=%d event_commands=%d",
		sc->nwidgets, counts[WT_ITEMDRAW], counts[WT_PUSHBUTTON],
		counts[WT_RECTANGLE],
		sc->nwidgets - counts[WT_ITEMDRAW] - counts[WT_PUSHBUTTON] -
		counts[WT_RECTANGLE], total_commands);
	for (i = 0; i < sc->nwidgets; i++) {
		const struct widget *w = &sc->widgets[i];

		log_msg("dump: widget %d type=%s pos=%d,%d size=%dx%d "
			"title='%s' locale='%s' icon='%s' align=%d "
			"norelief=%d nofocus=%d cases=%d colorset=%d",
			w->id, widget_type_name(w->type), w->x, w->y, w->w,
			w->h, w->title, w->locale_title, w->icon, w->align,
			w->no_relief_string, w->no_focus, w->ncases,
			w->colorset);
		for (j = 0; j < w->ncases; j++) {
			const struct event_case *c = &w->cases[j];
			int k;

			log_msg("dump:   widget %d signal=%d "
				"lines=%d do=%d", w->id, c->signal,
				c->nlines, c->ncommands);
			for (k = 0; k < c->ncommands; k++) {
				log_msg("dump:     widget %d signal=%d "
					"do: %s", w->id, c->signal,
					c->commands[k]);
			}
		}
	}
}

/* --- wayland buffer --------------------------------------------------- */

static int create_shm_file(size_t size)
{
	int fd = memfd_create("fvwmscript-wl", MFD_CLOEXEC);
	if (fd < 0) {
		fd = shm_open("/fvwmscript-wl", O_CREAT | O_RDWR | O_EXCL, 0600);
		if (fd >= 0) {
			shm_unlink("/fvwmscript-wl");
		}
	}
	if (fd < 0) {
		return -1;
	}
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static void destroy_buffer(struct state *s)
{
	if (s->buffer != NULL) {
		wl_buffer_destroy(s->buffer);
		s->buffer = NULL;
	}
	if (s->pixels != NULL) {
		munmap(s->pixels, s->pixels_size);
		s->pixels = NULL;
		s->pixels_size = 0;
	}
}

/* --- colorset lookup -------------------------------------------------- */

static struct colorset *active_colorset(struct state *s)
{
	int cs = s->script.colorset >= 0 ?
		s->script.colorset : s->default_colorset;
	static struct colorset fallback = {
		1, 0x000000, 0x999999, 0xd2d2d3, 0x4f4f50
	};

	if (cs >= 0 && cs < 256 && s->colorsets[cs].defined) {
		return &s->colorsets[cs];
	}
	return &fallback;
}

/* --- drawing ---------------------------------------------------------- */

static void draw_bevel(cairo_t *cr, int x, int y, int w, int h,
	int pressed, unsigned long surface, unsigned long hi, unsigned long sh)
{
	/* face */
	set_color(cr, surface);
	cairo_rectangle(cr, x, y, w, h);
	cairo_fill(cr);
	/* borders */
	set_color(cr, pressed ? sh : hi);
	cairo_rectangle(cr, x, y, w, 2);
	cairo_fill(cr);
	cairo_rectangle(cr, x, y, 2, h);
	cairo_fill(cr);
	set_color(cr, pressed ? hi : sh);
	cairo_rectangle(cr, x, y + h - 2, w, 2);
	cairo_fill(cr);
	cairo_rectangle(cr, x + w - 2, y, 2, h);
	cairo_fill(cr);
}

/* --- font and icon metrics (P1-6) ------------------------------------ */

static PangoFontDescription *font_description(const char *font)
{
	PangoFontDescription *desc;
	char buf[256];
	char *save = NULL;
	char *token;
	char family[128] = "";
	char style_weight[32] = "";
	char style_slant[32] = "";
	int pixelsize = 0;
	int pointsize = 0;

	if (font == NULL || *font == '\0') {
		return pango_font_description_from_string("sans 11");
	}
	if (strncasecmp(font, "xft:", 4) != 0) {
		return pango_font_description_from_string(font);
	}
	snprintf(buf, sizeof(buf), "%s", font + 4);
	token = strtok_r(buf, ":", &save);
	while (token != NULL) {
		if (strncasecmp(token, "pixelsize=", 10) == 0) {
			pixelsize = atoi(token + 10);
		} else if (strncasecmp(token, "size=", 5) == 0) {
			pointsize = atoi(token + 5);
		} else if (*token != '\0' && family[0] == '\0' &&
		    strchr(token, '=') == NULL) {
			snprintf(family, sizeof(family), "%s", token);
		} else if (strcasecmp(token, "Bold") == 0 ||
		    strcasecmp(token, "Medium") == 0 ||
		    strcasecmp(token, "Book") == 0 ||
		    strcasecmp(token, "Regular") == 0) {
			snprintf(style_weight, sizeof(style_weight), "%s",
				token);
		} else if (strcasecmp(token, "Italic") == 0 ||
		    strcasecmp(token, "Oblique") == 0) {
			snprintf(style_slant, sizeof(style_slant), "%s",
				token);
		}
		token = strtok_r(NULL, ":", &save);
	}
	desc = pango_font_description_new();
	pango_font_description_set_family(desc,
		family[0] != '\0' ? family : "sans");
	if (strcasecmp(style_weight, "Bold") == 0) {
		pango_font_description_set_weight(desc, PANGO_WEIGHT_BOLD);
	} else if (strcasecmp(style_weight, "Medium") == 0) {
		pango_font_description_set_weight(desc, PANGO_WEIGHT_MEDIUM);
	}
	if (strcasecmp(style_slant, "Italic") == 0) {
		pango_font_description_set_style(desc, PANGO_STYLE_ITALIC);
	} else if (strcasecmp(style_slant, "Oblique") == 0) {
		pango_font_description_set_style(desc, PANGO_STYLE_OBLIQUE);
	}
	if (pixelsize > 0) {
		pango_font_description_set_absolute_size(desc,
			pixelsize * PANGO_SCALE);
	} else if (pointsize > 0) {
		pango_font_description_set_size(desc, pointsize * PANGO_SCALE);
	} else {
		pango_font_description_set_size(desc, 11 * PANGO_SCALE);
	}
	return desc;
}

static int font_pixel_height(const char *font)
{
	PangoFontDescription *desc = font_description(font);
	PangoFontMap *map = pango_cairo_font_map_get_default();
	PangoContext *context = pango_font_map_create_context(map);
	PangoFont *pfont = pango_font_map_load_font(map, context, desc);
	int height = 14;

	if (pfont != NULL) {
		PangoFontMetrics *metrics = pango_font_get_metrics(pfont, NULL);

		if (metrics != NULL) {
			height = (pango_font_metrics_get_ascent(metrics) +
				pango_font_metrics_get_descent(metrics)) /
				PANGO_SCALE;
			pango_font_metrics_unref(metrics);
		}
		g_object_unref(pfont);
	}
	g_object_unref(context);
	pango_font_description_free(desc);
	return height > 0 ? height : 14;
}

static int text_pixel_width(const char *font, const char *text)
{
	cairo_surface_t *surface;
	cairo_t *cr;
	PangoLayout *layout;
	PangoFontDescription *desc;
	int width = 0;
	int height = 0;

	if (text == NULL || *text == '\0') {
		return 0;
	}
	surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cr = cairo_create(surface);
	layout = pango_cairo_create_layout(cr);
	desc = font_description(font);
	pango_layout_set_font_description(layout, desc);
	pango_layout_set_text(layout, text, -1);
	pango_layout_get_pixel_size(layout, &width, &height);
	pango_font_description_free(desc);
	g_object_unref(layout);
	cairo_destroy(cr);
	cairo_surface_destroy(surface);
	return width;
}

/* Resolve an icon through ImagePath. Returns 0 when found. */
static int find_image_path(struct state *s, const char *icon, char *out,
	size_t outsz)
{
	const char *p = s->image_path;

	if (icon == NULL || *icon == '\0') {
		return -1;
	}
	out[0] = '\0';
	if (icon[0] == '/') {
		snprintf(out, outsz, "%s", icon);
	} else {
		while (p != NULL && *p != '\0') {
			const char *end = strchr(p, ':');
			size_t len = end != NULL ? (size_t)(end - p) : strlen(p);

			if (len > 0 && len + strlen(icon) + 2 < outsz) {
				char cand[4096];

				snprintf(cand, sizeof(cand), "%.*s/%s",
					(int)len, p, icon);
				if (access(cand, R_OK) == 0) {
					snprintf(out, outsz, "%s", cand);
					return 0;
				}
			}
			if (end == NULL) {
				break;
			}
			p = end + 1;
		}
		if (out[0] == '\0') {
			const char *datadir = getenv("NSCDE_DATADIR");

			if (datadir != NULL) {
				snprintf(out, outsz, "%s/icons/%s", datadir,
					icon);
				if (access(out, R_OK) != 0) {
					out[0] = '\0';
				}
			}
		}
	}
	return out[0] != '\0' ? 0 : -1;
}

/* Look up an icon via ImagePath and return its pixel size. */
static int icon_size(struct state *s, const char *icon, int *out_w,
	int *out_h)
{
	char path[4096];

	if (find_image_path(s, icon, path, sizeof(path)) < 0) {
		return -1;
	}
	if (gdk_pixbuf_get_file_info(path, out_w, out_h) != NULL) {
		return 0;
	}
	/* XPM fallback: the first quoted line holds "w h colors chars". */
	{
		FILE *fp = fopen(path, "r");
		char line[512];
		int n = 0;

		if (fp == NULL) {
			return -1;
		}
		while (fgets(line, sizeof(line), fp) != NULL && n < 25) {
			char *q = strchr(line, '"');

			if (q != NULL &&
			    sscanf(q + 1, "%d %d", out_w, out_h) == 2) {
				fclose(fp);
				return 0;
			}
			n++;
		}
		fclose(fp);
	}
	return -1;
}

/* Read the next quoted string of an XPM file (header/colors/rows). */
static int xpm_read_quoted(FILE *fp, char *out, size_t outsz)
{
	char line[2048];

	while (fgets(line, sizeof(line), fp) != NULL) {
		char *q = strchr(line, '"');
		char *end;

		if (q == NULL) {
			continue;
		}
		q++;
		end = strchr(q, '"');
		if (end == NULL) {
			continue;
		}
		{
			size_t len = (size_t)(end - q);

			if (len >= outsz) {
				len = outsz - 1;
			}
			memcpy(out, q, len);
			out[len] = '\0';
		}
		return 1;
	}
	return 0;
}

/* Minimal XPM parser fallback (no gdk-pixbuf loader available). */
static cairo_surface_t *xpm_parse_surface(const char *path)
{
	FILE *fp;
	char line[2048];
	int width;
	int height;
	int ncolors;
	int cpp;
	struct {
		char key[8];
		unsigned char r;
		unsigned char g;
		unsigned char b;
		unsigned char a;
	} colors[256];
	int i;
	cairo_surface_t *surface;
	unsigned char *data;
	int stride;
	int x;
	int y;

	fp = fopen(path, "r");
	if (fp == NULL) {
		return NULL;
	}
	if (!xpm_read_quoted(fp, line, sizeof(line)) ||
	    sscanf(line, "%d %d %d %d", &width, &height, &ncolors,
	    &cpp) != 4 ||
	    width <= 0 || height <= 0 || width > 2048 || height > 2048 ||
	    ncolors <= 0 || ncolors > 256 || cpp <= 0 || cpp > 4) {
		fclose(fp);
		return NULL;
	}
	for (i = 0; i < ncolors; i++) {
		char *save = NULL;
		char *token;
		char *color = NULL;
		int t = 0;

		if (!xpm_read_quoted(fp, line, sizeof(line))) {
			fclose(fp);
			return NULL;
		}
		memset(colors[i].key, 0, sizeof(colors[i].key));
		memcpy(colors[i].key, line, (size_t)cpp);
		for (token = strtok_r(line, " \t", &save); token != NULL;
		    token = strtok_r(NULL, " \t", &save)) {
			if (t == 1 && strcmp(token, "c") == 0) {
				color = strtok_r(NULL, " \t", &save);
				break;
			}
			t++;
		}
		colors[i].r = 0;
		colors[i].g = 0;
		colors[i].b = 0;
		colors[i].a = 255;
		if (color == NULL || strcasecmp(color, "None") == 0) {
			colors[i].a = 0;
		} else if (color[0] == '#') {
			size_t len = strlen(color);

			if (len == 7) {
				sscanf(color + 1, "%2hhx%2hhx%2hhx",
					&colors[i].r, &colors[i].g,
					&colors[i].b);
			} else if (len == 13) {
				unsigned int r;
				unsigned int g;
				unsigned int b;

				sscanf(color + 1, "%4x%4x%4x", &r, &g, &b);
				colors[i].r = (unsigned char)(r >> 8);
				colors[i].g = (unsigned char)(g >> 8);
				colors[i].b = (unsigned char)(b >> 8);
			}
		} else if (strcasecmp(color, "black") == 0) {
			/* already black */
		} else if (strcasecmp(color, "white") == 0) {
			colors[i].r = colors[i].g = colors[i].b = 255;
		} else if (strcasecmp(color, "red") == 0) {
			colors[i].r = 255;
		} else if (strcasecmp(color, "green") == 0) {
			colors[i].g = 255;
		} else if (strcasecmp(color, "blue") == 0) {
			colors[i].b = 255;
		}
	}

	surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width,
		height);
	data = cairo_image_surface_get_data(surface);
	stride = cairo_image_surface_get_stride(surface);
	memset(data, 0, (size_t)stride * height);

	for (y = 0; y < height; y++) {
		uint32_t *row = (uint32_t *)(data + (size_t)y * stride);

		if (!xpm_read_quoted(fp, line, sizeof(line))) {
			cairo_surface_destroy(surface);
			fclose(fp);
			return NULL;
		}
		for (x = 0; x < width; x++) {
			char key[8] = { 0 };
			int k;

			if ((x + 1) * cpp > (int)strlen(line)) {
				break;
			}
			memcpy(key, line + (size_t)x * cpp, (size_t)cpp);
			for (k = 0; k < ncolors; k++) {
				if (memcmp(key, colors[k].key,
				    (size_t)cpp) == 0) {
					unsigned int a = colors[k].a;
					unsigned int r = colors[k].r * a / 255;
					unsigned int g = colors[k].g * a / 255;
					unsigned int b = colors[k].b * a / 255;

					row[x] = (a << 24) | (r << 16) |
						(g << 8) | b;
					break;
				}
			}
		}
	}
	cairo_surface_mark_dirty(surface);
	fclose(fp);
	return surface;
}

/* Convert a pixbuf to a premultiplied ARGB32 cairo surface. */
static cairo_surface_t *pixbuf_to_surface(GdkPixbuf *pixbuf)
{
	int width = gdk_pixbuf_get_width(pixbuf);
	int height = gdk_pixbuf_get_height(pixbuf);
	int channels = gdk_pixbuf_get_n_channels(pixbuf);
	int src_stride = gdk_pixbuf_get_rowstride(pixbuf);
	guchar *src = gdk_pixbuf_get_pixels(pixbuf);
	cairo_surface_t *surface = cairo_image_surface_create(
		CAIRO_FORMAT_ARGB32, width, height);
	unsigned char *data = cairo_image_surface_get_data(surface);
	int stride = cairo_image_surface_get_stride(surface);
	int x;
	int y;

	for (y = 0; y < height; y++) {
		const guchar *p = src + (size_t)y * src_stride;
		uint32_t *row = (uint32_t *)(data + (size_t)y * stride);

		for (x = 0; x < width; x++) {
			unsigned int a = channels >= 4 ? p[3] : 255;
			unsigned int r = p[0] * a / 255;
			unsigned int g = p[1] * a / 255;
			unsigned int b = p[2] * a / 255;

			row[x] = (a << 24) | (r << 16) | (g << 8) | b;
			p += channels;
		}
	}
	cairo_surface_mark_dirty(surface);
	return surface;
}

/* Load (and cache) an icon surface: gdk-pixbuf first, XPM fallback. */
static cairo_surface_t *load_icon_surface(struct state *s, const char *icon)
{
	char path[4096];
	int i;
	cairo_surface_t *surface = NULL;
	int via_fallback = 0;

	if (find_image_path(s, icon, path, sizeof(path)) < 0) {
		log_msg("icon: not found: %s", icon);
		return NULL;
	}
	for (i = 0; i < s->n_icons; i++) {
		if (strcmp(s->icons[i].path, path) == 0) {
			return s->icons[i].surface;
		}
	}
	if (getenv("NSCDE_WL_XPM_FALLBACK") == NULL) {
		GError *error = NULL;
		GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file(path, &error);

		if (pixbuf != NULL) {
			surface = pixbuf_to_surface(pixbuf);
			s->icons[s->n_icons].width = gdk_pixbuf_get_width(
				pixbuf);
			s->icons[s->n_icons].height = gdk_pixbuf_get_height(
				pixbuf);
			g_object_unref(pixbuf);
		} else {
			log_msg("icon: gdk-pixbuf failed for %s: %s", path,
				error != NULL ? error->message : "?");
			if (error != NULL) {
				g_error_free(error);
			}
		}
	}
	if (surface == NULL) {
		surface = xpm_parse_surface(path);
		via_fallback = 1;
	}
	if (surface == NULL) {
		log_msg("icon: cannot parse %s", path);
		return NULL;
	}
	if (s->n_icons < MAX_ICON_CACHE) {
		s->icons[s->n_icons].path = strdup(path);
		s->icons[s->n_icons].surface = surface;
		if (via_fallback) {
			s->icons[s->n_icons].width =
				cairo_image_surface_get_width(surface);
			s->icons[s->n_icons].height =
				cairo_image_surface_get_height(surface);
		}
		s->n_icons++;
	}
	log_msg("icon: loaded '%s' %dx%d%s", icon,
		cairo_image_surface_get_width(surface),
		cairo_image_surface_get_height(surface),
		via_fallback ? " (xpm fallback)" : "");
	return surface;
}

/*
 * Widget auto-sizing, mirroring fvwm3 InitPushButton()/InitItemDraw():
 *   PushButton, no icon:      h >= font_h + 12, w >= text_w + 16
 *   PushButton, icon only:    h >= icon_h + 10, w >= icon_w + 10
 *   PushButton, icon+title:   h >= icon_h + 2*(font_h+10)
 *   ItemDraw, title only:     h >= font_h + 2,  w >= text_w + 2
 *   ItemDraw, icon only:      h >= icon_h,      w >= icon_w
 *   ItemDraw, icon+title:     h = icon_h + font_h + 2
 */
static void apply_widget_autosize(struct state *s)
{
	struct script *sc = &s->script;
	int i;

	for (i = 0; i < sc->nwidgets; i++) {
		struct widget *w = &sc->widgets[i];
		const char *font = w->font[0] != '\0' ?
			w->font : s->default_font;
		const char *title = w->locale_title[0] != '\0' ?
			w->locale_title : w->title;
		int font_h;
		int icon_w = 0;
		int icon_h = 0;
		int has_icon;

		if (w->type != WT_PUSHBUTTON && w->type != WT_ITEMDRAW &&
		    w->type != WT_TEXTFIELD && w->type != WT_CHECKBOX) {
			continue;
		}
		font_h = font_pixel_height(font);
		has_icon = w->icon[0] != '\0' &&
			icon_size(s, w->icon, &icon_w, &icon_h) == 0;

		if (w->type == WT_CHECKBOX) {
			int tw = text_pixel_width(font, title);

			w->h = font_h + 5;
			w->w = (int)(tw * 1.5);
			if (w->w < w->h) {
				w->w = w->h;
			}
			continue;
		}
		if (w->type == WT_TEXTFIELD) {
			int tw = text_pixel_width(font, title) + 40;

			w->h = font_h + 10;
			if (w->w < tw) {
				w->w = tw;
			}
			if (w->value > (int)strlen(w->title)) {
				w->value = (int)strlen(w->title);
			}
			continue;
		}
		if (w->type == WT_CHECKBOX) {
			int tw = text_pixel_width(font, title);

			w->h = font_h + 5;
			w->w = (int)(tw * 1.5);
			if (w->w < w->h) {
				w->w = w->h;
			}
			continue;
		}
		if (w->type == WT_TEXTFIELD) {
			int tw = text_pixel_width(font, title) + 40;

			w->h = font_h + 10;
			if (w->w < tw) {
				w->w = tw;
			}
			if (w->value > (int)strlen(w->title)) {
				w->value = (int)strlen(w->title);
			}
			continue;
		}
		if (w->type == WT_PUSHBUTTON) {
			if (!has_icon) {
				if (w->h < font_h + 12) {
					w->h = font_h + 12;
				}
				if (*title != '\0') {
					int tw = text_pixel_width(font,
						title) + 16;

					if (w->w < tw) {
						w->w = tw;
					}
				}
			} else if (*title == '\0') {
				if (w->h < icon_h + 10) {
					w->h = icon_h + 10;
				}
				if (w->w < icon_w + 10) {
					w->w = icon_w + 10;
				}
			} else {
				int tw = text_pixel_width(font, title) + 16;
				int mw = icon_w + 10 > tw ? icon_w + 10 : tw;
				int mh = icon_h + 2 * (font_h + 10);

				if (w->w < mw) {
					w->w = mw;
				}
				if (w->h < mh) {
					w->h = mh;
				}
			}
		} else if (!has_icon) {
			if (*title != '\0') {
				int tw = text_pixel_width(font, title) + 2;

				if (w->h < font_h + 2) {
					w->h = font_h + 2;
				}
				if (w->w < tw) {
					w->w = tw;
				}
			}
		} else if (*title == '\0') {
			if (w->h < icon_h) {
				w->h = icon_h;
			}
			if (w->w < icon_w) {
				w->w = icon_w;
			}
		} else {
			int tw = text_pixel_width(font, title) + 2;

			if (w->w < (icon_w > tw ? icon_w : tw)) {
				w->w = icon_w > tw ? icon_w : tw;
			}
			w->h = icon_h + font_h + 2;
		}
	}
}

static void draw_text(cairo_t *cr, int x, int y, int w, int h,
	const char *text, int align, unsigned long color, const char *font_name)
{
	PangoLayout *layout;
	PangoFontDescription *font;
	int tw;
	int th;
	double tx;

	if (text == NULL || *text == '\0') {
		return;
	}
	layout = pango_cairo_create_layout(cr);
	font = font_description(font_name);
	pango_layout_set_font_description(layout, font);
	pango_layout_set_text(layout, text, -1);
	pango_layout_get_pixel_size(layout, &tw, &th);
	set_color(cr, color);
	tx = x;
	if (align == ALIGN_CENTER) {
		tx = x + (w - tw) / 2.0;
	} else if (align == ALIGN_RIGHT) {
		tx = x + w - tw;
	}
	cairo_move_to(cr, tx, y + (h - th) / 2.0);
	pango_cairo_show_layout(cr, layout);
	pango_font_description_free(font);
	g_object_unref(layout);
}

/* Byte offset for a pixel position inside a TextField. */
static int textfield_offset_from_x(struct state *s, struct widget *w,
	double x)
{
	const char *font = w->font[0] != '\0' ? w->font : s->default_font;
	int len = (int)strlen(w->title);
	int best = 0;
	int best_dist = 1 << 30;
	int i;

	for (i = 0; i <= len; i++) {
		char prefix[256];
		int width;
		int dist;

		if (i >= (int)sizeof(prefix)) {
			break;
		}
		memcpy(prefix, w->title, (size_t)i);
		prefix[i] = '\0';
		width = text_pixel_width(font, prefix);
		dist = (int)(x - (w->x + 4 + width));
		if (dist < 0) {
			dist = -dist;
		}
		if (dist < best_dist) {
			best_dist = dist;
			best = i;
		}
	}
	return best;
}

static int textfield_caret_x(struct state *s, struct widget *w)
{
	const char *font = w->font[0] != '\0' ? w->font : s->default_font;
	char prefix[256];
	int len = (int)strlen(w->title);
	int value = w->value;

	if (value < 0) {
		value = 0;
	}
	if (value > len) {
		value = len;
	}
	if (value >= (int)sizeof(prefix)) {
		value = (int)sizeof(prefix) - 1;
	}
	memcpy(prefix, w->title, (size_t)value);
	prefix[value] = '\0';
	return w->x + 4 + text_pixel_width(font, prefix);
}

static void draw_textfield(struct state *s, cairo_t *cr, struct widget *w,
	struct colorset *cs)
{
	const char *font = w->font[0] != '\0' ? w->font : s->default_font;
	int font_h = font_pixel_height(font);
	int value;

	/* sunken border: shadow top/left, hilite bottom/right */
	set_color(cr, cs->shadow);
	cairo_rectangle(cr, w->x, w->y, w->w, 2);
	cairo_fill(cr);
	cairo_rectangle(cr, w->x, w->y, 2, w->h);
	cairo_fill(cr);
	set_color(cr, cs->hilite);
	cairo_rectangle(cr, w->x, w->y + w->h - 2, w->w, 2);
	cairo_fill(cr);
	cairo_rectangle(cr, w->x + w->w - 2, w->y, 2, w->h);
	cairo_fill(cr);
	/* inner background */
	set_color(cr, cs->bg);
	cairo_rectangle(cr, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	cairo_fill(cr);
	/* text, clipped to the inner area */
	cairo_save(cr);
	cairo_rectangle(cr, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	cairo_clip(cr);
	draw_text(cr, w->x + 4, w->y + 2, w->w - 8, w->h - 4, w->title,
		ALIGN_LEFT, cs->fg, font);
	cairo_restore(cr);
	/* caret */
	value = w->value;
	if (value < 0) {
		value = 0;
	}
	if (value > (int)strlen(w->title)) {
		value = (int)strlen(w->title);
	}
	if (s->focused_widget == w->id) {
		int caret_x = textfield_caret_x(s, w);
		int top = w->y + (w->h - font_h) / 2;

		set_color(cr, cs->fg);
		cairo_rectangle(cr, caret_x, top, 1, font_h);
		cairo_fill(cr);
	}
}


static int count_options(const char *title)
{
	int n = 1;
	const char *p;

	if (title == NULL || *title == '\0') {
		return 0;
	}
	for (p = title; *p != '\0'; p++) {
		if (*p == '|') {
			n++;
		}
	}
	return n;
}

static void option_text(const char *title, int index, char *out,
	size_t outsz)
{
	const char *p = title;
	int i = 0;

	out[0] = '\0';
	if (title == NULL) {
		return;
	}
	while (i < index && *p != '\0') {
		if (*p == '|') {
			i++;
		}
		p++;
	}
	{
		size_t n = 0;

		while (p[n] != '\0' && p[n] != '|' && n + 1 < outsz) {
			out[n] = p[n];
			n++;
		}
		out[n] = '\0';
	}
}

static void draw_option_list(struct state *s, cairo_t *cr,
	struct widget *w, struct colorset *cs, int framed)
{
	const char *font = w->font[0] != '\0' ? w->font : s->default_font;
	int font_h = font_pixel_height(font);
	int n = count_options(w->title);
	int i;

	if (framed) {
		/* menu-style raised body */
		draw_bevel(cr, w->x, w->y, w->w, w->h, 0, cs->bg,
			cs->hilite, cs->shadow);
	} else {
		/* list-style sunken body */
		set_color(cr, cs->shadow);
		cairo_rectangle(cr, w->x, w->y, w->w, 2);
		cairo_fill(cr);
		cairo_rectangle(cr, w->x, w->y, 2, w->h);
		cairo_fill(cr);
		set_color(cr, cs->hilite);
		cairo_rectangle(cr, w->x, w->y + w->h - 2, w->w, 2);
		cairo_fill(cr);
		cairo_rectangle(cr, w->x + w->w - 2, w->y, 2, w->h);
		cairo_fill(cr);
		set_color(cr, cs->bg);
		cairo_rectangle(cr, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
		cairo_fill(cr);
	}
	cairo_save(cr);
	cairo_rectangle(cr, w->x + 2, w->y + 2, w->w - 4, w->h - 4);
	cairo_clip(cr);
	for (i = 0; i < n; i++) {
		char text[512];
		int ty = w->y + 2 + i * font_h;

		if (ty + font_h > w->y + w->h) {
			break;
		}
		option_text(w->title, i, text, sizeof(text));
		if (i == w->value) {
			set_color(cr, cs->hilite);
			cairo_rectangle(cr, w->x + 2, ty, w->w - 4, font_h);
			cairo_fill(cr);
		}
		draw_text(cr, w->x + 6, ty, w->w - 12, font_h, text,
			ALIGN_LEFT, cs->fg, font);
	}
	cairo_restore(cr);
}

static void draw_radio(struct state *s, cairo_t *cr, struct widget *w,
	struct colorset *cs, int pressed)
{
	const char *label = w->locale_title[0] != '\0' ?
		w->locale_title : w->title;
	const char *font = w->font[0] != '\0' ? w->font : s->default_font;
	int h = w->h;
	int cx = w->x + h / 2;
	int cy = w->y + h / 2;
	int r = h / 2 - 2;

	draw_bevel(cr, w->x, w->y, h, h, pressed, cs->bg, cs->hilite,
		cs->shadow);
	set_color(cr, cs->shadow);
	cairo_set_line_width(cr, 1);
	cairo_arc(cr, cx, cy, r, 0, 2 * 3.14159265358979);
	cairo_stroke(cr);
	if (w->value) {
		set_color(cr, cs->fg);
		cairo_arc(cr, cx, cy, r * 0.45, 0, 2 * 3.14159265358979);
		cairo_fill(cr);
	}
	if (label[0] != '\0') {
		draw_text(cr, w->x + (int)(h * 1.3), w->y,
			w->w - (int)(h * 1.3), h, label, ALIGN_LEFT, cs->fg,
			font);
	}
}

static int scrollbar_range(struct widget *w, int *low, int *high)
{
	*low = w->value_min;
	*high = w->value_max;
	if (*high <= *low) {
		*high = *low + 10;
	}
	return *high - *low;
}

static void draw_scrollbar(struct state *s, cairo_t *cr, struct widget *w,
	struct colorset *cs, int vertical)
{
	int low;
	int high;
	int range = scrollbar_range(w, &low, &high);
	int value = w->value;
	int length = vertical ? w->h : w->w;
	int track = (vertical ? w->h : w->w) - 4;
	int thumb = 16;
	int pos;

	if (vertical && length < 8) {
		length = 8;
	}
	if (!vertical && length < 8) {
		length = 8;
	}
	if (track < thumb) {
		track = thumb;
	}
	pos = (int)((long)(track - thumb) * (value - low) / range);

	/* track */
	draw_bevel(cr, w->x, w->y, w->w, w->h, 0, cs->bg, cs->shadow,
		cs->hilite);
	/* thumb */
	if (vertical) {
		draw_bevel(cr, w->x + 2, w->y + 2 + pos, w->w - 4, thumb, 0,
			cs->bg, cs->hilite, cs->shadow);
	} else {
		draw_bevel(cr, w->x + 2 + pos, w->y + 2, thumb, w->h - 4, 0,
			cs->bg, cs->hilite, cs->shadow);
	}
	(void)s;
}

static void draw_dipstick(struct state *s, cairo_t *cr, struct widget *w,
	struct colorset *cs, int vertical)
{
	int low;
	int high;
	int range = scrollbar_range(w, &low, &high);
	int fraction = (w->value - low) * 100 / range;

	if (fraction < 0) {
		fraction = 0;
	}
	if (fraction > 100) {
		fraction = 100;
	}
	draw_bevel(cr, w->x, w->y, w->w, w->h, 0, cs->bg, cs->shadow,
		cs->hilite);
	set_color(cr, cs->fg);
	if (vertical) {
		int fill = (w->h - 4) * fraction / 100;

		cairo_rectangle(cr, w->x + 2, w->y + w->h - 2 - fill,
			w->w - 4, fill);
	} else {
		int fill = (w->w - 4) * fraction / 100;

		cairo_rectangle(cr, w->x + 2, w->y + 2, fill, w->h - 4);
	}
	cairo_fill(cr);
	(void)s;
}

static void draw_swallow_placeholder(struct state *s, cairo_t *cr,
	struct widget *w, struct colorset *cs)
{
	draw_bevel(cr, w->x, w->y, w->w, w->h, 0, cs->bg, cs->shadow,
		cs->hilite);
	draw_text(cr, w->x, w->y, w->w, w->h, "(swallow)",
		ALIGN_CENTER, cs->fg, s->default_font);
}


static void draw_checkbox(cairo_t *cr, struct state *s, struct widget *w,
	struct colorset *cs, int pressed)
{
	const char *label = w->locale_title[0] != '\0' ?
		w->locale_title : w->title;
	const char *font = w->font[0] != '\0' ? w->font : s->default_font;
	int h = w->h;
	int label_x = w->x + (int)(h * 1.3);

	/* square relief box */
	draw_bevel(cr, w->x, w->y, h, h, pressed, cs->bg, cs->hilite,
		cs->shadow);
	/* label */
	draw_text(cr, label_x, w->y, w->w - (label_x - w->x), h, label,
		ALIGN_LEFT, cs->fg, font);
	/* cross when checked */
	if (w->value) {
		cairo_set_line_width(cr, 2);
		set_color(cr, cs->fg);
		cairo_move_to(cr, w->x + 5, w->y + 5);
		cairo_line_to(cr, w->x + h - 6, w->y + h - 6);
		cairo_move_to(cr, w->x + 5, w->y + h - 6);
		cairo_line_to(cr, w->x + h - 6, w->y + 5);
		cairo_stroke(cr);
		cairo_set_line_width(cr, 1);
	}
}

static struct colorset *widget_colorset(struct state *s, struct widget *w)
{
	if (w->colorset >= 0 && w->colorset < 256 &&
	    s->colorsets[w->colorset].defined) {
		return &s->colorsets[w->colorset];
	}
	return active_colorset(s);
}

static void draw_widget_icon(cairo_t *cr, struct state *s,
	struct widget *w, struct colorset *cs, int pressed)
{
	const char *label = w->locale_title[0] != '\0' ?
		w->locale_title : w->title;
	const char *font = w->font[0] != '\0' ? w->font : s->default_font;
	const char *name = w->icon[0] != '\0' ? w->icon : NULL;
	cairo_surface_t *surface;
	int iw;
	int ih;
	int ix;
	int iy;
	int align = w->align;
	int offset = pressed ? 1 : 0;

	if (name == NULL) {
		if (w->type == WT_PUSHBUTTON) {
			draw_text(cr, w->x, w->y, w->w, w->h, label,
				align != ALIGN_NONE ? align : ALIGN_CENTER,
				cs->fg, font);
		} else {
			draw_text(cr, w->x, w->y, w->w, w->h, label,
				align, cs->fg, font);
		}
		return;
	}
	surface = load_icon_surface(s, name);
	if (surface == NULL) {
		/* Fall back to text so widgets stay usable. */
		draw_text(cr, w->x, w->y, w->w, w->h, label,
			align != ALIGN_NONE ? align : ALIGN_CENTER, cs->fg,
			font);
		return;
	}
	iw = cairo_image_surface_get_width(surface);
	ih = cairo_image_surface_get_height(surface);
	ix = w->x + (w->w - iw) / 2 + offset;
	iy = w->y + (w->h - ih) / 2 + offset;
	cairo_set_source_surface(cr, surface, ix, iy);
	cairo_paint(cr);

	if (label != NULL && *label != '\0') {
		int font_h = font_pixel_height(font);
		int top = w->y + ih + (w->h - ih) * 3 / 4;

		draw_text(cr, w->x, top, w->w, font_h, label,
			align != ALIGN_NONE ? align : ALIGN_CENTER, cs->fg,
			font);
	}
}

static void draw_frame(struct state *s, cairo_t *cr)
{
	struct colorset *window_cs = active_colorset(s);
	struct script *sc = &s->script;
	int i;

	set_color(cr, window_cs->bg);
	cairo_rectangle(cr, 0, 0, s->width, s->height);
	cairo_fill(cr);

	for (i = 0; i < sc->nwidgets; i++) {
		struct widget *w = &sc->widgets[i];
		struct colorset *cs = widget_colorset(s, w);
		int pressed = (sc->pressed_widget == w->id);

		if (w->hidden) {
			continue;
		}
		switch (w->type) {
		case WT_PUSHBUTTON:
			draw_bevel(cr, w->x, w->y, w->w, w->h, pressed,
				cs->bg, cs->hilite, cs->shadow);
			draw_widget_icon(cr, s, w, cs, pressed);
			break;
		case WT_ITEMDRAW:
			draw_widget_icon(cr, s, w, cs, 0);
			break;
		case WT_TEXTFIELD:
			draw_textfield(s, cr, w, cs);
			break;
		case WT_CHECKBOX:
			draw_checkbox(cr, s, w, cs, pressed);
			break;
		case WT_RADIOBUTTON:
			draw_radio(s, cr, w, cs, pressed);
			break;
		case WT_LIST:
			draw_option_list(s, cr, w, cs, 0);
			break;
		case WT_MENU:
			draw_option_list(s, cr, w, cs, 1);
			break;
		case WT_POPUPMENU: {
			const char *label = w->locale_title[0] != '\0' ?
				w->locale_title : w->title;
			char text[256];
			int tw;

			if (w->value > 0) {
				option_text(w->title, w->value, text,
					sizeof(text));
				label = text;
			}
			draw_bevel(cr, w->x, w->y, w->w, w->h, pressed,
				cs->bg, cs->hilite, cs->shadow);
			tw = (int)(w->h * 0.5);
			draw_text(cr, w->x + 4, w->y, w->w - tw - 8, w->h,
				label, ALIGN_LEFT, cs->fg,
				w->font[0] != '\0' ? w->font :
				s->default_font);
			/* down arrow */
			set_color(cr, cs->fg);
			cairo_move_to(cr, w->x + w->w - tw - 4,
				w->y + w->h / 2 - 3);
			cairo_line_to(cr, w->x + w->w - 6,
				w->y + w->h / 2 - 3);
			cairo_line_to(cr, w->x + w->w - tw / 2 - 5,
				w->y + w->h / 2 + 4);
			cairo_close_path(cr);
			cairo_fill(cr);
			break;
		}
		case WT_HSCROLLBAR:
			draw_scrollbar(s, cr, w, cs, 0);
			break;
		case WT_VSCROLLBAR:
			draw_scrollbar(s, cr, w, cs, 1);
			break;
		case WT_MINISCROLL:
			draw_scrollbar(s, cr, w, cs, 1);
			break;
		case WT_HDIPSTICK:
			draw_dipstick(s, cr, w, cs, 0);
			break;
		case WT_VDIPSTICK:
			draw_dipstick(s, cr, w, cs, 1);
			break;
		case WT_SWALLOWEXEC:
			draw_swallow_placeholder(s, cr, w, cs);
			break;
		case WT_RECTANGLE:
			/* Sunken separator: shadow top line, hilite below. */
			set_color(cr, cs->shadow);
			cairo_rectangle(cr, w->x, w->y, w->w,
				w->h > 2 ? 1 : w->h);
			cairo_fill(cr);
			if (w->h <= 2) {
				set_color(cr, cs->hilite);
				cairo_rectangle(cr, w->x, w->y + 1, w->w, 1);
				cairo_fill(cr);
			}
			break;
		default:
			/* Types beyond the P1-1 scope render as flat area. */
			break;
		}
	}
}

static void render(struct state *s)
{
	struct wl_shm_pool *pool;
	int stride = s->width * 4;
	size_t size = (size_t)stride * s->height;
	int fd;
	cairo_surface_t *image;
	cairo_t *cr;

	destroy_buffer(s);
	fd = create_shm_file(size);
	if (fd < 0) {
		log_msg("cannot create shm buffer: %s", strerror(errno));
		return;
	}
	s->pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (s->pixels == MAP_FAILED) {
		log_msg("mmap failed: %s", strerror(errno));
		close(fd);
		s->pixels = NULL;
		return;
	}
	s->pixels_size = size;

	pool = wl_shm_create_pool(s->shm, fd, (int32_t)size);
	s->buffer = wl_shm_pool_create_buffer(pool, 0, s->width, s->height,
		stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);

	image = cairo_image_surface_create_for_data(s->pixels,
		CAIRO_FORMAT_ARGB32, s->width, s->height, stride);
	cr = cairo_create(image);
	draw_frame(s, cr);
	cairo_destroy(cr);
	cairo_surface_flush(image);
	cairo_surface_destroy(image);
}

static void commit_frame(struct state *s)
{
	if (!s->configured || s->width <= 0 || s->height <= 0) {
		return;
	}
	render(s);
	if (s->buffer == NULL) {
		return;
	}
	wl_surface_attach(s->surface, s->buffer, 0, 0);
	wl_surface_damage_buffer(s->surface, 0, 0, s->width, s->height);
	wl_surface_commit(s->surface);
}

/* --- module output ---------------------------------------------------- */

static struct widget *widget_by_id(struct state *s, int id)
{
	int i;

	for (i = 0; i < s->script.nwidgets; i++) {
		if (s->script.widgets[i].id == id) {
			return &s->script.widgets[i];
		}
	}
	return NULL;
}

static void exec_lines_block(struct state *s, char **lines, int nlines,
	int start, int end);

static void dispatch_signal(struct state *s, struct widget *w, int signal);
static void native_bloc(struct state *s, const Bloc *bloc);

/* --- popup menu (xdg_popup) ------------------------------------------- */

static void popup_close(struct state *s)
{
	if (s->popup != NULL) {
		xdg_popup_destroy(s->popup);
		s->popup = NULL;
	}
	if (s->popup_xdg_surface != NULL) {
		xdg_surface_destroy(s->popup_xdg_surface);
		s->popup_xdg_surface = NULL;
	}
	if (s->popup_surface != NULL) {
		wl_surface_destroy(s->popup_surface);
		s->popup_surface = NULL;
	}
	if (s->popup_buffer != NULL) {
		wl_buffer_destroy(s->popup_buffer);
		s->popup_buffer = NULL;
	}
	if (s->popup_pixels != NULL) {
		munmap(s->popup_pixels, s->popup_size);
		s->popup_pixels = NULL;
	}
	s->popup_open = 0;
	s->popup_configured = 0;
	s->popup_hover = -1;
	s->pointer_surface = NULL;
}

static void popup_render(struct state *s)
{
	struct widget *w = widget_by_id(s, s->popup_widget_id);
	struct colorset *cs;
	cairo_surface_t *image;
	cairo_t *cr;
	const char *font;
	int font_h;
	int n;
	int i;
	int stride;

	if (!s->popup_open || w == NULL || s->popup_pixels == NULL) {
		return;
	}
	cs = widget_colorset(s, w);
	font = w->font[0] != '\0' ? w->font : s->default_font;
	font_h = font_pixel_height(font);
	if (font_h < 10) {
		font_h = 10;
	}
	n = count_options(w->title);
	stride = s->popup_w * 4;
	image = cairo_image_surface_create_for_data(s->popup_pixels,
		CAIRO_FORMAT_ARGB32, s->popup_w, s->popup_h, stride);
	cr = cairo_create(image);
	set_color(cr, cs->bg);
	cairo_rectangle(cr, 0, 0, s->popup_w, s->popup_h);
	cairo_fill(cr);
	set_color(cr, cs->shadow);
	cairo_rectangle(cr, 0, 0, s->popup_w, 1);
	cairo_fill(cr);
	cairo_rectangle(cr, 0, 0, 1, s->popup_h);
	cairo_fill(cr);
	set_color(cr, cs->hilite);
	cairo_rectangle(cr, 0, s->popup_h - 1, s->popup_w, 1);
	cairo_fill(cr);
	cairo_rectangle(cr, s->popup_w - 1, 0, 1, s->popup_h);
	cairo_fill(cr);
	for (i = 0; i < n; i++) {
		char text[512];
		int ty = 2 + i * font_h;

		if (ty + font_h > s->popup_h - 2) {
			break;
		}
		option_text(w->title, i, text, sizeof(text));
		if (i == s->popup_hover) {
			set_color(cr, cs->hilite);
			cairo_rectangle(cr, 2, ty, s->popup_w - 4, font_h);
			cairo_fill(cr);
		}
		draw_text(cr, 6, ty, s->popup_w - 12, font_h, text,
			ALIGN_LEFT, i == s->popup_hover ? cs->bg : cs->fg,
			font);
	}
	cairo_destroy(cr);
	cairo_surface_flush(image);
	cairo_surface_destroy(image);
}

static void popup_attach(struct state *s)
{
	if (!s->popup_open || s->popup_buffer == NULL ||
	    s->popup_surface == NULL) {
		return;
	}
	wl_surface_attach(s->popup_surface, s->popup_buffer, 0, 0);
	wl_surface_damage_buffer(s->popup_surface, 0, 0, s->popup_w,
		s->popup_h);
	wl_surface_commit(s->popup_surface);
}

static void popup_surface_configure(void *data,
	struct xdg_surface *surface, uint32_t serial)
{
	struct state *s = data;

	xdg_surface_ack_configure(surface, serial);
	s->popup_configured = 1;
	popup_render(s);
	popup_attach(s);
	log_msg("popup: configured %dx%d", s->popup_w, s->popup_h);
}

static const struct xdg_surface_listener popup_surface_listener = {
	.configure = popup_surface_configure,
};

static void popup_configure(void *data, struct xdg_popup *popup,
	int32_t x, int32_t y, int32_t width, int32_t height)
{
	struct state *s = data;

	(void)popup;
	(void)width;
	(void)height;
	log_msg("popup: geometry %d,%d", x, y);
}

static void popup_done(void *data, struct xdg_popup *popup)
{
	struct state *s = data;

	(void)popup;
	if (s->popup_open) {
		log_msg("popup: done");
	}
	popup_close(s);
}

static const struct xdg_popup_listener popup_listener = {
	.configure = popup_configure,
	.popup_done = popup_done,
};

static int popup_make_buffer(struct state *s)
{
	int stride = s->popup_w * 4;
	size_t size = (size_t)stride * s->popup_h;
	int fd;
	struct wl_shm_pool *pool;

	fd = create_shm_file(size);
	if (fd < 0) {
		return -1;
	}
	s->popup_pixels = mmap(NULL, size, PROT_READ | PROT_WRITE,
		MAP_SHARED, fd, 0);
	if (s->popup_pixels == MAP_FAILED) {
		s->popup_pixels = NULL;
		close(fd);
		return -1;
	}
	s->popup_size = size;
	pool = wl_shm_create_pool(s->shm, fd, (int32_t)size);
	s->popup_buffer = wl_shm_pool_create_buffer(pool, 0, s->popup_w,
		s->popup_h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return s->popup_buffer != NULL ? 0 : -1;
}

static void popup_open(struct state *s, struct widget *w, uint32_t serial)
{
	struct xdg_positioner *positioner;
	const char *font;
	int font_h;
	int n;

	if (w == NULL || s->wm_base == NULL || s->compositor == NULL ||
	    s->shm == NULL || s->xdg_surface == NULL) {
		return;
	}
	popup_close(s);
	font = w->font[0] != '\0' ? w->font : s->default_font;
	font_h = font_pixel_height(font);
	if (font_h < 10) {
		font_h = 10;
	}
	n = count_options(w->title);
	if (n <= 0) {
		log_msg("popup: widget %d has no options", w->id);
		return;
	}
	s->popup_widget_id = w->id;
	s->popup_w = w->w > 24 ? w->w : 24;
	s->popup_h = n * font_h + 4;
	s->popup_hover = (w->value >= 0 && w->value < n) ? w->value : 0;
	s->popup_surface = wl_compositor_create_surface(s->compositor);
	s->popup_xdg_surface = xdg_wm_base_get_xdg_surface(s->wm_base,
		s->popup_surface);
	xdg_surface_add_listener(s->popup_xdg_surface,
		&popup_surface_listener, s);
	positioner = xdg_wm_base_create_positioner(s->wm_base);
	xdg_positioner_set_size(positioner, s->popup_w, s->popup_h);
	xdg_positioner_set_anchor_rect(positioner, w->x, w->y + w->h,
		w->w, 1);
	xdg_positioner_set_anchor(positioner,
		XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(positioner,
		XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(positioner,
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X |
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y |
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);
	s->popup = xdg_surface_get_popup(s->popup_xdg_surface,
		s->xdg_surface, positioner);
	xdg_positioner_destroy(positioner);
	xdg_popup_add_listener(s->popup, &popup_listener, s);
	if (serial != 0 && s->seat != NULL) {
		xdg_popup_grab(s->popup, s->seat, serial);
	}
	if (popup_make_buffer(s) != 0) {
		log_msg("popup: cannot allocate buffer");
		popup_close(s);
		return;
	}
	s->popup_open = 1;
	s->popup_opened_ms = now_ms();
	wl_surface_commit(s->popup_surface);
	log_msg("popup: opened widget %d below %d,%d size %dx%d (%d rows, "
		"hover %d)", w->id, w->x, w->y + w->h, s->popup_w,
		s->popup_h, n, s->popup_hover);
}

static void popup_choose(struct state *s, int row)
{
	struct widget *w = widget_by_id(s, s->popup_widget_id);
	int n;

	if (!s->popup_open || w == NULL) {
		popup_close(s);
		return;
	}
	n = count_options(w->title);
	if (row < 0) {
		row = 0;
	}
	if (row >= n) {
		row = n > 0 ? n - 1 : 0;
	}
	w->value = row;
	log_msg("popup: widget %d selected row %d", w->id, row);
	popup_close(s);
	commit_frame(s);
	dispatch_signal(s, w, -1);
}

static void popup_hover_at(struct state *s, double y)
{
	struct widget *w = widget_by_id(s, s->popup_widget_id);
	const char *font;
	int font_h;
	int row;

	if (!s->popup_open || w == NULL) {
		return;
	}
	font = w->font[0] != '\0' ? w->font : s->default_font;
	font_h = font_pixel_height(font);
	if (font_h < 10) {
		font_h = 10;
	}
	row = (int)((y - 2) / font_h);
	if (row < 0) {
		row = 0;
	}
	if (row >= count_options(w->title)) {
		row = count_options(w->title) - 1;
	}
	if (row != s->popup_hover) {
		s->popup_hover = row;
		popup_render(s);
		popup_attach(s);
	}
}

static void update_scroll_from_pointer(struct state *s, struct widget *w)
{
	int low;
	int high;
	int range = scrollbar_range(w, &low, &high);
	int vertical = w->type == WT_VSCROLLBAR ||
		w->type == WT_MINISCROLL;
	double pos = vertical ? (s->pointer_y - w->y) :
		(s->pointer_x - w->x);
	double len = vertical ? w->h : w->w;
	int value;

	if (len < 8) {
		len = 8;
	}
	value = low + (int)(range * pos / len);
	if (value < low) {
		value = low;
	}
	if (value > high) {
		value = high;
	}
	w->value = value;
	log_msg("ScrollBar %d value=%d", w->id, w->value);
	commit_frame(s);
}

static void handle_widget_click(struct state *s, struct widget *w)
{
	if (w->type == WT_POPUPMENU) {
		popup_open(s, w, s->last_serial);
		return;
	}
	if (w->type == WT_CHECKBOX) {
		w->value = !w->value;
		log_msg("CheckBox %d value=%d", w->id, w->value);
		commit_frame(s);
	} else if (w->type == WT_RADIOBUTTON) {
		w->value = 1;
		log_msg("RadioButton %d value=%d", w->id, w->value);
		commit_frame(s);
	} else if (w->type == WT_LIST || w->type == WT_MENU) {
		const char *font = w->font[0] != '\0' ? w->font :
			s->default_font;
		int font_h = font_pixel_height(font);
		int index = (int)((s->pointer_y - w->y - 2) / font_h);
		int n = count_options(w->title);

		if (index < 0) {
			index = 0;
		}
		if (index >= n) {
			index = n > 0 ? n - 1 : 0;
		}
		w->value = index;
		log_msg("List %d value=%d", w->id, w->value);
		commit_frame(s);
	} else if (w->type == WT_HSCROLLBAR || w->type == WT_VSCROLLBAR ||
	    w->type == WT_MINISCROLL) {
		update_scroll_from_pointer(s, w);
	}
	dispatch_signal(s, w, -1);
}

static void dispatch_signal(struct state *s, struct widget *w, int signal)
{
	struct event_case *c = NULL;
	int i;

	for (i = 0; i < w->ncases; i++) {
		if (w->cases[i].signal == signal) {
			c = &w->cases[i];
			break;
		}
	}
	if (c == NULL) {
		log_msg("widget %d: no case for signal %d", w->id, signal);
		return;
	}
	log_msg("dispatch widget %d signal %d (%d line(s))", w->id, signal,
		c->nlines);
	if (s->script.native_ok && w->case_bloc_array != NULL) {
		native_bloc(s, &w->case_bloc_array[i]);
		return;
	}
	if (c->nlines > 0) {
		exec_lines_block(s, c->lines, c->nlines, 0, c->nlines);
	}
}

/* Returns 1 when the modifiers of the binding match the current state. */
static int mods_match(struct state *s, unsigned int mods)
{
	int ctrl = 0;
	int shift = 0;
	int alt = 0;

	if (mods & MOD_ANY) {
		return 1;
	}
	if (s->test_mods_active) {
		ctrl = (s->test_mods & MOD_CTRL) != 0;
		shift = (s->test_mods & MOD_SHIFT) != 0;
		alt = (s->test_mods & MOD_ALT) != 0;
	} else if (s->xkb_state != NULL) {
		ctrl = xkb_state_mod_name_is_active(s->xkb_state,
			XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
		shift = xkb_state_mod_name_is_active(s->xkb_state,
			XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
		alt = xkb_state_mod_name_is_active(s->xkb_state,
			XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
	}
	if (mods & MOD_NONE) {
		return !ctrl && !shift && !alt;
	}
	if (mods & MOD_CTRL) {
		if (!ctrl) {
			return 0;
		}
	} else if (ctrl) {
		return 0;
	}
	if (mods & MOD_SHIFT) {
		if (!shift) {
			return 0;
		}
	} else if (shift) {
		return 0;
	}
	if (mods & MOD_ALT) {
		if (!alt) {
			return 0;
		}
	} else if (alt) {
		return 0;
	}
	return 1;
}

static void textfield_insert(struct widget *w, const char *text)
{
	int len = (int)strlen(w->title);
	int ins = (int)strlen(text);

	if (ins <= 0 || len + ins >= (int)sizeof(w->title)) {
		return;
	}
	if (w->value < 0) {
		w->value = 0;
	}
	if (w->value > len) {
		w->value = len;
	}
	memmove(w->title + w->value + ins, w->title + w->value,
		(size_t)(len - w->value + 1));
	memcpy(w->title + w->value, text, (size_t)ins);
	w->value += ins;
}

static void textfield_delete_before(struct widget *w)
{
	int len = (int)strlen(w->title);
	int start;

	if (w->value <= 0 || len == 0) {
		return;
	}
	start = w->value - 1;
	while (start > 0 && ((unsigned char)w->title[start] & 0xC0) == 0x80) {
		start--;
	}
	memmove(w->title + start, w->title + w->value,
		(size_t)(len - w->value + 1));
	w->value = start;
}

static void textfield_delete_at(struct widget *w)
{
	int len = (int)strlen(w->title);
	int end;

	if (w->value >= len || len == 0) {
		return;
	}
	end = w->value + 1;
	while (end < len && ((unsigned char)w->title[end] & 0xC0) == 0x80) {
		end++;
	}
	memmove(w->title + w->value, w->title + end,
		(size_t)(len - end + 1));
}

static void textfield_move(struct widget *w, int direction)
{
	int len = (int)strlen(w->title);

	if (direction < 0) {
		if (w->value > 0) {
			w->value--;
			while (w->value > 0 &&
			    ((unsigned char)w->title[w->value] & 0xC0) == 0x80) {
				w->value--;
			}
		}
	} else {
		if (w->value < len) {
			w->value++;
			while (w->value < len &&
			    ((unsigned char)w->title[w->value] & 0xC0) == 0x80) {
				w->value++;
			}
		}
	}
}

static int dispatch_key_pass(struct state *s, unsigned int keysym,
	int any_pass)
{
	int i;

	for (i = 0; i < s->script.nkeys; i++) {
		struct key_binding *b = &s->script.keys[i];
		struct widget *w;
		int is_any = (b->mods & MOD_ANY) != 0;

		if ((any_pass && !is_any) || (!any_pass && is_any)) {
			continue;
		}
		if (b->keysym != keysym || !mods_match(s, b->mods)) {
			continue;
		}
		snprintf(s->script.last_string,
			sizeof(s->script.last_string), "%s", b->last_string);
		log_msg("key 0x%x -> widget %d signal %d (last='%s')",
			keysym, b->widget_id, b->signal, b->last_string);
		w = widget_by_id(s, b->widget_id);
		if (w != NULL) {
			dispatch_signal(s, w, b->signal);
		}
		return 1;
	}
	return 0;
}

static int dispatch_key(struct state *s, unsigned int keysym)
{
	/* Specific modifier bindings win over Key ... A (any) bindings. */
	if (dispatch_key_pass(s, keysym, 0)) {
		return 1;
	}
	return dispatch_key_pass(s, keysym, 1);
}

/* Feed an unbound key press to the focused TextField. */
static void textfield_key(struct state *s, uint32_t key)
{
	struct widget *w;
	char buf[32];
	int n;

	if (s->focused_widget < 0) {
		return;
	}
	w = widget_by_id(s, s->focused_widget);
	if (w == NULL || w->type != WT_TEXTFIELD) {
		return;
	}
	switch (xkb_state_key_get_one_sym(s->xkb_state, key + 8)) {
	case XKB_KEY_BackSpace:
		textfield_delete_before(w);
		break;
	case XKB_KEY_Delete:
		textfield_delete_at(w);
		break;
	case XKB_KEY_Left:
		textfield_move(w, -1);
		break;
	case XKB_KEY_Right:
		textfield_move(w, 1);
		break;
	case XKB_KEY_Home:
		w->value = 0;
		break;
	case XKB_KEY_End:
		w->value = (int)strlen(w->title);
		break;
	default:
		n = xkb_state_key_get_utf8(s->xkb_state, key + 8, buf,
			sizeof(buf));
		if (n > 0 && (unsigned char)buf[0] >= 0x20 &&
		    (unsigned char)buf[0] != 0x7f) {
			textfield_insert(w, buf);
		}
		break;
	}
	commit_frame(s);
}

/* --- Init execution: variables and expressions (P1-2) ---------------- */

static char *str_ndup(const char *s, size_t n)
{
	char *out = malloc(n + 1);

	if (out == NULL) {
		return NULL;
	}
	memcpy(out, s, n);
	out[n] = '\0';
	return out;
}

static void append_piece(char **buf, size_t *len, size_t *cap, const char *piece)
{
	size_t n = strlen(piece);
	size_t need = *len + n + 1;

	if (need > *cap) {
		size_t newcap = *cap;
		char *grown;

		while (newcap < need) {
			newcap *= 2;
		}
		grown = realloc(*buf, newcap);
		if (grown == NULL) {
			return;
		}
		*buf = grown;
		*cap = newcap;
	}
	memcpy(*buf + *len, piece, n);
	*len += n;
	(*buf)[*len] = '\0';
}

static const char *script_var_get(struct script *sc, const char *name)
{
	int i;

	for (i = 0; i < sc->nvars; i++) {
		if (strcmp(sc->vars[i].name, name) == 0) {
			return sc->vars[i].value;
		}
	}
	return "";
}

static void script_var_set(struct script *sc, const char *name,
	const char *value)
{
	int i;

	for (i = 0; i < sc->nvars; i++) {
		if (strcmp(sc->vars[i].name, name) == 0) {
			snprintf(sc->vars[i].value, sizeof(sc->vars[i].value),
				"%s", value);
			return;
		}
	}
	if (sc->nvars >= MAX_VARS) {
		log_msg("variable table full, dropping $%s", name);
		return;
	}
	snprintf(sc->vars[sc->nvars].name, sizeof(sc->vars[0].name), "%s",
		name);
	snprintf(sc->vars[sc->nvars].value, sizeof(sc->vars[0].value), "%s",
		value);
	sc->nvars++;
}

/* Split top-level tokens, honouring {} and "" and nested (). */
static int split_args(const char *p, char **args, int max)
{
	int n = 0;

	while (*p != '\0' && n < max) {
		const char *start;
		int brace = 0;
		int quote = 0;
		int paren = 0;

		while (isspace((unsigned char)*p)) {
			p++;
		}
		if (*p == '\0') {
			break;
		}
		start = p;
		while (*p != '\0') {
			if (*p == '{' && !quote) {
				brace = 1;
			} else if (*p == '}' && !quote) {
				brace = 0;
			} else if (*p == '"' && !brace) {
				quote = !quote;
			} else if (!brace && !quote) {
				if (*p == '(') {
					paren++;
				} else if (*p == ')' && paren > 0) {
					paren--;
				} else if (isspace((unsigned char)*p) &&
				    paren == 0) {
					break;
				}
			}
			p++;
		}
		args[n++] = str_ndup(start, (size_t)(p - start));
	}
	return n;
}

/* GetOutput: line is 1-based; col -1 = whole line, else 1-based word. */
static char *get_output(const char *cmd, int line, int col)
{
	FILE *f;
	char buf[32000];
	size_t n;
	const char *p;
	const char *end;
	int current;

	f = popen(cmd, "r");
	if (f == NULL) {
		log_msg("GetOutput: cannot run: %s", cmd);
		return strdup("");
	}
	n = fread(buf, 1, sizeof(buf) - 1, f);
	pclose(f);
	buf[n] = '\0';

	if (line < 1) {
		line = 1;
	}
	p = buf;
	current = 1;
	while (current < line && *p != '\0') {
		if (*p == '\n') {
			current++;
		}
		p++;
	}
	end = strchr(p, '\n');
	if (end == NULL) {
		end = p + strlen(p);
	}
	{
		int w = 1;
		const char *q = p;

		if (col == -1) {
			char *s = str_ndup(p, (size_t)(end - p));

			/* strip a trailing \r left by some tools */
			size_t sl = strlen(s);

			if (sl > 0 && s[sl - 1] == '\r') {
				s[sl - 1] = '\0';
			}
			return s;
		}
		while (q < end && w < col) {
			while (q < end && !isspace((unsigned char)*q)) {
				q++;
			}
			while (q < end && isspace((unsigned char)*q)) {
				q++;
			}
			w++;
		}
		{
			const char *ws = q;

			while (q < end && !isspace((unsigned char)*q)) {
				q++;
			}
			return str_ndup(ws, (size_t)(q - ws));
		}
	}
}

static char *eval_expr(struct state *s, const char *expr);
static int eval_int(struct state *s, const char *expr);
static char *eval_function(struct state *s, const char *inner);

static int script_wait_packet(struct state *s, struct compat_packet *pkt,
	int timeout_ms)
{
	struct pollfd pfd;
	int rc;

	if (s->from_fvwm < 0) {
		return -1;
	}
	pfd.fd = s->from_fvwm;
	pfd.events = POLLIN;
	rc = poll(&pfd, 1, timeout_ms);
	if (rc <= 0) {
		return -1;
	}
	return compat_read_packet(s->from_fvwm, pkt);
}

static char *script_launch(struct state *s, const char *args)
{
	char command[2048];
	int waited = 0;

	if (s->to_fvwm < 0) {
		return strdup("");
	}
	snprintf(command, sizeof(command), "LaunchScript %s", args);
	if (compat_send_text(s->to_fvwm, command, s->window_context) < 0) {
		log_msg("LaunchScript: cannot write to compatd");
		return strdup("");
	}
	while (waited < 5000) {
		struct compat_packet pkt;

		if (script_wait_packet(s, &pkt, 500) != 0) {
			waited += 500;
			continue;
		}
		if (pkt.type == COMPAT_M_STRING && pkt.size > 3) {
			const char *text = (const char *)&pkt.body[3];

			if (strncmp(text, "LAUNCHED", 8) == 0) {
				const char *id = text + 8;

				while (isspace((unsigned char)*id)) {
					id++;
				}
				log_msg("LaunchScript -> id '%s'", id);
				return strdup(id);
			}
		}
	}
	log_msg("LaunchScript: no response from compatd");
	return strdup("");
}

static char *script_receive(struct state *s, const char *sender,
	int timeout_ms)
{
	int waited = 0;

	if (s->from_fvwm < 0) {
		return strdup("");
	}
	while (waited < timeout_ms) {
		struct compat_packet pkt;

		if (script_wait_packet(s, &pkt, 200) != 0) {
			waited += 200;
			continue;
		}
		if (pkt.type == COMPAT_M_STRING && pkt.size > 3) {
			const char *text = (const char *)&pkt.body[3];
			unsigned long from = 0;
			int consumed = 0;

			if (sscanf(text, "ScriptMessage %lu %n", &from,
			    &consumed) == 1) {
				if (sender == NULL || *sender == '\0' ||
				    strtoul(sender, NULL, 10) == from) {
					log_msg("ReceivFromScript %lu: %.80s",
						from, text + consumed);
					return strdup(text + consumed);
				}
			}
		}
	}
	return strdup("");
}

static char *eval_function(struct state *s, const char *inner)
{
	char name[64];
	const char *p = inner;
	size_t n = 0;
	char *args[8];
	int nargs;
	char *result = NULL;
	int i;

	while (*p != '\0' && !isspace((unsigned char)*p) &&
	    n < sizeof(name) - 1) {
		name[n++] = *p++;
	}
	name[n] = '\0';
	nargs = split_args(p, args, 8);

	if (strcasecmp(name, "LaunchScript") == 0 && nargs >= 1) {
		char *args_text = eval_expr(s, args[0]);

		result = script_launch(s, args_text);
		free(args_text);
	} else if (strcasecmp(name, "GetScriptFather") == 0) {
		const char *father = getenv("FVWM_SCRIPT_FATHER");

		result = strdup(father != NULL ? father : "0");
	} else if (strcasecmp(name, "ReceivFromScript") == 0 && nargs >= 1) {
		char *sender = eval_expr(s, args[0]);

		result = script_receive(s, sender, 4000);
		free(sender);
	} else if (strcasecmp(name, "GetScriptArgument") == 0 && nargs >= 1) {
		char *idx_s = eval_expr(s, args[0]);
		int idx = atoi(idx_s);

		free(idx_s);
		if (idx >= 0 && idx < MAX_TABARGS &&
		    s->script.tabarg[idx] != NULL) {
			result = strdup(s->script.tabarg[idx]);
		} else {
			result = strdup("");
		}
	} else if ((strcasecmp(name, "Add") == 0 ||
	    strcasecmp(name, "Mult") == 0 ||
	    strcasecmp(name, "Div") == 0 ||
	    strcasecmp(name, "RemainderOfDiv") == 0) && nargs >= 2) {
		char *a_s = eval_expr(s, args[0]);
		char *b_s = eval_expr(s, args[1]);
		long a = atol(a_s);
		long b = atol(b_s);
		long r = 0;
		char out[64];

		if (strcasecmp(name, "Add") == 0) {
			r = a + b;
		} else if (strcasecmp(name, "Mult") == 0) {
			r = a * b;
		} else if (strcasecmp(name, "Div") == 0) {
			r = b != 0 ? a / b : 0;
		} else {
			r = b != 0 ? a % b : 0;
		}
		free(a_s);
		free(b_s);
		snprintf(out, sizeof(out), "%ld", r);
		result = strdup(out);
	} else if (strcasecmp(name, "GetTime") == 0) {
		char out[64];
		time_t now = time(NULL);

		snprintf(out, sizeof(out), "%ld",
			(long)(now - s->start_time));
		result = strdup(out);
	} else if (strcasecmp(name, "LastString") == 0 ||
	    strcasecmp(name, "GetLastString") == 0) {
		result = strdup(s->script.last_string);
	} else if (strcasecmp(name, "GetTitle") == 0 && nargs >= 1) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			result = strdup(w->locale_title[0] != '\0' ?
				w->locale_title : w->title);
		} else {
			result = strdup("");
		}
	} else if (strcasecmp(name, "GetValue") == 0 && nargs >= 1) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));
		char value[32];

		snprintf(value, sizeof(value), "%d", w != NULL ? w->value : 0);
		result = strdup(value);
	} else if (strcasecmp(name, "Gettext") == 0 && nargs >= 1) {
		char *source = eval_expr(s, args[0]);

		result = strdup(FGettext(source));
		free(source);
	} else if (strcasecmp(name, "GetOutput") == 0 && nargs >= 3) {
		char *cmd = eval_expr(s, args[0]);
		char *line_s = eval_expr(s, args[1]);
		char *col_s = eval_expr(s, args[2]);

		result = get_output(cmd, atoi(line_s), atoi(col_s));
		free(cmd);
		free(line_s);
		free(col_s);
	} else {
		log_msg("unsupported function: %s", name);
		result = strdup("");
	}
	for (i = 0; i < nargs; i++) {
		free(args[i]);
	}
	return result != NULL ? result : strdup("");
}

static char *eval_expr(struct state *s, const char *expr)
{
	size_t cap = 128;
	size_t len = 0;
	char *out = malloc(cap);
	const char *p = expr;

	if (out == NULL) {
		return NULL;
	}
	out[0] = '\0';
	while (*p != '\0') {
		if (isspace((unsigned char)*p)) {
			p++;
			continue;
		}
		if (*p == '{') {
			const char *close = strchr(p + 1, '}');

			if (close == NULL) {
				append_piece(&out, &len, &cap, p + 1);
				break;
			}
			{
				char *tmp = str_ndup(p + 1,
					(size_t)(close - p - 1));

				append_piece(&out, &len, &cap, tmp);
				free(tmp);
			}
			p = close + 1;
			continue;
		}
		if (*p == '"') {
			const char *close = strchr(p + 1, '"');

			if (close == NULL) {
				append_piece(&out, &len, &cap, p + 1);
				break;
			}
			{
				char *tmp = str_ndup(p + 1,
					(size_t)(close - p - 1));

				append_piece(&out, &len, &cap, tmp);
				free(tmp);
			}
			p = close + 1;
			continue;
		}
		if (*p == '$') {
			char name[128];
			size_t vn = 0;

			if (p[1] == '[') {
				/* Keep $[...] verbatim; compatd expands it as
				 * FVWM would. */
				const char *close = strchr(p + 2, ']');

				if (close != NULL) {
					char *tmp = str_ndup(p,
						(size_t)(close - p + 1));

					append_piece(&out, &len, &cap, tmp);
					free(tmp);
					p = close + 1;
					continue;
				}
			}
			p++;
			while (*p != '\0' &&
			    (isalnum((unsigned char)*p) || *p == '_' ||
			    *p == '.')) {
				if (vn < sizeof(name) - 1) {
					name[vn++] = *p;
				}
				p++;
			}
			name[vn] = '\0';
			append_piece(&out, &len, &cap,
				script_var_get(&s->script, name));
			continue;
		}
		if (*p == '(') {
			int depth = 1;
			int brace = 0;
			int quote = 0;
			const char *q = p + 1;

			while (*q != '\0' && depth > 0) {
				if (*q == '{' && !quote) {
					brace = 1;
				} else if (*q == '}' && !quote) {
					brace = 0;
				} else if (*q == '"' && !brace) {
					quote = !quote;
				} else if (!brace && !quote) {
					if (*q == '(') {
						depth++;
					} else if (*q == ')') {
						depth--;
					}
				}
				if (depth > 0) {
					q++;
				}
			}
			{
				char *inner = str_ndup(p + 1,
					(size_t)(q - p - 1));
				char *value = eval_function(s, inner);

				append_piece(&out, &len, &cap, value);
				free(inner);
				free(value);
			}
			p = (*q == ')') ? q + 1 : q;
			continue;
		}
		{
			const char *start = p;

			while (*p != '\0' && !isspace((unsigned char)*p) &&
			    *p != '{' && *p != '"' && *p != '$' &&
			    *p != '(' && *p != '}') {
				p++;
			}
			if (p == start) {
				p++;
				continue;
			}
			{
				char *tmp = str_ndup(start,
					(size_t)(p - start));

				append_piece(&out, &len, &cap, tmp);
				free(tmp);
			}
		}
	}
	return out;
}

static int eval_int(struct state *s, const char *expr)
{
	char *value = eval_expr(s, expr);
	int result = atoi(value);

	free(value);
	return result;
}

static void eval_copy(struct state *s, const char *expr, char *dst,
	size_t dstsz)
{
	char *value = eval_expr(s, expr);

	snprintf(dst, dstsz, "%s", value);
	free(value);
}

static int value_is_number(const char *value)
{
	char *end;

	if (value == NULL || *value == '\0') {
		return 0;
	}
	strtol(value, &end, 10);
	return *end == '\0';
}

static int find_compare(const char *cond, size_t *pos, size_t *oplen)
{
	int brace = 0;
	int quote = 0;
	size_t i;

	for (i = 0; cond[i] != '\0'; i++) {
		if (cond[i] == '{' && !quote) {
			brace = 1;
		} else if (cond[i] == '}' && !quote) {
			brace = 0;
		} else if (cond[i] == '"' && !brace) {
			quote = !quote;
		} else if (!brace && !quote) {
			if (cond[i] == '=' && cond[i + 1] == '=') {
				*pos = i;
				*oplen = 2;
				return 1;
			}
			if (cond[i] == '<' && cond[i + 1] == '>') {
				*pos = i;
				*oplen = 2;
				return 1;
			}
			if (cond[i] == '<' && cond[i + 1] == '=') {
				*pos = i;
				*oplen = 2;
				return 1;
			}
			if (cond[i] == '>' && cond[i + 1] == '=') {
				*pos = i;
				*oplen = 2;
				return 1;
			}
			if (cond[i] == '<' || cond[i] == '>') {
				*pos = i;
				*oplen = 1;
				return 1;
			}
		}
	}
	return 0;
}

static int eval_condition(struct state *s, const char *cond)
{
	size_t pos;
	size_t oplen;
	char *lhs;
	char *rhs;
	char *left;
	char *right;
	int result;

	if (!find_compare(cond, &pos, &oplen)) {
		char *value = eval_expr(s, cond);

		result = *value != '\0';
		free(value);
		return result;
	}
	lhs = str_ndup(cond, pos);
	rhs = strdup(cond + pos + oplen);
	left = eval_expr(s, lhs);
	right = eval_expr(s, rhs);

	if (value_is_number(left) && value_is_number(right)) {
		long l = strtol(left, NULL, 10);
		long r = strtol(right, NULL, 10);

		if (oplen == 2 && cond[pos] == '=') {
			result = l == r;
		} else if (oplen == 2 && cond[pos] == '<' &&
		    cond[pos + 1] == '>') {
			result = l != r;
		} else if (oplen == 2 && cond[pos] == '<') {
			result = l <= r;
		} else if (oplen == 2 && cond[pos] == '>') {
			result = l >= r;
		} else if (cond[pos] == '<') {
			result = l < r;
		} else {
			result = l > r;
		}
	} else {
		int cmp = strcmp(left, right);

		if (oplen == 2 && cond[pos] == '=') {
			result = cmp == 0;
		} else if (oplen == 2 && cond[pos] == '<' &&
		    cond[pos + 1] == '>') {
			result = cmp != 0;
		} else if (oplen == 2 && cond[pos] == '<') {
			result = cmp <= 0;
		} else if (oplen == 2 && cond[pos] == '>') {
			result = cmp >= 0;
		} else if (cond[pos] == '<') {
			result = cmp < 0;
		} else {
			result = cmp > 0;
		}
	}
	free(lhs);
	free(rhs);
	free(left);
	free(right);
	return result;
}

static void dispatch_signal(struct state *s, struct widget *w, int signal);
static int dispatch_key(struct state *s, unsigned int keysym);

static void exec_script_statement(struct state *s, const char *line)
{
	struct script *sc = &s->script;
	const char *p = line;
	char name[64];
	size_t n = 0;
	char *args[8];
	int nargs;
	int i;

	if (strncasecmp(p, "SendToScript", 12) == 0 &&
	    isspace((unsigned char)p[12])) {
		char *args[8];
		int nargs = split_args(trim((char *)p + 12), args, 8);
		char *target = nargs >= 1 ? eval_expr(s, args[0]) : NULL;
		char msg[1024] = "";
		size_t used = 0;
		int k;

		for (k = 1; k < nargs; k++) {
			char *piece = eval_expr(s, args[k]);
			size_t len = strlen(piece);

			if (used + len + 1 < sizeof(msg)) {
				memcpy(msg + used, piece, len);
				used += len;
				msg[used] = '\0';
			}
			free(piece);
		}
		if (target != NULL && target[0] != '\0' &&
		    s->to_fvwm >= 0) {
			char command[2048];

			snprintf(command, sizeof(command),
				"ScriptMessage %s %s", target, msg);
			if (compat_send_text(s->to_fvwm, command,
			    s->window_context) < 0) {
				log_msg("SendToScript: cannot write to compatd");
			} else {
				log_msg("SendToScript %s: %.80s", target, msg);
			}
		}
		free(target);
		for (k = 0; k < nargs; k++) {
			free(args[k]);
		}
		return;
	}
	if (strncasecmp(p, "Do", 2) == 0 &&
	    (isspace((unsigned char)p[2]) || p[2] == '{')) {
		char *command = eval_expr(s, trim((char *)p + 2));

		if (command != NULL && *command != '\0') {
			log_msg("Do -> %s", command);
			if (s->to_fvwm < 0) {
				log_msg("SendToModule ignored (no fvwm connection)");
			} else if (compat_send_text(s->to_fvwm, command,
			    s->window_context) < 0) {
				log_msg("cannot write to compatd");
			}
		}
		free(command);
		return;
	}
	if (strcasecmp(p, "Quit") == 0) {
		log_msg("Quit: exiting script");
		s->running = 0;
		return;
	}
	if (strncasecmp(p, "SendSignal", 10) == 0 &&
	    isspace((unsigned char)p[10])) {
		char *args[4];
		int nargs = split_args(trim((char *)p + 10), args, 4);
		int widget_id = nargs >= 1 ? eval_int(s, args[0]) : -1;
		int sig = nargs >= 2 ? eval_int(s, args[1]) : -1;
		struct widget *target = widget_by_id(s, widget_id);
		int k;

		if (target != NULL) {
			log_msg("SendSignal %d %d", widget_id, sig);
			dispatch_signal(s, target, sig);
		}
		for (k = 0; k < nargs; k++) {
			free(args[k]);
		}
		return;
	}
	if (strncasecmp(p, "Key", 3) == 0 &&
	    isspace((unsigned char)p[3])) {
		char *args[8];
		int nargs = split_args(trim((char *)p + 3), args, 8);
		struct key_binding *b;
		unsigned int mods = 0;
		int k;

		if (nargs >= 4 && s->script.nkeys < MAX_KEY_BINDINGS) {
			b = &s->script.keys[s->script.nkeys];
			memset(b, 0, sizeof(*b));
			b->keysym = xkb_keysym_from_name(args[0],
				XKB_KEYSYM_NO_FLAGS);
			{
				const char *m = args[1];

				if (strcmp(m, "A") == 0) {
					mods |= MOD_ANY;
				} else {
					if (strchr(m, 'N') != NULL) {
						mods |= MOD_NONE;
					}
					if (strchr(m, 'C') != NULL) {
						mods |= MOD_CTRL;
					}
					if (strchr(m, 'S') != NULL) {
						mods |= MOD_SHIFT;
					}
					if (strchr(m, 'M') != NULL ||
					    strchr(m, 'A') != NULL) {
						mods |= MOD_ALT;
					}
				}
			}
			b->mods = mods;
			b->widget_id = eval_int(s, args[2]);
			b->signal = eval_int(s, args[3]);
			b->last_string[0] = '\0';
			for (k = 4; k < nargs; k++) {
				char *piece = eval_expr(s, args[k]);
				size_t used = strlen(b->last_string);
				size_t room = sizeof(b->last_string) - used - 1;

				if (room > 0 && piece != NULL) {
					strncat(b->last_string, piece, room);
				}
				free(piece);
			}
			s->script.nkeys++;
			log_msg("Key %s mods=%u -> widget %d signal %d",
				args[0], mods, b->widget_id, b->signal);
		}
		for (k = 0; k < nargs; k++) {
			free(args[k]);
		}
		return;
	}
	if (strncasecmp(p, "Set", 3) == 0 && isspace((unsigned char)p[3])) {
		char var[64];
		size_t vn = 0;

		p += 3;
		while (isspace((unsigned char)*p)) {
			p++;
		}
		if (*p != '$') {
			log_msg("init: unsupported Set: %s", line);
			return;
		}
		p++;
		while (*p != '\0' &&
		    (isalnum((unsigned char)*p) || *p == '_' || *p == '.')) {
			if (vn < sizeof(var) - 1) {
				var[vn++] = *p;
			}
			p++;
		}
		var[vn] = '\0';
		while (isspace((unsigned char)*p)) {
			p++;
		}
		if (*p == '=') {
			p++;
		}
		{
			char *value = eval_expr(s, p);

			script_var_set(sc, var, value);
			log_msg("init: Set $%s = '%s'", var, value);
			free(value);
		}
		return;
	}

	while (*p != '\0' && !isspace((unsigned char)*p) &&
	    n < sizeof(name) - 1) {
		name[n++] = *p++;
	}
	name[n] = '\0';
	nargs = split_args(p, args, 8);

	if (strcasecmp(name, "ChangeTitle") == 0 && nargs >= 2) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			eval_copy(s, args[1], w->title, sizeof(w->title));
			log_msg("init: ChangeTitle %d = '%s'", w->id,
				w->title);
		}
	} else if (strcasecmp(name, "ChangeLocaleTitle") == 0 && nargs >= 2) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			eval_copy(s, args[1], w->locale_title,
				sizeof(w->locale_title));
		}
	} else if (strcasecmp(name, "ChangeWindowTitle") == 0 && nargs >= 1) {
		eval_copy(s, args[0], sc->window_title,
			sizeof(sc->window_title));
		if (s->toplevel != NULL) {
			xdg_toplevel_set_title(s->toplevel,
				sc->window_title[0] != '\0' ?
				sc->window_title : sc->title);
		}
		log_msg("init: ChangeWindowTitle = '%s'", sc->window_title);
	} else if (strcasecmp(name, "ChangeMinValue") == 0 && nargs >= 2) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			w->value_min = eval_int(s, args[1]);
			if (w->value < w->value_min) {
				w->value = w->value_min;
			}
			log_msg("ChangeMinValue %d = %d (value=%d)", w->id,
				w->value_min, w->value);
			commit_frame(s);
		}
	} else if (strcasecmp(name, "ChangeMaxValue") == 0 && nargs >= 2) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			w->value_max = eval_int(s, args[1]);
			if (w->value > w->value_max) {
				w->value = w->value_max;
			}
			log_msg("ChangeMaxValue %d = %d (value=%d)", w->id,
				w->value_max, w->value);
			commit_frame(s);
		}
	} else if (strcasecmp(name, "ChangeColorset") == 0 && nargs >= 2) {
		int id = eval_int(s, args[0]);
		int colorset = eval_int(s, args[1]);

		if (id == 0) {
			s->script.colorset = colorset;
		} else {
			struct widget *w = widget_by_id(s, id);

			if (w != NULL) {
				w->colorset = colorset;
			}
		}
		log_msg("ChangeColorset %d = %d", id, colorset);
		commit_frame(s);
	} else if (strcasecmp(name, "ChangeValue") == 0 && nargs >= 2) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			int value = eval_int(s, args[1]);

			if (w->type == WT_TEXTFIELD) {
				int len = (int)strlen(w->title);

				/* TextField value is the caret position. */
				if (value < 0) {
					value = 0;
				}
				if (value > len) {
					value = len;
				}
			}
			w->value = value;
			log_msg("ChangeValue %d = %d", w->id, w->value);
		}
	} else if (strcasecmp(name, "ChangePosition") == 0 && nargs >= 3) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			w->x = eval_int(s, args[1]);
			w->y = eval_int(s, args[2]);
		}
	} else if (strcasecmp(name, "ChangeSize") == 0 && nargs >= 3) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			w->w = eval_int(s, args[1]);
			w->h = eval_int(s, args[2]);
		}
	} else if (strcasecmp(name, "HideWidget") == 0 && nargs >= 1) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			w->hidden = 1;
			log_msg("init: HideWidget %d", w->id);
		}
	} else if (strcasecmp(name, "ShowWidget") == 0 && nargs >= 1) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			w->hidden = 0;
		}
	} else if (strcasecmp(name, "ChangeFont") == 0 && nargs >= 2) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			eval_copy(s, args[1], w->font, sizeof(w->font));
		}
	} else if (strcasecmp(name, "ChangeIcon") == 0 && nargs >= 2) {
		struct widget *w = widget_by_id(s, eval_int(s, args[0]));

		if (w != NULL) {
			eval_copy(s, args[1], w->icon, sizeof(w->icon));
		}
	} else if (strcasecmp(name, "WarpPointer") == 0) {
		log_msg("WarpPointer deferred (Wayland has no global warp)");
	} else {
		log_msg("init: unhandled instruction: %.100s", line);
	}
	for (i = 0; i < nargs; i++) {
		free(args[i]);
	}
}

static int find_matching_end(char **lines, int begin_index, int end)
{
	int depth = 0;
	int i;

	for (i = begin_index; i < end; i++) {
		if (strcasecmp(lines[i], "Begin") == 0) {
			depth++;
		} else if (strcasecmp(lines[i], "End") == 0) {
			depth--;
			if (depth == 0) {
				return i;
			}
		}
	}
	return end - 1;
}

static void exec_lines_block(struct state *s, char **lines, int nlines,
	int start, int end)
{
	int i = start;

	while (i < end) {
		const char *line = lines[i];

		if (!s->running) {
			break;
		}
		if (strcasecmp(line, "Begin") == 0 ||
		    strcasecmp(line, "End") == 0 ||
		    strcasecmp(line, "Else") == 0) {
			i++;
			continue;
		}
		if (strncasecmp(line, "While ", 6) == 0 &&
		    i + 1 < end && strcasecmp(lines[i + 1], "Begin") == 0) {
			char cond[1024];
			size_t clen;
			int body_end = find_matching_end(lines, i + 1, end);
			int guard = 0;

			snprintf(cond, sizeof(cond), "%s", line + 6);
			clen = strlen(cond);
			if (clen >= 3 &&
			    strcasecmp(cond + clen - 3, " Do") == 0) {
				cond[clen - 3] = '\0';
			}
			while (guard++ < 100000 && eval_condition(s, cond)) {
				exec_lines_block(s, lines, nlines, i + 2,
					body_end);
				if (!s->running) {
					break;
				}
			}
			i = body_end + 1;
			continue;
		}
		if (strncasecmp(line, "Loop ", 5) == 0 &&
		    i + 1 < end && strcasecmp(lines[i + 1], "Begin") == 0) {
			char *args[5];
			int nargs = split_args(line + 5, args, 5);
			int body_end = find_matching_end(lines, i + 1, end);
			int guard = 0;
			int k;

			if (nargs >= 3) {
				const char *vname = args[0];
				int first = eval_int(s, args[1]);
				int last = eval_int(s, args[2]);
				int value;

				if (vname[0] == '$') {
					vname++;
				}
				for (value = first;
				    value <= last && guard++ < 100000;
				    value++) {
					char val[32];

					snprintf(val, sizeof(val), "%d",
						value);
					script_var_set(&s->script, vname,
						val);
					exec_lines_block(s, lines, nlines,
						i + 2, body_end);
					if (!s->running) {
						break;
					}
				}
			}
			for (k = 0; k < nargs; k++) {
				free(args[k]);
			}
			i = body_end + 1;
			continue;
		}
		if (strncasecmp(line, "If", 2) == 0 &&
		    isspace((unsigned char)line[2]) &&
		    i + 1 < end && strcasecmp(lines[i + 1], "Begin") == 0) {
			char cond[1024];
			char *then;
			int truth;
			int body_end;
			int else_end = -1;

			snprintf(cond, sizeof(cond), "%s", line + 2);
			then = strcasestr(cond, "Then");
			if (then != NULL) {
				*then = '\0';
			}
			truth = eval_condition(s, trim(cond));
			body_end = i;
			if (i + 1 < end &&
			    strcasecmp(lines[i + 1], "Begin") == 0) {
				body_end = find_matching_end(lines, i + 1,
					end);
				if (body_end + 1 < end &&
				    strcasecmp(lines[body_end + 1],
				    "Else") == 0) {
					if (body_end + 2 < end &&
					    strcasecmp(
					    lines[body_end + 2],
					    "Begin") == 0) {
						else_end = find_matching_end(
							lines, body_end + 2,
							end);
					}
				}
			}
			if (truth) {
				if (body_end > i + 2) {
					exec_lines_block(s, lines, nlines,
						i + 2, body_end);
				}
			} else if (else_end > 0) {
				if (else_end > body_end + 3) {
					exec_lines_block(s, lines, nlines,
						body_end + 3, else_end);
				}
			}
			i = (else_end > 0 ? else_end : body_end) + 1;
			continue;
		}
		if (strncasecmp(line, "If", 2) == 0 &&
		    isspace((unsigned char)line[2])) {
			/* single-instruction form:
			 *   If cond Then <statement>
			 *   Else <statement>
			 * with no Begin/End block. */
			char cond[1024];
			char *then;
			int truth;
			int then_body = i + 1;
			int else_kw = then_body + 1;
			int has_else = else_kw < end &&
				strcasecmp(lines[else_kw], "Else") == 0;

			snprintf(cond, sizeof(cond), "%s", line + 2);
			then = strcasestr(cond, "Then");
			if (then != NULL) {
				*then = '\0';
			}
			truth = eval_condition(s, trim(cond));
			if (truth) {
				if (then_body < end) {
					exec_script_statement(s,
						lines[then_body]);
				}
			} else if (has_else && else_kw + 1 < end) {
				exec_script_statement(s, lines[else_kw + 1]);
			}
			if (!s->running) {
				return;
			}
			i = has_else ? else_kw + 2 : then_body + 1;
			continue;
		}
		exec_script_statement(s, line);
		if (!s->running) {
			return;
		}
		i++;
	}
}

static void execute_init(struct state *s)
{
	if (s->script.native_ok && s->script.init_bloc != NULL) {
		log_msg("init: executing %d instruction(s) (native Bloc)",
			s->script.init_bloc->NbInstr + 1);
		native_bloc(s, s->script.init_bloc);
		log_msg("init: done, %d variable(s)", s->script.nvars);
		return;
	}
	if (s->script.ninit_lines == 0) {
		return;
	}
	log_msg("init: executing %d statement line(s)",
		s->script.ninit_lines);
	exec_lines_block(s, s->script.init_lines, s->script.ninit_lines, 0,
		s->script.ninit_lines);
	log_msg("init: done, %d variable(s)", s->script.nvars);
}

static void dump_after_init(const struct script *sc)
{
	int i;

	if (getenv("NSCDE_WLV_DUMP") == NULL) {
		return;
	}
	log_msg("dump: after-init title='%s' vars=%d", 
		sc->window_title[0] != '\0' ? sc->window_title : sc->title,
		sc->nvars);
	for (i = 0; i < sc->nwidgets; i++) {
		const struct widget *w = &sc->widgets[i];

		log_msg("dump: after-init widget %d hidden=%d title='%s' "
			"pos=%d,%d size=%dx%d font='%s' colorset=%d value=%d "
			"locale='%s'",
			w->id, w->hidden, w->title, w->x, w->y, w->w, w->h,
			w->font, w->colorset, w->value, w->locale_title);
	}
	for (i = 0; i < sc->nvars; i++) {
		log_msg("dump: after-init var $%s='%s'", sc->vars[i].name,
			sc->vars[i].value);
	}
}

/* --- xdg shell -------------------------------------------------------- */

static void wm_base_ping(void *data, struct xdg_wm_base *wm_base,
	uint32_t serial)
{
	(void)data;
	xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
	.ping = wm_base_ping,
};

static void xdg_surface_configure(void *data, struct xdg_surface *surface,
	uint32_t serial)
{
	struct state *s = data;

	xdg_surface_ack_configure(surface, serial);
	commit_frame(s);
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = xdg_surface_configure,
};

static void toplevel_configure(void *data, struct xdg_toplevel *toplevel,
	int32_t width, int32_t height, struct wl_array *states)
{
	struct state *s = data;

	(void)toplevel;
	(void)states;
	if (width > 0 && height > 0 &&
	    (width != s->width || height != s->height)) {
		s->width = width;
		s->height = height;
	}
	s->configured = 1;
}

static void toplevel_configure_bounds(void *data,
	struct xdg_toplevel *toplevel, int32_t width, int32_t height)
{
	(void)data;
	(void)toplevel;
	(void)width;
	(void)height;
}

static void toplevel_wm_capabilities(void *data,
	struct xdg_toplevel *toplevel, struct wl_array *capabilities)
{
	(void)data;
	(void)toplevel;
	(void)capabilities;
}

static void toplevel_close(void *data, struct xdg_toplevel *toplevel)
{
	struct state *s = data;

	(void)toplevel;
	s->running = 0;
}

static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = toplevel_configure,
	.close = toplevel_close,
	.configure_bounds = toplevel_configure_bounds,
	.wm_capabilities = toplevel_wm_capabilities,
};

/* --- pointer ---------------------------------------------------------- */

static void pointer_enter(void *data, struct wl_pointer *pointer,
	uint32_t serial, struct wl_surface *surface, wl_fixed_t sx,
	wl_fixed_t sy)
{
	struct state *s = data;

	(void)pointer;
	(void)serial;
	s->pointer_surface = surface;
	s->pointer_x = wl_fixed_to_double(sx);
	s->pointer_y = wl_fixed_to_double(sy);
	if (s->popup_open && surface == s->popup_surface) {
		popup_hover_at(s, s->pointer_y);
	}
}

static void pointer_leave(void *data, struct wl_pointer *pointer,
	uint32_t serial, struct wl_surface *surface)
{
	(void)data;
	(void)pointer;
	(void)serial;
	(void)surface;
}

static void pointer_motion(void *data, struct wl_pointer *pointer,
	uint32_t time, wl_fixed_t sx, wl_fixed_t sy)
{
	struct state *s = data;

	(void)pointer;
	(void)time;
	s->pointer_x = wl_fixed_to_double(sx);
	s->pointer_y = wl_fixed_to_double(sy);
	if (s->popup_open && s->pointer_surface == s->popup_surface) {
		popup_hover_at(s, s->pointer_y);
	}
}

static struct widget *widget_at(struct state *s, double x, double y)
{
	int i;

	for (i = s->script.nwidgets - 1; i >= 0; i--) {
		struct widget *w = &s->script.widgets[i];

		if (x >= w->x && x < w->x + w->w &&
		    y >= w->y && y < w->y + w->h) {
			return w;
		}
	}
	return NULL;
}

static void pointer_button(void *data, struct wl_pointer *pointer,
	uint32_t serial, uint32_t time, uint32_t button, uint32_t button_state)
{
	struct state *s = data;
	struct widget *w;

	(void)pointer;
	(void)serial;
	(void)time;
	if (button != 0x110) { /* BTN_LEFT */
		return;
	}
	if (button_state == WL_POINTER_BUTTON_STATE_PRESSED) {
		s->last_serial = serial;
	}
	if (s->popup_open) {
		if (button_state == WL_POINTER_BUTTON_STATE_PRESSED) {
			if (s->pointer_surface == s->popup_surface) {
				int pick;

				popup_hover_at(s, s->pointer_y);
				pick = s->popup_hover >= 0 ?
					s->popup_hover : 0;
				popup_choose(s, pick);
			} else {
				popup_close(s);
			}
		}
		return;
	}
	if (button_state == WL_POINTER_BUTTON_STATE_PRESSED) {
		w = widget_at(s, s->pointer_x, s->pointer_y);
		if (w != NULL && w->type == WT_TEXTFIELD) {
			s->focused_widget = w->id;
			w->value = textfield_offset_from_x(s, w, s->pointer_x);
		} else {
			s->focused_widget = -1;
		}
		if (w != NULL) {
			s->script.pressed_widget = w->id;
			commit_frame(s);
		}
	} else {
		int pressed_id = s->script.pressed_widget;

		s->script.pressed_widget = -1;
		commit_frame(s);
		if (pressed_id >= 0) {
			w = widget_by_id(s, pressed_id);
			if (w != NULL) {
				handle_widget_click(s, w);
			}
		}
	}
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time,
	uint32_t axis, wl_fixed_t value)
{
	(void)data;
	(void)pointer;
	(void)time;
	(void)axis;
	(void)value;
}

static void pointer_frame(void *data, struct wl_pointer *pointer)
{
	(void)data;
	(void)pointer;
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer,
	uint32_t source)
{
	(void)data;
	(void)pointer;
	(void)source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer,
	uint32_t time, uint32_t axis)
{
	(void)data;
	(void)pointer;
	(void)time;
	(void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer,
	uint32_t axis, int32_t discrete)
{
	(void)data;
	(void)pointer;
	(void)axis;
	(void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_enter,
	.leave = pointer_leave,
	.motion = pointer_motion,
	.button = pointer_button,
	.axis = pointer_axis,
	.frame = pointer_frame,
	.axis_source = pointer_axis_source,
	.axis_stop = pointer_axis_stop,
	.axis_discrete = pointer_axis_discrete,
};

/* --- keyboard --------------------------------------------------------- */

static void keyboard_keymap(void *data, struct wl_keyboard *keyboard,
	uint32_t format, int32_t fd, uint32_t size)
{
	struct state *s = data;

	(void)keyboard;
	if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 &&
	    s->xkb_context != NULL && size > 0) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);

		if (map != MAP_FAILED) {
			struct xkb_keymap *keymap = xkb_keymap_new_from_string(
				s->xkb_context, map,
				XKB_KEYMAP_FORMAT_TEXT_V1,
				XKB_KEYMAP_COMPILE_NO_FLAGS);

			munmap(map, size);
			if (keymap != NULL) {
				struct xkb_state *xstate = xkb_state_new(
					keymap);

				if (xstate != NULL) {
					if (s->xkb_state != NULL) {
						xkb_state_unref(s->xkb_state);
					}
					if (s->xkb_keymap != NULL) {
						xkb_keymap_unref(s->xkb_keymap);
					}
					s->xkb_keymap = keymap;
					s->xkb_state = xstate;
				} else {
					xkb_keymap_unref(keymap);
				}
			}
		}
	}
	close(fd);
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard,
	uint32_t serial, struct wl_surface *surface, struct wl_array *keys)
{
	(void)data;
	(void)keyboard;
	(void)serial;
	(void)surface;
	(void)keys;
}

static void keyboard_leave(void *data, struct wl_keyboard *keyboard,
	uint32_t serial, struct wl_surface *surface)
{
	(void)data;
	(void)keyboard;
	(void)serial;
	(void)surface;
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard,
	uint32_t serial, uint32_t time, uint32_t key, uint32_t key_state)
{
	struct state *s = data;

	(void)keyboard;
	(void)serial;
	(void)time;
	if (key_state != WL_KEYBOARD_KEY_STATE_PRESSED) {
		return;
	}
	if (s->xkb_state != NULL) {
		xkb_keysym_t sym = xkb_state_key_get_one_sym(s->xkb_state,
			key + 8);

		if (sym != XKB_KEY_NoSymbol && dispatch_key(s, sym)) {
			return;
		}
		textfield_key(s, key);
	}
}

static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard,
	uint32_t serial, uint32_t depressed, uint32_t latched,
	uint32_t locked, uint32_t group)
{
	struct state *s = data;

	(void)keyboard;
	(void)serial;
	if (s->xkb_state != NULL) {
		xkb_state_update_mask(s->xkb_state, depressed, latched,
			locked, 0, 0, group);
	}
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard,
	int32_t rate, int32_t delay)
{
	(void)data;
	(void)keyboard;
	(void)rate;
	(void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = keyboard_keymap,
	.enter = keyboard_enter,
	.leave = keyboard_leave,
	.key = keyboard_key,
	.modifiers = keyboard_modifiers,
	.repeat_info = keyboard_repeat_info,
};

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps)
{
	struct state *s = data;

	if ((caps & WL_SEAT_CAPABILITY_POINTER) && s->pointer == NULL) {
		s->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(s->pointer, &pointer_listener, s);
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) &&
	    s->pointer != NULL) {
		wl_pointer_destroy(s->pointer);
		s->pointer = NULL;
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && s->keyboard == NULL) {
		s->keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(s->keyboard, &keyboard_listener, s);
	} else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) &&
	    s->keyboard != NULL) {
		wl_keyboard_destroy(s->keyboard);
		s->keyboard = NULL;
	}
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
	(void)data;
	(void)seat;
	(void)name;
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_capabilities,
	.name = seat_name,
};

/* --- registry --------------------------------------------------------- */

static void registry_global(void *data, struct wl_registry *registry,
	uint32_t name, const char *interface, uint32_t version)
{
	struct state *s = data;

	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		s->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		s->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		s->wm_base = wl_registry_bind(registry, name,
			&xdg_wm_base_interface, version >= 4 ? 4 : version);
		xdg_wm_base_add_listener(s->wm_base, &wm_base_listener, s);
	} else if (strcmp(interface, wl_seat_interface.name) == 0) {
		s->seat = wl_registry_bind(registry, name, &wl_seat_interface,
			version >= 5 ? 5 : version);
		wl_seat_add_listener(s->seat, &seat_listener, s);
	}
}

static void registry_global_remove(void *data, struct wl_registry *registry,
	uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

/* --- module handshake ------------------------------------------------- */

static void module_handshake(struct state *s, const char *script_path)
{
	unsigned long mask;
	struct compat_packet pkt;

	mask = COMPAT_M_NEW_DESK | COMPAT_M_END_WINDOWLIST | COMPAT_M_STRING |
		COMPAT_M_MAP | COMPAT_M_RES_NAME | COMPAT_M_RES_CLASS |
		COMPAT_M_CONFIG_INFO | COMPAT_M_END_CONFIG_INFO |
		COMPAT_M_WINDOW_NAME | COMPAT_M_SENDCONFIG;
	compat_send_mask(s->to_fvwm, mask);
	compat_send_mask(s->to_fvwm, COMPAT_MX_PROPERTY_CHANGE);
	compat_request_config(s->to_fvwm, "*FvwmScript");

	while (compat_read_packet(s->from_fvwm, &pkt) == 0) {
		const char *text;

		if (pkt.type == COMPAT_M_END_CONFIG_INFO) {
			break;
		}
		if (pkt.type != COMPAT_M_CONFIG_INFO || pkt.size < 4) {
			continue;
		}
		text = (const char *)&pkt.body[3];
		if (strncasecmp(text, "ImagePath ", 10) == 0) {
			snprintf(s->image_path, sizeof(s->image_path), "%s",
				text + 10);
		} else if (strncasecmp(text, "Colorset ", 9) == 0) {
			unsigned int index;
			unsigned long fg;
			unsigned long bg;
			unsigned long hi;
			unsigned long sh;

			if (sscanf(text, "Colorset %x %lx %lx %lx %lx",
			    &index, &fg, &bg, &hi, &sh) == 5 &&
			    index < 256) {
				s->colorsets[index].defined = 1;
				s->colorsets[index].fg = fg;
				s->colorsets[index].bg = bg;
				s->colorsets[index].hilite = hi;
				s->colorsets[index].shadow = sh;
			}
		} else if (strncasecmp(text, "*FvwmScript: DefaultColorset", 28)
		    == 0) {
			s->default_colorset = atoi(text + 28);
		} else if (strncasecmp(text, "*FvwmScript: DefaultFont", 24) == 0) {
			const char *font = text + 24;

			while (*font == ' ' || *font == '"') {
				font++;
			}
			snprintf(s->default_font, sizeof(s->default_font), "%s",
				font);
		}
	}
	compat_send_window_list_request(s->to_fvwm);
	(void)script_path;
}

/* --- wayland setup ---------------------------------------------------- */

static int wayland_init(struct state *s)
{
	s->display = wl_display_connect(NULL);
	if (s->display == NULL) {
		log_msg("cannot connect to Wayland display");
		return -1;
	}
	s->xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (s->xkb_context != NULL) {
		s->xkb_keymap = xkb_keymap_new_from_names(s->xkb_context,
			NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
		if (s->xkb_keymap != NULL) {
			s->xkb_state = xkb_state_new(s->xkb_keymap);
		}
	}
	s->registry = wl_display_get_registry(s->display);
	wl_registry_add_listener(s->registry, &registry_listener, s);
	if (wl_display_roundtrip(s->display) < 0) {
		return -1;
	}
	if (s->compositor == NULL || s->shm == NULL || s->wm_base == NULL) {
		log_msg("missing compositor/shm/xdg-shell globals");
		return -1;
	}

	s->surface = wl_compositor_create_surface(s->compositor);
	s->xdg_surface = xdg_wm_base_get_xdg_surface(s->wm_base, s->surface);
	xdg_surface_add_listener(s->xdg_surface, &xdg_surface_listener, s);
	s->toplevel = xdg_surface_get_toplevel(s->xdg_surface);
	xdg_toplevel_add_listener(s->toplevel, &toplevel_listener, s);
	xdg_toplevel_set_title(s->toplevel,
		s->script.title[0] != '\0' ? s->script.title : "FvwmScript");
	xdg_toplevel_set_app_id(s->toplevel, "FvwmScript");
	wl_surface_commit(s->surface);

	s->width = s->script.width;
	s->height = s->script.height;
	/* Wait for the first configure. */
	while (!s->configured && s->running) {
		if (wl_display_dispatch(s->display) < 0) {
			return -1;
		}
	}
	return 0;
}

/* --- parse statistics (P2-2 dual-parse comparison) -------------------- */

static int count_exec_lines(const struct event_case *c)
{
	int count = 0;
	int i;

	for (i = 0; i < c->nlines; i++) {
		const char *line = c->lines[i];

		if ((strncasecmp(line, "Do", 2) == 0 &&
		    (isspace((unsigned char)line[2]) || line[2] == '{')) ||
		    (strncasecmp(line, "Exec", 4) == 0 &&
		    isspace((unsigned char)line[4]))) {
			count++;
		}
	}
	return count;
}

static void print_parse_stats(struct script *sc)
{
	int i;

	printf("PARSE-STATS objects=%d widgets=", sc->nwidgets);
	for (i = 0; i < sc->nwidgets; i++) {
		struct widget *w = &sc->widgets[i];
		int dos = 0;
		int c;

		for (c = 0; c < w->ncases; c++) {
			dos += count_exec_lines(&w->cases[c]);
		}
		printf("%s%d:%s:%d:%d", i == 0 ? "" : ",", w->id,
			widget_type_name(w->type), w->ncases, dos);
	}
	printf("\n");
	fflush(stdout);
}


/* --- fvwm3 parser bridge (P2-3) --------------------------------------- */

/*
 * The vendored fvwm3 grammar compiles scripts into Bloc/Instr tables.
 * For execution we translate those tables back into the source-level
 * statement lines understood by the existing interpreter (exec_lines_block),
 * which keeps all Phase 1 semantics (Set/If/Do/SendSignal/Key/...) intact
 * while removing the hand parser's widget cap.
 */

#include "parser-entry.h"

extern TabObj *tabobj;
extern int nbobj;
extern ScriptProp *scriptprop;
extern CaseObj *TabCObj;
extern Bloc **TabIObj;
extern char **TabNVar;
extern char **TabVVar;
extern int NbVar;
extern FILE *yyin;
extern int yyparse(void);
extern char *ScriptName;
void InitVarGlob(void);

struct repr_buf {
	char *data;
	size_t len;
	size_t cap;
};

static void repr_init(struct repr_buf *b)
{
	b->cap = 256;
	b->len = 0;
	b->data = calloc(1, b->cap);
}

static void repr_free(struct repr_buf *b)
{
	free(b->data);
	b->data = NULL;
	b->len = b->cap = 0;
}

static void repr_add(struct repr_buf *b, const char *text)
{
	size_t n = strlen(text);

	if (b->len + n + 1 > b->cap) {
		while (b->len + n + 1 > b->cap) {
			b->cap *= 2;
		}
		b->data = realloc(b->data, b->cap);
	}
	memcpy(b->data + b->len, text, n + 1);
	b->len += n;
}

static const char *fvwm_func_name(int code)
{
	static const char *names[] = {
		NULL,
		"GetValue", "GetTitle", "GetOutput", "NumToHex", "HexToNum",
		"Add", "Mult", "Div", "StrCopy", "LaunchScript",
		"GetScriptFather", "ReceivFromScript", "RemainderOfDiv",
		"GetTime", "GetScriptArgument", "GetFore", "GetBack",
		"GetHili", "GetShad", "GetMinValue", "GetMaxValue", "GetPid",
		"SendMsgAndGet", "Parse", "LastString", "Gettext"
	};

	if (code <= 0 || code >= (int)(sizeof(names) / sizeof(names[0]))) {
		return NULL;
	}
	return names[code];
}

static int fvwm_func_argc(int code)
{
	switch (code) {
	case 1: case 2: case 5: case 10: case 12: case 15: case 16:
	case 17: case 18: case 19: case 20: case 21:
		return 1;
	case 3: case 9: case 23:
		return 3;
	case 4: case 6: case 7: case 8: case 13: case 24:
		return 2;
	case 11: case 14: case 22: case 25:
		return 0;
	case 26:
		return 1;
	default:
		return 0;
	}
}

static int repr_one_arg(long *args, int nargs, int *pos, struct repr_buf *b);

static int repr_arg_sequence(long *args, int nargs, int start,
	struct repr_buf *b)
{
	int pos = start;

	while (pos < nargs) {
		if (repr_one_arg(args, nargs, &pos, b) != 0) {
			return -1;
		}
	}
	return 0;
}

static int repr_arg_sequence_sep(long *args, int nargs, int start,
	struct repr_buf *b)
{
	int pos = start;
	int first = 1;

	while (pos < nargs) {
		if (!first) {
			repr_add(b, " ");
		}
		if (repr_one_arg(args, nargs, &pos, b) != 0) {
			return -1;
		}
		first = 0;
	}
	return 0;
}

/* Raw value (unquoted) for Key's key/modifier arguments. */
static void repr_raw_value(long *args, int nargs, int *pos, char *out,
	size_t outsz)
{
	long v;

	out[0] = '\0';
	if (*pos >= nargs) {
		return;
	}
	v = args[(*pos)++];
	if (v >= 200000) {
		snprintf(out, outsz, "%ld", v - 200000);
	} else if (v >= 0 && v <= NbVar && TabNVar != NULL && TabVVar != NULL) {
		if (TabNVar[v] != NULL && *TabNVar[v] != '\0') {
			snprintf(out, outsz, "%s", TabNVar[v]);
		} else if (TabVVar[v] != NULL) {
			snprintf(out, outsz, "%s", TabVVar[v]);
		}
	}
}

static int repr_one_arg(long *args, int nargs, int *pos, struct repr_buf *b)
{
	long v;
	char tmp[64];

	if (*pos >= nargs) {
		return -1;
	}
	v = args[*pos];
	(*pos)++;

	if (v == 199999) {
		repr_add(b, "-1");
		return 0;
	}
	if (v == 199998) {
		repr_add(b, "-2");
		return 0;
	}
	if (v >= 200000) {
		snprintf(tmp, sizeof(tmp), "%ld", v - 200000);
		repr_add(b, tmp);
		return 0;
	}
	if (v <= -249000) {
		/* comparison operator used as an argument value */
		static const char *ops[] = {
			NULL, "<", "<=", "==", ">=", ">", "<>"
		};
		int id = (int)(v + 250000);

		if (id >= 1 && id <= 6) {
			repr_add(b, ops[id]);
			return 0;
		}
		repr_add(b, "==");
		return 0;
	}
	if (v < 0) {
		int code = (int)(v + 150000);
		int argc = fvwm_func_argc(code);
		const char *name = fvwm_func_name(code);
		int i;

		if (name == NULL) {
			repr_add(b, "{}");
			return 0;
		}
		repr_add(b, "(");
		repr_add(b, name);
		for (i = 0; i < argc; i++) {
			repr_add(b, " ");
			if (repr_one_arg(args, nargs, pos, b) != 0) {
				break;
			}
		}
		repr_add(b, ")");
		return 0;
	}
	/* variable id (0..NbVar); constants have an empty name */
	{
		int id = (int)v;
		const char *name = (id >= 0 && id <= NbVar && TabNVar != NULL) ?
			TabNVar[id] : NULL;
		const char *value = (id >= 0 && id <= NbVar && TabVVar != NULL) ?
			TabVVar[id] : NULL;

		if (name != NULL && *name != '\0') {
			repr_add(b, "$");
			repr_add(b, name);
		} else if (value != NULL) {
			repr_add(b, "{");
			repr_add(b, value);
			repr_add(b, "}");
		} else {
			repr_add(b, "{}");
		}
	}
	return 0;
}

static void add_line(char ***lines, int *n, int *cap, const char *line)
{
	if (*n >= *cap) {
		*cap = *cap == 0 ? 16 : *cap * 2;
		*lines = realloc(*lines, (size_t)*cap * sizeof(char *));
	}
	(*lines)[(*n)++] = strdup(line);
}

static void repr_bloc_to_lines(const Bloc *bloc, char ***lines, int *n,
	int *cap, int depth);

static void repr_arg_lines(const Bloc *bloc, char ***lines, int *n, int *cap,
	int depth, const char *prefix)
{
	struct repr_buf b;
	char *line;

	repr_init(&b);
	repr_add(&b, prefix);
	if (bloc != NULL && bloc->NbInstr >= 0 &&
	    repr_arg_sequence(bloc->TabInstr[0].TabArg,
	    bloc->TabInstr[0].NbArg, 0, &b) == 0) {
		/* unused: this helper exists for symmetry */
	}
	line = b.data;
	add_line(lines, n, cap, line);
	repr_free(&b);
	(void)depth;
}

static void repr_bloc_to_lines(const Bloc *bloc, char ***lines, int *n,
	int *cap, int depth)
{
	int i;

	if (bloc == NULL || depth > 16) {
		return;
	}
	for (i = 0; i <= bloc->NbInstr; i++) {
		const Instr *in = &bloc->TabInstr[i];
		struct repr_buf b;

		repr_init(&b);
		switch (in->Type) {
		case 1: /* Exec / Do */
			repr_add(&b, "Do ");
			repr_arg_sequence(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 2:
			repr_add(&b, "HideWidget ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 3:
			repr_add(&b, "ShowWidget ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 4:
			repr_add(&b, "ChangeValue ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 5:
			repr_add(&b, "ChangePosition ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 6:
			repr_add(&b, "ChangeSize ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 7:
			repr_add(&b, "ChangeIcon ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 8:
			repr_add(&b, "ChangeTitle ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 9:
			repr_add(&b, "ChangeFont ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 10:
			repr_add(&b, "ChangeForeColor ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 11: { /* Set $var = expr */
			int pos = 0;
			struct repr_buf expr;

			repr_init(&expr);
			if (in->NbArg >= 1) {
				int id = in->TabArg[0];
				const char *name = (id >= 0 && id <= NbVar &&
					TabNVar != NULL) ? TabNVar[id] : NULL;

				pos = 1;
				repr_add(&b, "Set $");
				if (name != NULL) {
					repr_add(&b, name);
				}
				repr_add(&b, " = ");
				repr_arg_sequence(in->TabArg, in->NbArg, pos,
					&expr);
				repr_add(&b, expr.data);
				repr_free(&expr);
			}
			add_line(lines, n, cap, b.data);
			break;
		}
		case 12:
			repr_add(&b, "SendSignal ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 13:
			add_line(lines, n, cap, "Quit");
			break;
		case 14: { /* If */
			int cond_n = in->NbArg - 2;
			int pos = 0;
			struct repr_buf lhs;
			struct repr_buf rhs;
			int block_then = cond_n;
			int block_else = cond_n + 1;
			const char *op = "==";
			int op_id;

			repr_init(&lhs);
			repr_init(&rhs);
			repr_one_arg(in->TabArg, cond_n, &pos, &lhs);
			op_id = pos < cond_n ? (int)(in->TabArg[pos] + 250000) :
				3;
			pos++;
			repr_one_arg(in->TabArg, cond_n, &pos, &rhs);
			{
				static const char *ops[] = {
					NULL, "<", "<=", "==", ">=", ">", "<>"
				};

				if (op_id >= 1 && op_id <= 6) {
					op = ops[op_id];
				}
			}
			repr_add(&b, "If ");
			repr_add(&b, lhs.data);
			repr_add(&b, " ");
			repr_add(&b, op);
			repr_add(&b, " ");
			repr_add(&b, rhs.data);
			repr_add(&b, " Then");
			add_line(lines, n, cap, b.data);
			add_line(lines, n, cap, "Begin");
			repr_bloc_to_lines((const Bloc *)in->TabArg[block_then],
				lines, n, cap, depth + 1);
			add_line(lines, n, cap, "End");
			if (block_else < in->NbArg &&
			    in->TabArg[block_else] != 0) {
				add_line(lines, n, cap, "Else");
				add_line(lines, n, cap, "Begin");
				repr_bloc_to_lines(
					(const Bloc *)in->TabArg[block_else],
					lines, n, cap, depth + 1);
				add_line(lines, n, cap, "End");
			}
			repr_free(&lhs);
			repr_free(&rhs);
			break;
		}
		case 15: { /* Loop var start end Do */
			struct repr_buf var;
			struct repr_buf start;
			struct repr_buf end;
			int pos = 0;

			repr_init(&var);
			repr_init(&start);
			repr_init(&end);
			repr_one_arg(in->TabArg, in->NbArg - 1, &pos, &var);
			repr_one_arg(in->TabArg, in->NbArg - 1, &pos, &start);
			repr_one_arg(in->TabArg, in->NbArg - 1, &pos, &end);
			repr_add(&b, "Loop ");
			repr_add(&b, var.data);
			repr_add(&b, " ");
			repr_add(&b, start.data);
			repr_add(&b, " ");
			repr_add(&b, end.data);
			repr_add(&b, " Do");
			repr_free(&var);
			repr_free(&start);
			repr_free(&end);
			add_line(lines, n, cap, b.data);
			add_line(lines, n, cap, "Begin");
			repr_bloc_to_lines(
				(const Bloc *)in->TabArg[in->NbArg - 1],
				lines, n, cap, depth + 1);
			add_line(lines, n, cap, "End");
			break;
		}
		case 16: { /* While lhs compare rhs Do */
			int cond_n = in->NbArg - 1;
			int pos = 0;
			struct repr_buf lhs;
			struct repr_buf rhs;
			const char *op = "==";
			int op_id;

			repr_init(&lhs);
			repr_init(&rhs);
			repr_one_arg(in->TabArg, cond_n, &pos, &lhs);
			op_id = pos < cond_n ?
				(int)(in->TabArg[pos] + 250000) : 3;
			pos++;
			repr_one_arg(in->TabArg, cond_n, &pos, &rhs);
			{
				static const char *ops[] = {
					NULL, "<", "<=", "==", ">=", ">", "<>"
				};

				if (op_id >= 1 && op_id <= 6) {
					op = ops[op_id];
				}
			}
			repr_add(&b, "While ");
			repr_add(&b, lhs.data);
			repr_add(&b, " ");
			repr_add(&b, op);
			repr_add(&b, " ");
			repr_add(&b, rhs.data);
			repr_add(&b, " Do");
			repr_free(&lhs);
			repr_free(&rhs);
			add_line(lines, n, cap, b.data);
			add_line(lines, n, cap, "Begin");
			repr_bloc_to_lines(
				(const Bloc *)in->TabArg[in->NbArg - 1],
				lines, n, cap, depth + 1);
			add_line(lines, n, cap, "End");
			break;
		}
		case 17:
			repr_add(&b, "WarpPointer ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 18:
			repr_add(&b, "WriteToFile ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 19:
			repr_add(&b, "ChangeBackColor ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 21:
			repr_add(&b, "ChangeMaxValue ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 22:
			repr_add(&b, "ChangeMinValue ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 23:
			repr_add(&b, "SendToScript ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 24:
			repr_add(&b, "ChangeColorset ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 25: { /* Key <key> <mods> <widget> <signal> <args> */
			int pos = 0;
			char raw[128];

			repr_add(&b, "Key ");
			repr_raw_value(in->TabArg, in->NbArg, &pos, raw,
				sizeof(raw));
			repr_add(&b, raw);
			repr_add(&b, " ");
			repr_raw_value(in->TabArg, in->NbArg, &pos, raw,
				sizeof(raw));
			repr_add(&b, raw);
			repr_add(&b, " ");
			repr_one_arg(in->TabArg, in->NbArg, &pos, &b);
			repr_add(&b, " ");
			repr_one_arg(in->TabArg, in->NbArg, &pos, &b);
			repr_add(&b, " ");
			repr_arg_sequence(in->TabArg, in->NbArg, pos, &b);
			add_line(lines, n, cap, b.data);
			break;
		}
		case 26:
			repr_add(&b, "ChangeLocaleTitle ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 27:
			repr_add(&b, "ChangeWindowTitle ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			add_line(lines, n, cap, b.data);
			break;
		case 28:
			repr_add(&b, "ChangeWindowTitle (GetScriptArgument ");
			repr_arg_sequence_sep(in->TabArg, in->NbArg, 0, &b);
			repr_add(&b, ")");
			add_line(lines, n, cap, b.data);
			break;
		default:
			log_msg("fvwm parser: unbridged instruction type %d",
				in->Type);
			break;
		}
		repr_free(&b);
	}
}


/* --- native Bloc execution (Phase 3/5) -------------------------------- */

/*
 * Native dispatch: If/Loop/While/Set/Do/SendSignal/Quit are executed from
 * the fvwm3 Instr arguments directly. Property commands (ChangeValue,
 * ChangeTitle, Key, ...) fall back to a single repr line so their
 * semantics stay identical to the hand-written parser path.
 */

static const char *native_op_name(int id)
{
	static const char *ops[] = {
		NULL, "<", "<=", "==", ">=", ">", "<>"
	};

	return (id >= 1 && id <= 6) ? ops[id] : "==";
}

static void native_one(struct state *s, const long *args, int nargs,
	int *pos, struct repr_buf *out, int quote_strings)
{
	long v;
	char tmp[64];

	if (*pos >= nargs) {
		return;
	}
	v = args[*pos];
	(*pos)++;
	if (v == 199999) {
		repr_add(out, "-1");
		return;
	}
	if (v == 199998) {
		repr_add(out, "-2");
		return;
	}
	if (v >= 200000) {
		snprintf(tmp, sizeof(tmp), "%ld", v - 200000);
		repr_add(out, tmp);
		return;
	}
	if (v <= -249000) {
		repr_add(out, native_op_name((int)(v + 250000)));
		return;
	}
	if (v < 0) {
		int code = (int)(v + 150000);
		int argc = fvwm_func_argc(code);
		const char *name = fvwm_func_name(code);
		struct repr_buf inner;
		char *value;
		int i;

		if (name == NULL) {
			return;
		}
		repr_init(&inner);
		repr_add(&inner, name);
		for (i = 0; i < argc; i++) {
			repr_add(&inner, " ");
			native_one(s, args, nargs, pos, &inner, 1);
		}
		value = eval_function(s, inner.data);
		if (value != NULL) {
			repr_add(out, value);
			free(value);
		}
		repr_free(&inner);
		return;
	}
	{
		int id = (int)v;
		const char *name = (id >= 0 && id <= NbVar &&
			TabNVar != NULL) ? TabNVar[id] : NULL;
		const char *value = (id >= 0 && id <= NbVar &&
			TabVVar != NULL) ? TabVVar[id] : NULL;

		if (name != NULL && *name != '\0') {
			if (name[0] == '[') {
				/* FVWM $[...] variable: keep it verbatim;
				 * compatd expands it before executing. */
				repr_add(out, "$");
				repr_add(out, name);
			} else {
				const char *var_value = script_var_get(
					&s->script, name);

				if (quote_strings) {
					repr_add(out, "{");
					repr_add(out, var_value);
					repr_add(out, "}");
				} else {
					repr_add(out, var_value);
				}
			}
		} else if (value != NULL) {
			if (quote_strings) {
				repr_add(out, "{");
				repr_add(out, value);
				repr_add(out, "}");
			} else {
				repr_add(out, value);
			}
		}
	}
}

static void native_seq(struct state *s, const long *args, int nargs,
	int start, struct repr_buf *out)
{
	int pos = start;

	while (pos < nargs) {
		native_one(s, args, nargs, &pos, out, 0);
	}
}

static int native_cond(struct state *s, const long *args, int nargs)
{
	struct repr_buf lhs;
	struct repr_buf rhs;
	int pos = 0;
	int op = 3;
	char left[1024];
	char right[1024];
	int result;

	repr_init(&lhs);
	repr_init(&rhs);
	native_one(s, args, nargs, &pos, &lhs, 0);
	if (pos < nargs && args[pos] <= -249000) {
		op = (int)(args[pos] + 250000);
		pos++;
	}
	while (pos < nargs) {
		native_one(s, args, nargs, &pos, &rhs, 0);
	}
	snprintf(left, sizeof(left), "%s",
		lhs.data != NULL ? lhs.data : "");
	snprintf(right, sizeof(right), "%s",
		rhs.data != NULL ? rhs.data : "");
	repr_free(&lhs);
	repr_free(&rhs);

	if (value_is_number(left) && value_is_number(right)) {
		long l = strtol(left, NULL, 10);
		long r = strtol(right, NULL, 10);

		switch (op) {
		case 1: result = l < r; break;
		case 2: result = l <= r; break;
		case 3: result = l == r; break;
		case 4: result = l >= r; break;
		case 5: result = l > r; break;
		default: result = l != r; break;
		}
	} else {
		int cmp = strcmp(left, right);

		switch (op) {
		case 1: result = cmp < 0; break;
		case 2: result = cmp <= 0; break;
		case 3: result = cmp == 0; break;
		case 4: result = cmp >= 0; break;
		case 5: result = cmp > 0; break;
		default: result = cmp != 0; break;
		}
	}
	return result;
}

static void native_fallback_instr(struct state *s, const Instr *in)
{
	Bloc one;
	Instr copy = *in;
	char **lines = NULL;
	int n = 0;
	int cap = 0;
	int i;

	memset(&one, 0, sizeof(one));
	one.NbInstr = 0;
	one.TabInstr = &copy;
	repr_bloc_to_lines(&one, &lines, &n, &cap, 0);
	exec_lines_block(s, lines, n, 0, n);
	for (i = 0; i < n; i++) {
		free(lines[i]);
	}
	free(lines);
}

static void native_instr(struct state *s, const Instr *in)
{
	struct repr_buf b;

	switch (in->Type) {
	case 1: { /* Exec / Do */
		char *command;

		repr_init(&b);
		native_seq(s, in->TabArg, in->NbArg, 0, &b);
		command = strdup(b.data != NULL ? b.data : "");
		repr_free(&b);
		{
			char *p = command;

			while (isspace((unsigned char)*p)) {
				p++;
			}
			if (*p != '\0') {
				log_msg("Do -> %s", p);
				if (s->to_fvwm < 0) {
					log_msg("SendToModule ignored "
						"(no fvwm connection)");
				} else if (compat_send_text(s->to_fvwm, p,
				    s->window_context) < 0) {
					log_msg("cannot write to compatd");
				}
			}
		}
		free(command);
		break;
	}
	case 11: { /* Set */
		int id = (int)in->TabArg[0];
		const char *name = (id >= 0 && id <= NbVar &&
			TabNVar != NULL) ? TabNVar[id] : NULL;

		repr_init(&b);
		native_seq(s, in->TabArg, in->NbArg, 1, &b);
		if (name != NULL && *name != '\0') {
			script_var_set(&s->script, name,
				b.data != NULL ? b.data : "");
			log_msg("init: Set $%s = '%s'", name,
				b.data != NULL ? b.data : "");
		}
		repr_free(&b);
		break;
	}
	case 12: { /* SendSignal */
		struct repr_buf a;
		struct repr_buf c;
		int pos = 0;
		int wid;
		int sig;
		struct widget *target;

		repr_init(&a);
		repr_init(&c);
		native_one(s, in->TabArg, in->NbArg, &pos, &a, 0);
		native_one(s, in->TabArg, in->NbArg, &pos, &c, 0);
		wid = a.data != NULL ? atoi(a.data) : -1;
		sig = c.data != NULL ? atoi(c.data) : -1;
		repr_free(&a);
		repr_free(&c);
		target = widget_by_id(s, wid);
		if (target != NULL) {
			log_msg("SendSignal %d %d", wid, sig);
			dispatch_signal(s, target, sig);
		}
		break;
	}
	case 13: /* Quit */
		log_msg("Quit: exiting script");
		s->running = 0;
		break;
	case 14: { /* If */
		int cond_n = in->NbArg - 2;

		if (native_cond(s, in->TabArg, cond_n)) {
			native_bloc(s, (const Bloc *)in->TabArg[cond_n]);
		} else if (in->NbArg > cond_n + 1) {
			native_bloc(s,
				(const Bloc *)in->TabArg[cond_n + 1]);
		}
		break;
	}
	case 15: { /* Loop var start end Do */
		int id = (int)in->TabArg[0];
		const char *name = (id >= 0 && id <= NbVar &&
			TabNVar != NULL) ? TabNVar[id] : NULL;
		struct repr_buf a;
		struct repr_buf c;
		int pos = 1;
		int first;
		int last;
		int value;
		int guard = 0;

		repr_init(&a);
		repr_init(&c);
		native_one(s, in->TabArg, in->NbArg, &pos, &a, 0);
		native_one(s, in->TabArg, in->NbArg, &pos, &c, 0);
		first = a.data != NULL ? atoi(a.data) : 0;
		last = c.data != NULL ? atoi(c.data) : 0;
		repr_free(&a);
		repr_free(&c);
		if (name != NULL && *name != '\0') {
			for (value = first; value <= last &&
			    guard++ < 100000; value++) {
				char val[32];

				snprintf(val, sizeof(val), "%d", value);
				script_var_set(&s->script, name, val);
				native_bloc(s,
					(const Bloc *)in->TabArg[in->NbArg - 1]);
				if (!s->running) {
					break;
				}
			}
		}
		break;
	}
	case 16: { /* While lhs compare rhs Do */
		int cond_n = in->NbArg - 1;
		int guard = 0;

		while (guard++ < 100000 &&
		    native_cond(s, in->TabArg, cond_n)) {
			native_bloc(s,
				(const Bloc *)in->TabArg[in->NbArg - 1]);
			if (!s->running) {
				break;
			}
		}
		break;
	}
	default:
		native_fallback_instr(s, in);
		break;
	}
}

static void native_bloc(struct state *s, const Bloc *bloc)
{
	int i;

	if (bloc == NULL) {
		return;
	}
	for (i = 0; i <= bloc->NbInstr && s->running; i++) {
		native_instr(s, &bloc->TabInstr[i]);
	}
}

static int parse_script_fvwm(const char *path, const char *name,
	struct script *sc)
{
	struct compat_parse_result res;
	int i;
	int align_map[4] = { ALIGN_NONE, ALIGN_CENTER, ALIGN_LEFT,
		ALIGN_RIGHT };

	if (compat_parse_script(path, name, &res) != 0) {
		return -1;
	}
	memset(sc, 0, sizeof(*sc));
	sc->width = res.width;
	sc->height = res.height;
	sc->colorset = scriptprop != NULL ? scriptprop->colorset : -1;
	sc->use_gettext = scriptprop != NULL && scriptprop->usegettext;
	sc->pressed_widget = -1;
	if (scriptprop != NULL && scriptprop->titlewin != NULL) {
		snprintf(sc->title, sizeof(sc->title), "%s",
			scriptprop->titlewin);
	}
	for (i = 0; i <= nbobj && sc->nwidgets < MAX_WIDGETS; i++) {
		struct widget *w = &sc->widgets[sc->nwidgets++];
		const char *type = (*tabobj)[i].type;
		int c;

		memset(w, 0, sizeof(*w));
		w->id = (*tabobj)[i].id;
		w->type = type != NULL ? widget_type_from_name(type) :
			WT_UNKNOWN;
		w->x = (*tabobj)[i].x;
		w->y = (*tabobj)[i].y;
		w->w = (*tabobj)[i].width;
		w->h = (*tabobj)[i].height;
		if (w->w == 0) {
			w->w = 1;
		}
		if (w->h == 0) {
			w->h = 1;
		}
		if ((*tabobj)[i].title != NULL) {
			snprintf(w->title, sizeof(w->title), "%s",
				(*tabobj)[i].title);
		}
		if ((*tabobj)[i].font != NULL) {
			snprintf(w->font, sizeof(w->font), "%s",
				(*tabobj)[i].font);
		}
		if ((*tabobj)[i].icon != NULL) {
			snprintf(w->icon, sizeof(w->icon), "%s",
				(*tabobj)[i].icon);
		}
		w->colorset = (*tabobj)[i].colorset;
		w->value = (*tabobj)[i].value;
		w->value_min = (*tabobj)[i].value2;
		w->value_max = (*tabobj)[i].value3;
		w->hidden = (*tabobj)[i].flags[0] != 0;
		w->no_relief_string = (*tabobj)[i].flags[1] != 0;
		w->no_focus = (*tabobj)[i].flags[2] != 0;
		if ((*tabobj)[i].flags[3] >= 0 &&
		    (*tabobj)[i].flags[3] <= 3) {
			w->align = (*tabobj)[i].flags[3] == 0 ? ALIGN_CENTER :
				align_map[(*tabobj)[i].flags[3]];
		}
		if (TabCObj != NULL && TabCObj[i].NbCase >= 0 &&
		    TabIObj != NULL && TabIObj[i] != NULL) {
			int ncases = TabCObj[i].NbCase + 1;

			if (ncases > MAX_CASES) {
				ncases = MAX_CASES;
			}
			w->ncases = ncases;
			for (c = 0; c < ncases; c++) {
				struct event_case *ec = &w->cases[c];
				int cap = 0;

				ec->signal = TabCObj[i].LstCase[c];
				repr_bloc_to_lines(&TabIObj[i][c],
					&ec->lines, &ec->nlines, &cap, 0);
				if (w->case_bloc_array == NULL) {
					w->case_bloc_array =
						(const Bloc *)TabIObj[i];
				}
				/* dump support: collect Do/Exec reprs */
				{
					int li;
					int ci = 0;

					for (li = 0; li < ec->nlines; li++) {
						const char *ln =
							ec->lines[li];

						if (strncasecmp(ln, "Do ",
						    3) == 0 && ci <
						    MAX_CASE_COMMANDS) {
							snprintf(
								ec->commands[ci],
								COMMAND_MAX,
								"%s",
								ln + 3);
							ci++;
						}
					}
					ec->ncommands = ci;
				}
			}
		}
	}
	if (scriptprop != NULL && scriptprop->initbloc != NULL) {
		int cap = 0;

		repr_bloc_to_lines(scriptprop->initbloc,
			&sc->init_lines, &sc->ninit_lines, &cap, 0);
		sc->init_bloc = scriptprop->initbloc;
	}
	if (scriptprop != NULL && scriptprop->periodictasks != NULL) {
		int cap = 0;

		repr_bloc_to_lines(scriptprop->periodictasks,
			&sc->periodic_lines, &sc->nperiodic_lines, &cap, 0);
		sc->periodic_bloc = scriptprop->periodictasks;
	}
	sc->native_ok = 1;
	log_msg("fvwm parser: %d widget(s), %d init line(s), "
		"%d periodic line(s)", sc->nwidgets, sc->ninit_lines,
		sc->nperiodic_lines);
	return 0;
}

/* --- main loop -------------------------------------------------------- */


int fvwm_module_main(int argc, char **argv)
{
	static struct state s;
	const char *script_arg;
	char script_path[4096];
	struct pollfd fds[2];
	int i;

	memset(&s, 0, sizeof(s));
	s.running = 1;
	s.default_colorset = 22;
	s.default_font[0] = '\0';
	s.autotrigger_ms = -1;
	s.start_time = time(NULL);

	if (argc < 7) {
		log_msg("must be started by compatd "
			"(fds + 0 0 <script>)");
		return 1;
	}
	s.to_fvwm = atoi(argv[1]);
	s.from_fvwm = atoi(argv[2]);
	s.window_context = strtoul(argv[4], NULL, 16);
	script_arg = argv[6];

	if (strchr(script_arg, '/') != NULL) {
		snprintf(script_path, sizeof(script_path), "%s", script_arg);
	} else {
		const char *dir = getenv("FVWM_SCRIPTDIR");
		if (dir == NULL || *dir == '\0') {
			dir = "vendor/nscde/lib/scripts";
		}
		snprintf(script_path, sizeof(script_path), "%s/%s", dir,
			script_arg);
	}

	{
		const char *engine = getenv("NSCDE_WL_PARSER");
		int use_hand = engine != NULL &&
			strcasecmp(engine, "hand") == 0;
		int parsed;

		if (getenv("NSCDE_WLV_PARSE_STATS") != NULL) {
			/* P2-2 comparisons always use the hand parser. */
			use_hand = 1;
		}
		if (!use_hand) {
			parsed = parse_script_fvwm(script_path,
				script_arg, &s.script);
			if (parsed != 0) {
				log_msg("fvwm parser failed, falling back "
					"to the hand parser");
				parse_script(script_path, &s.script);
			}
		} else {
			parse_script(script_path, &s.script);
		}
	}
	if (getenv("NSCDE_WLV_PARSE_STATS") != NULL) {
		print_parse_stats(&s.script);
		return 0;
	}
	{
		const char *dispatch = getenv("NSCDE_WL_DISPATCH");

		if (dispatch != NULL && strcasecmp(dispatch, "repr") == 0) {
			s.script.native_ok = 0;
		}
	}
	/* parse_script() zeroes the script, so populate arguments after it. */
	s.script.tabarg[0] = (char *)"FvwmScript";
	for (i = 7; i < argc && i - 6 < MAX_TABARGS; i++) {
		s.script.tabarg[i - 6] = argv[i];
	}
	log_msg("module argc=%d, script args=%d", argc,
		argc > 7 ? argc - 7 : 0);
	{
		int counts[WT_TYPE_COUNT] = { 0 };
		int commands = 0;
		int i;
		int j;

		for (i = 0; i < s.script.nwidgets; i++) {
			counts[s.script.widgets[i].type]++;
			for (j = 0; j < s.script.widgets[i].ncases; j++) {
				commands += s.script.widgets[i].cases[j]
					.ncommands;
			}
		}
		log_msg("script '%s': %dx%d, %d widget(s) "
			"(ItemDraw=%d PushButton=%d Rectangle=%d other=%d), "
			"%d event command(s), %d init statement(s)",
			s.script.title, s.script.width, s.script.height,
			s.script.nwidgets, counts[WT_ITEMDRAW],
			counts[WT_PUSHBUTTON], counts[WT_RECTANGLE],
			s.script.nwidgets - counts[WT_ITEMDRAW] -
			counts[WT_PUSHBUTTON] - counts[WT_RECTANGLE],
			commands, s.script.ninit_lines);
	}
	dump_parse(&s.script);

	module_handshake(&s, script_path);
	apply_widget_autosize(&s);

	if (wayland_init(&s) < 0) {
		return 1;
	}
	execute_init(&s);
	{
		const char *auto_focus = getenv("NSCDE_POC_AUTOFOCUS");
		const char *auto_text = getenv("NSCDE_POC_AUTOTEXT");

		if (auto_focus != NULL) {
			struct widget *w = widget_by_id(&s, atoi(auto_focus));

			if (w != NULL && w->type == WT_TEXTFIELD) {
				s.focused_widget = w->id;
				if (auto_text != NULL) {
					textfield_insert(w, auto_text);
				}
				log_msg("autotext: widget %d title='%s' value=%d",
					w->id, w->title, w->value);
			}
		}
	}
	dump_after_init(&s.script);
	compat_send_finished_startup(s.to_fvwm);

	{
		const char *auto_click = getenv("NSCDE_POC_AUTOCLICK");
		const char *auto_key = getenv("NSCDE_POC_AUTOKEY");
		const char *auto_id = getenv("NSCDE_POC_AUTOCLICK_ID");

		s.autowidget_id = auto_id != NULL ? atoi(auto_id) : -1;
		{
			const char *auto_exit = getenv("NSCDE_POC_AUTOEXIT_MS");

			s.autoexit_ms = auto_exit != NULL ? atoi(auto_exit) : -1;
		}
		if (auto_key != NULL) {
			snprintf(s.autokey, sizeof(s.autokey), "%s",
				auto_key);
		}
		{
			const char *mods = getenv(
				"NSCDE_POC_AUTOKEY_MODS");

			if (mods != NULL) {
				s.test_mods_active = 1;
				if (strchr(mods, 'C') != NULL) {
					s.test_mods |= MOD_CTRL;
				}
				if (strchr(mods, 'S') != NULL) {
					s.test_mods |= MOD_SHIFT;
				}
				if (strchr(mods, 'M') != NULL) {
					s.test_mods |= MOD_ALT;
				}
			}
		}
		if (auto_click != NULL && *auto_click != '\0') {
			s.autotrigger_ms = atoi(auto_click);
		} else if (s.autokey[0] != '\0' || s.autowidget_id >= 0) {
			s.autotrigger_ms = 800;
		}
		{
			const char *auto_popup =
				getenv("NSCDE_POC_AUTOPOPUP");
			const char *auto_popup_id =
				getenv("NSCDE_POC_AUTOPOPUP_ID");
			const char *auto_popup_row =
				getenv("NSCDE_POC_AUTOPOPUP_ROW");

			s.autopopup_id = auto_popup_id != NULL ?
				atoi(auto_popup_id) : -1;
			s.autopopup_row = auto_popup_row != NULL ?
				atoi(auto_popup_row) : -1;
			s.popup_autopick_row = -1;
			if (auto_popup != NULL && *auto_popup != '\0') {
				s.autotrigger_ms = atoi(auto_popup);
			}
		}
		if (s.autotrigger_ms <= 0 && s.autotrigger_ms != -1) {
			s.autotrigger_ms = 800;
		}
	}
	s.started_ms = now_ms();
	log_msg("window ready (%dx%d), entering event loop", s.width, s.height);
	commit_frame(&s);
	{
		const char *marker = getenv("NSCDE_POC_MARKER");
		if (marker != NULL) {
			log_msg("marker env=%s", marker);
		}
	}

	fds[0].fd = wl_display_get_fd(s.display);
	fds[0].events = POLLIN;
	fds[1].fd = s.from_fvwm;
	fds[1].events = POLLIN;

	s.last_periodic_ms = now_ms();
	while (s.running) {
		int timeout = 500;
		int rc;

		if (s.script.nperiodic_lines > 0) {
			long now = now_ms();

			if (now - s.last_periodic_ms >= 1000) {
				s.last_periodic_ms = now;
				if (s.script.native_ok &&
				    s.script.periodic_bloc != NULL) {
					native_bloc(&s,
						s.script.periodic_bloc);
				} else {
					exec_lines_block(&s,
						s.script.periodic_lines,
						s.script.nperiodic_lines, 0,
						s.script.nperiodic_lines);
				}
				commit_frame(&s);
			}
		}
		if (s.autoexit_ms > 0) {
			long elapsed = now_ms() - s.started_ms;

			if (elapsed >= s.autoexit_ms) {
				log_msg("autoexit after %ld ms", elapsed);
				s.running = 0;
				break;
			}
		}
		if (s.autotrigger_ms > 0) {
			long elapsed = now_ms() - s.started_ms;
			long remaining = s.autotrigger_ms - elapsed;
			if (remaining <= 0) {
				if (s.autopopup_id >= 0) {
					struct widget *pw = widget_by_id(&s,
						s.autopopup_id);

					if (pw != NULL) {
						log_msg("autotrigger: open "
							"popup widget %d",
							pw->id);
						popup_open(&s, pw, 0);
						s.popup_autopick_row =
							s.autopopup_row;
					}
				} else if (s.autokey[0] != '\0') {
					unsigned int sym = xkb_keysym_from_name(
						s.autokey, XKB_KEYSYM_NO_FLAGS);

					log_msg("autotrigger: key %s (0x%x)",
						s.autokey, sym);
					dispatch_key(&s, sym);
				} else if (s.script.nwidgets > 0) {
					struct widget *w = NULL;
					int forced_signal = -1;

					if (s.autowidget_id >= 0) {
						w = widget_by_id(&s,
							s.autowidget_id);
					}
					if (w == NULL) {
						int wi;

						/* Interaction tests click the
						 * first widget with an event
						 * case; fall back to the
						 * first widget. */
						for (wi = 0;
						    wi < s.script.nwidgets;
						    wi++) {
							if (s.script.widgets[wi]
							    .ncases > 0) {
								w = &s.script
									.widgets[wi];
								break;
							}
						}
					}
					if (w == NULL) {
						w = &s.script.widgets[0];
					}
					if (s.autowidget_id < 0 &&
					    w->ncases > 0) {
						int ci;
						int has_single = 0;

						for (ci = 0; ci < w->ncases;
						    ci++) {
							if (w->cases[ci]
							    .signal == -1) {
								has_single = 1;
							}
						}
						if (!has_single) {
							forced_signal =
								w->cases[0]
								.signal;
						}
					}
					log_msg("autotrigger: click widget %d "
						"(signal %d)", w->id,
						forced_signal);
					s.script.pressed_widget = w->id;
					commit_frame(&s);
					if (forced_signal != -1) {
						dispatch_signal(&s, w,
							forced_signal);
					} else {
						handle_widget_click(&s, w);
					}
				}
				s.autotrigger_ms = -1;
			} else if (remaining < timeout) {
				timeout = (int)remaining;
			}
		}

		if (s.popup_open && s.popup_autopick_row >= 0 &&
		    now_ms() - s.popup_opened_ms >= 400) {
			int pick = s.popup_autopick_row;

			s.popup_autopick_row = -1;
			popup_choose(&s, pick);
		}
		if (wl_display_flush(s.display) < 0 && errno != EAGAIN) {
			log_msg("display flush failed");
			break;
		}
		rc = poll(fds, 2, timeout);
		if (rc < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}
		if (fds[0].revents & POLLIN) {
			if (wl_display_dispatch(s.display) < 0) {
				break;
			}
		}
		if (fds[1].revents & (POLLIN | POLLHUP)) {
			struct compat_packet pkt;

			if (compat_read_packet(s.from_fvwm, &pkt) < 0) {
				log_msg("compatd pipe closed");
				break;
			}
			if (pkt.type == COMPAT_M_STRING && pkt.size > 3) {
				const char *text =
					(const char *)&pkt.body[3];
				char work[2048];
				char type[64];
				int consumed = 0;

				snprintf(work, sizeof(work), "%s", text);
				if (sscanf(work, "%63s %n", type,
				    &consumed) == 1 &&
				    (strcasecmp(type, "SendString") == 0 ||
				    strcasecmp(type, "CheckBinding") == 0)) {
					char *action = work + consumed;
					int wid = 0;
					int sig = 0;
					int used = 0;

					if (sscanf(action, "%d %d %n", &wid,
					    &sig, &used) >= 2) {
						char *rest = action + used;
						struct widget *w;

						while (isspace(
						    (unsigned char)*rest)) {
							rest++;
						}
						snprintf(s.script.last_string,
							sizeof(s.script.last_string),
							"%s", rest);
						log_msg("SendString widget %d "
							"signal %d last='%s'",
							wid, sig,
							s.script.last_string);
						w = widget_by_id(&s, wid);
						if (w != NULL) {
							dispatch_signal(&s, w,
								sig);
						}
						commit_frame(&s);
					}
				} else if (strncmp(text, "ToplevelList ", 13) == 0) {
					snprintf(s.script.last_string,
						sizeof(s.script.last_string),
						"%s", text + 13);
					log_msg("toplevel list: %.160s",
						text + 13);
				} else {
					log_msg("message from compatd: %.120s",
						text);
				}
			} else if (pkt.type == COMPAT_M_CONFIG_INFO &&
			    pkt.size > 3) {
				const char *text =
					(const char *)&pkt.body[3];
				log_msg("config update: %.120s", text);
			} else if (pkt.type == COMPAT_M_NEW_DESK) {
				log_msg("desktop change packet");
			} else if (pkt.type != COMPAT_M_END_WINDOWLIST) {
				log_msg("packet type 0x%x", pkt.type);
			}
		}
	}

	if (s.keyboard != NULL) {
		wl_keyboard_destroy(s.keyboard);
	}
	if (s.xkb_state != NULL) {
		xkb_state_unref(s.xkb_state);
	}
	if (s.xkb_keymap != NULL) {
		xkb_keymap_unref(s.xkb_keymap);
	}
	if (s.xkb_context != NULL) {
		xkb_context_unref(s.xkb_context);
	}
	if (s.pointer != NULL) {
		wl_pointer_destroy(s.pointer);
	}
	if (s.seat != NULL) {
		wl_seat_destroy(s.seat);
	}
	destroy_buffer(&s);
	if (s.toplevel != NULL) {
		xdg_toplevel_destroy(s.toplevel);
	}
	if (s.xdg_surface != NULL) {
		xdg_surface_destroy(s.xdg_surface);
	}
	if (s.surface != NULL) {
		wl_surface_destroy(s.surface);
	}
	if (s.wm_base != NULL) {
		xdg_wm_base_destroy(s.wm_base);
	}
	if (s.shm != NULL) {
		wl_shm_destroy(s.shm);
	}
	if (s.compositor != NULL) {
		wl_compositor_destroy(s.compositor);
	}
	if (s.registry != NULL) {
		wl_registry_destroy(s.registry);
	}
	wl_display_disconnect(s.display);
	return 0;
}

/* --- in-process applet runtime (Phase 3, C1) -------------------------- */

struct fvwm_applet {
	struct state st;
	int inited;
	int init_quit;
	long last_tick_ms;
};

void fvwm_applet_free(struct fvwm_applet *applet)
{
	int i;

	if (applet == NULL) {
		return;
	}
	for (i = 0; i < applet->st.script.nwidgets; i++) {
		struct widget *w = &applet->st.script.widgets[i];
		int c;
		int l;

		for (c = 0; c < w->ncases; c++) {
			for (l = 0; l < w->cases[c].nlines; l++) {
				free(w->cases[c].lines[l]);
			}
			free(w->cases[c].lines);
		}
	}
	for (i = 0; i < applet->st.script.ninit_lines; i++) {
		free(applet->st.script.init_lines[i]);
	}
	free(applet->st.script.init_lines);
	for (i = 0; i < applet->st.script.nperiodic_lines; i++) {
		free(applet->st.script.periodic_lines[i]);
	}
	free(applet->st.script.periodic_lines);
	for (i = 1; i < MAX_TABARGS; i++) {
		free(applet->st.script.tabarg[i]);
	}
	free(applet);
}

struct fvwm_applet *fvwm_applet_new(const char *path, const char *name,
	const char *args)
{
	struct fvwm_applet *applet;
	struct state *s;

	if (path == NULL) {
		return NULL;
	}
	applet = calloc(1, sizeof(*applet));
	if (applet == NULL) {
		return NULL;
	}
	s = &applet->st;
	s->running = 1;
	s->to_fvwm = -1;
	s->from_fvwm = -1;
	s->default_colorset = 22;
	s->script.pressed_widget = -1;
	s->start_time = time(NULL);

	if (parse_script_fvwm(path, name != NULL ? name : path,
	    &s->script) != 0) {
		log_msg("applet: fvwm parser failed, using hand parser");
		parse_script(path, &s->script);
	}
	/* Applets share the parser globals; a second applet would overwrite
	 * the first one's Bloc pointers, so embedded applets always execute
	 * the repr lines. */
	s->script.native_ok = 0;
	if (s->script.nwidgets == 0) {
		log_msg("applet: cannot parse %s", path);
		free(applet);
		return NULL;
	}
	s->script.tabarg[0] = (char *)"FvwmScript";
	if (args != NULL) {
		char *copy = strdup(args);
		char *save = NULL;
		char *token;
		int index = 1;

		for (token = strtok_r(copy, " \t", &save);
		    token != NULL && index < MAX_TABARGS;
		    token = strtok_r(NULL, " \t", &save)) {
			s->script.tabarg[index++] = strdup(token);
		}
		free(copy);
	}
	applet->last_tick_ms = now_ms();
	log_msg("applet: parsed '%s' %dx%d, %d widget(s), "
		"%d periodic line(s)", s->script.title, s->script.width,
		s->script.height, s->script.nwidgets,
		s->script.nperiodic_lines);
	return applet;
}

int fvwm_applet_init(struct fvwm_applet *applet)
{
	if (applet == NULL || applet->inited) {
		return -1;
	}
	apply_widget_autosize(&applet->st);
	applet->inited = 1;
	execute_init(&applet->st);
	if (!applet->st.running) {
		applet->init_quit = 1;
		applet->st.running = 1;
	}
	log_msg("applet: init done '%s'%s", applet->st.script.title,
		applet->init_quit ? " (quit)" : "");
	return applet->init_quit ? 1 : 0;
}

int fvwm_applet_tick(struct fvwm_applet *applet, long now_ms)
{
	struct state *s;

	if (applet == NULL || !applet->inited || applet->init_quit) {
		return 0;
	}
	s = &applet->st;
	if (now_ms - applet->last_tick_ms < 1000) {
		return 0;
	}
	applet->last_tick_ms = now_ms;
	if (s->script.nperiodic_lines == 0) {
		return 0;
	}
	exec_lines_block(s, s->script.periodic_lines,
		s->script.nperiodic_lines, 0, s->script.nperiodic_lines);
	if (!s->running) {
		s->running = 1;
	}
	log_msg("applet '%s': periodic task executed", s->script.title);
	return 1;
}

void fvwm_applet_draw(struct fvwm_applet *applet, cairo_t *cr, int width,
	int height)
{
	if (applet == NULL || cr == NULL || width <= 0 || height <= 0) {
		return;
	}
	applet->st.width = width;
	applet->st.height = height;
	draw_frame(&applet->st, cr);
}

int fvwm_applet_click(struct fvwm_applet *applet, int x, int y)
{
	struct widget *w;

	if (applet == NULL || !applet->inited || applet->init_quit) {
		return 0;
	}
	applet->st.pointer_x = x;
	applet->st.pointer_y = y;
	w = widget_at(&applet->st, x, y);
	if (w == NULL) {
		return 0;
	}
	handle_widget_click(&applet->st, w);
	return 1;
}

const char *fvwm_applet_title(struct fvwm_applet *applet)
{
	return applet != NULL ? applet->st.script.title : "";
}

int fvwm_applet_width(struct fvwm_applet *applet)
{
	return applet != NULL ? applet->st.script.width : 0;
}

int fvwm_applet_height(struct fvwm_applet *applet)
{
	return applet != NULL ? applet->st.script.height : 0;
}

void fvwm_applet_set_colorset(struct fvwm_applet *applet, int index,
	unsigned long fg, unsigned long bg, unsigned long hilite,
	unsigned long shadow)
{
	struct colorset *cs;

	if (applet == NULL || index < 0 || index >= 256) {
		return;
	}
	cs = &applet->st.colorsets[index];
	cs->defined = 1;
	cs->fg = fg;
	cs->bg = bg;
	cs->hilite = hilite;
	cs->shadow = shadow;
}

void fvwm_applet_set_default_colorset(struct fvwm_applet *applet, int index)
{
	if (applet != NULL) {
		applet->st.default_colorset = index;
	}
}

void fvwm_applet_set_default_font(struct fvwm_applet *applet, const char *font)
{
	if (applet != NULL && font != NULL) {
		snprintf(applet->st.default_font,
			sizeof(applet->st.default_font), "%s", font);
	}
}

void fvwm_applet_set_image_path(struct fvwm_applet *applet, const char *path)
{
	if (applet != NULL && path != NULL) {
		snprintf(applet->st.image_path, sizeof(applet->st.image_path),
			"%s", path);
	}
}
