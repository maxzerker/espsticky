#pragma once

#include <Preferences.h>
#include "DashboardModel.h"

namespace StickyNetwork {
enum class SetupResult { Waiting, Connected, FeedMissing, JoinFailed, SaveFailed };
enum class PairResult { Waiting, Paired, JoinFailed, NotFound, Rejected, SaveFailed };
enum class ScreenRefresh { Skipped, Partial, Full, Gray4, Failed };
struct FetchContext {
  bool batteryPowered;
  bool standbyTimer;
  bool solarHistory = false;
};

void load(Preferences &preferences, DashboardData &data);
bool configured();
bool startScan();
bool pollScan(WifiSetupView &view);
bool startSetup(const char *ssid, const char *password);
void copySavedPassword(const char *ssid, char (&password)[65]);
SetupResult pollSetup(Preferences &preferences, DashboardData &data, FetchContext context);
bool startHomeAssistantPair();
PairResult pollHomeAssistantPair(Preferences &preferences, DashboardData &data, const char *code);
bool startHomeControl();
HomeActionResult pollHomeControl(DashboardData &data, uint64_t id, HomeVerb verb);
void stop();

bool startSync(DashboardData &data, FetchContext context);
bool syncActive();
bool pollSync(Preferences &preferences, DashboardData &data, FetchContext context);
void stopSync();
void recordScreenRefresh(ScreenRefresh refresh, uint32_t durationMs);
}
