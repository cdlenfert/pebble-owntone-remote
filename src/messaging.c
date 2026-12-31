#include <pebble.h>
#include "message_keys.h"
#include "messaging.h"
#include "windows/player.h"
#include "app_auto_close.h"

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

// Cached player state (helps avoid race where JS replies while UI not yet registered)
static bool s_have_cached_player = false;
static PlayerState s_cached_state = PLAYER_STATE_STOPPED;
static char s_cached_track[MAX_STRING_LENGTH] = {0};
static char s_cached_artist[MAX_STRING_LENGTH] = {0};
static char s_cached_album[MAX_STRING_LENGTH] = {0};
static int s_cached_volume = 50;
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
  APP_LOG(APP_LOG_LEVEL_INFO, "messaging: message_init() called");
  app_message_register_inbox_received(inbox_received_callback);
  app_message_register_inbox_dropped(inbox_dropped_callback);
  app_message_register_outbox_failed(outbox_failed_callback);
  app_message_register_outbox_sent(outbox_sent_callback);
  if (persist_exists(PERSIST_KEY_VIBRATION)) {
    s_vibration_level = persist_read_int(PERSIST_KEY_VIBRATION);
  }
  app_message_open(PLATFORM_INBOX_SIZE, PLATFORM_OUTBOX_SIZE);
  APP_LOG(APP_LOG_LEVEL_INFO, "messaging: app_message_open() done");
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
    case CMD_GET_OUTPUTS:
    case CMD_GET_QUEUE:
    case CMD_GET_FAVORITES:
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
    copy = malloc(strlen(str) + 1);
    if (!copy) return;
    strcpy(copy, str);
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

