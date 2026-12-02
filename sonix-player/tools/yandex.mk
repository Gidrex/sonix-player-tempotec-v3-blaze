# Standalone host build: deliberately independent of LVGL and the MIPS SDK.
# Run from sonix-player: make -f tools/yandex.mk test
CC ?= cc
OUT ?= build_test/yandex
CFLAGS ?= -O2 -g
WARN = -Wall -Wextra -Werror
API = src/system/streaming/yandex.c src/system/core/json.c src/system/core/md5.c
NET = src/system/net/http.c src/system/net/tls.c src/system/core/config.c
HEADERS = src/system/streaming/yandex.h src/system/net/http.h src/system/net/tls.h \
          src/system/core/json.h src/system/core/md5.h src/system/core/config.h

.PHONY: all test
all: $(OUT)/yandex_probe

$(OUT):
	mkdir -p $@

$(OUT)/yandex_probe: tools/yandex_probe.c $(API) $(NET) $(HEADERS) | $(OUT)
	$(CC) $(CFLAGS) $(WARN) -std=gnu11 -DHOST_BUILD -I. tools/yandex_probe.c $(API) $(NET) -lpthread -ldl -o $@

$(OUT)/yandex_selftest: tools/yandex_selftest.c $(API) $(HEADERS) | $(OUT)
	$(CC) $(CFLAGS) $(WARN) -std=gnu11 -DHOST_BUILD -I. tools/yandex_selftest.c $(API) -o $@

test: $(OUT)/yandex_selftest $(OUT)/yandex_probe
	$(OUT)/yandex_selftest
	python3 tools/yandex_integration_test.py $(OUT)/yandex_probe

CACHE = src/system/streaming/yandexcache.c src/system/streaming/qobuzcache.c \
        src/system/streaming/streamturn.c src/system/decode/growfile.c
$(OUT)/yandexcache_selftest: tools/yandexcache_selftest.c $(CACHE) src/system/streaming/trackcache.inc | $(OUT)
	$(CC) $(CFLAGS) $(WARN) -std=gnu11 -DHOST_BUILD -I. tools/yandexcache_selftest.c $(CACHE) -lpthread -o $@

test: cache-test
.PHONY: cache-test
cache-test: $(OUT)/yandexcache_selftest
	mkdir -p $(OUT)/card
	$(OUT)/yandexcache_selftest $(OUT)/card

$(OUT)/yandexsession_selftest: tools/yandexsession_selftest.c src/system/streaming/yandexsession.c src/system/core/config.c | $(OUT)
	$(CC) $(CFLAGS) $(WARN) -std=gnu11 -DHOST_BUILD -I. $^ -o $@

test: session-test
.PHONY: session-test
session-test: $(OUT)/yandexsession_selftest
	mkdir -p $(OUT)/session
	$(OUT)/yandexsession_selftest $(OUT)/session
