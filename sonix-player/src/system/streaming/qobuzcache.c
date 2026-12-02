#include "qobuzcache.h"

#define CACHE_FN(name) qobuzcache_##name
#define CACHE_ID long
#define CACHE_ID_FMT "%ld"
#define CACHE_PARSE_ID strtol
#define CACHE_LABEL "qobuzcache"
#define CACHE_ART_DIR "qobuz-art"
#define CACHE_DIR QOBUZCACHE_DIR
#define CACHE_MAX_BYTES QOBUZCACHE_MAX_BYTES
#define CACHE_PROTECTED_MAX QOBUZCACHE_PROTECTED_MAX
#define CACHE_CLEAR_EVERY QOBUZCACHE_CLEAR_EVERY

#define CACHE_ERR_ADDRESS "qobuz_no_track_address"
#define CACHE_ERR_NETWORK "qobuz_cannot_reach_qobuz"

#include "trackcache.inc"
