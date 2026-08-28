#ifndef DHT11_SENSOR_H
#define DHT11_SENSOR_H

// Minimal DHT11 single-wire temperature/humidity driver for the
// GEC ESP32-S3 board (DATA on GPIO21, see config.h DHT11_GPIO).
//
// The 40-bit sampling loop runs inside a critical section (~4 ms) because
// DHT11 bit timing (26-28us vs 70us high pulses) does not tolerate
// FreeRTOS preemption jitter.

#include <driver/gpio.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

class Dht11Sensor {
public:
    explicit Dht11Sensor(gpio_num_t pin) : pin_(pin) {
        if (pin_ == GPIO_NUM_NC) {
            return;
        }
        gpio_config_t cfg = {};
        cfg.pin_bit_mask = 1ULL << pin_;
        cfg.mode = GPIO_MODE_INPUT_OUTPUT_OD;  // open-drain, external pull-up
        cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        gpio_config(&cfg);
        gpio_set_level(pin_, 1);
    }

    // Reads one sample. Returns true when the checksum validates.
    // DHT11 needs >= 1 s between samples; callers must rate-limit.
    bool Read(int& temperature_c, int& humidity_pct) {
        if (pin_ == GPIO_NUM_NC) {
            return false;
        }
        uint8_t data[5] = {0, 0, 0, 0, 0};

        // Start signal: pull low >= 18 ms, then release for 20-40 us.
        gpio_set_direction(pin_, GPIO_MODE_OUTPUT);
        gpio_set_level(pin_, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        gpio_set_level(pin_, 1);
        esp_rom_delay_us(30);
        gpio_set_direction(pin_, GPIO_MODE_INPUT);

        portENTER_CRITICAL(&mux_);
        // DHT11 response: ~80 us low, ~80 us high.
        bool ok = WaitWhile(1, 100) && WaitWhile(0, 100);
        if (ok) {
            for (int bit = 0; bit < 40 && ok; ++bit) {
                // 50 us low prelude, then 26-28 us ("0") or ~70 us ("1") high.
                ok = WaitWhile(0, 70);
                if (!ok) {
                    break;
                }
                int64_t high_start = esp_timer_get_time();
                ok = WaitWhile(1, 90);
                int high_us = static_cast<int>(esp_timer_get_time() - high_start);
                data[bit / 8] <<= 1;
                if (ok && high_us > 40) {
                    data[bit / 8] |= 1;
                }
            }
        }
        portEXIT_CRITICAL(&mux_);

        if (!ok) {
            return false;
        }
        if (static_cast<uint8_t>(data[0] + data[1] + data[2] + data[3]) != data[4]) {
            return false;
        }
        humidity_pct = data[0];
        temperature_c = data[2] & 0x7F;  // DHT11 integer part; sign bit unused here
        return true;
    }

private:
    // Waits while the bus stays at `level`; false on timeout (us).
    bool WaitWhile(int level, int timeout_us) {
        int64_t start = esp_timer_get_time();
        while (gpio_get_level(pin_) == level) {
            if (esp_timer_get_time() - start > timeout_us) {
                return false;
            }
        }
        return true;
    }

    gpio_num_t pin_;
    portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
};

#endif  // DHT11_SENSOR_H
