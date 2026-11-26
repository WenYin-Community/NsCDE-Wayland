/*
 * compatd — FVWM service-surface replacement for the NsCDE Wayland
 * compatibility layer (Phase 0 PoC).
 *
 * Spawns FvwmScript-compatible modules with the classic fvwm module
 * handshake (argv pipe fds), answers their config requests from the
 * vendored NsCDE data, executes the commands they send back, and routes
 * SendToModule traffic.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <fnmatch.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "compat-proto.h"
#include "config.h"
#include "toplevel.h"
#include "workspace.h"

#define MAX_MODULES 32
#define MAX_TIMERS 32

struct module {
	pid_t pid;
	int to_fvwm;    /* compatd writes here (module reads) */
	int from_fvwm;  /* compatd reads here (module writes) */
	char *alias;
	unsigned long mask;
	unsigned long script_id; /* numeric id used by LaunchScript/SendToScript */
	unsigned long father_id;
};

struct timer {
	int active;
	long deadline_ms;
	char *command;
};

static struct module modules[MAX_MODULES];
static int nmodules;
static struct compat_config config;
static char *module_path;
static char *module_basename;
static char *module_args[16];
static int nmodule_args;
static struct timer timers[MAX_TIMERS];
static int running = 1;
static unsigned long next_script_id = 1;

/* ext-workspace -> M_NEW_DESK event bridge (Phase 4). */
static struct workspace_bridge *workspace;
static int workspace_enabled;

/* wlr-foreign-toplevel -> module window list (Phase 4). */
static struct toplevel_bridge *toplevel;
static int toplevel_enabled;
static char toplevel_summary[2048];

/* Config commands (Phase 5). */
static char vendor_root_path[4096];
static int command_read_depth;

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void execute_command(const char *command);

