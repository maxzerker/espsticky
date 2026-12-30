#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <algorithm>
#include <errno.h>
#include <lwip/sockets.h>
#include <stdlib.h>
#include "StickyNetwork.h"

namespace StickyNetwork {
namespace {
constexpr uint32_t kJoinTimeoutMs = 8500;
constexpr uint32_t kHttpTimeoutMs = 1500;
constexpr uint32_t kDiscoveryTimeoutMs = 700;
constexpr uint16_t kDiscoveryPort = 8766;
constexpr char kConfigKey[] = "sampleWifi";
constexpr char kDiscover[] = "ESPSTICKY1 DISCOVER";
constexpr char kFeedReply[] = "ESPSTICKY1 FEED ";

struct NetworkSettings {
  char ssid[33];
  char password[65];
  char sampleUrl[160];
};
NetworkSettings config{};
NetworkSettings submitted{};
enum class RadioState { Off, Scanning, Setup, Sync };
RadioState radio = RadioState::Off;
uint32_t syncStarted = 0;

bool localFeedUrl(const char *url) {
  if (strncmp(url, "http://", 7) != 0) return false;
  const char *host = url + 7;
  const char *path = strchr(host, '/');
  if (!path || path[1] == '\0') return false;
  const char *port = strchr(host, ':');
  const char *hostEnd = port && port < path ? port : path;
  char address[16];
  const size_t hostLength = hostEnd - host;
  if (!hostLength || hostLength >= sizeof(address)) return false;
  memcpy(address, host, hostLength);
  address[hostLength] = '\0';
  IPAddress ip;
  if (!ip.fromString(address)) return false;
  if (hostEnd != path) {
    char *end = nullptr;
    const long number = strtol(port + 1, &end, 10);
    if (end != path || number < 1 || number > 65535) return false;
  }
  for (const char *p = path; *p; ++p) {
    if (*p <= ' ' || *p == '#') return false;
  }
  return ip[0] == 10 || (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) ||
         (ip[0] == 192 && ip[1] == 168);
}

void copySsid(DashboardData &data) {
  strlcpy(data.wifiSsid, config.ssid, sizeof(data.wifiSsid));
  data.wifiRssi = 0;
  data.sampleFeedOnline = false;
}

bool parseSample(const char *body, DashboardData &data) {
  constexpr char version[] = "ESPSTICKY1,";
  if (strncmp(body, version, sizeof(version) - 1) != 0) return false;
  const char *cursor = body + sizeof(version) - 1;
  long values[6];
  const int minimum[] = {0, 0, 0, -100000, 0, 0};
  const int maximum[] = {100000, 100000, 100000, 100000, 100, 80};
  for (size_t index = 0; index < 6; ++index) {
    char *end = nullptr;
    errno = 0;
    const long value = strtol(cursor, &end, 10);
    if (end == cursor || errno == ERANGE || value < minimum[index] || value > maximum[index]) return false;
    if (index < 5 && *end != ',') return false;
    values[index] = value;
    cursor = end + (index < 5 ? 1 : 0);
  }
  if (*cursor == '\r') ++cursor;
  if (*cursor == '\n') ++cursor;
  if (*cursor != '\0') return false;
  data.solarWatts = values[0];
  data.homeWatts = data.sampleHomeEnabled ? values[1] : 0;
  data.backupWatts = data.sampleBackupEnabled ? values[2] : 0;
  data.batteryWatts = values[3];
  data.homeBatterySoc = values[4];
  data.evRequestAmps = values[5];
  return true;
}

bool fetchSample(const char *url, DashboardData &data, FetchContext context) {
  WiFiClient socket;
  HTTPClient request;
  request.setConnectTimeout(kHttpTimeoutMs);
  request.setTimeout(kHttpTimeoutMs);
  request.useHTTP10(true);
  if (!request.begin(socket, url)) return false;
  if (data.stickyBatterySoc >= 0 && data.stickyBatterySoc <= 100) {
    request.addHeader("X-Sticky-Battery-Percent", String(data.stickyBatterySoc));
  }
  request.addHeader("X-Sticky-Power", context.batteryPowered ? "battery" : "usb");
  request.addHeader("X-Sticky-Wake", context.standbyTimer ? "timer" : "awake");
  const int status = request.GET();
  const int length = request.getSize();
  char body[96];
  if (status != HTTP_CODE_OK || length <= 0 || length >= static_cast<int>(sizeof(body))) {
    Serial1.printf("Sample HTTP response: status %d, length %d\n", status, length);
    return false;
  }
  int received = 0;
  auto &stream = request.getStream();
  const uint32_t started = millis();
  while (received < length && millis() - started < kHttpTimeoutMs) {
    const int available = stream.available();
    if (available > 0) {
      const int count = stream.readBytes(body + received, min(available, length - received));
      received += count;
    } else if (!stream.connected()) break;
    else delay(5);
  }
  if (received != length || memchr(body, '\0', length)) return false;
  body[length] = '\0';
  return parseSample(body, data);
}

bool discoverFeed(char (&url)[160]) {
  const int socketFd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (socketFd < 0) return false;
  const int broadcast = 1;
  if (setsockopt(socketFd, SOL_SOCKET, SO_BROADCAST, &broadcast, sizeof(broadcast)) != 0) {
    close(socketFd);
    return false;
  }

  sockaddr_in target{};
  target.sin_family = AF_INET;
  target.sin_port = htons(kDiscoveryPort);
  target.sin_addr.s_addr = static_cast<uint32_t>(WiFi.broadcastIP());
  sendto(socketFd, kDiscover, sizeof(kDiscover) - 1, 0, reinterpret_cast<sockaddr *>(&target), sizeof(target));
  target.sin_addr.s_addr = INADDR_BROADCAST;
  sendto(socketFd, kDiscover, sizeof(kDiscover) - 1, 0, reinterpret_cast<sockaddr *>(&target), sizeof(target));

  bool found = false;
  const uint32_t started = millis();
  while (millis() - started < kDiscoveryTimeoutMs) {
    sockaddr_in sender{};
    socklen_t senderSize = sizeof(sender);
    char reply[40];
    const int size = recvfrom(socketFd, reply, sizeof(reply) - 1, MSG_DONTWAIT,
                              reinterpret_cast<sockaddr *>(&sender), &senderSize);
    if (size < 0) {
      delay(15);
      continue;
    }
    reply[size] = '\0';
    if (ntohs(sender.sin_port) != kDiscoveryPort || strncmp(reply, kFeedReply, sizeof(kFeedReply) - 1) != 0) continue;
    char *end = nullptr;
    const long port = strtol(reply + sizeof(kFeedReply) - 1, &end, 10);
    if (*end || port < 1 || port > 65535) continue;
    const IPAddress address(sender.sin_addr.s_addr);
    const IPAddress mask = WiFi.subnetMask();
    if ((static_cast<uint32_t>(address) & static_cast<uint32_t>(mask)) !=
        (static_cast<uint32_t>(WiFi.localIP()) & static_cast<uint32_t>(mask))) continue;
    snprintf(url, sizeof(url), "http://%u.%u.%u.%u:%ld/sample", address[0], address[1], address[2], address[3], port);
    if ((found = localFeedUrl(url))) break;
  }
  close(socketFd);
  return found;
}

bool fetchOrDiscover(NetworkSettings &settings, DashboardData &data, FetchContext context) {
  if (settings.sampleUrl[0] && fetchSample(settings.sampleUrl, data, context)) return true;
  char discovered[sizeof(settings.sampleUrl)] = {};
  if (!discoverFeed(discovered) || strcmp(discovered, settings.sampleUrl) == 0 || !fetchSample(discovered, data, context)) return false;
  strlcpy(settings.sampleUrl, discovered, sizeof(settings.sampleUrl));
  return true;
}

bool turnOnStation() {
  WiFi.persistent(false);
  if (WiFi.mode(WIFI_STA)) return true;
  WiFi.mode(WIFI_OFF);
  return false;
}

bool beginJoin(const NetworkSettings &settings, RadioState operation) {
  if (radio != RadioState::Off || !turnOnStation()) return false;
  WiFi.setAutoReconnect(false);
  WiFi.begin(settings.ssid, settings.password);
  syncStarted = millis();
  radio = operation;
  return true;
}

bool joinPending() {
  const auto status = WiFi.status();
  return status != WL_CONNECTED && status != WL_CONNECT_FAILED && status != WL_NO_SSID_AVAIL &&
         millis() - syncStarted < kJoinTimeoutMs;
}
} // namespace

void load(Preferences &preferences, DashboardData &data) {
  if (preferences.isKey(kConfigKey) && preferences.getBytesLength(kConfigKey) == sizeof(config) &&
      preferences.getBytes(kConfigKey, &config, sizeof(config)) == sizeof(config)) {
    config.ssid[sizeof(config.ssid) - 1] = '\0';
    config.password[sizeof(config.password) - 1] = '\0';
    config.sampleUrl[sizeof(config.sampleUrl) - 1] = '\0';
    if (!localFeedUrl(config.sampleUrl)) config.sampleUrl[0] = '\0';
    if (configured()) copySsid(data);
  }
}

bool configured() {
  return config.ssid[0];
}

bool startScan() {
  stop();
  if (!turnOnStation()) return false;
  WiFi.setAutoReconnect(false);
  if (WiFi.scanNetworks(true, false, false, 220) != WIFI_SCAN_RUNNING) {
    WiFi.mode(WIFI_OFF);
    return false;
  }
  radio = RadioState::Scanning;
  return true;
}

bool pollScan(WifiSetupView &view) {
  const int count = WiFi.scanComplete();
  if (count == WIFI_SCAN_RUNNING) return false;
  view.count = view.page = 0;
  const size_t capacity = sizeof(view.networks) / sizeof(view.networks[0]);
  for (int index = 0; index < count; ++index) {
    const String ssid = WiFi.SSID(index);
    if (!ssid.length()) continue;
    const int rssi = WiFi.RSSI(index);
    auto *end = view.networks + view.count;
    auto *match = std::find_if(view.networks, end, [&](const WifiCandidate &item) { return ssid == item.ssid; });
    if (match != end && match->rssi >= rssi) continue;
    if (match == end) {
      if (view.count < capacity) ++view.count;
      else if (rssi > view.networks[view.count - 1].rssi) --match;
      else continue;
    }
    strlcpy(match->ssid, ssid.c_str(), sizeof(match->ssid));
    match->rssi = rssi;
    match->secured = WiFi.encryptionType(index) != WIFI_AUTH_OPEN;
    std::sort(view.networks, view.networks + view.count,
              [](const WifiCandidate &a, const WifiCandidate &b) { return a.rssi > b.rssi; });
  }
  view.message = count < 0 ? "Scan failed. Try again." : nullptr;
  Serial1.printf("Wi-Fi scan complete: %u networks\n", static_cast<unsigned>(view.count));
  stop();
  return true;
}

bool startSetup(const char *ssid, const char *password) {
  stop();
  if (strcmp(ssid, config.ssid) == 0) strlcpy(submitted.sampleUrl, config.sampleUrl, sizeof(submitted.sampleUrl));
  strlcpy(submitted.ssid, ssid, sizeof(submitted.ssid));
  strlcpy(submitted.password, password, sizeof(submitted.password));
  return beginJoin(submitted, RadioState::Setup);
}

void copySavedPassword(const char *ssid, char (&password)[65]) {
  password[0] = '\0';
  if (strcmp(ssid, config.ssid) == 0) strlcpy(password, config.password, sizeof(password));
}

SetupResult pollSetup(Preferences &preferences, DashboardData &data, FetchContext context) {
  if (joinPending()) return SetupResult::Waiting;
  if (WiFi.status() != WL_CONNECTED) {
    stop();
    Serial1.println("Wi-Fi setup could not join the selected network");
    return SetupResult::JoinFailed;
  }
  const int rssi = WiFi.RSSI();
  const bool online = fetchOrDiscover(submitted, data, context);
  const bool saved = preferences.putBytes(kConfigKey, &submitted, sizeof(submitted)) == sizeof(submitted);
  if (saved) {
    config = submitted;
    copySsid(data);
    data.wifiRssi = rssi;
    data.sampleFeedOnline = online;
    Serial1.println(online ? "Wi-Fi joined, sample feed found" : "Wi-Fi joined, sample feed not found");
  }
  stop();
  if (!saved) return SetupResult::SaveFailed;
  return online ? SetupResult::Connected : SetupResult::FeedMissing;
}

bool startSync() { return configured() && beginJoin(config, RadioState::Sync); }

bool syncActive() { return radio == RadioState::Sync; }

bool pollSync(Preferences &preferences, DashboardData &data, FetchContext context) {
  if (!syncActive()) return true;
  if (joinPending()) return false;
  if (WiFi.status() == WL_CONNECTED) {
    data.wifiRssi = WiFi.RSSI();
    char previousUrl[sizeof(config.sampleUrl)];
    strlcpy(previousUrl, config.sampleUrl, sizeof(previousUrl));
    data.sampleFeedOnline = fetchOrDiscover(config, data, context);
    if (strcmp(previousUrl, config.sampleUrl) != 0) preferences.putBytes(kConfigKey, &config, sizeof(config));
    Serial1.printf("Sample HTTP %s after %lu ms, RSSI %d dBm\n",
                   data.sampleFeedOnline ? "updated" : "unavailable; retained readings",
                   millis() - syncStarted, data.wifiRssi);
  } else {
    data.wifiRssi = 0;
    data.sampleFeedOnline = false;
    Serial1.println("Wi-Fi join timed out; retained readings");
  }
  stopSync();
  return true;
}

void stopSync() {
  if (syncActive()) stop();
}

void stop() {
  if (radio == RadioState::Scanning) WiFi.scanDelete();
  if (radio != RadioState::Off) WiFi.mode(WIFI_OFF);
  radio = RadioState::Off;
  submitted = {};
}
}
