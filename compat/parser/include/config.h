#ifndef COMPAT_FVWM_CONFIG_H
#define COMPAT_FVWM_CONFIG_H

/*
 * Minimal stand-in for fvwm3's generated config.h, used when compiling the
 * vendored FvwmScript parser outside the fvwm3 tree. Feature macros mirror
 * the parts of fvwm3's meson configuration that its headers inspect.
 *
 * HAVE_XCURSOR is intentionally left undefined: the parser never uses
 * Xcursor and some build hosts lack the development headers.
 */

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HAVE_XFT 1
#define HAVE_XRENDER 1
#define HAVE_XRANDR 1
#define HAVE_XPM 1
#define HAVE_SHAPE 1
#define HAVE_STRINGS_H 1
#define HAVE_STRCASECMP 1
#define HAVE_STRNCASECMP 1

#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#endif /* COMPAT_FVWM_CONFIG_H */

#ifndef max
#define max(a, b) ((a) > (b) ? (a) : (b))
#endif
#ifndef min
#define min(a, b) ((a) < (b) ? (a) : (b))
#endif
