#include "yandexpage.h"
#include <pthread.h>
#include <errno.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/gui/nowplaying/player.h"
#include "src/system/streaming/yandex.h"
#include "src/system/streaming/yandexcache.h"
#include "src/system/streaming/yandexsession.h"
#include "src/system/streaming/streamturn.h"
#include "src/system/playback/device_state.h"
#include "src/system/playback/playlist.h"
#include "src/system/decode/growfile.h"
#include "src/system/device/system.h"
#include "src/system/net/wifitransfer.h"
#include "src/system/core/utils.h"
#include "src/system/core/lang.h"

#define HELD_MAX 200
#define MP3 "audio/mpeg"
lv_obj_t *yandex_screen;
static lv_obj_t *container;
static lv_timer_t *poll_timer;
static yandex_track_t listed[HELD_MAX], queued[HELD_MAX];
static int listed_count, queued_count, next_offset;
static bool more, busy, worker_ok, waiting, background;
static const char *host_root;
static long long failed_prefetch_id;
static uint32_t failed_prefetch_ms;
static char waiting_path[512];
static unsigned serial;
static unsigned wanted_serial; // protected by lock on the worker side

typedef enum { LIST, IMPORT, LOGOUT, START, FETCH } kind_t;
typedef struct job {
	kind_t kind;
	unsigned serial, revision;
	int offset, count, start;
	bool ok, prefetch;
	char root[512], path[512], error[192];
	yandex_track_t tracks[HELD_MAX];
} job_t;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static job_t *pending, *completed;
static void rebuild(void);

static job_t *new_job(kind_t kind) {
	job_t *job = calloc(1, sizeof(*job));
	if (!job) { gui_notify_popup("Out of memory"); return NULL; }
	job->kind = kind;
	#ifdef HOST_BUILD
	const char *root = host_root;
#else
	const char *root = storage_sd_root();
#endif
	snprintf(job->root, sizeof(job->root), "%s", root ? root : "");
	job->revision = playlist_revision();
	return job;
}

static void submit(job_t *job) {
	job->serial = ++serial;
	pthread_mutex_lock(&lock);
	wanted_serial = job->serial;
	free(pending); pending = job;
	pthread_cond_signal(&ready);
	pthread_mutex_unlock(&lock);
	busy = true;
	background = job->prefetch;
	if (poll_timer) { lv_timer_set_period(poll_timer, 250); lv_timer_resume(poll_timer); lv_timer_ready(poll_timer); }
}

static long long numeric_id(const char *text) {
	errno = 0; char *end;
	long long id = strtoll(text, &end, 10);
	return errno || *end || id <= 0 ? 0 : id;
}

static bool still_wanted(const job_t *job) {
	pthread_mutex_lock(&lock);
	bool wanted = job->serial == wanted_serial;
	pthread_mutex_unlock(&lock);
	return wanted;
}

static bool get_track(yandex_t *c, const job_t *job, const yandex_track_t *track, char *path, size_t size) {
	long long id = numeric_id(track->id);
	if (id <= 0) { snprintf(c->error, sizeof(c->error), "Invalid track ID"); return false; }
	if (yandexcache_has(id, MP3, path, size)) return true;
	char url[YANDEX_URL_MAX];
	if (!yandex_track_url(c, track->id, url, sizeof(url))) return false;
	if (!still_wanted(job)) { snprintf(c->error, sizeof(c->error), "Download cancelled"); return false; }
	if (!yandexcache_start(id, url, MP3, track->duration_secs, path, size)) {
		snprintf(c->error, sizeof(c->error), "%s", yandexcache_last_error()); return false;
	}
	return true;
}

