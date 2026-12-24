#include <ESP32C3FreqCounter2.h>
#include <ESP32C3TestGenerator2.h>

//----------------------------------
// Pin & Calibration Configuration
//----------------------------------
#define INPUT_PIN       6           // Pulse input pin (SPI2 SCLK / Low-freq edge input)
#define TEST_OUT_PIN    5           // Optional built-in test signal output pin (jumper to GPIO 6)
#define CAL_BTN_PIN     10          // Calibration button pin (connect between GPIO 10 and GND)

#define CAL_TOL_PPM     100.0       // Auto-calibration tolerance (+/- 100 ppm)
#define CAL_PRESS_MS    1500        // Hold 1.5s to auto-calibrate against standard reference
#define RESET_PRESS_MS  5000        // Hold 5.0s to reset calibration to 1.0

ESP32C3FreqCounter2 counter;
ESP32C3TestGenerator2 testGen;

//----------------------------------
// Handle GPIO 10 Calibration Button (Debounced Long-Press)
//----------------------------------
void handleCalibrationButton() {
  static bool btnPrevState = HIGH;
  static uint32_t pressStartMs = 0;
  static bool actionTriggered = false;

  bool btnState = digitalRead(CAL_BTN_PIN);

  if (btnPrevState == HIGH && btnState == LOW) {
    pressStartMs = millis();
    actionTriggered = false;
  } else if (btnState == LOW && !actionTriggered) {
    uint32_t heldMs = millis() - pressStartMs;

    if (heldMs >= RESET_PRESS_MS) {
      actionTriggered = true;
      counter.resetCalibration(true);
      Serial.println(">> [Button] Calibration reset to 1.00000000 (Saved to NVS)");
      Serial.flush();
    }
  } else if (btnPrevState == LOW && btnState == HIGH) {
    uint32_t heldMs = millis() - pressStartMs;

    if (!actionTriggered && heldMs >= CAL_PRESS_MS) {
      double matchedRef = 0.0;
      if (counter.calibrateAuto(&matchedRef, CAL_TOL_PPM, true)) {
        Serial.printf(">> [Button] Auto-Calibrated at %.0f Hz! Factor = %.8f (%+.2f ppm)\n",
                      matchedRef, counter.getCalibrationFactor(), counter.getCalibrationPpm());
      } else {
        Serial.println(">> [Button] Calibration failed! Input not within +/-100 ppm of standard refs.");
      }
      Serial.flush();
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
  Serial.println("\nESP32C3FreqCounter2 Library Example (Auto-Reference Calibration)");

  pinMode(CAL_BTN_PIN, INPUT_PULLUP);

  testGen.begin(TEST_OUT_PIN);
  testGen.setFrequency(10000000);

  if (!counter.begin(INPUT_PIN, 1000)) {
    Serial.println("Failed to initialize counter!");
    while (1) delay(100);
  }

  Serial.printf("Loaded Calibration Factor: %.8f (%+.2f ppm)\n",
                counter.getCalibrationFactor(), counter.getCalibrationPpm());
  Serial.println("Button (GPIO 10): Hold 1.5s = Auto-Calibrate (+/-100 ppm) | Hold 5.0s = Reset");
  Serial.println("Serial Commands  : <freq_hz> | cal | calreset");
}

void loop() {
  handleCalibrationButton();

  if (counter.update()) {
    if (counter.hasSignal()) {
      double freq = counter.getFrequency();
      double periodUs = counter.getPeriodSec() * 1000000.0;
      Serial.printf("Freq = %.6f Hz | Period = %.3f us | Mode = %s | Cal = %+.2f ppm\n",
                    freq, periodUs, counter.getModeString(), counter.getCalibrationPpm());
    } else {
      Serial.println("Freq = 0.000000 Hz (No Signal)");
    }
    Serial.flush();
  }

  if (Serial.available() > 0) {
    String input = Serial.readStringUntil('\n');
    input.trim();
    if (input.equalsIgnoreCase("cal")) {
      double matchedRef = 0.0;
      if (counter.calibrateAuto(&matchedRef, CAL_TOL_PPM, true)) {
        Serial.printf(">> Auto-Calibrated at %.0f Hz & Saved! Factor = %.8f (%+.2f ppm)\n",
                      matchedRef, counter.getCalibrationFactor(), counter.getCalibrationPpm());
      } else {
        Serial.println(">> Calibration failed! Input not within +/-100 ppm of standard refs.");
      }
    } else if (input.equalsIgnoreCase("calreset")) {
      counter.resetCalibration(true);
      Serial.println(">> Calibration reset to 1.00000000 and saved to NVS.");
    } else if (input.length() > 0) {
      uint32_t newFreq = (uint32_t)input.toInt();
      if (testGen.setFrequency(newFreq)) {
        counter.resetMeasurement();
        Serial.printf(">> Test Signal Updated: %lu Hz\n", newFreq);
      } else {
        Serial.println(">> Invalid command or frequency (1 - 40,000,000 Hz)");
      }
    }
  }

  delay(1);
}
