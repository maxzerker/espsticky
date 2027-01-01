#include "StickySnapshot.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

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
  if (*body || strcmp(fields[0], "1") != 0) return false;

  DashboardData result = data;
  clearHomeAssistantReadings(result);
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
