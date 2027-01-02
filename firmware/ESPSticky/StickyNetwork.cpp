#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <algorithm>
#include <errno.h>
#include <esp_attr.h>
#include <esp_random.h>
#include <lwip/sockets.h>
#include <math.h>
#include <memory>
#include <new>
#include <stdlib.h>
#include "StickyNetwork.h"
#include "StickySnapshot.h"

namespace StickyNetwork {
namespace {
constexpr uint32_t kJoinTimeoutMs = 8500;
constexpr uint32_t kCachedJoinTimeoutMs = 2500;
constexpr int kMinimumCachedRssi = -75;
constexpr uint32_t kHttpTimeoutMs = 1500;
constexpr uint32_t kDiscoveryTimeoutMs = 700;
constexpr uint16_t kDiscoveryPort = 8766;
constexpr char kConfigKey[] = "sampleWifi";
constexpr char kDiscover[] = "ESPSTICKY1 DISCOVER";
constexpr char kFeedReply[] = "ESPSTICKY1 FEED ";
constexpr uint16_t kHaDiscoveryPort = 8767;
constexpr char kHaConfigKey[] = "haPairing";
constexpr char kHaPairPath[] = "/api/webhook/espsticky_pair_v1";
constexpr char kHaSnapshotPath[] = "/api/webhook/espsticky_snapshot_v1";
constexpr char kHaControlPath[] = "/api/webhook/espsticky_control_v1";
constexpr char kHaSettingsRevisionHeader[] = "X-Sticky-Settings-Revision";
constexpr char kHaBeepHeader[] = "X-Sticky-Beep";
constexpr size_t kHaSnapshotCapacity = 512 + kHomeRoomLimit * 46 + kHomeTileLimit * 68;
constexpr size_t kHaSolarHistoryCapacity = 96 + 3 * kSolarDaySlots * 8;

struct NetworkSettings {
  char ssid[33];
  char password[65];
  char sampleUrl[160];
};
NetworkSettings config{};
NetworkSettings submitted{};
struct HomeAssistantSettings {
  uint8_t ip[4];
  uint16_t port;
  char token[44];
};
HomeAssistantSettings homeAssistant{};
enum class RadioState { Off, Scanning, Setup, Sync, Pair, Control };
enum class JoinPath { Scan, Cached, Fallback };
enum class SyncResult { Ok, JoinFailed, FetchFailed };
RadioState radio = RadioState::Off;
uint32_t syncStarted = 0;
uint32_t joinAttemptStarted = 0;
JoinPath joinPath = JoinPath::Scan;

struct AccessPointHint {
  uint8_t bssid[6];
  uint8_t channel; // Zero means there is no usable hint.
};
RTC_DATA_ATTR AccessPointHint lastAccessPoint{};

struct SyncTiming {
  uint32_t cycle;
  uint32_t joinMs;
  int32_t fetchMs;
  uint32_t refreshMs;
  JoinPath path;
  SyncResult result;
  ScreenRefresh refresh;
  FetchContext context;
};
constexpr const char *kJoinPathNames[] = {"scan", "cached", "fallback"};
constexpr const char *kSyncResultNames[] = {"ok", "join_failed", "fetch_failed"};
constexpr const char *kRefreshNames[] = {"skipped", "partial", "full", "gray4", "failed"};
RTC_DATA_ATTR SyncTiming lastTiming{};
SyncTiming currentTiming{};
bool awaitingRefresh = false;

void formatTiming(const SyncTiming &timing, char (&record)[112]) {
  snprintf(record, sizeof(record), "1,%lu,%s,%s,%lu,%ld,%lu,%s,%s,%s",
           static_cast<unsigned long>(timing.cycle), kJoinPathNames[static_cast<int>(timing.path)],
           kSyncResultNames[static_cast<int>(timing.result)], static_cast<unsigned long>(timing.joinMs),
           static_cast<long>(timing.fetchMs), static_cast<unsigned long>(timing.refreshMs),
           kRefreshNames[static_cast<int>(timing.refresh)], timing.context.batteryPowered ? "battery" : "usb",
           timing.context.standbyTimer ? "timer" : "awake");
}

void finishNetworkTiming(SyncResult result, uint32_t joinMs, int32_t fetchMs, FetchContext context) {
  const uint32_t cycle = lastTiming.cycle + 1;
  currentTiming = {cycle ? cycle : 1, joinMs, fetchMs, 0, joinPath, result, ScreenRefresh::Skipped, context};
  awaitingRefresh = true;
}

bool privateAddress(const IPAddress &ip) {
  return ip[0] == 10 || (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) || (ip[0] == 192 && ip[1] == 168);
}

bool sameLan(const IPAddress &ip) {
  const uint32_t mask = static_cast<uint32_t>(WiFi.subnetMask());
  return privateAddress(ip) && mask && (static_cast<uint32_t>(ip) & mask) == (static_cast<uint32_t>(WiFi.localIP()) & mask);
}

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
  return privateAddress(ip);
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

bool startRequest(HTTPClient &request, WiFiClient &socket, const char *url) {
  request.setConnectTimeout(kHttpTimeoutMs);
  request.setTimeout(kHttpTimeoutMs);
  request.useHTTP10(true);
  return request.begin(socket, url);
}

bool readBody(HTTPClient &request, char *body, size_t capacity) {
  const int length = request.getSize();
  if (length <= 0 || length >= static_cast<int>(capacity)) return false;
  int received = 0;
  auto &stream = request.getStream();
  const uint32_t started = millis();
  while (received < length && millis() - started < kHttpTimeoutMs) {
    const int available = stream.available();
    if (available > 0) {
      received += stream.readBytes(body + received, min(available, length - received));
    } else if (!stream.connected()) break;
    else delay(5);
  }
  if (received != length || memchr(body, '\0', length)) return false;
  body[length] = '\0';
  return true;
}

void addBatteryHeader(HTTPClient &request, int batteryPercent) {
  if (batteryPercent >= 0 && batteryPercent <= 100) {
    request.addHeader("X-Sticky-Battery-Percent", String(batteryPercent));
  }
}

bool fetchSample(const char *url, DashboardData &data, FetchContext context) {
  WiFiClient socket;
  HTTPClient request;
  if (!startRequest(request, socket, url)) return false;
  addBatteryHeader(request, data.stickyBatterySoc);
  request.addHeader("X-Sticky-Power", context.batteryPowered ? "battery" : "usb");
  request.addHeader("X-Sticky-Wake", context.standbyTimer ? "timer" : "awake");
  if (lastTiming.cycle) {
    char record[112];
    formatTiming(lastTiming, record);
    request.addHeader("X-Sticky-Previous-Timing", record);
  }
  const int status = request.GET();
  char body[96];
  if (status != HTTP_CODE_OK || !readBody(request, body, sizeof(body))) {
    Serial1.printf("Sample HTTP response: status %d, length %d\n", status, request.getSize());
    return false;
  }
  return parseSample(body, data);
}

bool discoverService(uint16_t discoveryPort, const char *query, const char *prefix, IPAddress &ip, uint16_t &httpPort) {
  const int socketFd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (socketFd < 0) return false;
  const int broadcast = 1;
  if (setsockopt(socketFd, SOL_SOCKET, SO_BROADCAST, &broadcast, sizeof(broadcast)) != 0) {
    close(socketFd);
    return false;
  }

  sockaddr_in target{};
  target.sin_family = AF_INET;
  target.sin_port = htons(discoveryPort);
  target.sin_addr.s_addr = static_cast<uint32_t>(WiFi.broadcastIP());
  sendto(socketFd, query, strlen(query), 0, reinterpret_cast<sockaddr *>(&target), sizeof(target));
  target.sin_addr.s_addr = INADDR_BROADCAST;
  sendto(socketFd, query, strlen(query), 0, reinterpret_cast<sockaddr *>(&target), sizeof(target));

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
    if (ntohs(sender.sin_port) != discoveryPort || strncmp(reply, prefix, strlen(prefix)) != 0) continue;
    char *end = nullptr;
    const long port = strtol(reply + strlen(prefix), &end, 10);
    if (*end || port < 1 || port > 65535) continue;
    const IPAddress address(sender.sin_addr.s_addr);
    if (!sameLan(address)) continue;
    ip = address;
    httpPort = port;
    found = true;
    break;
  }
  close(socketFd);
  return found;
}

bool fetchOrDiscover(NetworkSettings &settings, DashboardData &data, FetchContext context) {
  if (settings.sampleUrl[0] && fetchSample(settings.sampleUrl, data, context)) return true;
  IPAddress ip;
  uint16_t port = 0;
  if (!discoverService(kDiscoveryPort, kDiscover, kFeedReply, ip, port)) return false;
  char discovered[sizeof(settings.sampleUrl)] = {};
  snprintf(discovered, sizeof(discovered), "http://%u.%u.%u.%u:%u/sample", ip[0], ip[1], ip[2], ip[3], port);
  if (strcmp(discovered, settings.sampleUrl) == 0 || !fetchSample(discovered, data, context)) return false;
  strlcpy(settings.sampleUrl, discovered, sizeof(settings.sampleUrl));
  return true;
}

void deviceId(char (&id)[13]) {
  snprintf(id, sizeof(id), "%012llx", static_cast<unsigned long long>(ESP.getEfuseMac() & 0xffffffffffffULL));
}

bool validToken(const char *token) {
  return strlen(token) == 43 && strspn(token, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") == 43;
}

void haUrl(char (&url)[80], const IPAddress &ip, uint16_t port, const char *path) {
  snprintf(url, sizeof(url), "http://%u.%u.%u.%u:%u%s", ip[0], ip[1], ip[2], ip[3], port, path);
}

bool startHomeAssistantRequest(HTTPClient &request, WiFiClient &socket, const char *path) {
  const IPAddress ip(homeAssistant.ip);
  if (!sameLan(ip)) return false;
  char url[80];
  haUrl(url, ip, homeAssistant.port, path);
  if (!startRequest(request, socket, url)) return false;
  char id[13];
  deviceId(id);
  request.addHeader("X-Sticky-Device", id);
  request.addHeader("X-Sticky-Token", homeAssistant.token);
  return true;
}

void addWifiTelemetry(HTTPClient &request, const NetworkSettings &network) {
  const int rssi = WiFi.RSSI();
  if (rssi >= -127 && rssi < 0) request.addHeader("X-Sticky-Wifi-Rssi", String(rssi));
  const IPAddress address = WiFi.localIP();
  if (static_cast<uint32_t>(address)) request.addHeader("X-Sticky-Ip-Address", address.toString());

  const size_t length = strnlen(network.ssid, sizeof(network.ssid));
  if (length == 0 || length == sizeof(network.ssid)) return;
  // Encode SSID bytes so spaces and non-ASCII characters survive the HTTP header.
  constexpr char digits[] = "0123456789abcdef";
  char ssidHex[2 * sizeof(network.ssid) - 1];
  for (size_t index = 0; index < length; ++index) {
    const auto byte = static_cast<uint8_t>(network.ssid[index]);
    ssidHex[2 * index] = digits[byte >> 4];
    ssidHex[2 * index + 1] = digits[byte & 0x0f];
  }
  ssidHex[2 * length] = '\0';
  request.addHeader("X-Sticky-Wifi-Ssid-Hex", ssidHex);
}

bool fetchHomeAssistant(DashboardData &data, const NetworkSettings &network, bool solarHistory = false) {
  WiFiClient socket;
  HTTPClient request;
  if (!startHomeAssistantRequest(request, socket, kHaSnapshotPath)) return false;
  addBatteryHeader(request, data.stickyBatterySoc);
  addWifiTelemetry(request, network);
  request.addHeader("Accept", "text/plain");
  request.addHeader("X-Sticky-Rooms", "1");
  request.addHeader("X-Sticky-Delta", "1");
  request.addHeader("X-Sticky-Categories", "1");
  request.addHeader("X-Sticky-Grid-Import-Today", "1");
  request.addHeader("X-Sticky-Power-Details", "1");
  request.addHeader("X-Sticky-Battery-ETA", "1");
  request.addHeader("X-Sticky-Battery-Target", "1");
  request.addHeader("X-Sticky-Weather-Range", "1");
  request.addHeader("X-Sticky-Commands", "1");
  if (solarHistory) request.addHeader("X-Sticky-Solar-History", "1");
  auto addIdentifier = [&](const char *header, uint64_t revision) {
    if (!revision) return;
    char text[17];
    snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(revision));
    request.addHeader(header, text);
  };
  addIdentifier("X-Sticky-Readings-Revision", data.haReadingsRevision);
  addIdentifier("X-Sticky-Rooms-Revision", data.haRoomsRevision);
  addIdentifier(kHaSettingsRevisionHeader, data.haSettingsRevision);
  addIdentifier("X-Sticky-Beep-Ack", data.haBeepAck);
  if (solarHistory) addIdentifier("X-Sticky-Solar-Revision", data.haSolarRevision);
  const char *headers[] = {kHaSettingsRevisionHeader, kHaBeepHeader};
  request.collectHeaders(headers, 2);
  const int status = request.GET();
  const uint64_t settingsRevision = parseHomeAssistantIdentifier(request.header(kHaSettingsRevisionHeader).c_str());
  if (status == HTTP_CODE_NO_CONTENT) {
    if (!data.haReadingsRevision || (settingsRevision && settingsRevision != data.haSettingsRevision)) return false;
  } else {
    const int length = request.getSize();
    const size_t capacity = kHaSnapshotCapacity + (solarHistory ? kHaSolarHistoryCapacity : 0) + 96;
    if (status != HTTP_CODE_OK || length <= 0 || static_cast<size_t>(length) >= capacity) {
      Serial1.printf("Home Assistant snapshot: HTTP %d\n", status);
      return false;
    }
    std::unique_ptr<char[]> body(new (std::nothrow) char[length + 1]);
    if (!body || !readBody(request, body.get(), length + 1)) return false;
    const bool changedSettings = settingsRevision && settingsRevision != data.haSettingsRevision;
    if (!parseHomeAssistantSnapshot(body.get(), data, solarHistory, settingsRevision)) return false;
    if (changedSettings) Serial1.println("Home Assistant settings updated");
  }
  const uint64_t beep = parseHomeAssistantIdentifier(request.header(kHaBeepHeader).c_str());
  data.haPendingBeep = beep != data.haBeepAck ? beep : 0;
  // Anchor the estimate at the successful fetch, including an unchanged (204) snapshot.
  data.batteryEstimateUtcMinute = data.batteryEtaMinutes >= 0 ? data.stickyUtcMinute : 0;
  return true;
}

HomeActionResult sendHomeControl(uint64_t id, HomeVerb verb) {
  WiFiClient socket;
  HTTPClient request;
  if (!startHomeAssistantRequest(request, socket, kHaControlPath)) return HomeActionResult::Offline;
  request.setTimeout(4000);
  request.addHeader("Content-Type", "text/plain");
  const char *command = verb == HomeVerb::TurnOn ? "on" : verb == HomeVerb::TurnOff ? "off" : "press";
  char payload[40];
  snprintf(payload, sizeof(payload), "%016llx %s %08lx%08lx", static_cast<unsigned long long>(id), command,
           static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()));
  // A lost response may follow a successful button press. Send only once per confirmation.
  const int status = request.POST(String(payload));
  Serial1.printf("Home Assistant control: HTTP %d\n", status);
  if (status == HTTP_CODE_NO_CONTENT) return HomeActionResult::Sent;
  if (status >= 400 && status < 500) return HomeActionResult::Rejected;
  return HomeActionResult::NoReply;
}

