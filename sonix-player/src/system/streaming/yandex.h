#ifndef YANDEX_H
#define YANDEX_H

#include <stdbool.h>
#include <stddef.h>

#define YANDEX_PAGE_MAX 50
#define YANDEX_URL_MAX 2048

typedef struct {
	char id[40];
	char title[200];
	char artist[200];
	char album[200];
	int duration_secs;
	bool available;
} yandex_track_t;

// One context per worker. All operations block; never use on the GUI thread.
// The caller owns token persistence. This module never logs or saves tokens.
typedef struct {
	char token[1024];
	char uid[40];
	char name[128];
	char error[192];
	char base[256];
} yandex_t;

// NULL base selects production HTTPS. HOST_BUILD additionally permits a
// loopback HTTP server for integration tests, with synthetic tokens only.
bool yandex_init(yandex_t *c, const char *token, const char *base);
void yandex_clear(yandex_t *c);
bool yandex_account(yandex_t *c);
// Returns number copied, or -1. Offset pages the likes list locally because
// the service returns all liked IDs. Only this page's metadata is requested.
int yandex_favorites(yandex_t *c, int offset, yandex_track_t *out, int max);
// Resolves the best full MP3 up to 320 kbps. Preview-only responses fail.
// The signed URL is short-lived; resolve immediately before playback.
bool yandex_track_url(yandex_t *c, const char *id, char *out, size_t size);

#endif
