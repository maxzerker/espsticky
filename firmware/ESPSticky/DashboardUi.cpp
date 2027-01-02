#include "DashboardUi.h"

#include <font/GFXFF/FreeSansBold9pt7b.h>
#include <font/GFXFF/FreeSansBold12pt7b.h>
#include <font/GFXFF/FreeSansBold18pt7b.h>
#include <panel/Panel_EPaper.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <algorithm>

namespace {
constexpr int kMargin = 14;
constexpr int kGap = 12;
constexpr int kContentTop = 56;
constexpr int kWeatherIconSize = 45;
constexpr uint8_t kDarkGray = 1;
constexpr uint8_t kLightGray = 2;

#include "WeatherArtwork.h"

Box inset(Box box, int amount) {
  return {box.x + amount, box.y + amount, box.w - 2 * amount, box.h - 2 * amount};
}

Box column(Box box, int index, int count, int gap) {
  const int usable = box.w - (count - 1) * gap;
  const int start = usable * index / count;
  const int end = usable * (index + 1) / count;
  return {box.x + start + index * gap, box.y, end - start, box.h};
}

void formatWatts(char *text, size_t length, int watts) {
  if (watts == kUnavailableReading) {
    snprintf(text, length, "--");
    return;
  }
  const int magnitude = abs(watts);
  if (magnitude > 0 && magnitude < 10) {
    snprintf(text, length, "%d W", watts);
  } else {
    const int centiKw = (magnitude + 5) / 10;
    snprintf(text, length, "%s%d.%02d kW", watts < 0 ? "-" : "", centiKw / 100, centiKw % 100);
  }
}

void formatTenths(char *text, size_t length, int tenths, const char *suffix) {
  if (tenths == kUnavailableReading) {
    snprintf(text, length, "--");
    return;
  }
  const int magnitude = abs(tenths);
  snprintf(text, length, "%s%d.%d%s", tenths < 0 ? "-" : "", magnitude / 10, magnitude % 10, suffix);
}

void formatEnergy(char *text, size_t length, int tenths) {
  formatTenths(text, length, tenths, " kWh");
}

void formatKilowatts(char *text, size_t length, int watts) {
  if (watts == kUnavailableReading) snprintf(text, length, "--");
  else snprintf(text, length, "%d.%02d", watts / 1000, (watts % 1000) / 10);
}

int absoluteWatts(int watts) { return watts == kUnavailableReading ? watts : abs(watts); }

const char *direction(int watts, const char *positive, const char *negative) {
  if (watts == kUnavailableReading) return "Unavailable";
  return watts > 0 ? positive : watts < 0 ? negative : "Idle";
}

struct BatteryEstimate {
  char duration[24] = {};
  char finish[24] = {};
  char finishTime[6] = {};
  char finishDay[9] = {};
};

BatteryEstimate batteryEstimate(const DashboardData &data) {
  BatteryEstimate estimate;
  if (data.homeBatterySoc < 0 || data.homeBatterySoc > 100 ||
      data.batteryWatts == kUnavailableReading || !data.batteryWatts) return estimate;
  const bool charging = data.batteryWatts > 0;
  int minutes = data.batteryEtaMinutes;
  int target = data.batteryTargetHundredths;
  if (!data.homeAssistant) {
    // The sample battery is 10 kWh with an 85% charge target and a 15% reserve.
    const int sampleLimit = charging ? 85 : 15;
    target = sampleLimit * 100;
    const int remainingWh = 100 * (charging ? sampleLimit - data.homeBatterySoc : data.homeBatterySoc - sampleLimit);
    const int watts = abs(data.batteryWatts);
    minutes = (std::max(0, remainingWh) * 60 + watts / 2) / watts;
  }
  if (minutes < 0) return estimate;

  char targetLabel[12] = {};
  if (target >= 0) {
    const int percent = target / 100;
    const int fraction = target % 100;
    if (fraction == 0) snprintf(targetLabel, sizeof(targetLabel), " to %d%%", percent);
    else if (fraction % 10 == 0) snprintf(targetLabel, sizeof(targetLabel), " to %d.%d%%", percent, fraction / 10);
    else snprintf(targetLabel, sizeof(targetLabel), " to %d.%02d%%", percent, fraction);
  }
  if (minutes >= 24 * 60) {
    snprintf(estimate.duration, sizeof(estimate.duration), "%dd %dh%s", minutes / 1440, minutes / 60 % 24, targetLabel);
  } else if (minutes >= 60) {
    snprintf(estimate.duration, sizeof(estimate.duration), "%dh %dm%s", minutes / 60, minutes % 60, targetLabel);
  } else {
    snprintf(estimate.duration, sizeof(estimate.duration), "%dm%s", minutes, targetLabel);
  }

  const int32_t measured = data.homeAssistant ? data.batteryEstimateUtcMinute : data.stickyUtcMinute;
  const int32_t finish = measured + minutes;
  if (data.stickyUtcMinute <= 0 || measured <= 0 || finish < data.stickyUtcMinute) return estimate;

  constexpr int minutesPerDay = 24 * 60;
  const int32_t finishLocal = finish + data.stickyUtcOffsetMinutes;
  const int32_t nowLocal = data.stickyUtcMinute + data.stickyUtcOffsetMinutes;
  const int daysAway = finishLocal / minutesPerDay - nowLocal / minutesPerDay;
  const time_t time = static_cast<time_t>(finishLocal) * 60;
  struct tm local{};
  if (gmtime_r(&time, &local)) {
    const char *format = daysAway == 0 ? "at %H:%M" : daysAway == 1 ? "%H:%M tomorrow" : "%d/%m/%y %H:%M";
    strftime(estimate.finish, sizeof(estimate.finish), format, &local);
    strftime(estimate.finishTime, sizeof(estimate.finishTime), "%H:%M", &local);
    if (daysAway == 1) strlcpy(estimate.finishDay, "Tomorrow", sizeof(estimate.finishDay));
    else if (daysAway > 1) strftime(estimate.finishDay, sizeof(estimate.finishDay), "%d/%m/%y", &local);
  }
  return estimate;
}

void formatStandbyPeriod(char *text, size_t length, uint16_t seconds) {
  if (seconds < 60) snprintf(text, length, "%u sec", static_cast<unsigned>(seconds));
  else snprintf(text, length, "%u min", static_cast<unsigned>(seconds / 60));
}
}  // namespace

uint16_t DashboardUi::gray(uint8_t level, uint16_t monochrome) const {
  return grayscale_ ? level : monochrome;
}

uint16_t DashboardUi::white() const { return gray(3, TFT_WHITE); }

void DashboardUi::weatherShade(Box box, uint8_t level) {
  if (!fastDisplay_ || level == 0 || level == 3) {
    display_.fillRect(box.x, box.y, box.w, box.h, gray(level, level < 2 ? TFT_BLACK : TFT_WHITE));
    return;
  }
  const uint8_t rotation = display_.getRotation();
  const Box native = rotateBox(box, width_, height_, rotation);
  const int stride = (((rotation & 1) ? height_ : width_) + 7) / 8;
  auto &panel = static_cast<Panel_EPaper &>(display_.panel());
  auto *frame = panel.frameBuffer();
  // Repeat a 4 x 4 ordered dither at native resolution, with the same phase on every redraw.
  constexpr uint8_t lightRows[] = {0x55, 0xFF, 0x77, 0xFF};
  const int first = native.x / 8;
  const int last = (native.right() - 1) / 8;
  const uint8_t firstMask = 0xFF >> (native.x & 7);
  const uint8_t lastMask = 0xFF << ((8 - (native.right() & 7)) & 7);
  for (int y = native.y; y < native.bottom(); ++y) {
    auto *row = frame + y * stride;
    const uint8_t pattern = level == kLightGray ? lightRows[y & 3] : ~lightRows[y & 3];
    for (int index = first; index <= last; ++index) {
      const uint8_t mask = (index == first ? firstMask : 0xFF) & (index == last ? lastMask : 0xFF);
      row[index] = (row[index] & ~mask) | (pattern & mask);
    }
  }
}

void DashboardUi::add(Box box, Action action, uint8_t value, bool focusable, Box tapArea) {
  if (count_ < static_cast<int>(sizeof(targets_) / sizeof(targets_[0]))) {
    targets_[count_++] = {box, tapArea.w > 0 ? tapArea : box, action, value, focusable};
  }
}

TouchTarget DashboardUi::target(int index) const {
  return index >= 0 && index < count_ ? targets_[index] : TouchTarget{};
}

TouchTarget DashboardUi::hit(int x, int y) const {
  for (int index = count_ - 1; index >= 0; --index) {
    if (targets_[index].tapArea.contains(x, y)) return targets_[index];
  }
  return {};
}

int DashboardUi::moveFocus(int index, int step) const {
  if (!count_) return -1;
  if (index < 0) index = step > 0 ? count_ - 1 : 0;
  for (int attempt = 0; attempt < count_; ++attempt) {
    index = (index + step + count_) % count_;
    if (targets_[index].focusable) return index;
  }
  return -1;
}

void DashboardUi::text(const char *value, int x, int y, uint8_t font, uint8_t align,
                       uint16_t color, uint8_t scale) {
  display_.setTextDatum(align);
  display_.setTextSize(scale);
  display_.setTextColor(color);
  display_.drawString(value, x, y, font);
}

void DashboardUi::bold(const char *value, int x, int y, uint8_t align, uint16_t color, bool large) {
  display_.setFreeFont(large ? &FreeSansBold18pt7b : &FreeSansBold12pt7b);
  text(value, x, y, 1, align, color);
  display_.setFreeFont();
}

void DashboardUi::compactBold(const char *value, int x, int y, uint8_t align, uint16_t color) {
  display_.setFreeFont(&FreeSansBold9pt7b);
  text(value, x, y, 1, align, color);
  display_.setFreeFont();
}

void DashboardUi::fittedBold(const char *value, Box box, bool large, uint16_t ink, bool centered) {
  char label[48];
  snprintf(label, sizeof(label), "%s", value);
  display_.setTextSize(1);
  display_.setFreeFont(large ? &FreeSansBold18pt7b : &FreeSansBold12pt7b);
  if (display_.textWidth(label, 1) > box.w) display_.setFreeFont(&FreeSansBold9pt7b);
  if (display_.textWidth(label, 1) > box.w) {
    for (int length = std::min<int>(strlen(label) - 1, sizeof(label) - 4); length >= 0; --length) {
      strcpy(label + length, "...");
      if (display_.textWidth(label, 1) <= box.w) break;
    }
  }
  text(label, box.x + (centered ? box.w / 2 : 0), box.y + box.h / 2, 1,
       centered ? MC_DATUM : ML_DATUM, ink);
  display_.setFreeFont();
}

void DashboardUi::button(Box box, const char *label, bool selected, Action action,
                         uint8_t value, bool enabled, Box tapArea) {
  if (selected) display_.fillRoundRect(box.x, box.y, box.w, box.h, 5, TFT_BLACK);
  else {
    display_.drawRoundRect(box.x, box.y, box.w, box.h, 5, TFT_BLACK);
    display_.drawRoundRect(box.x + 1, box.y + 1, box.w - 2, box.h - 2, 4, TFT_BLACK);
  }
  display_.setTextSize(1);
  display_.setFreeFont(&FreeSansBold12pt7b);
  if (display_.textWidth(label, 1) > box.w - 12) display_.setFreeFont(&FreeSansBold9pt7b);
  text(label, box.x + box.w / 2, box.y + box.h / 2, 1, MC_DATUM,
       selected ? white() : TFT_BLACK);
  display_.setFreeFont();
  if (enabled) add(box, action, value, true, tapArea);
}

void DashboardUi::number(const char *value, const char *unit, int x, int y,
                         uint16_t color, uint8_t font) {
  text(value, x, y, font, TL_DATUM, color);
  const int valueWidth = display_.textWidth(value, font);
  const int valueHeight = display_.fontHeight(font);
  text(unit, x + valueWidth + 6, y + valueHeight - 5, 4, BL_DATUM, color);
}