PairResult pairHomeAssistant(Preferences &preferences, DashboardData &data, const char *code) {
  if (strlen(code) != 6 || strspn(code, "0123456789") != 6) return PairResult::Rejected;
  HomeAssistantSettings candidate{};
  IPAddress ip;
  if (!discoverService(kHaDiscoveryPort, "ESPSTICKY HA?", "ESPSTICKY HA ", ip, candidate.port)) return PairResult::NotFound;
  for (size_t i = 0; i < sizeof(candidate.ip); ++i) candidate.ip[i] = ip[i];
  char url[80];
  haUrl(url, ip, candidate.port, kHaPairPath);
  char id[13];
  deviceId(id);
  char payload[53];
  uint32_t nonce[4];
  esp_fill_random(nonce, sizeof(nonce));
  snprintf(payload, sizeof(payload), "%s %s %08lx%08lx%08lx%08lx", code, id,
           static_cast<unsigned long>(nonce[0]), static_cast<unsigned long>(nonce[1]),
           static_cast<unsigned long>(nonce[2]), static_cast<unsigned long>(nonce[3]));
  for (int attempt = 0; attempt < 2; ++attempt) {
    WiFiClient socket;
    HTTPClient request;
    if (!startRequest(request, socket, url)) return PairResult::NotFound;
    request.addHeader("Content-Type", "text/plain");
    const int status = request.POST(String(payload));
    if (status > 0 && status != HTTP_CODE_OK) return PairResult::Rejected;
    if (status == HTTP_CODE_OK && readBody(request, candidate.token, sizeof(candidate.token))) break;
    candidate.token[0] = '\0';
  }
  if (!validToken(candidate.token)) return PairResult::Rejected;
  if (preferences.putBytes(kHaConfigKey, &candidate, sizeof(candidate)) != sizeof(candidate)) return PairResult::SaveFailed;
  homeAssistant = candidate;
  clearHomeAssistantReadings(data);
  data.sampleFeedOnline = fetchHomeAssistant(data, config);
  return PairResult::Paired;
}

