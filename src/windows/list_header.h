#pragma once
#include <pebble.h>

// Black title bar at the top of a list: white text, with an optional icon.

// Adds a header to the window and returns the space left below it.
// icon: resource ID of a white-on-black image, or 0 for none.
// title: not copied, so it must stay valid as long as the header exists.
GRect list_header_add(Layer **header, Window *window, uint32_t icon, const char *title);

void list_header_destroy(Layer **header);
