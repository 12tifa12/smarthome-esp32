// E6 - Door / window open alert
// Reed switch on GPIO 7, buzzer (via 2N2222A) on GPIO 5, red LED on GPIO 6.
// Alarm when the door stays open longer than the open limit, or - integration
// with M11 - at once when the door opens while nobody is home (intrusion).
//
// MQTT:
//   home/team/door/state        open | closed | alarm   (retained, sent once settled for 1 s)
//   home/team/door/alarm        reason of the last alarm: too_long | intrusion
//   home/team/door/limit        current open limit in seconds (retained)
//   home/team/door/limit/set    send a number of seconds (1-3600), saved in flash

#include <Preferences.h>
#include "smarthome.h"

static const int REED_PIN   = 7;   // reed switch to GND, internal pull-up: closed = LOW
static const int BUZZER_PIN = 5;
static const int LED_PIN    = 6;

static const char* T_STATE     = "home/team/door/state";
static const char* T_ALARM     = "home/team/door/alarm";
static const char* T_LIMIT     = "home/team/door/limit";
static const char* T_LIMIT_SET = "home/team/door/limit/set";

static const unsigned long DEBOUNCE_MS      = 50;
static const unsigned long SETTLE_MS        = 1000;
static const unsigned long DEFAULT_LIMIT_MS = 30000;

enum DoorState { DOOR_CLOSED, DOOR_OPEN, DOOR_ALARM };
static DoorState door = DOOR_CLOSED;

static Preferences prefs;
static unsigned long openLimitMs = DEFAULT_LIMIT_MS;
static bool lastRawOpen = false, stableOpen = false;
static unsigned long rawChangedAt = 0, openedAt = 0, alarmStart = 0, stateChangedAt = 0;
static int publishedState = -1;

static const char* stateName(DoorState s) {
  return s == DOOR_OPEN ? "open" : s == DOOR_ALARM ? "alarm" : "closed";
}

static void publishState() {
  mqttPublish(T_STATE, stateName(door), true);
  publishedState = door;
}

static void publishLimit() {
  mqttPublish(T_LIMIT, String(openLimitMs / 1000), true);
}

static void setState(DoorState s) {
  if (s == door) return;
  door = s;
  stateChangedAt = millis();
  Serial.printf("[door] %s\n", stateName(door));
}

static void raiseAlarm(const char* reason) {
  alarmStart = millis();
  setState(DOOR_ALARM);
  Serial.printf("[door] ALARM: %s\n", reason);
  mqttPublish(T_ALARM, reason, false);
}

void doorSetup() {
  pinMode(REED_PIN, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(LED_PIN, LOW);

  prefs.begin("e6", false);
  openLimitMs = prefs.getULong("limitMs", DEFAULT_LIMIT_MS);

  stableOpen = lastRawOpen = (digitalRead(REED_PIN) == HIGH);
  if (stableOpen) { openedAt = millis(); door = DOOR_OPEN; }
  Serial.printf("[door] limit %lu s, door %s\n", openLimitMs / 1000, stateName(door));
}

void doorOnConnect() {
  mqttSubscribe(T_LIMIT_SET);
  publishState();
  publishLimit();
}

bool doorOnMessage(const String& topic, const String& msg) {
  if (topic != T_LIMIT_SET) return false;
  long seconds = msg.toInt();
  if (seconds >= 1 && seconds <= 3600) {
    openLimitMs = (unsigned long)seconds * 1000UL;
    prefs.putULong("limitMs", openLimitMs);
    Serial.printf("[door] limit set to %ld s\n", seconds);
    publishLimit();
  } else {
    Serial.println("[door] ignored invalid limit: " + msg);
  }
  return true;
}

void doorLoop() {
  unsigned long now = millis();

  // Debounced reed switch.
  bool rawOpen = (digitalRead(REED_PIN) == HIGH);
  if (rawOpen != lastRawOpen) { lastRawOpen = rawOpen; rawChangedAt = now; }
  if (rawOpen != stableOpen && now - rawChangedAt >= DEBOUNCE_MS) {
    stableOpen = rawOpen;
    if (stableOpen) { openedAt = now; setState(DOOR_OPEN); }
    else            { setState(DOOR_CLOSED); }
  }

  // Alarm conditions.
  if (door == DOOR_OPEN) {
    if (!presenceIsHome())                 raiseAlarm("intrusion");   // nobody home
    else if (now - openedAt >= openLimitMs) raiseAlarm("too_long");
  }

  // Outputs.
  if (door == DOOR_ALARM) {
    unsigned long t = (now - alarmStart) % 1000;
    digitalWrite(BUZZER_PIN, t < 200 ? HIGH : LOW);
    digitalWrite(LED_PIN,    t < 500 ? HIGH : LOW);
  } else {
    digitalWrite(BUZZER_PIN, LOW);
    digitalWrite(LED_PIN, door == DOOR_OPEN ? HIGH : LOW);
  }

  // Report once settled (alarm at once), so a flapping door doesn't flood MQTT.
  if ((int)door != publishedState &&
      (door == DOOR_ALARM || now - stateChangedAt >= SETTLE_MS)) {
    publishState();
  }
}
