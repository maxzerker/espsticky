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

bool readQuantity(const char *field, float scale, int &target) {
  if (!*field) return true;
  char *end = nullptr;
  const float value = strtof(field, &end);
  if (end == field || *end || !isfinite(value) || fabsf(value) > 3000000) return false;
  target = lroundf(value * scale);
  return true;
}

bool readNonNegativeTenths(const char *field, int &target) {
  return field && (!*field || (*field >= '0' && *field <= '9' && readQuantity(field, 10, target)));
}

bool readIdentifier(const char *text, uint64_t &value) {
  value = parseHomeAssistantIdentifier(text);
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

bool parseRooms(char *&body, HomeTiles &home) {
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
  return true;
}

bool parseReadings(char *line, int *values, int count, int maxValue) {
  for (int i = 0; i < count; ++i) {
    const char *field = i == count - 1 ? line : takeField(line, ',');
    if (!field) return false;
    if (strcmp(field, "-") == 0) values[i] = kUnavailableReading;
    else if (!readCount(field, maxValue, values[i])) return false;
  }
  return true;
}

bool parseSolarDay(char *&body, SolarDay &day) {
  char *header = takeField(body, '\n');
  if (!header || strncmp(header, "solar\t", 6) != 0) return false;
  header += 6;
  const char *date = takeField(header, '\t');
  int parsedDate = 0;
  if (!date || !readCount(date, 99991231, parsedDate) || parsedDate < 19700101) return false;
  if (strcmp(header, "0") == 0) {
    // Recorder is still preparing this day. Keep the previous readings for the same date.
    if (day.date != static_cast<uint32_t>(parsedDate)) day.slots = 0;
    day.date = parsedDate;
    return true;
  }
  const char *slotsField = takeField(header, '\t');
  int slots = 0;
  if (!slotsField || !readCount(slotsField, kSolarDaySlots, slots) || !slots) return false;
  int previousTick = 0;
  for (int i = 0; i < 3; ++i) {
    const char *field = i == 2 ? header : takeField(header, '\t');
    int tick = 0;
    if (!field || !readCount(field, slots - 1, tick) || tick <= previousTick) return false;
    day.ticks[i] = previousTick = tick;
  }
  char *totals = takeField(body, '\n');
  if (!totals || !parseReadings(totals, day.estimatedTenths, 3, 30000000)) return false;
  for (auto &series : day.watts) {
    char *line = takeField(body, '\n');
    if (!line || !parseReadings(line, series, slots, 3000000)) return false;
  }
  day.date = parsedDate;
  day.slots = slots;
  return true;
}
void resetReadings(DashboardData &data) {
  data.solarWatts = data.homeWatts = data.backupWatts = data.batteryWatts = kUnavailableReading;
  data.producedTenths = data.loadTenths = data.importTenths = data.exportTenths = data.evSessionTenths = kUnavailableReading;
  data.batteryChargeTenths = data.batteryDischargeTenths = data.gridVoltageTenths = data.gridFrequencyTenths = kUnavailableReading;
  data.weatherHighTenths = data.weatherLowTenths = kUnavailableReading;
  data.haGrid = data.haTotalLoad = data.haImport = data.haExport = kUnavailableReading;
  data.haEvPower = data.haEvCurrentTenths = kUnavailableReading;
  data.homeBatterySoc = data.batteryEtaMinutes = data.haEvCharging = -1;
  data.batteryTargetHundredths = -1;
  data.haEvStatus[0] = data.haEvMode[0] = data.haWeather[0] = '\0';
  data.haWeatherIcon = false;
  data.haCategories = kAllMappingCategories;
}

bool parseReadingsSection(char *&body, DashboardData &result) {
  char *fields[20];
  for (auto &field : fields) {
    field = body;
    char *newline = strchr(body, '\n');
    if (!newline) return false;
    *newline = '\0';
    body = newline + 1;
  }
  if (strcmp(fields[0], "1") != 0) return false;
  const auto previousCategories = result.haCategories;
  resetReadings(result);
  constexpr char categoriesTag[] = "categories\t";
  if (strncmp(body, categoriesTag, sizeof(categoriesTag) - 1) == 0) {
    const char *line = takeField(body, '\n');
    int active = 0;
    if (!line || !readCount(line + sizeof(categoriesTag) - 1, kAllMappingCategories, active)) return false;
    result.haCategories = active;
  }
  constexpr char importTodayTag[] = "import_today\t";
  if (strncmp(body, importTodayTag, sizeof(importTodayTag) - 1) == 0) {
    const char *line = takeField(body, '\n');
    if (!line || !readNonNegativeTenths(line + sizeof(importTodayTag) - 1, result.importTenths)) return false;
  }
  constexpr char powerDetailsTag[] = "power_details\t";
  if (strncmp(body, powerDetailsTag, sizeof(powerDetailsTag) - 1) == 0) {
    char *line = takeField(body, '\n');
    if (!line) return false;
    char *value = line + sizeof(powerDetailsTag) - 1;
    if (!readNonNegativeTenths(takeField(value, '\t'), result.batteryChargeTenths) ||
        !readNonNegativeTenths(takeField(value, '\t'), result.batteryDischargeTenths) ||
        !readNonNegativeTenths(takeField(value, '\t'), result.gridVoltageTenths) ||
        !readNonNegativeTenths(value, result.gridFrequencyTenths)) return false;
  }
  constexpr char batteryEtaTag[] = "battery_eta\t";
  if (strncmp(body, batteryEtaTag, sizeof(batteryEtaTag) - 1) == 0) {
    char *line = takeField(body, '\n');
    if (!line) return false;
    char *value = line + sizeof(batteryEtaTag) - 1;
    const char *minutes = takeField(value, '\t');
    if (!minutes) minutes = value;
    else if (*value && !readCount(value, 10000, result.batteryTargetHundredths)) return false;
    if (*minutes && !readCount(minutes, 1000000, result.batteryEtaMinutes)) return false;
    if (result.batteryTargetHundredths >= 0 && result.batteryEtaMinutes < 0) return false;
  }
  constexpr char weatherRangeTag[] = "weather_range\t";
  if (strncmp(body, weatherRangeTag, sizeof(weatherRangeTag) - 1) == 0) {
    char *line = takeField(body, '\n');
    if (!line) return false;
    char *value = line + sizeof(weatherRangeTag) - 1;
    const char *high = takeField(value, '\t');
    if (!high || !*high || !*value || !readQuantity(high, 1, result.weatherHighTenths) ||
        !readQuantity(value, 1, result.weatherLowTenths) || result.weatherLowTenths < -1000 ||
        result.weatherHighTenths > 1000 || result.weatherLowTenths > result.weatherHighTenths) return false;
  }
  constexpr uint8_t historyFlags = static_cast<uint8_t>(MappingCategory::SolarLoad) | static_cast<uint8_t>(MappingCategory::Grid);
  if (((previousCategories ^ result.haCategories) & historyFlags) != 0) {
    result.solarDay.slots = 0;
    result.solarDay.date = 0;
    result.haSolarRevision = 0;
  }
  struct Quantity { int field; int *target; float scale; };
  const Quantity quantities[] = {
      {1, &result.solarWatts, 1}, {2, &result.haTotalLoad, 1}, {3, &result.homeWatts, 1},
      {4, &result.backupWatts, 1}, {5, &result.haGrid, 1}, {6, &result.haImport, 1},
      {7, &result.haExport, 1}, {8, &result.homeBatterySoc, 1}, {9, &result.batteryWatts, 1},
      {11, &result.haEvPower, 1}, {15, &result.haEvCurrentTenths, 10}, {16, &result.evSessionTenths, 10},
      {17, &result.producedTenths, 10}, {18, &result.loadTenths, 10}, {19, &result.exportTenths, 10},
  };
  for (const auto &quantity : quantities) {
    if (!readQuantity(fields[quantity.field], quantity.scale, *quantity.target)) return false;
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
  return true;
}

bool parseDelta(char *body, DashboardData &result, bool refreshSettings) {
  bool readings = false;
  bool rooms = false;
  bool solar = false;
  while (*body) {
    char *header = takeField(body, '\n');
    if (!header) return false;
    const char *section = takeField(header, '\t');
    uint64_t revision = 0;
    if (!section || !readIdentifier(header, revision)) return false;
    if (strcmp(section, "readings") == 0 && !readings) {
      if (!parseReadingsSection(body, result)) return false;
      result.haReadingsRevision = revision;
      readings = true;
    } else if (strcmp(section, "rooms") == 0 && !rooms) {
      if (!parseRooms(body, result.homeTiles)) return false;
      result.haRoomsRevision = revision;
      result.haRoomSupport = rooms = true;
    } else if (strcmp(section, "solar") == 0 && !solar) {
      if (!parseSolarDay(body, result.solarDay)) return false;
      result.haSolarRevision = revision;
      solar = true;
    } else return false;
  }
  return result.haReadingsRevision && (refreshSettings ? readings && rooms : readings || rooms || solar);
}
}  // namespace

uint64_t parseHomeAssistantIdentifier(const char *text) {
  if (!text || strlen(text) != 16 || strspn(text, "0123456789abcdef") != 16) return 0;
  return strtoull(text, nullptr, 16);
}

void clearHomeAssistantReadings(DashboardData &data) {
  data.homeAssistant = true;
  data.sampleFeedOnline = false;
  resetReadings(data);
  data.haRoomSupport = false;
  data.homeTiles.roomCount = 0;
  data.solarDay.date = 0;
  data.solarDay.slots = 0;
  data.haReadingsRevision = data.haRoomsRevision = data.haSolarRevision = 0;
  data.haSettingsRevision = data.haPendingBeep = data.haBeepAck = 0;
}

bool parseHomeAssistantSnapshot(char *body, DashboardData &data, bool solarHistory, uint64_t settingsRevision) {
  // The decoder runs on the Arduino loop. Keep the staging area off its stack and apply a response atomically.
  static DashboardData result;
  result = data;
  const bool refreshSettings = settingsRevision && settingsRevision != result.haSettingsRevision;
  if (refreshSettings) {
    result.haSettingsRevision = settingsRevision;
    result.haSolarRevision = 0;
    result.solarDay.date = 0;
    result.solarDay.slots = 0;
  }
  constexpr char deltaMarker[] = "delta\t1\n";
  if (strncmp(body, deltaMarker, sizeof(deltaMarker) - 1) == 0) {
    if (!parseDelta(body + sizeof(deltaMarker) - 1, result, refreshSettings)) return false;
  } else {
    if (!parseReadingsSection(body, result)) return false;
    result.haReadingsRevision = result.haRoomsRevision = result.haSolarRevision = 0;
    result.haRoomSupport = strncmp(body, "rooms\t", 6) == 0;
    if (result.haRoomSupport) {
      if (!parseRooms(body, result.homeTiles)) return false;
    } else result.homeTiles.roomCount = 0;
    if (*body) {
      if (!parseSolarDay(body, result.solarDay) || *body) return false;
    } else if (solarHistory) {
      result.solarDay.date = 0;
      result.solarDay.slots = 0;
    }
  }
  result.homeAssistant = true;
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