bool turnOnStation() {
  WiFi.persistent(false);
  if (WiFi.mode(WIFI_STA)) return true;
  WiFi.mode(WIFI_OFF);
  return false;
}

bool beginJoinAttempt(const NetworkSettings &settings, bool useHint) {
  if (!turnOnStation()) return false;
  WiFi.setAutoReconnect(false);
  joinAttemptStarted = millis();
  const auto status = useHint ? WiFi.begin(settings.ssid, settings.password, lastAccessPoint.channel, lastAccessPoint.bssid)
                              : WiFi.begin(settings.ssid, settings.password);
  if (status == WL_CONNECT_FAILED) {
    WiFi.mode(WIFI_OFF);
    return false;
  }
  return true;
}

bool joinPending() {
  const auto status = WiFi.status();
  const uint32_t timeout = joinPath == JoinPath::Cached ? kCachedJoinTimeoutMs : kJoinTimeoutMs;
  return status != WL_CONNECTED && status != WL_CONNECT_FAILED && status != WL_NO_SSID_AVAIL &&
         millis() - joinAttemptStarted < timeout;
}

void rememberAccessPoint(int rssi) {
  lastAccessPoint.channel = 0;
  const int channel = WiFi.channel();
  if (rssi >= kMinimumCachedRssi && rssi < 0 && channel >= 1 && channel <= 14 && WiFi.BSSID(lastAccessPoint.bssid)) {
    lastAccessPoint.channel = channel;
  }
}