static void log_msg(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "compatd: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

/* --- packet helpers --------------------------------------------------- */

static int send_named(int fd, uint32_t type, const char *text)
{
	size_t len = strlen(text);
	size_t text_ulongs = len / sizeof(unsigned long) + 1;
	size_t nbody = 3 + text_ulongs;
	unsigned long *body;
	int rc;

	body = calloc(nbody, sizeof(unsigned long));
	if (body == NULL) {
		return -1;
	}
	memcpy(&body[3], text, len);
	rc = compat_send_packet(fd, type, body, nbody);
	free(body);
	return rc;
}

static void broadcast_named(uint32_t type, const char *text)
{
	int i;

	for (i = 0; i < nmodules; i++) {
		if (modules[i].from_fvwm >= 0) {
			send_named(modules[i].from_fvwm, type, text);
		}
	}
}

/* --- workspace event bridge ------------------------------------------- */

static void broadcast_new_desk(int desk)
{
	unsigned long body[1];
	int i;

	body[0] = (unsigned long)desk;
	for (i = 0; i < nmodules; i++) {
		if (modules[i].from_fvwm >= 0) {
			compat_send_packet(modules[i].from_fvwm,
				COMPAT_M_NEW_DESK, body, 1);
		}
	}
}

static void on_workspace_change(void *data, int desk, int count)
{
	char value[32];

	(void)data;
	snprintf(value, sizeof(value), "%d", desk);
	config_info_set(&config, "desk.n", value);
	config_info_set(&config, "page.nx", "0");
	config_info_set(&config, "page.ny", "0");
	log_msg("workspace: active desk %d of %d", desk, count);
	broadcast_new_desk(desk);
}

static void on_toplevel_change(void *data, int count, const char *summary)
{
	(void)data;
	snprintf(toplevel_summary, sizeof(toplevel_summary),
		"ToplevelList %s", summary);
	broadcast_named(COMPAT_M_STRING, toplevel_summary);
	log_msg("toplevel: %d window(s): %.140s", count, summary);
}

/* --- module management ------------------------------------------------ */

static int spawn_module(const char *script, const char *alias,
	char **extra_args, int n_extra, unsigned long father_id,
	unsigned long *out_id)
{
	int to_fvwm[2];
	int from_fvwm[2];
	pid_t pid;
	char fd1[32];
	char fd2[32];
	char *argv[8 + 16];
	int argc = 0;
	char *script_copy;
	int i;

	if (nmodules >= MAX_MODULES) {
		log_msg("too many modules");
		return -1;
	}
	if (pipe(to_fvwm) < 0 || pipe(from_fvwm) < 0) {
		log_msg("pipe() failed: %s", strerror(errno));
		return -1;
	}
	pid = fork();
	if (pid < 0) {
		log_msg("fork() failed: %s", strerror(errno));
		close(to_fvwm[0]);
		close(to_fvwm[1]);
		close(from_fvwm[0]);
		close(from_fvwm[1]);
		return -1;
	}
	if (pid == 0) {
		/* child: to_fvwm[1] = write end, from_fvwm[0] = read end */
		close(to_fvwm[0]);
		close(from_fvwm[1]);
		snprintf(fd1, sizeof(fd1), "%d", to_fvwm[1]);
		snprintf(fd2, sizeof(fd2), "%d", from_fvwm[0]);
		argv[argc++] = module_path;
		argv[argc++] = fd1;
		argv[argc++] = fd2;
		argv[argc++] = (char *)"nscde-compat";
		argv[argc++] = (char *)"0";
		argv[argc++] = (char *)"0";
		script_copy = strdup(script);
		argv[argc++] = script_copy;
		for (i = 0; i < n_extra && i < 16; i++) {
			argv[argc++] = extra_args[i];
		}
		argv[argc] = NULL;
		{
			char idbuf[32];
			char fatherbuf[32];

			snprintf(idbuf, sizeof(idbuf), "%lu",
				next_script_id);
			snprintf(fatherbuf, sizeof(fatherbuf), "%lu",
				father_id);
			setenv("FVWM_SCRIPT_ID", idbuf, 1);
			setenv("FVWM_SCRIPT_FATHER", fatherbuf, 1);
		}
		execv(module_path, argv);
		fprintf(stderr, "compatd: cannot exec %s: %s\n", module_path,
			strerror(errno));
		_exit(127);
	}
	close(to_fvwm[1]);
	close(from_fvwm[0]);
	modules[nmodules].pid = pid;
	modules[nmodules].to_fvwm = to_fvwm[0];
	modules[nmodules].from_fvwm = from_fvwm[1];
	{
		const char *slash = alias != NULL ? strrchr(alias, '/') : NULL;
		const char *alias_name = slash != NULL ? slash + 1 :
			(alias != NULL ? alias : "module");

		modules[nmodules].alias = strdup(alias_name);
	}
	modules[nmodules].mask = 0;
	modules[nmodules].script_id = next_script_id++;
	modules[nmodules].father_id = father_id;
	if (out_id != NULL) {
		*out_id = modules[nmodules].script_id;
	}
	nmodules++;
	{
		const char *slash = alias != NULL ? strrchr(alias, '/') : NULL;
		const char *alias_name = slash != NULL ? slash + 1 :
			(alias != NULL ? alias : "module");

		log_msg("spawned module '%s' (pid %d, script %s, args=%d, "
			"id=%lu, father=%lu)", alias_name, (int)pid, script,
			n_extra, modules[nmodules - 1].script_id, father_id);
	}
	if (toplevel_enabled && toplevel_summary[0] != '\0') {
		send_named(modules[nmodules - 1].from_fvwm, COMPAT_M_STRING,
			toplevel_summary);
	}
	return 0;
}

static struct module *find_module_by_id(unsigned long id)
{
	int i;

	for (i = 0; i < nmodules; i++) {
		if (modules[i].script_id == id) {
			return &modules[i];
		}
	}
	return NULL;
}

static void remove_module(int index)
{
	int i;

	if (index < 0 || index >= nmodules) {
		return;
	}
	close(modules[index].to_fvwm);
	close(modules[index].from_fvwm);
	free(modules[index].alias);
	for (i = index; i < nmodules - 1; i++) {
		modules[i] = modules[i + 1];
	}
	nmodules--;
}

static struct module *find_module(const char *pattern)
{
	int i;

	for (i = 0; i < nmodules; i++) {
		if (fnmatch(pattern, modules[i].alias, 0) == 0) {
			return &modules[i];
		}
	}
	return NULL;
}

/* --- timers ----------------------------------------------------------- */

static void add_timer(long delay_ms, const char *command)
{
	int i;

	for (i = 0; i < MAX_TIMERS; i++) {
		if (!timers[i].active) {
			timers[i].active = 1;
			timers[i].deadline_ms = now_ms() + delay_ms;
			timers[i].command = strdup(command);
			return;
		}
	}
	log_msg("timer table full, dropping: %s", command);
}

static void run_timers(void)
{
	long now = now_ms();
	int i;

	for (i = 0; i < MAX_TIMERS; i++) {
		if (!timers[i].active || timers[i].deadline_ms > now) {
			continue;
		}
		timers[i].active = 0;
		log_msg("timer due: %s", timers[i].command);
		execute_command(timers[i].command);
		free(timers[i].command);
		timers[i].command = NULL;
	}
}

/* --- command execution ------------------------------------------------ */

static void run_shell(const char *command)
{
	pid_t pid = fork();

	if (pid < 0) {
		log_msg("fork() failed: %s", strerror(errno));
		return;
	}
	if (pid == 0) {
		execl("/bin/sh", "sh", "-c", command, (char *)NULL);
		_exit(127);
	}
	log_msg("exec: %s", command);
	if (getenv("NSCDE_POC_WAIT_EXEC") != NULL) {
		int status;

		waitpid(pid, &status, 0);
	}
}

/* Split an "exec" command into argv (quotes and backslashes honoured). */
static int split_command(const char *command, char **argv, int max)
{
	const char *p = command;
	int argc = 0;

	while (*p != '\0' && argc < max) {
		char buf[2048];
		size_t n = 0;

		while (isspace((unsigned char)*p)) {
			p++;
		}
		if (*p == '\0') {
			break;
		}
		while (*p != '\0' && !isspace((unsigned char)*p)) {
			if (*p == '\'' || *p == '"') {
				char quote = *p++;

				while (*p != '\0' && *p != quote) {
					if (*p == '\\' && quote == '"' &&
					    p[1] != '\0') {
						p++;
					}
					if (n < sizeof(buf) - 1) {
						buf[n++] = *p;
					}
					p++;
				}
				if (*p == quote) {
					p++;
				}
			} else if (*p == '\\' && p[1] != '\0') {
				p++;
				if (n < sizeof(buf) - 1) {
					buf[n++] = *p;
				}
				p++;
			} else {
				if (n < sizeof(buf) - 1) {
					buf[n++] = *p;
				}
				p++;
			}
		}
		buf[n] = '\0';
		argv[argc++] = strdup(buf);
	}
	return argc;
}

/* Exec's "exec" form: no shell, execvp directly (fvwm semantics). */
static void run_exec(const char *command)
{
	char *argv[64];
	int argc = split_command(command, argv, 63);
	pid_t pid;
	int i;

	if (argc <= 0) {
		run_shell(command);
		return;
	}
	argv[argc] = NULL;
	log_msg("exec: %s", command);
	pid = fork();
	if (pid < 0) {
		log_msg("fork() failed: %s", strerror(errno));
	} else if (pid == 0) {
		execvp(argv[0], argv);
		fprintf(stderr, "compatd: execvp %s failed: %s\n", argv[0],
			strerror(errno));
		_exit(127);
	}
	if (getenv("NSCDE_POC_WAIT_EXEC") != NULL) {
		int status;

		waitpid(pid, &status, 0);
	}
	for (i = 0; i < argc; i++) {
		free(argv[i]);
	}
}

static int env_matches(const char *condition)
{
	/* Forms used by NsCDE: "EnvMatch var value", "!EnvMatch var value" */
	int negate = 0;
	char var[256];
	char value[1024];
	const char *p = condition;
	const char *current;

	while (isspace((unsigned char)*p)) {
		p++;
	}
	if (*p == '!') {
		negate = 1;
		p++;
	}
	if (strncasecmp(p, "EnvMatch", 8) != 0) {
		return -1;
	}
	p += 8;
	if (sscanf(p, "%255s %1023s", var, value) != 2) {
		return -1;
	}
	current = getenv(var);
	if (current == NULL) {
		current = config_info_get(&config, var);
	}
	if (current == NULL) {
		current = "";
	}
	if (strncmp(var, "infostore.", 10) == 0) {
		current = config_info_get(&config, var + 10);
		if (current == NULL) {
			current = "";
		}
	}
	if (negate) {
		return strcmp(current, value) != 0;
	}
	return strcmp(current, value) == 0;
}

static void execute_command(const char *command);

static void handle_send_to_module(char *args)
{
	char *target = args;
	char *text;
	struct module *m;

	while (isspace((unsigned char)*target)) {
		target++;
	}
	text = target;
	while (*text != '\0' && !isspace((unsigned char)*text)) {
		text++;
	}
	if (*text != '\0') {
		*text++ = '\0';
	}
	while (isspace((unsigned char)*text)) {
		text++;
	}
	m = find_module(target);
	if (m == NULL) {
		log_msg("SendToModule: no module matches '%s' (msg: %.60s)",
			target, text);
		return;
	}
	log_msg("SendToModule -> %s: %.80s", target, text);
	send_named(m->from_fvwm, COMPAT_M_STRING, text);
}

static void handle_test(char *args)
{
	char *condition = args;
	char *close;
	char *trailing;

	while (isspace((unsigned char)*condition)) {
		condition++;
	}
	if (*condition != '(') {
		log_msg("Test: unsupported form: %.80s", args);
		return;
	}
	close = strchr(condition, ')');
	if (close == NULL) {
		return;
	}
	*close = '\0';
	trailing = close + 1;
	while (isspace((unsigned char)*trailing)) {
		trailing++;
	}
	{
		int matched = env_matches(condition + 1);
		if (matched < 0) {
			log_msg("Test: unsupported condition: %.80s", condition);
			return;
		}
		if (matched) {
			execute_command(trailing);
		}
	}
}

static void handle_module_command(const char *name, char *args)
{
	/* "Module FvwmScript ScriptName ..." spawns another script. */
	if (strcasecmp(name, "Module") == 0 ||
	    strcasecmp(name, "ModuleSynchronous") == 0) {
		char *token;
		char *rest;

		while (isspace((unsigned char)*args)) {
			args++;
		}
		token = args;
		rest = token;
		while (*rest != '\0' && !isspace((unsigned char)*rest)) {
			rest++;
		}
		if (*rest != '\0') {
			*rest++ = '\0';
		}
		while (isspace((unsigned char)*rest)) {
			rest++;
		}
		if (strcasecmp(token, "FvwmScript") == 0) {
			char *script = rest;
			char *end = script;
			char alias[256];

			while (*end != '\0' && !isspace((unsigned char)*end)) {
				end++;
			}
			if (*end != '\0') {
				*end = '\0';
			}
			snprintf(alias, sizeof(alias), "%s", script);
			spawn_module(script, alias, NULL, 0, 0, NULL);
		} else {
			log_msg("Module: '%s' is not available in the PoC", token);
		}
		return;
	}
}

static char *trim_cmd(char *s)
{
	char *end;

	while (isspace((unsigned char)*s)) {
		s++;
	}
	end = s + strlen(s);
	while (end > s && isspace((unsigned char)end[-1])) {
		end--;
	}
	*end = '\0';
	return s;
}

static void run_read_file(const char *args)
{
	char path[4096];
	char line[4096];
	FILE *fp;
	int count = 0;

	if (command_read_depth >= 3) {
		log_msg("Read: recursion limit reached");
		return;
	}
	snprintf(path, sizeof(path), "%s", args);
	{
		char *path_p = trim_cmd(path);
		size_t len = strlen(path_p);

		if (len >= 2 && path_p[0] == '"' && path_p[len - 1] == '"') {
			path_p[len - 1] = '\0';
			path_p++;
		}
		memmove(path, path_p, strlen(path_p) + 1);
	}
	fp = fopen(path, "r");
	if (fp == NULL) {
		log_msg("Read: cannot open %s: %s", path, strerror(errno));
		return;
	}
	command_read_depth++;
	while (fgets(line, sizeof(line), fp) != NULL && count < 2000) {
		char *p = trim_cmd(line);

		if (*p == '\0' || *p == '#' || *p == '!') {
			continue;
		}
		execute_command(p);
		count++;
	}
	command_read_depth--;
	fclose(fp);
	log_msg("Read: %s (%d line(s))", path, count);
}

static void run_pipe_read(const char *args)
{
	char command[4096];
	char line[4096];
	FILE *fp;
	int count = 0;

	if (command_read_depth >= 3) {
		log_msg("PipeRead: recursion limit reached");
		return;
	}
	snprintf(command, sizeof(command), "%s", args);
	{
		char *cmd_p = trim_cmd(command);
		size_t len = strlen(cmd_p);

		if (len >= 2 && cmd_p[0] == '"' && cmd_p[len - 1] == '"') {
			cmd_p[len - 1] = '\0';
			cmd_p++;
		}
		memmove(command, cmd_p, strlen(cmd_p) + 1);
	}
	fp = popen(command, "r");
	if (fp == NULL) {
		log_msg("PipeRead: cannot run %s", command);
		return;
	}
	command_read_depth++;
	while (fgets(line, sizeof(line), fp) != NULL && count < 200) {
		char *p = trim_cmd(line);

		if (*p == '\0') {
			continue;
		}
		execute_command(p);
		count++;
	}
	command_read_depth--;
	pclose(fp);
	log_msg("PipeRead: %s (%d line(s))", command, count);
}

static void reload_configuration(void)
{
	char out[512];
	int defined = 0;
	int i;

	if (config_load(&config, vendor_root_path) < 0) {
		log_msg("Restart: configuration reload failed");
		return;
	}
	config_info_set(&config, "desk.n", "0");
	config_info_set(&config, "page.nx", "0");
	config_info_set(&config, "page.ny", "0");
	config_info_set(&config, "desk.pagesx", "1");
	config_info_set(&config, "desk.pagesy", "1");
	for (i = 0; i < COMPAT_MAX_COLORSETS; i++) {
		if (!config.colorsets[i].defined) {
			continue;
		}
		config_format_colorset(&config.colorsets[i], i, out,
			sizeof(out));
		broadcast_named(COMPAT_M_CONFIG_INFO, out);
		defined++;
	}
	log_msg("Restart: configuration reloaded (%d colorsets)", defined);
}

static void execute_command(const char *command)
{
	char expanded[4096];
	char buf[4096];
	char *p;
	char *name;
	char *args;

	/* fvwm expanded $[...] before executing module commands; compatd
	 * takes that role here. */
	config_expand(&config, command, expanded, sizeof(expanded));
	command = expanded;
	snprintf(buf, sizeof(buf), "%s", command);
	p = buf;
	while (isspace((unsigned char)*p)) {
		p++;
	}
	if (*p == '\0') {
		return;
	}
	name = p;
	while (*p != '\0' && !isspace((unsigned char)*p)) {
		p++;
	}
	if (*p != '\0') {
		*p++ = '\0';
	}
	args = p;

	if (strcasecmp(name, "Exec") == 0) {
		char *cmd = args;

		while (isspace((unsigned char)*cmd)) {
			cmd++;
		}
		/* fvwm's "Exec exec ..." variant runs without a shell. */
		if (strncasecmp(cmd, "exec ", 5) == 0) {
			run_exec(cmd + 5);
		} else {
			run_shell(cmd);
		}
		return;
	}
	if (strcasecmp(name, "InfoStoreAdd") == 0) {
		char key[256];
		char value[2048];

		if (sscanf(args, "%255s %2047[^\n]", key, value) >= 1) {
			char expanded[4096];

			if (value[0] == '\0') {
				snprintf(value, sizeof(value), "1");
			}
			char *v;

			config_expand(&config, value, expanded, sizeof(expanded));
			v = expanded;
			while (isspace((unsigned char)*v)) {
				v++;
			}
			{
				size_t len = strlen(v);

				if (len >= 2 && v[0] == '"' &&
				    v[len - 1] == '"') {
					v[len - 1] = '\0';
					v++;
				}
			}
			config_info_set(&config, key, v);
			log_msg("InfoStoreAdd %s=%s", key, v);
		}
		return;
	}
	if (strcasecmp(name, "InfoStoreRemove") == 0) {
		char key[256];

		if (sscanf(args, "%255s", key) == 1) {
			config_info_remove(&config, key);
			log_msg("InfoStoreRemove %s", key);
		}
		return;
	}
	if (strcasecmp(name, "SendToModule") == 0) {
		handle_send_to_module(args);
		return;
	}
	if (strcasecmp(name, "Test") == 0) {
		handle_test(args);
		return;
	}
	if (strcasecmp(name, "Schedule") == 0) {
		long delay = strtol(args, &p, 10);
		while (isspace((unsigned char)*p)) {
			p++;
		}
		add_timer(delay, p);
		return;
	}
	if (strcasecmp(name, "Colorset") == 0) {
		char line[1024];
		char out[512];
		int index;

		snprintf(line, sizeof(line), "Colorset %s", args);
		index = config_parse_colorset(&config, line);
		if (index >= 0) {
			config_format_colorset(&config.colorsets[index], index,
				out, sizeof(out));
			broadcast_named(COMPAT_M_CONFIG_INFO, out);
			log_msg("Colorset %d updated", index);
		}
		return;
	}
	if (strcasecmp(name, "Module") == 0 ||
	    strcasecmp(name, "ModuleSynchronous") == 0) {
		char *args_copy = strdup(args);

		handle_module_command(name, args_copy);
		free(args_copy);
		return;
	}
	if (strcasecmp(name, "KillModule") == 0) {
		char alias[256];
		struct module *m;

		if (sscanf(args, "%255s", alias) == 1) {
			m = find_module(alias);
			if (m != NULL) {
				kill(m->pid, SIGTERM);
				log_msg("KillModule %s", alias);
			}
		}
		return;
	}
	if (strcasecmp(name, "Restart") == 0) {
		log_msg("Restart requested");
		reload_configuration();
		return;
	}
	if (strcasecmp(name, "Read") == 0) {
		run_read_file(args);
		return;
	}
	if (strcasecmp(name, "PipeRead") == 0) {
		run_pipe_read(args);
		return;
	}
	if (strcasecmp(name, "Style") == 0) {
		log_msg("Style: %.120s (labwc: no runtime style)", args);
		return;
	}

	if (strncmp(name, "f_", 2) == 0) {
		log_msg("fvwm user function unavailable: %s (ignored)", name);
		return;
	}
	log_msg("unhandled command: %.120s", command);
}

/* --- module input ----------------------------------------------------- */

static void handle_module_text(int index, const char *text)
{
	if (strncmp(text, "SET_MASK ", 9) == 0) {
		modules[index].mask = strtoul(text + 9, NULL, 10);
		log_msg("module '%s' SET_MASK %lu", modules[index].alias,
			modules[index].mask);
		return;
	}
	if (strncmp(text, "SET_SYNC_MASK ", 14) == 0 ||
	    strncmp(text, "SET_NOGRAB_MASK ", 16) == 0) {
		return;
	}
	if (strncmp(text, "Send_ConfigInfo", 15) == 0) {
		const char *match = text + 15;
		while (isspace((unsigned char)*match)) {
			match++;
		}
		log_msg("module '%s' requests config (match '%s')",
			modules[index].alias, match);
		if (config_emit_dump(&config, modules[index].from_fvwm) < 0) {
			log_msg("failed to write config dump");
		}
		return;
	}
	if (strcmp(text, "Send_WindowList") == 0) {
		compat_send_packet(modules[index].from_fvwm,
			COMPAT_M_END_WINDOWLIST, NULL, 0);
		return;
	}
	if (strcmp(text, "NOP FINISHED STARTUP") == 0) {
		log_msg("module '%s' finished startup", modules[index].alias);
		return;
	}
	if (strcmp(text, "NOP UNLOCK") == 0) {
		return;
	}
	/* Script-to-script IPC (Phase 3): LaunchScript returns a numeric id
	 * matching fvwm3's TabScriptId index (root=1, children 2..). */
	if (strncmp(text, "LaunchScript ", 13) == 0) {
		char work[2048];
		char script[2048];
		char *args[16];
		int nargs = 0;
		char *save = NULL;
		char *token;
		char *arg_text;
		char reply[128];
		unsigned long new_id = 0;

		snprintf(work, sizeof(work), "%s", text + 13);
		arg_text = work;
		while (isspace((unsigned char)*arg_text)) {
			arg_text++;
		}
		snprintf(script, sizeof(script), "%s", arg_text);
		{
			char *sp = script;

			while (*sp != '\0' &&
			    !isspace((unsigned char)*sp)) {
				sp++;
			}
			if (*sp != '\0') {
				*sp++ = '\0';
			}
			arg_text = sp;
		}
		for (token = strtok_r(arg_text, " \t", &save);
		    token != NULL && nargs < 16;
		    token = strtok_r(NULL, " \t", &save)) {
			args[nargs++] = token;
		}
		if (spawn_module(script, script, args, nargs,
		    modules[index].script_id, &new_id) == 0) {
			snprintf(reply, sizeof(reply), "LAUNCHED %lu",
				new_id);
			log_msg("LaunchScript '%s' -> id %lu (father %lu)",
				script, new_id, modules[index].script_id);
		} else {
			snprintf(reply, sizeof(reply), "LAUNCHED 0");
			log_msg("LaunchScript '%s' failed", script);
		}
		send_named(modules[index].from_fvwm, COMPAT_M_STRING, reply);
		return;
	}
	if (strncmp(text, "ScriptMessage ", 14) == 0) {
		char work[4096];
		char *p = work;
		char *msg;
		unsigned long target;
		char *end = NULL;
		struct module *m;

		snprintf(work, sizeof(work), "%s", text + 14);
		while (isspace((unsigned char)*p)) {
			p++;
		}
		target = strtoul(p, &end, 10);
		if (end == NULL || end == p) {
			log_msg("ScriptMessage: bad target in '%.60s'", p);
			return;
		}
		msg = end;
		while (isspace((unsigned char)*msg)) {
			msg++;
		}
		if (target == 0) {
			target = modules[index].father_id;
		}
		m = find_module_by_id(target);
		if (m == NULL) {
			log_msg("ScriptMessage: no script id %lu (from %lu)",
				target, modules[index].script_id);
			return;
		}
		{
			char *out;
			size_t len = strlen(msg) + 64;

			out = malloc(len);
			if (out == NULL) {
				return;
			}
			snprintf(out, len, "ScriptMessage %lu %s",
				modules[index].script_id, msg);
			send_named(m->from_fvwm, COMPAT_M_STRING, out);
			log_msg("ScriptMessage %lu -> %lu: %.60s",
				modules[index].script_id, target, msg);
			free(out);
		}
		return;
	}
	/* LaunchScript sends "<module-binary> <script> <atom> <args>". */
	if (strncmp(text, module_basename, strlen(module_basename)) == 0) {
		const char *script = text + strlen(module_basename);
		char sname[512];
		char alias[256];
		char *p;

		while (isspace((unsigned char)*script)) {
			script++;
		}
		snprintf(sname, sizeof(sname), "%s", script);
		p = sname;
		while (*p != '\0' && !isspace((unsigned char)*p)) {
			p++;
		}
		*p = '\0';
		snprintf(alias, sizeof(alias), "%s", sname);
		spawn_module(sname, alias, NULL, 0, modules[index].script_id, NULL);
		return;
	}
	execute_command(text);
}

static void reap_children(void)
{
	int status;
	pid_t pid;

	while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
		int i;

		for (i = 0; i < nmodules; i++) {
			if (modules[i].pid == pid) {
				char *text;

				/* The module may have queued frames right before
				 * exiting (e.g. Exec followed by Quit); drain the
				 * pipe before dropping it. */
				while ((text = compat_read_text(
				    modules[i].to_fvwm)) != NULL) {
					handle_module_text(i, text);
					free(text);
				}
				log_msg("module '%s' (pid %d) exited",
					modules[i].alias, (int)pid);
				remove_module(i);
				break;
			}
		}
	}
}

