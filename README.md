# ESP32C3FreqCounter2

Another Reciprocal Frequency Counter for ESP32-C3

A high-precision, wide-range frequency counter library for the **ESP32-C3** capable of measuring square-wave signals continuously from **1 Hz up to 40 MHz** without external counter ICs.

Because the ESP32-C3 lacks a dedicated hardware Pulse Counter (`PCNT`) peripheral, this library combines **GP-SPI2 Slave + Circular GDMA** with a **40 MHz (25 ns resolution) free-running GPTimer** to achieve low-CPU-overhead reciprocal frequency measurements across the entire spectrum.

*(Note: Named `ESP32C3FreqCounter2` to coexist cleanly alongside the SPI-Master-based `ESP32C3FreqCounter` library siliconvalley4066/FreqCountESP32C3.)*

---

## Features

* **Wide Frequency Range:** **1 Hz to 40 MHz** with seamless automatic mode switching.
* **High Resolution & Stability:** Uses a 40 MHz APB-derived hardware timer (`25 ns` tick resolution) for pure reciprocal calculations, achieving a baseline resolution of **0.025 ppm** (`±1 Hz` at 40 MHz).
* **3-Point Median Filter Spike Rejection:** Automatically filters out isolated single-cycle ISR latency spikes (while auto-resetting immediately on >0.1% frequency steps) for rock-solid readings without sacrificing response speed.
* **Auto-Reference Calibration & NVS Storage:** Automatically detects 21 standard reference frequencies (1 Hz to 40 MHz) within **±100 ppm**, calculates the crystal offset multiplier, and permanently stores it in non-volatile flash memory (`Preferences` under namespace `freq_cnt2`).
* **Zero Pulse Drop at High Frequencies:** Uses a circular GDMA descriptor ring (`8 × 512 bytes`) with `LEVEL3` IRAM interrupts so serial prints and I2C OLED updates do not drop pulses.
* **Standalone Test Signal Generator (`ESP32C3TestGenerator2`):** Helper class capable of generating 1 Hz to 40 MHz square waves using `esp_timer` and `LEDC` for self-testing.
* **OLED & Pushbutton Examples Included:** Ready-to-use examples featuring GPIO 10 pushbutton calibration and an SSD1306 (128×64 I2C) auto-ranging display.

---

## Hardware Architecture

The library automatically switches between two measurement engines depending on the input signal frequency:

| Frequency Range | Mode Label | Hardware Engine | How It Works |
| :--- | :--- | :--- | :--- |
| **5 kHz – 40 MHz** | `[DMA]` | **GP-SPI2 Slave + Circular GDMA** | `CS` is held low internally via the GPIO matrix. Incoming pulses drive `SCLK`, shifting 1 bit per pulse into a continuous circular DMA ring (`512 bytes = 4,096 pulses` per block). On block completion after the gate interval, a `25 ns` GPTimer timestamp is latched for exact reciprocal frequency calculation (`Pulses / Elapsed Time`). |
| **1 Hz – 4,999 Hz** | `[LOW]` | **GPIO Edge Interrupt (IRAM)** | When pulse rate drops below 5 kHz, a rising-edge ISR latches the `25 ns` GPTimer counter directly on every edge, providing 6-decimal-place precision down to 1 Hz. Automatically detaches and returns to `[DMA]` mode if pulse intervals drop below `150 us` (~6.67 kHz). |
| **No Signal** | `[---]` | **Timeout Monitor** | Reports `0.0 Hz` (`No Signal`) if no valid edges are detected for 2.5 seconds. |

> **Measurement Accuracy & 3-Point Median Spike Rejection:**  
> Based on the 40 MHz (`25 ns` tick) hardware timer, the baseline measurement resolution is **0.025 ppm** (`±1 Hz` at 40 MHz). Because the timer count is latched inside a software Interrupt Service Routine (ISR), occasional critical sections from USB-CDC serial transfers or I2C OLED updates can delay raw timestamp capture by a few microseconds (causing isolated raw spikes of **±200 Hz at 20 MHz** or up to **±400 Hz at 40 MHz**). To eliminate these transient jumps while preserving real pulse counts, `update()` applies a **3-point median filter** that automatically resets whenever the input frequency shifts by more than **0.1% (1,000 ppm)**.

---

## Wiring

### Default Pinout (Examples)

| Function | ESP32-C3 GPIO | Connection / Notes |
| :--- | :--- | :--- |
| **Pulse Input (`SCLK`)** | **GPIO 6** | Connect to your target signal (`3.3V` logic max). Configurable in `begin()`. |
| **Test Signal Output** | **GPIO 5** | Optional. Jumper **GPIO 5 ↔ GPIO 6** to run self-tests. |
| **Calibration Button** | **GPIO 10** | Optional. Connect a tactile push switch between **GPIO 10 and GND** (`INPUT_PULLUP`). |
| **OLED SDA** | **GPIO 8** | Optional (used in `OledCounter.ino`). |
| **OLED SCL** | **GPIO 9** | Optional (used in `OledCounter.ino`). |
| **Power / Ground** | **3.3V / GND** | Common ground with signal source, button, and OLED. |

