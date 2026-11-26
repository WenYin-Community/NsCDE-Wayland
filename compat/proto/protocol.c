/*
 * fvwm module protocol helpers for the Wayland compatibility layer.
 *
 * The wire format is byte-compatible with fvwm3's module protocol so that
 * ported FvwmScript modules can keep using libs/Module.c semantics.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "compat-proto.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int read_fully(int fd, void *buf, size_t count)
{
	char *p = buf;

	while (count > 0) {
		ssize_t n = read(fd, p, count);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		if (n == 0) {
			return -1;
		}
		p += n;
		count -= (size_t)n;
	}
	return 0;
}

static int write_fully(int fd, const void *buf, size_t count)
{
	const char *p = buf;

	while (count > 0) {
		ssize_t n = write(fd, p, count);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		p += n;
		count -= (size_t)n;
	}
	return 0;
}

int compat_read_packet(int fd, struct compat_packet *pkt)
{
	static unsigned long buffer[COMPAT_PACKET_MAX_SIZE];
	unsigned long header[COMPAT_PACKET_HEADER_SIZE];
	unsigned long body_bytes;
	unsigned long start;

	do {
		if (read_fully(fd, &start, sizeof(start)) < 0) {
			return -1;
		}
	} while (start != COMPAT_START_FLAG);

	if (read_fully(fd, &header[1], 3 * sizeof(unsigned long)) < 0) {
		return -1;
	}
	if (header[2] < COMPAT_PACKET_HEADER_SIZE ||
	    header[2] > COMPAT_PACKET_MAX_SIZE) {
		return -1;
	}
	buffer[0] = start;
	buffer[1] = header[1];
	buffer[2] = header[2];
	buffer[3] = header[3];

	body_bytes = (header[2] - COMPAT_PACKET_HEADER_SIZE) *
		sizeof(unsigned long);
	if (body_bytes > 0 &&
	    read_fully(fd, &buffer[COMPAT_PACKET_HEADER_SIZE], body_bytes) < 0) {
		return -1;
	}

	pkt->type = (uint32_t)buffer[1];
	pkt->size = buffer[2];
	pkt->timestamp = buffer[3];
	pkt->body = &buffer[COMPAT_PACKET_HEADER_SIZE];
	return 0;
}

static int send_text_frame(int fd, const char *text, unsigned long window)
{
	unsigned long len = (unsigned long)strlen(text);
	unsigned long cont = 1;

	if (write_fully(fd, &window, sizeof(window)) < 0 ||
	    write_fully(fd, &len, sizeof(len)) < 0 ||
	    write_fully(fd, text, len) < 0 ||
	    write_fully(fd, &cont, sizeof(cont)) < 0) {
		return -1;
	}
	return 0;
}

int compat_send_text(int fd, const char *text, unsigned long window)
{
	return send_text_frame(fd, text, window);
}

int compat_send_mask(int fd, unsigned long mask)
{
	char msg[64];

	snprintf(msg, sizeof(msg), "SET_MASK %lu", mask);
	return send_text_frame(fd, msg, 0);
}

int compat_request_config(int fd, const char *match)
{
	char msg[512];

	if (match != NULL && *match != '\0') {
		snprintf(msg, sizeof(msg), "Send_ConfigInfo %s", match);
	} else {
		snprintf(msg, sizeof(msg), "Send_ConfigInfo");
	}
	return send_text_frame(fd, msg, 0);
}

int compat_send_packet(int fd, uint32_t type, const unsigned long *body,
	size_t nbody)
{
	unsigned long header[COMPAT_PACKET_HEADER_SIZE];
	size_t total = COMPAT_PACKET_HEADER_SIZE + nbody;

	if (total > COMPAT_PACKET_MAX_SIZE) {
		return -1;
	}
	header[0] = COMPAT_START_FLAG;
	header[1] = type;
	header[2] = total;
	header[3] = 0;

	if (write_fully(fd, header, sizeof(header)) < 0) {
		return -1;
	}
	if (nbody > 0 && body != NULL &&
	    write_fully(fd, body, nbody * sizeof(unsigned long)) < 0) {
		return -1;
	}
	return 0;
}

int compat_send_config_line(int fd, const char *text)
{
	size_t len = strlen(text);
	size_t text_ulongs = len / sizeof(unsigned long) + 1;
	size_t nbody = 3 + text_ulongs;
	unsigned long *body;
	int rc;

	if (nbody + COMPAT_PACKET_HEADER_SIZE > COMPAT_PACKET_MAX_SIZE) {
		return -1;
	}
	body = calloc(nbody, sizeof(unsigned long));
	if (body == NULL) {
		return -1;
	}
	/* body[0..2] stay zero; text follows (NUL-padded, zero-terminated) */
	memcpy(&body[3], text, len);
	/* calloc already guarantees the terminating NUL byte */
	rc = compat_send_packet(fd, COMPAT_M_CONFIG_INFO, body, nbody);
	free(body);
	return rc;
}

char *compat_read_text(int fd)
{
	unsigned long header[2];
	unsigned long cont;
	char *text;

	if (read_fully(fd, &header[0], sizeof(header)) < 0) {
		return NULL;
	}
	if (header[1] > 1024 * 1024) {
		return NULL;
	}
	text = malloc(header[1] + 1);
	if (text == NULL) {
		return NULL;
	}
	if (header[1] > 0 && read_fully(fd, text, header[1]) < 0) {
		free(text);
		return NULL;
	}
	if (read_fully(fd, &cont, sizeof(cont)) < 0) {
		free(text);
		return NULL;
	}
	text[header[1]] = '\0';
	return text;
}

int compat_send_window_list_request(int fd)
{
	return send_text_frame(fd, "Send_WindowList", 0);
}

int compat_send_finished_startup(int fd)
{
	return send_text_frame(fd, "NOP FINISHED STARTUP", 0);
}

int compat_send_unlock(int fd)
{
	return send_text_frame(fd, "NOP UNLOCK", 0);
}
