#ifndef ESP32C3_TEST_GENERATOR_2_H
#define ESP32C3_TEST_GENERATOR_2_H

#include <Arduino.h>
#include <esp_timer.h>

class ESP32C3TestGenerator2 {
public:
  ESP32C3TestGenerator2();
  ~ESP32C3TestGenerator2();

  // Attach generator to a GPIO pin (default GPIO 5)
  void begin(uint8_t gpioPin = 5);

  // Start generating a square wave from 1 Hz to 40,000,000 Hz (40 MHz)
  bool setFrequency(uint32_t freqHz);

  // Stop signal generation and detach pin
  void stop();

  // Get the currently configured frequency
  uint32_t getFrequency() const {
    return _currentFreqHz;
  }
  bool isRunning() const {
    return _running;
  }

private:
  uint8_t _gpioPin;
  uint32_t _currentFreqHz;
  bool _running;

  esp_timer_handle_t _lowFreqTimer;
  volatile bool _pinState;

  static void IRAM_ATTR onLowFreqTimer(void* arg);
};

#endif