> **Warning:** ESP32-C3 GPIO pins are **3.3V tolerant only**. Use a level shifter, voltage divider, or Schmitt-trigger buffer (e.g., 74HC14) when measuring 5V signals or analog sine waves.

---

## Auto-Reference Calibration Procedure

Both `BasicCounter.ino` and `OledCounter.ino` support one-touch pushbutton and serial calibration against any of the **21 supported standard reference frequencies** (within **±100 ppm**):

* **Supported Reference Frequencies:**  
  `40 MHz`, `30 MHz`, `25 MHz`, `24 MHz`, `20 MHz`, `16 MHz`, `12 MHz`, `10 MHz`, `8 MHz`, `6 MHz`, `5 MHz`, `4 MHz`, `3 MHz`, `2 MHz`, `1 MHz`, `100 kHz`, `10 kHz`, `1 kHz`, `100 Hz`, `10 Hz`, `1 Hz`

1. Apply an accurate reference signal (e.g., **10.000000 MHz** from an OCXO or GPSDO) to **GPIO 6** and wait 1–2 seconds for the reading to stabilize.
2. **To Auto-Calibrate:**
   * **Button:** Press and hold the button on **GPIO 10** for **1.5 seconds** (until released).
   * **Serial Monitor:** Send `cal`.
   * The library automatically identifies the matching standard frequency within **±100 ppm**, computes `factor = referenceHz / rawFrequency`, and saves it to NVS (`freq_cnt2` namespace). This factor is automatically reloaded on every reboot.
3. **To Reset Calibration:**
   * **Button:** Press and hold the button on **GPIO 10** for **5.0 seconds**.
   * **Serial Monitor:** Send `calreset`.
   * Resets the multiplier back to `1.00000000` (`0.00 ppm`) and updates NVS.

---

## Installation

1. Copy the `ESP32C3FreqCounter2` folder into your Arduino `libraries` directory:
   * **Windows:** `Documents\Arduino\libraries\ESP32C3FreqCounter2`
   * **macOS / Linux:** `~/Arduino/libraries/ESP32C3FreqCounter2`
2. Ensure the folder structure matches:
   ```text
   ESP32C3FreqCounter2/
   ├── keywords.txt
   ├── library.properties
   ├── README.md
   ├── src/
   │   ├── ESP32C3FreqCounter2.h
   │   ├── ESP32C3FreqCounter2.cpp
   │   ├── ESP32C3TestGenerator2.h
   │   └── ESP32C3TestGenerator2.cpp
   └── examples/
       ├── BasicCounter/
       │   └── BasicCounter.ino
       └── OledCounter/
           └── OledCounter.ino
   ```
3. Restart the Arduino IDE.
4. *(Optional)* For `OledCounter.ino`, install **Adafruit SSD1306** and **Adafruit GFX Library** via the Arduino Library Manager.

---

## API Reference

### `ESP32C3FreqCounter2`

#### Core Measurement
* `bool begin(int inputPin = 6, uint32_t gateTimeMs = 1000)`  
  Initializes GP-SPI2 Slave, circular GDMA, the 40 MHz GPTimer, and loads any saved calibration factor from NVS. Returns `true` on success.
* `bool update()`  
  Polls the counter state. Call this frequently inside `loop()`. Returns `true` when a new frequency measurement is ready.
* `double getFrequency() const`  
  Returns the calibrated frequency in Hertz (`Hz`).
* `double getRawFrequency() const`  
  Returns the uncalibrated raw frequency in Hertz (`Hz`) before applying the calibration factor.
* `double getPeriodSec() const`  
  Returns the calibrated signal period (`1.0 / frequency`) in seconds (`s`). Returns `0.0` if no signal is present.
* `Mode getMode() const`  
  Returns the current operating mode (`MODE_NO_SIGNAL`, `MODE_DMA_HIGH_FREQ`, or `MODE_RECIPROCAL_LOW`).
* `const char* getModeString() const`  
  Returns a formatted status label: `"[DMA]"`, `"[LOW]"`, or `"[---]"`.
* `bool hasSignal() const`  
  Returns `true` if an active signal is currently being measured.
* `void resetMeasurement()`  
  Clears internal edge counters and timestamps (useful immediately after changing an external signal source).

#### Calibration & NVS Storage
* `bool calibrateAuto(double* matchedRefHz = nullptr, double tolerancePpm = 100.0, bool saveToNvs = true)`  
  Matches the currently measured raw frequency against the 21 built-in standard reference frequencies within `tolerancePpm` (default `±100.0 ppm`). If matched, calculates the calibration multiplier, optionally writes the matched reference frequency to `matchedRefHz`, and saves the factor to NVS. Returns `false` if no signal is present or no reference matches within tolerance.
