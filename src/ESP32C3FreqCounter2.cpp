#include "ESP32C3FreqCounter2.h"
#include <math.h>

// Static member definitions
ESP32C3FreqCounter2* ESP32C3FreqCounter2::_instance = nullptr;
WORD_ALIGNED_ATTR uint8_t ESP32C3FreqCounter2::_dmaBuf[ESP32C3FreqCounter2::DMA_DESC_NUM][ESP32C3FreqCounter2::DMA_BUF_BYTES];
WORD_ALIGNED_ATTR lldesc_t ESP32C3FreqCounter2::_dmaDesc[ESP32C3FreqCounter2::DMA_DESC_NUM];

// Standard reference frequencies for auto-calibration (40 MHz down to 1 Hz)
static constexpr double STANDARD_REF_FREQS[] = {
  40000000.0,  // 40 MHz
  30000000.0,  // 30 MHz
  25000000.0,  // 25 MHz
  24000000.0,  // 24 MHz
  20000000.0,  // 20 MHz
  16000000.0,  // 16 MHz
  12000000.0,  // 12 MHz
  10000000.0,  // 10 MHz
  8000000.0,   //  8 MHz
  6000000.0,   //  6 MHz
  5000000.0,   //  5 MHz
  4000000.0,   //  4 MHz
  3000000.0,   //  3 MHz
  2000000.0,   //  2 MHz
  1000000.0,   //  1 MHz
  100000.0,    // 100 kHz
  10000.0,     //  10 kHz
  1000.0,      //   1 kHz
  100.0,       // 100 Hz
  10.0,        //  10 Hz
  1.0          //   1 Hz
};
static constexpr size_t NUM_STANDARD_REF_FREQS = sizeof(STANDARD_REF_FREQS) / sizeof(STANDARD_REF_FREQS[0]);

ESP32C3FreqCounter2::ESP32C3FreqCounter2()
  : _inputPin(6),
    _gateTicks(40000000ULL),
    _lastFreqHz(0.0),
    _lastRawFreqHz(0.0),
    _calFactor(1.0),
    _currentMode(MODE_NO_SIGNAL),
    _hasSignal(false),
    _lastReportMs(0),
    _lastValidSignalMs(0),
    _medBuf{0.0, 0.0, 0.0},
    _medCount(0),
    _gdmaIntrHandle(nullptr),
    _timer(nullptr),
    _gdmaCh(-1),
    _totalPulses(0),
    _startPulses(0),
    _startTicks(0),
    _measurementStarted(false),
    _gateRequest(false),
    _resultPulses(0),
    _resultTicks(0),
    _resultReady(false),
    _dmaIsrCount(0),
    _lfAttached(false),
    _lfStartTicks(0),
    _lfLastTicks(0),
    _lfEdges(0) {}

bool ESP32C3FreqCounter2::begin(int inputPin, uint32_t gateTimeMs) {
  _instance = this;
  _inputPin = inputPin;
  if (gateTimeMs < 100) gateTimeMs = 100;
  _gateTicks = (uint64_t)(TIMER_FREQ_HZ / 1000.0) * gateTimeMs;

  // Load saved crystal calibration factor from NVS
  loadCalibrationFromNvs();

  if (!setupSpiSlaveCounter()) return false;
  if (!setupTimer()) return false;

  _lastReportMs = millis();
  _lastValidSignalMs = millis();
  return true;
}

void ESP32C3FreqCounter2::resetMeasurement() {
  noInterrupts();
  _measurementStarted = false;
  _gateRequest = false;
  _resultReady = false;
  _lfEdges = 0;
  _lfLastTicks = 0;
  interrupts();

  // Clear 3-point median filter history
  _medCount = 0;
}

const char* ESP32C3FreqCounter2::getModeString() const {
  switch (_currentMode) {
    case MODE_DMA_HIGH_FREQ: return "[DMA]";
    case MODE_RECIPROCAL_LOW: return "[LOW]";
    default: return "[---]";
  }
}

