#pragma once
#include "../message_keys.h"

// Push the Play now / Play next / Play last menu for an item.
// close_count: how many windows to close after a choice, including this one.
void play_options_window_push(const char *uri, ContentType type, int close_count);

// Close the top windows, to return to the list the user started from.
void play_options_close_windows(int count);
