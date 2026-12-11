// Shared declarations for the smart home firmware.
// main.cpp owns Wi-Fi and MQTT; each feature lives in its own file and
// exposes setup / loop / MQTT hooks with unique names.
#pragma once
#include <Arduino.h>

// ---------- MQTT helpers (main.cpp) ----------
void mqttPublish(const char* topic, const String& msg, bool retain = false);
void mqttPublish(const String& topic, const String& msg, bool retain = false);
void mqttSubscribe(const char* topic);

// ---------- E6 door / window alert (door.cpp) ----------
void doorSetup();
void doorLoop();
void doorOnConnect();                                       // subscribe + publish state
bool doorOnMessage(const String& topic, const String& msg); // true if handled

// ---------- M11 BLE presence (presence.cpp) ----------
void presenceSetup();
void presenceLoop();
void presenceOnConnect();
bool presenceOnMessage(const String& topic, const String& msg);
bool presenceIsHome();                                      // current scene

// ---------- M12 IR learn / replay (ir.cpp) ----------
void irSetup();
void irLoop();
void irOnConnect();
bool irOnMessage(const String& topic, const String& msg);
