// M11 - Bluetooth (BLE) presence detection
// Detects when a resident's phone is near (BLE advertising, e.g. nRF Connect
// "Complete Local Name") and switches the "home" and "away" scenes:
//   home: relay 1 ON (room light), relay 2 OFF, onboard RGB LED green
//   away: relay 1 OFF,             relay 2 ON (away / security light), RGB LED off
// A resident counts as away after AWAY_TIMEOUT_MS without being seen; that
// timeout is the hysteresis, so one missed scan never flips the scene.
//
// MQTT:
//   home/team/presence/state        home | away                 (retained)
//   home/team/presence/<resident>   home | away                 (retained)
//   home/team/presence/<resident>/rssi   signal strength in dBm, every 5 s while seen
//   home/team/presence/mode/set     auto | home | away  (manual override, e.g. for the demo)
//   home/team/presence/mode         current mode                (retained)

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <NimBLEDevice.h>
#include "secrets.h"   // WIFI_SSID, WIFI_PASS, MQTT_HOST

// ---------- Pins ----------
const int RELAY1_PIN = 15;   // room light (relay ON when pin is LOW)
const int RELAY2_PIN = 16;   // away light (relay ON when pin is LOW)
const int RGB_PIN    = 48;   // onboard RGB LED

// ---------- Residents ----------
// "match" is a part of the advertised Bluetooth name (case-sensitive).
struct Resident {
  const char* name;    // used in MQTT topics
  const char* match;   // substring of the phone's BLE name
};
Resident residents[] = {
  { "mostafa", "A72" },          // advertises as "Mostafa's A72"
  // { "omar", "Galaxy S21" },   // add more residents here
};
const int N_RES = sizeof(residents) / sizeof(residents[0]);

// ---------- Settings ----------
const int           RSSI_MIN_DBM    = -85;     // ignore weaker signals (other rooms)
const unsigned long AWAY_TIMEOUT_MS = 60000;   // not seen this long -> away
const unsigned long RSSI_REPORT_MS  = 5000;
const unsigned long MQTT_RETRY_MS   = 3000;

const char* T_STATE    = "home/team/presence/state";
const char* T_MODE     = "home/team/presence/mode";
const char* T_MODE_SET = "home/team/presence/mode/set";

// ---------- State ----------
volatile unsigned long lastSeen[8] = {0};   // written by the BLE scan task
volatile int lastRssi[8] = {0};
bool residentHome[8] = {false};

enum Mode { MODE_AUTO, MODE_HOME, MODE_AWAY };
Mode mode = MODE_AUTO;

int sceneHome = -1;          // -1 = not set yet, 0 = away, 1 = home
unsigned long lastRssiReport = 0;
unsigned long lastMqttTry = 0;

WiFiClient net;
PubSubClient mqtt(net);

// ---------- BLE ----------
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

void startBleScan() {
  NimBLEDevice::init("");
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(new ScanCallbacks(), true);  // report repeats too
  scan->setActiveScan(true);    // names are often in the scan response
  scan->setInterval(100);       // ms
  scan->setWindow(50);          // listen half the time, leaves radio time for Wi-Fi
  scan->setMaxResults(0);       // don't store results, callback only
  scan->start(0, nullptr, false);   // scan forever in the background
}

// ---------- Helpers ----------
const char* modeName(Mode m) {
  return m == MODE_HOME ? "home" : m == MODE_AWAY ? "away" : "auto";
}

void publish(const String& topic, const String& msg, bool retain) {
  if (mqtt.connected()) mqtt.publish(topic.c_str(), msg.c_str(), retain);
}

void applyScene(bool home) {
  if (sceneHome == (int)home) return;
  sceneHome = home;

  digitalWrite(RELAY1_PIN, home ? LOW : HIGH);   // room light on when home
  digitalWrite(RELAY2_PIN, home ? HIGH : LOW);   // away light on when away
  if (home) neopixelWrite(RGB_PIN, 0, 25, 0);    // green
  else      neopixelWrite(RGB_PIN, 0, 0, 0);     // off

  Serial.printf("[%lu ms] Scene: %s (mode %s)\n", millis(), home ? "HOME" : "AWAY", modeName(mode));
  publish(T_STATE, home ? "home" : "away", true);
}

