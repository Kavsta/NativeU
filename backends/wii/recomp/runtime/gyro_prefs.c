// SPDX-License-Identifier: MPL-2.0
// The gyro choices gyro_prefs.h describes.
#include "gyro_prefs.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void gyro_prefs_defaults(GyroPrefs *prefs) {
  for (int p = 0; p < GYRO_PREFS_PLAYERS; p++) prefs->players[p] = (GyroPref){1, GYRO_SENSITIVITY_DEFAULT, 0, 0};
}

float gyro_prefs_scale(int sensitivity) {
  static const float scales[GYRO_SENSITIVITY_MAX] = {0.3f, 0.4f, 0.55f, 0.75f, 1.0f, 1.3f, 1.7f, 2.2f, 2.8f, 3.5f};
  if (sensitivity < GYRO_SENSITIVITY_MIN) sensitivity = GYRO_SENSITIVITY_MIN;
  if (sensitivity > GYRO_SENSITIVITY_MAX) sensitivity = GYRO_SENSITIVITY_MAX;
  return scales[sensitivity - 1];
}

static int yes_no(const char *value, int *out) {
  if (!strcmp(value, "on") || !strcmp(value, "yes") || !strcmp(value, "1")) return *out = 1, 1;
  if (!strcmp(value, "off") || !strcmp(value, "no") || !strcmp(value, "0")) return *out = 0, 1;
  return 0;
}

static void trim(char *s) {
  size_t n = strlen(s);
  while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) s[--n] = 0;
  size_t start = strspn(s, " \t");
  if (start) memmove(s, s + start, n - start + 1);
}

int gyro_prefs_parse(GyroPrefs *prefs, const char *text) {
  int player = -1, taken = 0;
  while (text && *text) {
    const char *end = strchr(text, '\n');
    size_t length = end ? (size_t)(end - text) : strlen(text);
    char line[128];
    if (length >= sizeof line) length = sizeof line - 1;
    memcpy(line, text, length);
    line[length] = 0;
    text = end ? end + 1 : text + strlen(text);
    char *hash = strchr(line, '#');
    if (hash) *hash = 0;
    trim(line);
    if (!line[0]) continue;
    int number;
    char close;
    if (line[0] == '[') {
      player = sscanf(line, "[player%d%c", &number, &close) == 2 && close == ']' && number >= 1 && number <= GYRO_PREFS_PLAYERS ? number - 1 : -1;
      continue;
    }
    char *equals = strchr(line, '=');
    if (player < 0 || !equals) continue;
    *equals = 0;
    char *key = line, *value = equals + 1;
    trim(key), trim(value);
    GyroPref *pref = &prefs->players[player];
    if (!strcmp(key, "gyro")) taken += yes_no(value, &pref->on);
    else if (!strcmp(key, "invert_x")) taken += yes_no(value, &pref->invert_x);
    else if (!strcmp(key, "invert_y")) taken += yes_no(value, &pref->invert_y);
    else if (!strcmp(key, "sensitivity")) {
      char *after;
      long step = strtol(value, &after, 10);
      if (after != value && !*after && step >= GYRO_SENSITIVITY_MIN && step <= GYRO_SENSITIVITY_MAX) pref->sensitivity = (int)step, taken++;
    }
  }
  return taken;
}

int gyro_prefs_format(const GyroPrefs *prefs, char *out, size_t bytes) {
  size_t used = 0;
  int n = snprintf(out, bytes, "# Gyro aiming, set on the in-game settings screen (hold Minus). Not the game's save.\n");
  if (n < 0 || (size_t)n >= bytes) return -1;
  used = (size_t)n;
  for (int p = 0; p < GYRO_PREFS_PLAYERS; p++) {
    const GyroPref *pref = &prefs->players[p];
    n = snprintf(out + used, bytes - used, "[player%d]\ngyro = %s\nsensitivity = %d\ninvert_x = %s\ninvert_y = %s\n", p + 1,
                 pref->on ? "on" : "off", pref->sensitivity, pref->invert_x ? "yes" : "no", pref->invert_y ? "yes" : "no");
    if (n < 0 || (size_t)n >= bytes - used) return -1;
    used += (size_t)n;
  }
  return (int)used;
}

