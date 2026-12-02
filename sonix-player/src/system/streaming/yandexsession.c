#define _POSIX_C_SOURCE 200809L
#include "yandexsession.h"
#include "src/system/core/config.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>

static bool session_path(char *out, size_t size) {
	const char *config = config_path();
	if (!config) return false;
	const char *slash = strrchr(config, '/');
	if (!slash) return false;
	int n = snprintf(out, size, "%.*s/yandex_session.token", (int)(slash - config), config);
	return n > 0 && (size_t)n < size;
}

static bool read_token(yandex_t *c, const char *path) {
	char token[1026] = {0};
	FILE *f = fopen(path, "rb");
	if (!f) { yandex_clear(c); snprintf(c->error, sizeof(c->error), "Yandex Music token file not found"); return false; }
	size_t n = fread(token, 1, sizeof(token) - 1, f);
	bool ok = !ferror(f) && feof(f); fclose(f);
	while (n && (token[n - 1] == '\r' || token[n - 1] == '\n')) token[--n] = 0;
	if (ok && strlen(token) == n) ok = yandex_init(c, token, NULL);
	else { yandex_clear(c); snprintf(c->error, sizeof(c->error), "Invalid token file"); ok = false; }
	volatile char *p = token;
	for (size_t i = 0; i < sizeof(token); i++) p[i] = 0;
	return ok;
}

bool yandexsession_load(yandex_t *c) {
	char path[560];
	if (!session_path(path, sizeof(path))) { yandex_clear(c); return false; }
	return read_token(c, path);
}

bool yandexsession_import(yandex_t *c, const char *root) {
	char source[560], path[560], temp[580];
	if (!root || !*root || snprintf(source, sizeof(source), "%s/.local/yandex-token", root) >= (int)sizeof(source) ||
		!session_path(path, sizeof(path))) return false;
	if (!read_token(c, source) || !yandex_account(c)) return false;
	snprintf(temp, sizeof(temp), "%s.tmp", path);
	int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
	if (fd < 0) goto failed;
	bool ok = fchmod(fd, 0600) == 0;
	size_t length = strlen(c->token), pos = 0;
	while (ok && pos < length) {
		ssize_t n = write(fd, c->token + pos, length - pos);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) ok = false;
		else pos += (size_t)n;
	}
	if (fsync(fd)) ok = false;
	if (close(fd)) ok = false;
	if (!ok || rename(temp, path)) { unlink(temp); goto failed; }
	// The card copy is no longer needed. Its deletion is best-effort: a card
	// with unusual permissions must not invalidate an already saved session.
	unlink(source);
	return true;
failed:
	snprintf(c->error, sizeof(c->error), "Cannot save Yandex Music session");
	return false;
}

bool yandexsession_logout(void) {
	char path[560];
	return session_path(path, sizeof(path)) && (unlink(path) == 0 || errno == ENOENT);
}
