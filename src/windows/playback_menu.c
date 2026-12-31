#include <pebble.h>
#include "list_window.h"
#include "outputs.h"
#include "playback_menu.h"
#include "../messaging.h"

enum { ROW_OUTPUTS, ROW_SHUFFLE, ROW_REPEAT, ROW_COUNT };

// Indexed by RepeatMode
static const char *s_repeat_names[] = { "Off", "All", "One" };

// Show changes made elsewhere while the menu is open.
static void player_state_handler(PlayerState state, const char *track, const char *artist,
                                 const char *album, int volume) {
  list_window_reload();
}

// ── ListWindowConfig callbacks ───────────────────────────────────────────────

static uint16_t playback_get_num_rows(void *ctx) {
  (void)ctx;
  return ROW_COUNT;
}

static void playback_draw_row(GContext *ctx, const Layer *cell_layer,
                               MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  const char *title = "Outputs";
  const char *value = NULL;
  int shuffle = message_get_shuffle();
  int repeat = message_get_repeat();
  if (cell_index->row == ROW_SHUFFLE) {
    title = "Shuffle";
    if (shuffle >= 0) value = shuffle ? "On" : "Off";
  } else if (cell_index->row == ROW_REPEAT) {
    title = "Repeat";
    if (repeat >= 0 && repeat < (int)ARRAY_LENGTH(s_repeat_names)) value = s_repeat_names[repeat];
  }
  menu_cell_basic_draw(ctx, cell_layer, title, NULL, NULL);
  if (value) {
    // Same font and height as the title, aligned right
    GRect bounds = layer_get_bounds(cell_layer);
    graphics_draw_text(ctx, value, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                       GRect(0, (bounds.size.h - 34) / 2, bounds.size.w - 8, 30),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);
  }
}

static void playback_on_select(MenuIndex *cell_index, void *_ctx) {
  (void)_ctx;
  if (cell_index->row == ROW_OUTPUTS) {
    // Take this menu's place, to save memory and so Back returns to the player
    Window *menu = window_stack_get_top_window();
    outputs_window_push();
    window_stack_remove(menu, false);
    return;
  }
  int shuffle = message_get_shuffle();
  int repeat = message_get_repeat();
  if (shuffle < 0 || repeat < 0) return;  // current setting not known yet

  if (cell_index->row == ROW_SHUFFLE) {
    message_send_set_shuffle(!shuffle);
  } else {
    message_send_set_repeat((RepeatMode)((repeat + 1) % ARRAY_LENGTH(s_repeat_names)));
  }
  message_vibrate_light();
  list_window_reload();
}

static void playback_on_appear(void *_ctx) {
  (void)_ctx;
  message_set_player_callback(player_state_handler);
}

static void playback_on_unload(void *_ctx) {
  (void)_ctx;
  message_clear_player_callback(player_state_handler);
}

// ── Public API ───────────────────────────────────────────────────────────────

void playback_menu_push(void) {
  list_window_push(&(ListWindowConfig){
    .header       = "Playback",
    .header_icon  = RESOURCE_ID_ICON_HEADER_PLAYBACK,
    .get_num_rows = playback_get_num_rows,
    .draw_row     = playback_draw_row,
    .on_select    = playback_on_select,
    .on_appear    = playback_on_appear,
    .on_unload    = playback_on_unload,
  });
}
