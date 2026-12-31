#include <pebble.h>
#include "message_keys.h"
#include "messaging.h"
#include "windows/player.h"
#include "app_auto_close.h"
#include "util.h"

// Forward declarations
static void inbox_received_callback(DictionaryIterator *iterator, void *context);
static void inbox_dropped_callback(AppMessageResult reason, void *context);
static void outbox_failed_callback(DictionaryIterator *iterator, AppMessageResult reason, void *context);
static void outbox_sent_callback(DictionaryIterator *iterator, void *context);

static PlayerStateCallback s_player_callback = NULL;
static SearchResultsCallback s_results_callback = NULL;
static OutputsCallback s_outputs_callback = NULL;
static FavoritesCallback s_favorites_callback = NULL;
static QueueCallback s_queue_callback = NULL;
#if !defined(PBL_PLATFORM_APLITE)
static ArtistAlbumsCallback s_artist_albums_callback = NULL;
#endif

// Cached player state (helps avoid race where JS replies while UI not yet registered)
static bool s_have_cached_player = false;
static PlayerState s_cached_state = PLAYER_STATE_STOPPED;
static char s_cached_track[MAX_STRING_LENGTH] = {0};
static char s_cached_artist[MAX_STRING_LENGTH] = {0};
static char s_cached_album[MAX_STRING_LENGTH] = {0};
static int s_cached_volume = 50;
static int8_t s_cached_shuffle = -1;  // -1 = not known yet
static int8_t s_cached_repeat = -1;
// Vibration setting received from phone (1=default,2=strong,3=off)
static int s_vibration_level = VIBRATION_DEFAULT;

// ── Outgoing command queue ───────────────────────────────────────────────────
// AppMessage has a single outbox; app_message_outbox_begin() fails while a
// message is in flight. Commands wait here and go out one at a time.

#define SEND_QUEUE_LENGTH  8
#define SEND_MAX_ATTEMPTS  3
#define SEND_RETRY_MS      300
#define NO_TYPE            0xFF

typedef struct {
  uint8_t cmd;
  uint8_t type;       // ContentType, or NO_TYPE
  uint8_t str_key;    // key for str (ignored when str is NULL)
  uint8_t value_key;  // key for value, or 0 for none
  int32_t value;
  char   *str;        // heap copy, owned by the queue
} PendingCommand;

static PendingCommand s_send_queue[SEND_QUEUE_LENGTH];
static int s_send_count = 0;
static int s_send_attempts = 0;
static bool s_send_in_flight = false;  // s_send_queue[0] is in the outbox
static AppTimer *s_send_timer = NULL;
static bool s_updates_requested = false;

// iOS suspends the phone app while the phone is locked, which stops its socket
// and timers. Only a Bluetooth message wakes it, so the watch sends a small one
// regularly for as long as it wants player updates.
#define CHECK_PLAYING_MS   5000
#define CHECK_IDLE_MS      15000
static AppTimer *s_check_timer = NULL;

void message_init(void) {
  app_message_register_inbox_received(inbox_received_callback);
  app_message_register_inbox_dropped(inbox_dropped_callback);
  app_message_register_outbox_failed(outbox_failed_callback);
  app_message_register_outbox_sent(outbox_sent_callback);
  if (persist_exists(PERSIST_KEY_VIBRATION)) {
    s_vibration_level = persist_read_int(PERSIST_KEY_VIBRATION);
  }
  app_message_open(PLATFORM_INBOX_SIZE, PLATFORM_OUTBOX_SIZE);
}

void message_deinit(void) {
  app_message_deregister_callbacks();
}

void message_set_player_callback(PlayerStateCallback callback) {
  s_player_callback = callback;
}

void message_clear_player_callback(PlayerStateCallback callback) {
  if (s_player_callback == callback) s_player_callback = NULL;
}

void message_set_results_callback(SearchResultsCallback callback) {
  s_results_callback = callback;
}

void message_set_outputs_callback(OutputsCallback callback) {
  s_outputs_callback = callback;
}

void message_set_favorites_callback(FavoritesCallback callback) {
  s_favorites_callback = callback;
}

void message_set_queue_callback(QueueCallback callback) {
  s_queue_callback = callback;
}

#if !defined(PBL_PLATFORM_APLITE)
void message_set_artist_albums_callback(ArtistAlbumsCallback callback) {
  s_artist_albums_callback = callback;
}
#endif