void publishAll() {
  publish(T_STATE, sceneHome == 1 ? "home" : "away", true);
  publish(T_MODE, modeName(mode), true);
  for (int i = 0; i < N_RES; i++) {
    publish(String("home/team/presence/") + residents[i].name, residentHome[i] ? "home" : "away", true);
  }
}

// ---------- MQTT ----------
void onMessage(char* topic, byte* payload, unsigned int length) {
  String msg;
  for (unsigned int i = 0; i < length; i++) msg += (char)payload[i];
  msg.trim();
  msg.toLowerCase();

  if (String(topic) == T_MODE_SET) {
    if      (msg == "auto") mode = MODE_AUTO;
    else if (msg == "home") mode = MODE_HOME;
    else if (msg == "away") mode = MODE_AWAY;
    else { Serial.println("Ignored mode: " + msg + " (use auto/home/away)"); return; }
    Serial.printf("Mode set to %s\n", modeName(mode));
    publish(T_MODE, modeName(mode), true);
  }
}

void maintainMqtt() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (mqtt.connected()) { mqtt.loop(); return; }
  if (millis() - lastMqttTry < MQTT_RETRY_MS) return;
  lastMqttTry = millis();

  Serial.print("MQTT connecting... ");
  if (mqtt.connect("esp32-smarthome")) {
    Serial.println("OK");
    mqtt.subscribe(T_MODE_SET);
    Serial.println("Subscribed - ready");
    publishAll();
  } else {
    Serial.printf("failed (rc=%d), retrying\n", mqtt.state());
  }
}

// ---------- Main ----------
void setup() {
  Serial.begin(115200);
  digitalWrite(RELAY1_PIN, HIGH);   // relays off before the pins become outputs
  digitalWrite(RELAY2_PIN, HIGH);
  pinMode(RELAY1_PIN, OUTPUT);
  pinMode(RELAY2_PIN, OUTPUT);
  neopixelWrite(RGB_PIN, 0, 0, 0);
  delay(500);
  Serial.println("M11 starting");

  // Wi-Fi first. Note: no WiFi.setSleep(false) here - with Bluetooth on, the
  // ESP32 requires Wi-Fi modem sleep, so we raise the MQTT keep-alive instead.
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  mqtt.setServer(MQTT_HOST, 1883);
  mqtt.setCallback(onMessage);
  mqtt.setSocketTimeout(2);
  mqtt.setKeepAlive(30);

  startBleScan();
  applyScene(false);   // start in "away" until a resident is seen
}

void loop() {
  static bool wifiWasUp = false;
  bool wifiUp = (WiFi.status() == WL_CONNECTED);
  if (wifiUp != wifiWasUp) {
    wifiWasUp = wifiUp;
    if (wifiUp) Serial.printf("Wi-Fi OK, IP %s\n", WiFi.localIP().toString().c_str());
    else        Serial.println("Wi-Fi lost");
  }
  maintainMqtt();

  // Who is home?
  unsigned long now = millis();
  bool anyHome = false;
  for (int i = 0; i < N_RES; i++) {
    unsigned long seen = lastSeen[i];
    bool home = seen != 0 && now - seen < AWAY_TIMEOUT_MS;
    if (home != residentHome[i]) {
      residentHome[i] = home;
      Serial.printf("[%lu ms] %s is %s\n", now, residents[i].name, home ? "HOME" : "AWAY");
      publish(String("home/team/presence/") + residents[i].name, home ? "home" : "away", true);
    }
    anyHome |= home;
  }

  // Signal strength, useful for tuning RSSI_MIN_DBM in the demo room.
  if (now - lastRssiReport >= RSSI_REPORT_MS) {
    lastRssiReport = now;
    for (int i = 0; i < N_RES; i++) {
      if (residentHome[i]) {
        publish(String("home/team/presence/") + residents[i].name + "/rssi", String(lastRssi[i]), false);
      }
    }
  }

  // Scene: automatic unless overridden.
  bool home = (mode == MODE_HOME) || (mode == MODE_AUTO && anyHome);
  applyScene(home);
}
