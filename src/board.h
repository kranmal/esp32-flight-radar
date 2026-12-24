// Display and touch for the GUITION ESP32-2424S012 (ESP32-C3, round 240x240).
#pragma once
#include <Arduino.h>
#include <Wire.h>
#define LGFX_USE_V1
#include <LovyanGFX.hpp>

class RoundDisplay : public lgfx::LGFX_Device {
  lgfx::Panel_GC9A01 panel;
  lgfx::Bus_SPI bus;
  lgfx::Light_PWM light;

 public:
  RoundDisplay() {
    auto b = bus.config();
    b.spi_host = SPI2_HOST;
    b.spi_mode = 0;
    b.freq_write = 40000000;
    b.pin_sclk = 6;
    b.pin_mosi = 7;
    b.pin_miso = -1;
    b.pin_dc = 2;
    b.dma_channel = SPI_DMA_CH_AUTO;
    bus.config(b);
    panel.setBus(&bus);

    auto p = panel.config();
    p.pin_cs = 10;
    p.pin_rst = -1;
    p.pin_busy = -1;
    p.panel_width = 240;
    p.panel_height = 240;
    p.readable = false;
    p.invert = true;
    panel.config(p);

    auto l = light.config();
    l.pin_bl = 3;
    l.freq = 5000;
    l.pwm_channel = 0;
    light.config(l);
    panel.setLight(&light);
    setPanel(&panel);
  }
};

class Touch {
  static constexpr int SDA_PIN = 4, SCL_PIN = 5, INT_PIN = 0, RST_PIN = 1;
  static constexpr uint8_t ADDR = 0x15;

 public:
  void begin() {
    pinMode(INT_PIN, INPUT_PULLUP);
    pinMode(RST_PIN, OUTPUT);
    digitalWrite(RST_PIN, LOW);
    delay(20);
    digitalWrite(RST_PIN, HIGH);
    delay(80);
    Wire.begin(SDA_PIN, SCL_PIN, 400000);
  }

  bool read(int &x, int &y) {
    Wire.beginTransmission(ADDR);
    Wire.write(0x02);
    if (Wire.endTransmission() != 0) return false;
    if (Wire.requestFrom(ADDR, (uint8_t)5) != 5) return false;
    uint8_t r[5];
    for (auto &b : r) b = Wire.read();
    if ((r[0] & 0x0F) == 0) return false;
    x = ((r[1] & 0x0F) << 8) | r[2];
    y = ((r[3] & 0x0F) << 8) | r[4];
    return true;
  }
};
