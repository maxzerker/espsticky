#pragma once

#include <Seeed_GFX.h>
#include "DashboardModel.h"

struct Box {
  int x, y, w, h;
  int right() const { return x + w; }
  int bottom() const { return y + h; }
  bool contains(int px, int py) const {
    return px >= x && px < right() && py >= y && py < bottom();
  }
};

inline Box rotateBox(Box box, int width, int height, uint8_t turns) {
  switch (turns & 3) {
    case 1: return {height - box.bottom(), box.x, box.h, box.w};
    case 2: return {width - box.right(), height - box.bottom(), box.w, box.h};
    case 3: return {box.y, width - box.right(), box.h, box.w};
    default: return box;
  }
}

enum class Action : uint8_t {
  None, Page, SolarView, History, Outlook, Close, Charger, ChargeMode,
  EditCurrent, PickCurrent, ApplyCurrent, Rotation, BatterySaver, Weather, SampleLoad, Sleep, DisplayMode,
  TouchBeep, WakeChime, LiveDemo, ConfirmCharge, SleepChime, AutoStandby, WifiSetup,
  WifiOption, WifiKey, WifiNetwork, SettingsPage, EditStandbyPeriod, StandbyPeriod, EditStandbyWake, StandbyWake,
  HomeAssistant, HaDigit, HaErase, HaSubmit, HaCancel, HomeRooms, HomeRoom, HomeFilter,
  HomePage, HomeControl, ConfirmHomeControl, RetryHomeAssistant, EditHomePower, HomePower, HomeToday, HomeExpand
};

struct TouchTarget {
  Box box;
  Box tapArea;
  Action action;
  uint8_t value;
  bool focusable;
};

class DashboardUi {
 public:
  explicit DashboardUi(Seeed_GFX &display) : display_(display) {}
  void paint(const DashboardData &data, const Settings &settings, const ViewState &view,
             const WifiSetupView &wifi, const HomeAssistantPairView &pairing);
  TouchTarget hit(int x, int y) const;
  TouchTarget target(int index) const;
  int moveFocus(int index, int step) const;
  bool contentSwipeArea(int x, int y) const { return body_.contains(x, y); }
  bool homeSwipeArea(int x, int y) const { return homeTilesBox_.contains(x, y); }

 private:
  Seeed_GFX &display_;
  TouchTarget targets_[56]{};
  int count_ = 0;
  bool portrait_ = false;
  bool grayscale_ = false;
  bool fastDisplay_ = false;
  int width_ = 800;
  int height_ = 480;
  Box body_{};
  Box weatherButton_{};
  Box homeTilesBox_{};

  uint16_t gray(uint8_t level, uint16_t monochrome) const;
  uint16_t white() const;
  void weatherShade(Box box, uint8_t level);
  void add(Box box, Action action, uint8_t value = 0, bool focusable = true, Box tapArea = {});
  void text(const char *value, int x, int y, uint8_t font,
            uint8_t align = TL_DATUM, uint16_t color = TFT_BLACK, uint8_t scale = 1);
  void bold(const char *value, int x, int y, uint8_t align, uint16_t color = TFT_BLACK, bool large = false);
  void compactBold(const char *value, int x, int y, uint8_t align, uint16_t color = TFT_BLACK);
  void fittedBold(const char *value, Box box, bool large = false, uint16_t ink = TFT_BLACK,
                  bool centered = false);
  void button(Box box, const char *label, bool selected, Action action,
              uint8_t value = 0, bool enabled = true, Box tapArea = {});
  void number(const char *value, const char *unit, int x, int y, uint16_t color, uint8_t font = 6);
  void power(int watts, int x, int y, uint8_t align = TL_DATUM, uint16_t color = TFT_BLACK);
  void percentage(int value, int x, int y, uint8_t font, uint8_t align, uint16_t ink);
  void batteryIcon(int soc, int x, int y, int width, uint16_t ink, uint16_t paper);
  void homeBattery(Box box, const DashboardData &data, uint16_t ink, uint16_t paper);
  void header(const DashboardData &data, bool sleeping);
  void navigation(Page page);
  void home(const DashboardData &data, const ViewState &view, HomePowerMode mode);
  void homeArtwork(Box box, Weather weather);
  void homePowerDetails(Box live, Box daily, const DashboardData &data, bool gridNow,
                        const char *gridLabel, int gridWatts, uint16_t ink);
  void powerMetric(Box box, const char *label, const char *value, uint16_t ink = TFT_BLACK);
  void homeWeather(const DashboardData &data, bool showIcon, uint16_t ink, uint16_t paper);
  void homeBatteryToday(const DashboardData &data);
  void homePowerPicker(HomePowerMode mode);
  void homeRoomTiles(Box house, const DashboardData &data, const ViewState &view, bool powerCardAvailable);
  void homeRoomPicker(const HomeTiles &tiles, uint64_t selected);
  void homeConfirmation(const DashboardData &data, const ViewState &view);
  void solar(const DashboardData &data, const ViewState &view);
  void flow(Box box, const DashboardData &data);
  void today(Box box, const DashboardData &data, History history);
  void liveToday(Box box, const DashboardData &data, History history);
  void ev(const DashboardData &data);
  void settingsPage(const DashboardData &data, const Settings &settings, const ViewState &view);
  void settingsDots(Box pager, SettingsPage active);
  void standbyPeriodPicker(uint16_t seconds);
  void standbyWakePicker(StandbyWake wake);
  void currentPicker(const DashboardData &data, uint8_t current);
  void chargeConfirmation(const DashboardData &data, bool start);
  void outlook(const DashboardData &data);
  void wifiSetup(const WifiSetupView &wifi);
  void homeAssistantPairing(const HomeAssistantPairView &pairing);
  void weatherIcon(Weather weather, int x, int y, uint16_t ink, uint16_t paper);
};
