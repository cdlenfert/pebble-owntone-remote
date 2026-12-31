#include <pebble.h>
#include "list_window.h"
#include "play_options.h"
#include "../messaging.h"
#include "../util.h"

// A copy, since the list below may be replaced while the options are showing.
static char *s_uri = NULL;
static ContentType s_type;
static int s_close_count;

// Indexed by QueueMode
static const char *s_option_names[] = { "Play now", "Play next", "Play last" };

static uint16_t options_get_num_rows(void *ctx) {
  (void)ctx;
  return ARRAY_LENGTH(s_option_names);
}

static void options_draw_row(GContext *ctx, const Layer *cell_layer,
                              MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  menu_cell_basic_draw(ctx, cell_layer, s_option_names[cell_index->row], NULL, NULL);
}

static void options_on_select(MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  if (!s_uri) return;
  message_send_add_to_queue(s_uri, s_type, (QueueMode)cell_index->row);
  message_vibrate_light();
  play_options_close_windows(s_close_count);
}

static void options_on_unload(void *_ctx) {
  (void)_ctx;
  free(s_uri);
  s_uri = NULL;
}

void play_options_close_windows(int count) {
  while (count-- > 0) window_stack_pop(count == 0);  // animate the last one only
}

void play_options_window_push(const char *uri, ContentType type, int close_count) {
  free(s_uri);
  s_uri = string_copy(uri);
  s_type = type;
  s_close_count = close_count;
  list_window_push(&(ListWindowConfig){
    .get_num_rows = options_get_num_rows,
    .draw_row     = options_draw_row,
    .on_select    = options_on_select,
    .on_unload    = options_on_unload,
  });
}