static void send_queue_remove(int index) {
  if (index == 0) s_send_attempts = 0;
  free(s_send_queue[index].str);
  s_send_count--;
  memmove(&s_send_queue[index], &s_send_queue[index + 1],
          (s_send_count - index) * sizeof(PendingCommand));
}

static void send_queue_pump(void);

static void send_timer_callback(void *data) {
  s_send_timer = NULL;
  send_queue_pump();
}

static void send_queue_pump(void) {
  if (s_send_in_flight || s_send_timer || s_send_count == 0) return;

  PendingCommand *p = &s_send_queue[0];
  DictionaryIterator *out;
  if (app_message_outbox_begin(&out) == APP_MSG_OK) {
    dict_write_uint8(out, KEY_CMD, p->cmd);
    if (p->type != NO_TYPE) dict_write_uint8(out, KEY_TYPE, p->type);
    if (p->str) dict_write_cstring(out, p->str_key, p->str);
    if (p->value_key) dict_write_int32(out, p->value_key, p->value);
    if (app_message_outbox_send() == APP_MSG_OK) {
      s_send_in_flight = true;
      return;
    }
  }
  // Outbox unavailable: count it as an attempt so a dead link can't loop forever
  if (++s_send_attempts >= SEND_MAX_ATTEMPTS) {
    send_queue_remove(0);
  }
  s_send_timer = app_timer_register(SEND_RETRY_MS, send_timer_callback, NULL);
}

// True if a queued command `a` is made obsolete by a newer command `b`.
static bool command_supersedes(const PendingCommand *a, uint8_t b, const char *b_str) {
  switch (b) {
    case CMD_GET_PLAYER_STATE:
    case CMD_STOP_UPDATES:
      return a->cmd == CMD_GET_PLAYER_STATE || a->cmd == CMD_STOP_UPDATES;
    case CMD_SET_VOLUME:
    case CMD_SET_SHUFFLE:
    case CMD_SET_REPEAT:
    case CMD_GET_OUTPUTS:
    case CMD_GET_QUEUE:
    case CMD_GET_FAVORITES:
    case CMD_GET_ARTIST_ALBUMS:
      return a->cmd == b;
    case CMD_SET_OUTPUT_VOLUME:
      return a->cmd == b && a->str && b_str && strcmp(a->str, b_str) == 0;
    default:
      return false;
  }
}

static void send_queue_add(uint8_t cmd, uint8_t type, uint8_t str_key, const char *str,
                           uint8_t value_key, int32_t value) {
  for (int i = s_send_count - 1; i >= (s_send_in_flight ? 1 : 0); i--) {
    if (command_supersedes(&s_send_queue[i], cmd, str)) send_queue_remove(i);
  }
  if (s_send_count >= SEND_QUEUE_LENGTH) {
    APP_LOG(APP_LOG_LEVEL_WARNING, "Send queue full, dropped command %d", cmd);
    return;
  }
  char *copy = NULL;
  if (str) {
    copy = string_copy(str);
    if (!copy) return;
  }
  s_send_queue[s_send_count++] = (PendingCommand){
    .cmd = cmd, .type = type, .str_key = str_key,
    .value_key = value_key, .value = value, .str = copy
  };
  send_queue_pump();
}

static void check_timer_callback(void *data);

static void schedule_check(void) {
  if (s_check_timer) {
    app_timer_cancel(s_check_timer);
    s_check_timer = NULL;
  }
  if (!s_updates_requested) return;
  s_check_timer = app_timer_register(
      s_cached_state == PLAYER_STATE_PLAYING ? CHECK_PLAYING_MS : CHECK_IDLE_MS,
      check_timer_callback, NULL);
}

static void check_timer_callback(void *data) {
  s_check_timer = NULL;
  // A waiting command wakes the phone just as well
  if (s_send_count == 0 && connection_service_peek_pebble_app_connection()) {
    message_send_command(CMD_CHECK_UPDATES);
  }
  schedule_check();
}

void message_send_command(CommandType cmd) {
  if (cmd == CMD_GET_PLAYER_STATE) {
    s_updates_requested = true;
    schedule_check();
  }
  send_queue_add(cmd, NO_TYPE, 0, NULL, 0, 0);
}

void message_stop_player_updates(void) {
  if (!s_updates_requested) return;
  s_updates_requested = false;
  schedule_check();
  message_send_command(CMD_STOP_UPDATES);
}

void message_send_search(ContentType type, const char *query) {
  send_queue_add(CMD_SEARCH, type, KEY_QUERY, query, 0, 0);
}

