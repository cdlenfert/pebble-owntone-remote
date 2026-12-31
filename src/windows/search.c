#if !defined(PBL_PLATFORM_APLITE)
#include <pebble.h>
#include "list_window.h"
#include "search.h"
#include "results.h"
#include "player.h"
#include "../message_keys.h"
#include "../messaging.h"
#include "../app_auto_close.h"

static DictationSession *s_dictation;

static const char *s_content_types[] = {"Playlist", "Artist", "Album", "Track"};
static ContentType s_selected_type;

static void search_results_handler(int count, char *titles[], char *artists[], char *uris[]) {
  results_window_push(count, titles, artists, uris, s_selected_type);
}

static void dictation_callback(DictationSession *session, DictationSessionStatus status, char *transcription, void *context) {
  app_auto_close_reset();
  if (status == DictationSessionStatusSuccess && transcription) {
    message_set_results_callback(search_results_handler);
    message_send_search(s_selected_type, transcription);
  } else {
    message_vibrate_light();
  }
}

// ── ListWindowConfig callbacks ───────────────────────────────────────────────

static uint16_t search_get_num_rows(void *ctx) {
  (void)ctx;
  return ARRAY_LENGTH(s_content_types);
}

static void search_draw_row(GContext *ctx, const Layer *cell_layer,
                             MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  menu_cell_basic_draw(ctx, cell_layer, s_content_types[cell_index->row], NULL, NULL);
}

static void search_on_select(MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  s_selected_type = (ContentType)cell_index->row;
  if (s_dictation) dictation_session_start(s_dictation);
}

static void search_on_select_long(MenuIndex *cell_index, void *_ctx) {
  (void)cell_index; (void)_ctx;
  player_window_push();
}

static void search_on_unload(void *_ctx) {
  (void)_ctx;
  // Don't open results after the user has left
  message_set_results_callback(NULL);
  if (s_dictation) {
    dictation_session_destroy(s_dictation);
    s_dictation = NULL;
  }
}

// ── Public API ───────────────────────────────────────────────────────────────

void search_window_push(void) {
  if (!s_dictation) s_dictation = dictation_session_create(128, dictation_callback, NULL);
  list_window_push(&(ListWindowConfig){
    .header         = "Search",
    .header_icon    = RESOURCE_ID_ICON_HEADER_SEARCH,
    .get_num_rows   = search_get_num_rows,
    .draw_row       = search_draw_row,
    .on_select      = search_on_select,
    .on_select_long = search_on_select_long,
    .on_unload      = search_on_unload,
  });
}

#endif
