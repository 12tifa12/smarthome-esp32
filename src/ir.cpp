// M12 - IR remote appliance control
// IR receiver on GPIO 17, IR LED (via 2N2222A, 33 ohm) on GPIO 18.
// Learns codes from a real remote under a name, stores them in flash, and
// replays them by name.
//
// MQTT (payload = code name, 1-15 letters/digits/_, starting with a letter):
//   home/team/ir/learn    wait up to 10 s for a remote button, store it
//   home/team/ir/send     replay the stored code
//   home/team/ir/delete   forget the code
//   home/team/ir/status   what just happened
//   home/team/ir/codes    JSON list of stored names (retained)

#include <Preferences.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <IRutils.h>
#include "smarthome.h"

static const int IR_RECV_PIN = 17;
static const int IR_SEND_PIN = 18;

static const char* T_LEARN  = "home/team/ir/learn";
static const char* T_SEND   = "home/team/ir/send";
static const char* T_DELETE = "home/team/ir/delete";
static const char* T_STATUS = "home/team/ir/status";
static const char* T_CODES  = "home/team/ir/codes";

static const unsigned long LEARN_TIMEOUT_MS = 10000;
static const uint16_t CAPTURE_SIZE    = 1024;
// 15 ms keeps NEC repeat signals out of the capture. If an AC remote's code
// learns as UNKNOWN, try 50 here.
static const uint8_t  CAPTURE_TIMEOUT = 15;

struct IrHeader {
  uint16_t type;
  uint16_t bits;
  uint64_t value;
  uint16_t rawLen;
  uint8_t  state[kStateSizeMax];
};

static IRrecv irrecv(IR_RECV_PIN, CAPTURE_SIZE, CAPTURE_TIMEOUT, true);
static IRsend irsend(IR_SEND_PIN);
static decode_results results;

static Preferences hdrStore, rawStore, metaStore;
static String names;
static bool learning = false;
static String learnName;
static unsigned long learnStart = 0;

static void status(const String& msg) {
  Serial.println("[ir] " + msg);
  mqttPublish(T_STATUS, msg);
}

static bool validName(const String& n) {
  if (n.length() < 1 || n.length() > 15 || !isAlpha(n[0])) return false;
  for (unsigned int i = 0; i < n.length(); i++) {
    if (!isAlphaNumeric(n[i]) && n[i] != '_') return false;
  }
  return true;
}

static bool hasName(const String& n) {
  return ("," + names + ",").indexOf("," + n + ",") >= 0;
}

static void publishCodes() {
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
  Serial.println("[ir] stored codes: " + json);
  mqttPublish(T_CODES, json, true);
}

static void saveNames() {
  metaStore.putString("names", names);
  publishCodes();
}

static void startLearning(const String& n) {
  if (!validName(n)) { status("invalid name '" + n + "' (1-15 letters, digits, _)"); return; }
  learning = true;
  learnName = n;
  learnStart = millis();
  irrecv.resume();
  status("learning " + n + " - press a remote button within 10 s");
}

static void saveCode(const String& n, const decode_results& r) {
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
    ok = bytes > 0 && rawStore.putBytes(n.c_str(), raw, bytes) == bytes;
    delete[] raw;
  } else {
    rawStore.remove(n.c_str());
  }
  ok = ok && hdrStore.putBytes(n.c_str(), &h, sizeof(h)) == sizeof(h);

  if (ok) {
    if (!hasName(n)) { names = names.length() ? names + "," + n : n; saveNames(); }
    status("learned " + n + " (" + typeToString(r.decode_type) + ")");
  } else {
    status("save failed for " + n + " (flash full?)");
  }
}

static void sendCode(const String& n) {
  IrHeader h;
  if (!hasName(n) || hdrStore.getBytes(n.c_str(), &h, sizeof(h)) != sizeof(h)) {
    status("unknown code: " + n);
    return;
  }
  decode_type_t type = (decode_type_t)h.type;
  bool ok = false;

  irrecv.disableIRIn();   // don't capture our own transmission
  if (type == decode_type_t::UNKNOWN) {
    size_t bytes = h.rawLen * sizeof(uint16_t);
    if (bytes > 0 && rawStore.getBytesLength(n.c_str()) == bytes) {
      uint16_t* raw = new uint16_t[h.rawLen];
      if (rawStore.getBytes(n.c_str(), raw, bytes) == bytes) {
        irsend.sendRaw(raw, h.rawLen, 38);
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

static void deleteCode(const String& n) {
  if (!hasName(n)) { status("unknown code: " + n); return; }
  hdrStore.remove(n.c_str());
  rawStore.remove(n.c_str());
  String padded = "," + names + ",";
  padded.replace("," + n + ",", ",");
  names = padded.substring(1, padded.length() - 1);
  if (names == ",") names = "";
  saveNames();
  status("deleted " + n);
}

void irSetup() {
  hdrStore.begin("irhdr", false);
  rawStore.begin("irraw", false);
  metaStore.begin("irmeta", false);
  names = metaStore.getString("names", "");
  irsend.begin();
  irrecv.enableIRIn();
  Serial.println("[ir] ready, codes: " + (names.length() ? names : String("(none)")));
}

void irOnConnect() {
  mqttSubscribe(T_LEARN);
  mqttSubscribe(T_SEND);
  mqttSubscribe(T_DELETE);
  publishCodes();
}

bool irOnMessage(const String& topic, const String& msg) {
  if      (topic == T_LEARN)  startLearning(msg);
  else if (topic == T_SEND)   sendCode(msg);
  else if (topic == T_DELETE) deleteCode(msg);
  else return false;
  return true;
}

void irLoop() {
  if (irrecv.decode(&results)) {
    if (learning) {
      bool repeat = results.repeat;
      bool noise  = results.decode_type == decode_type_t::UNKNOWN && results.rawlen < 12;
      if (!repeat && !noise) {
        learning = false;
        saveCode(learnName, results);
      }
    }
    irrecv.resume();
  }
  if (learning && millis() - learnStart > LEARN_TIMEOUT_MS) {
    learning = false;
    status("timeout - nothing learned for " + learnName);
  }
}
