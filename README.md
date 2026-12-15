# Smart Home with ESP32-S3

A smart home prototype built on an ESP32-S3 for the Embedded Systems course project (Berlin, Winter 2026).
It implements three features on one board, controlled and monitored through MQTT and a Node-RED dashboard.

| Feature | ID | What it does |
| --- | --- | --- |
| Door / window open alert | **E6** | Sounds a buzzer and flashes a red LED when a door stays open longer than a set time |
| Bluetooth (BLE) presence detection | **M11** | Detects when a resident's phone is home and switches "home" and "away" scenes (relays, status LED) |
| IR remote appliance control | **M12** | Learns codes from a real TV/AC remote and replays them from the dashboard |

**Integration:** if the door opens while nobody is home (presence scene "away"), the alarm goes off immediately as an *intrusion*, instead of waiting for the open-time limit.

**Team:**
- Mostafa Mohamed Osama
- Yahia Farahat
- Aly Ahmed Abdelrahman
- Omar Mohamed Abdelmohsen

---

## Hardware

| Part | Qty | Used by |
| --- | --- | --- |
| ESP32-S3 dev board (N16R8, two USB-C ports) | 1 | all |
| 830-point breadboards | 2 | all |
| 5 V 2 A adapter + barrel-to-screw-terminal adapter | 1 | 5 V rail (buzzer, relay coils, IR LED, relay LED) |
| Reed switch + magnet | 1 | E6 |
| Active buzzer | 1 | E6 |
| Red LED | 1 | E6 |
| 2N2222A NPN transistor | 2 | E6 buzzer driver, M12 IR LED driver |
| 2-channel 5 V relay module (optocoupled) | 1 | M11 |
| LED (room light, switched by relay 1) | 1 | M11 |
| IR receiver module (VS1838B type, KY-022 style) | 1 | M12 |
| 940 nm IR LED | 1 | M12 |
| Resistors: 4 × 330 Ω, 1 × 33 Ω | 5 | see wiring |
| Kit IR remote (NEC) | 1 | M12 testing |
| Jumper wires (M-M, M-F) | many | all |

### Pin map

| GPIO | Connected to | Feature | Wiring |
| --- | --- | --- | --- |
| 7 | Reed switch | E6 | Other side to GND; internal pull-up (closed = LOW) |
| 5 | Buzzer driver | E6 | GPIO → 330 Ω → 2N2222A base; buzzer + to 5 V, − to collector; emitter to GND |
| 6 | Red LED | E6 | GPIO → 330 Ω → LED → GND |
| 15 | Relay IN1 (room light) | M11 | Active LOW |
| 16 | Relay IN2 (away light) | M11 | Active LOW |
| 48 | Onboard RGB LED | M11 | Built in; green = home |
| 17 | IR receiver OUT | M12 | Module + to 3.3 V, − to GND |
| 18 | IR LED driver | M12 | GPIO → 330 Ω → 2N2222A base; 5 V → 33 Ω → IR LED → collector; emitter to GND |

GPIO 4 is not used (bad solder joint on our board).

### Wiring diagram

- Interactive diagram (Wokwi): https://wokwi.com/projects/483493136052852737
- Screenshot: [`docs/wiring.png`](docs/wiring.png); source: [`docs/wokwi_diagram.json`](docs/wokwi_diagram.json)
- Transistor driver stages (Q1 buzzer, Q2 IR LED): [`docs/driver_stages.png`](docs/driver_stages.png)

Wokwi has no NPN transistor, reed switch or IR LED part. The diagram therefore uses a slide switch for the reed switch and a purple LED for the IR LED, and it leaves out the two 2N2222A stages. Those stages are drawn separately in `driver_stages.png`.

![Wiring diagram](docs/wiring.png)

### Power

- The ESP32 is powered over USB-C (laptop or phone charger), port labelled **COM**.
- A separate 5 V 2 A adapter feeds the breadboard's red/blue rails for the buzzer, relay coils, IR LED and relay-switched LED.
- The adapter's ground and the ESP32's GND are connected (common ground). The adapter's +5 V is **not** connected to the ESP32's 5V pin.

### Relay module

