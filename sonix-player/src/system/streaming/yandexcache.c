#include "yandexcache.h"

#define CACHE_FN(name) yandexcache_##name
#define CACHE_ID long long
#define CACHE_ID_FMT "%lld"
#define CACHE_PARSE_ID strtoll
#define CACHE_LABEL "yandexcache"
#define CACHE_ART_DIR "yandex-art"
#define CACHE_DIR YANDEXCACHE_DIR
#define CACHE_MAX_BYTES YANDEXCACHE_MAX_BYTES
#define CACHE_PROTECTED_MAX YANDEXCACHE_PROTECTED_MAX
#define CACHE_CLEAR_EVERY YANDEXCACHE_CLEAR_EVERY

#define CACHE_ERR_ADDRESS "Yandex Music returned no audio URL"
#define CACHE_ERR_NETWORK "Cannot reach the audio server"

#include "trackcache.inc"
