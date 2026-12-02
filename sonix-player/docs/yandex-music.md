# Yandex Music

The Streaming menu now includes Yandex Music. The first version plays favorite
tracks in MP3 up to 320 kbps. It loads 50 tracks at a time, with up to 200 held
in the page. Unavailable tracks stay visible and are skipped when building the
queue. Tapping a track queues the loaded playable favorites; the normal next,
previous, repeat and shuffle controls apply.

## Sign in on the player

1. Save your Yandex Music OAuth token in `.local/yandex-token` on the microSD.
2. Open Streaming → Yandex Music → Import token from microSD.
3. After successful verification the player stores the token beside its
   settings as `/usr/data/yandex_session.token`, with mode 0600, and removes
   the card copy. Open Favorite tracks to load your collection.
4. Sign out removes the saved token and the Yandex cache and stops Yandex
   playback. Replacing the token requires importing a new card file.

Tracks start once enough audio is buffered, with the remaining bytes arriving
in the background. The next track is prefetched after the current download
finishes. Cache misses during a queue transition load on a worker and resume
only if that entry is still selected. The Yandex cache is separate from other
services, uses their shared download turn, and holds Wi-Fi awake while needed.
Its files are transient and are excluded from saved queues and remembered
playback. Titles and artists come from API metadata sidecars.

No application credentials or user tokens are shipped. Authentication uses
the account OAuth token. Tokens and signed audio URLs are never logged by the
client. API requests forbid redirects, and CDN requests carry no OAuth header.
The device accepts only the production HTTPS API; host builds additionally
accept a loopback HTTP server for tests with synthetic tokens.

## Local checks and build

From `sonix-player/`, with GCC/Clang, Python 3 and the system OpenSSL runtime:

```sh
make -f tools/yandex.mk test
make -f tools/yandex.mk all
```

This path requires neither LVGL nor SDL nor the MIPS SDK. The normal `make test`
also invokes these checks. Cache tests cover progressive reads, cancellation,
truncated downloads, and isolation from Qobuz. Session tests cover private
persistence, long tokens, verified import, rejected import and logout. Unit
tests also cover Unicode, IDs beyond 32 bits,
favorites order, bad JSON, API errors, unavailable tracks, preview rejection,
malformed manifests, insecure URLs, token validation and clearing. Integration
tests use a loopback HTTP server with synthetic credentials and the actual
firmware HTTP implementation, including refusal to forward tokens on redirects.
The test runner must be allowed to create loopback sockets.

Optional sanitizer check (disable leak detection only if the host's sandbox
uses ptrace, which LeakSanitizer cannot operate under):

```sh
make -f tools/yandex.mk OUT=build_test/yandex-asan \
  CFLAGS='-O1 -g -fsanitize=address,undefined' test
```

## Check with a real account

Use an account with an active subscription allowing full track playback.
An application API key is not needed: it needs the account's
OAuth token. Obtain it via the community-maintained authorization tool at
https://ym-token.marshal.dev/ or the device authorization flow documented at
https://github.com/MarshalX/yandex-music-api . This is an unofficial integration.
Keep the token private; do not paste it into chat, commit it, or put it in a
command-line argument.

Save the token outside the repository. This command prompts without echoing
it and creates a new file accessible only to its owner:

```sh
python3 - <<'PY'
import getpass
import os
path = '/tmp/sonix-yandex-token'
token = getpass.getpass('Yandex Music OAuth token: ').strip()
fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
with os.fdopen(fd, 'w') as stream:
    stream.write(token + '\n')
print(path)
PY
```

Run from `sonix-player/` (output contains track IDs and titles):

```sh
build_test/yandex/yandex_probe /tmp/sonix-yandex-token
build_test/yandex/yandex_probe /tmp/sonix-yandex-token TRACK_ID /tmp/yandex-track.mp3
ffplay -nodisp -autoexit /tmp/yandex-track.mp3
```

Do not set `SONIX_YANDEX_TEST_BASE` for a real account. That variable is solely
for local tests using synthetic tokens.

A live check on 2026-12-02 verified account access, favorites, and a complete
320 kbps stereo MP3 download using the firmware HTTP/TLS client. FFmpeg decoded
the entire downloaded file without errors. This exposed and fixed a manifest
assumption: the CDN timestamp is hexadecimal, not decimal; a regression test
covers it. The native 320×480 simulator also verified token import, saved-session
reuse, favorite listing, playback through the Sonix decoder, next/previous,
next-track prefetch, loading a missing queue entry on demand, and logout.
Logout removed the stored session and cached audio in the isolated simulator
profile. Simulator screenshots were inspected at the native panel size. The complete host application builds, `make test` passes, and the
standalone API/cache/session checks pass with AddressSanitizer and UBSan.

A progressive-read test exposed a shared reader race: if the writer finished
between a short read and waiting for more data, the final chunk could be lost.
The reader now retries disk after the writer finishes; a deterministic test
covers that case for all streaming caches.

The player labels Yandex Music as the track source. Favorite/playlist edits
are left to the Yandex Music app; transient cache paths are not added to local
favorites or local playlists. There is no fallback to previews. Album artwork,
search, playlists, My Wave, lossless/encrypted delivery and automatic OAuth
refresh are not implemented yet. A Blaze firmware image was built locally; the
binary and its build report are kept outside this source repository. The
physical player still needs validation; the simulator cannot verify the DAC,
buttons, Wi-Fi driver or audio output.

Protocol references (consulted 2026-12-02): the independent client at
https://github.com/MarshalX/yandex-music-api , specifically its
`yandex_music/_client/tracks.py`, `_client/likes.py`, `_client/_batch.py`, and
`download_info.py`. These describe an undocumented service API which can change.

To build the simulator at the Blaze panel size (needs LVGL/SDL2 and CairoSVG):

```sh
make host PANEL_WIDTH=320
SONIX_PANEL=320x480 SONIX_SD_ROOT=/path/to/test-card \
  SONIX_CONFIG=/path/to/test-config.ini ./sonix_player_host
```
