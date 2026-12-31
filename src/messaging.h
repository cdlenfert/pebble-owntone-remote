#pragma once
#include <pebble.h>
#include "message_keys.h"

// Initialize/deinitialize messaging system
void message_init(void);
void message_deinit(void);

// Callback types
typedef void (*PlayerStateCallback)(PlayerState state, const char *track, const char *artist, const char *album, int volume);
typedef void (*SearchResultsCallback)(int count, char *titles[], char *artists[], char *uris[]);
typedef void (*OutputsCallback)(int count, char *names[], char *ids[], int volumes[], bool enabled[]);
typedef void (*FavoritesCallback)(int count, char *names[], int types[]);
typedef void (*QueueCallback)(int count, char *titles[], char *artists[], int item_ids[], int selected_index);

typedef void (*ArtistAlbumsCallback)(const char *artist_uri, int count, char *names[], char *uris[]);

// Register callbacks. Strings passed to them are only valid during the call.
void message_set_player_callback(PlayerStateCallback callback);
// Unregister only if `callback` is still the registered one. A popped window
// unloads after the next window appears, so a plain NULL would wipe out the
// callback the new window just registered.
void message_clear_player_callback(PlayerStateCallback callback);
void message_set_results_callback(SearchResultsCallback callback);
void message_set_outputs_callback(OutputsCallback callback);
void message_set_favorites_callback(FavoritesCallback callback);
void message_set_queue_callback(QueueCallback callback);
void message_set_artist_albums_callback(ArtistAlbumsCallback callback);

// Cached player-state helpers (avoid race where JS responds before UI is ready)
bool message_has_cached_player_state(void);
void message_get_cached_player_state(PlayerState *state, char *track, char *artist, char *album, int *volume);

// Direct const-pointer accessors into the player state cache.
// The pointers remain valid until the next inbox message is processed.
// Use these to avoid copying the cached strings into a second static buffer.
const char *message_get_cached_track(void);
const char *message_get_cached_artist(void);
const char *message_get_cached_album(void);

// Shuffle (0 or 1) and repeat (RepeatMode) as last reported, or -1 if not known yet.
int message_get_shuffle(void);
int message_get_repeat(void);

// Deliver the cached state to the registered player callback again.
void message_replay_player_state(void);

// Send messages to phone. Commands are queued and sent one at a time, so
// callers don't need to space them out.
void message_send_command(CommandType cmd);
// Stop player updates from the phone, if any were requested.
void message_stop_player_updates(void);
void message_send_search(ContentType type, const char *query);
void message_send_random(ContentType type);
void message_send_add_to_queue(const char *uri, ContentType type, QueueMode mode);
void message_send_set_volume(int volume);
void message_send_set_output_exclusive(const char *output_id);
void message_send_toggle_output(const char *output_id);
void message_send_set_output_volume(const char *output_id, int volume);
void message_send_get_favorites(void);
void message_send_set_shuffle(bool on);
void message_send_set_repeat(RepeatMode mode);
void message_send_get_artist_albums(const char *artist_uri);
void message_send_play_queue_item(int item_id);

// Vibrations: centralized helper that respects the user-selected vibration level
void message_vibrate_light(void);
