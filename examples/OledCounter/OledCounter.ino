#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <ESP32C3FreqCounter2.h>
#include <ESP32C3TestGenerator2.h>

//----------------------------------
// Pin & Display Configuration
//----------------------------------
#define INPUT_PIN 6     // Pulse input pin (SPI2 SCLK / Low-freq edge input)
#define TEST_OUT_PIN 5  // Optional built-in test signal output pin (jumper to GPIO 6)
#define CAL_BTN_PIN 10  // Calibration button pin (connect between GPIO 10 and GND)

#define OLED_SDA_PIN 8  // I2C SDA
#define OLED_SCL_PIN 9  // I2C SCL
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_ADDR 0x3C  // Default SSD1306 I2C address (change to 0x3D if needed)

#define CAL_TOL_PPM 100.0    // Auto-calibration tolerance (+/- 100 ppm)
#define CAL_PRESS_MS 1500    // Hold 1.5s to auto-calibrate against standard reference
#define RESET_PRESS_MS 5000  // Hold 5.0s to reset calibration to 1.0

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
ESP32C3FreqCounter2 counter;
ESP32C3TestGenerator2 testGen;
bool oledReady = false;

//----------------------------------
// Format Reference Frequency Label (e.g., "10 MHz", "100 kHz", "1 Hz")
//----------------------------------
void formatRefLabel(double refHz, char* outBuf, size_t bufSize) {
  if (refHz >= 1000000.0) {
    snprintf(outBuf, bufSize, "%.0f MHz", refHz / 1000000.0);
  } else if (refHz >= 1000.0) {
    snprintf(outBuf, bufSize, "%.0f kHz", refHz / 1000.0);
  } else {
    snprintf(outBuf, bufSize, "%.0f Hz", refHz);
  }
}

//----------------------------------
// Show Temporary Status Message on OLED
//----------------------------------
void showStatusOLED(const char* line1, const char* line2, uint16_t holdMs = 1500) {
  if (!oledReady) return;

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 14);
  display.println(line1);
  display.setCursor(0, 34);
  display.println(line2);
  display.display();
  delay(holdMs);
}

//----------------------------------
// Update OLED with Auto-Ranging Frequency, Period, and Calibration ppm
//----------------------------------
void updateOLED(double freqHz, const char* modeLabel, bool hasSignal) {
  if (!oledReady) return;

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  // 1. Header bar (Title & Current Measurement Mode)
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("FREQ COUNTER");
  display.setCursor(92, 0);
  display.print(modeLabel);
  display.drawLine(0, 10, 127, 10, SSD1306_WHITE);

  if (!hasSignal || freqHz <= 0.0) {
    display.setTextSize(2);
    display.setCursor(10, 24);
    display.print("No Signal");
    display.setTextSize(1);
    display.setCursor(0, 52);
    display.printf("Cal: %+.1f ppm", counter.getCalibrationPpm());
    display.display();
    return;
  }

  // 2. Auto-range frequency formatting
  char freqValStr[24];
  const char* freqUnitStr;

  if (freqHz >= 1000000.0) {
    snprintf(freqValStr, sizeof(freqValStr), "%.6f", freqHz / 1000000.0);
    freqUnitStr = "MHz";
  } else if (freqHz >= 1000.0) {
    snprintf(freqValStr, sizeof(freqValStr), "%.4f", freqHz / 1000.0);
    freqUnitStr = "kHz";
  } else {
    snprintf(freqValStr, sizeof(freqValStr), "%.4f", freqHz);
    freqUnitStr = "Hz";
  }

  display.setTextSize(2);
  display.setCursor(0, 18);
  display.print(freqValStr);

  display.setTextSize(1);
  display.setCursor(106, 36);
  display.print(freqUnitStr);

  // 3. Auto-range period (T = 1 / f) calculation and display
  display.drawLine(0, 47, 127, 47, SSD1306_WHITE);
  double periodSec = 1.0 / freqHz;
  char periodStr[32];

  if (periodSec < 1e-6) {
    snprintf(periodStr, sizeof(periodStr), "T:%.2fns", periodSec * 1e9);
  } else if (periodSec < 1e-3) {
    snprintf(periodStr, sizeof(periodStr), "T:%.3fus", periodSec * 1e6);
  } else if (periodSec < 1.0) {
    snprintf(periodStr, sizeof(periodStr), "T:%.4fms", periodSec * 1e3);
  } else {
    snprintf(periodStr, sizeof(periodStr), "T:%.5fs", periodSec);
  }

  display.setTextSize(1);
  display.setCursor(0, 54);
  display.print(periodStr);

  // Show current calibration ppm on bottom-right
  char ppmStr[16];
  snprintf(ppmStr, sizeof(ppmStr), "%+.1fppm", counter.getCalibrationPpm());
  display.setCursor(76, 54);
  display.print(ppmStr);

  display.display();
}

