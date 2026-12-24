#ifndef ESP32C3_FREQ_COUNTER_2_H
#define ESP32C3_FREQ_COUNTER_2_H

#include <Arduino.h>
#include <Preferences.h>
#include <driver/spi_slave.h>
#include <driver/gptimer.h>
#include <driver/gpio.h>
#include <esp_rom_gpio.h>
#include <esp_intr_alloc.h>
#include <rom/lldesc.h>

// Direct register access headers
#include <soc/spi_struct.h>
#include <soc/spi_reg.h>
#include <soc/gdma_struct.h>
#include <soc/gdma_reg.h>
#include <soc/gpio_sig_map.h>
#include <soc/interrupts.h>

class ESP32C3FreqCounter2 {
public:
  // Measurement mode definitions
  enum Mode {
    MODE_NO_SIGNAL = 0,
    MODE_DMA_HIGH_FREQ,  // 5 kHz to 40 MHz (SPI2 DMA)
    MODE_RECIPROCAL_LOW  // 1 Hz to 4,999 Hz (GPIO edge interrupt)
  };

  ESP32C3FreqCounter2();

  // Initialize the counter and load saved calibration factor from NVS
  bool begin(int inputPin = 6, uint32_t gateTimeMs = 1000);

  // Poll in loop(); returns true when a new measurement is ready
  bool update();

  // Get the latest calibrated measurement results
  double getFrequency() const { return _lastFreqHz; }
  double getRawFrequency() const { return _lastRawFreqHz; }
  double getPeriodSec() const { return (_lastFreqHz > 0.0) ? (1.0 / _lastFreqHz) : 0.0; }
  Mode getMode() const { return _currentMode; }
  const char* getModeString() const;
  bool hasSignal() const { return _hasSignal; }

  // Reset internal measurement state and median filter history (e.g., when changing input frequency)
  void resetMeasurement();

  //----------------------------------
  // Calibration & NVS Storage API
  //----------------------------------
  // Auto-detect matching standard reference frequency within tolerancePpm (default +/-100 ppm) and calibrate
  bool calibrateAuto(double* matchedRefHz = nullptr, double tolerancePpm = 100.0, bool saveToNvs = true);

  // Calibrate against a specific known reference frequency and save to NVS
  bool calibrate(double referenceFreqHz = 10000000.0, bool saveToNvs = true);

  // Manually set a calibration multiplier factor (default 1.0)
  bool setCalibrationFactor(double factor, bool saveToNvs = true);

  // Reset calibration factor back to 1.0 and clear from NVS
  void resetCalibration(bool saveToNvs = true);

  // Get current calibration factor and offset in ppm
  double getCalibrationFactor() const { return _calFactor; }
  double getCalibrationPpm() const { return (_calFactor - 1.0) * 1000000.0; }

private:
  static constexpr int DMA_DESC_NUM = 8;
  static constexpr int DMA_BUF_BYTES = 512;
  static constexpr double TIMER_FREQ_HZ = 40000000.0; // 40 MHz (25 ns resolution)
  static constexpr const char* NVS_NAMESPACE = "freq_cnt2";
  static constexpr const char* NVS_KEY_CAL   = "cal_factor";

  int _inputPin;
  uint64_t _gateTicks;
  double _lastFreqHz;
  double _lastRawFreqHz;
  double _calFactor;
  Mode _currentMode;
  bool _hasSignal;
  uint32_t _lastReportMs;
  uint32_t _lastValidSignalMs;

  // 3-point median filter resources for ISR jitter spike rejection
  double _medBuf[3];
  uint8_t _medCount;

  // Singleton instance pointer for IRAM ISR access
  static ESP32C3FreqCounter2* _instance;

  // Hardware handles and DMA resources
  intr_handle_t _gdmaIntrHandle;
  gptimer_handle_t _timer;
  int _gdmaCh;

  static WORD_ALIGNED_ATTR uint8_t _dmaBuf[DMA_DESC_NUM][DMA_BUF_BYTES];
  static WORD_ALIGNED_ATTR lldesc_t _dmaDesc[DMA_DESC_NUM];

  // Shared variables for high-frequency DMA mode
  volatile uint64_t _totalPulses;
  volatile uint64_t _startPulses;
  volatile uint64_t _startTicks;
  volatile bool _measurementStarted;
  volatile bool _gateRequest;
  volatile uint64_t _resultPulses;
  volatile uint64_t _resultTicks;
  volatile bool _resultReady;
  volatile uint32_t _dmaIsrCount;

  // Shared variables for low-frequency edge interrupt mode
  volatile bool _lfAttached;
  volatile uint64_t _lfStartTicks;
  volatile uint64_t _lfLastTicks;
  volatile uint32_t _lfEdges;

  bool setupSpiSlaveCounter();
  bool setupTimer();
  void loadCalibrationFromNvs();
  bool saveCalibrationToNvs();
  double applyMedianFilter(double newSample);

  // Interrupt service routines
  static void IRAM_ATTR onGdmaRxIsr(void* arg);
  static bool IRAM_ATTR onTimerAlarm(gptimer_handle_t timer, const gptimer_alarm_event_data_t* edata, void* user_ctx);
  static void IRAM_ATTR onLowFreqEdge();
};

#endif
