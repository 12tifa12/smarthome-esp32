#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>

#include "secrets.h"

WiFiClient net;
PubSubClient mqtt(net);
unsigned long lastSend = 0;

void connectWiFi() {
  Serial.print("Connecting to Wi-Fi");
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.print("\nWi-Fi OK, my IP: ");
  Serial.println(WiFi.localIP());
}

void connectMQTT() {
  while (!mqtt.connected()) {
    Serial.print("Connecting to MQTT... ");
    if (mqtt.connect("esp32-smarthome")) Serial.println("OK");
    else { Serial.printf("failed (rc=%d), retry in 2 s\n", mqtt.state()); delay(2000); }
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  connectWiFi();
  mqtt.setServer(MQTT_HOST, 1883);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) connectWiFi();
  if (!mqtt.connected()) connectMQTT();
  mqtt.loop();

  if (millis() - lastSend > 5000) {
    lastSend = millis();
    mqtt.publish("home/team/status", "hello");
    Serial.println("sent hello");
    neopixelWrite(48, 0, 40, 0);  delay(100);  neopixelWrite(48, 0, 0, 0);  // flash green
  }
}