// No LVGL or queue access on this thread. Ownership passes to the GUI through
// a one-slot mailbox, drained by the page timer even while another page is open.
static void *worker(void *unused) {
	(void)unused;
	thread_be_background("yandex worker");
	for (;;) {
		pthread_mutex_lock(&lock);
		while (!pending || completed) pthread_cond_wait(&ready, &lock);
		job_t *job = pending; pending = NULL;
		pthread_mutex_unlock(&lock);
		yandex_t c;
		bool session = yandexsession_load(&c);
		if (job->kind == IMPORT) job->ok = yandexsession_import(&c, job->root);
		else if (job->kind == LOGOUT) {
			while (yandexcache_downloading_id() > 0) usleep(10000);
			job->ok = yandexsession_logout();
			if (job->ok) yandexcache_clear();
			if (!job->ok) snprintf(c.error, sizeof(c.error), "Cannot remove Yandex Music session");
		} else if (!session) {
			snprintf(c.error, sizeof(c.error), "Import your Yandex Music token from the microSD card");
		} else if (job->kind == LIST) {
			job->count = yandex_favorites(&c, job->offset, job->tracks, YANDEX_PAGE_MAX);
			job->ok = job->count >= 0;
		} else {
			if (job->kind == START) {
				for (int i = 0; i < job->count; i++) {
					yandex_track_t *t = &job->tracks[i];
					yandexcache_write_sidecars(numeric_id(t->id), MP3, t->title, t->artist, t->album, NULL, 0, NULL);
				}
			}
			job->ok = get_track(&c, job, &job->tracks[job->kind == START ? job->start : 0], job->path, sizeof(job->path));
		}
		if ((job->kind == START || job->kind == FETCH) && !still_wanted(job)) yandexcache_abandon_all();
		if (!job->ok) snprintf(job->error, sizeof(job->error), "%s", c.error[0] ? c.error : "Yandex Music request failed");
		yandex_clear(&c);
		pthread_mutex_lock(&lock);
		completed = job;
		pthread_mutex_unlock(&lock);
	}
	return NULL;
}

static bool swipe(void) { return switcher_back_drag_active() || player_sheet_drag_active(); }

static void list_cb(lv_event_t *e) {
	if ((busy && !background) || swipe()) return;
	if (!gui_card_available()) { gui_notify_no_card(); return; }
	if (wifitransfer_get_enabled()) return;
	job_t *job = new_job(LIST);
	if (!job) return;
	job->offset = (int)(intptr_t)lv_event_get_user_data(e) ? next_offset : 0;
	submit(job); rebuild();
}

static void import_cb(lv_event_t *e) {
	(void)e;
	if ((busy && !background) || swipe()) return;
	if (!gui_card_available()) { gui_notify_no_card(); return; }
	if (wifitransfer_get_enabled()) { gui_notify_popup("Stop Wi-Fi transfer before streaming"); return; }
	job_t *job = new_job(IMPORT);
	if (job) { submit(job); rebuild(); }
}

static void logout_cb(lv_event_t *e) {
	(void)e;
	if ((busy && !background) || swipe()) return;
	device_state_t state; device_state_get(&state);
	if (yandexcache_owns(state.current_file)) { device_state_stop(); playlist_clear(); device_state_queue_changed(); }
	waiting = false;
	yandexcache_abandon_all();
	job_t *job = new_job(LOGOUT);
	if (job) { submit(job); rebuild(); }
}

static void track_cb(lv_event_t *e) {
	if ((busy && !background) || swipe()) return;
	if (!gui_card_available()) { gui_notify_no_card(); return; }
	if (wifitransfer_get_enabled()) { gui_notify_popup("Stop Wi-Fi transfer before streaming"); return; }
	int selected = (int)(intptr_t)lv_event_get_user_data(e);
	if (selected < 0 || selected >= listed_count || !listed[selected].available) return;
	job_t *job = new_job(START);
	if (!job) return;
	for (int i = 0; i < listed_count; i++) {
		if (!listed[i].available) continue;
		if (i == selected) job->start = job->count;
		job->tracks[job->count++] = listed[i];
	}
	device_state_stop(); waiting = false;
	streamturn_abandon_all();
	yandexcache_set_network_wanted(true);
	submit(job); rebuild();
}

