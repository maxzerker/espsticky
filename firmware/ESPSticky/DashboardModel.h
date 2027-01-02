#pragma once

#include <stdint.h>
#include <string.h>

enum class Page : uint8_t { Home, Solar, Ev, Settings };
enum class SettingsPage : uint8_t { Device, More };
enum class SolarView : uint8_t { Flow, Today };
enum class HomePowerMode : uint8_t { Auto, Solar, Grid, Count };
enum class History : uint8_t { Production, Load, Export };
enum class Rotation : uint8_t { Degrees0, Degrees90, Degrees180, Degrees270, Auto };
enum class DisplayMode : uint8_t { Monochrome, Fast, Gray4 };
enum class StandbyWake : uint8_t { Off, Motion, DoubleTap, Count };
enum class Weather : uint8_t {
  Sunny, PartlyCloudy, Cloudy, LightRain, Rain, Thunder, Fog, Snow,
  ClearNight, Hail, ThunderRain, Pouring, Sleet, Windy, WindyCloudy, Exceptional, Count
};
enum class MappingCategory : uint8_t { SolarLoad = 1, Grid = 2, Battery = 4, Weather = 8, Ev = 16 };
constexpr uint8_t kAllMappingCategories = 31;

struct WeatherDetail {
  const char *condition;
  const char *name;
  int8_t cloudCover;
  const char *currentConditions;
  const char *outlookLine1;
  const char *outlookLine2;
};

constexpr WeatherDetail kWeather[] = {
    {"sunny", "Sunny", 12, nullptr, "Clear skies favor steady", "solar production."},
    {"partlycloudy", "Partly cloudy", 48, nullptr, "More clouds by 16:00", "may reduce solar output."},
    {"cloudy", "Cloudy", 92, nullptr, "Persistent clouds may", "keep production lower."},
    {"light-rain", "Light rain", 84, nullptr, "Passing showers may", "cause short dips in output."},
    {"rainy", "Rain", 97, nullptr, "Rain clouds may limit", "production this afternoon."},
    {"lightning", "Thunderstorms", 98, nullptr, "Passing storms may", "cause sharp dips in output."},
    {"fog", "Fog", -1, "Low visibility now", "Production may rise", "if the fog clears."},
    {"snowy", "Snow", -1, "Snow showers now", "Snow on the panels", "may reduce production."},
    {"clear-night", "Clear night", -1, "Clear skies after sunset", "Solar production resumes", "after sunrise."},
    {"hail", "Hail", -1, "Hail showers now", "Storm clouds may", "reduce production."},
    {"lightning-rainy", "Thunder & rain", -1, "Thunder and rain now", "Passing storms may", "cause sharp dips in output."},
    {"pouring", "Heavy rain", -1, "Heavy rain now", "Dense cloud cover may", "keep production low."},
    {"snowy-rainy", "Rain & snow", -1, "Rain and snow now", "Snow on the panels", "may reduce production."},
    {"windy", "Windy", -1, "Strong winds now", "Output depends on", "sunlight and cloud cover."},
    {"windy-variant", "Windy & cloudy", -1, "Wind and clouds now", "Passing clouds may", "vary solar output."},
    {"exceptional", "Exceptional", -1, "Unusual conditions", "Check your weather", "provider for details."},
};
static_assert(sizeof(kWeather) / sizeof(kWeather[0]) == static_cast<uint8_t>(Weather::Count),
              "Every weather condition needs a display entry");

constexpr uint8_t kCurrentPresets[] = {6, 8, 10, 13, 16};
constexpr int kHistoryPoints = 14;
constexpr int kSolarDaySlots = 112;
constexpr int kSampleSolarWatts = 6180;
constexpr int kSampleHomeWatts = 900;
constexpr int kSampleBackupWatts = 360;
constexpr int kSampleBatteryWatts = 820;
constexpr int kSampleBatterySoc = 64;
constexpr uint8_t kSampleEvRequestAmps = 16;
constexpr int kUnavailableReading = INT32_MIN;
constexpr int kHomeRoomLimit = 8;
constexpr int kHomeTileLimit = 48;

enum class HomeTileKind : uint8_t { Sensor, Switch, Button };
enum class HomeVerb : uint8_t { None, TurnOn, TurnOff, Press };
enum class HomeActionResult : uint8_t { Confirm, Sending, Sent, Offline, Rejected, NoReply };

struct HomeTile {
  uint64_t id;
  HomeTileKind kind;
  char label[25];
  char value[23];

  HomeVerb verb() const {
    if (kind == HomeTileKind::Button && strcmp(value, "Unavailable") != 0) return HomeVerb::Press;
    if (kind != HomeTileKind::Switch) return HomeVerb::None;
    if (strcmp(value, "On") == 0) return HomeVerb::TurnOff;
    if (strcmp(value, "Off") == 0) return HomeVerb::TurnOn;
    return HomeVerb::None;
  }
};