int gyro_prefs_load(GyroPrefs *prefs, const char *path) {
  gyro_prefs_defaults(prefs);
  FILE *file = fopen(path, "rb");
  if (!file) return 0;
  char text[4096];
  size_t bytes = fread(text, 1, sizeof text - 1, file);
  fclose(file);
  text[bytes] = 0;
  gyro_prefs_parse(prefs, text);
  return 1;
}

int gyro_prefs_save(const GyroPrefs *prefs, const char *path) {
  char text[2048], temporary[600];
  int length = gyro_prefs_format(prefs, text, sizeof text);
  if (length < 0 || snprintf(temporary, sizeof temporary, "%s.new", path) >= (int)sizeof temporary) return 0;
  FILE *file = fopen(temporary, "wb");
  if (!file) return 0;
  int ok = fwrite(text, 1, (size_t)length, file) == (size_t)length;
  ok = fclose(file) == 0 && ok;
  if (ok) {
    remove(path);  // rename over an existing file isn't allowed everywhere (the Switch's sd card)
    ok = rename(temporary, path) == 0;
  }
  if (!ok) remove(temporary);
  return ok;
}

void gyro_prefs_path(char *out, size_t bytes) {
  const char *word = getenv("WII_RECOMP_GYRO_SETTINGS");
  if (word && *word) {
    snprintf(out, bytes, "%s", word);
    return;
  }
  const char *controllers = getenv("WII_RECOMP_CONTROLLERS");
  const char *slash = controllers ? strrchr(controllers, '/') : 0;
  if (slash) snprintf(out, bytes, "%.*sgyro.ini", (int)(slash - controllers + 1), controllers);
  else snprintf(out, bytes, "gyro.ini");
}

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static GyroPrefs running;
static int running_ready;

static void ready_locked(void) {
  if (!running_ready) gyro_prefs_defaults(&running), running_ready = 1;
}

void gyro_prefs_start(void) {
  char path[512];
  gyro_prefs_path(path, sizeof path);
  GyroPrefs loaded;
  int read = gyro_prefs_load(&loaded, path);
  pthread_mutex_lock(&lock);
  running = loaded, running_ready = 1;
  pthread_mutex_unlock(&lock);
  const GyroPref *p1 = &loaded.players[0];
  fprintf(stderr, "controllers: gyro settings %s %s: player 1 gyro %s, sensitivity %d, invert x %s, y %s\n", read ? "from" : "(defaults; none yet at",
          path, p1->on ? "on" : "off", p1->sensitivity, p1->invert_x ? "yes" : "no", p1->invert_y ? "yes" : "no");
}

GyroPref gyro_prefs_player(int player) {
  pthread_mutex_lock(&lock);
  ready_locked();
  GyroPref pref = player >= 0 && player < GYRO_PREFS_PLAYERS ? running.players[player] : running.players[0];
  pthread_mutex_unlock(&lock);
  return pref;
}

void gyro_prefs_set_player(int player, const GyroPref *pref) {
  if (player < 0 || player >= GYRO_PREFS_PLAYERS) return;
  pthread_mutex_lock(&lock);
  ready_locked();
  running.players[player] = *pref;
  pthread_mutex_unlock(&lock);
}

int gyro_prefs_save_running(void) {
  char path[512];
  gyro_prefs_path(path, sizeof path);
  pthread_mutex_lock(&lock);
  ready_locked();
  GyroPrefs copy = running;
  pthread_mutex_unlock(&lock);
  int ok = gyro_prefs_save(&copy, path);
  fprintf(stderr, "controllers: gyro settings %s %s\n", ok ? "saved to" : "could NOT be saved to", path);
  return ok;
}