//----------------------------------
// 3-Point Median Filter
//----------------------------------
double ESP32C3FreqCounter2::applyMedianFilter(double newSample) {
  // Reset filter immediately if frequency steps by more than 0.1% (1,000 ppm)
  if (_medCount > 0) {
    double prev = _medBuf[(_medCount - 1) % 3];
    if (fabs(newSample - prev) > prev * 0.001) {
      _medCount = 0;
    }
  }

  _medBuf[_medCount % 3] = newSample;
  _medCount++;

  // Return raw sample until 3 samples are collected for instant startup response
  if (_medCount < 3) {
    return newSample;
  }

  // Sort 3 values to extract the median
  double a = _medBuf[0];
  double b = _medBuf[1];
  double c = _medBuf[2];

  if (a > b) {
    double t = a;
    a = b;
    b = t;
  }
  if (b > c) {
    double t = b;
    b = c;
    c = t;
  }
  if (a > b) {
    double t = a;
    a = b;
    b = t;
  }

  return b;
}

//----------------------------------
// Calibration & NVS Storage
//----------------------------------
void ESP32C3FreqCounter2::loadCalibrationFromNvs() {
  Preferences prefs;
  if (prefs.begin(NVS_NAMESPACE, true)) {  // Read-only mode
    double saved = prefs.getDouble(NVS_KEY_CAL, 1.0);
    // Sanity check: accept within +/- 5000 ppm (0.5%)
    if (!isnan(saved) && saved > 0.995 && saved < 1.005) {
      _calFactor = saved;
    } else {
      _calFactor = 1.0;
    }
    prefs.end();
  }
}

bool ESP32C3FreqCounter2::saveCalibrationToNvs() {
  Preferences prefs;
  if (!prefs.begin(NVS_NAMESPACE, false)) {  // Read-write mode
    return false;
  }
  size_t written = prefs.putDouble(NVS_KEY_CAL, _calFactor);
  prefs.end();
  return (written == sizeof(double));
}

bool ESP32C3FreqCounter2::calibrateAuto(double* matchedRefHz, double tolerancePpm, bool saveToNvs) {
  if (!_hasSignal || _lastRawFreqHz <= 0.0 || tolerancePpm <= 0.0) {
    return false;
  }

  double bestRef = 0.0;
  double bestErrorPpm = 1e9;

  // Find the closest standard reference frequency
  for (size_t i = 0; i < NUM_STANDARD_REF_FREQS; i++) {
    double ref = STANDARD_REF_FREQS[i];
    double errorPpm = fabs((_lastRawFreqHz - ref) / ref) * 1000000.0;
    if (errorPpm < bestErrorPpm) {
      bestErrorPpm = errorPpm;
      bestRef = ref;
    }
  }

  // Only calibrate if the error is within the specified tolerance (default: +/- 50 ppm)
  if (bestRef <= 0.0 || bestErrorPpm > tolerancePpm) {
    return false;
  }

  if (matchedRefHz != nullptr) {
    *matchedRefHz = bestRef;
  }

  return calibrate(bestRef, saveToNvs);
}

bool ESP32C3FreqCounter2::calibrate(double referenceFreqHz, bool saveToNvs) {
  if (!_hasSignal || _lastRawFreqHz <= 0.0 || referenceFreqHz <= 0.0) {
    return false;
  }

  double newFactor = referenceFreqHz / _lastRawFreqHz;

  // Reject unreasonable calibration offsets (> +/- 5000 ppm) to prevent bad input errors
  if (newFactor <= 0.995 || newFactor >= 1.005) {
    return false;
  }

  return setCalibrationFactor(newFactor, saveToNvs);
}