void message_send_random(ContentType type) {
  send_queue_add(CMD_RANDOM, type, 0, NULL, 0, 0);
}

void message_send_add_to_queue(const char *uri, ContentType type, QueueMode mode) {
  send_queue_add(CMD_ADD_TO_QUEUE, type, KEY_URI, uri, KEY_QUEUE_MODE, mode);
}

void message_send_set_volume(int volume) {
  send_queue_add(CMD_SET_VOLUME, NO_TYPE, 0, NULL, KEY_VOLUME, volume);
}

void message_send_set_output_exclusive(const char *output_id) {
  send_queue_add(CMD_SET_OUTPUT_EXCLUSIVE, NO_TYPE, KEY_OUTPUT_ID, output_id, 0, 0);
}

void message_send_toggle_output(const char *output_id) {
  send_queue_add(CMD_TOGGLE_OUTPUT, NO_TYPE, KEY_OUTPUT_ID, output_id, 0, 0);
}

void message_send_set_output_volume(const char *output_id, int volume) {
  send_queue_add(CMD_SET_OUTPUT_VOLUME, NO_TYPE, KEY_OUTPUT_ID, output_id, KEY_VOLUME, volume);
}

void message_send_get_favorites(void) {
  message_send_command(CMD_GET_FAVORITES);
}

#if !defined(PBL_PLATFORM_APLITE)
void message_send_get_artist_albums(const char *artist_uri) {
  send_queue_add(CMD_GET_ARTIST_ALBUMS, NO_TYPE, KEY_URI, artist_uri,
                 KEY_RESULT_COUNT, MAX_ARTIST_ALBUMS);
}
#endif

// The new setting shows right away; the phone corrects it if OwnTone refuses.
void message_send_set_shuffle(bool on) {
  s_cached_shuffle = on;
  send_queue_add(CMD_SET_SHUFFLE, NO_TYPE, 0, NULL, KEY_PLAYER_SHUFFLE, on);
}

void message_send_set_repeat(RepeatMode mode) {
  s_cached_repeat = mode;
  send_queue_add(CMD_SET_REPEAT, NO_TYPE, 0, NULL, KEY_PLAYER_REPEAT, mode);
}

void message_send_play_queue_item(int item_id) {
  send_queue_add(CMD_PLAY_QUEUE_ITEM, NO_TYPE, 0, NULL, KEY_QUEUE_ITEM_ID, item_id);
}

// String value of a key, pointing into the message. NULL if missing.
static char *read_string(DictionaryIterator *iterator, uint32_t key) {
  Tuple *t = dict_find(iterator, key);
  return t && t->type == TUPLE_CSTRING ? t->value->cstring : NULL;
}

// Integer value of a key, 0 if missing. The phone sends some numbers as text.
static int read_int(DictionaryIterator *iterator, uint32_t key) {
  Tuple *t = dict_find(iterator, key);
  if (!t) return 0;
  if (t->type == TUPLE_CSTRING) return atoi(t->value->cstring);
  if (t->length == 1) return t->type == TUPLE_INT ? t->value->int8 : t->value->uint8;
  if (t->length == 2) return t->type == TUPLE_INT ? t->value->int16 : t->value->uint16;
  return t->value->int32;
}

// Number of items in a list, limited to max. -1 if the message has no such list.
static int read_count(DictionaryIterator *iterator, uint32_t key, int max) {
  if (!dict_find(iterator, key)) return -1;
  int count = read_int(iterator, key);
  return count < 0 ? 0 : (count > max ? max : count);
}