void DashboardUi::power(int watts, int x, int y, uint8_t align, uint16_t color) {
  char value[18];
  formatWatts(value, sizeof(value), watts);
  text(value, x, y, 4, align, color);
}

void DashboardUi::percentage(int value, int x, int y, uint8_t font, uint8_t align, uint16_t ink) {
  const bool known = value >= 0 && value <= 100;
  char digits[5] = "--";
  if (known) snprintf(digits, sizeof(digits), "%d", value);
  display_.setTextSize(1);
  if (font == 1) display_.setFreeFont(&FreeSansBold9pt7b);
  const int digitWidth = display_.textWidth(digits, font);
  const int markSize = font == 6 ? 22 : font == 4 ? 17 : 13;
  const int width = digitWidth + (known ? markSize + 3 : 0);
  const int left = align == MC_DATUM ? x - width / 2 : align == MR_DATUM ? x - width : x;
  text(digits, left, y, font, ML_DATUM, ink);
  if (font == 1) display_.setFreeFont();
  if (!known) return;

  // Draw the slash and dots directly. Font 2's percent bitmap has a bad row stride.
  const int markX = left + digitWidth + 3;
  const int radius = markSize / 5;
  const int half = markSize / 2;
  display_.drawCircle(markX + radius, y - half + radius, radius, ink);
  display_.drawCircle(markX + markSize - 1 - radius, y + half - radius, radius, ink);
  display_.drawLine(markX + 1, y + half, markX + markSize - 2, y - half, ink);
  if (markSize >= 17) display_.drawLine(markX + 2, y + half, markX + markSize - 1, y - half, ink);
}

void DashboardUi::batteryIcon(int soc, int x, int y, int width, uint16_t ink, uint16_t paper) {
  const int height = width / 2;
  display_.fillRect(x, y, width, height, paper);
  display_.drawRoundRect(x, y, width, height, 2, ink);
  if (width >= 26) display_.drawRoundRect(x + 1, y + 1, width - 2, height - 2, 2, ink);
  display_.fillRect(x + width, y + height / 3, 3, std::max(2, height / 3), ink);
  if (soc >= 0 && soc <= 100) {
    const int fill = (width - 6) * soc / 100;
    const uint16_t charge = ink == TFT_BLACK ? gray(kDarkGray, ink) : ink;
    if (fill > 0) display_.fillRect(x + 3, y + 3, fill, height - 6, charge);
  }
}

void DashboardUi::header(const DashboardData &data, bool sleeping) {
  constexpr int y = 24;
  const int right = width_ - kMargin;
  const int iconX = right - 79;
  const int wifiRight = iconX - 12;
  bold(data.stickyDateTime, kMargin, y, ML_DATUM);
  int wifiLeft = kMargin;
  if (!portrait_ && data.stickyHumidity >= 0) {
    const int tenths = data.stickyTemperatureTenths;
    const int magnitude = abs(tenths);
    char temperature[10];
    snprintf(temperature, sizeof(temperature), "%s%d.%d", tenths < 0 ? "-" : "", magnitude / 10, magnitude % 10);
    char climate[25];
    snprintf(climate, sizeof(climate), "%s  C   %d%%", temperature, data.stickyHumidity);
    display_.setTextSize(1);
    display_.setFreeFont(&FreeSansBold12pt7b);
    const int climateWidth = display_.textWidth(climate, 1);
    const int climateLeft = (width_ - climateWidth) / 2;
    const int degreeX = climateLeft + display_.textWidth(temperature, 1) + 5;
    text(climate, climateLeft, y, 1, ML_DATUM);
    display_.drawCircle(degreeX, y - 7, 2, TFT_BLACK);
    display_.setFreeFont();
    wifiLeft = climateLeft + climateWidth + 12;
  }
  if (sleeping || !data.wifiSsid[0]) {
    compactBold(sleeping ? "Wi-Fi off" : "Wi-Fi setup", wifiRight, y, MR_DATUM);
  } else {
    char name[sizeof(data.wifiSsid)];
    strlcpy(name, data.wifiSsid, sizeof(name));
    for (char *c = name; *c; ++c) if (*c < ' ' || *c > '~') *c = '?';
    char status[18];
    if (data.sampleFeedOnline) snprintf(status, sizeof(status), "%d dBm", data.wifiRssi);
    else strlcpy(status, data.wifiRssi ? (data.homeAssistant ? "HA offline" : "No feed") : "No Wi-Fi", sizeof(status));
    if (portrait_) {
      display_.setFreeFont(&FreeSansBold12pt7b);
      const int remaining = wifiRight - kMargin - display_.textWidth(data.stickyDateTime, 1) - 9;
      display_.setFreeFont(&FreeSansBold9pt7b);
      size_t length = strlen(name);
      while (length && display_.textWidth(name, 1) > remaining) name[--length] = '\0';
      display_.setFreeFont();
      compactBold(name, wifiRight, y - 9, MR_DATUM);
      compactBold(status, wifiRight, y + 10, MR_DATUM);
    } else {
      char network[56];
      size_t length = strlen(name);
      display_.setFreeFont(&FreeSansBold9pt7b);
      snprintf(network, sizeof(network), "%s  %s", name, status);
      while (length && display_.textWidth(network, 1) > wifiRight - wifiLeft) {
        name[--length] = '\0';
        snprintf(network, sizeof(network), "%s%s%s", name, length ? "  " : "", status);
      }
      display_.setFreeFont();
      compactBold(network, wifiRight, y, MR_DATUM);
    }
  }
  batteryIcon(data.stickyBatterySoc, iconX, y - 6, 24, TFT_BLACK, white());
  percentage(data.stickyBatterySoc, right, y, data.stickyBatterySoc == 100 ? 1 : 4, MR_DATUM, TFT_BLACK);
  display_.fillRect(kMargin, 46, width_ - 2 * kMargin, 2, TFT_BLACK);
}

void DashboardUi::navigation(Page page) {
  const Box nav{kMargin, height_ - 51, width_ - 2 * kMargin, 41};
  display_.drawRoundRect(nav.x, nav.y, nav.w, nav.h, 7, TFT_BLACK);
  constexpr int gap = 5;
  for (int index = 0; index < 4; ++index) {
    const Box tab = column(nav, index, 4, gap);
    const int left = index == 0 ? 0 : tab.x - gap / 2;
    const int right = index == 3 ? width_ : tab.right() + gap - gap / 2;
    const Box tapArea{left, nav.y - 4, right - left, height_ - nav.y + 4};
    const bool active = index == static_cast<int>(page);
    const Box face = inset(tab, 3);
    if (active) display_.fillRoundRect(face.x, face.y, face.w, face.h, 5, TFT_BLACK);
    bold(kPageNames[index], tab.x + tab.w / 2, tab.y + tab.h / 2, MC_DATUM, active ? white() : TFT_BLACK);
    add(tab, Action::Page, index, true, tapArea);
  }
}

void DashboardUi::weatherIcon(Weather weather, int x, int y, uint16_t ink, uint16_t paper) {
  const auto line = [&](int x0, int y0, int x1, int y1) {
    display_.drawLine(x + x0, y + y0, x + x1, y + y1, ink);
  };
  const auto rainDrop = [&](int dx, int dy, int length) {
    line(dx, dy, dx - 3, dy + length);
    line(dx + 1, dy, dx - 2, dy + length);
  };
  const auto flake = [&](int cx, int cy) {
    display_.drawFastHLine(x + cx - 3, y + cy, 7, ink);
    display_.drawFastVLine(x + cx, y + cy - 3, 7, ink);
    line(cx - 2, cy - 2, cx + 2, cy + 2);
    line(cx - 2, cy + 2, cx + 2, cy - 2);
  };
  const auto gust = [&](int from, int to, int row) {
    display_.fillRect(x + from, y + row, to - from, 2, ink);
    line(to, row, to + 3, row - 2);
    line(to + 3, row - 2, to + 3, row - 5);
    line(to + 3, row - 5, to, row - 7);
    line(to, row - 7, to - 3, row - 7);
  };
  if (weather == Weather::ClearNight) {
    display_.fillCircle(x + 18, y + 23, 13, ink);
    display_.fillCircle(x + 23, y + 18, 11, paper);
    display_.fillRect(x + 34, y + 10, 2, 9, ink);
    display_.fillRect(x + 31, y + 13, 8, 2, ink);
    return;
  }
  if (weather == Weather::Exceptional) {
    for (int inset = 0; inset < 2; ++inset) {
      line(22, 6 + inset * 3, 4 + inset * 3, 37 - inset);
      line(22, 6 + inset * 3, 40 - inset * 3, 37 - inset);
    }
    display_.fillRect(x + 4, y + 36, 37, 2, ink);
    display_.fillRect(x + 20, y + 17, 4, 11, ink);
    display_.fillCircle(x + 22, y + 32, 2, ink);
    return;
  }
  if (weather == Weather::Windy) {
    gust(6, 30, 16);
    gust(4, 36, 25);
    gust(12, 28, 34);
    return;
  }
  if (weather == Weather::Sunny || weather == Weather::PartlyCloudy) {
    const int cx = x + (weather == Weather::Sunny ? 22 : 14);
    const int cy = y + (weather == Weather::Sunny ? 22 : 14);
    display_.drawCircle(cx, cy, 7, ink);
    display_.drawFastHLine(cx - 13, cy, 4, ink);
    display_.drawFastHLine(cx + 10, cy, 4, ink);
    display_.drawFastVLine(cx, cy - 13, 4, ink);
    display_.drawFastVLine(cx, cy + 10, 4, ink);
    display_.drawLine(cx - 9, cy - 9, cx - 12, cy - 12, ink);
    display_.drawLine(cx + 9, cy - 9, cx + 12, cy - 12, ink);
    display_.drawLine(cx - 9, cy + 9, cx - 12, cy + 12, ink);
    display_.drawLine(cx + 9, cy + 9, cx + 12, cy + 12, ink);
    if (weather == Weather::Sunny) return;
  }
  const int cloudY = y + (weather == Weather::WindyCloudy ? -5 : 0);
  display_.fillCircle(x + 11, cloudY + 23, 7, ink);
  display_.fillCircle(x + 21, cloudY + 18, 10, ink);
  display_.fillCircle(x + 32, cloudY + 23, 7, ink);
  display_.fillRect(x + 11, cloudY + 22, 22, 8, ink);
  if (weather == Weather::PartlyCloudy) {
    display_.drawFastHLine(x + 9, y + 25, 27, paper);
  } else if (weather == Weather::WindyCloudy) {
    gust(6, 36, 33);
    gust(10, 27, 41);
  } else if (weather == Weather::LightRain || weather == Weather::Rain || weather == Weather::Pouring) {
    const int drops = weather == Weather::LightRain ? 2 : weather == Weather::Rain ? 3 : 4;
    const int length = weather == Weather::LightRain ? 4 : weather == Weather::Rain ? 7 : 10;
    const int first = 22 - (drops - 1) * 9 / 2;
    for (int index = 0; index < drops; ++index) {
      rainDrop(first + index * 9, 33, length);
    }
  } else if (weather == Weather::Thunder || weather == Weather::ThunderRain) {
    for (int offset = 0; offset < 2; ++offset) {
      line(24 + offset, 28, 18 + offset, 35);
      line(18 + offset, 35, 24 + offset, 35);
      line(24 + offset, 35, 19 + offset, 43);
    }
    if (weather == Weather::ThunderRain) {
      rainDrop(12, 33, 7);
      rainDrop(34, 33, 7);
    }
  } else if (weather == Weather::Fog) {
    display_.fillRect(x + 7, y + 34, 28, 2, ink);
    display_.fillRect(x + 11, y + 40, 20, 2, ink);
  } else if (weather == Weather::Snow) {
    flake(12, 37);
    flake(22, 40);
    flake(32, 37);
  } else if (weather == Weather::Sleet) {
    rainDrop(13, 33, 7);
    flake(22, 38);
    rainDrop(34, 33, 7);
  } else if (weather == Weather::Hail) {
    display_.fillCircle(x + 12, y + 36, 2, ink);
    display_.fillCircle(x + 22, y + 40, 2, ink);
    display_.fillCircle(x + 32, y + 36, 2, ink);
  }
}