int main(int argc, char **argv)
{
	const char *vendor_root = "vendor";
	const char *script = NULL;
	struct sigaction sa;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--vendor") == 0 && i + 1 < argc) {
			vendor_root = argv[++i];
		} else if (strcmp(argv[i], "--module") == 0 && i + 1 < argc) {
			module_path = argv[++i];
		} else if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) {
			script = argv[++i];
		} else if (strcmp(argv[i], "--args") == 0 && i + 1 < argc) {
			char *copy = strdup(argv[++i]);
			char *save = NULL;
			char *token;

			for (token = strtok_r(copy, " \t", &save);
			    token != NULL && nmodule_args < 16;
			    token = strtok_r(NULL, " \t", &save)) {
				module_args[nmodule_args++] = strdup(token);
			}
			free(copy);
		} else {
			fprintf(stderr,
				"usage: %s --module PATH [--script NAME] "
				"[--vendor DIR] [--args \"ARG ...\"]\n", argv[0]);
			return 2;
		}
	}
	if (module_path == NULL) {
		fprintf(stderr, "compatd: --module is required\n");
		return 2;
	}
	{
		const char *base = strrchr(module_path, '/');
		module_basename = strdup(base != NULL ? base + 1 : module_path);
	}

	snprintf(vendor_root_path, sizeof(vendor_root_path), "%s",
		vendor_root);
	if (config_load(&config, vendor_root) < 0) {
		log_msg("cannot load configuration from %s", vendor_root);
		return 1;
	}
	config_info_set(&config, "desk.n", "0");
	config_info_set(&config, "page.nx", "0");
	config_info_set(&config, "page.ny", "0");
	config_info_set(&config, "desk.pagesx", "1");
	config_info_set(&config, "desk.pagesy", "1");
	{
		int defined = 0;
		int k;
		for (k = 0; k < COMPAT_MAX_COLORSETS; k++) {
			if (config.colorsets[k].defined) {
				defined++;
			}
		}
		log_msg("config: %d colorsets, ImagePath=%s", defined,
			config.image_path);
	}
	log_msg("config: script path=%s font=%s colorset=%d",
		config.script_path, config.default_font,
		config.default_colorset);

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = SIG_IGN;
	sigaction(SIGPIPE, &sa, NULL);

	if (workspace_bridge_init(&workspace, on_workspace_change, NULL) == 0) {
		workspace_enabled = 1;
		log_msg("workspace: ext-workspace bridge active");
	}
	if (toplevel_bridge_init(&toplevel, on_toplevel_change, NULL) == 0) {
		toplevel_enabled = 1;
		log_msg("toplevel: wlr-foreign-toplevel bridge active");
	}

	if (script != NULL) {
		spawn_module(script, script, module_args, nmodule_args, 0,
			NULL);
	} else {
		log_msg("standby mode (no initial script); waiting for "
			"Module/LaunchScript");
	}

	while (running) {
		struct pollfd fds[MAX_MODULES + 2];
		int map[MAX_MODULES + 2];
		int nfds = 0;
		long next_deadline = -1;
		int timeout;
		int rc;
		int j;

		for (j = 0; j < nmodules; j++) {
			/* Read module->fvwm traffic from the read end. */
			fds[nfds].fd = modules[j].to_fvwm;
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			map[nfds] = j;
			nfds++;
		}
		if (workspace_enabled) {
			fds[nfds].fd = workspace_bridge_fd(workspace);
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			map[nfds] = -1;
			nfds++;
		}
		if (toplevel_enabled) {
			fds[nfds].fd = toplevel_bridge_fd(toplevel);
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			map[nfds] = -2;
			nfds++;
		}
		for (j = 0; j < MAX_TIMERS; j++) {
			if (timers[j].active &&
			    (next_deadline < 0 ||
			    timers[j].deadline_ms < next_deadline)) {
				next_deadline = timers[j].deadline_ms;
			}
		}
		if (next_deadline < 0) {
			timeout = 1000;
		} else {
			timeout = (int)(next_deadline - now_ms());
			if (timeout < 0) {
				timeout = 0;
			}
			if (timeout > 1000) {
				timeout = 1000;
			}
		}

		rc = poll(fds, nfds, timeout);
		if (rc < 0 && errno != EINTR) {
			log_msg("poll() failed: %s", strerror(errno));
			break;
		}
		if (rc > 0) {
			for (j = 0; j < nfds; j++) {
				if (fds[j].revents & (POLLIN | POLLHUP)) {
					char *text;

					if (map[j] < 0) {
						if (map[j] == -1) {
							if (workspace_bridge_dispatch(
							    workspace) < 0) {
								log_msg(
									"workspace: "
									"bridge "
									"connection "
									"lost");
								workspace_enabled = 0;
							}
						} else if (toplevel_bridge_dispatch(
						    toplevel) < 0) {
							log_msg("toplevel: "
								"bridge "
								"connection "
								"lost");
							toplevel_enabled = 0;
						}
						continue;
					}
					text = compat_read_text(fds[j].fd);
					if (text == NULL) {
						log_msg("module '%s' pipe closed",
							modules[map[j]].alias);
						remove_module(map[j]);
						break;
					}
					handle_module_text(map[j], text);
					free(text);
				}
			}
		}
		run_timers();
		reap_children();
		if (nmodules == 0 && script != NULL) {
			log_msg("no modules left, exiting");
			break;
		}
	}
	if (workspace != NULL) {
		workspace_bridge_destroy(workspace);
	}
	if (toplevel != NULL) {
		toplevel_bridge_destroy(toplevel);
	}
	return 0;
}