static void inbox_received_callback(DictionaryIterator *iterator, void *context) {
  Tuple *t;
  
  // Check for player state update
  t = dict_find(iterator, KEY_PLAYER_STATE);
  if (t) {
    PlayerState state = (PlayerState)t->value->uint8;
    const char *track = "";
    const char *artist = "";
    const char *album = "";
    int volume = 50;

    Tuple *track_t = dict_find(iterator, KEY_PLAYER_TRACK);
    if (track_t) track = track_t->value->cstring;

    Tuple *artist_t = dict_find(iterator, KEY_PLAYER_ARTIST);
    if (artist_t) artist = artist_t->value->cstring;

    Tuple *album_t = dict_find(iterator, KEY_PLAYER_ALBUM);
    if (album_t) album = album_t->value->cstring;

    Tuple *vol_t = dict_find(iterator, KEY_PLAYER_VOLUME);
    if (vol_t) volume = vol_t->value->uint8;

    // Cache the latest player state so UI can pick it up after a race
    bool state_changed = (state != s_cached_state);
    s_cached_state = state;
    if (state_changed) schedule_check();  // the interval depends on it
    strncpy(s_cached_track, track, sizeof(s_cached_track)-1);
    s_cached_track[sizeof(s_cached_track)-1] = '\0';
    strncpy(s_cached_artist, artist, sizeof(s_cached_artist)-1);
    s_cached_artist[sizeof(s_cached_artist)-1] = '\0';
    strncpy(s_cached_album, album, sizeof(s_cached_album)-1);
    s_cached_album[sizeof(s_cached_album)-1] = '\0';
    s_cached_volume = volume;
    if (dict_find(iterator, KEY_PLAYER_SHUFFLE)) {
      s_cached_shuffle = read_int(iterator, KEY_PLAYER_SHUFFLE);
      s_cached_repeat = read_int(iterator, KEY_PLAYER_REPEAT);
    }
    s_have_cached_player = true;

    

    // Deliver to registered callback if any. Use our cached copies so the
    // TextLayer doesn't end up referencing the transient AppMessage buffer
    // (which becomes invalid after this callback returns).
    if (s_player_callback) {
      s_player_callback(state, s_cached_track, s_cached_artist, s_cached_album, volume);
    }
  }
  
  // Lists. The strings point into the message, so callbacks copy what they keep.
  static char *text1[MAX_FAVORITES];
#if defined(PBL_PLATFORM_APLITE)
  static char *text2[MAX_RESULTS];
#else
  static char *text2[MAX_ARTIST_ALBUMS];
#endif
  static char *text3[MAX_RESULTS];
  static int numbers[MAX_FAVORITES];

  // Check for search/random results
  int count = read_count(iterator, KEY_RESULT_COUNT, MAX_RESULTS);
  if (count >= 0 && s_results_callback) {
    for (int i = 0; i < count; i++) {
      text1[i] = read_string(iterator, KEY_RESULT_TITLE_BASE + i);
      text2[i] = read_string(iterator, KEY_RESULT_URI_BASE + i);
      text3[i] = read_string(iterator, KEY_RESULT_ARTIST_BASE + i);
    }
    s_results_callback(count, text1, text3, text2);
  }

#if !defined(PBL_PLATFORM_APLITE)
  // Check for an artist's albums
  count = read_count(iterator, KEY_ARTIST_ALBUM_COUNT, MAX_ARTIST_ALBUMS);
  if (count >= 0 && s_artist_albums_callback) {
    for (int i = 0; i < count; i++) {
      text1[i] = read_string(iterator, KEY_ARTIST_ALBUM_NAME_BASE + i);
      text2[i] = read_string(iterator, KEY_ARTIST_ALBUM_URI_BASE + i);
    }
    s_artist_albums_callback(read_string(iterator, KEY_URI), count, text1, text2);
  }
#endif

  // Check for outputs list
  count = read_count(iterator, KEY_OUTPUT_COUNT, MAX_OUTPUTS);
  if (count >= 0 && s_outputs_callback) {
    static bool enabled[MAX_OUTPUTS];
    for (int i = 0; i < count; i++) {
      text1[i] = read_string(iterator, KEY_OUTPUT_NAME_BASE + i);
      text2[i] = read_string(iterator, KEY_OUTPUT_ID_BASE + i);
      numbers[i] = read_int(iterator, KEY_OUTPUT_VOLUME_BASE + i);
      enabled[i] = read_int(iterator, KEY_OUTPUT_ENABLED_BASE + i) != 0;
    }
    s_outputs_callback(count, text1, text2, numbers, enabled);
  }

  // Check for favorites list
  count = read_count(iterator, KEY_FAVORITE_COUNT, MAX_FAVORITES);
  if (count >= 0 && s_favorites_callback) {
    for (int i = 0; i < count; i++) {
      text1[i] = read_string(iterator, favorite_name_key(i));
      numbers[i] = read_int(iterator, favorite_type_key(i));
    }
    s_favorites_callback(count, text1, numbers);
  }

  // Check for queue list
  count = read_count(iterator, KEY_QUEUE_COUNT, MAX_QUEUE_ITEMS);
  if (count >= 0 && s_queue_callback) {
    static char *artists[MAX_QUEUE_ITEMS];
    for (int i = 0; i < count; i++) {
      text1[i] = read_string(iterator, KEY_QUEUE_TITLE_BASE + i);
      artists[i] = read_string(iterator, KEY_QUEUE_ARTIST_BASE + i);
      numbers[i] = read_int(iterator, KEY_QUEUE_ITEM_ID_BASE + i);
    }
    s_queue_callback(count, text1, artists, numbers, read_int(iterator, KEY_QUEUE_SELECTED));
  }

  // Check for player auto-close timeout setting
  t = dict_find(iterator, KEY_PLAYER_AUTO_CLOSE_TIMEOUT);
  if (t) {
    player_set_auto_close_timeout(t->value->int32);
  }

  // Check for app auto-close timeout setting
  t = dict_find(iterator, KEY_APP_AUTO_CLOSE_TIMEOUT);
  if (t) {
    app_auto_close_set_timeout(t->value->int32);
  }

  // Check for vibration setting
  t = dict_find(iterator, KEY_VIBRATION);
  if (t && t->value->uint8 != s_vibration_level) {
    s_vibration_level = t->value->uint8;
    persist_write_int(PERSIST_KEY_VIBRATION, s_vibration_level);
  }
}

