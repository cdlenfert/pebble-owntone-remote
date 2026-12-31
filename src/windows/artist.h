#pragma once

#if !defined(PBL_PLATFORM_APLITE)  // not enough memory
// Push a list with all songs of an artist, and each of their albums.
// Must be opened from the results window, which closes along with it.
void artist_window_push(const char *name, const char *uri);
#endif
