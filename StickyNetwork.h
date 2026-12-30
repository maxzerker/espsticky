#pragma once

#include <Preferences.h>
#include "DashboardModel.h"

namespace StickyNetwork {
enum class SetupResult { Waiting, Connected, FeedMissing, JoinFailed, SaveFailed };
struct FetchContext {
  bool batteryPowered;
  bool standbyTimer;
};

void load(Preferences &preferences, DashboardData &data);
bool configured();
bool startScan();
bool pollScan(WifiSetupView &view);
bool startSetup(const char *ssid, const char *password);
void copySavedPassword(const char *ssid, char (&password)[65]);
SetupResult pollSetup(Preferences &preferences, DashboardData &data, FetchContext context);
void stop();

bool startSync();
bool syncActive();
bool pollSync(Preferences &preferences, DashboardData &data, FetchContext context);
void stopSync();
}
