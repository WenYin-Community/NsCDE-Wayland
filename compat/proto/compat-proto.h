/*
 * fvwm module protocol constants and helpers (Wayland compat layer).
 *
 * Wire format (mirrors fvwm3 libs/Module.h):
 *
 *   fvwm -> module packet:
 *     unsigned long start_pattern = 0xffffffff
 *     unsigned long type
 *     unsigned long size            (number of ulongs, header included)
 *     unsigned long timestamp
 *     unsigned long body[size - 4]
 *
 *   module -> fvwm stream (libs/Module.c SendText):
 *     unsigned long window
 *     unsigned long len
 *     char          text[len]       (not padded)
 *     unsigned long module_continue (1)
 *
 *   Named config packet (fvwm/module_interface.c make_named_packet):
 *     header with type M_CONFIG_INFO,
 *     body[0..2] = 0, body[3..] = NUL-terminated text padded to ulongs.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef NSCDE_COMPAT_PROTO_H
#define NSCDE_COMPAT_PROTO_H

#include <stddef.h>
#include <stdint.h>

#define COMPAT_START_FLAG 0xffffffffUL
#define COMPAT_PACKET_HEADER_SIZE 4
#define COMPAT_PACKET_MAX_SIZE 256

/* Message types (subset used by FvwmScript). */
#define COMPAT_M_NEW_PAGE (1UL)
#define COMPAT_M_NEW_DESK (1UL << 1)
#define COMPAT_M_DESTROY_WINDOW (1UL << 7)
#define COMPAT_M_WINDOW_NAME (1UL << 10)
#define COMPAT_M_ICON_NAME (1UL << 11)
#define COMPAT_M_RES_CLASS (1UL << 12)
#define COMPAT_M_RES_NAME (1UL << 13)
#define COMPAT_M_END_WINDOWLIST (1UL << 14)
#define COMPAT_M_MAP (1UL << 16)
#define COMPAT_M_CONFIG_INFO (1UL << 18)
#define COMPAT_M_END_CONFIG_INFO (1UL << 19)
#define COMPAT_M_STRING (1UL << 22)
#define COMPAT_M_VISIBLE_NAME (1UL << 26)
#define COMPAT_M_SENDCONFIG (1UL << 27)
#define COMPAT_M_ADD_WINDOW (1UL << 29)
#define COMPAT_M_CONFIGURE_WINDOW (1UL << 30)
#define COMPAT_M_EXTENDED_MSG (1UL << 31)
#define COMPAT_MX_PROPERTY_CHANGE ((1UL << 4) | COMPAT_M_EXTENDED_MSG)

#define COMPAT_MX_PROPERTY_CHANGE_NONE 0UL
#define COMPAT_MX_PROPERTY_CHANGE_BACKGROUND 1UL
#define COMPAT_MX_PROPERTY_CHANGE_SWALLOW 2UL

struct compat_packet {
	uint32_t type;
	unsigned long size;   /* total ulongs, header included */
	unsigned long timestamp;
	unsigned long *body;  /* body[size - 4] */
};

/*
 * Blocking read of one packet. Returns 0 on success, -1 on EOF/error.
 * The returned body is valid until the next call (static storage).
 */
int compat_read_packet(int fd, struct compat_packet *pkt);

/*
 * Subscribe to message classes (SET_MASK command).
 */
int compat_send_mask(int fd, unsigned long mask);

/*
 * Ask fvwm for config lines matching @match (NULL = all).
 */
int compat_request_config(int fd, const char *match);

/*
 * Send a named-config packet (M_CONFIG_INFO layout) carrying @text.
 */
int compat_send_config_line(int fd, const char *text);

/* Send an arbitrary packet type with optional body data. */
int compat_send_packet(int fd, uint32_t type, const unsigned long *body,
	size_t nbody);

/*
 * Send a module text frame, i.e. a command the former FVWM would execute.
 * @window is the module's window context (usually 0 for PoC).
 */
int compat_send_text(int fd, const char *text, unsigned long window);

/*
 * Read one module->fvwm text frame. Returns malloc(3)ed string or NULL on
 * EOF/error. Caller frees.
 */
char *compat_read_text(int fd);

/* Startup handshake helpers. */
int compat_send_window_list_request(int fd);
int compat_send_finished_startup(int fd);
int compat_send_unlock(int fd);

#endif /* NSCDE_COMPAT_PROTO_H */
