#include "yandex.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/system/core/json.h"
#include "src/system/core/md5.h"
#include "src/system/net/http.h"

#define API_BASE "https://api.music.yandex.net"
#define BODY_LIMIT (2 * 1024 * 1024)

static bool fail(yandex_t *c, const char *why) {
	snprintf(c->error, sizeof(c->error), "%s", why);
	return false;
}

static bool digits(const char *s) {
	if (!s || !*s) return false;
	for (; *s; s++) if (*s < '0' || *s > '9') return false;
	return true;
}

void yandex_clear(yandex_t *c) {
	volatile unsigned char *p = (volatile unsigned char *)c;
	for (size_t n = 0; n < sizeof(*c); n++) p[n] = 0;
}

bool yandex_init(yandex_t *c, const char *token, const char *base) {
	yandex_clear(c);
	if (!token || !*token || strlen(token) >= sizeof(c->token))
		return fail(c, "A Yandex Music OAuth token is required");
	for (const unsigned char *p = (const unsigned char *)token; *p; p++)
		if (*p <= 32 || *p >= 127) return fail(c, "Invalid OAuth token");
	if (!base) base = API_BASE;
	bool allowed = strcmp(base, API_BASE) == 0;
#ifdef HOST_BUILD
	// No configurable remote destination for account credentials.
	if (strncmp(base, "http://127.0.0.1:", 17) == 0 && digits(base + 17)) allowed = true;
#endif
	if (!allowed || strlen(base) >= sizeof(c->base)) return fail(c, "Unsupported API address");
	snprintf(c->base, sizeof(c->base), "%s", base);
	snprintf(c->token, sizeof(c->token), "%s", token);
	return true;
}

static bool api(yandex_t *c, const char *path, const char *form, char **body, json_doc_t *doc) {
	c->error[0] = 0;
	*body = NULL;
	if (!c->token[0]) return fail(c, "Sign in to Yandex Music first");
	char url[512], headers[1200];
	snprintf(url, sizeof(url), "%s%s", c->base, path);
	snprintf(headers, sizeof(headers), "Authorization: OAuth %s\r\n", c->token);
	http_req_t req = {.method = form ? "POST" : "GET", .body = form,
		.extra_headers = headers, .want_error_body = true, .allow_empty_body = true, .no_redirects = true};
	int status = 0;
	bool ok = http_request(url, &req, body, NULL, BODY_LIMIT, 15, &status);
	// Never echo a remote error body: it might contain account credentials.
	if (!ok || status != 200) {
		free(*body);
		*body = NULL;
		if (status == 401) return fail(c, "OAuth token expired or rejected; sign in again");
		if (status == 403) return fail(c, "Access denied; check subscription and track availability");
		if (status == 429) return fail(c, "Yandex Music rate limit; try again later");
		return fail(c, "Yandex Music request failed");
	}
	if (!json_parse(*body, doc)) {
		free(*body); *body = NULL;
		return fail(c, "Invalid Yandex Music JSON reply");
	}
	int root = json_root(doc);
	if (json_get(doc, root, "error") >= 0 || json_get(doc, root, "result") < 0) {
		json_free(doc); free(*body); *body = NULL;
		return fail(c, "Yandex Music returned an error or missing result");
	}
	return true;
}

static void done(char *body, json_doc_t *doc) { json_free(doc); free(body); }

// IDs can arrive as strings or numbers and must not pass through 32-bit long.
static bool read_id(const json_doc_t *doc, int tok, char *out, size_t size) {
	if (tok < 0) return false;
	const json_tok_t *t = &doc->toks[tok];
	size_t n = (size_t)(t->end - t->start);
	if ((t->type != JSON_STRING && t->type != JSON_NUMBER) || !n || n >= size) return false;
	memcpy(out, doc->text + t->start, n); out[n] = 0;
	return digits(out);
}

bool yandex_account(yandex_t *c) {
	c->uid[0] = c->name[0] = 0;
	char *body; json_doc_t doc;
	if (!api(c, "/account/status", NULL, &body, &doc)) return false;
	int account = json_path(&doc, json_root(&doc), "result.account");
	bool ok = read_id(&doc, json_get(&doc, account, "uid"), c->uid, sizeof(c->uid));
	json_obj_str(&doc, account, "displayName", c->name, sizeof(c->name));
	done(body, &doc);
	return ok ? true : fail(c, "Yandex Music account ID missing");
}

