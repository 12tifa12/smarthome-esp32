// E6 - Door / window open alert
// Reed switch on GPIO 7, buzzer (via 2N2222A) on GPIO 5, red LED on GPIO 6.
// Sounds the buzzer and flashes the LED when the door stays open longer than
// the open limit. Reports state over MQTT; the limit can be changed over MQTT
// and is saved in flash (NVS), so it survives a reboot.
// The alarm works locally even when Wi-Fi or MQTT is down.

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <Preferences.h>
#include "secrets.h"   // WIFI_SSID, WIFI_PASS, MQTT_HOST

// ---------- Pins ----------
const int REED_PIN   = 7;   // reed switch to GND, internal pull-up: closed = LOW
const int BUZZER_PIN = 5;   // HIGH = buzzer on (through the transistor)
const int LED_PIN    = 6;   // HIGH = LED on

// ---------- MQTT topics ----------
const char* T_STATE     = "home/team/door/state";      // open / closed / alarm (retained)
const char* T_LIMIT     = "home/team/door/limit";      // current limit in seconds (retained)
const char* T_LIMIT_SET = "home/team/door/limit/set";  // send a number of seconds here

// ---------- Timing ----------
const unsigned long DEBOUNCE_MS      = 50;
const unsigned long SETTLE_MS        = 1000;  // report open/closed only once stable this long
const unsigned long MQTT_RETRY_MS    = 3000;
const unsigned long DEFAULT_LIMIT_MS = 30000;   // 30 s until first changed

WiFiClient net;
PubSubClient mqtt(net);
Preferences prefs;

enum DoorState { DOOR_CLOSED, DOOR_OPEN, DOOR_ALARM };
DoorState door = DOOR_CLOSED;

unsigned long openLimitMs = DEFAULT_LIMIT_MS;
bool lastRawOpen = false;        // last raw reading
bool stableOpen  = false;        // debounced reading
unsigned long rawChangedAt = 0;
unsigned long openedAt     = 0;
unsigned long alarmStart   = 0;
unsigned long lastMqttTry  = 0;
unsigned long stateChangedAt = 0;  // when the door state last changed
int publishedState = -1;           // last state sent over MQTT (-1 = none yet)

const char* stateName(DoorState s) {
  switch (s) {
    case DOOR_OPEN:  return "open";
    case DOOR_ALARM: return "alarm";
    default:         return "closed";
  }
}

void publishState() {
  if (mqtt.connected() && mqtt.publish(T_STATE, stateName(door), true)) {
    publishedState = door;
  }
}

// Sends the state only once it has settled, so a flapping door does not flood MQTT.
// An alarm is always reported at once.
void reportState() {
  if ((int)door == publishedState) return;
  if (door == DOOR_ALARM || millis() - stateChangedAt >= SETTLE_MS) publishState();
}

void publishLimit() {
  if (!mqtt.connected()) return;
  char buf[12];
  snprintf(buf, sizeof(buf), "%lu", openLimitMs / 1000);
  mqtt.publish(T_LIMIT, buf, true);
}

void setState(DoorState s) {
  if (s == door) return;
  door = s;
  stateChangedAt = millis();
  Serial.printf("[%lu ms] Door: %s\n", millis(), stateName(door));
}

// Called by PubSubClient when a message arrives on a subscribed topic.
void onMessage(char* topic, byte* payload, unsigned int length) {
  String msg;
  for (unsigned int i = 0; i < length; i++) msg += (char)payload[i];
  msg.trim();

  if (String(topic) == T_LIMIT_SET) {
    long seconds = msg.toInt();
    if (seconds >= 1 && seconds <= 3600) {
      openLimitMs = (unsigned long)seconds * 1000UL;
      size_t written = prefs.putULong("limitMs", openLimitMs);
      Serial.printf("Open limit set to %ld s (%s)\n", seconds,
                    written ? "saved to flash" : "SAVE FAILED");
      publishLimit();
    } else {
      Serial.println("Ignored invalid limit: '" + msg + "' (use 1-3600)");
    }
  }
}

// Non-blocking: tries to (re)connect at most every MQTT_RETRY_MS.
void maintainMqtt() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (mqtt.connected()) { mqtt.loop(); return; }
  if (millis() - lastMqttTry < MQTT_RETRY_MS) return;
  lastMqttTry = millis();

  Serial.print("MQTT connecting... ");
  if (mqtt.connect("esp32-smarthome")) {
    Serial.println("OK");
    mqtt.subscribe(T_LIMIT_SET);
    Serial.println("Subscribed - ready for limit changes");
    publishState();
    publishLimit();
  } else {
    Serial.printf("failed (rc=%d), retrying\n", mqtt.state());
  }
}

void updateDoor() {
  bool rawOpen = (digitalRead(REED_PIN) == HIGH);

  if (rawOpen != lastRawOpen) {          // reading changed: restart debounce timer
    lastRawOpen = rawOpen;
    rawChangedAt = millis();
  }

  // Accept the new reading only once it has been stable for DEBOUNCE_MS.
  if (rawOpen != stableOpen && millis() - rawChangedAt >= DEBOUNCE_MS) {
    stableOpen = rawOpen;
    if (stableOpen) {
      openedAt = millis();
      setState(DOOR_OPEN);
    } else {
      setState(DOOR_CLOSED);
    }
  }

  // Open for too long -> alarm.
  if (door == DOOR_OPEN && millis() - openedAt >= openLimitMs) {
    alarmStart = millis();
    setState(DOOR_ALARM);
  }
}

void updateOutputs() {
  if (door == DOOR_ALARM) {
    unsigned long t = (millis() - alarmStart) % 1000;   // 1 s cycle
    digitalWrite(BUZZER_PIN, t < 200 ? HIGH : LOW);     // 200 ms beep
    digitalWrite(LED_PIN,    t < 500 ? HIGH : LOW);     // LED flashes
  } else if (door == DOOR_OPEN) {
    digitalWrite(BUZZER_PIN, LOW);
    digitalWrite(LED_PIN, HIGH);                        // steady while open
  } else {
    digitalWrite(BUZZER_PIN, LOW);
    digitalWrite(LED_PIN, LOW);
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(REED_PIN, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(LED_PIN, LOW);

  if (!prefs.begin("e6", false)) Serial.println("WARNING: could not open flash storage");
  openLimitMs = prefs.getULong("limitMs", DEFAULT_LIMIT_MS);
  Serial.printf("E6 starting, open limit = %lu s\n", openLimitMs / 1000);

  // Start from the real door position.
  stableOpen = lastRawOpen = (digitalRead(REED_PIN) == HIGH);
  if (stableOpen) { openedAt = millis(); door = DOOR_OPEN; }
  Serial.printf("Door at boot: %s\n", stateName(door));

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);   // connects in the background

  mqtt.setServer(MQTT_HOST, 1883);
  mqtt.setCallback(onMessage);
  mqtt.setSocketTimeout(2);
}

void loop() {
  static bool wifiWasUp = false;
  bool wifiUp = (WiFi.status() == WL_CONNECTED);
  if (wifiUp != wifiWasUp) {
    wifiWasUp = wifiUp;
    if (wifiUp) Serial.printf("Wi-Fi OK, IP %s\n", WiFi.localIP().toString().c_str());
    else        Serial.println("Wi-Fi lost, alarm still works locally");
  }

  updateDoor();
  updateOutputs();
  maintainMqtt();
  reportState();
}
