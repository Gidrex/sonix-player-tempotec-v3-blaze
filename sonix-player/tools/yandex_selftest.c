#include "src/system/streaming/yandex.h"
#include "src/system/net/http.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int mode, calls, status = 200;
static const char *manifest = "<download-info><host>cdn.example.org</host><path>/abc/track.mp3</path><ts>123</ts><s>secret</s></download-info>";
static const char *variants = "{\"result\":[{\"codec\":\"mp3\",\"bitrateInKbps\":320,\"preview\":false,\"downloadInfoUrl\":\"https://cdn.example.org/info\"}]}";

bool http_request(const char *url, const http_req_t *req, char **out, size_t *len, size_t limit, int timeout, int *code) {
	(void)len; (void)limit; (void)timeout;
	calls++;
	assert(req->no_redirects);
	assert(!strcmp(req->extra_headers, "Authorization: OAuth test-token\r\n"));
	const char *body;
	if (mode == 1) body = "{";
	else if (mode == 2) body = "{\"error\":{\"message\":\"test-token\"}}";
	else if (strstr(url, "/account/status")) body = "{\"result\":{\"account\":{\"uid\":4294967299,\"displayName\":\"Test\"}}}";
	else if (strstr(url, "/likes/tracks")) body = "{\"result\":{\"library\":{\"tracks\":[{\"id\":\"9876543210\"},{\"id\":12}]}}}";
	else if (strstr(url, "/download-info")) body = variants;
	else {
		assert(req->method && !strcmp(req->method, "POST"));
		assert(!strcmp(req->body, "track-ids=9876543210%2C12"));
		body = "{\"result\":[{\"id\":12,\"title\":\"Second\"},{\"id\":\"9876543210\",\"title\":\"\\u041c\\u0443\\u0437\\u044b\\u043a\\u0430\",\"artists\":[{\"name\":\"Artist\"}],\"durationMs\":123456,\"available\":true}]}";
	}
	*code = status; *out = strdup(body); return true;
}

bool http_get(const char *url, char **out, size_t *len, size_t limit, int timeout) {
	(void)len; (void)limit; (void)timeout;
	assert(!strcmp(url, "https://cdn.example.org/info"));
	*out = strdup(manifest); return true;
}

int main(void) {
	yandex_t c; yandex_track_t tracks[2]; char url[2048];
	assert(!yandex_init(&c, "bad\r\ntoken", NULL));
	assert(!yandex_init(&c, "test-token", "http://remote.example"));
	assert(!yandex_init(&c, "test-token", "https://other.example"));
	assert(yandex_init(&c, "test-token", NULL));
	assert(yandex_account(&c) && !strcmp(c.uid, "4294967299"));
	assert(yandex_favorites(&c, 0, tracks, 2) == 2);
	assert(!strcmp(tracks[0].id, "9876543210") && !strcmp(tracks[0].title, "Музыка"));
	assert(tracks[0].duration_secs == 123 && tracks[0].available && !tracks[1].available);
	assert(yandex_favorites(&c, 99, tracks, 2) == 0);
	assert(yandex_favorites(&c, -1, tracks, 2) == -1);
	assert(yandex_track_url(&c, "9876543210", url, sizeof(url)));
	// Expected signature independently calculated with Python hashlib.
	assert(!strcmp(url, "https://cdn.example.org/get-mp3/9af466a025aac0f158edf4833d7d8d4b/123/abc/track.mp3"));
	manifest = "<host>cdn.example.org</host><path>/abc/track.mp3</path><ts>00065a9f1234abcd</ts><s>secret</s>";
	assert(yandex_track_url(&c, "12", url, sizeof(url)) && strstr(url, "/00065a9f1234abcd/abc/track.mp3"));
	manifest = "<host>cdn.example.org</host><path>/x</path><ts>bad?query</ts><s>secret</s>";
	assert(!yandex_track_url(&c, "12", url, sizeof(url)));
	assert(!yandex_track_url(&c, "12/../../account", url, sizeof(url)));
	manifest = "<host>cdn.example.org@evil.example</host><path>/x</path><ts>1</ts><s>s</s>";
	assert(!yandex_track_url(&c, "12", url, sizeof(url)));
	manifest = "<host>cdn.example.org</host><path>/x</path><ts>1</ts><s>s</s><s>duplicate</s>";
	assert(!yandex_track_url(&c, "12", url, sizeof(url)));
	manifest = "<host>cdn.example.org</host><path>/abc/track.mp3</path><ts>123</ts><s>secret</s>";
	assert(!yandex_track_url(&c, "12", url, 5) && !url[0]);
	manifest = "<host>cdn.example.org</host><path>/x</path><ts>1</ts>";
	assert(!yandex_track_url(&c, "12", url, sizeof(url)));
	variants = "{\"result\":[{\"codec\":\"mp3\",\"bitrateInKbps\":320,\"preview\":true,\"downloadInfoUrl\":\"https://cdn.example.org/info\"}]}";
	assert(!yandex_track_url(&c, "12", url, sizeof(url)) && strstr(c.error, "No full MP3"));
	for (int i = 1; i <= 2; i++) { mode = i; assert(!yandex_account(&c)); assert(!strstr(c.error, "test-token")); }
	mode = 0;
	variants = "{\"result\":[{\"codec\":\"mp3\",\"bitrateInKbps\":320,\"downloadInfoUrl\":\"https://cdn.example.org/info\"}]}";
	assert(!yandex_track_url(&c, "12", url, sizeof(url))); // unknown preview flag fails closed
	variants = "{\"result\":[{\"codec\":\"mp3\",\"bitrateInKbps\":320,\"preview\":false,\"downloadInfoUrl\":\"http://cdn.example.org/info\"}]}";
	assert(!yandex_track_url(&c, "12", url, sizeof(url)) && strstr(c.error, "Insecure"));
	for (int i = 401; i <= 429; i += (i == 401 ? 2 : 26)) {
		status = i; assert(!yandex_account(&c)); assert(!c.uid[0]);
	}
	yandex_clear(&c);
	for (size_t i = 0; i < sizeof(c); i++) assert(((unsigned char *)&c)[i] == 0);
	int before = calls;
	assert(!yandex_account(&c) && calls == before);
	puts("yandex: all self-checks passed");
}
