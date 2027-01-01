#pragma once

#include "DashboardModel.h"

void clearHomeAssistantReadings(DashboardData &data);
bool parseHomeAssistantSnapshot(char *body, DashboardData &data, bool solarHistory = false);
void loadSampleHomeRooms(HomeTiles &home);
