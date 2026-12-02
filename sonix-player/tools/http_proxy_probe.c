// Exercise the real network/TLS code on a host; never prints session secrets.
#include "src/system/core/config.h"
#include "src/system/net/http.h"
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const char *tr(const char *key) { return key; }

static unsigned hash_bytes(unsigned h, const unsigned char *data, size_t n) {
	for (size_t i = 0; i < n; i++)
		h = (h ^ data[i]) * 16777619u;
	return h;
}

static void *wake_stream(void *arg) {
	usleep(100000);
	http_stream_wake(arg);
	return NULL;
}

typedef struct {
	const char *url;
	http_route_t route;
	size_t bytes;
	unsigned hash;
	bool ok;
} parallel_job_t;

static void *parallel_get(void *arg) {
	parallel_job_t *job = arg;
	char *body = NULL;
	job->ok = http_get_routed(job->url, job->route, &body, &job->bytes, 8 * 1024 * 1024, 3);
	if (job->ok)
		job->hash = hash_bytes(2166136261u, (unsigned char *)body, job->bytes);
	free(body);
	return NULL;
}

int main(int argc, char **argv) {
	if (argc != 5) {
		fprintf(stderr, "usage: http_proxy_probe CONFIG URL get|stream direct|tidal\n");
		return 2;
	}
	signal(SIGPIPE, SIG_IGN);
	if (!config_init(argv[1]))
		return 2;
	http_route_t route = strcmp(argv[4], "tidal") == 0 ? HTTP_ROUTE_TIDAL : HTTP_ROUTE_DIRECT;
	if (strcmp(argv[3], "parallel") == 0) {
		pthread_t threads[4];
		parallel_job_t jobs[4] = {0};
		for (int i = 0; i < 4; i++) {
			jobs[i].url = argv[2];
			jobs[i].route = route;
			if (pthread_create(&threads[i], NULL, parallel_get, &jobs[i]) != 0)
				return 2;
		}
		for (int i = 0; i < 4; i++)
			pthread_join(threads[i], NULL);
		for (int i = 0; i < 4; i++) {
			if (!jobs[i].ok || jobs[i].bytes != jobs[0].bytes || jobs[i].hash != jobs[0].hash)
				return 1;
		}
		printf("bytes=%zu hash=%08x threads=4\n", jobs[0].bytes, jobs[0].hash);
		return 0;
	}
	size_t bytes = 0;
	unsigned hash = 2166136261u;
	if ((strcmp(argv[3], "stream") == 0 || strcmp(argv[3], "cancel") == 0)) {
		http_stream_t stream;
		if (!http_stream_open_routed(&stream, argv[2], route, 3))
			goto failed;
		pthread_t wake;
		bool cancel = strcmp(argv[3], "cancel") == 0;
		if (cancel && pthread_create(&wake, NULL, wake_stream, &stream) != 0)
			return 2;
		char buffer[8192];
		int n = 0;
		while ((n = http_stream_read(&stream, buffer, sizeof(buffer))) > 0) {
			bytes += (size_t)n;
			hash = hash_bytes(hash, (const unsigned char *)buffer, (size_t)n);
			if (stream.content_length > 0 && bytes >= (size_t)stream.content_length)
				break;
			if (bytes > 8 * 1024 * 1024) {
				http_stream_close(&stream);
				return 2;
			}
		}
		if (cancel)
			pthread_join(wake, NULL);
		long expected = stream.content_length;
		http_stream_close(&stream);
		if (n < 0 || (expected > 0 && bytes != (size_t)expected))
			goto failed;
	} else {
		char *body = NULL;
		http_req_t req = {.route = route, .want_error_body = true};
		int status = 0;
		if (!http_request(argv[2], &req, &body, &bytes, 8 * 1024 * 1024, 3, &status))
			goto failed;
		hash = hash_bytes(hash, (const unsigned char *)body, bytes);
		free(body);
		printf("status=%d ", status);
	}
	printf("bytes=%zu hash=%08x\n", bytes, hash);
	return 0;
failed:
	fprintf(stderr, "request failed: %s\n", http_last_error() ? http_last_error() : "unknown");
	return 1;
}
