#include <pebble.h>
#include "app_auto_close.h"
#include "message_keys.h"

static int s_timeout_seconds = DEFAULT_APP_AUTO_CLOSE_S;  // 0 = never
// True while the countdown applies, i.e. the player window is not showing.
static bool s_active = false;
static AppTimer *s_timer = NULL;

static void timer_callback(void *data) {
  s_timer = NULL;
  APP_LOG(APP_LOG_LEVEL_INFO, "App auto-close timeout reached, exiting app");
  window_stack_pop_all(true);
}

static void stop_timer(void) {
  if (s_timer) {
    app_timer_cancel(s_timer);
    s_timer = NULL;
  }
}

void app_auto_close_cancel(void) {
  s_active = false;
  stop_timer();
}

void app_auto_close_start(void) {
  s_active = true;
  stop_timer();
  if (s_timeout_seconds > 0) {
    s_timer = app_timer_register(s_timeout_seconds * 1000, timer_callback, NULL);
  }
}

void app_auto_close_reset(void) {
  if (s_active) app_auto_close_start();
}

void app_auto_close_set_timeout(int timeout_seconds) {
  if (timeout_seconds == s_timeout_seconds) return;
  s_timeout_seconds = timeout_seconds;
  persist_write_int(PERSIST_KEY_APP_AUTO_CLOSE, timeout_seconds);
  // Apply to a running countdown, but never start one under the player window
  app_auto_close_reset();
}

void app_auto_close_init(void) {
  if (persist_exists(PERSIST_KEY_APP_AUTO_CLOSE)) {
    s_timeout_seconds = persist_read_int(PERSIST_KEY_APP_AUTO_CLOSE);
  }
}

void app_auto_close_deinit(void) {
  app_auto_close_cancel();
}
