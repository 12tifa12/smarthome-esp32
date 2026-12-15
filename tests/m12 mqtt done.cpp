// M12 - IR remote appliance control
// IR receiver on GPIO 17, IR LED (via 2N2222A) on GPIO 18.
// Learns codes from a real remote under a name, stores them in flash (NVS),
// and replays them by name. Everything is controlled over MQTT.
//
// MQTT topics (send a code name as the payload):
//   home/team/ir/learn   -> wait up to 10 s for a remote button, store it under that name
//   home/team/ir/send    -> replay the code stored under that name
//   home/team/ir/delete  -> forget that code
// The board reports on:
//   home/team/ir/status  -> what just happened (learning / learned / timeout / sent / errors)
//   home/team/ir/codes   -> JSON list of stored names, retained (for the dashboard)
//
// Names: 1-15 characters, letters, digits and _, starting with a letter (e.g. tv_power).

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <Preferences.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <IRutils.h>
#include "secrets.h"   // WIFI_SSID, WIFI_PASS, MQTT_HOST

// ---------- Pins ----------
const int IR_RECV_PIN = 17;
const int IR_SEND_PIN = 18;

// ---------- MQTT topics ----------
const char* T_LEARN  = "home/team/ir/learn";
const char* T_SEND   = "home/team/ir/send";
const char* T_DELETE = "home/team/ir/delete";
const char* T_STATUS = "home/team/ir/status";
const char* T_CODES  = "home/team/ir/codes";

// ---------- Settings ----------
const unsigned long LEARN_TIMEOUT_MS = 10000;
const unsigned long MQTT_RETRY_MS    = 3000;
const uint16_t      CAPTURE_SIZE     = 1024;  // big buffer so long AC codes fit
// ms of silence that ends a code. 15 ms keeps NEC repeat signals (sent ~40 ms
// after a held button) out of the capture. Some AC remotes have ~40 ms gaps
// inside one code; if an AC code learns as UNKNOWN, try 50 here.
const uint8_t       CAPTURE_TIMEOUT  = 15;

// What we store for each learned code.
struct IrHeader {
  uint16_t type;                  // decode_type_t (protocol)
  uint16_t bits;                  // code length in bits
  uint64_t value;                 // code value (simple protocols like NEC)
  uint16_t rawLen;                // raw timing count (only for UNKNOWN protocols)
  uint8_t  state[kStateSizeMax];  // full state (AC protocols)
};

IRrecv irrecv(IR_RECV_PIN, CAPTURE_SIZE, CAPTURE_TIMEOUT, true);
IRsend irsend(IR_SEND_PIN);
decode_results results;

WiFiClient net;
PubSubClient mqtt(net);
Preferences hdrStore;   // namespace "irhdr": name -> IrHeader
Preferences rawStore;   // namespace "irraw": name -> raw timings (UNKNOWN only)
Preferences metaStore;  // namespace "irmeta": list of names

String names;                 // comma-separated list of stored names
bool learning = false;
String learnName;
unsigned long learnStart  = 0;
unsigned long lastMqttTry = 0;

// ---------- Helpers ----------
void status(const String& msg) {
  Serial.println("[IR] " + msg);
  if (mqtt.connected()) mqtt.publish(T_STATUS, msg.c_str());
}

bool validName(const String& n) {
  if (n.length() < 1 || n.length() > 15 || !isAlpha(n[0])) return false;
  for (unsigned int i = 0; i < n.length(); i++) {
    if (!isAlphaNumeric(n[i]) && n[i] != '_') return false;
  }
  return true;
}

bool hasName(const String& n) {
  return ("," + names + ",").indexOf("," + n + ",") >= 0;
}

void publishCodes() {
  String json = "[";
  int start = 0;
  while (start < (int)names.length()) {
    int comma = names.indexOf(',', start);
    if (comma < 0) comma = names.length();
    if (json.length() > 1) json += ",";
    json += "\"" + names.substring(start, comma) + "\"";
    start = comma + 1;
  }
  json += "]";
  Serial.println("[IR] Stored codes: " + json);
  if (mqtt.connected()) mqtt.publish(T_CODES, json.c_str(), true);
}

void saveNames() {
  metaStore.putString("names", names);
  publishCodes();
}

void addName(const String& n) {
  if (hasName(n)) return;
  names = names.length() ? names + "," + n : n;
  saveNames();
}

void removeName(const String& n) {
  String padded = "," + names + ",";
  padded.replace("," + n + ",", ",");
  names = padded.substring(1, padded.length() - 1);
  if (names == ",") names = "";
  saveNames();
}

// ---------- Learn / send / delete ----------
void startLearning(const String& n) {
  if (!validName(n)) { status("invalid name '" + n + "' (1-15 letters, digits, _)"); return; }
  learning   = true;
  learnName  = n;
  learnStart = millis();
  irrecv.resume();   // drop anything captured before
  status("learning " + n + " - press a remote button within 10 s");
}