static void rebuild(void) {
	lv_obj_clean(container);
	if (busy && !background) {
		settingsrow_action(container, "Loading…", NULL, NULL);
		return;
	}
	settingsrow_action(container, "Favorite tracks", list_cb, NULL);
	settingsrow_action(container, "Import token from microSD", import_cb, NULL);
	settingsrow_action(container, "Sign out", logout_cb, NULL);
	if (!listed_count) {
		settingsrow_action(container, "Token file: .local/yandex-token", NULL, NULL);
	}
	for (int i = 0; i < listed_count; i++) {
		char title[440];
		snprintf(title, sizeof(title), "%s — %s%s", listed[i].artist, listed[i].title,
			listed[i].available ? "" : " [unavailable]");
		lv_obj_t *row = settingsrow_action(container, title, track_cb, (void *)(intptr_t)i);
		settingsrow_name_lines(row, 2);
		if (!listed[i].available) lv_obj_add_state(row, LV_STATE_DISABLED);
	}
	if (more && listed_count < HELD_MAX) settingsrow_action(container, "Load more", list_cb, (void *)(intptr_t)1);
}

// Called on the GUI thread before every queue transition, including hardware
// next/prev and automatic completion. It stops first, then cancels downloads.
static bool prepare(const char *path) {
	if (!yandexcache_owns(path)) return true;
	if (poll_timer) lv_timer_resume(poll_timer);
	if (!worker_ok || !gui_card_available() || wifitransfer_get_enabled()) { device_state_stop(); return false; }
	long long id = yandexcache_track_id(path);
	if (yandexcache_has(id, MP3, NULL, 0) || growfile_is_growing(path)) return true;
	job_t *job = new_job(FETCH);
	if (!job) { device_state_stop(); return false; }
	for (int i = 0; i < queued_count; i++) {
		if (numeric_id(queued[i].id) == id) { job->tracks[0] = queued[i]; break; }
	}
	if (!job->tracks[0].id[0]) { free(job); device_state_stop(); gui_notify_popup("Reload favorite tracks to play this queue"); return false; }
	device_state_stop();
	streamturn_abandon_all();
	yandexcache_set_network_wanted(true);
	waiting = true;
	snprintf(waiting_path, sizeof(waiting_path), "%s", path);
	submit(job);
	gui_notify_popup("Downloading…");
	return false;
}

static void result(job_t *job) {
	if (job->serial != serial) return;
	busy = false; background = false;
	if ((job->kind == START || job->kind == FETCH) && (!gui_card_available() || wifitransfer_get_enabled())) { waiting = false; rebuild(); return; }
	if (job->kind == START && job->revision != playlist_revision()) { rebuild(); return; }
	if (!job->ok) {
		if (!job->prefetch) gui_notify_popup(job->error);
		else { failed_prefetch_id = numeric_id(job->tracks[0].id); failed_prefetch_ms = lv_tick_get(); }
		waiting = false;
	} else if (job->kind == LIST) {
		if (!job->offset) listed_count = 0;
		int count = job->count;
		if (count > HELD_MAX - listed_count) count = HELD_MAX - listed_count;
		memcpy(listed + listed_count, job->tracks, (size_t)count * sizeof(*listed));
		listed_count += count;
		next_offset = job->offset + YANDEX_PAGE_MAX;
		more = job->count == YANDEX_PAGE_MAX;
	} else if (job->kind == IMPORT) {
		listed_count = 0; more = false;
		gui_notify_popup("Yandex Music account connected");
	} else if (job->kind == LOGOUT) {
		listed_count = queued_count = 0; more = false;
		gui_notify_popup("Signed out of Yandex Music");
	} else if (job->kind == START) {
		static char paths[HELD_MAX][512]; static const char *ptrs[HELD_MAX];
		queued_count = job->count;
		memcpy(queued, job->tracks, (size_t)queued_count * sizeof(*queued));
		for (int i = 0; i < queued_count; i++) {
			yandexcache_path(numeric_id(queued[i].id), MP3, paths[i], sizeof(paths[i])); ptrs[i] = paths[i];
		}
		yandexcache_note_played(job->path);
		device_state_play_list(ptrs, queued_count, job->start);
		player_refresh_now_playing(); switch_screen(player_screen);
	} else if (waiting) {
		yandexcache_note_played(job->path);
		char path[512];
		if (playlist_current_path(path, sizeof(path)) && !strcmp(path, waiting_path) && !strcmp(path, job->path)) {
			waiting = false;
			device_state_play_queue_index(playlist_current_index());
			player_refresh_now_playing();
		}
	}
	if (job->kind != FETCH) rebuild();
}