void DashboardUi::homeArtwork(Box box, Weather weather) {
  const auto &art = kWeatherArt[static_cast<int>(weather)];
  const uint8_t *run = art.runs;
  constexpr int luminance[] = {0, 96, 159, 255};
  constexpr int fadeSteps = 12;
  constexpr int landscapeWidth = 420;
  constexpr int landscapeHeight = 111;
  const int fittedWidth = std::min(box.w, (box.h * landscapeWidth + landscapeHeight / 2) / landscapeHeight);
  const int sideFade = fittedWidth < box.w ? fadeSteps : 0;
  box.x += (box.w - fittedWidth) / 2;
  box.w = fittedWidth;

  const int background = luminance[art.background];
  for (int row = 0; row < kWeatherArtHeight; ++row) {
    const int top = row * box.h / kWeatherArtHeight;
    const int bottom = (row + 1) * box.h / kWeatherArtHeight;
    const int rowOpacity = std::min({top, box.h - bottom, fadeSteps});
    for (int sourceX = 0; sourceX < kWeatherArtWidth;) {
      const uint8_t packed = *run++;
      const int next = sourceX + (packed >> 2) + 1;
      const int difference = luminance[packed & 3] - background;
      if (difference && rowOpacity && bottom > top) {
        const int end = next * box.w / kWeatherArtWidth;
        for (int left = sourceX * box.w / kWeatherArtWidth; left < end;) {
          const int sideOpacity = sideFade ? std::min({left, box.w - 1 - left, fadeSteps}) : fadeSteps;
          const int right = sideOpacity == fadeSteps ? std::min(end, box.w - sideFade) : left + 1;
          const int value = background + difference * std::min(rowOpacity, sideOpacity) / fadeSteps;
          const uint8_t shade = value < 48 ? 0 : value < 128 ? 1 : value < 207 ? 2 : 3;
          if (shade != art.background) weatherShade({box.x + left, box.y + top, right - left, bottom - top}, shade);
          left = right;
        }
      }
      sourceX = next;
    }
  }
}

void DashboardUi::home(const DashboardData &data, const ViewState &view, HomePowerMode mode) {
  const bool solarEnabled = data.categoryEnabled(MappingCategory::SolarLoad);
  const bool gridEnabled = data.categoryEnabled(MappingCategory::Grid);
  const bool batteryEnabled = data.categoryEnabled(MappingCategory::Battery);
  const bool powerCardAvailable = solarEnabled || gridEnabled || batteryEnabled;
  if (view.homeExpanded || !powerCardAvailable) {
    homeRoomTiles(body_, data, view, powerCardAvailable);
    return;
  }
  const int solarWidth = portrait_ ? body_.w : body_.w * 55 / 100;
  const int solarHeight = portrait_ ? 332 : body_.h;
  const Box solarBox{body_.x, body_.y, solarWidth, solarHeight};
  const Box house = portrait_
      ? Box{body_.x, solarBox.bottom() + kGap, body_.w, body_.bottom() - solarBox.bottom() - kGap}
      : Box{solarBox.right() + kGap, body_.y, body_.right() - solarBox.right() - kGap, body_.h};
  const bool hasWeather = data.weatherAvailable();
  const bool showWeatherIcon = hasWeather && (!data.homeAssistant || data.haWeatherIcon);
  const bool showArtwork = showWeatherIcon && (solarEnabled || gridEnabled);
  const uint8_t shade = showArtwork ? kWeatherArt[static_cast<int>(data.weather)].background : 3;
  const uint16_t ink = shade == 0 ? white() : TFT_BLACK;
  const uint16_t paper = gray(shade, shade == 0 ? TFT_BLACK : TFT_WHITE);
  const Box daily{solarBox.x + 16, solarBox.bottom() - 79, solarBox.w - 32, 79};
  const int artTop = solarBox.y + 52;
  const int artBottom = daily.y - 119;
  display_.fillRect(solarBox.x, solarBox.y, solarBox.w, solarBox.h, paper);
  if (showArtwork) {
    homeArtwork({solarBox.x + 2, artTop, solarBox.w - 4, artBottom - artTop}, data.weather);
  }
  constexpr int radius = 11;
  for (int y = 0; y < radius; ++y) {
    for (int x = 0; x < radius; ++x) {
      const int dx = radius - 1 - x;
      const int dy = radius - 1 - y;
      if (dx * dx + dy * dy < radius * radius) continue;
      display_.drawPixel(solarBox.x + x, solarBox.y + y, white());
      display_.drawPixel(solarBox.right() - 1 - x, solarBox.y + y, white());
      display_.drawPixel(solarBox.x + x, solarBox.bottom() - 1 - y, white());
      display_.drawPixel(solarBox.right() - 1 - x, solarBox.bottom() - 1 - y, white());
    }
  }
  display_.drawRoundRect(solarBox.x, solarBox.y, solarBox.w, solarBox.h, radius, TFT_BLACK);
  const int netGrid = data.gridWatts();
  const int gridImport = data.homeAssistant ? data.haImport : std::max(0, -netGrid);
  const int gridExport = data.homeAssistant ? data.haExport : std::max(0, netGrid);
  const int grid = netGrid != kUnavailableReading ? netGrid : gridImport != kUnavailableReading ? -gridImport : gridExport;
  const char *gridLabel = grid > 0 ? "Grid export" : grid != kUnavailableReading && grid < 0 ? "Grid import" : "Grid";
  const bool canChoosePower = solarEnabled && gridEnabled;
  const bool pvAndBatteryIdle = batteryEnabled && data.solarWatts == 0 && data.batteryWatts == 0;
  const bool gridNow = gridEnabled && (!solarEnabled || mode == HomePowerMode::Grid ||
                                      (mode == HomePowerMode::Auto && pvAndBatteryIdle));
  const char *heading = gridNow ? "Grid now" : solarEnabled ? "Solar now" : "Home battery";
  const int titleX = solarBox.x + 16;
  const int titleY = solarBox.y + 30;
  const int split = solarBox.x + solarBox.w / 2;
  const bool weatherEnabled = data.categoryEnabled(MappingCategory::Weather);
  weatherButton_ = {split, solarBox.y + 7, solarBox.right() - 12 - split, kWeatherIconSize};
  const int titleRight = weatherEnabled || canChoosePower ? split : solarBox.right() - 16;
  display_.setTextSize(1);
  display_.setFreeFont(&FreeSansBold18pt7b);
  if (display_.textWidth(heading, 1) + (canChoosePower ? 24 : 6) > titleRight - titleX) {
    display_.setFreeFont(&FreeSansBold12pt7b);
  }
  const int titleWidth = display_.textWidth(heading, 1);
  text(heading, titleX, titleY, 1, ML_DATUM, ink);
  display_.setFreeFont();
  if (canChoosePower) {
    const int caretX = titleX + titleWidth + 13;
    display_.drawLine(caretX - 5, titleY - 2, caretX, titleY + 3, ink);
    display_.drawLine(caretX, titleY + 3, caretX + 5, titleY - 2, ink);
    add({solarBox.x + 8, weatherButton_.y, split - solarBox.x - 8, weatherButton_.h}, Action::EditHomePower);
  }
  if (weatherEnabled) {
    display_.drawFastVLine(split, titleY - 15, 31, ink);
    if (hasWeather) homeWeather(data, showWeatherIcon, ink, paper);
    else compactBold("Weather unavailable", weatherButton_.x + 8, titleY, ML_DATUM, ink);
  }

  const int liveTop = showArtwork ? artBottom + 7 : solarBox.y + 67;
  constexpr int batteryWidth = 144;
  const Box battery{daily.right() - batteryWidth, liveTop, batteryWidth, daily.y - liveTop - 4};
  const Box live{daily.x, liveTop, batteryEnabled ? battery.x - daily.x - 12 : daily.w, battery.h};
  if (batteryEnabled) homeBattery(battery, data, ink, paper);

  const int primary = gridNow ? gridImport : solarEnabled ? data.solarWatts : absoluteWatts(data.batteryWatts);
  char primaryPower[14];
  formatKilowatts(primaryPower, sizeof(primaryPower), primary);
  const int unitWidth = display_.textWidth("kW", 4) + 6;
  uint8_t font = showArtwork ? 6 : 8;
  if (display_.textWidth(primaryPower, font) + unitWidth > live.w) font = 6;
  if (display_.textWidth(primaryPower, font) + unitWidth > live.w) font = 4;
  const int readingY = showArtwork ? live.y + (50 - display_.fontHeight(font)) / 2 : live.y + 10;
  number(primaryPower, "kW", live.x, readingY, ink, font);

  if (solarEnabled || gridEnabled) {
    int watts = absoluteWatts(grid);
    if (grid > 0 && gridExport != kUnavailableReading) watts = gridExport;
    if (grid < 0 && grid != kUnavailableReading && gridImport != kUnavailableReading) watts = gridImport;
    homePowerDetails(live, daily, data, gridNow, gridLabel, watts, ink);
  }

  homeRoomTiles(house, data, view, powerCardAvailable);
}

void DashboardUi::homeWeather(const DashboardData &data, bool showIcon, uint16_t ink, uint16_t paper) {
  const int iconX = weatherButton_.x + 8;
  const int left = showIcon ? iconX + kWeatherIconSize + 6 : iconX;
  const int availableWidth = weatherButton_.right() - left;
  const int y = weatherButton_.y + 23;
  const char *condition = showIcon ? kWeather[static_cast<int>(data.weather)].name : data.haWeather;
  const int high = data.homeAssistant ? data.weatherHighTenths : 294;
  const int low = data.homeAssistant ? data.weatherLowTenths : 259;
  char range[24] = {};
  if (high != kUnavailableReading && low != kUnavailableReading) {
    char highText[10], lowText[10];
    formatTenths(highText, sizeof(highText), high, "");
    formatTenths(lowText, sizeof(lowText), low, "");
    snprintf(range, sizeof(range), "%s/%s  C", highText, lowText);
  }
  display_.setTextSize(1);
  display_.setFreeFont(&FreeSansBold9pt7b);
  const int rangeWidth = display_.textWidth(range, 1);
  const bool showRange = range[0] && rangeWidth <= availableWidth;
  const int labelWidth = display_.textWidth(condition, 1);
  const bool singleLine = showRange && labelWidth + rangeWidth + 8 <= availableWidth;
  const int labelY = showRange && !singleLine ? y - 10 : y;
  if (!showRange) {
    display_.setFreeFont(&FreeSansBold12pt7b);
    if (display_.textWidth(condition, 1) > availableWidth) display_.setFreeFont(&FreeSansBold9pt7b);
  }
  if (display_.textWidth(condition, 1) <= availableWidth) {
    text(condition, left, labelY, 1, ML_DATUM, ink);
  } else {
    fittedBold(condition, {left, labelY - 10, availableWidth, 20}, false, ink);
  }
  if (showRange) {
    const int rangeX = singleLine ? left + labelWidth + 8 : left;
    const int rangeY = singleLine ? y : y + 11;
    display_.setFreeFont(&FreeSansBold9pt7b);
    const int degreeX = rangeX + rangeWidth - display_.textWidth(" C", 1);
    text(range, rangeX, rangeY, 1, ML_DATUM, ink);
    display_.drawCircle(degreeX, rangeY - 5, 2, ink);
  }
  display_.setFreeFont();
  if (showIcon) weatherIcon(data.weather, iconX, weatherButton_.y, ink, paper);
  add(weatherButton_, Action::Outlook);
}

void DashboardUi::powerMetric(Box box, const char *label, const char *value, uint16_t ink) {
  compactBold(label, box.x, box.y + 11, ML_DATUM, ink);
  fittedBold(value, {box.x, box.y + 23, box.w, 29}, false, ink);
}