void message_send_add_to_queue(const char *uri, ContentType type) {
  send_queue_add(CMD_ADD_TO_QUEUE, type, KEY_URI, uri, 0, 0);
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

void message_send_play_queue_item(int item_id) {
  send_queue_add(CMD_PLAY_QUEUE_ITEM, NO_TYPE, 0, NULL, KEY_QUEUE_ITEM_ID, item_id);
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
    s_have_cached_player = true;

    

    // Deliver to registered callback if any. Use our cached copies so the
    // TextLayer doesn't end up referencing the transient AppMessage buffer
    // (which becomes invalid after this callback returns).
    if (s_player_callback) {
      s_player_callback(state, s_cached_track, s_cached_artist, s_cached_album, volume);
    }
  }
  
  // Check for search/random results
  t = dict_find(iterator, KEY_RESULT_COUNT);
  if (t && s_results_callback) {
    int count = t->value->uint8;
    static char *titles[MAX_RESULTS];
    static char *uris[MAX_RESULTS];
    
    for (int i = 0; i < MAX_RESULTS; i++) {
      if (titles[i]) {
        free(titles[i]);
        titles[i] = NULL;
      }
      if (uris[i]) {
        free(uris[i]);
        uris[i] = NULL;
      }
    }
    
    for (int i = 0; i < count && i < MAX_RESULTS; i++) {
      Tuple *title_t = dict_find(iterator, KEY_RESULT_TITLE_BASE + i);
      if (title_t) {
        titles[i] = malloc(strlen(title_t->value->cstring) + 1);
        if (titles[i]) strcpy(titles[i], title_t->value->cstring);
      }
      
      Tuple *uri_t = dict_find(iterator, KEY_RESULT_URI_BASE + i);
      if (uri_t) {
        uris[i] = malloc(strlen(uri_t->value->cstring) + 1);
        if (uris[i]) strcpy(uris[i], uri_t->value->cstring);
      }
    }
    
    s_results_callback(count < MAX_RESULTS ? count : MAX_RESULTS, titles, uris);
    // Free our copies; the callback already duplicated what it needs
    for (int i = 0; i < MAX_RESULTS; i++) {
      if (titles[i]) { free(titles[i]); titles[i] = NULL; }
      if (uris[i])   { free(uris[i]);   uris[i]   = NULL; }
    }
  }
  
  // Check for outputs list
  t = dict_find(iterator, KEY_OUTPUT_COUNT);
  if (t && s_outputs_callback) {
    int count = t->value->uint8;
    static char *names[MAX_OUTPUTS];
    static char *ids[MAX_OUTPUTS];
    static int volumes[MAX_OUTPUTS];
    static bool enabled[MAX_OUTPUTS];
    
    for (int i = 0; i < MAX_OUTPUTS; i++) {
      if (names[i]) {
        free(names[i]);
        names[i] = NULL;
      }
      if (ids[i]) {
        free(ids[i]);
        ids[i] = NULL;
      }
      volumes[i] = 0;
      enabled[i] = false;
    }
    
    for (int i = 0; i < count && i < MAX_OUTPUTS; i++) {
      Tuple *name_t = dict_find(iterator, KEY_OUTPUT_NAME_BASE + i);
      if (name_t) {
        names[i] = malloc(strlen(name_t->value->cstring) + 1);
        if (names[i]) strcpy(names[i], name_t->value->cstring);
      }
      
      Tuple *id_t = dict_find(iterator, KEY_OUTPUT_ID_BASE + i);
      if (id_t) {
        ids[i] = malloc(strlen(id_t->value->cstring) + 1);
        if (ids[i]) strcpy(ids[i], id_t->value->cstring);
      }
      
      Tuple *vol_t = dict_find(iterator, KEY_OUTPUT_VOLUME_BASE + i);
      if (vol_t) volumes[i] = vol_t->value->uint8;
      
      Tuple *en_t = dict_find(iterator, KEY_OUTPUT_ENABLED_BASE + i);
      if (en_t) enabled[i] = en_t->value->uint8 != 0;
    }
    
    s_outputs_callback(count, names, ids, volumes, enabled);
    // Free our copies; the callback already duplicated what it needs
    for (int i = 0; i < MAX_OUTPUTS; i++) {
      if (names[i]) { free(names[i]); names[i] = NULL; }
      if (ids[i])   { free(ids[i]);   ids[i]   = NULL; }
    }
  }
  
  // Check for favorites list
  t = dict_find(iterator, KEY_FAVORITE_COUNT);
  if (t && s_favorites_callback) {
    int count = t->value->uint8;
    static char *names[MAX_FAVORITES];
    static int types[MAX_FAVORITES];
    
    for (int i = 0; i < MAX_FAVORITES; i++) {
      if (names[i]) {
        free(names[i]);
        names[i] = NULL;
      }
      types[i] = 0;
    }
    
    for (int i = 0; i < count && i < MAX_FAVORITES; i++) {
      Tuple *name_t = dict_find(iterator, favorite_name_key(i));
      if (name_t) {
        names[i] = malloc(strlen(name_t->value->cstring) + 1);
        if (names[i]) strcpy(names[i], name_t->value->cstring);
      }
      
      Tuple *type_t = dict_find(iterator, favorite_type_key(i));
      if (type_t) {
        // Handle both integer and string-encoded types coming from JS
        if (type_t->type == TUPLE_CSTRING) {
          types[i] = atoi(type_t->value->cstring);
        } else {
          types[i] = type_t->value->uint8;
        }
      }
    }

    // Favorites received; hand off to callback
    s_favorites_callback(count, names, types);
    // Free our copies; the callback already duplicated what it needs
    for (int i = 0; i < MAX_FAVORITES; i++) {
      if (names[i]) { free(names[i]); names[i] = NULL; }
    }
  }
  
  // Check for queue list
  t = dict_find(iterator, KEY_QUEUE_COUNT);
  if (t && s_queue_callback) {
    int count = t->value->uint8;
    int selected_index = 0;
    
    // Get selected index if available
    Tuple *selected_t = dict_find(iterator, KEY_QUEUE_SELECTED);
    if (selected_t) {
      selected_index = selected_t->value->int8;
    }
    
    static char *titles[MAX_QUEUE_ITEMS];
    static char *artists[MAX_QUEUE_ITEMS];
    static int item_ids[MAX_QUEUE_ITEMS];
    
    for (int i = 0; i < MAX_QUEUE_ITEMS; i++) {
      if (titles[i]) {
        free(titles[i]);
        titles[i] = NULL;
      }
      if (artists[i]) {
        free(artists[i]);
        artists[i] = NULL;
      }
      item_ids[i] = 0;
    }
    
    for (int i = 0; i < count && i < MAX_QUEUE_ITEMS; i++) {
      Tuple *title_t = dict_find(iterator, KEY_QUEUE_TITLE_BASE + i);
      if (title_t) {
        titles[i] = malloc(strlen(title_t->value->cstring) + 1);
        if (titles[i]) strcpy(titles[i], title_t->value->cstring);
      }
      
      Tuple *artist_t = dict_find(iterator, KEY_QUEUE_ARTIST_BASE + i);
      if (artist_t) {
        artists[i] = malloc(strlen(artist_t->value->cstring) + 1);
        if (artists[i]) strcpy(artists[i], artist_t->value->cstring);
      }
      
      Tuple *id_t = dict_find(iterator, KEY_QUEUE_ITEM_ID_BASE + i);
      if (id_t) item_ids[i] = id_t->value->int32;
    }
    
    s_queue_callback(count, titles, artists, item_ids, selected_index);
    // Free our copies; the callback already duplicated what it needs
    for (int i = 0; i < MAX_QUEUE_ITEMS; i++) {
      if (titles[i])  { free(titles[i]);  titles[i]  = NULL; }
      if (artists[i]) { free(artists[i]); artists[i] = NULL; }
    }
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

void message_replay_player_state(void) {
  if (s_have_cached_player && s_player_callback) {
    s_player_callback(s_cached_state, s_cached_track, s_cached_artist, s_cached_album, s_cached_volume);
  }
}

const char *message_get_cached_track(void)  { return s_cached_track; }
const char *message_get_cached_artist(void) { return s_cached_artist; }
const char *message_get_cached_album(void)  { return s_cached_album; }
