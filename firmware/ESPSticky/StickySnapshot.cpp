#include "StickySnapshot.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {
char *takeField(char *&cursor, char separator) {
  char *end = strchr(cursor, separator);
  if (!end) return nullptr;
  *end = '\0';
  char *field = cursor;
  cursor = end + 1;
  return field;
}

bool readCount(const char *text, int maximum, int &value) {
  char *end = nullptr;
  const long count = strtol(text, &end, 10);
  if (end == text || *end || count < 0 || count > maximum) return false;
  value = count;
  return true;
}

bool readIdentifier(const char *text, uint64_t &value) {
  if (strlen(text) != 16 || strspn(text, "0123456789abcdef") != 16) return false;
  value = strtoull(text, nullptr, 16);
  return value != 0;
}

template <size_t Size>
bool readText(const char *text, char (&value)[Size]) {
  const size_t length = strlen(text);
  if (!length || length >= Size) return false;
  for (const char *c = text; *c; ++c) if (*c < ' ' || *c > '~') return false;
  memcpy(value, text, length + 1);
  return true;
}

bool parseRooms(char *body, HomeTiles &home) {
  if (!*body) return true; // Readings from an integration installed before room configuration.
  char *header = takeField(body, '\n');
  if (!header || strncmp(header, "rooms\t", 6) != 0) return false;
  int rooms = 0;
  if (!readCount(header + 6, kHomeRoomLimit, rooms)) return false;
  int first = 0;
  for (int i = 0; i < rooms; ++i) {
    char *line = takeField(body, '\n');
    if (!line) return false;
    char *identifier = takeField(line, '\t');
    char *label = takeField(line, '\t');
    auto &room = home.rooms[i];
    int count = 0;
    if (!identifier || !label || !readIdentifier(identifier, room.id) ||
        !readText(label, room.label) || !readCount(line, kHomeTileLimit - first, count)) return false;
    room.first = first;
    room.count = count;
    for (int j = 0; j < count; ++j) {
      line = takeField(body, '\n');
      if (!line) return false;
      const char *kind = takeField(line, '\t');
      identifier = takeField(line, '\t');
      label = takeField(line, '\t');
      auto &tile = home.tiles[first++];
      if (!kind || !identifier || !label || strlen(kind) != 1 ||
          !readText(label, tile.label) || !readText(line, tile.value)) return false;
      if (*kind == 'r' && !*identifier) {
        tile.kind = HomeTileKind::Sensor;
        tile.id = 0;
      } else if ((*kind == 'b' || *kind == 's') && readIdentifier(identifier, tile.id)) {
        tile.kind = *kind == 'b' ? HomeTileKind::Button : HomeTileKind::Switch;
      } else return false;
    }
  }
  home.roomCount = rooms;
  return *body == '\0';
}
}

void clearHomeAssistantReadings(DashboardData &data) {
  data.homeAssistant = true;
  data.sampleFeedOnline = false;
  data.solarWatts = data.homeWatts = data.backupWatts = data.batteryWatts = kUnavailableReading;
  data.producedTenths = data.loadTenths = data.exportTenths = data.evSessionTenths = kUnavailableReading;
  data.haGrid = data.haTotalLoad = data.haImport = data.haExport = kUnavailableReading;
  data.haEvPower = data.haEvCurrentTenths = kUnavailableReading;
  data.homeBatterySoc = data.haEvCharging = -1;
  data.haEvStatus[0] = data.haEvMode[0] = data.haWeather[0] = '\0';
  data.haWeatherIcon = false;
  data.haRoomSupport = false;
  data.homeTiles.roomCount = 0;
}

