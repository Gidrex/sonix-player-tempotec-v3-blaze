#define _DEFAULT_SOURCE 1
#include "src/system/streaming/yandexcache.h"
#include "src/system/streaming/qobuzcache.h"
#include "src/system/net/http.h"
#include "src/system/decode/growfile.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pthread.h>

const char *tr(const char *s) { return s; }
void thread_be_background(const char *name) { (void)name; }
const char *http_last_error(void) { return NULL; }
bool http_get(const char *u, char **b, size_t *n, size_t l, int t) {
	(void)u; (void)b; (void)n; (void)l; (void)t; return false;
}
bool http_stream_open(http_stream_t *s, const char *u, int t) {
	(void)t; memset(s, 0, sizeof(*s));
	s->fd = 1; s->content_length = 2 * 1024 * 1024;
	if (strstr(u, "short")) s->content_length *= 2;
	snprintf(s->content_type, sizeof(s->content_type), "audio/mpeg"); return true;
}
int http_stream_read(http_stream_t *s, void *b, int n) {
	if (s->lead_pos >= 2 * 1024 * 1024) return 0;
	if (n > 2 * 1024 * 1024 - s->lead_pos) n = 2 * 1024 * 1024 - s->lead_pos;
	memset(b, 'a', (size_t)n); s->lead_pos += n; usleep(1000); return n;
}
void http_stream_close(http_stream_t *s) { (void)s; }
void http_stream_wake(http_stream_t *s) { (void)s; }

static pthread_mutex_t reader_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t reader_cond = PTHREAD_COND_INITIALIZER;
static bool reader_waiting;
static bool reader_abort(void) {
	pthread_mutex_lock(&reader_lock);
	reader_waiting = true; pthread_cond_signal(&reader_cond);
	pthread_mutex_unlock(&reader_lock);
	return false;
}
static void *read_final(void *arg) {
	growfile_t *g = growfile_open(arg); assert(g);
	char data[6];
	assert(growfile_read(g, data, sizeof(data)) == sizeof(data));
	assert(!memcmp(data, "abcdef", sizeof(data)));
	growfile_close(g); return NULL;
}
static void final_chunk_test(const char *root) {
	char path[560]; snprintf(path, sizeof(path), "%s/final-chunk", root);
	FILE *f = fopen(path, "wb"); assert(f); fputs("abc", f); fclose(f);
	growfile_announce(path, 6); growfile_progress(path, 3);
	growfile_set_reader_abort_cb(reader_abort);
	pthread_t t; assert(!pthread_create(&t, NULL, read_final, path));
	pthread_mutex_lock(&reader_lock);
	while (!reader_waiting) pthread_cond_wait(&reader_cond, &reader_lock);
	pthread_mutex_unlock(&reader_lock);
	f = fopen(path, "ab"); assert(f); fputs("def", f); fclose(f);
	// No intermediate progress: the writer finishes immediately after flush.
	growfile_finish(path, true);
	pthread_join(t, NULL); growfile_set_reader_abort_cb(NULL); unlink(path);
}

int main(int argc, char **argv) {
	assert(argc == 2);
	final_chunk_test(argv[1]);
	yandexcache_set_root(argv[1]); qobuzcache_set_root(argv[1]);
	char path[512], qpath[512], tags[550];
	yandexcache_path(9876543210LL, "audio/mpeg", path, sizeof(path));
	assert(strstr(path, "/9876543210.mp3"));
	assert(yandexcache_track_id(path) == 9876543210LL);
	assert(!qobuzcache_owns(path));
	// Queue metadata is written before the first track creates a cache file.
	yandexcache_write_sidecars(9876543210LL, "audio/mpeg", "Title", "Artist", "Album", NULL, 0, NULL);
	snprintf(tags, sizeof(tags), "%s.tags", path);
	struct stat first_tags; assert(!stat(tags, &first_tags) && first_tags.st_size > 0);
	assert(yandexcache_start(9876543210LL, "https://fake/full", "audio/mpeg", 100, path, sizeof(path)));
	growfile_t *reader = growfile_open(path); assert(reader);
	char buf[8192]; size_t total = 0, n;
	while ((n = growfile_read(reader, buf, sizeof(buf))) > 0) {
		for (size_t i = 0; i < n; i++) assert(buf[i] == 'a');
		total += n;
	}
	growfile_close(reader); yandexcache_wait_idle();
	if (total != 2 * 1024 * 1024) fprintf(stderr, "progressive read got %zu bytes\n", total);
	assert(total == 2 * 1024 * 1024);
	assert(yandexcache_has(9876543210LL, "audio/mpeg", NULL, 0));
	assert(!yandexcache_downloading_id());
	yandexcache_write_sidecars(9876543210LL, "audio/mpeg", "Title", "Artist", "Album", NULL, 0, NULL);
	snprintf(tags, sizeof(tags), "%s.tags", path);
	struct stat st; assert(!stat(tags, &st) && st.st_size > 0);
	assert(qobuzcache_start(12, "https://fake/full", "audio/mpeg", 100, qpath, sizeof(qpath)));
	qobuzcache_wait_idle();
	assert(qobuzcache_has(12, "audio/mpeg", NULL, 0));
	assert(!strcmp(qobuzcache_last_error(), ""));
	assert(!strcmp(yandexcache_last_error(), ""));
	assert(yandexcache_start(42, "https://fake/short", "audio/mpeg", 100, path, sizeof(path)));
	yandexcache_wait_idle();
	assert(!yandexcache_has(42, "audio/mpeg", NULL, 0));
	assert(yandexcache_start(43, "https://fake/full", "audio/mpeg", 100, path, sizeof(path)));
	yandexcache_abandon_all(); yandexcache_wait_idle();
	assert(!yandexcache_has(43, "audio/mpeg", NULL, 0));
	qobuzcache_clear_on_exit(); yandexcache_clear_on_exit();
	assert(!yandexcache_has(9876543210LL, "audio/mpeg", NULL, 0));
	puts("yandexcache: progressive read, cancellation, truncated download and Qobuz isolation passed");
}