static void inbox_dropped_callback(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "Message dropped: %d", (int)reason);
}

// Commands that must not run twice. After a timeout the phone may already have
// handled the message, so these are dropped instead of resent. Checks are
// dropped too, since another one follows shortly.
static bool command_is_repeatable(uint8_t cmd) {
  return cmd != CMD_PLAY_PAUSE && cmd != CMD_NEXT && cmd != CMD_PREVIOUS &&
         cmd != CMD_TOGGLE_OUTPUT && cmd != CMD_ADD_TO_QUEUE &&
         cmd != CMD_CHECK_UPDATES;
}

static void outbox_failed_callback(DictionaryIterator *iterator, AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "Outbox send failed: %d", (int)reason);
  if (!s_send_in_flight) return;
  s_send_in_flight = false;
  bool may_have_arrived = (reason == APP_MSG_SEND_TIMEOUT);
  if (++s_send_attempts >= SEND_MAX_ATTEMPTS ||
      (may_have_arrived && !command_is_repeatable(s_send_queue[0].cmd))) {
    send_queue_remove(0);
  }
  if (!s_send_timer) {
    s_send_timer = app_timer_register(SEND_RETRY_MS, send_timer_callback, NULL);
  }
}

static void outbox_sent_callback(DictionaryIterator *iterator, void *context) {
  if (!s_send_in_flight) return;
  s_send_in_flight = false;
  send_queue_remove(0);
  send_queue_pump();
}

void message_vibrate_light(void) {
  // 3 = off
  if (s_vibration_level == VIBRATION_OFF) return;

  if (s_vibration_level == VIBRATION_STRONG) {
    // Strong: single 80ms pulse
    static uint32_t strong_segments[] = { 80 };
    VibePattern pat = { .durations = strong_segments, .num_segments = 1 };
    vibes_enqueue_custom_pattern(pat);
    return;
  }

  // Default (lighter): single short 40ms pulse
  static uint32_t light_segments[] = { 40 };
  VibePattern pat = { .durations = light_segments, .num_segments = 1 };
  vibes_enqueue_custom_pattern(pat);
}

// Expose cached-player helpers to avoid race where JS replies before UI registers
bool message_has_cached_player_state(void) {
  return s_have_cached_player;
}

void message_get_cached_player_state(PlayerState *state, char *track, char *artist, char *album, int *volume) {
  if (!s_have_cached_player) return;
  if (state) *state = s_cached_state;
  if (track) strncpy(track, s_cached_track, MAX_STRING_LENGTH-1);
  if (artist) strncpy(artist, s_cached_artist, MAX_STRING_LENGTH-1);
  if (album) strncpy(album, s_cached_album, MAX_STRING_LENGTH-1);
  if (volume) *volume = s_cached_volume;
}

int message_get_shuffle(void) { return s_cached_shuffle; }
int message_get_repeat(void)  { return s_cached_repeat; }

void message_replay_player_state(void) {
  if (s_have_cached_player && s_player_callback) {
    s_player_callback(s_cached_state, s_cached_track, s_cached_artist, s_cached_album, s_cached_volume);
  }
}

const char *message_get_cached_track(void)  { return s_cached_track; }
const char *message_get_cached_artist(void) { return s_cached_artist; }
const char *message_get_cached_album(void)  { return s_cached_album; }