bool ESP32C3FreqCounter2::setCalibrationFactor(double factor, bool saveToNvs) {
  if (isnan(factor) || factor <= 0.995 || factor >= 1.005) {
    return false;
  }

  _calFactor = factor;
  if (_hasSignal && _lastRawFreqHz > 0.0) {
    _lastFreqHz = _lastRawFreqHz * _calFactor;
  }

  if (saveToNvs) {
    return saveCalibrationToNvs();
  }
  return true;
}

void ESP32C3FreqCounter2::resetCalibration(bool saveToNvs) {
  _calFactor = 1.0;
  if (_hasSignal && _lastRawFreqHz > 0.0) {
    _lastFreqHz = _lastRawFreqHz;
  }
  if (saveToNvs) {
    saveCalibrationToNvs();
  }
}

//----------------------------------
// Interrupt Service Routines (IRAM)
//----------------------------------
void IRAM_ATTR ESP32C3FreqCounter2::onLowFreqEdge() {
  ESP32C3FreqCounter2* self = _instance;
  if (!self) return;

  uint64_t nowTicks = 0;
  gptimer_get_raw_count(self->_timer, &nowTicks);

  // Detach interrupt and return to DMA mode if edge interval < 6,000 ticks (150 us ~= 6.67 kHz)
  if (self->_lfLastTicks > 0 && (nowTicks - self->_lfLastTicks) < 6000ULL) {
    detachInterrupt(self->_inputPin);
    self->_lfAttached = false;
    return;
  }

  if (self->_lfEdges == 0) {
    self->_lfStartTicks = nowTicks;
  }
  self->_lfLastTicks = nowTicks;
  self->_lfEdges++;
}

void IRAM_ATTR ESP32C3FreqCounter2::onGdmaRxIsr(void* arg) {
  ESP32C3FreqCounter2* self = _instance;
  if (!self) return;

  int ch = self->_gdmaCh;
  uint32_t status = GDMA.intr[ch].st.val;

  if (status & ((1 << 0) | (1 << 1))) {
    GDMA.intr[ch].clr.val = ((1 << 0) | (1 << 1));

    // Return completed descriptor back to the circular ring
    uint32_t idx = self->_dmaIsrCount % DMA_DESC_NUM;
    _dmaDesc[idx].length = 0;
    _dmaDesc[idx].eof = 0;
    _dmaDesc[idx].owner = 1;

    self->_dmaIsrCount++;
    uint64_t curPulses = self->_totalPulses + ((uint64_t)DMA_BUF_BYTES * 8ULL);
    self->_totalPulses = curPulses;

    // Latch 25 ns hardware timer timestamp on the first DMA block completion after gate request
    if (__builtin_expect(self->_gateRequest || !self->_measurementStarted, 0)) {
      uint64_t nowTicks = 0;
      gptimer_get_raw_count(self->_timer, &nowTicks);

      if (!self->_measurementStarted) {
        self->_startPulses = curPulses;
        self->_startTicks = nowTicks;
        self->_measurementStarted = true;
      } else {
        uint64_t deltaPulses = curPulses - self->_startPulses;
        uint64_t deltaTicks = nowTicks - self->_startTicks;

        if (deltaTicks > 0 && deltaPulses > 0) {
          self->_resultPulses = deltaPulses;
          self->_resultTicks = deltaTicks;
          self->_resultReady = true;

          self->_startPulses = curPulses;
          self->_startTicks = nowTicks;
          self->_gateRequest = false;
        }
      }
    }
  } else {
    GDMA.intr[ch].clr.val = status;
  }
}

bool IRAM_ATTR ESP32C3FreqCounter2::onTimerAlarm(
  gptimer_handle_t timer,
  const gptimer_alarm_event_data_t* edata,
  void* user_ctx) {
  ESP32C3FreqCounter2* self = _instance;
  if (!self) return false;

  self->_gateRequest = true;

  // Schedule next alarm in free-running mode without resetting the counter
  gptimer_alarm_config_t next_alarm = {
    .alarm_count = edata->alarm_value + self->_gateTicks,
    .reload_count = 0,
    .flags = { .auto_reload_on_alarm = false }
  };
  gptimer_set_alarm_action(timer, &next_alarm);
  return false;
}