void saveCode(const String& n, const decode_results& r) {
  IrHeader h = {};
  h.type  = (uint16_t)r.decode_type;
  h.bits  = r.bits;
  h.value = r.value;

  if (hasACState(r.decode_type)) {
    memcpy(h.state, r.state, min((uint16_t)(r.bits / 8), kStateSizeMax));
  }

  bool ok = true;
  if (r.decode_type == decode_type_t::UNKNOWN) {
    uint16_t* raw = resultToRawArray(&r);
    h.rawLen = getCorrectedRawLength(&r);
    size_t bytes = h.rawLen * sizeof(uint16_t);
    size_t written = rawStore.putBytes(n.c_str(), raw, bytes);
    Serial.printf("[IR] raw code: %u timings, %u bytes, %u written\n",
                  h.rawLen, (unsigned)bytes, (unsigned)written);
    ok = (bytes > 0) && (written == bytes);
    delete[] raw;
  } else {
    rawStore.remove(n.c_str());
  }
  ok = ok && hdrStore.putBytes(n.c_str(), &h, sizeof(h)) == sizeof(h);

  if (ok) {
    addName(n);
    status("learned " + n + " (" + typeToString(r.decode_type) + ")");
    Serial.println(resultToHumanReadableBasic(&r));
  } else {
    status("save failed for " + n + " (flash full?)");
  }
}

void sendCode(const String& n) {
  IrHeader h;
  if (!hasName(n) || hdrStore.getBytes(n.c_str(), &h, sizeof(h)) != sizeof(h)) {
    status("unknown code: " + n);
    return;
  }

  decode_type_t type = (decode_type_t)h.type;
  bool ok = false;

  irrecv.disableIRIn();   // don't capture our own transmission
  if (type == decode_type_t::UNKNOWN) {
    size_t bytes  = h.rawLen * sizeof(uint16_t);
    size_t stored = rawStore.getBytesLength(n.c_str());
    Serial.printf("[IR] raw send: expect %u bytes, stored %u bytes\n",
                  (unsigned)bytes, (unsigned)stored);
    if (bytes > 0 && stored == bytes) {
      uint16_t* raw = new uint16_t[h.rawLen];
      if (rawStore.getBytes(n.c_str(), raw, bytes) == bytes) {
        irsend.sendRaw(raw, h.rawLen, 38);   // 38 kHz carrier
        ok = true;
      }
      delete[] raw;
    }
  } else if (hasACState(type)) {
    ok = irsend.send(type, h.state, h.bits / 8);
  } else {
    ok = irsend.send(type, h.value, h.bits);
  }
  irrecv.enableIRIn();

  status(ok ? "sent " + n : "send failed: " + n);
}

void deleteCode(const String& n) {
  if (!hasName(n)) { status("unknown code: " + n); return; }
  hdrStore.remove(n.c_str());
  rawStore.remove(n.c_str());
  removeName(n);
  status("deleted " + n);
}

// ---------- MQTT ----------
void onMessage(char* topic, byte* payload, unsigned int length) {
  String msg;
  for (unsigned int i = 0; i < length; i++) msg += (char)payload[i];
  msg.trim();
  String t = topic;

  if      (t == T_LEARN)  startLearning(msg);
  else if (t == T_SEND)   sendCode(msg);
  else if (t == T_DELETE) deleteCode(msg);
}

void maintainMqtt() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (mqtt.connected()) { mqtt.loop(); return; }
  if (millis() - lastMqttTry < MQTT_RETRY_MS) return;
  lastMqttTry = millis();

  Serial.print("MQTT connecting... ");
  if (mqtt.connect("esp32-smarthome")) {
    Serial.println("OK");
    mqtt.subscribe(T_LEARN);
    mqtt.subscribe(T_SEND);
    mqtt.subscribe(T_DELETE);
    Serial.println("Subscribed - ready for learn/send/delete");
    publishCodes();
  } else {
    Serial.printf("failed (rc=%d), retrying\n", mqtt.state());
  }
}

// ---------- Main ----------
void setup() {
  Serial.begin(115200);
  delay(500);

  hdrStore.begin("irhdr", false);
  rawStore.begin("irraw", false);
  metaStore.begin("irmeta", false);
  names = metaStore.getString("names", "");

  irsend.begin();
  irrecv.enableIRIn();
  Serial.println("M12 starting");
  publishCodes();

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);   // keep Wi-Fi awake so MQTT pings aren't missed
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  mqtt.setServer(MQTT_HOST, 1883);
  mqtt.setCallback(onMessage);
  mqtt.setSocketTimeout(2);
  mqtt.setBufferSize(1024);   // room for the code list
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

  if (irrecv.decode(&results)) {
    if (learning) {
      bool repeat = results.repeat;                                            // NEC "button held" signal
      bool noise  = results.decode_type == decode_type_t::UNKNOWN && results.rawlen < 12;
      if (!repeat && !noise) {
        learning = false;
        saveCode(learnName, results);
      }
    } else {
      Serial.println("[IR] seen (not learning): " + typeToString(results.decode_type) +
                     " 0x" + uint64ToString(results.value, 16));
    }
    irrecv.resume();
  }

  if (learning && millis() - learnStart > LEARN_TIMEOUT_MS) {
    learning = false;
    status("timeout - nothing learned for " + learnName);
  }
}
