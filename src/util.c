#include <pebble.h>
#include "util.h"

char *string_copy(const char *str) {
  if (!str) return NULL;
  char *copy = malloc(strlen(str) + 1);
  if (copy) strcpy(copy, str);
  return copy;
}