//----------------------------------
// Peripheral Initialization
//----------------------------------
bool ESP32C3FreqCounter2::setupSpiSlaveCounter() {
  spi_bus_config_t buscfg = {
    .mosi_io_num = -1,
    .miso_io_num = -1,
    .sclk_io_num = _inputPin,
    .quadwp_io_num = -1,
    .quadhd_io_num = -1,
    .max_transfer_sz = DMA_BUF_BYTES,
  };
  spi_slave_interface_config_t slvcfg = {
    .spics_io_num = -1,
    .flags = 0,
    .queue_size = 2,
    .mode = 0,
  };
  if (spi_slave_initialize(SPI2_HOST, &buscfg, &slvcfg, SPI_DMA_CH_AUTO) != ESP_OK) {
    return false;
  }

  // Find the GDMA channel assigned to SPI2 (peripheral ID 0)
  for (int ch = 0; ch < 3; ch++) {
    if (GDMA.channel[ch].in.in_peri_sel.sel == 0) {
      _gdmaCh = ch;
      break;
    }
  }
  if (_gdmaCh < 0) _gdmaCh = 0;

  // Queue a dummy transaction to enable SPI2 slave clocks and internal routing
  esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ONE_INPUT, FSPICS0_IN_IDX, false);
  static spi_slave_transaction_t dummy_trans;
  memset(&dummy_trans, 0, sizeof(dummy_trans));
  dummy_trans.length = DMA_BUF_BYTES * 8;
  dummy_trans.rx_buffer = _dmaBuf[0];
  if (spi_slave_queue_trans(SPI2_HOST, &dummy_trans, 0) != ESP_OK) {
    return false;
  }

  // Stop default DMA link and build a circular descriptor ring
  GDMA.intr[_gdmaCh].ena.val = 0;
  GDMA.intr[_gdmaCh].clr.val = 0xFFFFFFFF;
  GDMA.channel[_gdmaCh].in.in_link.stop = 1;

  for (int i = 0; i < DMA_DESC_NUM; i++) {
    _dmaDesc[i].size = DMA_BUF_BYTES;
    _dmaDesc[i].length = 0;
    _dmaDesc[i].offset = 0;
    _dmaDesc[i].sosf = 0;
    _dmaDesc[i].eof = 0;
    _dmaDesc[i].owner = 1;
    _dmaDesc[i].buf = _dmaBuf[i];
    _dmaDesc[i].empty = (uint32_t)&_dmaDesc[(i + 1) % DMA_DESC_NUM];
  }

  // Enable continuous infinite DMA reception on SPI2
  GPSPI2.dma_conf.rx_eof_en = 0;
  GPSPI2.dma_conf.dma_rx_ena = 1;

  GDMA.channel[_gdmaCh].in.in_conf0.in_rst = 1;
  GDMA.channel[_gdmaCh].in.in_conf0.in_rst = 0;
  GDMA.channel[_gdmaCh].in.in_link.addr = (uint32_t)&_dmaDesc[0];
  GDMA.channel[_gdmaCh].in.in_link.start = 1;
  // Allocate high-priority IRAM interrupt for GDMA completion
  int intr_source = ETS_DMA_CH0_INTR_SOURCE + _gdmaCh;
  if (esp_intr_alloc(
        intr_source,
        ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_LEVEL3,
        onGdmaRxIsr,
        nullptr,
        &_gdmaIntrHandle) != ESP_OK) {
    return false;
  }
  GDMA.intr[_gdmaCh].ena.in_done = 1;
  // Hold CS low continuously via GPIO matrix to start non-stop counting
  esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ZERO_INPUT, FSPICS0_IN_IDX, false);
  GPSPI2.cmd.update = 1;
  while (GPSPI2.cmd.update)
    ;
  GPSPI2.cmd.usr = 1;
  return true;
}