* `bool calibrate(double referenceFreqHz = 10000000.0, bool saveToNvs = true)`  
  Calculates the calibration multiplier using the currently measured raw frequency against a specific `referenceFreqHz` and optionally saves it to NVS. Returns `false` if no signal is present or if the offset exceeds `±5000 ppm`.
* `bool setCalibrationFactor(double factor, bool saveToNvs = true)`  
  Manually sets the calibration multiplier (`0.995` to `1.005`) and optionally persists it to NVS.
* `void resetCalibration(bool saveToNvs = true)`  
  Resets the calibration multiplier to `1.0` and optionally updates NVS.
* `double getCalibrationFactor() const`  
  Returns the active calibration multiplier (default `1.0`).
* `double getCalibrationPpm() const`  
  Returns the active calibration offset in parts-per-million (`(factor - 1.0) * 1e6`).

### `ESP32C3TestGenerator2`

* `void begin(uint8_t gpioPin = 5)`  
  Assigns the output GPIO pin for the square-wave test generator.
* `bool setFrequency(uint32_t freqHz)`  
  Outputs a square wave from `1` to `40000000` Hz (`40 MHz`). Uses `esp_timer` below 3 Hz and `LEDC` (with 80 MHz `APB_CLK` above 10 Hz) up to 40 MHz.
* `void stop()`  
  Stops the test signal and detaches the pin.
* `uint32_t getFrequency() const`  
  Returns the currently set test frequency in Hz.
* `bool isRunning() const`  
  Returns `true` if the generator is active.

---

## Quick Start Example

```cpp
#include <ESP32C3FreqCounter2.h>
#include <ESP32C3TestGenerator2.h>

ESP32C3FreqCounter2 counter;
ESP32C3TestGenerator2 testGen;

void setup() {
  Serial.begin(115200);

  // Generate a 20 MHz test signal on GPIO 5 (jumper GPIO 5 to GPIO 6)
  testGen.begin(5);
  testGen.setFrequency(20000000);

  // Start frequency counter on GPIO 6 with 1000 ms update interval
  counter.begin(6, 1000);
}

void loop() {
  if (counter.update()) {
    if (counter.hasSignal()) {
      Serial.printf("Freq: %.3f Hz | Period: %.3f us | %s\n",
                    counter.getFrequency(),
                    counter.getPeriodSec() * 1e6,
                    counter.getModeString());
    } else {
      Serial.println("No Signal");
    }
  }
}
```

---

## Included Examples

This library comes with two ready-to-use example sketches under the `examples/` directory:

1. **`examples/BasicCounter/BasicCounter.ino`**
   - **All-in-One Counter & Signal Generator:** Combines `ESP32C3FreqCounter2` with `ESP32C3TestGenerator2` (`GPIO 5` test output) and a tactile push button (`GPIO 10` to `GND`).
   - Allows instant self-testing by jumpering `GPIO 5` directly to `GPIO 6`.
   - Supports real-time test frequency control (`1Hz` – `40MHz`, e.g., `1`, `123456`, `40000000`), and NVS ppm calibration via Serial commands (`cal`, `calreset`).
   - Supports calibration with button press.

     <img width="640" height="400" alt="ESP32C3FreqBasic" src="image/ESP32C3FreqTest2.png">

2. **`examples/OledCounter/OledCounter.ino`**
   - **Standalone Portable Meter with OLED & Mode Button:** Adds a 128×64 I2C OLED display (`SSD1306` on `SDA: GPIO 8`, `SCL: GPIO 9`) and a tactile push button (`GPIO 10` to `GND`).
   - Allows instant self-testing by jumpering `GPIO 5` directly to `GPIO 6`.
   - Supports real-time test frequency control (`1Hz` – `40MHz`, e.g., `1`, `123456`, `40000000`), and NVS ppm calibration via Serial commands (`cal`, `calreset`).
   - Supports calibration with button press:
   - *Requires `Adafruit SSD1306` and `Adafruit GFX Library`.*

     <img width="640" height="400" alt="ESP32C3FreqBasic" src="image/ESP32C3FreqOled2.png">

---

## Safety & Input Conditioning Notice

- The ESP32-C3 GPIO pins are **3.3V tolerant only**. Applying 5V logic or negative voltages directly will damage the chip.
- For 5V digital signals, use a resistive voltage divider (e.g., 1.8kΩ + 3.3kΩ) or a 3.3V level shifter.
- For sine waves or slow-edge analog signals, condition the input through a **Schmitt Trigger buffer** (such as `74HC14` or `74LVC1G14` powered at 3.3V) before feeding it into `GPIO 6`.

---

## License

This project is open-source and available under the GPL-3.0 license.
