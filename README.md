# ESP8266 Vibration Meter

WiFi-connected vibration monitor built on a LoLin NodeMCU V3 (ESP8266) and a piezo sensor. It burst-samples vibration, estimates the dominant frequency, and reports amplitude in standard units (g and mm/s) through a live web dashboard. Frequencies in the **22–36 Hz** target band are highlighted; readings outside that band are still shown.

## Features

- **Live web UI** with Chart.js graph (RMS acceleration in g)
- **Frequency detection** via Goertzel analysis (1 kHz sampling, 512-sample windows); scans 18–40 Hz, highlights 22–36 Hz target band
- **Out-of-band display** — frequency and velocity shown even outside the target band (marked with `*` in the UI)
- **Standard vibration units**: RMS and peak acceleration (g), velocity (mm/s)
- **JSON API** at `/data` for integration with other tools
- **Configurable threshold** and chart scaling from the browser
- **Fallback AP mode** (`ESP_Vib_Debug`) if WiFi connection fails

## Hardware

| Component | Notes |
|-----------|-------|
| LoLin NodeMCU V3 | ESP8266-based board |
| Piezo disc | Connected to **A0** |
| Protection circuit | Series resistor + voltage divider recommended (A0 accepts 0–1.0 V max) |
| AC coupling | Use a series capacitor so the sensor measures dynamic vibration, not DC drift |

### Wiring (typical)

```
Piezo ──[1MΩ]── A0
         │
        GND
```

Add a voltage divider if the piezo output can exceed 1 V. Bias the signal to roughly mid-scale (~0.5 V) with a resistor to the ADC reference if needed.

## Software Setup

### Requirements

- [Arduino IDE](https://www.arduino.cc/en/software) 1.8.x or 2.x, or [PlatformIO](https://platformio.org/)
- **ESP8266 board support** (Board Manager: `esp8266` by ESP8266 Community)
- Board: **NodeMCU 1.0 (ESP-12E Module)**

### Configuration

1. Open `vibrometer.ino` in the Arduino IDE.
2. Edit the WiFi credentials in the `wifiNetworks[]` array near the top of the file.
3. Calibrate `MV_PER_G` (millivolts per g at the A0 pin) against a known vibration source — see [Calibration](#calibration).
4. Upload to the board.
5. Open the Serial Monitor at **115200 baud** to see the assigned IP address.
6. Browse to `http://<device-ip>/` in a web browser.

## Web Interface

The dashboard shows:

| Reading | Description |
|---------|-------------|
| RMS (g) | Root-mean-square acceleration |
| Peak (g) | Maximum absolute acceleration in the sample window |
| Freq (Hz) | Dominant frequency from the scan range (18–40 Hz); values outside 22–36 Hz appear in orange with `*` |
| Vel (mm/s) | Velocity derived from RMS acceleration and detected frequency; also marked `*` when out of band |

The info bar shows `* = outside band` for the 22–36 Hz target range.

Controls:

- **Poll (ms)** — how often the browser fetches `/data` (default 300 ms)
- **Threshold (g)** — vibration alert level
- **Y-axis Max (g)** — chart scale

## API

### `GET /data`

Returns the latest analysis as JSON:

```json
{
  "value": 0.1234,
  "rms_g": 0.1234,
  "peak_g": 0.3500,
  "frequency_hz": 28.0,
  "velocity_mm_s": 1.42,
  "adc_rms": 12.5,
  "freq_valid": true
}
```

| Field | Description |
|-------|-------------|
| `rms_g` | RMS acceleration in g |
| `peak_g` | Peak acceleration in g |
| `frequency_hz` | Detected dominant frequency (Hz); `0` when signal is below noise floor |
| `velocity_mm_s` | RMS velocity in mm/s, computed from detected frequency |
| `freq_valid` | `true` when the detected peak falls in the 22–36 Hz target band |
| `adc_rms` | Raw RMS in ADC counts (for debugging) |
| `value` | Same as `rms_g` (legacy field for chart compatibility) |

Example with an out-of-band peak:

```json
{
  "value": 0.1234,
  "rms_g": 0.1234,
  "peak_g": 0.3500,
  "frequency_hz": 19.0,
  "velocity_mm_s": 2.10,
  "adc_rms": 12.5,
  "freq_valid": false
}
```

### `GET /whoami`

Returns the device IP address as plain text.

## Calibration

The piezo sensitivity depends on your specific sensor, mounting, and divider circuit. Adjust this constant in `vibrometer.ino`:

```cpp
const float MV_PER_G = 80.0f;  // millivolts per g at A0
```

**Suggested procedure:**

1. Mount the sensor firmly on a surface with known vibration.
2. Compare readings with a reference (calibrated accelerometer, or a phone accelerometer app on the same surface).
3. Adjust `MV_PER_G` until RMS and peak values match.
4. Re-test across the 22–36 Hz range you care about.

Without calibration, relative trends are still useful, but absolute g and mm/s values will not be accurate.

## Analysis Parameters

These defines at the top of `vibrometer.ino` can be tuned:

| Define | Default | Purpose |
|--------|---------|---------|
| `SAMPLE_RATE_HZ` | 1000 | ADC sample rate during burst capture |
| `SAMPLE_COUNT` | 512 | Samples per analysis window (~0.5 s) |
| `FREQ_REPORT_MIN` / `FREQ_REPORT_MAX` | 22 / 36 | Target band — sets `freq_valid` and UI highlighting |
| `FREQ_SCAN_MIN` / `FREQ_SCAN_MAX` | 18 / 40 | Range searched for the dominant peak |
| `MIN_RMS_ADC` | 3 | Noise floor — ignore readings below this RMS (ADC counts) |

Frequency resolution is approximately `SAMPLE_RATE_HZ / SAMPLE_COUNT` (~2 Hz at default settings).

## Serial Debug

At 115200 baud, each analysis cycle prints:

```
rms=0.123g peak=0.350g freq=28.0Hz vel=1.42mm/s valid=1
rms=0.120g peak=0.340g freq=19.0Hz vel=2.10mm/s valid=0
```

`valid=1` means the peak is in the 22–36 Hz target band; `valid=0` means a frequency was detected but is outside that band.

## License

MIT License — see [LICENSE](LICENSE).
