#include "aquarium_ui.h"

#include <Arduino_GFX_Library.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <iterator>

namespace aquarium {
namespace {

constexpr Pixel kInk = RGB565(225, 248, 239);
constexpr Pixel kMuted = RGB565(154, 197, 187);
constexpr Pixel kDeep = RGB565(8, 29, 39);
constexpr Pixel kLine = RGB565(30, 68, 76);
constexpr Pixel kMint = RGB565(127, 225, 182);
constexpr Pixel kAmber = RGB565(255, 201, 118);
constexpr Pixel kRose = RGB565(245, 156, 160);

class Painter : public Arduino_GFX {
 public:
  Painter() : Arduino_GFX(kWidth, kHeight) {
    setTextWrap(false);
    setUTF8Print(true);
    setFont(u8g2_font_unifont_h_chinese4);
  }
  bool begin(int32_t) override { return true; }
  void writePixelPreclipped(int16_t x, int16_t y, uint16_t color) override {
    pixels[y * kWidth + x] = color;
  }
  void writeFillRectPreclipped(int16_t x, int16_t y, int16_t w, int16_t h,
                              uint16_t color) override {
    for (int i = 0; i < h; ++i) std::fill_n(pixels + (y + i) * kWidth + x, w, color);
  }
  void text(int x, int baseline, const char* handle, Pixel color = kInk) {
    setTextColor(color);
    setCursor(x, baseline);
    print(handle);
  }
  void arrow(int x, int y, bool left, Pixel color = kInk) {
    const int dx = left ? -1 : 1;
    drawLine(x - dx * 4, y - 5, x + dx, y, color);
    drawLine(x + dx, y, x - dx * 4, y + 5, color);
  }
  void book() {
    drawRoundRect(215, 4, 19, 16, 2, kMint);
    drawFastVLine(224, 6, 12, kMint);
    drawFastHLine(218, 9, 4, kMint);
    drawFastHLine(226, 9, 4, kMint);
  }
  void battery(const BatteryStatus& value) {
    const bool measured = value.present && value.percent >= 0 && value.percent <= 100;
    const Pixel outline = measured ? kMuted : kLine;
    drawRoundRect(157, 7, 24, 10, 2, outline);
    drawFastVLine(181, 10, 4, outline);
    if (measured && value.percent > 0) {
      const int width = std::max(1, 20 * value.percent / 100);
      fillRect(159, 9, width, 6, value.percent <= 20 ? kAmber : kMint);
    }
  }
  void fishCount(unsigned count) {
    char label[4];
    std::snprintf(label, sizeof(label), "%u", std::min(count, 8u));
    text(191, 17, label, kMuted);
    fillEllipse(204, 12, 3, 2, kMuted);
    fillTriangle(201, 12, 199, 9, 199, 15, kMuted);
  }
  Pixel* pixels = nullptr;
};

const char* eventName(const Event& event) {
  switch (event.kind) {
    case EventKind::kAdopted: return "领养";
    case EventKind::kFed: return "喂食";
    case EventKind::kBorn:
      if (event.fish.colors.origin == ColorOrigin::kMixed) return "混色幼鱼";
      if (event.fish.colors.origin == ColorOrigin::kNew) return "新色幼鱼";
      return "出生";
    case EventKind::kAge: return "寿终";
    case EventKind::kHunger: return "饥饿死亡";
    case EventKind::kIllness: return "病逝";
    case EventKind::kNamed: return "取名";
    case EventKind::kColor: return "初显色";
    case EventKind::kHundredDays: return "满百日";
    case EventKind::kFirstChild: return "首条幼鱼";
  }
  return "";
}

Pixel eventColor(EventKind kind) {
  if (isDeath(kind)) return kRose;
  return kind == EventKind::kFed ? kAmber : kMint;
}

const char* healthName(Health health) {
  switch (health) {
    case Health::kWell: return "健康";
    case Health::kIll: return "身体不适";
    case Health::kCritical: return "重病";
    case Health::kRecovering: return "恢复中";
  }
  return "";
}

const char* moodName(Temperament mood) {
  switch (mood) {
    case Temperament::kBold: return "胆大";
    case Temperament::kCautious: return "胆小";
    case Temperament::kHomebody: return "恋家";
  }
  return "";
}

const Resident* liveFish(const Tank& tank, uint32_t id) {
  for (int i = 0; i < tank.count; ++i)
    if (tank.fish[i].id == id) return &tank.fish[i];
  return nullptr;
}

constexpr const char* kNames[] = {
    "小蓝", "橘子", "月牙", "小点", "豆豆", "霞光",
    "星星", "阿尾", "团团", "泡泡", "米粒", "",
};

tm localTime(Instant at) {
  const time_t t = at + kZone;
  tm out{};
  gmtime_r(&t, &out);
  return out;
}

}  // namespace

void AquariumUi::paint(Pixel* pixels, const KeeperView& view, const BatteryStatus& battery,
                       uint32_t now, bool reserve_notice) {
  static Painter p;
  p.pixels = pixels;
  char str[48];
  if (reserve_notice) {
    p.fillRoundRect(51, 96, 138, 50, 4, kDeep);
    p.drawRoundRect(51, 96, 138, 50, 4, kAmber);
    p.text(88, 116, "电量低", kAmber);
    p.text(73, 136, "即将关机保时", kInk);
    return;
  }
  if (page_ == Page::kTank) {
    if (tankHeaderVisible(now)) {
      p.fillRect(0, 0, kWidth, 23, kDeep);
      p.drawFastHLine(0, 23, kWidth, kLine);
      if (view.clock) {
        const auto t = localTime(view.now);
        std::snprintf(str, sizeof(str), "%02d:%02d", t.tm_hour, t.tm_min);
      } else {
        std::snprintf(str, sizeof(str), "--:--");
      }
      p.text(9, 17, str);
      if (view.storage == Storage::kChecking) {
        p.text(58, 17, "正在读卡", kMuted);
      } else if (view.storage != Storage::kReady) {
        p.text(58, 17, view.storage == Storage::kMissing ? "卡未就绪" : "存档异常", kAmber);
      } else if (!view.clock) {
        p.text(58, 17, "待校时", kAmber);
      } else if (!view.tank.count) {
        p.text(58, 17, "空缸", kMuted);
      } else if (view.tank.fed) {
        p.text(58, 17, "今日已喂", kMint);
      } else if (hungry(view.tank)) {
        p.text(58, 17, "饥饿", kAmber);
        if (localHour(view.now) < 20) p.text(94, 17, "20:00", kAmber);
      } else {
        p.text(58, 17, "今日待喂", kAmber);
      }
      p.battery(battery);
      p.fishCount(view.tank.count);
      p.book();
    }
    if (view.tank.pair.due) {
      p.fillRoundRect(86, 217, 68, 20, 4, kDeep);
      p.text(96, 232, "结伴中", kMint);
    }
    if (!view.tank.count && view.storage == Storage::kReady && view.clock) {
      p.fillRoundRect(69, 108, 102, 35, 4, kDeep);
      p.drawRoundRect(69, 108, 102, 35, 4, kMint);
      p.drawFastHLine(86, 125, 9, kMint);
      p.drawFastVLine(90, 121, 9, kMint);
      p.text(103, 132, "领养", kMint);
    }
    return;
  }

  p.fillScreen(kDeep);
  p.arrow(14, 14, true);
  p.drawFastHLine(0, 27, kWidth, kLine);
  if (page_ == Page::kName) {
    p.text(31, 21, "给小鱼取名", kMint);
    for (unsigned i = 0; i < std::size(kNames); ++i) {
      const int x = 12 + i % 2 * 110, y = 39 + i / 2 * 30;
      p.drawRoundRect(x, y, 106, 25, 4, kLine);
      p.text(x + 11, y + 19, *kNames[i] ? kNames[i] : "清除名字",
             *kNames[i] ? kInk : kMuted);
    }
    return;
  }
  if (page_ == Page::kDiary) {
    p.text(31, 21, "鱼缸日志", kMint);
    if (view.page != diary_page_) {
      p.text(14, 53, "读取中", kMuted);
      return;
    }
    if (!view.history_loaded || !view.history.count)
      p.text(14, 53, view.history_loaded ? "还没有记录" : "记录不可用", kMuted);
    for (int i = 0; i < view.history.count; ++i) {
      const auto& event = view.history.rows[i];
      const auto t = localTime(event.at);
      const int y = 44 + 36 * i;
      p.text(10, y, eventName(event), eventColor(event.kind));
      if (event.fish.id) {
        std::snprintf(str, sizeof(str), "#%lu", static_cast<unsigned long>(event.fish.id));
        p.text(87, y, event.fish.name[0] ? event.fish.name.data() : str);
        p.arrow(226, y + 2, false, kMuted);
      }
      std::snprintf(str, sizeof(str), "%04d/%02d/%02d %02d:%02d", t.tm_year + 1900,
                    t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
      p.text(10, y + 15, str, kMuted);
      p.drawFastHLine(10, y + 19, kWidth - 20, kLine);
    }
    if (diary_page_) p.arrow(69, 222, true, kMint);
    if (view.history.older) p.arrow(171, 222, false, kMint);
    std::snprintf(str, sizeof(str), "%u", diary_page_ + 1);
    p.text(115, 228, str, kMuted);
    return;
  }

  const auto* live = liveFish(view.tank, selected_.id);
  Instant death = selected_death_;
  const auto& record = view.fish_record;
  if (record.fish.id == selected_.id && isDeath(record.kind))
    death = record.at;
  const auto& fish = live ? *live : record.fish.id == selected_.id ? record.fish : selected_;
  std::snprintf(str, sizeof(str), "小鱼 #%lu", static_cast<unsigned long>(selected_.id));
  p.text(31, 21, fish.name[0] ? fish.name.data() : str, kMint);
  if (live && view.storage == Storage::kReady && view.clock) {
    p.drawLine(181, 17, 188, 10, kMint);
    p.drawLine(181, 18, 188, 11, kMint);
    p.text(196, 21, "取名", kMint);
  }
  p.text(16, 52, "年龄", kMuted);
  const auto until = death ? death : std::max(view.now, view.tank.through);
  std::snprintf(str, sizeof(str), "%ld 天", static_cast<long>(
      std::max(Instant{0}, until - selected_.born) / kDay));
  p.text(92, 52, str);
  p.text(151, 52, "性别", kMuted);
  p.text(194, 52, fish.isMale() ? "雄鱼" : "雌鱼");
  p.text(16, 77, "编号 / 代", kMuted);
  std::snprintf(str, sizeof(str), "#%lu / %u",
                static_cast<unsigned long>(fish.id), fish.generation);
  p.text(92, 77, str);
  p.text(16, 102, "性格", kMuted);
  p.text(92, 102, moodName(temperament(view.tank.seed, fish.id)), kMint);
  p.text(16, 127, "父母", kMuted);
  if (selected_.first_parent) {
    std::snprintf(str, sizeof(str), "#%lu / #%lu",
        static_cast<unsigned long>(selected_.first_parent),
        static_cast<unsigned long>(selected_.second_parent));
    p.text(92, 127, str);
  } else {
    p.text(92, 127, "未知", kMuted);
  }
  p.text(16, 152, "出生", kMuted);
  const auto born = localTime(selected_.born);
  std::snprintf(str, sizeof(str), "%04d/%02d/%02d", born.tm_year + 1900,
                born.tm_mon + 1, born.tm_mday);
  p.text(92, 152, str);
  if (death) {
    const auto died = localTime(death);
    std::snprintf(str, sizeof(str), "%04d/%02d/%02d", died.tm_year + 1900,
                  died.tm_mon + 1, died.tm_mday);
    p.text(16, 177, "死亡", kRose);
    p.text(92, 177, str);
  } else {
    p.text(16, 177, "状态", kMuted);
    p.text(92, 177, healthName(fish.health),
           fish.health == Health::kCritical ? kRose : fish.health == Health::kIll ? kAmber : kMint);
  }
  constexpr const char* patterns[] = {"双纹", "环纹", "斑点"};
  const auto until_color = fish.legacy_growth ? growingFor(fish) / 4 :
      growingFor(fish) ? kColorTime : 0;
  p.text(16, 202, "尾纹", kMuted);
  p.text(92, 202, until - fish.born < until_color ? "未显色" : patterns[fish.tail]);
  if (fish.colors.body) {
    p.text(16, 227, "配色", kMuted);
    p.text(92, 227, fish.colors.origin == ColorOrigin::kNew ? "新颜色" :
        fish.colors.origin == ColorOrigin::kMixed ? "双亲混色" : "继承配色", kMint);
  }
}

void AquariumUi::tap(int x, int y, const KeeperView& view, Scene& scene, uint32_t now) {
  const bool header_was_visible = tankHeaderVisible(now);
  noteInteraction(now);
  if (page_ == Page::kName) {
    if (x < 55 && y < 34) {
      page_ = Page::kFish;
    } else if (x >= 12 && x < 228 && y >= 39 && y < 219 &&
               (x - 12) % 110 < 106 && (y - 39) % 30 < 25) {
      const int index = (y - 39) / 30 * 2 + (x - 12) / 110;
      if (sendName(selected_.id, kNames[index])) page_ = Page::kFish;
    }
    return;
  }
  if (page_ == Page::kFish) {
    if (x < 55 && y < 34) page_ = fish_back_;
    else if (x >= 177 && y < 34 && liveFish(view.tank, selected_.id) &&
             view.storage == Storage::kReady && view.clock) page_ = Page::kName;
    return;
  }
  if (page_ == Page::kDiary) {
    if (x < 54 && y < 34) {
      page_ = Page::kTank;
    } else if (y >= 211 && view.page == diary_page_) {
      if (x < 103 && diary_page_ && sendAction(Action::kHistory, diary_page_ - 1))
        --diary_page_;
      if (x > 137 && view.history.older && sendAction(Action::kHistory, diary_page_ + 1))
        ++diary_page_;
    } else if (view.page == diary_page_ && view.history_loaded &&
               y >= 28 && y < 28 + 36 * view.history.count) {
      const auto& event = view.history.rows[(y - 28) / 36];
      if (event.fish.id) {
        selected_ = event.fish;
        sendAction(Action::kFish, selected_.id);
        selected_death_ = isDeath(event.kind) ? event.at : 0;
        fish_back_ = Page::kDiary;
        page_ = Page::kFish;
      }
    }
    return;
  }
  if (header_was_visible && x >= 212 && y < 32 && sendAction(Action::kHistory, 0)) {
    diary_page_ = 0;
    page_ = Page::kDiary;
  } else if (view.tank.count == 0 && view.clock && view.storage == Storage::kReady &&
             x >= 69 && x <= 171 && y >= 108 && y <= 143) {
    sendAction(Action::kAdopt);
  } else if (y >= 24) {
    const uint32_t id = scene.fishAt(x, y);
    if (const auto* fish = liveFish(view.tank, id)) {
      selected_ = *fish;
      sendAction(Action::kFish, selected_.id);
      selected_death_ = 0;
      fish_back_ = Page::kTank;
      page_ = Page::kFish;
    } else {
      scene.tapWater(x, y);
    }
  }
}

}  // namespace aquarium
