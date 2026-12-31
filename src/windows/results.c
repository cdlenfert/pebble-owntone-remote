#include <pebble.h>
#include "list_window.h"
#include "artist.h"
#include "play_options.h"
#include "../message_keys.h"
#include "../messaging.h"
#include "../util.h"

static ContentType s_current_type;
static char *s_titles[MAX_RESULTS];
static char *s_artists[MAX_RESULTS];  // tracks and albums
static char *s_uris[MAX_RESULTS];
static int s_result_count = 0;

static void cleanup_results(void) {
  for (int i = 0; i < MAX_RESULTS; i++) {
    if (s_titles[i]) { free(s_titles[i]); s_titles[i] = NULL; }
    if (s_artists[i]) { free(s_artists[i]); s_artists[i] = NULL; }
    if (s_uris[i])   { free(s_uris[i]);   s_uris[i]   = NULL; }
  }
  s_result_count = 0;
}

static void store_results(int count, char *titles[], char *artists[], char *uris[]) {
  cleanup_results();
  s_result_count = count < MAX_RESULTS ? count : MAX_RESULTS;
  for (int i = 0; i < s_result_count; i++) {
    s_titles[i] = string_copy(titles[i]);
    s_artists[i] = string_copy(artists[i]);
    s_uris[i] = string_copy(uris[i]);
  }
}

// ── ListWindowConfig callbacks ───────────────────────────────────────────────

static uint16_t results_get_num_rows(void *ctx) {
  (void)ctx;
  return s_result_count > 0 ? s_result_count : 1;
}

static void results_draw_row(GContext *ctx, const Layer *cell_layer,
                              MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  if (s_result_count > 0 && cell_index->row < s_result_count) {
    menu_cell_basic_draw(ctx, cell_layer, s_titles[cell_index->row],
                         s_artists[cell_index->row], NULL);
  } else {
    menu_cell_basic_draw(ctx, cell_layer, "No results", NULL, NULL);
  }
}

static void results_on_select(MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  if (s_result_count > 0 && cell_index->row < s_result_count &&
      s_uris[cell_index->row]) {
    message_send_add_to_queue(s_uris[cell_index->row], s_current_type, QUEUE_MODE_PLAY_NOW);
    message_vibrate_light();
    window_stack_pop(true);
  }
}

static void results_on_select_long(MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  int row = cell_index->row;
  if (row >= s_result_count || !s_uris[row]) return;
#if !defined(PBL_PLATFORM_APLITE)
  if (s_current_type == CONTENT_TYPE_ARTIST) {
    artist_window_push(s_titles[row], s_uris[row]);
    return;
  }
#endif
  play_options_window_push(s_uris[row], s_current_type, 2);
}

static void results_data_handler(int count, char *titles[], char *artists[], char *uris[]);

static void results_on_appear(void *_ctx) {
  (void)_ctx;
  message_set_results_callback(results_data_handler);
}

static void results_on_unload(void *_ctx) {
  (void)_ctx;
  message_set_results_callback(NULL);
  cleanup_results();
}

// Called when the phone sends updated results while the window is open.
static void results_data_handler(int count, char *titles[], char *artists[], char *uris[]) {
  store_results(count, titles, artists, uris);
  list_window_reload();
}

// ── Public API ───────────────────────────────────────────────────────────────

void results_window_push(int count, char *titles[], char *artists[], char *uris[],
                          ContentType type) {
  s_current_type = type;
  store_results(count, titles, artists, uris);

  list_window_push(&(ListWindowConfig){
    .get_num_rows      = results_get_num_rows,
    .draw_row          = results_draw_row,
    .on_select         = results_on_select,
    .on_select_long    = results_on_select_long,
    .on_appear         = results_on_appear,
    .on_unload         = results_on_unload,
  });
}