- Jumper cap between **RY-VCC** and **VCC** removed (opto isolation).
- **RY-VCC** → 5 V rail, the GND beside it → GND rail. The middle VCC pin on that header stays unconnected.
- On the control header: **VCC** → ESP32 3.3 V, **GND** → GND, **IN1** → GPIO 15, **IN2** → GPIO 16.
- Room light: 5 V rail → relay 1 **COM**; relay 1 **NO** → 330 Ω → LED → GND.

---

## Software

### Firmware layout

```
include/
  smarthome.h          shared declarations
  secrets.example.h    template for secrets.h
  secrets.h            Wi-Fi + MQTT settings (not in Git, see below)
src/
  main.cpp             Wi-Fi, MQTT connection, message routing
  door.cpp             E6 door / window alert
  presence.cpp         M11 BLE presence detection
  ir.cpp               M12 IR learn / replay
tests/                 standalone test sketches (not built, see tests/README.md)
  e6.cpp               E6 on its own
  ble.cpp              BLE scan + relay toggle check
  m11 ble working.cpp  M11 on its own
  m12 ir testing.cpp   IR receive + send loopback test
  m12 mqtt done.cpp    M12 on its own (learn / send / delete over MQTT)
docs/                  wiring diagram, screenshots and photos of the working system
  wiring.png                         wiring diagram (Wokwi screenshot)
  wokwi_diagram.json                 Wokwi diagram source
  driver_stages.png                  2N2222A driver stages (buzzer, IR LED)
  dashboard.png                      Node-RED dashboard
  flow.png                           Node-RED flow
  mqtt.png                           MQTT messages during an alarm sequence
  serial monitor start.png           firmware start-up output
  serial monitor start fullscreen.png
  hardware top down.jpeg             the wired breadboard
flows.json             Node-RED dashboard
platformio.ini
```

Each feature runs non-blocking (`millis()` timers, no `delay()`), so all three work in parallel.
Features keep working locally when Wi-Fi or MQTT is down (e.g. the door alarm still sounds).
Settings and learned IR codes are stored in flash (NVS) and survive a reboot.

### Build and flash

1. Install **VS Code** and the **PlatformIO IDE** extension.
   On Windows, if your user name contains a space, set the user environment variable
   `PLATFORMIO_CORE_DIR` to a path without spaces (e.g. `D:\.platformio`) before the first build.
2. Create `include/secrets.h` (copy `include/secrets.example.h`):
   ```cpp
   #pragma once
   #define WIFI_SSID "your-2.4GHz-network"
   #define WIFI_PASS "your-password"
   #define MQTT_HOST "192.168.x.x"   // IPv4 of the computer running Mosquitto
   ```
3. Set your board's COM port in `platformio.ini` (`upload_port`, `monitor_port`).
4. **Upload** (→) and open the **Serial Monitor** (🔌).

`platformio.ini` uses `espressif32@^6` (Arduino core 2.x), because the IR library has problems with core 3.x. Libraries:
`knolleary/PubSubClient`, `h2zero/NimBLE-Arduino@^1.4.3`, `crankyoldgit/IRremoteESP8266`.

### MQTT broker (Mosquitto)

`mosquitto.conf` must allow network clients:
```
listener 1883 0.0.0.0
allow_anonymous true
```
Start it (stop the Windows Mosquitto service first if it is running, `net stop mosquitto`):
```
mosquitto -c mosquitto.conf -v
```
Allow TCP port 1883 through the firewall (admin prompt, once):
```
netsh advfirewall firewall add rule name="Mosquitto 1883" dir=in action=allow protocol=TCP localport=1883
```
Watch all traffic: `mosquitto_sub -h localhost -t "home/#" -v`

### Dashboard (Node-RED)

1. `npm install -g node-red`, then run `node-red`.
2. Open http://127.0.0.1:1880 → menu → **Manage palette** → install `node-red-dashboard`.
3. Menu → **Import** → `flows.json` → **Deploy**.
4. Dashboard: http://127.0.0.1:1880/ui

### Presence setup (M11)

On the resident's phone, install **nRF Connect for Mobile**, open **Advertiser**, add a packet with
the record **Complete Local Name**, and switch it on. Add the phone to `residents[]` in `src/presence.cpp`
with a part of its Bluetooth name (e.g. `{ "mostafa", "A72" }`).

---

## MQTT topics