bool parseHomeAssistantSnapshot(char *body, DashboardData &data) {
  char *fields[20];
  for (auto &field : fields) {
    field = body;
    char *newline = strchr(body, '\n');
    if (!newline) return false;
    *newline = '\0';
    body = newline + 1;
  }
  if (strcmp(fields[0], "1") != 0) return false;

  // The decoder runs on the Arduino loop. Keep the full staging area off its stack.
  static DashboardData result;
  result = data;
  clearHomeAssistantReadings(result);
  result.haRoomSupport = *body != '\0';
  if (!parseRooms(body, result.homeTiles)) return false;
  struct Quantity { int field; int *target; float scale; };
  const Quantity quantities[] = {
      {1, &result.solarWatts, 1}, {2, &result.haTotalLoad, 1}, {3, &result.homeWatts, 1},
      {4, &result.backupWatts, 1}, {5, &result.haGrid, 1}, {6, &result.haImport, 1},
      {7, &result.haExport, 1}, {8, &result.homeBatterySoc, 1}, {9, &result.batteryWatts, 1},
      {11, &result.haEvPower, 1}, {15, &result.haEvCurrentTenths, 10}, {16, &result.evSessionTenths, 10},
      {17, &result.producedTenths, 10}, {18, &result.loadTenths, 10}, {19, &result.exportTenths, 10},
  };
  for (const auto &quantity : quantities) {
    const char *field = fields[quantity.field];
    if (!*field) continue;
    char *end = nullptr;
    const float value = strtof(field, &end);
    if (end == field || *end || !isfinite(value) || fabsf(value) > 3000000) return false;
    *quantity.target = lroundf(value * quantity.scale);
  }
  if (result.homeBatterySoc < -1 || result.homeBatterySoc > 100) return false;
  if (*fields[13]) {
    if (!strcmp(fields[13], "0")) result.haEvCharging = 0;
    else if (!strcmp(fields[13], "1")) result.haEvCharging = 1;
    else return false;
  }
  struct TextField { int field; char (&target)[32]; };
  const TextField labels[] = {{10, result.haWeather}, {12, result.haEvStatus}, {14, result.haEvMode}};
  for (const auto &label : labels) {
    const size_t length = strlen(fields[label.field]);
    if (length >= sizeof(label.target)) return false;
    for (const char *c = fields[label.field]; *c; ++c) if (*c < ' ' || *c > '~') return false;
    memcpy(label.target, fields[label.field], length + 1);
  }
  struct Condition { const char *name; Weather icon; };
  constexpr Condition conditions[] = {
      {"sunny", Weather::Sunny}, {"partlycloudy", Weather::PartlyCloudy}, {"cloudy", Weather::Cloudy},
      {"light-rain", Weather::LightRain}, {"rainy", Weather::Rain}, {"pouring", Weather::Rain},
      {"lightning", Weather::Thunder}, {"lightning-rainy", Weather::Thunder}, {"fog", Weather::Fog},
      {"snowy", Weather::Snow}, {"snowy-rainy", Weather::Snow},
  };
  for (const auto &condition : conditions) {
    if (strcmp(result.haWeather, condition.name) != 0) continue;
    result.weather = condition.icon;
    result.haWeatherIcon = true;
    break;
  }
  result.sampleFeedOnline = true;
  data = result;
  return true;
}

void loadSampleHomeRooms(HomeTiles &home) {
  constexpr HomeRoom rooms[] = {{1, "Living room", 0, 10}, {2, "Kitchen", 10, 4}};
  constexpr auto sensor = HomeTileKind::Sensor;
  constexpr auto toggle = HomeTileKind::Switch;
  constexpr auto button = HomeTileKind::Button;
  constexpr HomeTile tiles[] = {
      {0, sensor, "Temperature", "22.8 C"}, {0, sensor, "Humidity", "58%"},
      {0, sensor, "Front door", "Closed"}, {0, sensor, "Light level", "245 lx"},
      {0, sensor, "Air quality", "425 ppm"}, {1, toggle, "Floor lamp", "On"},
      {2, toggle, "Ceiling light", "Off"}, {3, toggle, "Reading lamp", "Off"},
      {4, toggle, "Fan plug", "Off"}, {5, button, "Locate remote", "Press"},
      {0, sensor, "Temperature", "23.4 C"}, {0, sensor, "Window", "Closed"},
      {6, toggle, "Counter light", "On"}, {7, button, "Find timer", "Press"},
  };
  memcpy(home.rooms, rooms, sizeof(rooms));
  memcpy(home.tiles, tiles, sizeof(tiles));
  home.roomCount = sizeof(rooms) / sizeof(rooms[0]);
}