bool fallBackToScan() {
  lastAccessPoint.channel = 0;
  joinPath = JoinPath::Fallback;
  // Restart the station so the locked BSSID and an in-flight join cannot
  // carry over into the normal SSID search.
  WiFi.mode(WIFI_OFF);
  return beginJoinAttempt(config, false);
}

bool beginSavedJoin(RadioState operation) {
  if (!configured() || radio != RadioState::Off) return false;
  const bool useHint = lastAccessPoint.channel != 0;
  joinPath = useHint ? JoinPath::Cached : JoinPath::Scan;
  if (!beginJoinAttempt(config, useHint) && !(useHint && fallBackToScan())) return false;
  radio = operation;
  return true;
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
  if (preferences.getBytesLength(kHaConfigKey) == sizeof(homeAssistant) &&
      preferences.getBytes(kHaConfigKey, &homeAssistant, sizeof(homeAssistant)) == sizeof(homeAssistant)) {
    homeAssistant.token[sizeof(homeAssistant.token) - 1] = '\0';
    if (homeAssistant.port && privateAddress(IPAddress(homeAssistant.ip)) && validToken(homeAssistant.token)) {
      clearHomeAssistantReadings(data);
    }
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
  joinPath = JoinPath::Scan;
  if (!beginJoinAttempt(submitted, false)) return false;
  radio = RadioState::Setup;
  return true;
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
  const bool online = data.homeAssistant ? fetchHomeAssistant(data, submitted) : fetchOrDiscover(submitted, data, context);
  const bool saved = preferences.putBytes(kConfigKey, &submitted, sizeof(submitted)) == sizeof(submitted);
  if (saved) {
    config = submitted;
    rememberAccessPoint(rssi);
    copySsid(data);
    data.wifiRssi = rssi;
    data.sampleFeedOnline = online;
    Serial1.println("Wi-Fi settings saved");
  }
  stop();
  if (!saved) return SetupResult::SaveFailed;
  return online || data.homeAssistant ? SetupResult::Connected : SetupResult::FeedMissing;
}

bool startHomeAssistantPair() {
  stop();
  return beginSavedJoin(RadioState::Pair);
}

PairResult pollHomeAssistantPair(Preferences &preferences, DashboardData &data, const char *code) {
  if (radio != RadioState::Pair) return PairResult::JoinFailed;
  if (joinPending()) return PairResult::Waiting;
  if (WiFi.status() != WL_CONNECTED) {
    if (joinPath == JoinPath::Cached && fallBackToScan()) return PairResult::Waiting;
    stop();
    return PairResult::JoinFailed;
  }
  rememberAccessPoint(WiFi.RSSI());
  const auto result = pairHomeAssistant(preferences, data, code);
  if (result == PairResult::Paired) data.wifiRssi = WiFi.RSSI();
  stop();
  return result;
}

bool startHomeControl() {
  if (!validToken(homeAssistant.token)) return false;
  if (radio == RadioState::Sync) {
    radio = RadioState::Control;
    return true;
  }
  return beginSavedJoin(RadioState::Control);
}

HomeActionResult pollHomeControl(DashboardData &data, uint64_t id, HomeVerb verb) {
  if (radio != RadioState::Control) return HomeActionResult::Offline;
  if (joinPending()) return HomeActionResult::Sending;
  if (WiFi.status() != WL_CONNECTED) {
    if (joinPath == JoinPath::Cached && fallBackToScan()) return HomeActionResult::Sending;
    data.sampleFeedOnline = false;
    data.wifiRssi = 0;
    stop();
    return HomeActionResult::Offline;
  }
  data.wifiRssi = WiFi.RSSI();
  rememberAccessPoint(data.wifiRssi);
  const auto result = sendHomeControl(id, verb);
  data.sampleFeedOnline = fetchHomeAssistant(data, config);
  stop();
  return result;
}

bool startSync(DashboardData &data, FetchContext context) {
  if (!configured() || radio != RadioState::Off) return false;
  syncStarted = millis();
  if (!beginSavedJoin(RadioState::Sync)) {
    finishNetworkTiming(SyncResult::JoinFailed, millis() - syncStarted, -1, context);
    data.wifiRssi = 0;
    data.sampleFeedOnline = false;
    return false;
  }
  return true;
}

bool syncActive() { return radio == RadioState::Sync; }

bool pollSync(Preferences &preferences, DashboardData &data, FetchContext context) {
  if (!syncActive()) return true;
  if (joinPending()) return false;
  if (WiFi.status() == WL_CONNECTED) {
    const uint32_t joined = millis();
    data.wifiRssi = WiFi.RSSI();
    rememberAccessPoint(data.wifiRssi);
    char previousUrl[sizeof(config.sampleUrl)];
    strlcpy(previousUrl, config.sampleUrl, sizeof(previousUrl));
    data.sampleFeedOnline = data.homeAssistant ? fetchHomeAssistant(data, config, context.solarHistory)
                                             : fetchOrDiscover(config, data, context);
    finishNetworkTiming(data.sampleFeedOnline ? SyncResult::Ok : SyncResult::FetchFailed,
                        joined - syncStarted, millis() - joined, context);
    if (strcmp(previousUrl, config.sampleUrl) != 0) preferences.putBytes(kConfigKey, &config, sizeof(config));
    Serial1.printf("%s HTTP %s after %lu ms, RSSI %d dBm\n", data.homeAssistant ? "Home Assistant" : "Sample",
                   data.sampleFeedOnline ? "updated" : "unavailable; retained readings",
                   millis() - syncStarted, data.wifiRssi);
  } else {
    if (joinPath == JoinPath::Cached && fallBackToScan()) return false;
    finishNetworkTiming(SyncResult::JoinFailed, millis() - syncStarted, -1, context);
    data.wifiRssi = 0;
    data.sampleFeedOnline = false;
    Serial1.println("Wi-Fi join failed. Retained readings.");
  }
  stopSync();
  return true;
}

void stopSync() {
  if (syncActive()) stop();
}

void recordScreenRefresh(ScreenRefresh refresh, uint32_t durationMs) {
  if (!awaitingRefresh) return;
  currentTiming.refresh = refresh;
  currentTiming.refreshMs = durationMs;
  lastTiming = currentTiming;
  awaitingRefresh = false;
  char record[112];
  formatTiming(lastTiming, record);
  Serial1.printf("Sync timing v1 (cycle,path,result,join_ms,fetch_ms,refresh_ms,refresh,power,wake): %s\n", record + 2);
}

void stop() {
  if (radio == RadioState::Scanning) WiFi.scanDelete();
  if (radio != RadioState::Off) WiFi.mode(WIFI_OFF);
  radio = RadioState::Off;
  submitted = {};
}
}