| Topic | Direction | Payload |
| --- | --- | --- |
| `home/team/status` | board → | `online` / `offline` (retained, offline via last will) |
| `home/team/door/state` | board → | `open` / `closed` / `alarm` (retained) |
| `home/team/door/alarm` | board → | `too_long` / `intrusion` |
| `home/team/door/limit` | board → | open limit in seconds (retained) |
| `home/team/door/limit/set` | → board | seconds, 1–3600 |
| `home/team/presence/state` | board → | `home` / `away` (retained) |
| `home/team/presence/<resident>` | board → | `home` / `away` (retained) |
| `home/team/presence/<resident>/rssi` | board → | signal strength in dBm, every 5 s |
| `home/team/presence/mode` | board → | `auto` / `home` / `away` (retained) |
| `home/team/presence/mode/set` | → board | `auto` / `home` / `away` |
| `home/team/ir/learn` | → board | code name, then press a remote button within 10 s |
| `home/team/ir/send` | → board | code name |
| `home/team/ir/delete` | → board | code name |
| `home/team/ir/status` | board → | `learning …` / `learned …` / `sent …` / `timeout …` / errors |
| `home/team/ir/codes` | board → | JSON list of stored names (retained) |

Code names: 1–15 characters, letters, digits and `_`, starting with a letter.

---

## Behaviour

**E6:** door closed → all off. Door open → red LED on. Open longer than the limit (default 30 s, set from the dashboard) →
buzzer beeps every second and LED flashes. Closing the door stops the alarm at once. The reed switch is debounced (50 ms)
and state reports wait until the door has been settled for 1 s, so a flapping door does not flood MQTT.

**M11:** a resident counts as home while their phone has been seen within the last 60 s with a signal above −85 dBm.
Home scene: relay 1 (room light) on, relay 2 off, onboard LED green. Away scene: relay 1 off, relay 2 (away light) on,
onboard LED off. The 60 s timeout is the hysteresis that prevents flickering at the edge of range. The scene can be
forced from the dashboard (manual override).

**M12:** learned codes are stored with their protocol (e.g. NEC); unknown protocols are stored as raw timings and
replayed at 38 kHz. The receiver is muted while sending so the board does not learn its own transmission.
The IR receiver uses a 15 ms capture timeout, so NEC repeat signals are not merged into the code.

---

## Tests

| Feature | Test | Result |
| --- | --- | --- |
| E6 | Door open shorter than the limit → no alarm | ✅ |
| E6 | Door open longer than the limit → alarm | ✅ |
| E6 | Door closed during alarm → stops at once | ✅ |
| E6 | Limit changed over MQTT survives reboot | ✅ |
| E6 | Fast open/close does not flood MQTT | ✅ |
| M11 | Phone arrives → home scene within ~10 s | ✅ |
| M11 | Phone leaves (advertiser off) → away after ~60 s | ✅ |
| M11 | Phone at the edge of range (−84 dBm) → no flickering | ✅ |
| M11 | Manual override home/away/auto | ✅ |
| M12 | Learn kit-remote codes (NEC) by name | ✅ |
| M12 | Replay by name; codes survive reboot | ✅ |
| M12 | Learn timeout, delete code | ✅ |
| Integration | Door opened while away → immediate intrusion alarm | ✅ |
| Integration | All features together + dashboard | ✅ |

---

## Troubleshooting

| Symptom | Cause / fix |
| --- | --- |
| Serial shows nothing | Using the COM port needs `ARDUINO_USB_CDC_ON_BOOT=0`; reopen the monitor and press RST |
| No `Wi-Fi OK` | Network must be 2.4 GHz WPA2; check `WIFI_SSID` / `WIFI_PASS` |
| `MQTT … failed (rc=-2)` | `MQTT_HOST` must match the computer's current IPv4 (`ipconfig`); firewall rule for port 1883 |
| `mosquitto_sub` sees nothing from the board | A second broker (Windows service) is running on localhost: `net stop mosquitto` |
| IR codes learn as `UNKNOWN` | Capture timeout too long; use 15 ms (`CAPTURE_TIMEOUT` in `ir.cpp`) |
| Build error `CreateProcess: No such file or directory` | PlatformIO tools in a path with spaces; set `PLATFORMIO_CORE_DIR` |