static void page_poll(lv_timer_t *timer) {
	pthread_mutex_lock(&lock);
	job_t *job = completed; completed = NULL;
	pthread_cond_signal(&ready);
	pthread_mutex_unlock(&lock);
	if (job) { result(job); free(job); }
	device_state_t state; device_state_get(&state);
	bool ours = yandexcache_owns(state.current_file);
	char current[512];
	if (waiting && (!playlist_current_path(current, sizeof(current)) || strcmp(current, waiting_path))) waiting = false;
	yandexcache_set_network_wanted(busy || waiting || yandexcache_downloading_id() > 0);
	if (!busy && !waiting && !ours && yandexcache_downloading_id() == 0) {
		yandexcache_set_protected(NULL, 0);
		lv_timer_pause(timer);
		return;
	}
	lv_timer_set_period(timer, busy || waiting ? 250 : 1000);
	// Protect the loaded queue from cache sweeps, including previously played
	// tracks so prev/repeat/shuffle do not cause unnecessary re-downloads.
	static char paths[HELD_MAX][512]; static const char *ptrs[HELD_MAX];
	int protect = 0;
	for (int i = 0; i < queued_count && protect < YANDEXCACHE_PROTECTED_MAX; i++) {
		yandexcache_path(numeric_id(queued[i].id), MP3, paths[protect], sizeof(paths[0]));
		ptrs[protect] = paths[protect]; protect++;
	}
	yandexcache_set_protected(ptrs, protect);
	// Prefetch only once the playing track is complete. Never cancel a file
	// still being read. A cache miss at a transition uses prepare() instead.
	if (!busy && ours && state.status == AUDIO_STATUS_PLAYING && gui_card_available() && !wifitransfer_get_enabled() && yandexcache_downloading_id() == 0) {
		char next[512];
		if (playlist_peek_auto(next, sizeof(next)) && yandexcache_owns(next)) {
			long long id = yandexcache_track_id(next);
			if (!yandexcache_has(id, MP3, NULL, 0) && (id != failed_prefetch_id || lv_tick_get() - failed_prefetch_ms >= 15000)) {
				for (int i = 0; i < queued_count; i++) {
					if (numeric_id(queued[i].id) != id) continue;
					job_t *fetch = new_job(FETCH);
					if (fetch) { fetch->tracks[0] = queued[i]; fetch->prefetch = true; submit(fetch); }
					break;
				}
			}
		}
	}
}

void yandexpage_init(gui_config_t *cfg) {
	yandex_screen = lv_obj_create(NULL);
	container = settingsrow_page(yandex_screen, cfg, "Yandex Music");
	switcher_attach_back_gesture(yandex_screen);
	player_sheet_attach_drag(yandex_screen, true);
	host_root = cfg->sd_root_path;
	#ifdef HOST_BUILD
	const char *root = host_root;
#else
	const char *root = storage_sd_root();
#endif
	yandexcache_set_root(root);
	pthread_t thread;
	worker_ok = pthread_create(&thread, NULL, worker, NULL) == 0;
	if (worker_ok) pthread_detach(thread);
	device_state_add_prepare_cb(prepare);
	poll_timer = lv_timer_create(page_poll, 250, NULL);
	lv_timer_pause(poll_timer);
	rebuild();
	if (!worker_ok) lv_obj_add_state(container, LV_STATE_DISABLED);
}
