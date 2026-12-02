#define _POSIX_C_SOURCE 200809L
#include "src/system/streaming/yandexsession.h"
#include "src/system/core/config.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool accept = true;
void yandex_clear(yandex_t *c) { memset(c, 0, sizeof(*c)); }
bool yandex_init(yandex_t *c, const char *token, const char *base) {
	(void)base; yandex_clear(c);
	if (!*token || strlen(token) >= sizeof(c->token) || strchr(token, '\n')) return false;
	snprintf(c->token, sizeof(c->token), "%s", token); return true;
}
bool yandex_account(yandex_t *c) { (void)c; return accept; }
static void write_token(const char *p, const char *token) {
	FILE *f = fopen(p, "w"); assert(f); assert(fputs(token, f) >= 0); assert(!fclose(f));
}
int main(int argc, char **argv) {
	assert(argc == 2);
	char config[560], local[560], source[600], saved[600];
	snprintf(config, sizeof(config), "%s/config.ini", argv[1]);
	snprintf(local, sizeof(local), "%s/.local", argv[1]); mkdir(local, 0700);
	snprintf(source, sizeof(source), "%s/yandex-token", local);
	snprintf(saved, sizeof(saved), "%s/yandex_session.token", argv[1]);
	(void)config_init(config);
	yandex_t c;
	assert(!yandexsession_load(&c));
	// Tokens longer than the config store's 128-byte value limit survive.
	char token[700]; memset(token, 'x', sizeof(token) - 1); token[sizeof(token) - 1] = 0;
	write_token(source, token);
	assert(yandexsession_import(&c, argv[1]));
	assert(access(source, F_OK) != 0);
	struct stat st; assert(!stat(saved, &st) && (st.st_mode & 0777) == 0600);
	assert(yandexsession_load(&c) && !strcmp(c.token, token));
	write_token(source, "bad-account-token"); accept = false;
	assert(!yandexsession_import(&c, argv[1]));
	assert(access(source, F_OK) == 0);
	assert(yandexsession_load(&c) && !strcmp(c.token, token));
	assert(yandexsession_logout()); assert(yandexsession_logout());
	assert(!yandexsession_load(&c));
	unlink(source);
	puts("yandexsession: verified import, private persistence, failed import and logout passed");
}
