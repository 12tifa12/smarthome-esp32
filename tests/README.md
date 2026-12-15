# Test sketches

Standalone sketches used to develop and test each feature on its own before
they were combined into the firmware in `src/`. PlatformIO does not build this
folder. To run one, temporarily move the files in `src/` out and copy the sketch
to `src/main.cpp`.

| File | Purpose |
| --- | --- |
| `e6.cpp` | E6 on its own: reed switch, buzzer, LED, MQTT state and open limit |
| `ble.cpp` | BLE scan that prints nearby device names and toggles relay 1 (wiring and phone check) |
| `m11 ble working.cpp` | M11 on its own: BLE scan, home/away scenes, relays, MQTT |
| `m12 ir testing.cpp` | IR receive + send loopback test using the BOOT button |
| `m12 mqtt done.cpp` | M12 on its own: learn / send / delete IR codes over MQTT |
