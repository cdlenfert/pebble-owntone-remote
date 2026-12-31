#include <pebble.h>
#include "list_header.h"

#define HEADER_H    24
#define HEADER_GAP  2   // white line between the header and a selected first row
#define PADDING     6

typedef struct {
  GBitmap    *icon;
  const char *title;
} HeaderData;

static void header_update(Layer *layer, GContext *ctx) {
  HeaderData *data = layer_get_data(layer);
  GRect bounds = layer_get_bounds(layer);
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  int x = PADDING;
  if (data->icon) {
    GRect frame = gbitmap_get_bounds(data->icon);
    frame.origin = GPoint(x, (bounds.size.h - frame.size.h) / 2);
    graphics_draw_bitmap_in_rect(ctx, data->icon, frame);
    x += frame.size.w + PADDING;
  }
  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, data->title, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD),
                     GRect(x, -1, bounds.size.w - x - PADDING, HEADER_H),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
}

GRect list_header_add(Layer **header, Window *window, uint32_t icon, const char *title) {
  Layer *root = window_get_root_layer(window);
  GRect bounds = layer_get_bounds(root);
  *header = layer_create_with_data(GRect(0, 0, bounds.size.w, HEADER_H), sizeof(HeaderData));
  if (!*header) return bounds;

  HeaderData *data = layer_get_data(*header);
  data->icon = icon ? gbitmap_create_with_resource(icon) : NULL;
  data->title = title;
  layer_set_update_proc(*header, header_update);
  layer_add_child(root, *header);

  bounds.origin.y += HEADER_H + HEADER_GAP;
  bounds.size.h -= HEADER_H + HEADER_GAP;
  return bounds;
}

void list_header_destroy(Layer **header) {
  if (!*header) return;
  HeaderData *data = layer_get_data(*header);
  if (data->icon) gbitmap_destroy(data->icon);
  layer_destroy(*header);
  *header = NULL;
}
