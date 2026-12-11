// Smart home with ESP32-S3: E6 door alert, M11 BLE presence, M12 IR control.
// This file owns Wi-Fi and MQTT and hands messages to the feature modules.
//
// Board status: home/team/status  online | offline (retained, offline via MQTT last will)

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include "smarthome.h"
#include "secrets.h"   // WIFI_SSID, WIFI_PASS, MQTT_HOST

const char* T_STATUS = "home/team/status";
const unsigned long MQTT_RETRY_MS = 3000;

WiFiClient net;
PubSubClient mqtt(net);
unsigned long lastMqttTry = 0;

// ---------- MQTT helpers used by all modules ----------
void mqttPublish(const char* topic, const String& msg, bool retain) {
  if (mqtt.connected()) mqtt.publish(topic, msg.c_str(), retain);
}
void mqttPublish(const String& topic, const String& msg, bool retain) {
  mqttPublish(topic.c_str(), msg, retain);
}
void mqttSubscribe(const char* topic) {
  mqtt.subscribe(topic);
}

// Every incoming message is offered to each module in turn.
void onMessage(char* topic, byte* payload, unsigned int length) {
  String msg;
  for (unsigned int i = 0; i < length; i++) msg += (char)payload[i];
  msg.trim();
  String t = topic;

  if (doorOnMessage(t, msg)) return;
  if (presenceOnMessage(t, msg)) return;
  if (irOnMessage(t, msg)) return;
}

// Non-blocking: retries at most every MQTT_RETRY_MS, never stalls the features.
void maintainMqtt() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (mqtt.connected()) { mqtt.loop(); return; }
  if (millis() - lastMqttTry < MQTT_RETRY_MS) return;
  lastMqttTry = millis();

  Serial.print("MQTT connecting... ");
  // Last will: the broker publishes "offline" for us if we drop off.
  if (mqtt.connect("esp32-smarthome", T_STATUS, 0, true, "offline")) {
    Serial.println("OK");
    mqttPublish(T_STATUS, "online", true);
    doorOnConnect();
    presenceOnConnect();
    irOnConnect();
    Serial.println("Subscribed - all features ready");
  } else {
    Serial.printf("failed (rc=%d), retrying\n", mqtt.state());
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== Smart home starting ===");

  // Features first, so the alarm and relays work even without a network.
  doorSetup();
  irSetup();

  // No WiFi.setSleep(false): with Bluetooth running, the ESP32 requires
  // Wi-Fi modem sleep. The longer MQTT keep-alive covers for it.
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  mqtt.setServer(MQTT_HOST, 1883);
  mqtt.setCallback(onMessage);
  mqtt.setSocketTimeout(2);
  mqtt.setKeepAlive(30);
  mqtt.setBufferSize(1024);   // room for the IR code list

  presenceSetup();            // starts the background BLE scan
}

void loop() {
  static bool wifiWasUp = false;
  bool wifiUp = (WiFi.status() == WL_CONNECTED);
  if (wifiUp != wifiWasUp) {
    wifiWasUp = wifiUp;
    if (wifiUp) Serial.printf("Wi-Fi OK, IP %s\n", WiFi.localIP().toString().c_str());
    else        Serial.println("Wi-Fi lost - features keep running locally");
  }

  maintainMqtt();
  doorLoop();
  presenceLoop();
  irLoop();
}