struct HomeRoom {
  uint64_t id;
  char label[25];
  uint8_t first;
  uint8_t count;
};

struct HomeTiles {
  HomeRoom rooms[kHomeRoomLimit]{};
  HomeTile tiles[kHomeTileLimit]{};
  uint8_t roomCount = 0;

  const HomeRoom *room(uint64_t id) const {
    if (!roomCount) return nullptr;
    for (int i = 0; i < roomCount; ++i) if (rooms[i].id == id) return &rooms[i];
    return &rooms[0];
  }

  const HomeTile *control(uint64_t id) const {
    if (!id || !roomCount) return nullptr;
    const auto &last = rooms[roomCount - 1];
    for (int i = 0; i < last.first + last.count; ++i) if (tiles[i].id == id) return &tiles[i];
    return nullptr;
  }

  int visible(const HomeRoom &room, bool controls, uint8_t (&indices)[kHomeTileLimit]) const {
    int count = 0;
    for (int i = room.first; i < room.first + room.count; ++i) {
      if ((tiles[i].kind != HomeTileKind::Sensor) == controls) indices[count++] = i;
    }
    return count;
  }
};

struct SolarDay {
  uint32_t date = 0;
  uint8_t slots = 0;
  uint8_t ticks[3]{}; // Positions of 06:00, 12:00 and 18:00 in local time.
  int estimatedTenths[3]{};
  int watts[3][kSolarDaySlots]{};
};

struct DashboardData {
  int solarWatts = kSampleSolarWatts;
  int homeWatts = kSampleHomeWatts;    // Main circuits, excluding the separately measured loads.
  int backupWatts = kSampleBackupWatts;
  int batteryWatts = kSampleBatteryWatts; // Positive while charging, negative while discharging.
  int homeBatterySoc = kSampleBatterySoc;
  int batteryEtaMinutes = -1;
  int batteryTargetHundredths = -1;
  int32_t batteryEstimateUtcMinute = 0;
  int stickyBatterySoc = -1;
  int32_t stickyUtcMinute = 0;
  int16_t stickyUtcOffsetMinutes = 0;
  char stickyDateTime[24] = "RTC not set";
  int16_t stickyTemperatureTenths = 0;
  int8_t stickyHumidity = -1;
  char wifiSsid[33] = {};
  int wifiRssi = 0;
  bool sampleFeedOnline = false;
  bool sampleHomeEnabled = true;
  bool sampleBackupEnabled = true;
  int producedTenths = 363;
  int loadTenths = 292;
  int importTenths = 82;
  int exportTenths = 58;
  int batteryChargeTenths = 86;
  int batteryDischargeTenths = 34;
  int gridVoltageTenths = 2314;
  int gridFrequencyTenths = 500;
  int weatherHighTenths = kUnavailableReading;
  int weatherLowTenths = kUnavailableReading;
  int evSessionTenths = 74;
  bool evCharging = true;
  bool evPvSurplus = false;
  uint8_t evLimit = 16;
  uint8_t evRequestAmps = kSampleEvRequestAmps;
  Weather weather = Weather::PartlyCloudy;
  bool homeAssistant = false;
  bool haRoomSupport = false;
  bool haWeatherIcon = false;
  uint8_t haCategories = kAllMappingCategories;
  int haTotalLoad = kUnavailableReading;
  int haGrid = kUnavailableReading;
  int haImport = kUnavailableReading;
  int haExport = kUnavailableReading;
  int haEvPower = kUnavailableReading;
  int haEvCurrentTenths = kUnavailableReading;
  int8_t haEvCharging = -1;
  char haWeather[32] = {};
  char haEvStatus[32] = {};
  char haEvMode[32] = {};
  uint64_t haReadingsRevision = 0;
  uint64_t haRoomsRevision = 0;
  uint64_t haSolarRevision = 0;
  uint64_t haSettingsRevision = 0;
  uint64_t haPendingBeep = 0;
  uint64_t haBeepAck = 0;
  HomeTiles homeTiles;
  SolarDay solarDay;

  bool categoryEnabled(MappingCategory category) const {
    return !homeAssistant || (haCategories & static_cast<uint8_t>(category)) != 0;
  }
  bool weatherAvailable() const {
    return categoryEnabled(MappingCategory::Weather) && (!homeAssistant || haWeather[0]);
  }
  bool historyEnabled(History history) const {
    return categoryEnabled(history == History::Export ? MappingCategory::Grid : MappingCategory::SolarLoad);
  }

