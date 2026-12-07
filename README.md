# ns-net

> A WiFi security research tool for the **ESP32-C3 SuperMini**.  
> Built for testing your own networks. Use responsibly and legally.

---

## Hardware

### ESP32-C3 SuperMini

```
         ┌─────────────┐
     GND │ ·         · │ 5V
      TX │ ·         · │ GND
      RX │ ·         · │ 3V3
       4 │ ·         · │ 10
       5 │ ·         · │ 9  ← SCL (OLED)
       6 │ ·         · │ 8  ← SDA (OLED)
       7 │ ·         · │ 7
   BTN_D │ 0 ·     · 2 │ BTN_U
         │   · USB ·   │
         └─────────────┘
                1 = SEL (middle button)
```

### Pin Layout

| GPIO | Function         | Notes                        |
|------|-----------------|------------------------------|
| 8    | SDA             | OLED I2C data                |
| 9    | SCL             | OLED I2C clock               |
| 0    | BTN DOWN        | Pull to GND, active low      |
| 1    | BTN SELECT      | Pull to GND, active low      |
| 2    | BTN UP          | Pull to GND, active low      |

### OLED Display
- **Model:** SSD1306 0.96" 128×64
- **Interface:** I2C
- **Address:** 0x3C
- **VCC:** 3.3V
- **GND:** GND

### Buttons
Wire each button between its GPIO pin and GND.  
Internal pull-ups are enabled in firmware — no resistors needed.

---

## Features

| Feature          | Description                                                                 |
|-----------------|-----------------------------------------------------------------------------|
| WiFi Scan        | Full AP scan — SSID, BSSID, RSSI, Channel                                  |
| Deauth Flood     | Floods every scanned AP with deauth packets simultaneously                  |
| Deauth AP        | Select one AP and deauth it continuously                                    |
| Deauth Client    | Sniff nearby clients, multi-select, deauth specific devices                 |
| Deauth Evade     | Advanced deauth — randomised SA, varied reason codes, burst jitter          |
| Rogue AP         | Open AP with captive portal (Google, TikTok, Router, Netflix, Microsoft, Yahoo) |
| Evil Twin        | Clone a nearby AP's SSID, serve portal, deauth original simultaneously      |
| Station Sniffer  | Captures probe requests and data frames to reveal nearby devices            |
| Beacon Spam      | Floods area with 30 funny SSIDs with random suffixes (e.g. `FBI Van-K7`)   |
| Packet Analyzer  | Real-time bar graph across channels 1–13, auto channel-hopping              |
| Guardian         | Monitors for deauth floods, beacon floods, probe floods — alerts on screen  |
| Handshake Capture| Deauths target to force re-auth, captures EAPOL 4-way handshake            |
| WPA Crack        | Runs PBKDF2-SHA1 wordlist against captured handshake on-device              |

---

## UI

The interface is a **perspective scroll wheel** — items grow as they reach centre:

```
     WiFi Scan          ← far, dim
   Deauth Flood         ← near
 > DEAUTH AP <          ← selected, inverted, arrows
   Deauth Client        ← near
     Deauth Evade       ← far, dim
```

Right side panel shows a face:
- `(" o ")` — idle, happy
- `(>o<)` — attacking / alert

### Navigation

| Button | Action                        |
|--------|-------------------------------|
| UP     | Scroll up / go back           |
| DOWN   | Scroll down                   |
| SELECT | Confirm / toggle attack       |

---

## Building & Flashing

### Requirements
- Arch Linux (or any Linux with ESP-IDF)
- ESP-IDF v6.x
- ESP32-C3 SuperMini

### Install ESP-IDF (once)
```bash
yay -S esp-idf
/opt/esp-idf/install.sh
```

### Add to shell (once)
```bash
echo 'source /opt/esp-idf/export.sh' >> ~/.bashrc
source ~/.bashrc
```

### Build & Flash
```bash
cd ~/Documents/Projects/net
idf.py set-target esp32c3
idf.py build flash -p /dev/ttyACM0
```

No monitor needed — ns-net runs standalone on battery.

---

## Notes

- WPA cracking on-device is limited to ~20 attempts/sec and a built-in wordlist.  
  For serious cracking, capture the handshake and run hashcat on your PC:
  ```
  hashcat -m 22000 handshake.hc22000 wordlist.txt
  ```
- Rogue AP / Evil Twin use DNS hijack to redirect all traffic to the portal.
- Captured credentials are shown live on the OLED and held in RAM (cleared on reboot).
- `esp_wifi_internal_tx()` is used for raw frame injection — requires promiscuous mode.

---

## Credits

- Inspired by **[Evil Mochi](https://github.com/evilmochi)** — UI concept and scroll wheel style.  
  Much love. 🍡
- Built with [ESP-IDF](https://github.com/espressif/esp-idf) by Espressif.

---

## License

For educational and authorized security research only.  
Do not use on networks you do not own or have explicit permission to test.