void DashboardUi::homePowerDetails(Box live, Box daily, const DashboardData &data, bool gridNow,
                                   const char *gridLabel, int gridWatts, uint16_t ink) {
  const bool gridEnabled = data.categoryEnabled(MappingCategory::Grid);
  char value[18];
  const Box meters{live.x, live.bottom() - 53, live.w, 53};
  if (gridNow) {
    formatTenths(value, sizeof(value), data.gridVoltageTenths, " V");
    powerMetric(column(meters, 0, 2, 12), "Voltage", value, ink);
    formatTenths(value, sizeof(value), data.gridFrequencyTenths, " Hz");
    powerMetric(column(meters, 1, 2, 12), "Frequency", value, ink);
  } else {
    formatWatts(value, sizeof(value), data.loadWatts());
    powerMetric(gridEnabled ? column(meters, 0, 2, 12) : meters, "Load", value, ink);
    if (gridEnabled) {
      formatWatts(value, sizeof(value), gridWatts);
      powerMetric(column(meters, 1, 2, 12), gridLabel, value, ink);
    }
  }

  display_.drawFastHLine(daily.x, daily.y, daily.w, ink);
  bold("Today", daily.x, daily.y + 15, ML_DATUM, ink);
  const Box totals{daily.x, daily.y + 26, daily.w, 52};
  const bool showExport = !gridNow && gridEnabled;
  formatEnergy(value, sizeof(value), gridNow ? data.importTenths : data.producedTenths);
  powerMetric(showExport ? column(totals, 0, 2, 22) : totals, gridNow ? "Imported" : "Produced", value, ink);
  if (showExport) {
    const Box exported = column(totals, 1, 2, 22);
    display_.drawFastVLine(exported.x - 11, totals.y + 4, 44, ink);
    formatEnergy(value, sizeof(value), data.exportTenths);
    powerMetric(exported, "Exported", value, ink);
  }
}

void DashboardUi::homeBattery(Box box, const DashboardData &data, uint16_t ink, uint16_t paper) {
  const int center = box.x + box.w / 2;
  const int top = box.y;
  const Box rateBox{box.x + 4, top + 46, box.w - 8, 23};
  auto estimate = batteryEstimate(data);
  const int contentHeight = !estimate.duration[0] ? 72 : estimate.finishTime[0] ? 108 : 98;
  box.h = std::min(box.h, contentHeight);
  display_.drawFastVLine(box.x - 6, top + 3, box.h - 6, ink);
  add(box, Action::HomeToday);
  const int statusY = top + 8;
  compactBold(direction(data.batteryWatts, "Charging", "Discharging"), center - 6, statusY, MC_DATUM, ink);
  const int caretX = box.right() - 11;
  display_.drawLine(caretX - 5, statusY - 5, caretX, statusY, ink);
  display_.drawLine(caretX, statusY, caretX - 5, statusY + 5, ink);
  const Box gauge{box.x + 12, top + 19, box.w - 30, 28};
  const int soc = data.homeBatterySoc;
  const int gaugeCenterY = gauge.y + gauge.h / 2;
  display_.fillRoundRect(gauge.right() - 1, gaugeCenterY - 6, 6, 12, 2, ink);
  display_.drawRoundRect(gauge.x, gauge.y, gauge.w, gauge.h, 4, ink);
  display_.drawRoundRect(gauge.x + 1, gauge.y + 1, gauge.w - 2, gauge.h - 2, 3, ink);
  const Box volume = inset(gauge, 4);
  const int filled = soc >= 0 && soc <= 100 ? volume.w * soc / 100 : 0;
  if (filled) display_.fillRect(volume.x, volume.y, filled, volume.h, ink);
  const int gaugeCenterX = gauge.x + gauge.w / 2;
  percentage(soc, gaugeCenterX, gaugeCenterY, 1, MC_DATUM, ink);
  if (filled) {
    // Reverse the percentage where it crosses the fill.
    display_.setViewport(volume.x, volume.y, filled, volume.h, false);
    percentage(soc, gaugeCenterX, gaugeCenterY, 1, MC_DATUM, paper);
    display_.resetViewport();
  }
  char rate[18];
  formatWatts(rate, sizeof(rate), absoluteWatts(data.batteryWatts));
  fittedBold(rate, rateBox, false, ink, true);

  if (estimate.duration[0]) {
    display_.setTextSize(1);
    display_.setFreeFont(&FreeSansBold9pt7b);
    const bool wide = display_.textWidth(estimate.duration, 1) > box.w - 8;
    display_.setFreeFont();
    const char *target = nullptr;
    if (wide) {
      if (char *split = strstr(estimate.duration, " to ")) {
        *split = '\0';
        target = split + 1;
      }
    }
    compactBold(estimate.duration, center, top + (target ? 73 : 78), MC_DATUM, ink);
    if (target) compactBold(target, center, top + 88, MC_DATUM, ink);
    if (estimate.finishTime[0]) {
      char finish[24];
      if (estimate.finishDay[0]) snprintf(finish, sizeof(finish), "%s %s", estimate.finishTime, estimate.finishDay);
      else snprintf(finish, sizeof(finish), "Est. %s", estimate.finishTime);
      compactBold(finish, center, top + (target ? 103 : 98), MC_DATUM, ink);
    }
  }
}

void DashboardUi::homeBatteryToday(const DashboardData &data) {
  count_ = 0;
  add({0, 0, width_, height_}, Action::Close, 0, false);
  const int width = std::min(384, body_.w);
  const Box dialog{(width_ - width) / 2, (height_ - 136) / 2, width, 136};
  add(dialog, Action::None, 0, false);
  display_.fillRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, white());
  display_.drawRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, TFT_BLACK);
  const Box inner = inset(dialog, 13);
  bold("Battery today", inner.x, inner.y + 20, ML_DATUM, TFT_BLACK, true);
  button({inner.right() - 83, inner.y, 83, 40}, "Close", false, Action::Close);
  display_.drawFastHLine(inner.x, inner.y + 48, inner.w, TFT_BLACK);
  const Box totals{inner.x, inner.y + 54, inner.w, 52};
  char value[18];
  formatEnergy(value, sizeof(value), data.batteryChargeTenths);
  powerMetric(column(totals, 0, 2, 16), "Charged", value);
  formatEnergy(value, sizeof(value), data.batteryDischargeTenths);
  powerMetric(column(totals, 1, 2, 16), "Discharged", value);
}

void DashboardUi::homePowerPicker(HomePowerMode mode) {
  count_ = 0;
  add({0, 0, width_, height_}, Action::Close, 0, false);
  const int width = std::min(410, width_ - 32);
  constexpr int height = 180;
  const Box dialog{(width_ - width) / 2, (height_ - height) / 2, width, height};
  add(dialog, Action::None, 0, false);
  display_.fillRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, white());
  display_.drawRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, TFT_BLACK);
  const Box inside = inset(dialog, 14);
  text("Home power view", inside.x, inside.y, 4);
  compactBold("Auto follows PV and battery power", inside.x, inside.y + 34, TL_DATUM);
  const Box modes{inside.x, inside.y + 62, inside.w, 47};
  const char *labels[] = {"Auto", "Solar", "Grid"};
  for (uint8_t i = 0; i < static_cast<uint8_t>(HomePowerMode::Count); ++i) {
    button(column(modes, i, 3, 6), labels[i], i == static_cast<uint8_t>(mode), Action::HomePower, i);
  }
  button({inside.right() - 106, inside.bottom() - 39, 106, 39}, "Cancel", false, Action::Close);
}

void DashboardUi::homeRoomTiles(Box house, const DashboardData &data, const ViewState &view, bool powerCardAvailable) {
  const char *status = data.homeAssistant ? (data.sampleFeedOnline ? "Live" : "Offline") : "Sample";
  const Box cue{house.right() - 124, house.y, 124, 42};
  fittedBold("Home Assistant", {house.x, house.y, cue.x - house.x - 6, cue.h}, portrait_ || view.homeExpanded);
  compactBold(status, house.right(), house.y + (powerCardAvailable ? 10 : 21), MR_DATUM);
  if (powerCardAvailable) {
    const int x = cue.right() - 7;
    const int y = cue.y + 30;
    const int sign = view.homeExpanded ? 1 : -1;
    compactBold(view.homeExpanded ? "Swipe down" : "Swipe up", x - 13, y, MR_DATUM);
    display_.drawLine(x - 5, y - sign * 2, x, y + sign * 3, TFT_BLACK);
    display_.drawLine(x, y + sign * 3, x + 5, y - sign * 2, TFT_BLACK);
    add(cue, Action::HomeExpand, !view.homeExpanded);
  }
  const auto &tiles = data.homeTiles;
  const auto *room = tiles.room(view.homeRoom);
  homeTilesBox_ = {};
  if (!room) {
    display_.fillRect(house.x, house.y + 42, house.w, 2, TFT_BLACK);
    const char *message = !data.sampleFeedOnline ? "Waiting for Home Assistant" : data.haRoomSupport ?
                          "Choose rooms in Home Assistant" : "Update the ESPSticky integration";
    fittedBold(message, {house.x, house.y + 55, house.w, 36});
    if (data.sampleFeedOnline && data.haRoomSupport) {
      fittedBold("ESPSticky > Configure > Home rooms and tiles", {house.x, house.y + 91, house.w, 28});
    }
    return;
  }

  const int filterWidth = view.homeExpanded && !portrait_ ? 138 : 88;
  constexpr int filterGap = 6;
  const Box roomButton{house.x, house.y + 43, house.w - 2 * (filterWidth + filterGap), 43};
  display_.drawRoundRect(roomButton.x, roomButton.y, roomButton.w, roomButton.h, 6, TFT_BLACK);
  fittedBold(room->label, {roomButton.x + 10, roomButton.y, roomButton.w - 33, roomButton.h});
  const int arrowX = roomButton.right() - 14;
  const int arrowY = roomButton.y + roomButton.h / 2;
  display_.drawLine(arrowX - 4, arrowY - 2, arrowX, arrowY + 2, TFT_BLACK);
  display_.drawLine(arrowX, arrowY + 2, arrowX + 4, arrowY - 2, TFT_BLACK);
  add(roomButton, Action::HomeRooms);
  button({roomButton.right() + filterGap, roomButton.y, filterWidth, roomButton.h}, "Sensors", !view.homeControls, Action::HomeFilter, 0);
  button({house.right() - filterWidth, roomButton.y, filterWidth, roomButton.h}, "Controls", view.homeControls, Action::HomeFilter, 1);

  uint8_t indices[kHomeTileLimit];
  const int count = tiles.visible(*room, view.homeControls, indices);
  const int pageSize = homeTilesPerPage(view.homeExpanded);
  const int pages = homePageCount(count, view.homeExpanded);
  const int page = pages > 0 ? std::min<int>(view.homePage, pages - 1) : 0;
  const int top = roomButton.bottom() + 10;
  const Box grid{house.x, top, house.w, house.bottom() - top - (pages > 1 ? 36 : 0)};
  homeTilesBox_ = grid;
  if (!count) {
    bold(view.homeControls ? "No controls in this room" : "No sensors in this room",
         house.x + house.w / 2, grid.y + grid.h / 2, MC_DATUM);
    return;
  }

  constexpr int gap = 8;
  const int columns = view.homeExpanded && !portrait_ ? 3 : 2;
  const int rows = pageSize / columns;
  const int tileHeight = (grid.h - (rows - 1) * gap) / rows;
  const int first = page * pageSize;
  for (int slot = 0; slot < pageSize && first + slot < count; ++slot) {
    const uint8_t index = indices[first + slot];
    const auto &item = tiles.tiles[index];
    const Box row{grid.x, grid.y + slot / columns * (tileHeight + gap), grid.w, tileHeight};
    const Box tile = column(row, slot % columns, columns, gap);
    const HomeVerb action = item.verb();
    const bool enabled = action != HomeVerb::None && (!data.homeAssistant || data.sampleFeedOnline);
    const bool showToggle = item.kind == HomeTileKind::Switch && action != HomeVerb::None;
    display_.drawRoundRect(tile.x, tile.y, tile.w, tile.h, 8, TFT_BLACK);
    fittedBold(item.label, {tile.x + 11, tile.y + 9, tile.w - 22, 27});
    const int centerY = tile.y + (tile.h + 33) / 2;
    if (showToggle) {
      const bool on = action == HomeVerb::TurnOff;
      const int x = tile.x + 11;
      constexpr int width = 52;
      constexpr int radius = 12;
      if (on) display_.fillRoundRect(x, centerY - radius, width, 2 * radius, radius, TFT_BLACK);
      else {
        display_.drawRoundRect(x, centerY - radius, width, 2 * radius, radius, TFT_BLACK);
        display_.drawRoundRect(x + 1, centerY - radius + 1, width - 2, 2 * radius - 2, radius - 1, TFT_BLACK);
      }
      display_.fillCircle(x + (on ? width - radius : radius), centerY, 7, on ? white() : TFT_BLACK);
    } else {
      fittedBold(item.value, {tile.x + 11, tile.y + 40, tile.w - (enabled ? 37 : 22), tile.h - 47}, true);
      if (enabled) {
        const int x = tile.right() - 14;
        display_.drawLine(x - 4, centerY - 5, x + 1, centerY, TFT_BLACK);
        display_.drawLine(x + 1, centerY, x - 4, centerY + 5, TFT_BLACK);
      }
    }
    if (enabled) add(tile, Action::HomeControl, index);
  }

  if (pages < 2) return;
  const int dotSlot = std::min(42, house.w / pages);
  const int left = house.x + (house.w - pages * dotSlot) / 2;
  for (int i = 0; i < pages; ++i) {
    const Box dot{left + i * dotSlot, grid.bottom(), dotSlot, 36};
    const int x = dot.x + dot.w / 2;
    const int y = dot.y + dot.h / 2;
    if (i == page) display_.fillCircle(x, y, 5, TFT_BLACK);
    else display_.drawCircle(x, y, 5, TFT_BLACK);
    add(dot, Action::HomePage, i);
  }
}

