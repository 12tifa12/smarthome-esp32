#include <Arduino.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <IRutils.h>

const int IR_RECV_PIN = 17;
const int IR_SEND_PIN = 18;
const int BUTTON_PIN  = 0;     // the board's BOOT button

IRrecv irrecv(IR_RECV_PIN, 1024, 50, true);
IRsend irsend(IR_SEND_PIN);
decode_results results;

// Last learned code
bool haveCode = false;
decode_type_t codeType;
uint64_t codeValue;
uint16_t codeBits;
uint8_t codeState[kStateSizeMax];
uint16_t *rawBuf = nullptr;
uint16_t rawLen = 0;

void setup() {
  Serial.begin(115200);
  delay(1000);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  irsend.begin();
  irrecv.enableIRIn();
  Serial.println("1) Press a TV remote button to learn it");
  Serial.println("2) Press BOOT on the board to send it back");
}

void loop() {
  // Learn
  if (irrecv.decode(&results)) {
    codeType  = results.decode_type;
    codeValue = results.value;
    codeBits  = results.bits;
    if (hasACState(codeType)) memcpy(codeState, results.state, codeBits / 8);
    delete[] rawBuf;
    rawBuf = resultToRawArray(&results);
    rawLen = getCorrectedRawLength(&results);
    haveCode = true;
    Serial.println("Learned: " + resultToHumanReadableBasic(&results));
    irrecv.resume();
  }

  // Send
  if (digitalRead(BUTTON_PIN) == LOW) {
    if (!haveCode) {
      Serial.println("Nothing learned yet");
    } else {
      irrecv.disableIRIn();                       // don't learn our own signal
      if (codeType == decode_type_t::UNKNOWN)   irsend.sendRaw(rawBuf, rawLen, 38);
      else if (hasACState(codeType))            irsend.send(codeType, codeState, codeBits / 8);
      else                                      irsend.send(codeType, codeValue, codeBits);
      irrecv.enableIRIn();
      Serial.println("Sent " + typeToString(codeType));
    }
    while (digitalRead(BUTTON_PIN) == LOW) delay(10);   // wait for release
    delay(200);
  }
}