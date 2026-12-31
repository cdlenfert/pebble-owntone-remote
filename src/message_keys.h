#pragma once
#include "platform_config.h"

// Command types (CMD key)
typedef enum {
  CMD_GET_PLAYER_STATE = 1,
  CMD_PLAY_PAUSE = 2,
  CMD_NEXT = 3,
  CMD_PREVIOUS = 4,
  CMD_SET_VOLUME = 5,
  CMD_SEARCH = 6,
  CMD_RANDOM = 7,
  CMD_ADD_TO_QUEUE = 8,
  CMD_GET_OUTPUTS = 9,
  CMD_SET_OUTPUT_EXCLUSIVE = 10,
  CMD_TOGGLE_OUTPUT = 11,
  CMD_SET_OUTPUT_VOLUME = 12,
  CMD_GET_FAVORITES = 13,
  CMD_PLAY = 14,
  CMD_PAUSE = 15,
  CMD_GET_QUEUE = 16,
  CMD_PLAY_QUEUE_ITEM = 17,
  CMD_STOP_UPDATES = 18, // Phone stops pushing player state (GET_PLAYER_STATE restarts it)
  CMD_GET_ARTIST_ALBUMS = 20,
  CMD_SET_SHUFFLE = 21,
  CMD_SET_REPEAT = 22,
  CMD_CHECK_UPDATES = 19 // Wakes the phone app; it answers only if something changed
} CommandType;

// Content types for search/random
typedef enum {
  CONTENT_TYPE_PLAYLIST = 0,
  CONTENT_TYPE_ARTIST = 1,
  CONTENT_TYPE_ALBUM = 2,
  CONTENT_TYPE_TRACK = 3
} ContentType;

// How CMD_ADD_TO_QUEUE adds an item. Playing now replaces the queue, except for
// a track, which starts right after the current one and keeps the rest.
typedef enum {
  QUEUE_MODE_PLAY_NOW = 0,
  QUEUE_MODE_PLAY_NEXT = 1,
  QUEUE_MODE_PLAY_LAST = 2
} QueueMode;

// Message keys (must match appinfo.json)
typedef enum {
  KEY_CMD = 0,
  KEY_TYPE = 1,
  KEY_QUERY = 2,
  KEY_URI = 3,
  KEY_VOLUME = 4,
  KEY_OUTPUT_ID = 5,
  KEY_QUEUE_MODE = 6,
  
  KEY_RESULT_COUNT = 10,
  KEY_RESULT_TITLE_BASE = 20,
  KEY_RESULT_URI_BASE = 30,
  
  KEY_PLAYER_STATE = 40,
  KEY_PLAYER_TRACK = 41,
  KEY_PLAYER_ARTIST = 42,
  KEY_PLAYER_ALBUM = 43,
  KEY_PLAYER_VOLUME = 44,
  KEY_PLAYER_SHUFFLE = 45,  // 0 or 1
  KEY_PLAYER_REPEAT = 46,   // RepeatMode
  
  KEY_OUTPUT_COUNT = 50,
  KEY_OUTPUT_NAME_BASE = 60,
  KEY_OUTPUT_ID_BASE = 70,
  KEY_OUTPUT_VOLUME_BASE = 80,
  KEY_OUTPUT_ENABLED_BASE = 90,
  
  KEY_STATUS = 100,
  
  KEY_FAVORITE_COUNT = 110,
  KEY_FAVORITE_NAME_BASE = 120,
  KEY_FAVORITE_TYPE_BASE = 130,
  
  KEY_QUEUE_COUNT = 140,
  KEY_QUEUE_SELECTED = 141,
  KEY_QUEUE_TITLE_BASE = 150,
  KEY_QUEUE_ARTIST_BASE = 160,
  KEY_QUEUE_ITEM_ID_BASE = 170,
  
  KEY_QUEUE_ITEM_ID = 180,
  KEY_PLAYER_AUTO_CLOSE_TIMEOUT = 190,
  KEY_APP_AUTO_CLOSE_TIMEOUT = 191,
  KEY_VIBRATION = 192,

  KEY_RESULT_ARTIST_BASE = 200, // tracks and albums

  KEY_ARTIST_ALBUM_COUNT = 210,
  KEY_ARTIST_ALBUM_NAME_BASE = 220,
  KEY_ARTIST_ALBUM_URI_BASE = 240
} MessageKey;

// Vibration settings sent from the config page (wire values)
// 1 = Default (lighter), 2 = Strong, 3 = Off
typedef enum {
  VIBRATION_DEFAULT = 1,
  VIBRATION_STRONG  = 2,
  VIBRATION_OFF     = 3
} VibrationSetting;

// Persistent storage keys for settings. Saved on the watch so they apply at
// launch without waiting for (or depending on) the phone.
typedef enum {
  PERSIST_KEY_PLAYER_AUTO_CLOSE = 1,
  PERSIST_KEY_APP_AUTO_CLOSE = 2,
  PERSIST_KEY_VIBRATION = 3
} PersistKey;

// Defaults, matching config.html
#define DEFAULT_PLAYER_AUTO_CLOSE_S 30
#define DEFAULT_APP_AUTO_CLOSE_S    300

// Player states
typedef enum {
  PLAYER_STATE_STOPPED = 0,
  PLAYER_STATE_PLAYING = 1,
  PLAYER_STATE_PAUSED = 2
} PlayerState;

// Repeat modes, in the order the playback menu steps through them
typedef enum {
  REPEAT_MODE_OFF = 0,
  REPEAT_MODE_ALL = 1,
  REPEAT_MODE_ONE = 2
} RepeatMode;

// Favorites key layout helpers.
// Wire values intentionally kept as-is to avoid breaking the JS bridge.
// Names 0-9  : KEY_FAVORITE_NAME_BASE + i          (120-129)
// Types 0-9  : KEY_FAVORITE_TYPE_BASE + i          (130-139)
// Names 10-29: KEY_FAVORITE_NAME_BASE + 20 + (i-10) (140-159)
// Types 10-29: KEY_FAVORITE_TYPE_BASE + 30 + (i-10) (160-179)
static inline int favorite_name_key(int i) {
  return (i < 10) ? (KEY_FAVORITE_NAME_BASE + i)
                  : (KEY_FAVORITE_NAME_BASE + 20 + (i - 10));
}
static inline int favorite_type_key(int i) {
  return (i < 10) ? (KEY_FAVORITE_TYPE_BASE + i)
                  : (KEY_FAVORITE_TYPE_BASE + 30 + (i - 10));
}
