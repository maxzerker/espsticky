#pragma once

#include "DashboardModel.h"

void clearHomeAssistantReadings(DashboardData &data);
bool parseHomeAssistantSnapshot(char *body, DashboardData &data);
void loadSampleHomeRooms(HomeTiles &home);
