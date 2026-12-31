#if !defined(PBL_PLATFORM_APLITE)
#include <pebble.h>
#include "list_window.h"
#include "artist.h"
#include "play_options.h"
#include "../messaging.h"
#include "../util.h"

static char *s_name = NULL;
static char *s_uri = NULL;
static char *s_album_names[MAX_ARTIST_ALBUMS];
static char *s_album_uris[MAX_ARTIST_ALBUMS];
static int s_album_count = 0;
static bool s_loaded = false;

static void cleanup_albums(void) {
  for (int i = 0; i < MAX_ARTIST_ALBUMS; i++) {
    free(s_album_names[i]);
    free(s_album_uris[i]);
    s_album_names[i] = NULL;
    s_album_uris[i] = NULL;
  }
  s_album_count = 0;
  s_loaded = false;
}

static void albums_handler(const char *artist_uri, int count, char *names[], char *uris[]) {
  // Ignore a late answer for an artist opened earlier
  if (!s_uri || !artist_uri || strcmp(artist_uri, s_uri) != 0) return;
  cleanup_albums();
  for (int i = 0; i < count; i++) {
    s_album_names[i] = string_copy(names[i]);
    s_album_uris[i] = string_copy(uris[i]);
  }
  s_album_count = count;
  s_loaded = true;
  list_window_reload();
}

// ── ListWindowConfig callbacks ───────────────────────────────────────────────

// Row 0 is all songs; the albums follow, or a loading message.
static uint16_t artist_get_num_rows(void *ctx) {
  (void)ctx;
  return 1 + (s_loaded ? s_album_count : 1);
}

static void artist_draw_row(GContext *ctx, const Layer *cell_layer,
                             MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  int album = cell_index->row - 1;
  const char *title = "All Songs";
  if (album >= 0) {
    title = album < s_album_count ? s_album_names[album] : "Loading...";
  }
  menu_cell_basic_draw(ctx, cell_layer, title, NULL, NULL);
}

// URI and type of a row. NULL for the loading message.
static const char *row_uri(int row, ContentType *type) {
  if (row == 0) {
    *type = CONTENT_TYPE_ARTIST;
    return s_uri;
  }
  *type = CONTENT_TYPE_ALBUM;
  return row <= s_album_count ? s_album_uris[row - 1] : NULL;
}

static void artist_on_select(MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  ContentType type;
  const char *uri = row_uri(cell_index->row, &type);
  if (!uri) return;
  message_send_add_to_queue(uri, type, QUEUE_MODE_PLAY_NOW);
  message_vibrate_light();
  play_options_close_windows(2);  // this list and the results
}

static void artist_on_select_long(MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  ContentType type;
  const char *uri = row_uri(cell_index->row, &type);
  if (uri) play_options_window_push(uri, type, 3);
}

static void artist_on_appear(void *_ctx) {
  (void)_ctx;
  if (s_loaded || !s_uri) return;
  message_set_artist_albums_callback(albums_handler);
  message_send_get_artist_albums(s_uri);
}

static void artist_on_unload(void *_ctx) {
  (void)_ctx;
  message_set_artist_albums_callback(NULL);
  cleanup_albums();
  free(s_name);
  free(s_uri);
  s_name = NULL;
  s_uri = NULL;
}

// ── Public API ───────────────────────────────────────────────────────────────

void artist_window_push(const char *name, const char *uri) {
  s_name = string_copy(name);
  s_uri = string_copy(uri);
  list_window_push(&(ListWindowConfig){
    .header         = s_name,
    .get_num_rows   = artist_get_num_rows,
    .draw_row       = artist_draw_row,
    .on_select      = artist_on_select,
    .on_select_long = artist_on_select_long,
    .on_appear      = artist_on_appear,
    .on_unload      = artist_on_unload,
  });
}

#endif