void DashboardUi::homeRoomPicker(const HomeTiles &tiles, uint64_t selected) {
  count_ = 0;
  add({0, 0, width_, height_}, Action::Close, 0, false);
  const int w = std::min(412, width_ - 32);
  const int rows = (tiles.roomCount + 1) / 2;
  const int h = 102 + rows * 49;
  const Box dialog{(width_ - w) / 2, (height_ - h) / 2, w, h};
  display_.fillRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 10, white());
  display_.drawRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 10, TFT_BLACK);
  const Box inner = inset(dialog, 14);
  bold("Choose room", inner.x, inner.y + 3, TL_DATUM, TFT_BLACK, true);
  const auto *current = tiles.room(selected);
  for (int i = 0; i < tiles.roomCount; ++i) {
    const auto &room = tiles.rooms[i];
    const Box tile = column({inner.x, inner.y + 43 + i / 2 * 49, inner.w, 43}, i % 2, 2, 7);
    const bool active = current && room.id == current->id;
    if (active) display_.fillRoundRect(tile.x, tile.y, tile.w, tile.h, 6, TFT_BLACK);
    else display_.drawRoundRect(tile.x, tile.y, tile.w, tile.h, 6, TFT_BLACK);
    fittedBold(room.label, {tile.x + 8, tile.y, tile.w - 16, tile.h}, false, active ? white() : TFT_BLACK, true);
    add(tile, Action::HomeRoom, i);
  }
  button({inner.right() - 106, inner.bottom() - 39, 106, 39}, "Cancel", false, Action::Close);
}

void DashboardUi::homeConfirmation(const DashboardData &data, const ViewState &view) {
  count_ = 0;
  const int w = std::min(390, width_ - 32);
  const Box dialog{(width_ - w) / 2, (height_ - 155) / 2, w, 155};
  display_.fillRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 10, white());
  display_.drawRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 10, TFT_BLACK);
  const Box inner = inset(dialog, 14);
  const auto *tile = data.homeTiles.control(view.homeControl);
  fittedBold(tile ? tile->label : "Home control", {inner.x, inner.y, inner.w, 39}, true);
  const char *verb = view.homeVerb == HomeVerb::TurnOn ? "Turn on" : view.homeVerb == HomeVerb::TurnOff ? "Turn off" : "Press button";
  const Box actions{inner.x, inner.bottom() - 44, inner.w, 44};
  if (view.homeActionResult == HomeActionResult::Confirm) {
    compactBold("Confirm this action", inner.x, inner.y + 58, ML_DATUM);
    button(column(actions, 0, 2, 8), "Cancel", false, Action::Close);
    button(column(actions, 1, 2, 8), verb, true, Action::ConfirmHomeControl);
    return;
  }
  const char *status = "Sending to Home Assistant...";
  switch (view.homeActionResult) {
    case HomeActionResult::Offline: status = "Offline. Action was not sent."; break;
    case HomeActionResult::Rejected: status = "Action denied or unavailable."; break;
    case HomeActionResult::NoReply: status = "No confirmation. Check Home Assistant."; break;
    default: break;
  }
  fittedBold(status, {inner.x, inner.y + 41, inner.w, 32});
  if (view.homeActionResult != HomeActionResult::Sending) {
    button({inner.right() - 105, actions.y, 105, actions.h}, "Close", true, Action::Close);
  }
}

void DashboardUi::solar(const DashboardData &data, const ViewState &view) {
  const Box tabs{body_.x, body_.y, portrait_ ? body_.w : 296, 43};
  button(column(tabs, 0, 2, 5), "Power flow", view.solarView == SolarView::Flow, Action::SolarView, 0);
  button(column(tabs, 1, 2, 5), "Today", view.solarView == SolarView::Today, Action::SolarView, 1);
  const Box content{body_.x, tabs.bottom() + 11, body_.w, body_.bottom() - tabs.bottom() - 11};
  if (view.solarView == SolarView::Flow) flow(content, data);
  else today(content, data, view.history);
}

void DashboardUi::flow(Box area, const DashboardData &data) {
  const bool solarEnabled = data.categoryEnabled(MappingCategory::SolarLoad);
  const bool gridEnabled = data.categoryEnabled(MappingCategory::Grid);
  const bool batteryEnabled = data.categoryEnabled(MappingCategory::Battery);
  const bool evEnabled = data.categoryEnabled(MappingCategory::Ev);
  if (!solarEnabled && !gridEnabled && !batteryEnabled && !evEnabled) {
    fittedBold("Power readings disabled", area, true, TFT_BLACK, true);
    return;
  }
  const Box source{area.x, area.y, portrait_ ? area.w : area.w * 39 / 100, portrait_ ? 189 : area.h};
  const int grid = data.gridWatts();
  struct Branch { const char *label; int watts; const char *status; bool visible; };
  const Branch branches[] = {
      {"Home load", data.homeWatts, nullptr, solarEnabled && data.homeWatts > 0},
      {"Backup load", data.backupWatts, nullptr, solarEnabled && data.backupWatts > 0},
      {"Home battery", data.batteryWatts, direction(data.batteryWatts, "Charging", "Discharging"), batteryEnabled},
      {"EV charger", data.chargerWatts(), data.chargerStatus(), evEnabled && data.chargerWatts() > 0},
      {"Grid", grid, direction(grid, "Exporting", "Importing"), gridEnabled},
  };
  display_.fillRoundRect(source.x, source.y, source.w, source.h, 8, gray(kDarkGray, TFT_BLACK));
  const Box a = inset(source, 14);
  const char *gridLabel = grid == kUnavailableReading ? "Grid" : grid > 0 ? "Grid export" : grid < 0 ? "Grid import" : "Grid idle";
  const char *title = solarEnabled ? "Solar now" : gridEnabled ? gridLabel : batteryEnabled ? "Home battery" : "EV charger";
  const int primary = solarEnabled ? data.solarWatts : absoluteWatts(gridEnabled ? grid : batteryEnabled ? data.batteryWatts : data.chargerWatts());
  char solar[14];
  formatKilowatts(solar, sizeof(solar), primary);
  text(title, a.x, a.y, 4, TL_DATUM, white());
  number(solar, "kW", a.x, a.y + 31, white());
  const char *firstLabel = solarEnabled ? "Total load" : "Grid import";
  const int firstValue = solarEnabled ? data.loadWatts() : data.haImport;
  const char *secondLabel = solarEnabled ? gridLabel : "Grid export";
  const int secondValue = solarEnabled ? absoluteWatts(grid) : data.haExport;
  if ((solarEnabled || gridEnabled) && portrait_) {
    const Box totals{a.x, a.bottom() - 61, a.w, 61};
    const Box load = column(totals, 0, 2, 12);
    const Box exchange = column(totals, 1, 2, 12);
    display_.drawFastHLine(a.x, totals.y, a.w, white());
    text(firstLabel, load.x, load.y + 5, 4, TL_DATUM, white());
    power(firstValue, load.x, load.y + 34, TL_DATUM, white());
    if (gridEnabled) {
      text(secondLabel, exchange.x, exchange.y + 5, 4, TL_DATUM, white());
      power(secondValue, exchange.x, exchange.y + 34, TL_DATUM, white());
    }
  } else if (solarEnabled || gridEnabled) {
    const int y = a.bottom() - 94;
    display_.drawFastHLine(a.x, y, a.w, white());
    text(firstLabel, a.x, y + 8, 4, TL_DATUM, white());
    power(firstValue, a.right(), y + 10, TR_DATUM, white());
    if (!data.homeAssistant) compactBold("Home, backup & EV", a.x, y + 41, ML_DATUM, white());
    if (gridEnabled) {
      display_.drawFastHLine(a.x, y + 52, a.w, white());
      text(secondLabel, a.x, y + 61, 4, TL_DATUM, white());
      power(secondValue, a.right(), y + 61, TR_DATUM, white());
    }
  }

  int visible = 0;
  for (const auto &branch : branches) if (branch.visible) ++visible;
  if (!visible) return;
  const int rail = portrait_ ? area.x + 5 : source.right() + 24;
  const int x = rail + 22;
  const int y = portrait_ ? source.bottom() + 11 : area.y;
  const int rowHeight = std::min(portrait_ ? 73 : 65, (area.bottom() - y) / visible);
  const int first = y + rowHeight / 2;
  const int last = first + (visible - 1) * rowHeight;
  display_.drawFastVLine(rail, portrait_ ? source.bottom() : first, last - (portrait_ ? source.bottom() : first) + 1, TFT_BLACK);
  if (!portrait_) display_.drawFastHLine(source.right(), y + visible * rowHeight / 2, rail - source.right() + 1, TFT_BLACK);
  int row = 0;
  for (const auto &branch : branches) {
    if (!branch.visible) continue;
    const bool isBattery = &branch == &branches[2];
    const bool isGrid = &branch == &branches[4];
    const bool towardSource = (isGrid && grid < 0) || (isBattery && data.batteryWatts < 0);
    const int mid = first + row * rowHeight;
    display_.drawFastHLine(rail, mid, x - rail - 3, TFT_BLACK);
    const int arrow = towardSource ? rail + 3 : x - 4;
    if (branch.watts && branch.watts != kUnavailableReading) {
      const int tail = arrow + (towardSource ? 4 : -4);
      display_.drawLine(tail, mid - 3, arrow, mid, TFT_BLACK);
      display_.drawLine(tail, mid + 3, arrow, mid, TFT_BLACK);
    }
    const int textY = (branch.status || isBattery) ? mid - 8 : mid;
    text(branch.label, x, textY, 4, ML_DATUM);
    power(absoluteWatts(branch.watts), area.right() - 3, textY, MR_DATUM);
    if (branch.status) compactBold(branch.status, area.right() - 3, mid + 16, MR_DATUM);
    if (isBattery) {
      const int iconX = x + display_.textWidth(branch.label, 4) + 11;
      if (data.homeBatterySoc >= 0) {
        batteryIcon(data.homeBatterySoc, iconX, textY - 10, 40, TFT_BLACK, white());
        percentage(data.homeBatterySoc, iconX + 48, textY, 4, ML_DATUM, TFT_BLACK);
      } else compactBold("SOC --", iconX, textY, ML_DATUM);
      const auto estimate = batteryEstimate(data);
      if (estimate.finish[0]) {
        char label[52];
        snprintf(label, sizeof(label), "%s  |  %s", estimate.duration, estimate.finish);
        compactBold(label, x, mid + 16, ML_DATUM);
      } else if (estimate.duration[0]) {
        compactBold(estimate.duration, x, mid + 16, ML_DATUM);
      }
    }
    if (++row < visible) display_.drawFastHLine(x, y + row * rowHeight, area.right() - x, TFT_BLACK);
  }
}

