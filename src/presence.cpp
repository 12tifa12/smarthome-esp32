// M11 - Bluetooth (BLE) presence detection
// Detects residents' phones by their advertised BLE name and switches scenes:
//   home: relay 1 ON (room light), relay 2 OFF, onboard RGB LED green
//   away: relay 1 OFF,             relay 2 ON (away light), RGB LED off
// A resident is away after AWAY_TIMEOUT_MS without being seen (hysteresis).
//
// MQTT:
//   home/team/presence/state             home | away   (retained)
//   home/team/presence/<resident>        home | away   (retained)
//   home/team/presence/<resident>/rssi   dBm, every 5 s while seen
//   home/team/presence/mode/set          auto | home | away  (manual override)
//   home/team/presence/mode              current mode  (retained)

#include <NimBLEDevice.h>
#include "smarthome.h"

static const int RELAY1_PIN = 15;   // relays switch ON when the pin is LOW
static const int RELAY2_PIN = 16;
static const int RGB_PIN    = 48;

struct Resident {
  const char* name;    // used in MQTT topics
  const char* match;   // part of the phone's BLE name
};
static Resident residents[] = {
  { "mostafa", "A72" },          // advertises as "Mostafa's A72"
  // { "omar", "Galaxy S21" },   // add more residents here
};
static const int N_RES = sizeof(residents) / sizeof(residents[0]);

static const int           RSSI_MIN_DBM    = -85;
static const unsigned long AWAY_TIMEOUT_MS = 60000;
static const unsigned long RSSI_REPORT_MS  = 5000;

static const char* T_STATE    = "home/team/presence/state";
static const char* T_MODE     = "home/team/presence/mode";
static const char* T_MODE_SET = "home/team/presence/mode/set";

static volatile unsigned long lastSeen[8] = {0};   // written by the BLE scan task
static volatile int lastRssi[8] = {0};
static bool residentHome[8] = {false};

enum Mode { MODE_AUTO, MODE_HOME, MODE_AWAY };
static Mode mode = MODE_AUTO;
static int sceneHome = -1;
static unsigned long lastRssiReport = 0;

class ScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice* d) override {
    if (!d->haveName()) return;
    int rssi = d->getRSSI();
    if (rssi < RSSI_MIN_DBM) return;
    std::string n = d->getName();
    for (int i = 0; i < N_RES; i++) {
      if (n.find(residents[i].match) != std::string::npos) {
        lastSeen[i] = millis();
        lastRssi[i] = rssi;
      }
    }
  }
};

static const char* modeName(Mode m) {
  return m == MODE_HOME ? "home" : m == MODE_AWAY ? "away" : "auto";
}

static void applyScene(bool home) {
  if (sceneHome == (int)home) return;
  sceneHome = home;
  digitalWrite(RELAY1_PIN, home ? LOW : HIGH);
  digitalWrite(RELAY2_PIN, home ? HIGH : LOW);
  neopixelWrite(RGB_PIN, 0, home ? 25 : 0, 0);
  Serial.printf("[presence] scene %s (mode %s)\n", home ? "HOME" : "AWAY", modeName(mode));
  mqttPublish(T_STATE, home ? "home" : "away", true);
}

bool presenceIsHome() {
  return sceneHome == 1;
}

void presenceSetup() {
  digitalWrite(RELAY1_PIN, HIGH);   // off before the pins become outputs
  digitalWrite(RELAY2_PIN, HIGH);
  pinMode(RELAY1_PIN, OUTPUT);
  pinMode(RELAY2_PIN, OUTPUT);
  neopixelWrite(RGB_PIN, 0, 0, 0);

  NimBLEDevice::init("");
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(new ScanCallbacks(), true);
  scan->setActiveScan(true);
  scan->setInterval(100);
  scan->setWindow(50);          // leaves radio time for Wi-Fi
  scan->setMaxResults(0);
  scan->start(0, nullptr, false);

  applyScene(false);            // away until a resident is seen
}

void presenceOnConnect() {
  mqttSubscribe(T_MODE_SET);
  mqttPublish(T_STATE, sceneHome == 1 ? "home" : "away", true);
  mqttPublish(T_MODE, modeName(mode), true);
  for (int i = 0; i < N_RES; i++) {
    mqttPublish(String("home/team/presence/") + residents[i].name, residentHome[i] ? "home" : "away", true);
  }
}

bool presenceOnMessage(const String& topic, const String& msg) {
  if (topic != T_MODE_SET) return false;
  String m = msg;
  m.toLowerCase();
  if      (m == "auto") mode = MODE_AUTO;
  else if (m == "home") mode = MODE_HOME;
  else if (m == "away") mode = MODE_AWAY;
  else { Serial.println("[presence] ignored mode: " + msg); return true; }
  Serial.printf("[presence] mode %s\n", modeName(mode));
  mqttPublish(T_MODE, modeName(mode), true);
  return true;
}

void presenceLoop() {
  unsigned long now = millis();
  bool anyHome = false;

  for (int i = 0; i < N_RES; i++) {
    unsigned long seen = lastSeen[i];
    bool home = seen != 0 && now - seen < AWAY_TIMEOUT_MS;
    if (home != residentHome[i]) {
      residentHome[i] = home;
      Serial.printf("[presence] %s is %s\n", residents[i].name, home ? "HOME" : "AWAY");
      mqttPublish(String("home/team/presence/") + residents[i].name, home ? "home" : "away", true);
    }
    anyHome |= home;
  }

  if (now - lastRssiReport >= RSSI_REPORT_MS) {
    lastRssiReport = now;
    for (int i = 0; i < N_RES; i++) {
      if (residentHome[i]) {
        mqttPublish(String("home/team/presence/") + residents[i].name + "/rssi", String(lastRssi[i]));
      }
    }
  }

  applyScene((mode == MODE_HOME) || (mode == MODE_AUTO && anyHome));
}
