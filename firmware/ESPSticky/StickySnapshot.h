#pragma once

#include "DashboardModel.h"

void clearHomeAssistantReadings(DashboardData &data);
uint64_t parseHomeAssistantIdentifier(const char *text);
bool parseHomeAssistantSnapshot(char *body, DashboardData &data, bool solarHistory = false, uint64_t settingsRevision = 0);
void loadSampleHomeRooms(HomeTiles &home);
