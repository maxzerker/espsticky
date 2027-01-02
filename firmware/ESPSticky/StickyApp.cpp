#include <Arduino.h>
#include <Preferences.h>
#include <Wire.h>
#include <bb_captouch.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <panel/Panel_EPaper.h>
#include <runtime/ProductCatalog.h>
#include <algorithm>
#include <iterator>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "DashboardUi.h"
#include "StickyNetwork.h"
#include "StickySnapshot.h"

namespace {
constexpr int kOk = 4;
constexpr int kUp = 5;
constexpr int kDown = 6;
constexpr gpio_num_t kImuInterrupt = GPIO_NUM_7;
constexpr int kButtons[] = {kOk, kUp, kDown};
constexpr uint64_t kButtonMask = (1ULL << kOk) | (1ULL << kUp) | (1ULL << kDown);
constexpr uint64_t kMotionWakeMask = 1ULL << kImuInterrupt;
constexpr int kExternalPower = 9; // HIGH when USB power is present.
constexpr int kTouchSda = 3;
constexpr int kTouchScl = 2;
constexpr gpio_num_t kTouchInterrupt = GPIO_NUM_21;
constexpr int kTouchReset = 41;
constexpr int kTouchEnable = 42;
constexpr uint16_t kTouchCommand = 0x8040;
constexpr uint16_t kTouchGestureCommand = 0x8046;
constexpr uint16_t kTouchConfigStart = 0x8047;
constexpr uint16_t kTouchGesturePulse = 0x8056;
constexpr uint16_t kTouchGestureSwitches = 0x8075;
constexpr uint16_t kTouchConfigChecksum = 0x80FF;
constexpr uint16_t kTouchProductId = 0x8140;
constexpr uint16_t kTouchGestureResult = 0x814B;
constexpr uint16_t kTouchStatus = 0x814E;
constexpr uint8_t kEnterTouchGestureMode = 0x08;
constexpr uint8_t kTouchDoubleTap = 0xCC;
constexpr uint8_t kTouchDoubleTapEnabled = 1U << 1; // Bit 1 of Gesture_Switch2.
constexpr int kPowerHold = 45;
constexpr int kPowerLock = 46;
constexpr int kDisplayEnable = 47;
constexpr int kChargerEnable = 39; // BQ25616 /CE, active low.
constexpr int kMicEnable = 38;
constexpr int kBuzzer = 48;
constexpr int kPowerPins[] = {kPowerHold, kPowerLock, kDisplayEnable, kTouchEnable,
                              kTouchReset, kChargerEnable, kMicEnable, kBuzzer};
constexpr uint8_t kImuAddress = 0x6A;
constexpr uint8_t kImuCtrl3 = 0x12;
constexpr uint8_t kImuWakeSource = 0x1B;
constexpr uint8_t kImuTapConfig = 0x58;
constexpr uint8_t kImuWakeThreshold = 0x5B;
constexpr uint8_t kImuWakeDuration = 0x5C;
constexpr uint8_t kImuInt1Routing = 0x5E;
constexpr uint8_t kImuInt2Routing = 0x5F;
constexpr uint8_t kBatteryGaugeAddress = 0x55;
constexpr uint8_t kBatterySocRegister = 0x2C;
constexpr uint8_t kSht40Address = 0x44;
constexpr uint8_t kSht40Measure = 0xFD;
constexpr uint8_t kRtcAddress = 0x51;
constexpr uint8_t kRtcStopped = 0x20;
constexpr uint8_t kRtcSecondsRegister = 0x02;
constexpr uint32_t kButtonDebounceMs = 35;
constexpr uint32_t kSleepChordMs = 2000;
constexpr uint32_t kTouchPollMs = 16;
constexpr int kTapSlopPixels = 24;
constexpr int kPageSwipePixels = 64;
constexpr uint32_t kImuPollMs = 150;
constexpr uint32_t kBatteryPollMs = 60000;
constexpr uint32_t kClimatePollMs = 60000;
constexpr uint32_t kLiveDemoIntervalMs = 5000;
constexpr uint32_t kStandbyIdleMs = 30000;
constexpr uint32_t kAwakeSyncSeconds = 60;
constexpr uint32_t kHomeAssistantRetryMs[] = {5000, 15000, 30000};
constexpr uint32_t kTestIdleMs = 8000;
constexpr uint32_t kTestSyncSeconds = 15;
constexpr int kMotionDelta = 1500; // Approximately 0.09 g at +/-2 g.
constexpr uint8_t kPartialCleanInterval = 8;
constexpr uint32_t kWifiTypingQuietMs = 450;
constexpr uint32_t kWifiSetupIdleMs = 5 * 60 * 1000;

struct BuzzerNote {
  unsigned int frequency;
  uint16_t durationMs;
};
constexpr BuzzerNote kTouchBeep[] = {{1850, 28}};
constexpr BuzzerNote kHomeAssistantBeep[] = {{1850, 80}, {0, 55}, {1850, 80}};
constexpr BuzzerNote kWakeChime[] = {{880, 52}, {0, 22}, {1175, 63}, {0, 22}, {1319, 95}};
constexpr BuzzerNote kSleepChime[] = {{1319, 52}, {0, 22}, {1175, 63}, {0, 22}, {880, 95}};

struct DemoReading {
  const char *change;
  int solarWatts;
  int homeWatts;
  int backupWatts;
  int batteryWatts;
  uint8_t batterySoc;
  uint8_t evRequestAmps;
};
constexpr DemoReading kLiveDemoReadings[] = {
    {"baseline", kSampleSolarWatts, kSampleHomeWatts, kSampleBackupWatts,
                 kSampleBatteryWatts, kSampleBatterySoc, kSampleEvRequestAmps},
    {"solar",        5900,  900, 360,  820, 64, 16},
    {"loads",        5900, 1320, 420,  820, 64, 16},
    {"battery",      5900, 1320, 420, -480, 63, 16},
    {"EV",           5900, 1320, 420, -480, 63, 11},
    {"same values",  5900, 1320, 420, -480, 63, 11},
    {"all readings", 4060, 1620, 620,  180, 62,  8},
    {"battery SOC",  4060, 1620, 620,  180, 63,  8},
    {"solar",        4680, 1620, 620,  180, 63,  8},
    {"EV",           4680, 1620, 620,  180, 63, 10},
    {"loads",        4680,  960, 390,  180, 63, 10},
    {"all readings", 6510,  850, 330,  850, 64, 13},
};

Seeed_GFX display(Seeed_Product::reTerminal_Sticky);
DashboardUi ui(display);
BBCapTouch touch;
Preferences preferences;
DashboardData data;
Settings settings;
ViewState view;
WifiSetupView wifiSetup;
HomeAssistantPairView haPairing;

struct RetainedDemo {
  uint8_t page;
  SettingsPage settingsPage;
  uint8_t amps;
  uint8_t weather;
  bool charging;
  bool pvSurplus;
  bool homeLoad;
  bool backupLoad;
  uint64_t homeRoom;
  uint8_t homePage;
  bool homeControls;
  bool homeExpanded;
};
RTC_DATA_ATTR RetainedDemo retainedDemo{};
RTC_DATA_ATTR bool rearmWakeOnRelease = false;

struct StandbySnapshot {
  DashboardData data;
  ViewState view;
  DisplayMode displayModeBeforeDemo;
  size_t demoStep;
  uint8_t quarterTurns;
  uint8_t partialUpdates;
  bool testOnUsb;
  bool motionWakeArmed;
  uint8_t touchGestureAddress;
  bool retryTouchWake;
  int64_t timerDeadlineUs;
  bool valid;
};
RTC_DATA_ATTR StandbySnapshot standbySnapshot{};

struct ButtonState {
  bool raw = false;
  bool stable = false;
  uint32_t changedAt = 0;
};
ButtonState buttons[3];

enum class SleepChord : uint8_t { Idle, Holding, Ready };
SleepChord sleepChord = SleepChord::Idle;
uint32_t sleepChordAt = 0;

struct TouchState {
  int x = 0;
  int y = 0;
  int lastX = 0;
  int lastY = 0;
  bool down = false;
  bool canceled = false;
  bool moved = false;
  bool pageSwipe = false;
  uint32_t lastFrame = 0;
};
TouchState gesture;

bool displayReady = false;
bool settingsReady = false;
bool inputArmed = false;
bool imuReady = false;
bool imuRequested = false;
bool haveMotionSample = false;
int lastAcceleration[3] = {};
bool sensorBusReady = false;
bool repaintPending = false;
bool fullRefreshPending = false;
bool homeConfirmationVisible = false;
bool sleepRequested = false;
bool buzzerActive = false;
uint32_t buzzerIdleAt = 0;
uint8_t *previousMonoFrame = nullptr;
bool previousMonoValid = false;
bool panelBaselinePending = false;
bool testStandbyOnUsb = false;
bool wasStandbyEligible = false;
volatile bool standbyButtonPressed = false;
volatile bool standbyTouchInterrupted = false;
uint8_t detectedTouchAddress = 0;
uint8_t baseRotation = 0;
uint8_t buttonsUpOffset = 0;
uint8_t quarterTurns = 0;
uint8_t orientationCandidate = 0;
uint8_t orientationSamples = 0;
uint8_t partialUpdates = 0;
uint32_t lastTouchPoll = 0;
uint32_t lastImuPoll = 0;
uint32_t lastBatteryPoll = 0;
uint32_t nextClimatePoll = 0;
uint32_t lastLiveDemoUpdate = 0;
size_t liveDemoStep = 1; // The first idle sync should show a visible change.
DisplayMode displayModeBeforeDemo = DisplayMode::Fast;
uint32_t nextRtcPoll = 0;
int16_t rtcOffsetMinutes = 0;
uint32_t inputReadyAt = 0;
uint32_t lastActivity = 0;
uint32_t nextSampleSync = 0;
size_t homeAssistantRetryCount = 0;
uint32_t nextKeyboardRedraw = 0;

void setOutput(int pin, uint8_t level) {
  const auto gpio = static_cast<gpio_num_t>(pin);
  gpio_set_level(gpio, level);
  gpio_set_direction(gpio, GPIO_MODE_OUTPUT);
}

template <size_t count>
void playBuzzer(const BuzzerNote (&notes)[count]) {
  if (buzzerActive) return;
  uint32_t duration = 0;
  for (const auto &note : notes) {
    tone(kBuzzer, note.frequency, note.durationMs);
    duration += note.durationMs;
  }
  // Arduino queues the notes on a separate task, including silent intervals.
  buzzerIdleAt = millis() + duration + 20;
  buzzerActive = true;
}

void stopBuzzer() {
  if (!buzzerActive) return;
  noTone(kBuzzer);
  buzzerActive = false;
}

void finishBuzzer() {
  if (!buzzerActive) return;
  const int32_t remaining = static_cast<int32_t>(buzzerIdleAt - millis());
  if (remaining > 0) delay(remaining);
  stopBuzzer();
}

void playPendingHomeAssistantBeep() {
  if (!data.haPendingBeep || buzzerActive) return;
  playBuzzer(kHomeAssistantBeep);
  data.haBeepAck = data.haPendingBeep;
  data.haPendingBeep = 0;
  Serial1.println("Home Assistant beep played");
}

void initializePower(bool keepTouchPowered) {
  // Set the next output levels before releasing holds from a deep-sleep boot.
  setOutput(kPowerHold, HIGH);
  setOutput(kPowerLock, HIGH);
  setOutput(kChargerEnable, LOW);
  setOutput(kTouchEnable, keepTouchPowered ? HIGH : LOW);
  setOutput(kTouchReset, keepTouchPowered ? HIGH : LOW);
  gpio_deep_sleep_hold_dis();
  for (int pin : kPowerPins) gpio_hold_dis(static_cast<gpio_num_t>(pin));
  setOutput(kMicEnable, LOW);
  setOutput(kBuzzer, LOW);
}

bool buttonHeld() {
  for (int pin : kButtons) if (digitalRead(pin) == LOW) return true;
  return false;
}

bool autoStandbyOnBattery() {
  return settings.autoStandby && settings.displayMode == DisplayMode::Fast &&
         (testStandbyOnUsb || digitalRead(kExternalPower) == LOW);
}

bool readRegisters(TwoWire &bus, uint8_t address, uint16_t reg, bool wideReg,
                   uint8_t *buffer, size_t length) {
  bus.beginTransmission(address);
  if (wideReg) bus.write(static_cast<uint8_t>(reg >> 8));
  bus.write(static_cast<uint8_t>(reg));
  if (bus.endTransmission(false) != 0 || bus.requestFrom(address, length) != length) return false;
  for (size_t index = 0; index < length; ++index) buffer[index] = bus.read();
  return true;
}

bool ensureSensorBus() {
  if (!sensorBusReady) {
    sensorBusReady = Wire1.begin(1, 0, 100000);
    if (sensorBusReady) Wire1.setTimeOut(25);
  }
  return sensorBusReady;
}

bool writeImu(uint8_t reg, uint8_t value) {
  Wire1.beginTransmission(kImuAddress);
  Wire1.write(reg);
  Wire1.write(value);
  return Wire1.endTransmission() == 0;
}

void setImuEnabled(bool enabled) {
  orientationSamples = 0;
  haveMotionSample = false;
  if (!enabled) {
    if (imuReady) writeImu(0x10, 0x00);
    imuReady = false;
    return;
  }
  if (!ensureSensorBus()) return;
  uint8_t identity = 0;
  // LSM6DS3TR-C: block-data update and increment on multi-byte reads, +/-2 g at 26 Hz.
  imuReady = readRegisters(Wire1, kImuAddress, 0x0F, false, &identity, 1) && identity == 0x6A &&
             writeImu(kImuCtrl3, 0x44) && writeImu(0x11, 0x00) && writeImu(0x10, 0x20);
  if (!imuReady) Serial1.println("IMU unavailable. Use one of the fixed rotations.");
}

void disarmMotionWake() {
  rtc_gpio_deinit(kImuInterrupt);
  if (!ensureSensorBus()) return;
  writeImu(kImuInt1Routing, 0);
  writeImu(kImuInt2Routing, 0);
  writeImu(kImuTapConfig, 0);
  writeImu(kImuCtrl3, 0x44);
  uint8_t source;
  readRegisters(Wire1, kImuAddress, kImuWakeSource, false, &source, 1);
}

bool armMotionWake() {
  if (!imuReady) setImuEnabled(true);
  if (!imuReady) return false;
  // Active-low, latched acceleration interrupt shares EXT1 polarity with
  // the side buttons. 4 threshold counts are about 125 mg at +/-2 g.
  const bool configured = writeImu(kImuCtrl3, 0x64) && writeImu(kImuWakeThreshold, 0x04) &&
                          writeImu(kImuWakeDuration, 0x20) && writeImu(kImuTapConfig, 0x91) &&
                          writeImu(kImuInt1Routing, 0x20) && writeImu(kImuInt2Routing, 0x20);
  uint8_t source;
  if (configured && rtc_gpio_init(kImuInterrupt) == ESP_OK &&
      rtc_gpio_set_direction(kImuInterrupt, RTC_GPIO_MODE_INPUT_ONLY) == ESP_OK) {
    rtc_gpio_pullup_dis(kImuInterrupt);
    rtc_gpio_pulldown_dis(kImuInterrupt);
    delay(120); // Let the 26 Hz acceleration filter settle before clearing its latch.
    if (readRegisters(Wire1, kImuAddress, kImuWakeSource, false, &source, 1) && rtc_gpio_get_level(kImuInterrupt)) return true;
  }
  disarmMotionWake();
  return false;
}

void updateImuMode() {
  const bool needed = settings.rotation == Rotation::Auto || autoStandbyOnBattery();
  if (imuRequested == needed) return;
  imuRequested = needed;
  setImuEnabled(needed);
}

void requestPaint(bool cleaning = false) {
  repaintPending = true;
  fullRefreshPending |= cleaning;
}

void setLiveDemo(bool enabled, uint32_t now);
void readStickyBattery(uint32_t now);

void beginWifiSetup() {
  wifiSetup = {};
  if (!settingsReady || !StickyNetwork::startScan()) {
    wifiSetup.stage = WifiStage::Networks;
    wifiSetup.message = "Could not start the Wi-Fi scan";
  }
  view.modal = Modal::WifiSetup;
  view.focused = -1;
  lastActivity = millis();
  nextKeyboardRedraw = 0;
  requestPaint();
}

void closeWifiSetup() {
  StickyNetwork::stop();
  wifiSetup = {};
  view.modal = Modal::None;
  view.focused = -1;
  nextKeyboardRedraw = 0;
  lastActivity = millis();
  requestPaint();
}

void connectWifi() {
  const size_t length = strlen(wifiSetup.input);
  if ((!length && wifiSetup.secured) || (length && length < 8)) {
    wifiSetup.message = "Use at least 8 characters";
  } else if (!StickyNetwork::startSetup(wifiSetup.ssid, wifiSetup.input)) {
    wifiSetup.message = "Could not start Wi-Fi";
  } else {
    if (millis() - lastBatteryPoll > 1000) readStickyBattery(millis());
    wifiSetup.stage = WifiStage::Connecting;
    wifiSetup.message = nullptr;
    wifiSetup.reveal = false;
    view.focused = -1;
  }
  nextKeyboardRedraw = 0;
  requestPaint();
}

void editWifiInput(char key) {
  const size_t length = strlen(wifiSetup.input);
  const size_t limit = wifiSetup.stage == WifiStage::HiddenName ? 32 : sizeof(wifiSetup.input) - 1;
  if (!key && length) wifiSetup.input[length - 1] = '\0';
  if (key && length < limit) {
    wifiSetup.input[length] = key;
    wifiSetup.input[length + 1] = '\0';
  }
  wifiSetup.message = nullptr;
  nextKeyboardRedraw = millis() + kWifiTypingQuietMs;
  requestPaint();
}

void useWifiControl(WifiControl action) {
  nextKeyboardRedraw = 0;
  wifiSetup.message = nullptr;
  switch (action) {
    case WifiControl::Scan: beginWifiSetup(); return;
    case WifiControl::Previous: --wifiSetup.page; break;
    case WifiControl::Next: ++wifiSetup.page; break;
    case WifiControl::Hidden:
      wifiSetup.hidden = true;
      wifiSetup.secured = false;
      wifiSetup.input[0] = '\0';
      wifiSetup.stage = WifiStage::HiddenName;
      view.focused = -1;
      break;
    case WifiControl::Back:
      if (wifiSetup.stage == WifiStage::Networks || wifiSetup.stage == WifiStage::Scanning) {
        closeWifiSetup();
        return;
      }
      if (wifiSetup.stage == WifiStage::Connecting) {
        StickyNetwork::stop();
        wifiSetup.stage = WifiStage::Password;
      } else if (wifiSetup.stage == WifiStage::Password && wifiSetup.hidden) {
        strlcpy(wifiSetup.input, wifiSetup.ssid, sizeof(wifiSetup.input));
        wifiSetup.stage = WifiStage::HiddenName;
      } else {
        memset(wifiSetup.input, 0, sizeof(wifiSetup.input));
        wifiSetup.stage = WifiStage::Networks;
      }
      view.focused = -1;
      break;
    case WifiControl::Shift: wifiSetup.uppercase = !wifiSetup.uppercase; wifiSetup.symbols = false; break;
    case WifiControl::Symbols: wifiSetup.symbols = !wifiSetup.symbols; break;
    case WifiControl::Space: editWifiInput(' '); return;
    case WifiControl::Erase: editWifiInput('\0'); return;
    case WifiControl::Clear: memset(wifiSetup.input, 0, sizeof(wifiSetup.input)); break;
    case WifiControl::Reveal: wifiSetup.reveal = !wifiSetup.reveal; break;
    case WifiControl::Accept:
      if (wifiSetup.stage == WifiStage::HiddenName) {
        if (!wifiSetup.input[0]) wifiSetup.message = "Enter the network name";
        else {
          strlcpy(wifiSetup.ssid, wifiSetup.input, sizeof(wifiSetup.ssid));
          StickyNetwork::copySavedPassword(wifiSetup.ssid, wifiSetup.input);
          wifiSetup.stage = WifiStage::Password;
          view.focused = -1;
        }
      } else {
        connectWifi();
        return;
      }
      break;
    case WifiControl::Retry:
      StickyNetwork::copySavedPassword(wifiSetup.ssid, wifiSetup.input);
      connectWifi();
      return;
    case WifiControl::Done:
      closeWifiSetup();
      view.page = Page::Home;
      return;
  }
  requestPaint();
}

void selectWifiNetwork(uint8_t index) {
  if (index >= wifiSetup.count) return;
  const auto &network = wifiSetup.networks[index];
  strlcpy(wifiSetup.ssid, network.ssid, sizeof(wifiSetup.ssid));
  memset(wifiSetup.input, 0, sizeof(wifiSetup.input));
  wifiSetup.secured = network.secured;
  wifiSetup.hidden = false;
  wifiSetup.reveal = wifiSetup.symbols = wifiSetup.uppercase = false;
  wifiSetup.message = nullptr;
  view.focused = -1;
  if (wifiSetup.secured) {
    StickyNetwork::copySavedPassword(wifiSetup.ssid, wifiSetup.input);
    wifiSetup.stage = WifiStage::Password;
    requestPaint();
  } else connectWifi();
}

bool useNetworkSamples() {
  return (data.homeAssistant || settings.displayMode == DisplayMode::Fast) && !view.liveDemo && StickyNetwork::configured();
}

bool showingSolarHistory() {
  return view.page == Page::Solar && view.solarView == SolarView::Today &&
         (data.historyEnabled(History::Production) || data.historyEnabled(History::Export));
}

void scheduleHomeAssistantRetry(uint32_t now) {
  if (!data.homeAssistant) return;
  if (data.sampleFeedOnline) {
    homeAssistantRetryCount = 0;
    return;
  }
  if (digitalRead(kExternalPower) == LOW || testStandbyOnUsb ||
      homeAssistantRetryCount >= std::size(kHomeAssistantRetryMs)) return;
  const uint32_t delayMs = kHomeAssistantRetryMs[homeAssistantRetryCount++];
  nextSampleSync = now + delayMs;
  Serial1.printf("Home Assistant retry in %lu ms\n", static_cast<unsigned long>(delayMs));
}

void closeHomeAssistantPair() {
  StickyNetwork::stop();
  haPairing = {};
  view.modal = Modal::None;
  view.focused = -1;
  lastActivity = millis();
  requestPaint();
}

void refreshHomeSelection() {
  const bool solarEnabled = data.categoryEnabled(MappingCategory::SolarLoad);
  const bool gridEnabled = data.categoryEnabled(MappingCategory::Grid);
  if ((view.modal == Modal::Outlook && !data.weatherAvailable()) ||
      (view.modal == Modal::HomeToday && (!data.categoryEnabled(MappingCategory::Battery) ||
                                         (!solarEnabled && !gridEnabled))) ||
      (view.modal == Modal::HomePower && (!solarEnabled || !gridEnabled))) {
    view.modal = Modal::None;
    view.focused = -1;
  }
  const auto *room = data.homeTiles.room(view.homeRoom);
  if (!room && data.homeAssistant && !data.sampleFeedOnline) return;
  if (!room || room->id != view.homeRoom) {
    view.homeRoom = room ? room->id : 0;
    view.homePage = 0;
  } else {
    uint8_t indices[kHomeTileLimit];
    const int pages = homePageCount(data.homeTiles.visible(*room, view.homeControls, indices), view.homeExpanded);
    view.homePage = std::min<int>(view.homePage, std::max(0, pages - 1));
  }
}

void pollNetwork(uint32_t now) {
  const StickyNetwork::FetchContext context{digitalRead(kExternalPower) == LOW, false, showingSolarHistory()};
  if (view.modal == Modal::HomeAction && view.homeActionResult == HomeActionResult::Sending) {
    const auto result = StickyNetwork::pollHomeControl(data, view.homeControl, view.homeVerb);
    if (result == HomeActionResult::Sending) return;
    view.homeActionResult = result;
    if (result == HomeActionResult::Sent) view.modal = Modal::None;
    refreshHomeSelection();
    const uint32_t completed = millis();
    nextSampleSync = completed + kAwakeSyncSeconds * 1000;
    scheduleHomeAssistantRetry(completed);
    lastActivity = millis();
    requestPaint();
    return;
  }
  if (view.modal == Modal::HomeAssistant) {
    if (now - lastActivity >= 3 * 60 * 1000UL) {
      closeHomeAssistantPair();
      return;
    }
    if (!haPairing.connecting) return;
    const auto result = StickyNetwork::pollHomeAssistantPair(preferences, data, haPairing.code);
    if (result == StickyNetwork::PairResult::Waiting) return;
    if (result == StickyNetwork::PairResult::Paired) {
      closeHomeAssistantPair();
      view.page = Page::Home;
      view.homeControls = false;
      homeAssistantRetryCount = 0;
      refreshHomeSelection();
      nextSampleSync = millis() + (data.sampleFeedOnline ? kAwakeSyncSeconds * 1000 : 0);
      return;
    }
    haPairing.connecting = false;
    if (result == StickyNetwork::PairResult::JoinFailed) haPairing.message = "Couldn't join Wi-Fi";
    else if (result == StickyNetwork::PairResult::NotFound) haPairing.message = "Open Pair a Sticky in Home Assistant";
    else if (result == StickyNetwork::PairResult::Rejected) haPairing.message = "Code rejected. Check it in Home Assistant";
    else haPairing.message = "Couldn't save pairing. Generate a new code";
    view.focused = -1;
    lastActivity = millis();
    requestPaint();
    return;
  }
  if (view.modal == Modal::WifiSetup) {
    if (now - lastActivity >= kWifiSetupIdleMs) {
      closeWifiSetup();
      return;
    }
    if (wifiSetup.stage == WifiStage::Scanning && StickyNetwork::pollScan(wifiSetup)) {
      wifiSetup.stage = WifiStage::Networks;
      view.focused = -1;
      requestPaint();
    }
    if (wifiSetup.stage != WifiStage::Connecting) return;
    const auto result = StickyNetwork::pollSetup(preferences, data, context);
    if (result == StickyNetwork::SetupResult::Waiting) return;
    if (result == StickyNetwork::SetupResult::Connected || result == StickyNetwork::SetupResult::FeedMissing) {
      if (view.liveDemo) setLiveDemo(false, now);
      nextSampleSync = now + kAwakeSyncSeconds * 1000;
      memset(wifiSetup.input, 0, sizeof(wifiSetup.input));
      if (result == StickyNetwork::SetupResult::Connected) {
        closeWifiSetup();
        view.page = Page::Home;
      } else wifiSetup.stage = WifiStage::FeedMissing;
    } else {
      wifiSetup.stage = WifiStage::Password;
      wifiSetup.message = result == StickyNetwork::SetupResult::JoinFailed ? "Could not join. Check the password." : "Could not save Wi-Fi settings";
    }
    lastActivity = millis();
    view.focused = -1;
    requestPaint();
    return;
  }

  if (StickyNetwork::syncActive()) {
    if (StickyNetwork::pollSync(preferences, data, context)) {
      scheduleHomeAssistantRetry(millis());
      if (view.page == Page::Home) view.focused = -1;
      refreshHomeSelection();
      requestPaint();
    }
    return;
  }
  if (!useNetworkSamples() || static_cast<int32_t>(now - nextSampleSync) < 0) return;
  nextSampleSync = now + kAwakeSyncSeconds * 1000;
  if (now - lastBatteryPoll > 1000) readStickyBattery(now);
  if (!StickyNetwork::startSync(data, context)) {
    scheduleHomeAssistantRetry(millis());
    requestPaint();
  }
}

void readStickyBattery(uint32_t now) {
  lastBatteryPoll = now;
  uint8_t bytes[2];
  int soc = -1;
  if (ensureSensorBus() && readRegisters(Wire1, kBatteryGaugeAddress, kBatterySocRegister, false, bytes, sizeof(bytes))) {
    const int raw = bytes[0] | (bytes[1] << 8);
    if (raw <= 100) soc = raw;
  }
  if (soc >= 0) Serial1.printf("Sticky battery gauge: %d%%\n", soc);
  else Serial1.println("Sticky battery gauge unavailable");
  if (soc == data.stickyBatterySoc) return;
  data.stickyBatterySoc = soc;
  requestPaint();
}

uint8_t sht40Checksum(const uint8_t *word) {
  uint8_t crc = 0xFF;
  for (int index = 0; index < 2; ++index) {
    crc ^= word[index];
    for (int bit = 0; bit < 8; ++bit) crc = (crc << 1) ^ ((crc & 0x80) ? 0x31 : 0);
  }
  return crc;
}

bool readSht40(uint8_t (&bytes)[6]) {
  if (!ensureSensorBus()) return false;
  Wire1.beginTransmission(kSht40Address);
  Wire1.write(kSht40Measure);
  if (Wire1.endTransmission() != 0) return false;
  delay(10); // Wait for the SHT40's high-precision measurement, with no heater.
  if (Wire1.requestFrom(kSht40Address, sizeof(bytes)) != sizeof(bytes)) return false;
  for (uint8_t &byte : bytes) byte = Wire1.read();
  return sht40Checksum(bytes) == bytes[2] && sht40Checksum(bytes + 3) == bytes[5];
}

void readStickyClimate(uint32_t now) {
  if (display.width() <= display.height()) return;
  nextClimatePoll = now + kClimatePollMs;

  int temperature = 0;
  int humidity = -1;
  uint8_t bytes[6];
  if (readSht40(bytes)) {
    const uint32_t rawTemperature = (static_cast<uint32_t>(bytes[0]) << 8) | bytes[1];
    const uint32_t rawHumidity = (static_cast<uint32_t>(bytes[3]) << 8) | bytes[4];
    temperature = static_cast<int>((1750 * rawTemperature + 32767) / 65535) - 450;
    humidity = constrain(static_cast<int>((125 * rawHumidity + 32767) / 65535) - 6, 0, 100);
    Serial1.printf("Sticky SHT40: %.1f C, %d%% RH\n", temperature / 10.0, humidity);
  } else {
    Serial1.println("Sticky SHT40 unavailable");
  }
  if (temperature == data.stickyTemperatureTenths && humidity == data.stickyHumidity) return;
  data.stickyTemperatureTenths = temperature;
  data.stickyHumidity = humidity;
  requestPaint();
}

int fromBcd(uint8_t value) {
  const int high = value >> 4;
  const int low = value & 0x0F;
  return high < 10 && low < 10 ? high * 10 + low : -1;
}

uint8_t toBcd(int value) { return ((value / 10) << 4) | (value % 10); }

bool makeRtcTime(struct tm &clock, int year, int month, int day, int hour, int minute, int second) {
  if (year < 2000 || year > 2099 || month < 1 || month > 12 || day < 1 || day > 31 ||
      hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) return false;
  clock.tm_year = year - 1900;
  clock.tm_mon = month - 1;
  clock.tm_mday = day;
  clock.tm_hour = hour;
  clock.tm_min = minute;
  clock.tm_sec = second;
  clock.tm_isdst = 0;
  return mktime(&clock) != -1 && clock.tm_mon == month - 1 && clock.tm_mday == day;
}

void readStickyClock(uint32_t now) {
  uint8_t registers[9];
  const auto *time = registers + kRtcSecondsRegister;
  char label[sizeof(data.stickyDateTime)] = "RTC not set";
  nextRtcPoll = now + 5000;
  struct tm clock{};
  const bool valid = ensureSensorBus() && readRegisters(Wire1, kRtcAddress, 0, false, registers, sizeof(registers)) &&
                     !(registers[0] & kRtcStopped) && !(time[0] & 0x80) &&
                     makeRtcTime(clock, 2000 + fromBcd(time[6]), fromBcd(time[5] & 0x1F),
                                 fromBcd(time[3] & 0x3F), fromBcd(time[2] & 0x3F),
                                 fromBcd(time[1] & 0x7F), fromBcd(time[0] & 0x7F));
  data.stickyUtcMinute = 0;
  data.stickyUtcOffsetMinutes = rtcOffsetMinutes;
  if (valid) {
    const time_t utc = mktime(&clock);
    data.stickyUtcMinute = utc / 60;
    const time_t local = utc + rtcOffsetMinutes * 60;
    struct tm localClock{};
    gmtime_r(&local, &localClock);
    strftime(label, sizeof(label), "%a, %d/%m/%Y %H:%M", &localClock);
    nextRtcPoll = now + (60 - clock.tm_sec) * 1000 + 150;
  }
  if (strcmp(label, data.stickyDateTime) == 0) return;
  memcpy(data.stickyDateTime, label, sizeof(label));
  Serial1.printf("Sticky RTC: %s\n", label);
  requestPaint();
}

void pollUsbCommands(uint32_t now) {
  static char command[21];
  static size_t length = 0;
  static bool overflow = false;
  while (Serial1.available()) {
    const int character = Serial1.read();
    if (character == '\r') continue;
    if (character != '\n') {
      if (length < sizeof(command) - 1) command[length++] = character;
      else overflow = true;
      continue;
    }
    command[length] = '\0';
    const size_t commandLength = length;
    const bool complete = !overflow;
    length = 0;
    overflow = false;
    if (!complete) continue;
    if (commandLength == 2 && command[0] == 'D' && (command[1] == '0' || command[1] == '1')) {
      setLiveDemo(command[1] == '1', now);
      continue;
    }
    if (commandLength == 2 && command[0] == 'S' && (command[1] == '0' || command[1] == '1')) {
      testStandbyOnUsb = command[1] == '1';
      lastActivity = now;
      Serial1.printf("USB standby test %s. Fast mode and Auto standby required.\n",
                     testStandbyOnUsb ? "on (8 s idle, 15 s sync)" : "off");
      continue;
    }
    if (commandLength == 1 && command[0] == 'W') {
      beginWifiSetup();
      continue;
    }
    if (command[0] == 'Z' && commandLength == 7 && (command[1] == '+' || command[1] == '-')) {
      int hours, minutes;
      char extra;
      if (sscanf(command + 2, "%2d:%2d%c", &hours, &minutes, &extra) == 2 &&
          hours >= 0 && hours <= 14 && minutes >= 0 && minutes < 60 && (hours != 14 || minutes == 0)) {
        const int16_t offset = (command[1] == '-' ? -1 : 1) * (hours * 60 + minutes);
        if (offset != rtcOffsetMinutes) {
          rtcOffsetMinutes = offset;
          if (settingsReady) preferences.putShort("rtcOffset", rtcOffsetMinutes);
        }
        Serial1.printf("Sticky clock display offset: %+d minutes\n", rtcOffsetMinutes);
        readStickyClock(now);
      }
      continue;
    }
    if (command[0] != 'T' || commandLength != sizeof(command) - 1) continue;

    int year, month, day, hour, minute, second;
    struct tm clock{};
    char extra;
    if (sscanf(command, "T%4d-%2d-%2d %2d:%2d:%2d%c", &year, &month, &day, &hour, &minute, &second, &extra) != 6 ||
        !makeRtcTime(clock, year, month, day, hour, minute, second) || !ensureSensorBus()) {
      Serial1.println("RTC setup needs a valid date and time");
      continue;
    }
    const uint8_t registers[] = {kRtcSecondsRegister, toBcd(second), toBcd(minute), toBcd(hour),
                                 toBcd(day), static_cast<uint8_t>(clock.tm_wday), toBcd(month), toBcd(year - 2000)};
    uint8_t control = 0;
    if (!readRegisters(Wire1, kRtcAddress, 0, false, &control, 1)) {
      Serial1.println("Could not read the Sticky RTC control register");
      continue;
    }
    Wire1.beginTransmission(kRtcAddress);
    Wire1.write(registers, sizeof(registers));
    bool written = Wire1.endTransmission() == 0;
    if (written && (control & kRtcStopped)) {
      Wire1.beginTransmission(kRtcAddress);
      Wire1.write(0);
      Wire1.write(control & ~kRtcStopped);
      written = Wire1.endTransmission() == 0;
    }
    if (written) {
      Serial1.println("Sticky RTC set from USB");
      data.batteryEstimateUtcMinute = 0;
      if (data.homeAssistant) nextSampleSync = now;
      readStickyClock(now);
    } else {
      Serial1.println("Could not set the Sticky RTC");
    }
  }
}

bool configureDisplayMode(DisplayMode mode) {
  const bool grayscale = mode == DisplayMode::Gray4;
  auto &panel = static_cast<Panel_EPaper &>(display.panel());
  const bool switchingFormat = panel.colorDepth() != (grayscale ? 4 : 1);
  if (switchingFormat) {
    previousMonoValid = false;
    panelBaselinePending = false;
    const auto result = panel.configure(grayscale ? PanelMode::Gray4 : PanelMode::Native);
    if (!result.ok()) {
      Serial1.printf("Display mode: %s\n", result.message);
      return false;
    }
  }
  // Both Sticky drivers in Seeed_GFX2 reverse each Gray4 row during packing.
  // Apply the board's horizontal flip only in the monochrome path.
  panel.setHorizontalMirror(!grayscale);
  settings.displayMode = mode;
  Serial1.printf("Display mode: %s\n", kDisplayModeNames[static_cast<uint8_t>(mode)]);
  requestPaint(switchingFormat);
  return true;
}

void advanceSampleReadings(uint32_t now) {
  const DemoReading &reading = kLiveDemoReadings[liveDemoStep];
  liveDemoStep = (liveDemoStep + 1) % (sizeof(kLiveDemoReadings) / sizeof(kLiveDemoReadings[0]));
  lastLiveDemoUpdate = now;
  data.solarWatts = reading.solarWatts;
  data.homeWatts = data.sampleHomeEnabled ? reading.homeWatts : 0;
  data.backupWatts = data.sampleBackupEnabled ? reading.backupWatts : 0;
  data.batteryWatts = reading.batteryWatts;
  data.homeBatterySoc = reading.batterySoc;
  data.evRequestAmps = reading.evRequestAmps;
  Serial1.printf("Sample (%s): PV %d W, load %d W, battery %+d W at %d%%, EV %d W, grid %+d W\n",
                 reading.change, data.solarWatts, data.loadWatts(), data.batteryWatts, data.homeBatterySoc,
                 data.chargerWatts(), data.gridWatts());
  requestPaint();
}

void setLiveDemo(bool enabled, uint32_t now) {
  if (data.homeAssistant) return;
  if (enabled == view.liveDemo) return;
  if (enabled) {
    StickyNetwork::stopSync();
    displayModeBeforeDemo = settings.displayMode;
    if (settings.displayMode != DisplayMode::Fast && !configureDisplayMode(DisplayMode::Fast)) {
      configureDisplayMode(displayModeBeforeDemo);
      return;
    }
    view.liveDemo = true;
    view.page = Page::Home;
    view.modal = Modal::None;
    view.focused = -1;
    liveDemoStep = 0;
    advanceSampleReadings(now);
    return;
  }

  view.liveDemo = false;
  data.solarWatts = kSampleSolarWatts;
  data.homeWatts = data.sampleHomeEnabled ? kSampleHomeWatts : 0;
  data.backupWatts = data.sampleBackupEnabled ? kSampleBackupWatts : 0;
  nextSampleSync = now;
  data.batteryWatts = kSampleBatteryWatts;
  data.homeBatterySoc = kSampleBatterySoc;
  data.evRequestAmps = kSampleEvRequestAmps;
  if (settings.displayMode == DisplayMode::Fast && displayModeBeforeDemo != DisplayMode::Fast) {
    if (!configureDisplayMode(displayModeBeforeDemo)) configureDisplayMode(DisplayMode::Fast);
  }
  requestPaint();
  Serial1.println("Live demo stopped");
}

void applyRotation(uint8_t turns) {
  const bool wasPortrait = display.height() > display.width();
  quarterTurns = turns & 3;
  display.setRotation((baseRotation + quarterTurns) & 3);
  if (wasPortrait && display.width() > display.height()) nextClimatePoll = millis();
  view.focused = -1;
  requestPaint();
  Serial1.printf("Display rotation %u deg, %d x %d\n", 90U * quarterTurns, display.width(), display.height());
}

Box changedMonoRegion(const uint8_t *frame, int width, int height) {
  const int stride = (width + 7) / 8;
  int left = stride;
  int right = 0;
  int top = height;
  int bottom = 0;
  for (int row = 0; row < height; ++row) {
    const auto *current = frame + row * stride;
    const auto *previous = previousMonoFrame + row * stride;
    if (memcmp(current, previous, stride) == 0) continue;
    int first = 0;
    int last = stride - 1;
    while (current[first] == previous[first]) ++first;
    while (current[last] == previous[last]) --last;
    left = min(left, first);
    right = max(right, last + 1);
    top = min(top, row);
    bottom = row + 1;
  }
  if (top == height) return {};
  const Box native{left * 8, top, min(width, right * 8) - left * 8, bottom - top};
  return rotateBox(native, width, height, 4 - display.getRotation());
}

bool rememberMonoFrame(const Panel_EPaper &panel, const uint8_t *frame) {
  const size_t size = panel.frameBufferSize();
  if (!previousMonoFrame) previousMonoFrame = static_cast<uint8_t *>(ps_malloc(size));
  if (!previousMonoFrame) return false;
  memcpy(previousMonoFrame, frame, size);
  return true;
}

bool restorePanelBaseline(Panel_EPaper &panel) {
  auto &driver = panel.driver();
  const size_t size = panel.frameBufferSize();
  const size_t stride = panel.frameStride();
  const size_t height = size / stride;
  auto *physical = static_cast<uint8_t *>(ps_malloc(size));
  if (!physical) return false;

  // Reproduce Panel_EPaper's mirror transforms before seeding the driver's
  // previous image. Writing RAM here does not drive the e-paper pixels.
  for (size_t y = 0; y < height; ++y) {
    const size_t sourceY = panel.verticalMirror() ? height - 1 - y : y;
    const auto *source = previousMonoFrame + sourceY * stride;
    auto *row = physical + y * stride;
    if (!panel.horizontalMirror()) {
      memcpy(row, source, stride);
      continue;
    }
    for (size_t x = 0; x < stride; ++x) {
      uint8_t byte = source[stride - 1 - x];
      byte = ((byte & 0xF0) >> 4) | ((byte & 0x0F) << 4);
      byte = ((byte & 0xCC) >> 2) | ((byte & 0x33) << 2);
      row[x] = ((byte & 0xAA) >> 1) | ((byte & 0x55) << 1);
    }
  }
  driver.wake();
  driver.setAddrWindow(0, 0, driver.nativeWidth() - 1, height - 1);
  driver.pushOldColors(physical, size);
  driver.pushNewColors(physical, size);
  free(physical);
  return driver.lastOperationError() == DriverOperationError::None && driver.bus().lastError() == 0;
}

bool paint(bool cleaning, bool standbyRefresh = false) {
  const uint32_t renderStart = millis();
  ui.paint(data, settings, view, wifiSetup, haPairing);
  auto &panel = static_cast<Panel_EPaper &>(display.panel());
  const bool grayscale = settings.displayMode == DisplayMode::Gray4;
  const bool allowPartial = !grayscale && (settings.displayMode == DisplayMode::Fast || settings.batterySaver ||
                                           view.modal == Modal::WifiSetup || view.modal == Modal::HomeAssistant);
  const auto *frame = panel.frameBuffer();
  const size_t frameSize = panel.frameBufferSize();
  const uint32_t refreshStart = millis();
  if (!cleaning && allowPartial && previousMonoValid && frame && display.capabilities().partialRefresh) {
    const Box region = changedMonoRegion(frame, panel.driver().nativeWidth(), panel.driver().nativeHeight());
    if (!region.w) {
      if (view.liveDemo || standbyRefresh) Serial1.println("No pixels changed; refresh skipped");
      StickyNetwork::recordScreenRefresh(StickyNetwork::ScreenRefresh::Skipped, 0);
      return true;
    }
    if ((standbyRefresh || partialUpdates < kPartialCleanInterval) &&
        (!panelBaselinePending || restorePanelBaseline(panel))) {
      panelBaselinePending = false;
      const auto result = display.refreshPartial(region.x, region.y, region.w, region.h);
      if (result.ok()) {
        const uint32_t refreshMs = millis() - refreshStart;
        memcpy(previousMonoFrame, frame, frameSize);
        if (partialUpdates < kPartialCleanInterval) ++partialUpdates;
        Serial1.printf("Partial refresh %dx%d: draw %lu ms, panel %lu ms\n",
                       region.w, region.h, refreshStart - renderStart, refreshMs);
        StickyNetwork::recordScreenRefresh(StickyNetwork::ScreenRefresh::Partial, refreshMs);
        return true;
      }
      Serial1.printf("Partial refresh: %s\n", result.message);
    }
  }
  panelBaselinePending = false;
  const auto result = display.refresh();
  const uint32_t refreshMs = millis() - refreshStart;
  if (!result.ok()) Serial1.printf("Display refresh: %s\n", result.message);
  else Serial1.printf("%s refresh: draw %lu ms, panel %lu ms\n", grayscale ? "Gray4" : "Full",
                      refreshStart - renderStart, refreshMs);
  const auto refresh = !result.ok() ? StickyNetwork::ScreenRefresh::Failed
                                   : (grayscale ? StickyNetwork::ScreenRefresh::Gray4 : StickyNetwork::ScreenRefresh::Full);
  StickyNetwork::recordScreenRefresh(refresh, refreshMs);
  previousMonoValid = result.ok() && !grayscale && frame && rememberMonoFrame(panel, frame);
  partialUpdates = 0;
  return result.ok();
}

void initializeTouch() {
  if (detectedTouchAddress) Wire.end();
  detectedTouchAddress = 0;
  setOutput(kTouchEnable, HIGH);
  delay(250);
  if (touch.init(kTouchSda, kTouchScl, kTouchReset, kTouchInterrupt, 400000, &Wire) == CT_SUCCESS &&
      touch.sensorType() == CT_TYPE_GT911) {
    Wire.setTimeOut(25);
    for (uint8_t address : {0x5D, 0x14}) {
      Wire.beginTransmission(address);
      if (!Wire.endTransmission()) {
        detectedTouchAddress = address;
        break;
      }
    }
  }
  if (!detectedTouchAddress) Serial1.println("Touch unavailable. Use Up/Down and OK.");
}

void loadSettings() {
  settingsReady = preferences.begin("espsticky", false);
  if (!settingsReady) return;
  StickyNetwork::load(preferences, data);
  const uint8_t rotation = preferences.getUChar("rotation", 0);
  if (rotation <= static_cast<uint8_t>(Rotation::Auto)) settings.rotation = static_cast<Rotation>(rotation);
  settings.batterySaver = preferences.getBool("batterySaver", true);
  settings.autoStandby = preferences.getBool("autoStandby", true);
  const auto legacyWake = preferences.getBool("motionWake", false) ? StandbyWake::Motion : StandbyWake::Off;
  const uint8_t wake = preferences.getUChar("standbyWake", static_cast<uint8_t>(legacyWake));
  if (wake < static_cast<uint8_t>(StandbyWake::Count)) settings.standbyWake = static_cast<StandbyWake>(wake);
  const uint16_t standbySeconds = preferences.getUShort("standbySeconds", kDefaultStandbySeconds);
  for (uint16_t period : kStandbyPeriodsSeconds) {
    if (standbySeconds == period) settings.standbySeconds = period;
  }
  settings.touchBeep = preferences.getBool("touchBeep", false);
  settings.wakeChime = preferences.getBool("wakeMelody", settings.wakeChime); // Original storage key.
  settings.sleepChime = preferences.getBool("sleepChime", settings.sleepChime);
  const auto previousMode = preferences.getBool("grayscale", true) ? DisplayMode::Fast : DisplayMode::Monochrome;
  const uint8_t mode = preferences.getUChar("displayMode", static_cast<uint8_t>(previousMode));
  if (mode <= static_cast<uint8_t>(DisplayMode::Gray4)) settings.displayMode = static_cast<DisplayMode>(mode);
  const uint8_t homePower = preferences.getUChar("homePower", static_cast<uint8_t>(HomePowerMode::Auto));
  if (homePower < static_cast<uint8_t>(HomePowerMode::Count)) settings.homePowerMode = static_cast<HomePowerMode>(homePower);
  const int16_t offset = preferences.getShort("rtcOffset", 0);
  if (offset >= -14 * 60 && offset <= 14 * 60) rtcOffsetMinutes = offset;
}

bool selectSettingsPage(SettingsPage page) {
  if (view.page != Page::Settings || view.modal != Modal::None || view.settingsPage == page) return false;
  view.settingsPage = page;
  view.focused = -1;
  requestPaint();
  Serial1.printf("Settings page %u of 2\n", static_cast<unsigned>(page) + 1);
  return true;
}

bool selectHomePage(int page) {
  const auto *room = data.homeTiles.room(view.homeRoom);
  if (view.page != Page::Home || view.modal != Modal::None || !room || page < 0 || page == view.homePage) return false;
  uint8_t indices[kHomeTileLimit];
  if (page >= homePageCount(data.homeTiles.visible(*room, view.homeControls, indices), view.homeExpanded)) return false;
  view.homePage = page;
  view.focused = -1;
  requestPaint();
  return true;
}

bool setHomeExpanded(bool expanded) {
  if (view.page != Page::Home || view.modal != Modal::None || view.homeExpanded == expanded) return false;
  const int first = view.homePage * homeTilesPerPage(view.homeExpanded);
  view.homeExpanded = expanded;
  view.homePage = first / homeTilesPerPage(expanded);
  refreshHomeSelection();
  view.focused = -1;
  requestPaint();
  Serial1.printf("Home layout: %s\n", expanded ? "Home Assistant full" : "Solar and Home Assistant");
  return true;
}

bool chooseHomeControl(uint8_t index) {
  const auto *room = data.homeTiles.room(view.homeRoom);
  if (view.page != Page::Home || view.modal != Modal::None || !view.homeControls || !room ||
      index < room->first || index >= room->first + room->count ||
      (data.homeAssistant && !data.sampleFeedOnline)) return false;
  const auto &tile = data.homeTiles.tiles[index];
  const auto verb = tile.verb();
  if (!tile.id || verb == HomeVerb::None) return false;
  view.homeControl = tile.id;
  view.homeVerb = verb;
  view.homeActionResult = HomeActionResult::Confirm;
  homeConfirmationVisible = false;
  view.modal = Modal::HomeAction;
  return true;
}

void confirmHomeControl() {
  const auto *tile = data.homeTiles.control(view.homeControl);
  if (!tile || tile->verb() != view.homeVerb) {
    view.homeActionResult = HomeActionResult::Rejected;
  } else if (data.homeAssistant) {
    view.homeActionResult = data.sampleFeedOnline && StickyNetwork::startHomeControl()
                                ? HomeActionResult::Sending : HomeActionResult::Offline;
  } else {
    if (view.homeVerb != HomeVerb::Press) {
      for (auto &item : data.homeTiles.tiles) {
        if (item.id != view.homeControl) continue;
        strlcpy(item.value, view.homeVerb == HomeVerb::TurnOn ? "On" : "Off", sizeof(item.value));
        break;
      }
    }
    view.modal = Modal::None;
  }
}

void activate(TouchTarget pressed) {
  if (pressed.action == Action::None) return;
  if (data.homeAssistant) {
    switch (pressed.action) {
      case Action::Charger: case Action::ConfirmCharge: case Action::ChargeMode:
      case Action::EditCurrent: case Action::PickCurrent: case Action::ApplyCurrent:
      case Action::Weather: case Action::SampleLoad: case Action::LiveDemo: return;
      default: break;
    }
  }
  switch (pressed.action) {
    case Action::None: break;
    case Action::Page:
      view.page = static_cast<Page>(pressed.value);
      view.modal = Modal::None;
      if (data.homeAssistant && showingSolarHistory() && !data.solarDay.slots) nextSampleSync = millis();
      break;
    case Action::SettingsPage:
      selectSettingsPage(static_cast<SettingsPage>(pressed.value));
      return;
    case Action::EditHomePower:
      if (view.page != Page::Home || view.modal != Modal::None) return;
      view.modal = Modal::HomePower;
      break;
    case Action::HomeToday:
      if (view.page != Page::Home || view.modal != Modal::None || !data.categoryEnabled(MappingCategory::Battery)) return;
      view.modal = Modal::HomeToday;
      break;
    case Action::HomeExpand:
      setHomeExpanded(pressed.value != 0);
      return;
    case Action::HomePower:
      if (view.modal != Modal::HomePower || pressed.value >= static_cast<uint8_t>(HomePowerMode::Count)) return;
      if (settings.homePowerMode != static_cast<HomePowerMode>(pressed.value)) {
        settings.homePowerMode = static_cast<HomePowerMode>(pressed.value);
        if (settingsReady) preferences.putUChar("homePower", pressed.value);
      }
      view.modal = Modal::None;
      break;
    case Action::HomeRooms:
      if (view.page != Page::Home || view.modal != Modal::None || !data.homeTiles.roomCount) return;
      view.modal = Modal::HomeRooms;
      break;
    case Action::HomeRoom:
      if (view.modal != Modal::HomeRooms || pressed.value >= data.homeTiles.roomCount) return;
      if (data.homeTiles.rooms[pressed.value].id != view.homeRoom) view.homePage = 0;
      view.homeRoom = data.homeTiles.rooms[pressed.value].id;
      view.modal = Modal::None;
      break;
    case Action::HomeFilter:
      if (view.page != Page::Home || view.modal != Modal::None || view.homeControls == (pressed.value != 0)) return;
      view.homeControls = pressed.value != 0;
      view.homePage = 0;
      break;
    case Action::HomePage:
      selectHomePage(pressed.value);
      return;
    case Action::HomeControl:
      if (!chooseHomeControl(pressed.value)) return;
      break;
    case Action::ConfirmHomeControl:
      if (view.modal != Modal::HomeAction || view.homeActionResult != HomeActionResult::Confirm || !homeConfirmationVisible) return;
      confirmHomeControl();
      break;
    case Action::SolarView:
      view.solarView = static_cast<SolarView>(pressed.value);
      if (data.homeAssistant && showingSolarHistory() && !data.solarDay.slots) nextSampleSync = millis();
      break;
    case Action::History:
      view.history = static_cast<History>(pressed.value);
      break;
    case Action::Outlook:
      if (!data.weatherAvailable()) return;
      view.modal = Modal::Outlook;
      break;
    case Action::Close:
      view.modal = Modal::None;
      break;
    case Action::Charger:
      view.modal = data.evCharging ? Modal::ConfirmStopCharge : Modal::ConfirmStartCharge;
      break;
    case Action::ConfirmCharge:
      if (view.modal != Modal::ConfirmStartCharge && view.modal != Modal::ConfirmStopCharge) return;
      data.evCharging = view.modal == Modal::ConfirmStartCharge;
      view.modal = Modal::None;
      Serial1.printf("Sample EV charging %s after confirmation\n", data.evCharging ? "started" : "stopped");
      break;
    case Action::ChargeMode:
      data.evPvSurplus = pressed.value != 0;
      break;
    case Action::EditCurrent:
      view.draftAmps = data.evLimit;
      view.modal = Modal::CurrentLimit;
      break;
    case Action::PickCurrent:
      view.draftAmps = pressed.value;
      requestPaint();
      return;
    case Action::ApplyCurrent:
      data.evLimit = view.draftAmps;
      view.modal = Modal::None;
      break;
    case Action::Rotation:
      if (settings.rotation == static_cast<Rotation>(pressed.value)) return;
      settings.rotation = static_cast<Rotation>(pressed.value);
      if (settingsReady) preferences.putUChar("rotation", pressed.value);
      if (settings.rotation != Rotation::Auto) applyRotation(pressed.value);
      break;
    case Action::BatterySaver:
      settings.batterySaver = !settings.batterySaver;
      if (settingsReady) preferences.putBool("batterySaver", settings.batterySaver);
      break;
    case Action::AutoStandby:
      settings.autoStandby = !settings.autoStandby;
      if (settingsReady) preferences.putBool("autoStandby", settings.autoStandby);
      break;
    case Action::EditStandbyWake:
      view.modal = Modal::StandbyWake;
      break;
    case Action::StandbyWake:
      if (view.modal != Modal::StandbyWake || pressed.value >= static_cast<uint8_t>(StandbyWake::Count)) return;
      if (settings.standbyWake != static_cast<StandbyWake>(pressed.value)) {
        settings.standbyWake = static_cast<StandbyWake>(pressed.value);
        if (settingsReady) preferences.putUChar("standbyWake", pressed.value);
      }
      view.modal = Modal::None;
      break;
    case Action::EditStandbyPeriod:
      view.modal = Modal::StandbyPeriod;
      break;
    case Action::StandbyPeriod:
      if (pressed.value < sizeof(kStandbyPeriodsSeconds) / sizeof(kStandbyPeriodsSeconds[0])) {
        const uint16_t seconds = kStandbyPeriodsSeconds[pressed.value];
        if (settings.standbySeconds != seconds) {
          settings.standbySeconds = seconds;
          if (settingsReady) preferences.putUShort("standbySeconds", seconds);
        }
      }
      view.modal = Modal::None;
      break;
    case Action::TouchBeep:
      settings.touchBeep = !settings.touchBeep;
      if (settingsReady) preferences.putBool("touchBeep", settings.touchBeep);
      if (settings.touchBeep) playBuzzer(kTouchBeep);
      break;
    case Action::WakeChime:
      settings.wakeChime = !settings.wakeChime;
      if (settingsReady) preferences.putBool("wakeMelody", settings.wakeChime);
      if (settings.wakeChime) playBuzzer(kWakeChime);
      break;
    case Action::SleepChime:
      settings.sleepChime = !settings.sleepChime;
      if (settingsReady) preferences.putBool("sleepChime", settings.sleepChime);
      if (settings.sleepChime) playBuzzer(kSleepChime);
      break;
    case Action::DisplayMode: {
      const auto mode = static_cast<DisplayMode>(pressed.value);
      if (mode == settings.displayMode) return;
      if (!configureDisplayMode(mode)) {
        configureDisplayMode(settings.displayMode);
        return;
      }
      if (view.liveDemo) setLiveDemo(false, millis());
      if (mode != DisplayMode::Fast && !data.homeAssistant) StickyNetwork::stopSync();
      else nextSampleSync = millis();
      if (settingsReady) preferences.putUChar("displayMode", pressed.value);
      break;
    }
    case Action::Weather:
      data.weather = static_cast<Weather>((static_cast<uint8_t>(data.weather) + 1) % static_cast<uint8_t>(Weather::Count));
      break;
    case Action::SampleLoad:
      if (pressed.value == 0) {
        data.sampleHomeEnabled = !data.sampleHomeEnabled;
        data.homeWatts = data.sampleHomeEnabled ? kSampleHomeWatts : 0;
      } else {
        data.sampleBackupEnabled = !data.sampleBackupEnabled;
        data.backupWatts = data.sampleBackupEnabled ? kSampleBackupWatts : 0;
      }
      break;
    case Action::WifiSetup:
      beginWifiSetup();
      break;
    case Action::HomeAssistant:
      if (view.liveDemo) setLiveDemo(false, millis());
      StickyNetwork::stop();
      haPairing = {};
      if (!StickyNetwork::configured()) haPairing.message = "Set up Wi-Fi first";
      view.modal = Modal::HomeAssistant;
      lastActivity = millis();
      break;
    case Action::RetryHomeAssistant:
      if (!data.homeAssistant || data.sampleFeedOnline || StickyNetwork::syncActive()) return;
      homeAssistantRetryCount = 0;
      nextSampleSync = millis();
      break;
    case Action::HaDigit: {
      if (view.modal != Modal::HomeAssistant || haPairing.connecting || pressed.value > 9) return;
      const size_t length = strlen(haPairing.code);
      if (length == sizeof(haPairing.code) - 1) return;
      haPairing.code[length] = '0' + pressed.value;
      haPairing.message = nullptr;
      break;
    }
    case Action::HaErase: {
      if (view.modal != Modal::HomeAssistant || haPairing.connecting) return;
      const size_t length = strlen(haPairing.code);
      if (length) haPairing.code[length - 1] = '\0';
      haPairing.message = nullptr;
      break;
    }
    case Action::HaSubmit:
      if (view.modal != Modal::HomeAssistant || haPairing.connecting || strlen(haPairing.code) != 6) return;
      if (!StickyNetwork::configured()) haPairing.message = "Set up Wi-Fi first";
      else if (!settingsReady || !StickyNetwork::startHomeAssistantPair()) haPairing.message = "Couldn't start pairing";
      else haPairing.connecting = true;
      break;
    case Action::HaCancel:
      closeHomeAssistantPair();
      return;
    case Action::WifiOption:
      useWifiControl(static_cast<WifiControl>(pressed.value));
      return;
    case Action::WifiNetwork:
      selectWifiNetwork(pressed.value);
      return;
    case Action::WifiKey:
      editWifiInput(static_cast<char>(pressed.value));
      return;
    case Action::LiveDemo:
      setLiveDemo(!view.liveDemo, millis());
      break;
    case Action::Sleep:
      sleepRequested = true;
      return;
  }
  view.focused = -1;
  requestPaint();
}

void pollButtons(uint32_t now) {
  bool changed[3] = {};
  for (int index = 0; index < 3; ++index) {
    ButtonState &button = buttons[index];
    const bool pressed = digitalRead(kButtons[index]) == LOW;
    if (button.raw != pressed) {
      button.raw = pressed;
      button.changedAt = now;
      lastActivity = now;
    }
    if (pressed) lastActivity = now;
    if (pressed == button.stable || now - button.changedAt < kButtonDebounceMs) continue;
    button.stable = pressed;
    changed[index] = true;
  }

  if (!inputArmed) {
    if (buttonHeld() || buttons[0].stable || buttons[1].stable || buttons[2].stable) inputReadyAt = now;
    else if (now - inputReadyAt >= kButtonDebounceMs) inputArmed = true;
    return;
  }

  const bool upHeld = buttons[1].stable;
  const bool downHeld = buttons[2].stable;
  if (upHeld && downHeld) {
    if (sleepChord == SleepChord::Idle || (sleepChord == SleepChord::Holding && (changed[1] || changed[2]))) {
      sleepChord = SleepChord::Holding;
      sleepChordAt = now;
      if (gesture.down) gesture.canceled = true;
    }
    if (sleepChord == SleepChord::Holding && buttons[1].raw && buttons[2].raw && now - sleepChordAt >= kSleepChordMs) {
      sleepChord = SleepChord::Ready;
      Serial1.println("Sleep shortcut: Up + Down held");
      sleepRequested = true;
    }
    return;
  }
  if (sleepChord != SleepChord::Idle) {
    if (upHeld || downHeld) return;
    sleepChord = SleepChord::Idle;
    return;
  }

  for (int index = 0; index < 3; ++index) {
    // Commit Up/Down on release so joining the chord never moves focus.
    if (!changed[index] || buttons[index].stable != (index == 0)) continue;
    if (gesture.down) gesture.canceled = true;
    if (index == 0 && view.focused >= 0) activate(ui.target(view.focused));
    else {
      view.focused = ui.moveFocus(view.focused, index == 1 ? -1 : 1);
      requestPaint();
    }
  }
}

void screenPoint(int rawX, int rawY, int &x, int &y) {
  // The digitizer reports portrait coordinates. Invert the transform used by
  // the panel to draw the active rotation into its native landscape buffer.
  const int panelX = (constrain(rawY, 0, 800) * 799 + 400) / 800;
  const int panelY = (constrain(rawX, 0, 480) * 479 + 240) / 480;
  const Box point = rotateBox({panelX, panelY, 1, 1}, 800, 480, 4 - display.getRotation());
  x = point.x;
  y = point.y;
}

void releaseTouch() {
  if (!gesture.down || gesture.canceled || !inputArmed || sleepRequested || sleepChord != SleepChord::Idle) return;
  if (gesture.moved) {
    if (!gesture.pageSwipe) return;
    const int dx = gesture.lastX - gesture.x;
    const int dy = gesture.lastY - gesture.y;
    bool changed = false;
    if (view.page == Page::Home && abs(dy) >= kPageSwipePixels && abs(dy) >= 2 * abs(dx)) {
      changed = setHomeExpanded(dy < 0);
    } else if (abs(dx) >= kPageSwipePixels && abs(dx) >= 2 * abs(dy)) {
      if (view.page == Page::Settings) changed = selectSettingsPage(dx < 0 ? SettingsPage::More : SettingsPage::Device);
      else if (view.page == Page::Home && ui.homeSwipeArea(gesture.x, gesture.y)) {
        changed = selectHomePage(view.homePage + (dx < 0 ? 1 : -1));
      }
    }
    if (changed && settings.touchBeep) playBuzzer(kTouchBeep);
    return;
  }

  const auto pressed = ui.hit(gesture.x, gesture.y);
  if (pressed.action == Action::None) return;
  view.focused = -1;
  activate(pressed);
  const bool hasSound = pressed.action == Action::TouchBeep ||
                        (pressed.action == Action::WakeChime && settings.wakeChime) ||
                        ((pressed.action == Action::SleepChime || pressed.action == Action::Sleep) && settings.sleepChime);
  if (settings.touchBeep && !hasSound) playBuzzer(kTouchBeep);
}

void pollTouch(uint32_t now) {
  if (!detectedTouchAddress || now - lastTouchPoll < kTouchPollMs) return;
  lastTouchPoll = now;
  uint8_t status = 0;
  if (!readRegisters(Wire, detectedTouchAddress, 0x814E, true, &status, 1) || !(status & 0x80)) {
    if (gesture.down && now - gesture.lastFrame > 2000) gesture = {};
    return;
  }

  const uint8_t count = status & 0x0F;
  uint8_t point[4];
  const bool pointReady = count == 1 && readRegisters(Wire, detectedTouchAddress, 0x8150, true, point, sizeof(point));
  // Read the coordinates before releasing the frame for the next GT911 scan.
  Wire.beginTransmission(detectedTouchAddress);
  Wire.write(0x81);
  Wire.write(0x4E);
  Wire.write(0x00);
  if (Wire.endTransmission() != 0) return;
  if (count || gesture.down) lastActivity = now;

  // A ready frame with count zero is a release. No new frame is not a release.
  if (!count) {
    releaseTouch();
    gesture = {};
    return;
  }
  if (!pointReady) {
    gesture.down = true;
    gesture.canceled = true;
    gesture.lastFrame = now;
    return;
  }
  int x, y;
  const int rawX = point[0] | (point[1] << 8);
  const int rawY = point[2] | (point[3] << 8);
  screenPoint(rawX, rawY, x, y);
  if (!gesture.down) {
    gesture.x = x;
    gesture.y = y;
    gesture.down = true;
    gesture.canceled = !inputArmed || sleepChord != SleepChord::Idle;
    gesture.pageSwipe = view.modal == Modal::None && (view.page == Page::Settings || view.page == Page::Home) &&
                        ui.contentSwipeArea(x, y);
    if (view.modal != Modal::WifiSetup && view.modal != Modal::HomeAssistant) {
      Serial1.printf("Touch %u deg: raw (%d, %d), screen (%d, %d), action %u\n",
                     90U * quarterTurns, rawX, rawY, x, y, static_cast<unsigned>(ui.hit(x, y).action));
    }
  }
  gesture.lastX = x;
  gesture.lastY = y;
  gesture.lastFrame = now;
  if (abs(x - gesture.x) > kTapSlopPixels || abs(y - gesture.y) > kTapSlopPixels) gesture.moved = true;
}

void pollMotion(uint32_t now) {
  if (!imuReady || now - lastImuPoll < kImuPollMs) return;
  lastImuPoll = now;
  uint8_t bytes[6];
  if (!readRegisters(Wire1, kImuAddress, 0x28, false, bytes, sizeof(bytes))) {
    orientationSamples = 0;
    return;
  }
  const int x = static_cast<int16_t>(bytes[0] | (bytes[1] << 8));
  const int y = static_cast<int16_t>(bytes[2] | (bytes[3] << 8));
  const int z = static_cast<int16_t>(bytes[4] | (bytes[5] << 8));
  if (haveMotionSample && max(abs(x - lastAcceleration[0]),
                              max(abs(y - lastAcceleration[1]), abs(z - lastAcceleration[2]))) > kMotionDelta) {
    lastActivity = now;
  }
  lastAcceleration[0] = x;
  lastAcceleration[1] = y;
  lastAcceleration[2] = z;
  haveMotionSample = true;
  if (settings.rotation != Rotation::Auto || gesture.down || sleepChord != SleepChord::Idle || view.modal != Modal::None) {
    orientationSamples = 0;
    return;
  }
  const int dominant = max(abs(x), abs(y));
  if (dominant < 11475 || abs(z) >= dominant || abs(abs(x) - abs(y)) < 4500) {
    orientationSamples = 0;
    return;
  }
  // Seeed's Sticky calibration has -X down and -Y right in buttons-up landscape.
  const uint8_t tiltTurns = abs(x) >= abs(y) ? (x < 0 ? 0 : 2) : (y < 0 ? 3 : 1);
  const uint8_t candidate = (buttonsUpOffset + tiltTurns) & 3;
  if (candidate != orientationCandidate) {
    orientationCandidate = candidate;
    orientationSamples = 0;
  }
  if (orientationSamples < 4) ++orientationSamples;
  if (orientationSamples == 4 && candidate != quarterTurns) {
    Serial1.printf("Auto rotation: X %d, Y %d\n", x, y);
    applyRotation(candidate);
  }
}

bool armSleepButtons(bool waitForRelease = true, uint64_t extraWake = 0) {
  uint64_t held = 0;
  for (int pin : kButtons) {
    const auto gpio = static_cast<gpio_num_t>(pin);
    rtc_gpio_init(gpio);
    rtc_gpio_set_direction(gpio, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pulldown_dis(gpio);
    rtc_gpio_pullup_en(gpio);
    if (rtc_gpio_get_level(gpio) == 0) held |= 1ULL << pin;
  }
  // A held key would trigger an active-low wake immediately. Until it is
  // released, use a silent release wake to re-arm the normal press wake.
  const bool rearmOnRelease = waitForRelease && held;
  const auto level = rearmOnRelease ? ESP_EXT1_WAKEUP_ANY_HIGH : ESP_EXT1_WAKEUP_ANY_LOW;
  if (esp_sleep_enable_ext1_wakeup_io(rearmOnRelease ? held : (kButtonMask | extraWake), level) != ESP_OK) return false;
  rearmWakeOnRelease = rearmOnRelease;
  return true;
}

void initializeButtons() {
  for (int pin : kButtons) {
    rtc_gpio_deinit(static_cast<gpio_num_t>(pin));
    pinMode(pin, INPUT_PULLUP);
  }
}

bool writeTouchRegisters(uint16_t reg, const uint8_t *values, size_t count) {
  Wire.beginTransmission(detectedTouchAddress);
  Wire.write(static_cast<uint8_t>(reg >> 8));
  Wire.write(static_cast<uint8_t>(reg));
  const size_t written = Wire.write(values, count);
  return Wire.endTransmission() == 0 && written == count;
}

bool writeTouchRegister(uint16_t reg, uint8_t value) {
  return writeTouchRegisters(reg, &value, 1);
}

bool configureDoubleTapInterrupt() {
  uint8_t pulse;
  uint8_t switches[2];
  if (!readRegisters(Wire, detectedTouchAddress, kTouchGesturePulse, true, &pulse, 1) ||
      !readRegisters(Wire, detectedTouchAddress, kTouchGestureSwitches, true, switches, sizeof(switches))) return false;

  // Keep the normal report rate. A high nibble of F holds INT high until the gesture is read.
  const uint8_t latchedPulse = pulse | 0xF0;
  const uint8_t doubleTapOnly[] = {0, static_cast<uint8_t>((switches[1] & 0x80) | kTouchDoubleTapEnabled)};
  if (latchedPulse == pulse && memcmp(switches, doubleTapOnly, sizeof(switches)) == 0) return true;

  uint8_t config[kTouchConfigChecksum - kTouchConfigStart + 1];
  constexpr size_t chunkSize = 32;
  for (size_t offset = 0; offset < sizeof(config); offset += chunkSize) {
    const size_t count = min(chunkSize, sizeof(config) - offset);
    if (!readRegisters(Wire, detectedTouchAddress, kTouchConfigStart + offset, true, config + offset, count)) return false;
  }
  uint8_t sum = 0;
  for (uint8_t value : config) sum += value;
  if (sum != 0) {
    Serial1.println("GT911 configuration checksum did not match");
    return false;
  }
  config[kTouchGesturePulse - kTouchConfigStart] = latchedPulse;
  memcpy(config + (kTouchGestureSwitches - kTouchConfigStart), doubleTapOnly, sizeof(doubleTapOnly));
  sum = 0;
  for (size_t i = 0; i < sizeof(config) - 1; ++i) sum += config[i];
  const uint8_t commit[] = {static_cast<uint8_t>(-sum), 1};
  if (!writeTouchRegister(kTouchGesturePulse, latchedPulse) ||
      !writeTouchRegisters(kTouchGestureSwitches, doubleTapOnly, sizeof(doubleTapOnly)) ||
      !writeTouchRegisters(kTouchConfigChecksum, commit, sizeof(commit))) return false;

  delay(20);
  return readRegisters(Wire, detectedTouchAddress, kTouchGesturePulse, true, &pulse, 1) && pulse == latchedPulse &&
         readRegisters(Wire, detectedTouchAddress, kTouchGestureSwitches, true, switches, sizeof(switches)) &&
         memcmp(switches, doubleTapOnly, sizeof(switches)) == 0;
}

bool takeTouchGesture(uint8_t &code) {
  return detectedTouchAddress && readRegisters(Wire, detectedTouchAddress, kTouchGestureResult, true, &code, 1) &&
         (!code || writeTouchRegister(kTouchGestureResult, 0));
}

bool armDoubleTapWake() {
  if (!detectedTouchAddress) return false;

  uint8_t id[4]{};
  if (!readRegisters(Wire, detectedTouchAddress, kTouchProductId, true, id, sizeof(id))) {
    Serial1.println("GT911 ID unreadable before standby");
    return false;
  }
  if (memcmp(id, "GEST", sizeof(id)) != 0) {
    if (!configureDoubleTapInterrupt() || !writeTouchRegister(kTouchStatus, 0)) {
      Serial1.println("GT911 double-tap interrupt setup failed");
      return false;
    }
    bool modeRequested = false;
    for (int attempt = 0; attempt < 5 && !modeRequested; ++attempt) {
      if (attempt) delay(10);
      modeRequested = writeTouchRegister(kTouchGestureCommand, kEnterTouchGestureMode) &&
                      writeTouchRegister(kTouchCommand, kEnterTouchGestureMode);
    }
    if (!modeRequested) {
      Serial1.println("GT911 gesture command failed");
      return false;
    }
  }

  const uint32_t started = millis();
  while (memcmp(id, "GEST", sizeof(id)) != 0) {
    if (millis() - started >= 1000) {
      Serial1.println("GT911 did not enter gesture mode");
      return false;
    }
    delay(10);
    readRegisters(Wire, detectedTouchAddress, kTouchProductId, true, id, sizeof(id));
  }
  // Check the actual RTC input used by EXT0. It must remain live during sleep.
  if (rtc_gpio_init(kTouchInterrupt) != ESP_OK) return false;
  rtc_gpio_set_direction(kTouchInterrupt, RTC_GPIO_MODE_INPUT_ONLY);
  rtc_gpio_pullup_dis(kTouchInterrupt);
  rtc_gpio_pulldown_en(kTouchInterrupt);
  const uint32_t settleStarted = millis();
  uint32_t lastHigh = settleStarted;
  do {
    const uint32_t now = millis();
    if (rtc_gpio_get_level(kTouchInterrupt)) lastHigh = now;
    else if (now - lastHigh >= 15 && esp_sleep_enable_ext0_wakeup(kTouchInterrupt, 1) == ESP_OK) return true;
    delay(3);
  } while (millis() - settleStarted < 150);
  rtc_gpio_deinit(kTouchInterrupt);
  pinMode(kTouchInterrupt, INPUT);
  Serial1.println("GT911 wake interrupt did not settle low");
  return false;
}

int64_t standbyTimeUs() {
  // ESP32 system time includes deep sleep. Keep the original sync deadline if a gesture is rejected.
  timeval now{};
  gettimeofday(&now, nullptr);
  return static_cast<int64_t>(now.tv_sec) * 1000000 + now.tv_usec;
}

void holdSleepOutputs(bool keepTouchPowered = false) {
  for (int pin : kPowerPins) {
    const bool keepHigh = pin == kPowerHold || pin == kPowerLock ||
                          (keepTouchPowered && (pin == kTouchEnable || pin == kTouchReset));
    setOutput(pin, keepHigh ? HIGH : LOW);
    gpio_hold_en(static_cast<gpio_num_t>(pin));
  }
  gpio_deep_sleep_hold_en();
}

[[noreturn]] void startDeepSleep(bool keepTouchPowered) {
  holdSleepOutputs(keepTouchPowered);
  Serial1.flush();
  esp_deep_sleep_start();
}

void enterDeepSleep(bool keepMotionArmed = false, bool keepTouchPowered = false) {
  StickyNetwork::stop();
  if (!keepMotionArmed) setImuEnabled(false);
  display.end(); // Shut down the driver before removing power from the display.
  Wire.end();
  if (sensorBusReady) Wire1.end();
  startDeepSleep(keepTouchPowered);
}

void resumeAfterIgnoredGesture(bool touchReady) {
  const int64_t remainingUs = standbySnapshot.timerDeadlineUs - standbyTimeUs();
  if (remainingUs <= 1000 || !armSleepButtons(false) || esp_sleep_enable_timer_wakeup(remainingUs) != ESP_OK) {
    initializeButtons();
    return;
  }
  const bool touchArmed = touchReady && armDoubleTapWake();
  if (!touchArmed) {
    standbySnapshot.touchGestureAddress = 0;
    standbySnapshot.retryTouchWake = true;
  }
  Wire.end();
  Serial1.println(touchArmed ? "Ignored non-double-tap gesture. Returning to standby." :
                              "Touch wake unavailable. Returning to standby with timer and buttons.");
  startDeepSleep(touchArmed);
}

bool flushPendingPaint(bool standbyRefresh = false) {
  if (!repaintPending) return true;
  const bool painted = paint(fullRefreshPending, standbyRefresh);
  if (view.modal == Modal::HomeAction && view.homeActionResult == HomeActionResult::Confirm) {
    homeConfirmationVisible = painted;
  }
  repaintPending = false;
  fullRefreshPending = false;
  return painted;
}

void sleepAutomatically(bool afterTimerSync = false) {
  if (!autoStandbyOnBattery() || buttonHeld() || standbyButtonPressed || gesture.down || !previousMonoValid ||
      view.modal == Modal::WifiSetup || view.modal == Modal::HomeAssistant || StickyNetwork::syncActive()) return;
  if (view.modal == Modal::HomeAction || view.modal == Modal::HomeRooms || view.modal == Modal::HomePower ||
      view.modal == Modal::HomeToday) {
    if (view.modal == Modal::HomeAction && view.homeActionResult == HomeActionResult::Sending) return;
    view.modal = Modal::None;
    view.focused = -1;
    if (!paint(false, true)) {
      requestPaint(true);
      return;
    }
  }
  if (data.haPendingBeep) {
    finishBuzzer();
    playPendingHomeAssistantBeep();
    finishBuzzer();
  }
  const uint32_t syncSeconds = testStandbyOnUsb ? kTestSyncSeconds : settings.standbySeconds;
  const uint32_t sleepMs = syncSeconds * 1000 - (afterTimerSync ? min(millis(), (syncSeconds - 1) * 1000UL) : 0);
  const uint64_t sleepUs = static_cast<uint64_t>(sleepMs) * 1000;
  if (esp_sleep_enable_timer_wakeup(sleepUs) != ESP_OK) {
    Serial1.println("Could not arm standby timer. Staying awake.");
    lastActivity = millis();
    return;
  }
  const bool wantMotion = settings.standbyWake == StandbyWake::Motion;
  bool motionArmed = wantMotion && armMotionWake();
  bool buttonsArmed = armSleepButtons(false, motionArmed ? kMotionWakeMask : 0);
  if (!buttonsArmed && motionArmed) {
    disarmMotionWake();
    motionArmed = false;
    buttonsArmed = armSleepButtons(false);
  }
  if (wantMotion) Serial1.println(motionArmed ? "Motion wake armed" : "Motion wake unavailable; timer and buttons remain enabled");
  // A button pressed as automatic standby starts should wake the device.
  if (!buttonsArmed) {
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    initializeButtons();
    Serial1.println("Could not arm side-button wake. Staying awake.");
    lastActivity = millis();
    return;
  }
  bool touchArmed = false;
  bool retryTouchWake = false;
  if (settings.standbyWake == StandbyWake::DoubleTap) {
    const bool recoveryAttempt = afterTimerSync && !detectedTouchAddress && standbySnapshot.retryTouchWake;
    if (recoveryAttempt) initializeTouch();
    touchArmed = armDoubleTapWake();
    // If the controller could not be armed, let the next timer wake reset it once.
    retryTouchWake = !touchArmed && !recoveryAttempt && (!afterTimerSync || detectedTouchAddress);
    Serial1.println(touchArmed ? "Double-tap wake armed" : "Double-tap wake unavailable; timer and buttons remain enabled");
  }
  standbySnapshot = {data, view, displayModeBeforeDemo, liveDemoStep, quarterTurns,
                     partialUpdates, testStandbyOnUsb, motionArmed,
                     touchArmed ? detectedTouchAddress : uint8_t{0},
                     retryTouchWake,
                     touchArmed ? standbyTimeUs() + static_cast<int64_t>(sleepUs) : 0, true};
  Serial1.printf("Auto standby: dashboard retained, timer %lu ms, side buttons armed\n", sleepMs);
  enterDeepSleep(motionArmed, touchArmed);
}

void ARDUINO_ISR_ATTR noteStandbyButtonPress() {
  standbyButtonPressed = true;
}

void ARDUINO_ISR_ATTR noteStandbyTouchInterrupt() {
  standbyTouchInterrupted = true;
}

void sleepNow() {
  sleepRequested = false;
  if (view.modal == Modal::WifiSetup) closeWifiSetup();
  if (view.modal == Modal::HomeAssistant) closeHomeAssistantPair();
  if (view.modal == Modal::HomeAction || view.modal == Modal::HomeRooms) {
    if (view.modal == Modal::HomeAction && view.homeActionResult == HomeActionResult::Sending) StickyNetwork::stop();
    view.modal = Modal::None;
  }
  view.sleeping = true;
  view.focused = -1;
  if (settings.sleepChime) {
    finishBuzzer();
    Serial1.println("Playing sleep chime");
    playBuzzer(kSleepChime);
  }
  if (!paint(false)) {
    view.sleeping = false;
    requestPaint(true);
    return;
  }
  finishBuzzer();
  if (!armSleepButtons()) {
    Serial1.println("Could not arm side-button wake. Staying awake.");
    initializeButtons();
    view.sleeping = false;
    requestPaint(true);
    return;
  }
  retainedDemo = {static_cast<uint8_t>(view.page), view.settingsPage, data.evLimit, static_cast<uint8_t>(data.weather),
                  data.evCharging, data.evPvSurplus, data.sampleHomeEnabled, data.sampleBackupEnabled,
                  view.homeRoom, view.homePage, view.homeControls, view.homeExpanded};
  standbySnapshot.valid = false;
  Serial1.println(rearmWakeOnRelease ? "Deep sleep with held buttons. Release to re-arm wake." :
                                      "Deep sleep. Press any side button to wake.");
  enterDeepSleep();
}
}  // namespace

void stickySetup() {
  const auto wakeCause = esp_sleep_get_wakeup_cause();
  const bool externalWake = wakeCause == ESP_SLEEP_WAKEUP_EXT1;
  const bool touchInterruptWake = standbySnapshot.valid && standbySnapshot.touchGestureAddress &&
                                  wakeCause == ESP_SLEEP_WAKEUP_EXT0;
  const uint64_t wakePins = externalWake ? esp_sleep_get_ext1_wakeup_status() : 0;
  const bool motionWake = standbySnapshot.valid && standbySnapshot.motionWakeArmed &&
                          (wakePins & kMotionWakeMask) && !(wakePins & kButtonMask);
  bool buttonWake = externalWake && !motionWake;
  if (buttonWake && rearmWakeOnRelease) {
    // A key release only re-arms the wake inputs. Keep the screen and buzzer off.
    delay(kButtonDebounceMs);
    if (armSleepButtons()) {
      holdSleepOutputs();
      Serial1.begin(115200, SERIAL_8N1, 44, 43);
      Serial1.println(rearmWakeOnRelease ? "Still waiting for held buttons to release." :
                                          "Buttons released. Side-button wake re-armed.");
      Serial1.flush();
      esp_deep_sleep_start();
    }
  }
  rearmWakeOnRelease = false;
  const bool fromStandby = standbySnapshot.valid && (externalWake || touchInterruptWake || wakeCause == ESP_SLEEP_WAKEUP_TIMER);
  bool timerWake = fromStandby && wakeCause == ESP_SLEEP_WAKEUP_TIMER;
  const uint8_t retainedTouch = fromStandby ? standbySnapshot.touchGestureAddress : 0;
  initializePower(retainedTouch != 0);
  Serial1.begin(115200, SERIAL_8N1, 44, 43);
  initializeButtons();
  pinMode(kExternalPower, INPUT);
  if (retainedTouch) {
    rtc_gpio_deinit(kTouchInterrupt);
    pinMode(kTouchInterrupt, INPUT);
    if (Wire.begin(kTouchSda, kTouchScl, 400000)) {
      Wire.setTimeOut(25);
      detectedTouchAddress = retainedTouch;
    }
  }
  uint8_t gestureCode = 0;
  const bool touchReady = (touchInterruptWake || timerWake) && takeTouchGesture(gestureCode);
  const bool doubleTapAtBoot = touchReady && gestureCode == kTouchDoubleTap;
  bool doubleTapWake = doubleTapAtBoot;
  if (touchInterruptWake) {
    buttonWake = buttonHeld();
    if (!doubleTapWake && !buttonWake && (standbySnapshot.testOnUsb || digitalRead(kExternalPower) == LOW)) {
      resumeAfterIgnoredGesture(touchReady);
      timerWake = true;
    }
  }
  standbySnapshot.valid = false;
  Serial1.printf("ESPSticky sample dashboard. External power: %s\n", digitalRead(kExternalPower) ? "USB" : "battery");
  if (timerWake) {
    for (int pin : kButtons) attachInterrupt(pin, noteStandbyButtonPress, FALLING);
    if (buttonHeld()) standbyButtonPressed = true;
    if (detectedTouchAddress) attachInterrupt(kTouchInterrupt, noteStandbyTouchInterrupt, RISING);
  }
  loadSettings();
  if ((fromStandby && standbySnapshot.motionWakeArmed) || settings.standbyWake == StandbyWake::Motion) disarmMotionWake();
  if (fromStandby) {
    if (doubleTapWake) Serial1.println("Standby wake: double tap");
    else if (timerWake) Serial1.println("Standby wake: timer");
    else if (motionWake) Serial1.println("Standby wake: motion");
    else if (buttonWake) Serial1.println("Standby wake: side button");
    data = standbySnapshot.data;
    view = standbySnapshot.view;
    liveDemoStep = standbySnapshot.demoStep;
    displayModeBeforeDemo = standbySnapshot.displayModeBeforeDemo;
    if (view.liveDemo) settings.displayMode = DisplayMode::Fast;
    testStandbyOnUsb = standbySnapshot.testOnUsb;
  } else if (buttonWake) {
    if (retainedDemo.page <= static_cast<uint8_t>(Page::Settings)) view.page = static_cast<Page>(retainedDemo.page);
    if (retainedDemo.settingsPage == SettingsPage::More) view.settingsPage = SettingsPage::More;
    view.homeRoom = retainedDemo.homeRoom;
    view.homePage = retainedDemo.homePage;
    view.homeControls = retainedDemo.homeControls;
    view.homeExpanded = retainedDemo.homeExpanded;
    if (!data.homeAssistant) {
      if (retainedDemo.weather < static_cast<uint8_t>(Weather::Count)) data.weather = static_cast<Weather>(retainedDemo.weather);
      for (uint8_t limit : kCurrentPresets) if (limit == retainedDemo.amps) data.evLimit = limit;
      data.evCharging = retainedDemo.charging;
      data.evPvSurplus = retainedDemo.pvSurplus;
      data.sampleHomeEnabled = retainedDemo.homeLoad;
      data.sampleBackupEnabled = retainedDemo.backupLoad;
      data.homeWatts = retainedDemo.homeLoad ? kSampleHomeWatts : 0;
      data.backupWatts = retainedDemo.backupLoad ? kSampleBackupWatts : 0;
    }
  }
  if (!data.homeAssistant && !data.homeTiles.roomCount) loadSampleHomeRooms(data.homeTiles);
  if (!fromStandby && !data.homeAssistant) refreshHomeSelection();
  if ((buttonWake || doubleTapWake) && settings.wakeChime) {
    Serial1.println("Playing wake chime");
    playBuzzer(kWakeChime);
  }
  displayReady = display.begin();
  if (!displayReady) {
    Serial1.println("Sticky display initialization failed. Check Seeed_GFX2 and the board settings.");
    return;
  }
  if (!configureDisplayMode(settings.displayMode)) configureDisplayMode(DisplayMode::Fast);
  baseRotation = display.getRotation();
  // The Sticky profile starts the panel with the side buttons at the top.
  // Seeed_GFX's wrapper keeps its own rotation, which fixed settings use.
  const auto *product = ProductCatalog::find(Seeed_Product::reTerminal_Sticky);
  buttonsUpOffset = ((product ? product->initialRotation : 2) + 4 - baseRotation) & 3;
  const uint8_t turns = settings.rotation == Rotation::Auto ? buttonsUpOffset : static_cast<uint8_t>(settings.rotation);
  applyRotation(fromStandby ? standbySnapshot.quarterTurns : turns);
  if (fromStandby && settings.displayMode == DisplayMode::Fast) {
    // Rebuild the frame that is still visible before changing any readings.
    view = standbySnapshot.view;
    auto &panel = static_cast<Panel_EPaper &>(display.panel());
    ui.paint(data, settings, view, wifiSetup, haPairing);
    previousMonoValid = panel.frameBuffer() && rememberMonoFrame(panel, panel.frameBuffer());
    panelBaselinePending = previousMonoValid;
    partialUpdates = standbySnapshot.partialUpdates;
  }
  uint32_t now = millis();
  readStickyBattery(now);
  readStickyClock(now);
  readStickyClimate(now);
  if (timerWake && !doubleTapWake && !standbyButtonPressed && !buttonHeld()) {
    if (useNetworkSamples()) {
      const StickyNetwork::FetchContext context{digitalRead(kExternalPower) == LOW, true, showingSolarHistory()};
      if (StickyNetwork::startSync(data, context)) {
        while (!standbyButtonPressed && !buttonHeld() &&
               !StickyNetwork::pollSync(preferences, data, context)) {
          if (standbyTouchInterrupted) {
            standbyTouchInterrupted = false;
            doubleTapWake = takeTouchGesture(gestureCode) && gestureCode == kTouchDoubleTap;
            if (doubleTapWake) break;
          }
          delay(20);
        }
        StickyNetwork::stopSync();
      }
    } else advanceSampleReadings(now);
    refreshHomeSelection();
  }
  requestPaint(!previousMonoValid);
  if (timerWake && !doubleTapWake && !standbyButtonPressed && !buttonHeld() && autoStandbyOnBattery()) {
    if (flushPendingPaint(true)) {
      doubleTapWake = takeTouchGesture(gestureCode) && gestureCode == kTouchDoubleTap;
      if (!doubleTapWake) sleepAutomatically(true);
    }
  }
  if (timerWake) {
    for (int pin : kButtons) detachInterrupt(pin);
    if (detectedTouchAddress) detachInterrupt(kTouchInterrupt);
    if (doubleTapWake && !doubleTapAtBoot) Serial1.println("Standby wake: double tap during timer update");
    if (!doubleTapAtBoot && (doubleTapWake || standbyButtonPressed || buttonHeld()) && settings.wakeChime) playBuzzer(kWakeChime);
    standbyButtonPressed = false;
  }
  initializeTouch();
  updateImuMode();
  flushPendingPaint(fromStandby);
  wasStandbyEligible = autoStandbyOnBattery();
  lastActivity = inputReadyAt = lastLiveDemoUpdate = millis();
  const bool retryOnWake = !timerWake && data.homeAssistant && !data.sampleFeedOnline;
  nextSampleSync = fromStandby && !retryOnWake ? millis() + kAwakeSyncSeconds * 1000 : 0;
  uint8_t resolution[4];
  if (detectedTouchAddress && readRegisters(Wire, detectedTouchAddress, 0x8048, true, resolution, sizeof(resolution))) {
    Serial1.printf("GT911 resolution %u x %u, panel %s\n", resolution[0] | (resolution[1] << 8),
                   resolution[2] | (resolution[3] << 8), display.panel().driver().name());
  }
}

void stickyLoop() {
  if (!displayReady) {
    delay(100);
    return;
  }
  const uint32_t now = millis();
  if (buzzerActive && static_cast<int32_t>(now - buzzerIdleAt) >= 0) stopBuzzer();
  pollUsbCommands(now);
  if (static_cast<int32_t>(now - nextRtcPoll) >= 0) readStickyClock(now);
  if (now - lastBatteryPoll >= kBatteryPollMs) readStickyBattery(now);
  if (display.width() > display.height() && static_cast<int32_t>(now - nextClimatePoll) >= 0) readStickyClimate(now);
  pollButtons(now);
  pollTouch(now);
  const bool standbyEligible = autoStandbyOnBattery();
  if (standbyEligible != wasStandbyEligible) {
    lastActivity = now;
    wasStandbyEligible = standbyEligible;
    Serial1.printf("Auto standby %s\n", standbyEligible ? "available on battery" : "paused");
  }
  updateImuMode();
  pollMotion(now);
  if (sleepRequested) sleepNow();
  if (sleepChord == SleepChord::Idle && !gesture.down) {
    pollNetwork(millis());
    playPendingHomeAssistantBeep();
  }
  if (view.liveDemo && !sleepRequested && sleepChord == SleepChord::Idle &&
      now - lastLiveDemoUpdate >= kLiveDemoIntervalMs) advanceSampleReadings(now);
  if (sleepChord == SleepChord::Idle && !(gesture.down && gesture.pageSwipe) &&
      (!nextKeyboardRedraw || (!gesture.down && static_cast<int32_t>(now - nextKeyboardRedraw) >= 0))) {
    nextKeyboardRedraw = 0;
    flushPendingPaint(view.modal == Modal::WifiSetup || view.modal == Modal::HomeAssistant);
  }
  const uint32_t idleMs = testStandbyOnUsb ? kTestIdleMs : kStandbyIdleMs;
  if (standbyEligible && inputArmed && sleepChord == SleepChord::Idle && !buzzerActive && millis() - lastActivity >= idleMs) {
    sleepAutomatically();
  }
  delay(8);
}
