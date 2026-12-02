// Standalone host probe using the firmware's actual API/HTTP/TLS code.
#define _POSIX_C_SOURCE 200809L
#include "src/system/streaming/yandex.h"
#include "src/system/net/http.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// The standalone tool has no LVGL language subsystem.
const char *tr(const char *text) { return text; }

int main(int argc, char **argv) {
	if (argc != 2 && argc != 4) {
		fprintf(stderr, "Usage: %s TOKEN_FILE [TRACK_ID OUTPUT.mp3]\n", argv[0]); return 2;
	}
	char token[1026] = {0};
	FILE *f = fopen(argv[1], "rb");
	if (!f) { perror("Token file"); return 1; }
	size_t n = fread(token, 1, sizeof(token) - 1, f);
	bool read_ok = !ferror(f) && feof(f); fclose(f);
	while (n && (token[n - 1] == '\n' || token[n - 1] == '\r')) token[--n] = 0;
	yandex_t c;
	bool ok = read_ok && yandex_init(&c, token, getenv("SONIX_YANDEX_TEST_BASE"));
	volatile char *wipe = token;
	for (size_t i = 0; i < sizeof(token); i++) wipe[i] = 0;
	if (!read_ok) { fprintf(stderr, "Token file is unreadable or too large\n"); return 1; }
	if (!ok || !yandex_account(&c)) goto failed;
	printf("Account verified\n");
	yandex_track_t tracks[YANDEX_PAGE_MAX];
	int count = yandex_favorites(&c, 0, tracks, YANDEX_PAGE_MAX);
	if (count < 0) goto failed;
	for (int i = 0; i < count; i++)
		printf("%s  %s — %s%s\n", tracks[i].id, tracks[i].artist, tracks[i].title,
			tracks[i].available ? "" : " [unavailable]");
	if (argc == 4) {
		char url[YANDEX_URL_MAX];
		if (!yandex_track_url(&c, argv[2], url, sizeof(url))) goto failed;
		// Never overwrite an existing file, and never leave a partial MP3.
		int fd = open(argv[3], O_WRONLY | O_CREAT | O_EXCL, 0600);
		if (fd < 0) { perror("Output file"); yandex_clear(&c); return 1; }
		http_stream_t st;
		ok = http_stream_open(&st, url, 15);
		long long total = 0;
		if (ok) {
			char buf[16384]; int got;
			while ((got = http_stream_read(&st, buf, sizeof(buf))) > 0) {
				int pos = 0;
				while (pos < got) {
					ssize_t wrote = write(fd, buf + pos, (size_t)(got - pos));
					if (wrote <= 0) { ok = false; break; }
					pos += (int)wrote;
				}
				if (!ok) break;
				total += got;
			}
			ok = ok && got == 0 && total > 0 && (!st.content_length || total == st.content_length) &&
				(strncmp(st.content_type, "audio/", 6) == 0 || !strcmp(st.content_type, "application/octet-stream"));
			http_stream_close(&st);
		}
		if (close(fd)) ok = false;
		if (!ok) { unlink(argv[3]); snprintf(c.error, sizeof(c.error), "Audio download failed or incomplete"); goto failed; }
		printf("Downloaded %lld bytes to %s\n", total, argv[3]);
	}
	yandex_clear(&c); return 0;
failed:
	fprintf(stderr, "%s\n", c.error);
	yandex_clear(&c); return 1;
}
