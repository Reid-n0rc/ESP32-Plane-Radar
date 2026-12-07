#include "services/wifi_networks.h"

#include <Arduino.h>
#include <Preferences.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "config.h"

namespace services::wifi_networks {

namespace {

constexpr char kPrefsNamespace[] = "wifinets";
constexpr char kPrefsListKey[] = "list";
/** Bump when Network changes layout; lists with another version are ignored. */
constexpr uint8_t kListVersion = 1;

/** NVS blob: header plus the first `count` networks. */
struct StoredList {
  uint8_t version;
  uint8_t count;
  Network networks[config::kMaxSavedNetworks];
};

StoredList s_list = {kListVersion, 0, {}};
bool s_has_stored_list = false;

size_t storedSize(size_t count) {
  return offsetof(StoredList, networks) + count * sizeof(Network);
}

bool persist() {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, false)) {
    Serial.println("Saved networks: NVS open failed");
    return false;
  }
  const size_t size = storedSize(s_list.count);
  const bool ok = prefs.putBytes(kPrefsListKey, &s_list, size) == size;
  prefs.end();
  if (!ok) {
    Serial.println("Saved networks: NVS write failed");
    return false;
  }
  s_has_stored_list = true;
  return true;
}

void moveToFront(size_t index) {
  std::rotate(s_list.networks, s_list.networks + index,
              s_list.networks + index + 1);
}

}  // namespace

void init() {
  s_list = {kListVersion, 0, {}};
  s_has_stored_list = false;

  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, true)) {
    return;  // namespace does not exist yet
  }
  const size_t size = prefs.isKey(kPrefsListKey)
                          ? prefs.getBytes(kPrefsListKey, &s_list, sizeof(s_list))
                          : 0;
  prefs.end();

  if (size < storedSize(0) || s_list.version != kListVersion ||
      s_list.count > config::kMaxSavedNetworks ||
      size != storedSize(s_list.count)) {
    s_list = {kListVersion, 0, {}};
    return;
  }
  s_has_stored_list = true;
}

bool hasStoredList() { return s_has_stored_list; }

size_t count() { return s_list.count; }

const Network& at(size_t index) { return s_list.networks[index]; }

int find(const char* ssid) {
  for (size_t i = 0; i < s_list.count; ++i) {
    if (strcmp(s_list.networks[i].ssid, ssid) == 0) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

bool validCredentials(const char* ssid, const char* password) {
  const size_t ssid_len = strlen(ssid);
  const size_t password_len = strlen(password);
  return ssid_len >= 1 && ssid_len <= kMaxSsidLen &&
         (password_len == 0 ||
          (password_len >= 8 && password_len <= kMaxPasswordLen));
}

bool save(const char* ssid, const char* password, double lat, double lon) {
  if (!validCredentials(ssid, password)) {
    return false;
  }
  // Copy first: ssid/password may point into the list that is about to shift.
  Network network = {};
  strncpy(network.ssid, ssid, kMaxSsidLen);
  strncpy(network.password, password, kMaxPasswordLen);
  network.lat = lat;
  network.lon = lon;

  const int existing = find(network.ssid);
  size_t slot = 0;
  if (existing >= 0) {
    slot = static_cast<size_t>(existing);
  } else if (s_list.count < config::kMaxSavedNetworks) {
    slot = s_list.count++;
  } else {
    slot = config::kMaxSavedNetworks - 1;
    Serial.printf("Saved networks full, dropping %s\n",
                  s_list.networks[slot].ssid);
  }
  s_list.networks[slot] = network;
  moveToFront(slot);
  Serial.printf("Saved network %s at %.6f, %.6f\n", network.ssid, lat, lon);
  return persist();
}

bool setLocation(const char* ssid, double lat, double lon) {
  const int index = find(ssid);
  if (index < 0) {
    return false;
  }
  Network& network = s_list.networks[index];
  if (network.lat == lat && network.lon == lon) {
    return true;
  }
  network.lat = lat;
  network.lon = lon;
  Serial.printf("Location for %s: %.6f, %.6f\n", network.ssid, lat, lon);
  return persist();
}

void markUsed(const char* ssid) {
  const int index = find(ssid);
  if (index <= 0) {
    return;  // unknown, or already at the front: no flash write needed
  }
  moveToFront(static_cast<size_t>(index));
  persist();
}

bool remove(const char* ssid) {
  const int index = find(ssid);
  if (index < 0) {
    return false;
  }
  std::copy(s_list.networks + index + 1, s_list.networks + s_list.count,
            s_list.networks + index);
  --s_list.count;
  s_list.networks[s_list.count] = {};
  return persist();
}

void clear() {
  if (s_has_stored_list && s_list.count == 0) {
    return;
  }
  // Store an empty list rather than removing the key, so hasStoredList() stays
  // true and old ESP-IDF credentials are not imported again.
  s_list = {kListVersion, 0, {}};
  persist();
}

void connectOrder(const int* rssi, size_t* order) {
  for (size_t i = 0; i < s_list.count; ++i) {
    order[i] = i;
  }
  // Ties (including every unseen network) fall back to most recently used.
  std::sort(order, order + s_list.count, [rssi](size_t a, size_t b) {
    return rssi[a] != rssi[b] ? rssi[a] > rssi[b] : a < b;
  });
}

}  // namespace services::wifi_networks