bool ESP32C3FreqCounter2::setupTimer() {
  gptimer_config_t timer_cfg = {
    .clk_src = GPTIMER_CLK_SRC_DEFAULT,
    .direction = GPTIMER_COUNT_UP,
    .resolution_hz = (uint32_t)TIMER_FREQ_HZ,
    .intr_priority = 3,
  };
  if (gptimer_new_timer(&timer_cfg, &_timer) != ESP_OK) return false;
  gptimer_event_callbacks_t timer_cbs = { .on_alarm = onTimerAlarm };
  if (gptimer_register_event_callbacks(_timer, &timer_cbs, nullptr) != ESP_OK) return false;
  gptimer_alarm_config_t alarm_cfg = {
    .alarm_count = _gateTicks,
    .reload_count = 0,
    .flags = { .auto_reload_on_alarm = false }
  };
  if (gptimer_set_alarm_action(_timer, &alarm_cfg) != ESP_OK) return false;
  if (gptimer_enable(_timer) != ESP_OK) return false;
  if (gptimer_start(_timer) != ESP_OK) return false;
  return true;
}
//----------------------------------
// Main Measurement Update
//----------------------------------
bool ESP32C3FreqCounter2::update() {
  bool updated = false;
  // 1. High/Mid Frequency (5 kHz to 40 MHz): Continuous SPI2 DMA reciprocal mode
  if (_resultReady) {
    noInterrupts();
    uint64_t pulses = _resultPulses;
    uint64_t elapsedTicks = _resultTicks;
    _resultReady = false;
    interrupts();
    if (elapsedTicks > 0) {
      double rawFreq = (double)pulses * TIMER_FREQ_HZ / (double)elapsedTicks;
      if (rawFreq >= 5000.0) {
        if (_lfAttached) {
          detachInterrupt(_inputPin);
          _lfAttached = false;
        }
        double filteredRaw = applyMedianFilter(rawFreq);
        _lastRawFreqHz = filteredRaw;
        _lastFreqHz = filteredRaw * _calFactor;
        _currentMode = MODE_DMA_HIGH_FREQ;
        _hasSignal = true;
        _lastReportMs = millis();
        _lastValidSignalMs = millis();
        updated = true;
      }
    }
  } else if (millis() - _lastReportMs >= 1200) {
    // 2. Low Frequency (1 Hz to 4,999 Hz) & No-Signal Detection
    if (!_lfAttached) {
      _lfEdges = 0;
      _lfStartTicks = 0;
      _lfLastTicks = 0;
      attachInterrupt(_inputPin, onLowFreqEdge, RISING);
      _lfAttached = true;
    } else {
      noInterrupts();
      uint32_t edges = _lfEdges;
      uint64_t t_start = _lfStartTicks;
      uint64_t t_last = _lfLastTicks;
      interrupts();
      if (edges >= 2 && t_last > t_start) {
        uint64_t elapsedTicks = t_last - t_start;
        double rawFreq = (double)(edges - 1) * TIMER_FREQ_HZ / (double)elapsedTicks;
        double filteredRaw = applyMedianFilter(rawFreq);
        _lastRawFreqHz = filteredRaw;
        _lastFreqHz = filteredRaw * _calFactor;
        _currentMode = MODE_RECIPROCAL_LOW;
        _hasSignal = true;
        noInterrupts();
        _lfStartTicks = t_last;
        _lfEdges = 1;
        interrupts();
        _lastValidSignalMs = millis();
        updated = true;
      } else if (millis() - _lastValidSignalMs >= 2500) {
        if (_hasSignal) {
          _medCount = 0;
          _lastRawFreqHz = 0.0;
          _lastFreqHz = 0.0;
          _currentMode = MODE_NO_SIGNAL;
          _hasSignal = false;
          updated = true;
        }
      }
    }
    _lastReportMs = millis();
  }
  return updated;
}