void DashboardUi::today(Box area, const DashboardData &data, History history) {
  if (data.homeAssistant) {
    liveToday(area, data, history);
    return;
  }
  const Box totals{area.x, area.y, portrait_ ? area.w : area.w / 3, portrait_ ? 159 : area.h};
  const Box chart = portrait_
      ? Box{area.x, totals.bottom() + kGap, area.w, area.bottom() - totals.bottom() - kGap}
      : Box{totals.right() + 16, area.y, area.right() - totals.right() - 16, area.h};
  display_.drawRoundRect(totals.x, totals.y, totals.w, totals.h, 7, TFT_BLACK);
  const char *labels[] = {"Solar produced", "Total load", "Grid exported"};
  const int values[] = {data.producedTenths, data.loadTenths, data.exportTenths};
  char energy[18];
  for (int index = 0; index < 3; ++index) {
    const int y = totals.y + totals.h * (2 * index + 1) / 6;
    formatEnergy(energy, sizeof(energy), values[index]);
    text(labels[index], totals.x + 11, y - (portrait_ ? 0 : 15), 4, ML_DATUM);
    text(energy, totals.right() - 11, y + (portrait_ ? 0 : 12), 4, MR_DATUM);
    if (index < 2) display_.drawFastHLine(totals.x + 9, totals.y + totals.h * (index + 1) / 3,
                                           totals.w - 18, TFT_BLACK);
  }
  text("Power history", chart.x, chart.y, 4);
  text("kW", chart.right(), chart.y, 4, TR_DATUM);
  const Box plot{chart.x + 25, chart.y + 37, chart.w - 25, chart.h - 117};
  for (int tick = 0; tick < 3; ++tick) {
    const int y = plot.y + tick * plot.h / 2;
    text(tick == 0 ? "8" : tick == 1 ? "4" : "0", plot.x - 4, y, 4, MR_DATUM);
    display_.drawFastHLine(plot.x, y, plot.w, gray(kLightGray, TFT_BLACK));
  }
  for (int index = 0; index < kHistoryPoints; ++index) {
    const Box bar = column(plot, index, kHistoryPoints, 2);
    const int height = kHistoryWatts[static_cast<int>(history)][index] * plot.h / 8000;
    if (height) display_.fillRect(bar.x, bar.bottom() - height, bar.w, height, gray(kDarkGray, TFT_BLACK));
  }
  text("06:00", plot.x, plot.bottom() + 3, 4);
  text("14:32", plot.right(), plot.bottom() + 3, 4, TR_DATUM);
  const Box metric{chart.x, chart.bottom() - 42, chart.w, 42};
  const char *names[] = {"Solar", "Load", "Export"};
  for (int index = 0; index < 3; ++index) {
    button(column(metric, index, 3, 5), names[index], static_cast<int>(history) == index, Action::History, index);
  }
}

void DashboardUi::liveToday(Box area, const DashboardData &data, History history) {
  const bool solarEnabled = data.categoryEnabled(MappingCategory::SolarLoad);
  const bool gridEnabled = data.categoryEnabled(MappingCategory::Grid);
  if (!solarEnabled && !gridEnabled) {
    fittedBold("Energy history disabled", area, true, TFT_BLACK, true);
    return;
  }
  const int metric = static_cast<int>(data.historyEnabled(history) ? history : solarEnabled ? History::Production : History::Export);
  const char *names[] = {"Solar", "Load", "Export"};
  const char *headings[] = {"Solar produced today", "Energy used today", "Grid exported today"};
  const int measured[] = {data.producedTenths, data.loadTenths, data.exportTenths};
  const auto &day = data.solarDay;
  const bool estimated = measured[metric] == kUnavailableReading && day.slots &&
                         day.estimatedTenths[metric] != kUnavailableReading;
  char energy[24];
  formatEnergy(energy, sizeof(energy), estimated ? day.estimatedTenths[metric] : measured[metric]);

  const Box summary{area.x, area.y, area.w, 62};
  display_.drawRoundRect(summary.x, summary.y, summary.w, summary.h, 8, TFT_BLACK);
  const int labelWidth = summary.w * 55 / 100;
  fittedBold(headings[metric], {summary.x + 13, summary.y + (estimated ? 2 : 0),
                              labelWidth - 22, estimated ? 36 : summary.h});
  if (estimated) compactBold("Estimated from power", summary.x + 13, summary.bottom() - 15, ML_DATUM);
  fittedBold(energy, {summary.x + labelWidth, summary.y, summary.w - labelWidth - 10, summary.h}, true, TFT_BLACK, true);

  const Box tabs{area.x, area.bottom() - 42, area.w, 42};
  const int enabledTabs = (solarEnabled ? 2 : 0) + (gridEnabled ? 1 : 0);
  for (int i = 0, position = 0; i < 3; ++i) {
    if (data.historyEnabled(static_cast<History>(i))) {
      button(column(tabs, position++, enabledTabs, 6), names[i], i == metric, Action::History, i);
    }
  }
  const Box plot{area.x + 53, summary.bottom() + 34, area.w - 62, tabs.y - summary.bottom() - 63};
  const auto &watts = day.watts[metric];
  int maximum = kUnavailableReading;
  for (int i = 0; i < day.slots; ++i) maximum = std::max(maximum, watts[i]);
  if (maximum == kUnavailableReading) {
    const char *message = day.slots ? "No recorded power for this metric" : "Waiting for Recorder history";
    fittedBold(message, {area.x, plot.y, area.w, plot.h}, false, TFT_BLACK, true);
    return;
  }

  compactBold("15-minute average", plot.x, plot.y - 18, ML_DATUM);
  compactBold("kW", plot.right(), plot.y - 18, MR_DATUM);
  int scale = 1000;
  while (scale < maximum) scale *= 2;
  for (int tick = 0; tick < 3; ++tick) {
    const int y = plot.y + tick * plot.h / 2;
    const int value = scale * (2 - tick) / 2;
    char label[12];
    if (value % 1000) snprintf(label, sizeof(label), "%d.%d", value / 1000, value % 1000 / 100);
    else snprintf(label, sizeof(label), "%d", value / 1000);
    compactBold(label, plot.x - 6, y, MR_DATUM);
    display_.drawFastHLine(plot.x, y, plot.w, TFT_BLACK);
  }
  for (int i = 0; i < day.slots; ++i) {
    if (watts[i] == kUnavailableReading) continue;
    const Box bar = column(plot, i, day.slots, 1);
    const int height = std::max(1, static_cast<int>(static_cast<int64_t>(watts[i]) * plot.h / scale));
    display_.fillRect(bar.x, bar.bottom() - height, bar.w, height, TFT_BLACK);
  }
  const int y = plot.bottom() + 12;
  compactBold("00:00", plot.x, y, ML_DATUM);
  const char *hours[] = {"06:00", "12:00", "18:00"};
  for (int i = 0; i < 3; ++i) compactBold(hours[i], plot.x + day.ticks[i] * plot.w / day.slots, y, MC_DATUM);
  compactBold("24:00", plot.right(), y, MR_DATUM);
}

void DashboardUi::ev(const DashboardData &data) {
  if (!data.categoryEnabled(MappingCategory::Ev)) {
    fittedBold("EV charger readings disabled", body_, true, TFT_BLACK, true);
    return;
  }
  const Box session{body_.x, body_.y, portrait_ ? body_.w : body_.w / 2, portrait_ ? 287 : body_.h};
  const Box controls = portrait_
      ? Box{body_.x, session.bottom() + kGap, body_.w, body_.bottom() - session.bottom() - kGap}
      : Box{session.right() + kGap, body_.y, body_.right() - session.right() - kGap, body_.h};
  display_.fillRoundRect(session.x, session.y, session.w, session.h, 8, gray(kDarkGray, TFT_BLACK));
  const Box a = inset(session, 16);
  if (data.homeAssistant) {
    compactBold(data.chargerStatus(), a.x, a.y + 15, ML_DATUM, white());
    char live[14];
    formatKilowatts(live, sizeof(live), data.haEvPower);
    number(live, "kW", a.x, a.y + 55, white(), 8);
    char energy[18];
    formatEnergy(energy, sizeof(energy), data.evSessionTenths);
    text("Session energy", a.x, a.bottom() - 35, 4, ML_DATUM, white());
    text(energy, a.right(), a.bottom() - 35, 4, MR_DATUM, white());
    char amps[18] = "--";
    if (data.haEvCurrentTenths != kUnavailableReading) {
      snprintf(amps, sizeof(amps), "%d.%d A", data.haEvCurrentTenths / 10, data.haEvCurrentTenths % 10);
    }
    text("Charge mode", controls.x + 4, controls.y + 12, 4);
    bold(data.haEvMode[0] ? data.haEvMode : "--", controls.x + 4, controls.y + 66, ML_DATUM);
    display_.drawFastHLine(controls.x + 4, controls.y + 97, controls.w - 8, TFT_BLACK);
    text("Current limit", controls.x + 4, controls.y + 131, 4, ML_DATUM);
    bold(amps, controls.right() - 4, controls.y + 131, MR_DATUM);
    compactBold("Read-only", controls.x + 4, controls.y + 185, ML_DATUM);
    return;
  }
  char amps[8];
  snprintf(amps, sizeof(amps), "%u A", static_cast<unsigned>(data.chargerAmps()));
  text(data.chargerStatus(), a.x, a.y, 4, TL_DATUM, white());
  text(amps, a.right(), a.y, 4, TR_DATUM, white());
  char live[14];
  snprintf(live, sizeof(live), "%d.%02d", data.chargerWatts() / 1000, (data.chargerWatts() % 1000) / 10);
  number(live, "kW", a.x, a.y + 43, white(), 8);
  display_.drawFastHLine(a.x, a.bottom() - 100, a.w, white());
  char energy[18];
  formatEnergy(energy, sizeof(energy), data.evSessionTenths);
  const char *labels[] = {"Session energy", "Started", "Elapsed"};
  const char *values[] = {energy, "12:31", "2 h 01 min"};
  for (int index = 0; index < 3; ++index) {
    const int y = a.bottom() - 91 + index * 29;
    text(labels[index], a.x, y, 4, TL_DATUM, white());
    text(values[index], a.right(), y, 4, TR_DATUM, white());
  }

  text("Charge mode", controls.x + 2, controls.y + 3, 4);
  const Box modes{controls.x, controls.y + 42, controls.w, 51};
  button(column(modes, 0, 2, 6), "Normal", !data.evPvSurplus, Action::ChargeMode, 0);
  button(column(modes, 1, 2, 6), "PV Surplus", data.evPvSurplus, Action::ChargeMode, 1);
  snprintf(amps, sizeof(amps), "%u A", static_cast<unsigned>(data.evLimit));
  const Box limit{controls.x, modes.bottom() + 14, controls.w, 51};
  display_.drawRoundRect(limit.x, limit.y, limit.w, limit.h, 5, TFT_BLACK);
  text("Current limit", limit.x + 11, limit.y + limit.h / 2, 4, ML_DATUM);
  text(amps, limit.right() - 28, limit.y + limit.h / 2, 4, MR_DATUM);
  compactBold(">", limit.right() - 10, limit.y + limit.h / 2, MR_DATUM);
  add(limit, Action::EditCurrent);
  button({limit.x, limit.bottom() + 13, limit.w, 53}, data.evCharging ? "Stop charging" : "Start charging",
         true, Action::Charger);
}