  int chargerAmps() const {
    if (!evCharging) return 0;
    const int requested = evRequestAmps < evLimit ? evRequestAmps : evLimit;
    if (!evPvSurplus) return requested;
    // The sample charger is single phase at 230 V, with 6 A as its minimum.
    const int surplusAmps = (solarWatts - homeWatts - backupWatts - batteryWatts) / 230;
    if (surplusAmps < kCurrentPresets[0]) return 0;
    return surplusAmps < requested ? surplusAmps : requested;
  }
  int chargerWatts() const { return homeAssistant ? haEvPower : chargerAmps() * 230; }
  int loadWatts() const { return homeAssistant ? haTotalLoad : homeWatts + backupWatts + chargerWatts(); }
  int gridWatts() const { return homeAssistant ? haGrid : solarWatts - loadWatts() - batteryWatts; }
  const char *chargerStatus() const {
    if (homeAssistant) {
      if (haEvStatus[0]) return haEvStatus;
      if (haEvCharging >= 0) return haEvCharging ? "Charging" : "Not charging";
      if (haEvPower != kUnavailableReading) return haEvPower > 0 ? "Charging" : "Idle";
      return "Unavailable";
    }
    if (!evCharging) return "Stopped";
    return chargerAmps() ? "Charging" : "Waiting for surplus";
  }
};

// Sample points in watts, with an identical scale for all three views.
constexpr uint16_t kHistoryWatts[][kHistoryPoints] = {
    {320, 640, 1440, 2000, 2800, 4080, 4960, 5760, 6400, 6720, 6320, 6080, 5920, 6180},
    {1200, 1120, 1200, 1280, 1440, 1520, 1600, 4320, 4560, 4880, 4400, 4480, 4720, 4940},
    {0, 0, 0, 0, 400, 1200, 1600, 1280, 1120, 960, 880, 800, 880, 420},
};

constexpr const char *kPageNames[] = {"Home", "Solar", "EV", "Settings"};
constexpr const char *kRotationNames[] = {"0", "90", "180", "270", "Auto"};
constexpr const char *kDisplayModeNames[] = {"B&W", "Fast", "Gray4"};
constexpr const char *kStandbyWakeNames[] = {"Off", "Motion", "Double tap"};
constexpr uint16_t kDefaultStandbySeconds = 60;
constexpr uint16_t kStandbyPeriodsSeconds[] = {30, 60, 120, 300, 600, 900};

struct Settings {
  Rotation rotation = Rotation::Degrees0;
  bool batterySaver = true;
  bool autoStandby = true;
  uint16_t standbySeconds = kDefaultStandbySeconds;
  StandbyWake standbyWake = StandbyWake::Off;
  DisplayMode displayMode = DisplayMode::Fast;
  HomePowerMode homePowerMode = HomePowerMode::Auto;
  bool touchBeep = false;
  bool wakeChime = false;
  bool sleepChime = true;
};

enum class Modal : uint8_t { None, Outlook, CurrentLimit, ConfirmStartCharge, ConfirmStopCharge, WifiSetup, StandbyPeriod, StandbyWake, HomeAssistant, HomeRooms, HomeAction, HomePower, HomeToday };

struct HomeAssistantPairView {
  char code[7] = {};
  bool connecting = false;
  const char *message = nullptr;
};

struct WifiCandidate {
  char ssid[33] = {};
  int rssi = 0;
  bool secured = true;
};

enum class WifiStage : uint8_t { Scanning, Networks, HiddenName, Password, Connecting, FeedMissing };
enum class WifiControl : uint8_t {
  Scan, Previous, Next, Hidden, Back, Shift, Symbols, Space, Erase, Clear, Reveal, Accept, Done, Retry
};

struct WifiSetupView {
  WifiCandidate networks[16];
  uint8_t count = 0;
  uint8_t page = 0;
  WifiStage stage = WifiStage::Scanning;
  char ssid[33] = {};
  char input[65] = {};
  const char *message = nullptr;
  bool secured = true;
  bool hidden = false;
  bool uppercase = false;
  bool symbols = false;
  bool reveal = false;
};
constexpr int kWifiNetworksPerPage = 4;

struct ViewState {
  Page page = Page::Home;
  SettingsPage settingsPage = SettingsPage::Device;
  SolarView solarView = SolarView::Flow;
  History history = History::Production;
  Modal modal = Modal::None;
  uint8_t draftAmps = 16;
  int focused = -1;
  bool sleeping = false;
  bool liveDemo = false;
  uint64_t homeRoom = 0;
  uint64_t homeControl = 0;
  uint8_t homePage = 0;
  bool homeControls = false;
  bool homeExpanded = false;
  HomeVerb homeVerb = HomeVerb::None;
  HomeActionResult homeActionResult = HomeActionResult::Confirm;
};

constexpr int homeTilesPerPage(bool expanded) { return expanded ? 6 : 4; }

inline int homePageCount(int tiles, bool expanded) {
  const int pageSize = homeTilesPerPage(expanded);
  return (tiles + pageSize - 1) / pageSize;
}
