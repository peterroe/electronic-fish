#include <Arduino.h>
#include "../board_config.h"

#include <Arduino_GFX_Library.h>
#if __has_include(<TouchDrv.hpp>)
#include <TouchDrv.hpp>
#else
#include <TouchDrvCSTXXX.hpp>
#endif
#include <Wire.h>
#include <XPowersLib.h>
#include <driver/rtc_io.h>
#include <esp_heap_caps.h>
#include <esp_sleep.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "aquarium_ui.h"
#include "button.h"
#include "scene.h"

namespace {

using aquarium::Pixel;
constexpr int kScale = 2;
constexpr int kTileWidth = 12;
constexpr int kTileHeight = 8;
constexpr uint32_t kBatteryPollMs = 5000;
constexpr uint8_t kBatteryIdleBrightness = 105;
constexpr uint32_t kStandbyServiceMs = 240;
constexpr uint32_t kShutdownRetryMs = 5000;
constexpr uint64_t kBootWake = uint64_t{1} << board::kBootButton;
constexpr uint64_t kKeyWake = uint64_t{1} << board::kKeyButton;
static_assert(aquarium::kWidth * kScale == board::kScreenWidth);
static_assert(aquarium::kHeight * kScale == board::kScreenHeight);
static_assert(aquarium::kWidth % kTileWidth == 0 &&
              aquarium::kHeight % kTileHeight == 0);

Arduino_ESP32QSPI bus(board::kLcdChipSelect, board::kLcdClock,
                     board::kLcdSdio0, board::kLcdSdio1, board::kLcdSdio2,
                     board::kLcdSdio3);
Arduino_CO5300 display(&bus, board::kLcdReset, 0, board::kScreenWidth,
                       board::kScreenHeight, 0, 0, 0, 0);
XPowersPMU power;
TouchDrvCST92xx touch;
aquarium::Scene scene;
aquarium::AquariumUi ui;
aquarium::KeeperView keeper;
aquarium::BatteryStatus battery;
aquarium::PowerPolicy power_policy;
aquarium::Button key;
aquarium::Button boot;

Pixel* backdrop = nullptr;
Pixel* current = nullptr;
Pixel* previous = nullptr;
Pixel* strip = nullptr;
bool full_refresh = true;
bool screen_on = true;
bool ready = false;
bool power_ready = false, battery_sampled = false;
bool standby_ready = false, shutdown_attempted = false;
bool touch_ready = false, touch_held = false;
uint8_t screen_brightness = 0;
uint32_t last_touch_poll = 0;
uint32_t last_battery_poll = 0;
uint32_t last_standby_service = 0, last_shutdown_attempt = 0;
uint32_t standby_count = 0;
uint64_t standby_total_ms = 0;
esp_err_t standby_error = ESP_OK;
unsigned seen_feed = 0;
aquarium::Light light = aquarium::Light::kDay;
uint32_t last_frame_us = 0;
uint32_t frames = 0;
uint32_t render_us = 0;

bool allocateBuffers() {
  const auto sceneBuffer = [] {
    return static_cast<Pixel*>(heap_caps_malloc(
        aquarium::kPixelCount * sizeof(Pixel), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  };
  backdrop = sceneBuffer();
  current = sceneBuffer();
  previous = sceneBuffer();
  strip = static_cast<Pixel*>(heap_caps_malloc(
      board::kScreenWidth * kTileHeight * kScale * sizeof(Pixel),
      MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  return backdrop && current && previous && strip;
}

bool tileChanged(int x, int y) {
  if (full_refresh) return true;
  for (int row = 0; row < kTileHeight; ++row) {
    const int offset = (y + row) * aquarium::kWidth + x;
    if (std::memcmp(current + offset, previous + offset,
                    kTileWidth * sizeof(Pixel)) != 0) {
      return true;
    }
  }
  return false;
}

void pushStrip(int x, int y, int width) {
  const int out_width = width * kScale;
  for (int row = 0; row < kTileHeight; ++row) {
    const Pixel* src = current + (y + row) * aquarium::kWidth + x;
    Pixel* out = strip + row * kScale * out_width;
    for (int col = 0; col < width; ++col) {
      out[col * 2] = out[col * 2 + 1] = src[col];
    }
    std::memcpy(out + out_width, out, out_width * sizeof(Pixel));
  }
  display.draw16bitRGBBitmap(x * kScale, y * kScale, strip, out_width,
                             kTileHeight * kScale);
}

void drawFrame() {
  const uint32_t started = micros();
  scene.draw(current, backdrop);
  ui.paint(current, keeper, battery, millis(), power_policy.reservePending());
  // Merge neighboring dirty tiles into one screen write.
  for (int y = 0; y < aquarium::kHeight; y += kTileHeight) {
    int begin = -1;
    for (int x = 0; x <= aquarium::kWidth; x += kTileWidth) {
      if (x < aquarium::kWidth && tileChanged(x, y)) {
        if (begin < 0) begin = x;
      } else if (begin >= 0) {
        pushStrip(begin, y, x - begin);
        begin = -1;
      }
    }
  }
  std::swap(current, previous);
  full_refresh = false;
  ++frames;
  render_us = micros() - started;
}

void setBrightness(uint8_t brightness) {
  if (screen_brightness == brightness) return;
  screen_brightness = brightness;
  display.setBrightness(brightness);
}

void setScreenOn(bool on) {
  if (screen_on == on) return;
  screen_on = on;
  if (on) {
    display.displayOn();
    setBrightness(board::kDisplayBrightness);
    full_refresh = true;
    last_frame_us = micros() - aquarium::kAquariumFrameUs;
    power_policy.noteActivity(millis());
  } else {
    ui.hideTankHeader();
    setBrightness(0);
    display.displayOff();
    touch_held = false;
    last_standby_service = millis();
  }
}

void pressBoot() {
  setScreenOn(!screen_on);
  if (screen_on) ui.noteInteraction(millis());
}

void feed() {
  setScreenOn(true);
  power_policy.noteActivity(millis());
  aquarium::sendAction(aquarium::Action::kFeed);
}

bool initPower() {
  Wire.begin(board::kI2cSda, board::kI2cScl);
  if (!power.begin(Wire, AXP2101_SLAVE_ADDRESS, board::kI2cSda,
                   board::kI2cScl)) {
    Serial.println("[fish] AXP2101 not found");
    return false;
  }
  power.setPowerKeyPressOnTime(XPOWERS_POWERON_128MS);
  power.setPowerKeyPressOffTime(XPOWERS_POWEROFF_6S);
  power.enableLongPressShutdown();
  power.setLongPressPowerOFF();
  power.setChargeTargetVoltage(3);
  power.enableBattDetection();
  power.enableBattVoltageMeasure();
  return true;
}

// One status read gives a consistent battery/USB sample; an I2C error cannot request shutdown.
aquarium::BatteryStatus readBattery() {
  aquarium::BatteryStatus sample;
  uint8_t status[2];
  if (power.readRegister(XPOWERS_AXP2101_STATUS1, status, sizeof(status)) < 0) return sample;
  sample.usb = (status[0] & (1u << 5)) != 0;
  sample.present = (status[0] & (1u << 3)) != 0;
  sample.charging = sample.present && (status[1] >> 5) == 1;
  const int percent = sample.present ? power.readRegister(XPOWERS_AXP2101_BAT_PERCENT_DATA) : -1;
  sample.percent = percent >= 0 && percent <= 100 ? percent : -1;
  return sample;
}

void pollBattery(uint32_t now) {
  if (!power_ready || (battery_sampled && now - last_battery_poll < kBatteryPollMs) ||
      !aquarium::tryLockBus()) return;
  battery_sampled = true;
  last_battery_poll = now;
  battery = readBattery();
  aquarium::unlockBus();
  power_policy.observeBattery(battery, now);
  if (!power_policy.reservePending()) shutdown_attempted = false;
}

void initStandby() {
  // Both active-low buttons have external pull-ups and are RTC GPIOs on this board.
  standby_error = esp_sleep_enable_ext1_wakeup_io(kBootWake | kKeyWake, ESP_EXT1_WAKEUP_ANY_LOW);
  standby_ready = standby_error == ESP_OK;
}

void tryReserveShutdown(uint32_t now) {
  if (!power_policy.reserveDue(now, screen_on) ||
      (shutdown_attempted && now - last_shutdown_attempt < kShutdownRetryMs) ||
      !aquarium::tryPauseKeeper()) return;
  if (aquarium::tryLockBus()) {
    battery = readBattery();
    if (aquarium::lowBatteryReserve(battery)) {
      shutdown_attempted = true;
      last_shutdown_attempt = now;
      // Shut down the main rails; AXP2101 leaves RTC power supplied.
      power.shutdown();
    } else {
      power_policy.observeBattery(battery, now);
      shutdown_attempted = false;
    }
    aquarium::unlockBus();
  }
  aquarium::resumeKeeper();
}

void tryStandby(uint32_t now) {
  if (!standby_ready || !power_policy.canStandby(battery, screen_on) ||
      now - last_standby_service < kStandbyServiceMs ||
      digitalRead(board::kBootButton) == LOW || digitalRead(board::kKeyButton) == LOW ||
      !aquarium::tryPauseKeeper()) return;
  if (!aquarium::tryLockBus()) {
    aquarium::resumeKeeper();
    return;
  }
  const auto current_power = readBattery();
  aquarium::unlockBus();
  if (!aquarium::batteryOnly(current_power) || aquarium::lowBatteryReserve(current_power)) {
    battery = current_power;
    last_standby_service = millis();
    aquarium::resumeKeeper();
    return;
  }
  standby_error = esp_sleep_enable_timer_wakeup(aquarium::kStandbyWakeMs * 1000ULL);
  if (standby_error != ESP_OK) {
    standby_ready = false;
    aquarium::resumeKeeper();
    return;
  }
  const uint32_t started = millis();
  standby_error = esp_light_sleep_start();
  const auto woke_at = millis();
  const auto wake_pins = standby_error == ESP_OK ? esp_sleep_get_ext1_wakeup_status() : 0;
  last_standby_service = woke_at;
  battery_sampled = false;
  for (int pin : {board::kBootButton, board::kKeyButton}) {
    rtc_gpio_deinit(static_cast<gpio_num_t>(pin));
    pinMode(pin, INPUT_PULLUP);
  }
  aquarium::resumeKeeper();
  if (standby_error == ESP_OK) {
    ++standby_count;
    standby_total_ms += static_cast<uint32_t>(woke_at - started);
  }
  if (wake_pins & (kBootWake | kKeyWake)) {
    boot.begin(digitalRead(board::kBootButton) == LOW, woke_at);
    key.begin(digitalRead(board::kKeyButton) == LOW, woke_at);
    if (wake_pins & kKeyWake) feed();
    else pressBoot();
  }
}

void initTouch() {
  touch.setPins(board::kTouchReset, board::kTouchInterrupt);
  touch_ready = touch.begin(Wire, CST92XX_SLAVE_ADDRESS,
                            board::kI2cSda, board::kI2cScl);
  if (touch_ready) {
    touch.setMaxCoordinates(board::kScreenWidth, board::kScreenHeight);
    touch.setSwapXY(true);
    touch.setMirrorXY(true, false);
  }
}

void pollTouch(uint32_t now) {
  if (!touch_ready || !screen_on || now - last_touch_poll < 25 ||
      !aquarium::tryLockBus()) return;
  last_touch_poll = now;
  int16_t x[2]{}, y[2]{};
  const bool down = touch.getPoint(x, y, 1) != 0;
  aquarium::unlockBus();
  if (down || touch_held) power_policy.noteActivity(millis());
  if (down && !touch_held) {
    ui.tap(std::clamp<int>(x[0], 0, board::kScreenWidth - 1) / kScale,
           std::clamp<int>(y[0], 0, board::kScreenHeight - 1) / kScale, keeper, scene, millis());
  } else if (down || touch_held) {
    ui.noteInteraction(millis());
  }
  touch_held = down;
}

void pollKeeper() {
  if (!aquarium::readKeeper(keeper)) return;
  const auto now = keeper.now ? keeper.now : keeper.tank.through;
  scene.setPopulation(keeper.tank, now);
  for (unsigned n = 0; seen_feed != keeper.feed_pulse && n < 3; ++n, ++seen_feed)
    scene.feed();
  seen_feed = keeper.feed_pulse;
  using aquarium::Light;
  const auto hour = aquarium::localHour(now);
  const auto next = !now ? Light::kDay : hour < 6 || hour >= 20 ? Light::kNight :
      hour < 8 ? Light::kDawn : hour >= 17 ? Light::kDusk : Light::kDay;
  if (next != light) {
    light = next;
    scene.makeBackdrop(backdrop, light);
  }
}

void pollSerial() {
  static char line[64];
  static unsigned filled = 0;
  static bool overflow = false;
  for (int count = 0; count < 32; ++count) {
    const int byte = Serial.read();
    if (byte < 0) break;
    if (!filled && !overflow && byte == '?') {
      Serial.printf("[fish] ready=%d screen=%d frames=%lu render_us=%lu "
                    "food=%d eaten=%u key=%d touch=%d card=%u clock=%d now=%lld fish=%u "
                    "fed=%d missed=%u history=%u life=health pair_until=%lld journal=5 "
                    "battery=%d present=%d charging=%d usb=%d hud=%d backup_at=%lld backup_failed=%d "
                    "brightness=%u reserve=%d standby_ready=%d sleeps=%lu sleep_ms=%llu sleep_error=%d\n",
          ready, screen_on, static_cast<unsigned long>(frames),
          static_cast<unsigned long>(render_us), scene.pelletsInWater(),
          scene.pelletsEaten(), digitalRead(board::kKeyButton) == LOW, touch_ready,
          static_cast<unsigned>(keeper.storage), keeper.clock,
          static_cast<long long>(keeper.now), keeper.tank.count,
          keeper.tank.count && keeper.tank.fed, keeper.tank.missed, keeper.history.count,
          static_cast<long long>(keeper.tank.pair.due), battery.percent, battery.present,
          battery.charging, battery.usb, screen_on && ui.tankHeaderVisible(millis()),
          static_cast<long long>(keeper.backup_at), keeper.backup_failed, screen_brightness,
          power_policy.reservePending(), standby_ready, static_cast<unsigned long>(standby_count),
          static_cast<unsigned long long>(standby_total_ms), standby_error);
    } else if (!filled && !overflow && byte == 'f') {
      feed();
    } else if (!filled && !overflow && byte == 'T') {
      line[filled++] = byte;
    } else if (byte == '\n' || byte == '\r') {
      line[filled] = '\0';
      if (!overflow && std::strncmp(line, "TIME ", 5) == 0) {
        char* end;
        const auto epoch = std::strtoll(line + 5, &end, 10);
        if (end == line + 5 || *end ||
            !aquarium::sendAction(aquarium::Action::kSetTime, epoch))
          Serial.println("[fish] TIME ERROR");
      } else if (!overflow && std::strcmp(line, "TEST SD") == 0) {
        aquarium::sendAction(aquarium::Action::kTestCard);
      } else if (!overflow && std::strcmp(line, "ADOPT") == 0) {
        aquarium::sendAction(aquarium::Action::kAdopt);
      } else if (!overflow && std::strcmp(line, "RETRY SD") == 0) {
        aquarium::sendAction(aquarium::Action::kRetryCard);
      } else if (!overflow && std::strncmp(line, "NAME ", 5) == 0) {
        char* end;
        const auto id = std::strtoul(line + 5, &end, 10);
        if (line[5] < '0' || line[5] > '9' || *end != ' ' || id > UINT32_MAX ||
            !aquarium::sendName(id, end + 1))
          Serial.println("[fish] NAME ERROR");
      }
      filled = 0;
      overflow = false;
    } else if (filled < sizeof(line) - 1 && !overflow) {
      line[filled++] = byte;
    } else {
      overflow = true;
    }
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  pinMode(board::kBootButton, INPUT_PULLUP);
  pinMode(board::kKeyButton, INPUT_PULLUP);
  initStandby();
  power_ready = initPower();
  initTouch();
  if (!allocateBuffers() || !display.begin()) {
    Serial.println("[fish] display initialization failed");
    return;
  }
  bus.writeC8D8(0x36, 0xA0);
  display.fillScreen(RGB565_BLACK);
  setBrightness(board::kDisplayBrightness);
  scene.makeBackdrop(backdrop);
  scene.setPopulation(keeper.tank, 0);
  ui.noteInteraction(millis());
  power_policy.noteActivity(millis());
  drawFrame();
  last_frame_us = micros();
  const uint32_t now = millis();
  boot.begin(digitalRead(board::kBootButton) == LOW, now);
  key.begin(digitalRead(board::kKeyButton) == LOW, now);
  ready = aquarium::startKeeper();
  Serial.println(ready ? "[fish] Aquarium ready" : "[fish] Keeper initialization failed");
}

void loop() {
  pollSerial();
  if (ready) {
    const uint32_t now = millis();
    pollKeeper();
    pollBattery(now);
    if (boot.pressed(digitalRead(board::kBootButton) == LOW, now)) pressBoot();
    if (key.pressed(digitalRead(board::kKeyButton) == LOW, millis())) feed();
    pollTouch(now);
    const uint32_t frame_now = millis();
    if (screen_on) {
      const bool dim = !power_policy.reservePending() && power_policy.shouldDim(battery, frame_now);
      setBrightness(dim ? kBatteryIdleBrightness : board::kDisplayBrightness);
      const uint32_t frame_us = micros();
      const uint32_t elapsed = frame_us - last_frame_us;
      if (elapsed >= aquarium::kAquariumFrameUs) {
        last_frame_us = frame_us;
        scene.step(std::min(elapsed, uint32_t{66000}) / 1000000.0f);
        drawFrame();
      }
    }
    tryReserveShutdown(millis());
    tryStandby(millis());
  }
  delay(ready && screen_on ? 1 : 4);
}