void DashboardUi::settingsDots(Box pager, SettingsPage active) {
  constexpr int targetWidth = 46;
  const int center = pager.x + pager.w / 2;
  for (int index = 0; index < 2; ++index) {
    const Box target{center + (index - 1) * targetWidth, pager.y, targetWidth, pager.h};
    const int x = target.x + target.w / 2;
    const int y = target.y + target.h / 2;
    if (index == static_cast<int>(active)) display_.fillCircle(x, y, 7, TFT_BLACK);
    else {
      display_.drawCircle(x, y, 7, TFT_BLACK);
      display_.drawCircle(x, y, 6, TFT_BLACK);
      add(target, Action::SettingsPage, index);
    }
  }
}

void DashboardUi::settingsPage(const DashboardData &data, const Settings &settings, const ViewState &view) {
  const bool devicePage = view.settingsPage == SettingsPage::Device;
  const int rowCount = !devicePage && data.homeAssistant ? 3 : 4;
  const Box pager{body_.x, body_.bottom() - 38, body_.w, 38};
  const int rowHeight = (pager.y - body_.y - 6) / rowCount;
  for (int index = 1; index < rowCount; ++index) {
    display_.drawFastHLine(body_.x, body_.y + index * rowHeight, body_.w, gray(kLightGray, TFT_BLACK));
  }
  const auto centerY = [&](int row) { return body_.y + row * rowHeight + rowHeight / 2; };
  const auto label = [&](int row, const char *title, const char *hint = nullptr) {
    const int y = centerY(row);
    text(title, body_.x, portrait_ ? y - 40 : y - (hint ? 10 : 0), 4, ML_DATUM);
    if (hint) {
      compactBold(hint, portrait_ ? body_.right() : body_.x, portrait_ ? y - 40 : y + 18,
                  portrait_ ? MR_DATUM : ML_DATUM);
    }
  };
  const auto options = [&](int row, int width) {
    const int y = centerY(row);
    return portrait_ ? Box{body_.x, y - 15, body_.w, 60} : Box{body_.right() - width, y - 25, width, 50};
  };

  if (devicePage) {
    label(0, "Display");
    if (settings.displayMode != DisplayMode::Monochrome) {
      const int y = portrait_ ? centerY(0) - 48 : centerY(0) - 8;
      const int left = portrait_ ? body_.right() - 92 : body_.x + 122;
      for (uint8_t level = 0; level < 4; ++level) {
        const int x = left + level * 23;
        weatherShade({x, y, 21, 17}, level);
        display_.drawRect(x, y, 21, 17, TFT_BLACK);
      }
    }
    const Box displayModes = options(0, 396);
    for (int index = 0; index < 3; ++index) {
      button(column(displayModes, index, 3, 6), kDisplayModeNames[index],
             index == static_cast<int>(settings.displayMode), Action::DisplayMode, index);
    }

    label(1, "Battery", "Standby in Fast mode");
    const Box batteryActions = options(1, 396);
    button(column(batteryActions, 0, 3, 6), "B&W saver", settings.batterySaver, Action::BatterySaver);
    button(column(batteryActions, 1, 3, 6), "Auto standby", settings.autoStandby, Action::AutoStandby);
    char period[12];
    char sync[20];
    formatStandbyPeriod(period, sizeof(period), settings.standbySeconds);
    snprintf(sync, sizeof(sync), "Sync %s", period);
    button(column(batteryActions, 2, 3, 6), sync, false, Action::EditStandbyPeriod);

    label(2, "Rotation");
    const Box rotation = options(2, 396);
    for (int index = 0; index < 5; ++index) {
      button(column(rotation, index, 5, 6), kRotationNames[index],
             static_cast<int>(settings.rotation) == index, Action::Rotation, index);
    }

    label(3, "Sound");
    const Box soundActions = options(3, 396);
    button(column(soundActions, 0, 3, 6), "Touch beep", settings.touchBeep, Action::TouchBeep);
    button(column(soundActions, 1, 3, 6), "Wake chime", settings.wakeChime, Action::WakeChime);
    button(column(soundActions, 2, 3, 6), "Sleep chime", settings.sleepChime, Action::SleepChime);
  } else {
    const bool wifiSaved = data.wifiSsid[0];
    label(0, "Wi-Fi", wifiSaved ? "Network saved" : "Not set up");
    button(options(0, 204), wifiSaved ? "Change Wi-Fi" : "Set up Wi-Fi", false, Action::WifiSetup);

    const bool paired = data.homeAssistant;
    label(1, "Home Assistant", paired ? (data.sampleFeedOnline ? "Paired (online)" : "Paired (offline)") : "Not paired");
    if (paired && !data.sampleFeedOnline) {
      const Box pairingActions = options(1, 396);
      button(column(pairingActions, 0, 2, 6), "Retry sync", false, Action::RetryHomeAssistant);
      button(column(pairingActions, 1, 2, 6), "Pair again", false, Action::HomeAssistant);
    } else {
      button(options(1, 204), paired ? "Pair again" : "Pair Sticky", false, Action::HomeAssistant);
    }

    label(2, "Sleep & wake", "Hold Up + Down for 2 seconds");
    const Box sleepActions = options(2, 340);
    char wake[20];
    snprintf(wake, sizeof(wake), "Wake: %s", kStandbyWakeNames[static_cast<int>(settings.standbyWake)]);
    button(column(sleepActions, 0, 2, 6), wake, false, Action::EditStandbyWake);
    button(column(sleepActions, 1, 2, 6), "Sleep now", false, Action::Sleep);

    if (!paired) {
      label(3, "Sample data", kWeather[static_cast<int>(data.weather)].name);
      const Box sampleActions = options(3, 460);
      button(column(sampleActions, 0, 4, 6), "Weather", false, Action::Weather);
      button(column(sampleActions, 1, 4, 6), "Home load", data.sampleHomeEnabled, Action::SampleLoad, 0);
      button(column(sampleActions, 2, 4, 6), "Backup", data.sampleBackupEnabled, Action::SampleLoad, 1);
      button(column(sampleActions, 3, 4, 6), "Live demo", view.liveDemo, Action::LiveDemo);
    }
  }
  settingsDots(pager, view.settingsPage);
}

void DashboardUi::standbyPeriodPicker(uint16_t seconds) {
  count_ = 0;
  add({0, 0, width_, height_}, Action::Close, 0, false);
  const int width = std::min(410, width_ - 40);
  constexpr int height = 220;
  const Box dialog{(width_ - width) / 2, (height_ - height) / 2, width, height};
  add(dialog, Action::None, 0, false);
  display_.fillRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, white());
  display_.drawRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, TFT_BLACK);
  const Box a = inset(dialog, 14);
  text("Standby update period", a.x, a.y, 4);
  for (size_t i = 0; i < sizeof(kStandbyPeriodsSeconds) / sizeof(kStandbyPeriodsSeconds[0]); ++i) {
    char period[12];
    formatStandbyPeriod(period, sizeof(period), kStandbyPeriodsSeconds[i]);
    const Box row{a.x, a.y + 40 + static_cast<int>(i / 3) * 52, a.w, 46};
    button(column(row, i % 3, 3, 6), period, kStandbyPeriodsSeconds[i] == seconds, Action::StandbyPeriod, i);
  }
  button({a.right() - 106, a.bottom() - 42, 106, 42}, "Cancel", false, Action::Close);
}

void DashboardUi::standbyWakePicker(StandbyWake wake) {
  count_ = 0;
  add({0, 0, width_, height_}, Action::Close, 0, false);
  const int width = std::min(410, width_ - 40);
  constexpr int height = 190;
  const Box dialog{(width_ - width) / 2, (height_ - height) / 2, width, height};
  add(dialog, Action::None, 0, false);
  display_.fillRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, white());
  display_.drawRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, TFT_BLACK);
  const Box a = inset(dialog, 14);
  text("Wake from auto standby", a.x, a.y, 4);
  compactBold("Side buttons always wake", a.x, a.y + 39, TL_DATUM);
  const Box row{a.x, a.y + 62, a.w, 52};
  for (uint8_t i = 0; i < static_cast<uint8_t>(StandbyWake::Count); ++i) {
    button(column(row, i, 3, 6), kStandbyWakeNames[i], i == static_cast<uint8_t>(wake), Action::StandbyWake, i);
  }
  button({a.right() - 106, a.bottom() - 40, 106, 40}, "Cancel", false, Action::Close);
}

void DashboardUi::currentPicker(const DashboardData &data, uint8_t current) {
  count_ = 0;
  add({0, 0, width_, height_}, Action::Close, 0, false);
  const int w = std::min(380, width_ - 40);
  const Box dialog{(width_ - w) / 2, (height_ - 233) / 2, w, 233};
  add(dialog, Action::None, 0, false);
  display_.fillRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, white());
  display_.drawRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, TFT_BLACK);
  const Box a = inset(dialog, 14);
  text("Current limit", a.x, a.y, 4);
  for (int index = 0; index < 5; ++index) {
    char label[8];
    snprintf(label, sizeof(label), "%u A", static_cast<unsigned>(kCurrentPresets[index]));
    button(column({a.x, a.y + 36 + index / 3 * 56, a.w, 50}, index % 3, 3, 6), label,
           current == kCurrentPresets[index], Action::PickCurrent, kCurrentPresets[index]);
  }
  const Box actions{a.x, a.bottom() - 47, a.w, 47};
  button(column(actions, 0, 2, 6), "Cancel", false, Action::Close);
  button(column(actions, 1, 2, 6), "Apply limit", current != data.evLimit,
         Action::ApplyCurrent, 0, current != data.evLimit);
}

void DashboardUi::chargeConfirmation(const DashboardData &data, bool start) {
  count_ = 0;
  add({0, 0, width_, height_}, Action::Close, 0, false);
  const int w = std::min(410, width_ - 32);
  const int h = 145;
  // Keep the confirm button away from the charging button that opened the dialog.
  const int y = portrait_ ? (height_ - h) / 2 : body_.y + 12;
  const Box dialog{(width_ - w) / 2, y, w, h};
  add(dialog, Action::None, 0, false);
  display_.fillRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, white());
  display_.drawRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, TFT_BLACK);
  const Box content = inset(dialog, 13);

  bold(start ? "Start charging?" : "Stop charging?", content.x, content.y, TL_DATUM, TFT_BLACK, true);
  char details[44] = "Sample EV charger";
  if (start) {
    snprintf(details, sizeof(details), "%s, %u A limit", data.evPvSurplus ? "PV Surplus" : "Normal",
             static_cast<unsigned>(data.evLimit));
  }
  text(details, content.x, content.y + 40, 4);
  const Box actions{content.x, content.bottom() - 48, content.w, 48};
  button(column(actions, 0, 2, 8), "Cancel", false, Action::Close);
  button(column(actions, 1, 2, 8), start ? "Start charging" : "Stop charging", true, Action::ConfirmCharge);
}

void DashboardUi::outlook(const DashboardData &data) {
  count_ = 0;
  add({0, 0, width_, height_}, Action::Close, 0, false);
  const Box panel{weatherButton_.right() - 365, weatherButton_.bottom(), 365, 183};
  add(panel, Action::None, 0, false);
  display_.fillRoundRect(panel.x, panel.y, panel.w, panel.h, 6, white());
  display_.drawRoundRect(panel.x, panel.y, panel.w, panel.h, 6, TFT_BLACK);
  const auto &detail = kWeather[static_cast<int>(data.weather)];
  button({panel.right() - 106, panel.bottom() - 49, 96, 42}, "Close", false, Action::Close);
  if (data.homeAssistant) {
    text("Current weather", panel.x + 12, panel.y + 10, 4);
    bold(data.haWeatherIcon ? detail.name : data.haWeather[0] ? data.haWeather : "Unavailable",
         panel.x + 12, panel.y + 59, ML_DATUM);
    compactBold("Forecast unavailable", panel.x + 12, panel.y + 94, ML_DATUM);
    return;
  }
  text("Solar outlook", panel.x + 12, panel.y + 10, 4);
  if (detail.cloudCover >= 0) {
    text("Cloud cover now", panel.x + 12, panel.y + 56, 4, ML_DATUM);
    percentage(detail.cloudCover, panel.right() - 12, panel.y + 56, 4, MR_DATUM, TFT_BLACK);
  } else {
    text(detail.currentConditions, panel.x + 12, panel.y + 43, 4);
  }
  text(detail.outlookLine1, panel.x + 12, panel.y + 72, 4);
  text(detail.outlookLine2, panel.x + 12, panel.y + 99, 4);
}