int yandex_favorites(yandex_t *c, int offset, yandex_track_t *out, int max) {
	if (!out || offset < 0 || max < 1 || max > YANDEX_PAGE_MAX) {
		fail(c, "Invalid favorites page"); return -1;
	}
	if (!c->uid[0] && !yandex_account(c)) return -1;
	char path[128], form[YANDEX_PAGE_MAX * 44 + 32] = "track-ids=";
	char ids[YANDEX_PAGE_MAX][40];
	snprintf(path, sizeof(path), "/users/%s/likes/tracks", c->uid);
	char *body; json_doc_t doc;
	if (!api(c, path, NULL, &body, &doc)) return -1;
	int arr = json_path(&doc, json_root(&doc), "result.library.tracks");
	if (arr < 0 || doc.toks[arr].type != JSON_ARRAY) {
		done(body, &doc); fail(c, "Invalid favorites list"); return -1;
	}
	int count = 0, total = json_len(&doc, arr);
	for (int i = offset; i < total && count < max; i++) {
		int item = json_at(&doc, arr, i);
		if (!read_id(&doc, json_get(&doc, item, "id"), ids[count], sizeof(ids[count]))) {
			done(body, &doc); fail(c, "Invalid favorite track ID"); return -1;
		}
		if (count) strcat(form, "%2C");
		strcat(form, ids[count++]);
	}
	done(body, &doc);
	if (!count) return 0;
	if (!api(c, "/tracks", form, &body, &doc)) return -1;
	arr = json_get(&doc, json_root(&doc), "result");
	if (doc.toks[arr].type != JSON_ARRAY) {
		done(body, &doc); fail(c, "Invalid track metadata"); return -1;
	}
	int copied = 0;
	// Preserve likes order even if metadata is returned in a different order.
	for (int i = 0; i < count; i++) {
		for (int j = 0; j < json_len(&doc, arr); j++) {
			int item = json_at(&doc, arr, j); char id[40];
			if (!read_id(&doc, json_get(&doc, item, "id"), id, sizeof(id)) || strcmp(id, ids[i])) continue;
			yandex_track_t *t = &out[copied++]; memset(t, 0, sizeof(*t));
			snprintf(t->id, sizeof(t->id), "%s", id);
			json_obj_str(&doc, item, "title", t->title, sizeof(t->title));
			json_str(&doc, json_path(&doc, item, "artists.0.name"), t->artist, sizeof(t->artist));
			json_str(&doc, json_path(&doc, item, "albums.0.title"), t->album, sizeof(t->album));
			long long ms = json_obj_llong(&doc, item, "durationMs", 0);
			t->duration_secs = ms > 0 && ms / 1000 <= 2147483647 ? (int)(ms / 1000) : 0;
			t->available = json_obj_bool(&doc, item, "available", false);
			break;
		}
	}
	done(body, &doc);
	return copied;
}

// The legacy download manifest contains four flat scalar XML fields. Reject
// entities/markup rather than interpret arbitrary XML supplied by the network.
static bool xml_field(const char *xml, const char *key, char *out, size_t size) {
	char open[32], close[32];
	snprintf(open, sizeof(open), "<%s>", key);
	snprintf(close, sizeof(close), "</%s>", key);
	const char *p = strstr(xml, open);
	if (!p) return false;
	p += strlen(open);
	const char *end = strstr(p, close);
	if (!end || end == p || (size_t)(end - p) >= size || strstr(end + strlen(close), open)) return false;
	for (const char *s = p; s < end; s++)
		if ((unsigned char)*s <= 32 || *s == '<' || *s == '&' || *s == '"' || *s == '\\') return false;
	memcpy(out, p, (size_t)(end - p)); out[end - p] = 0;
	return true;
}

bool yandex_track_url(yandex_t *c, const char *id, char *out, size_t size) {
	if (!out || !size) return fail(c, "Missing URL buffer");
	out[0] = 0;
	if (!digits(id) || strlen(id) >= 40) return fail(c, "Invalid track ID");
	char path[100], manifest[YANDEX_URL_MAX] = "";
	snprintf(path, sizeof(path), "/tracks/%s/download-info", id);
	char *body; json_doc_t doc;
	if (!api(c, path, NULL, &body, &doc)) return false;
	int arr = json_get(&doc, json_root(&doc), "result"), best = 0;
	for (int i = 0; i < json_len(&doc, arr); i++) {
		int item = json_at(&doc, arr, i); char codec[32];
		json_obj_str(&doc, item, "codec", codec, sizeof(codec));
		int bitrate = (int)json_obj_long(&doc, item, "bitrateInKbps", 0);
		if (strcmp(codec, "mp3") || bitrate <= best || bitrate > 320 ||
			json_obj_bool(&doc, item, "preview", true)) continue;
		if (json_obj_str(&doc, item, "downloadInfoUrl", manifest, sizeof(manifest))) best = bitrate;
	}
	done(body, &doc);
	if (!best) return fail(c, "No full MP3 available; check subscription or track restrictions");
	if (strncmp(manifest, "https://", 8)) return fail(c, "Insecure download manifest rejected");
	// No OAuth header on CDN requests, including their redirects.
	if (!http_get(manifest, &body, NULL, 16384, 15)) return fail(c, "Download manifest request failed");
	char host[256], file[1024], ts[40], salt[256];
	bool ok = xml_field(body, "host", host, sizeof(host)) && xml_field(body, "path", file, sizeof(file)) &&
		xml_field(body, "ts", ts, sizeof(ts)) && xml_field(body, "s", salt, sizeof(salt));
	free(body);
	if (!ok || file[0] != '/') return fail(c, "Invalid download manifest");
	// The CDN timestamp is hexadecimal (currently 16 characters), not a
	// decimal Unix timestamp. Preserve it exactly in the signed URL.
	for (const char *p = ts; *p; p++)
		if (!isxdigit((unsigned char)*p)) return fail(c, "Invalid audio timestamp");
	for (const char *p = host; *p; p++)
		if (!isalnum((unsigned char)*p) && *p != '.' && *p != '-') return fail(c, "Invalid audio host");
	char input[1400], sign[MD5_HEX_LEN];
	snprintf(input, sizeof(input), "XGRlBW9FXlekgbPrRHuSiA%s%s", file + 1, salt);
	md5_hex(input, strlen(input), sign);
	int n = snprintf(out, size, "https://%s/get-mp3/%s/%s%s", host, sign, ts, file);
	if (n < 0 || (size_t)n >= size) { out[0] = 0; return fail(c, "Audio URL too long"); }
	return true;
}