//----------------------------------
// Handle GPIO 10 Calibration Button (Debounced Long-Press)
//----------------------------------
void handleCalibrationButton() {
  static bool btnPrevState = HIGH;
  static uint32_t pressStartMs = 0;
  static bool actionTriggered = false;

  bool btnState = digitalRead(CAL_BTN_PIN);

  // Button pressed (falling edge with pull-up)
  if (btnPrevState == HIGH && btnState == LOW) {
    pressStartMs = millis();
    actionTriggered = false;
  } else if (btnState == LOW && !actionTriggered) {
    // Button held down
    uint32_t heldMs = millis() - pressStartMs;

    // 5.0s hold -> Reset calibration to 1.0
    if (heldMs >= RESET_PRESS_MS) {
      actionTriggered = true;
      counter.resetCalibration(true);
      Serial.println(">> [Button] Calibration reset to 1.00000000 (Saved to NVS)");
      showStatusOLED("CALIBRATION RESET", "Factor = 1.000000", 1500);
    }
  } else if (btnPrevState == LOW && btnState == HIGH) {
    // Button released (rising edge)
    uint32_t heldMs = millis() - pressStartMs;

    // 1.5s to 4.9s hold -> Auto-calibrate if within +/-100 ppm of a standard reference
    if (!actionTriggered && heldMs >= CAL_PRESS_MS) {
      double matchedRef = 0.0;
      if (counter.calibrateAuto(&matchedRef, CAL_TOL_PPM, true)) {
        char refLabel[16];
        char line1[24];
        char line2[24];
        formatRefLabel(matchedRef, refLabel, sizeof(refLabel));
        snprintf(line1, sizeof(line1), "CAL OK: %s", refLabel);
        snprintf(line2, sizeof(line2), "Offset: %+.2f ppm", counter.getCalibrationPpm());

        Serial.printf(">> [Button] Calibrated at %s! Factor = %.8f (%s)\n",
                      refLabel, counter.getCalibrationFactor(), line2);
        showStatusOLED(line1, line2, 1800);
      } else {
        Serial.println(">> [Button] Calibration failed! Input not within +/-100 ppm of standard refs.");
        showStatusOLED("CAL FAILED!", "Out of +/-100ppm range", 1800);
      }
    }
  }

  btnPrevState = btnState;
}

//----------------------------------
// Setup & Main Loop
//----------------------------------
void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\nESP32C3FreqCounter2 OLED + Auto-Reference Calibration Example");

  pinMode(CAL_BTN_PIN, INPUT_PULLUP);

  Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN);
  Wire.setClock(400000);

  if (display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    oledReady = true;
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(16, 20);
    display.println("FREQ COUNTER");
    display.setCursor(22, 36);
    display.println("1Hz - 40MHz");
    display.display();
  } else {
    Serial.println("Warning: SSD1306 OLED not found (Serial output only)");
  }

  // Start built-in 10 MHz test signal on GPIO 5 (jumper GPIO 5 to GPIO 6 for self-test)
  testGen.begin(TEST_OUT_PIN);
  testGen.setFrequency(10000000);

  if (!counter.begin(INPUT_PIN, 1000)) {
    Serial.println("Failed to initialize counter!");
    while (1) delay(100);
  }

  Serial.printf("Loaded Calibration Factor: %.8f (%+.2f ppm)\n",
                counter.getCalibrationFactor(), counter.getCalibrationPpm());
}

void loop() {
  handleCalibrationButton();

  if (counter.update()) {
    if (counter.hasSignal()) {
      double freq = counter.getFrequency();
      double periodUs = counter.getPeriodSec() * 1000000.0;

      Serial.printf("Freq = %.6f Hz | Period = %.3f us | Mode = %s | Cal = %+.2f ppm\n",
                    freq, periodUs, counter.getModeString(), counter.getCalibrationPpm());
      Serial.flush();

      updateOLED(freq, counter.getModeString(), true);
    } else {
      Serial.println("Freq = 0.000000 Hz (No Signal)");
      Serial.flush();

      updateOLED(0.0, counter.getModeString(), false);
    }
  }

  if (Serial.available() > 0) {
    String input = Serial.readStringUntil('\n');
    input.trim();
    if (input.equalsIgnoreCase("cal")) {
      double matchedRef = 0.0;
      if (counter.calibrateAuto(&matchedRef, CAL_TOL_PPM, true)) {
        char refLabel[16];
        formatRefLabel(matchedRef, refLabel, sizeof(refLabel));
        Serial.printf(">> Calibrated at %s! Factor = %.8f (%+.2f ppm)\n",
                      refLabel, counter.getCalibrationFactor(), counter.getCalibrationPpm());
      } else {
        Serial.println(">> Calibration failed! Signal not within +/-100 ppm of standard refs.");
      }
    } else if (input.equalsIgnoreCase("calreset")) {
      counter.resetCalibration(true);
      Serial.println(">> Calibration reset to 1.00000000.");
    } else if (input.length() > 0) {
      uint32_t newFreq = (uint32_t)input.toInt();
      if (testGen.setFrequency(newFreq)) {
        counter.resetMeasurement();
        Serial.printf(">> Test Signal Updated: %lu Hz\n", ledcReadFreq(TEST_OUT_PIN));
      }
    }
  }

  delay(1);
}