void DashboardUi::wifiSetup(const WifiSetupView &wifi) {
  const int w = std::min(750, width_ - 20);
  const Box a{(width_ - w) / 2, (height_ - 428) / 2, w, 428};
  const auto control = [this](Box area, const char *label, WifiControl action, bool selected = false) {
    button(area, label, selected, Action::WifiOption, static_cast<uint8_t>(action));
  };
  const auto screenName = [this](const char *name, char (&label)[33], int maxWidth) {
    size_t i = 0;
    while (i < sizeof(label) - 1 && name[i]) {
      label[i] = name[i] >= ' ' && name[i] <= '~' ? name[i] : '?';
      ++i;
    }
    label[i] = '\0';
    display_.setFreeFont(&FreeSansBold12pt7b);
    while (i && display_.textWidth(label, 1) > maxWidth) label[--i] = '\0';
    display_.setFreeFont();
  };
  const Box footer{a.x, a.bottom() - 49, a.w, 49};
  if (wifi.stage == WifiStage::Scanning || wifi.stage == WifiStage::Connecting) {
    text(wifi.stage == WifiStage::Scanning ? "Finding Wi-Fi networks" : "Connecting to Wi-Fi", a.x, a.y, 4);
    if (wifi.stage == WifiStage::Connecting) {
      char name[33];
      screenName(wifi.ssid, name, a.w);
      bold(name, a.x, a.y + 63, TL_DATUM);
    }
    control({a.x, footer.y, 120, footer.h}, "Cancel", WifiControl::Back);
    return;
  }
  if (wifi.stage == WifiStage::FeedMissing) {
    text("Wi-Fi connected", a.x, a.y, 4);
    text("Sample feed unavailable", a.x, a.y + 59, 4);
    compactBold("Keep the feed running on a PC on this network.", a.x, a.y + 102, TL_DATUM);
    control(column(footer, 0, 2, 6), "Done", WifiControl::Done);
    control(column(footer, 1, 2, 6), "Find feed again", WifiControl::Retry, true);
    return;
  }
  if (wifi.stage == WifiStage::Networks) {
    text("Choose a Wi-Fi network", a.x, a.y, 4);
    if (wifi.message) compactBold(wifi.message, a.x, a.y + 43, TL_DATUM);
    else if (!wifi.count) compactBold("No networks found", a.x, a.y + 43, TL_DATUM);
    const int first = wifi.page * kWifiNetworksPerPage;
    for (int row = 0; row < kWifiNetworksPerPage && first + row < wifi.count; ++row) {
      const int index = first + row;
      const auto &network = wifi.networks[index];
      const Box line{a.x, a.y + 60 + row * 58, a.w, 52};
      char name[33];
      screenName(network.ssid, name, line.w - 125);
      char signal[24];
      snprintf(signal, sizeof(signal), network.secured ? "%d dBm" : "Open  %d dBm", network.rssi);
      display_.drawRoundRect(line.x, line.y, line.w, line.h, 6, TFT_BLACK);
      bold(name, line.x + 10, line.y + line.h / 2, ML_DATUM);
      compactBold(signal, line.right() - 10, line.y + line.h / 2, MR_DATUM);
      add(line, Action::WifiNetwork, index);
    }
    const Box pages{a.x, footer.y - 56, a.w, 46};
    if (wifi.page) control({a.x, pages.y, 104, pages.h}, "Previous", WifiControl::Previous);
    if (first + kWifiNetworksPerPage < wifi.count) control({a.right() - 104, pages.y, 104, pages.h}, "Next", WifiControl::Next);
    control(column(footer, 0, 3, 6), "Cancel", WifiControl::Back);
    control(column(footer, 1, 3, 6), "Hidden", WifiControl::Hidden);
    control(column(footer, 2, 3, 6), "Scan again", WifiControl::Scan, true);
    return;
  }

  const bool naming = wifi.stage == WifiStage::HiddenName;
  text(naming ? "Hidden network name" : "Enter Wi-Fi password", a.x, a.y, 4);
  if (!naming) {
    char name[33];
    screenName(wifi.ssid, name, a.w);
    compactBold(name, a.x, a.y + 38, TL_DATUM);
  }
  const Box entry{a.x, a.y + 59, a.w - (naming ? 73 : 147), 51};
  display_.drawRoundRect(entry.x, entry.y, entry.w, entry.h, 6, TFT_BLACK);
  char input[25];
  const size_t length = strlen(wifi.input);
  const size_t count = std::min(length, sizeof(input) - 1);
  if (wifi.reveal || naming) strlcpy(input, wifi.input + length - count, sizeof(input));
  else {
    memset(input, '*', count);
    input[count] = '\0';
  }
  const char *visible = input;
  display_.setFreeFont(&FreeSansBold9pt7b);
  while (*visible && display_.textWidth(visible, 1) > entry.w - 20) ++visible;
  display_.setFreeFont();
  compactBold(visible, entry.x + 10, entry.y + entry.h / 2, ML_DATUM);
  if (!naming) control({entry.right() + 5, entry.y, 69, entry.h}, wifi.reveal ? "Hide" : "Show", WifiControl::Reveal);
  control({a.right() - 68, entry.y, 68, entry.h}, "Clear", WifiControl::Clear);
  if (wifi.message) compactBold(wifi.message, a.x, a.y + 116, TL_DATUM);

  const char *const letters[] = {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"};
  const char *const symbols[] = {"!@#$%^&*()", "-_=+[]{}\\|", ";:'\",.<>/?", "`~"};
  const auto rows = wifi.symbols ? symbols : letters;
  for (int row = 0; row < 4; ++row) {
    const int keys = strlen(rows[row]);
    const int rowWidth = a.w * keys / 10;
    const Box rowArea{(width_ - rowWidth) / 2, a.y + 139 + row * 56, rowWidth, 53};
    for (int index = 0; index < keys; ++index) {
      char key = rows[row][index];
      if (wifi.uppercase && key >= 'a' && key <= 'z') key += 'A' - 'a';
      const char label[] = {key, '\0'};
      const Box tap = column(rowArea, index, keys, 0);
      const Box cap{tap.x + 2, tap.y, tap.w - 4, tap.h};
      button(cap, label, false, Action::WifiKey, key, true, tap);
    }
  }
  control(column(footer, 0, 6, 4), "Back", WifiControl::Back);
  control(column(footer, 1, 6, 4), "Shift", WifiControl::Shift, wifi.uppercase);
  control(column(footer, 2, 6, 4), "#+=", WifiControl::Symbols, wifi.symbols);
  control(column(footer, 3, 6, 4), "Space", WifiControl::Space);
  control(column(footer, 4, 6, 4), "Delete", WifiControl::Erase);
  control(column(footer, 5, 6, 4), naming ? "Next" : "Connect", WifiControl::Accept, true);
}

void DashboardUi::homeAssistantPairing(const HomeAssistantPairView &pairing) {
  count_ = 0;
  const int width = std::min(426, width_ - 28);
  const Box dialog{(width_ - width) / 2, (height_ - 390) / 2, width, 390};
  display_.fillRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, white());
  display_.drawRoundRect(dialog.x, dialog.y, dialog.w, dialog.h, 8, TFT_BLACK);
  const Box a = inset(dialog, 14);
  text("Pair with Home Assistant", a.x, a.y, 4);
  compactBold(pairing.connecting ? "Connecting to Home Assistant" :
              pairing.message ? pairing.message : "Enter the Home Assistant pairing code", a.x, a.y + 37, TL_DATUM);
  char code[7] = "------";
  memcpy(code, pairing.code, strlen(pairing.code));
  bold(code, width_ / 2, a.y + 80, MC_DATUM, TFT_BLACK, true);
  for (int i = 1; i <= 9; ++i) {
    const char digit[] = {static_cast<char>('0' + i), '\0'};
    const Box row{a.x, a.y + 107 + (i - 1) / 3 * 49, a.w, 44};
    button(column(row, (i - 1) % 3, 3, 6), digit, false, Action::HaDigit, i, !pairing.connecting);
  }
  const Box row{a.x, a.y + 254, a.w, 44};
  button(column(row, 0, 3, 6), "Delete", false, Action::HaErase, 0, !pairing.connecting);
  button(column(row, 1, 3, 6), "0", false, Action::HaDigit, 0, !pairing.connecting);
  const bool codeReady = strlen(pairing.code) == 6 && !pairing.connecting;
  button(column(row, 2, 3, 6), "Pair", codeReady, Action::HaSubmit, 0, codeReady);
  button({a.right() - 120, a.bottom() - 47, 120, 44}, "Cancel", false, Action::HaCancel);
}

void DashboardUi::paint(const DashboardData &data, const Settings &settings, const ViewState &view,
                        const WifiSetupView &wifi, const HomeAssistantPairView &pairing) {
  width_ = display_.width();
  height_ = display_.height();
  portrait_ = height_ > width_;
  grayscale_ = settings.displayMode == DisplayMode::Gray4;
  fastDisplay_ = settings.displayMode == DisplayMode::Fast;
  body_ = {kMargin, kContentTop, width_ - 2 * kMargin, height_ - kContentTop - 63};
  count_ = 0;
  auto &panel = static_cast<Panel_EPaper &>(display_.panel());
  if (!panel.frameBuffer()) return;
  // Gray4 packs two shade indexes per byte, while monochrome packs eight pixels.
  memset(panel.frameBuffer(), grayscale_ ? 0x33 : 0xFF, panel.frameBufferSize());
  if (view.modal == Modal::WifiSetup) wifiSetup(wifi);
  else {
    header(data, view.sleeping);
    navigation(view.page);
    switch (view.page) {
      case Page::Home: home(data, view, settings.homePowerMode); break;
      case Page::Solar: solar(data, view); break;
      case Page::Ev: ev(data); break;
      case Page::Settings: settingsPage(data, settings, view); break;
    }
    if (view.modal == Modal::Outlook && data.weatherAvailable()) outlook(data);
    if (view.modal == Modal::CurrentLimit) currentPicker(data, view.draftAmps);
    if (view.modal == Modal::StandbyPeriod) standbyPeriodPicker(settings.standbySeconds);
    if (view.modal == Modal::StandbyWake) standbyWakePicker(settings.standbyWake);
    if (view.modal == Modal::HomeAssistant) homeAssistantPairing(pairing);
    if (view.modal == Modal::HomeRooms) homeRoomPicker(data.homeTiles, view.homeRoom);
    if (view.modal == Modal::HomePower) homePowerPicker(settings.homePowerMode);
    if (view.modal == Modal::HomeToday) homeBatteryToday(data);
    if (view.modal == Modal::HomeAction) homeConfirmation(data, view);
    if (view.modal == Modal::ConfirmStartCharge || view.modal == Modal::ConfirmStopCharge) {
      chargeConfirmation(data, view.modal == Modal::ConfirmStartCharge);
    }
  }
  if (view.sleeping) {
    const Box label{kMargin, height_ - 50, width_ - 2 * kMargin, 41};
    display_.fillRoundRect(label.x, label.y, label.w, label.h, 5, TFT_BLACK);
    text("Sleep  /  Press a side button", width_ / 2, label.y + label.h / 2,
         4, MC_DATUM, white());
  }
  const TouchTarget focus = target(view.focused);
  if (focus.focusable) {
    const Box b = focus.box;
    display_.drawRoundRect(b.x - 2, b.y - 2, b.w + 4, b.h + 4, 6, TFT_BLACK);
  }
}
