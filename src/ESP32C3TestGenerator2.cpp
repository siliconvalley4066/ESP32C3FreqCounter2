#include "ESP32C3TestGenerator2.h"

ESP32C3TestGenerator2::ESP32C3TestGenerator2()
  : _gpioPin(5),
    _currentFreqHz(0),
    _running(false),
    _lowFreqTimer(nullptr),
    _pinState(false) {}

ESP32C3TestGenerator2::~ESP32C3TestGenerator2() {
  stop();
}

void ESP32C3TestGenerator2::begin(uint8_t gpioPin) {
  stop();
  _gpioPin = gpioPin;
}

void IRAM_ATTR ESP32C3TestGenerator2::onLowFreqTimer(void* arg) {
  ESP32C3TestGenerator2* self = static_cast<ESP32C3TestGenerator2*>(arg);
  if (!self) return;

  self->_pinState = !self->_pinState;
  digitalWrite(self->_gpioPin, self->_pinState);
}

void ESP32C3TestGenerator2::stop() {
  ledcDetach(_gpioPin);
  if (_lowFreqTimer != nullptr) {
    esp_timer_stop(_lowFreqTimer);
    esp_timer_delete(_lowFreqTimer);
    _lowFreqTimer = nullptr;
  }
  _running = false;
  _currentFreqHz = 0;
}

bool ESP32C3TestGenerator2::setFrequency(uint32_t freqHz) {
  if (freqHz == 0 || freqHz > 40000000) {
    return false;
  }

  stop();

  // Use esp_timer software toggle below 3 Hz
  if (freqHz < 3) {
    pinMode(_gpioPin, OUTPUT);
    _pinState = false;
    digitalWrite(_gpioPin, LOW);

    esp_timer_create_args_t timer_args = {
      .callback = &onLowFreqTimer,
      .arg = this,
      .dispatch_method = ESP_TIMER_TASK,
      .name = "test_sig_gen2"
    };
    if (esp_timer_create(&timer_args, &_lowFreqTimer) != ESP_OK) {
      return false;
    }
    uint64_t half_period_us = 500000ULL / freqHz;
    if (esp_timer_start_periodic(_lowFreqTimer, half_period_us) != ESP_OK) {
      return false;
    }

    _currentFreqHz = freqHz;
    _running = true;
    return true;
  }

  // Explicitly select 80 MHz APB_CLK for >= 10 Hz so 1-bit LEDC can reach 40 MHz
  if (freqHz < 10) {
    ledcSetClockSource(LEDC_USE_XTAL_CLK);
  } else {
    ledcSetClockSource(LEDC_USE_APB_CLK);
  }

  uint32_t base_clk = (freqHz < 10) ? 40000000UL : 80000000UL;
  uint8_t res_bits = 1;

  if (freqHz <= 10000000) {
    // Use 10-bit resolution in mid-band (80 Hz - 78 kHz) for clean division of 2500/1250/625 Hz
    if (freqHz >= 80 && freqHz <= 78000) {
      res_bits = 10;
    } else {
      res_bits = 14;
      while (res_bits > 1) {
        uint64_t div = base_clk / ((uint64_t)freqHz * (1ULL << res_bits));
        if (div >= 2 && div <= 1023) break;
        res_bits--;
      }
    }
  }

  if (ledcAttach(_gpioPin, freqHz, res_bits)) {
    uint32_t duty = (res_bits == 1) ? 1 : ((1 << res_bits) / 2);
    ledcWrite(_gpioPin, duty);
    _currentFreqHz = freqHz;
    _running = true;
    return true;
  }

  return false;
}
