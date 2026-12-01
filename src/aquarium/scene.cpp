#include "scene.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>

namespace aquarium {
namespace {

struct Point {
  float x, y;
};

constexpr Pixel rgb(unsigned r, unsigned g, unsigned b) {
  return bodyRgb(r, g, b);
}

class Canvas {
 public:
  explicit Canvas(Pixel* pixels) : pixels_(pixels) {}

  void span(int y, int left, int right, Pixel color) {
    if (y < 0 || y >= kHeight) return;
    left = std::max(0, left);
    right = std::min(kWidth - 1, right);
    if (left <= right) {
      std::fill_n(pixels_ + y * kWidth + left, right - left + 1, color);
    }
  }

  void dot(float x, float y, Pixel color) {
    const int row = std::lround(y);
    const int col = std::lround(x);
    span(row, col, col, color);
  }

  void oval(float x, float y, float rx, float ry, Pixel color) {
    const int top = std::max(0, static_cast<int>(std::ceil(y - ry)));
    const int bottom = std::min(kHeight - 1, static_cast<int>(y + ry));
    for (int row = top; row <= bottom; ++row) {
      const float d = (row - y) / ry;
      const float half_width = rx * std::sqrt(std::max(0.0f, 1 - d * d));
      span(row, std::ceil(x - half_width), std::floor(x + half_width), color);
    }
  }

  void line(Point a, Point b, Pixel color) {
    const int steps = std::max(1.0f, std::ceil(
        std::max(std::abs(b.x - a.x), std::abs(b.y - a.y))));
    for (int i = 0; i <= steps; ++i) {
      const float t = static_cast<float>(i) / steps;
      dot(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, color);
    }
  }

  void polygon(std::initializer_list<Point> points, Pixel color) {
    float top = kHeight, bottom = -1;
    for (const Point p : points) {
      top = std::min(top, p.y);
      bottom = std::max(bottom, p.y);
    }
    const int last = std::min(kHeight - 1, static_cast<int>(bottom));
    for (int y = std::max(0, static_cast<int>(std::ceil(top))); y <= last; ++y) {
      // The scene uses only small polygons; sort their scan-line crossings.
      float crossings[16];
      int count = 0;
      Point a = *(points.end() - 1);
      for (const Point b : points) {
        if ((a.y > y) != (b.y > y)) {
          const float x = a.x + (b.x - a.x) * (y - a.y) / (b.y - a.y);
          int i = count++;
          for (; i > 0 && crossings[i - 1] > x; --i) {
            crossings[i] = crossings[i - 1];
          }
          crossings[i] = x;
        }
        a = b;
      }
      for (int i = 1; i < count; i += 2) {
        span(y, std::ceil(crossings[i - 1]), std::floor(crossings[i]), color);
      }
    }
  }

 private:
  Pixel* pixels_;
};

void frond(Canvas& c, float x, float y, float height, float bend, float width,
           Pixel edge, Pixel light) {
  Point tip{}, mid{};
  for (int i = 16; i >= 0; --i) {
    const float t = i / 16.0f;
    const Point center{x + bend * t * t, y - height * t};
    c.oval(center.x, center.y, 0.65f + width * std::sin(t * 3.14159f),
           1 + height / 18, edge);
    if (i == 16) tip = center;
    if (i == 8) mid = {center.x - 1, center.y};
  }
  c.line({x - 1, y}, mid, light);
  c.line(mid, {tip.x - 1, tip.y + 2}, light);
}

struct Palette {
  Pixel edge, shade, body, light, glint, fin, fin_light;
};

constexpr Palette kPalettes[] = {
    {rgb(101, 32, 61), rgb(186, 62, 73), kBaseBodyColors[0],
     rgb(255, 186, 84), rgb(255, 231, 159), rgb(170, 58, 91),
     rgb(247, 105, 103)},
    {rgb(19, 63, 101), rgb(20, 114, 145), kBaseBodyColors[1],
     rgb(117, 229, 202), rgb(210, 255, 222), rgb(68, 109, 173),
     rgb(112, 155, 224)},
    {rgb(88, 46, 105), rgb(145, 66, 145), kBaseBodyColors[2],
     rgb(255, 177, 188), rgb(255, 221, 212), rgb(157, 76, 146),
     rgb(229, 128, 178)},
};

Pixel muted(Pixel color) {
  return rgb(((color >> 11) * 8 + 82) / 2,
             (((color >> 5) & 63) * 4 + 120) / 2,
             ((color & 31) * 8 + 126) / 2);
}

Pixel blend(Pixel a, Pixel b, float amount) {
  const auto channel = [&](int shift, int mask) {
    const int low = (a >> shift) & mask, high = (b >> shift) & mask;
    return static_cast<Pixel>(std::lround(low + (high - low) * amount)) << shift;
  };
  return channel(11, 31) | channel(5, 63) | channel(0, 31);
}

Palette fishPalette(int base, const ColorGene& colors) {
  if (!colors.body) return kPalettes[base];
  constexpr Pixel shadow = rgb(22, 30, 57), glow = rgb(255, 244, 215);
  const auto accent = colors.accent ? colors.accent : colors.body;
  const auto middle = colors.accent ? blend(colors.body, accent, 0.5f) : accent;
  return {
      blend(middle, shadow, 0.65f),
      blend(accent, shadow, colors.accent ? 0.13f : 0.31f),
      colors.body,
      blend(colors.body, glow, 0.31f),
      blend(middle, glow, 0.73f),
      blend(middle, shadow, 0.24f),
      blend(accent, glow, 0.21f),
  };
}

constexpr float kTapResponseTime = 2.4f;
constexpr float kRippleTime = 0.82f;
constexpr float kTailCycle = 6.2831853f;
constexpr float kTailCruiseMaxRate = 7.8f;  // Radians per second.
constexpr float kTailSprintMaxRate = 6.0f * kTailCycle;

void drawTapRipple(Pixel* frame, const Pixel* water, float cx, float cy, float age) {
  const float progress = age / kRippleTime;
  const float fade = 1 - progress;
  const float radius = 3 + 19 * (1 - fade * fade);
  const float strength = 0.65f * fade;
  constexpr float squash = 0.43f;
  const float extent = radius + 2;
  const int left = std::max(0, static_cast<int>(std::floor(cx - extent)));
  const int right = std::min(kWidth - 1, static_cast<int>(std::ceil(cx + extent)));
  const int top = std::max(24, static_cast<int>(std::floor(cy - extent * squash)));
  const int bottom = std::min(kHeight - 1, static_cast<int>(std::ceil(cy + extent * squash)));
  for (int y = top; y <= bottom; ++y) {
    const float dy = (y - cy) / squash;
    for (int x = left; x <= right; ++x) {
      const float dx = x - cx;
      const float distance = std::sqrt(dx * dx + dy * dy);
      const float wave = distance - radius;
      const float crest = std::max(0.0f, 1 - std::abs(wave) / 1.6f);
      const float trough = std::max(0.0f, 1 - std::abs(wave + 1.6f) / 1.7f);
      const float echo = progress > 0.16f
          ? 0.26f * std::max(0.0f, 1 - std::abs(distance - radius * 0.65f) / 1.3f)
          : 0.0f;
      if (crest == 0 && trough == 0 && echo == 0) continue;

      // Shade the same surface unevenly, as if the crest were catching overhead light.
      const float light = 0.62f - 0.24f * dy / std::max(1.0f, distance);
      const int index = y * kWidth + x;
      const int displaced = std::clamp(y + (wave < 0 ? 1 : -1), 24, kHeight - 1);
      const auto bent = blend(water[index], water[displaced * kWidth + x],
                              std::max(crest, trough) * strength);
      const auto shade = blend(bent, rgb(7, 38, 51), trough * strength * 0.5f);
      frame[index] = blend(shade, rgb(147, 223, 209), (crest + echo) * strength * light);
    }
  }
}

float finPeak(bool male, float growth) {
  return male ? 8 * std::max(0.0f, 2 * growth - 1) : 0.0f;
}

void drawFish(Canvas& c, float x, float y, float size, int facing, float pitch,
              float swim, const Palette& p, uint8_t pattern, float markings, float fin_peak) {
  const auto at = [&](float u, float v) {
    return Point{x + u * size * facing, y + (v + u * pitch) * size};
  };
  const auto oval = [&](float u, float v, float rx, float ry, Pixel color) {
    const Point point = at(u, v);
    c.oval(point.x, point.y, rx * size, ry * size, color);
  };

  const float wave = std::sin(swim);
  const float tail_x = -43 + 7 * std::cos(swim);
  const float tail_y = 3.5f * wave;
  c.polygon({at(-16, -4), at(-28, -9), at(tail_x + 3, tail_y - 16),
             at(tail_x, tail_y - 11), at(tail_x + 5, tail_y),
             at(tail_x - 1, tail_y + 12), at(tail_x + 4, tail_y + 15),
             at(-28, 9), at(-15, 5)}, p.edge);
  c.polygon({at(-17, -2), at(-29, -7), at(tail_x + 3, tail_y - 12),
             at(tail_x + 7, tail_y), at(tail_x + 2, tail_y + 11),
             at(-28, 7), at(-17, 3)}, p.fin);
  if (markings > 0) {
    const auto color = blend(p.fin, p.fin_light, markings);
    if (pattern == 0) {
      c.line(at(-22, 0), at(tail_x + 5, tail_y - 8), color);
      c.line(at(-22, 2), at(tail_x + 4, tail_y + 8), color);
    } else if (pattern == 1) {
      c.line(at(tail_x + 8, tail_y - 8), at(tail_x + 15, tail_y), color);
      c.line(at(tail_x + 15, tail_y), at(tail_x + 8, tail_y + 8), color);
    } else {
      oval(tail_x + 7, tail_y - 6, 1.7f, 1.6f, color);
      oval(tail_x + 12, tail_y, 1.7f, 1.6f, color);
      oval(tail_x + 7, tail_y + 6, 1.7f, 1.6f, color);
    }
  }

  c.polygon({at(-19, -5), at(-17, -12), at(-18, -15), at(-13, -17 - fin_peak),
             at(-8, -16 - fin_peak * 0.4f),
             at(1, -13), at(6, -6)}, p.edge);
  c.polygon({at(-17, -6), at(-15, -12), at(-16, -14), at(-13, -15 - fin_peak),
             at(-8, -14 - fin_peak * 0.4f),
             at(0, -11), at(2, -6)}, p.fin_light);
  c.polygon({at(-16, 6), at(4, 7), at(-1, 13), at(-11, 17 + wave),
             at(-19, 15), at(-16, 11)}, p.edge);
  c.polygon({at(-14, 8), at(0, 8), at(-3, 12), at(-12, 15 + wave),
             at(-17, 14)}, p.fin);

  c.polygon({at(-24, -3), at(-16, -8), at(-9, -11), at(2, -12),
             at(10, -10), at(17, -6), at(21, -1), at(20, 4),
             at(14, 8), at(6, 11), at(-7, 10), at(-18, 6),
             at(-24, 3)}, p.edge);
  c.polygon({at(-22, -2), at(-15, -7), at(-8, -10), at(2, -11),
             at(10, -9), at(16, -5), at(20, -1), at(18, 4),
             at(12, 7), at(5, 10), at(-7, 9), at(-17, 5),
             at(-22, 2)}, p.body);
  c.polygon({at(-22, 1), at(-12, 4), at(1, 6), at(11, 5), at(19, 2),
             at(17, 5), at(9, 8), at(5, 10), at(-7, 9), at(-17, 5)},
            p.shade);
  c.line(at(-14, -6), at(-4, -9), p.light);
  c.line(at(-4, -9), at(4, -9), p.glint);
  c.line(at(4, -9), at(10, -7), p.light);
  for (const Point spot : {Point{-13, -1}, Point{-8, -4}, Point{-3, -2},
                           Point{-8, 1}, Point{-16, -3}}) {
    oval(spot.x, spot.y, 1.2f, 0.75f, p.light);
  }
  c.polygon({at(5, 1), at(0, 6 + wave), at(-8, 7 + 2 * wave),
             at(-6, 3), at(-2, 0)}, p.shade);
  c.line(at(4, 1), at(-5, 5 + wave), p.light);
  oval(12, -3, 4.2f, 4.1f, p.glint);
  oval(13, -3, 3.2f, 3.4f, rgb(19, 21, 37));
  oval(13.5f, -4.1f, 1.1f, 1.0f, rgb(255, 250, 225));
  c.line(at(17, 2), at(20, 1), p.edge);
}

constexpr int kPelletsPerFeeding = 6;
constexpr float kFloor = 219;

}  // namespace

void Scene::makeBackdrop(Pixel* pixels, Light light) const {
  Canvas c(pixels);
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      const int dither = ((x & 1) * 3 + (y & 1) * 2 + ((x ^ y) & 2)) - 2;
      const float t = y / static_cast<float>(kHeight);
      const float ray = x + y * 0.43f;
      const float rays = std::max(0.0f, 1 - std::abs(ray - 65) / 27) +
                         0.8f * std::max(0.0f, 1 - std::abs(ray - 138) / 44) +
                         0.6f * std::max(0.0f, 1 - std::abs(ray - 205) / 16);
      const float halo = std::max(0.0f, 1 - std::abs(x - 114.0f) / 125);
      const float shimmer = (1 - t) * rays;
      const int floor = 218 + 4 * std::sin(x * 0.039f) +
                        3 * std::sin(x * 0.085f + 0.6f);
      const float surface = std::max(0.0f, 1 - y / 19.0f);
      const float ripple = surface * (1 + std::cos(x * 0.073f + y * 1.01f));
      if (y < floor) {
        pixels[y * kWidth + x] =
            rgb(5 + 7 * shimmer + 5 * ripple + dither / 2,
                32 + 51 * (1 - t) + 24 * shimmer + 18 * ripple + 8 * halo + dither,
                46 + 38 * (1 - t) + 13 * shimmer + 15 * ripple + 6 * halo + dither);
      } else {
        const int dark = std::min(23, (y - floor) * 2);
        pixels[y * kWidth + x] = rgb(51 - dark + dither, 86 - dark + dither,
                                    88 - dark + dither);
      }
    }
  }

  uint32_t random = 413;
  const auto next = [&]() {
    random = random * 1664525u + 1013904223u;
    return random >> 12;
  };
  for (int i = 0; i < 112; ++i) {
    const int x = next() % kWidth;
    const int y = 20 + next() % 193;
    c.dot(x, y, i % 6 == 0 ? rgb(45, 111, 119) : rgb(25, 78, 88));
  }

  for (int i = 0; i < 155; ++i) {
    const int x = next() % kWidth;
    const int y = 222 + next() % 18;
    const int tint = next() % 20;
    if (i % 5 == 0) {
      const float radius = 1.4f + (next() % 28) * 0.12f;
      c.oval(x, y + 1, radius + 0.8f, 1.9f, rgb(21, 48, 57));
      c.oval(x, y, radius, 1.7f, rgb(54 + tint, 84 + tint, 89 + tint));
      c.dot(x - 1, y - 1, rgb(96, 132, 127));
    } else {
      c.dot(x, y, rgb(45 + tint, 75 + tint, 83 + tint));
    }
  }

  frond(c, 21, 226, 69, -15, 5, rgb(19, 93, 100), rgb(35, 121, 114));
  frond(c, 20, 226, 54, 14, 4, rgb(21, 105, 102), rgb(51, 139, 119));
  frond(c, 19, 225, 37, -14, 4, rgb(28, 126, 111), rgb(67, 155, 126));
  frond(c, 29, 227, 29, 16, 4, rgb(18, 109, 104), rgb(54, 138, 112));
  frond(c, 17, 227, 52, 2, 4, rgb(24, 130, 114), rgb(68, 161, 125));
  frond(c, 226, 223, 81, 12, 5, rgb(19, 91, 102), rgb(31, 114, 115));
  frond(c, 222, 225, 72, -17, 4, rgb(21, 109, 111), rgb(49, 140, 126));
  frond(c, 226, 224, 53, 8, 4, rgb(29, 131, 115), rgb(72, 161, 133));
  frond(c, 217, 226, 42, -17, 4, rgb(39, 136, 122), rgb(89, 166, 137));

  constexpr Pixel coral = rgb(128, 78, 105);
  constexpr Pixel tip = rgb(188, 110, 135);
  for (int i = 0; i < 6; ++i) {
    const float x = 193.0f + (i - 2) * 4;
    const float y = 218.0f - (i * 13 % 10);
    c.line({194, 232}, {x, y}, coral);
    c.oval(x, y, i % 3 == 0 ? 2.2f : 1.4f, 1.25f, tip);
  }
  c.oval(195, 233, 11, 2, rgb(28, 51, 62));
  c.oval(194, 232, 8, 2, rgb(68, 91, 98));

  if (light == Light::kDay) return;
  for (int y = 0; y < kHeight; ++y) {
    const int warm = std::max(0, (102 - y) / 5);
    for (int x = 0; x < kWidth; ++x) {
      auto& p = pixels[y * kWidth + x];
      const int r = (p >> 11) * 8, g = ((p >> 5) & 63) * 4, b = (p & 31) * 8;
      if (light == Light::kNight) p = rgb(r / 2 + 2, g / 2, b * 3 / 4 + 8);
      if (light == Light::kDawn) p = rgb(r + warm / 2, g * 9 / 10, b + warm / 3);
      if (light == Light::kDusk) p = rgb(r + warm, g * 3 / 4, b * 4 / 5);
    }
  }
}

void Scene::setPopulation(const Tank& tank, Instant now) {
  hungry_ = hungry(tank);
  pair_ = tank.pair;
  const auto previous = fish_;
  fish_.fill({});
  for (int i = 0; i < tank.count; ++i) {
    const auto& resident = tank.fish[i];
    auto& f = fish_[i];
    auto saved = std::find_if(previous.begin(), previous.end(),
        [&](const Fish& candidate) { return candidate.id == resident.id; });
    if (saved != previous.end()) {
      f = *saved;
    } else {
      f = {48.0f + (resident.id * 43 % 144), 66.0f + (resident.id * 29 % 108),
           0, 0, 0, i * 1.6f, i % 2 ? -1 : 1, resident.palette, resident.id};
      if (resident.first_parent && now - resident.born < kDay) {
        f.x = resident.first_parent % 2 ? 52 : 188;
        f.y = 175;
      }
    }
    const auto duration = growingFor(resident);
    const float growth = duration
        ? std::clamp(static_cast<float>(now - resident.born) / duration, 0.0f, 1.0f) : 1.0f;
    const float adult = resident.palette == 0 ? 1.05f : (resident.palette == 1 ? 0.78f : 0.68f);
    f.size = adult * (0.50f + 0.50f * growth);
    f.palette = resident.palette;
    f.colors = resident.colors;
    f.tail = resident.tail;
    f.markings = growth;
    f.young = growth < 1.0f;
    f.older = now - resident.born >= 318 * kDay;
    f.male = resident.isMale();
    f.health = resident.health;
    f.mood = temperament(tank.seed, resident.id);
    f.home_right = ((tank.seed >> 5) ^ resident.id) & 1;
  }
}

uint32_t Scene::fishAt(int x, int y) const {
  for (const auto& f : fish_) {
    if (!f.id) continue;
    const float dx = x - f.x, dy = y - f.y;
    if (std::abs(dx) < 25 * f.size + 6 && dy < 16 * f.size + 6 &&
        dy > -(16 + finPeak(f.male, f.markings)) * f.size - 6) return f.id;
  }
  return 0;
}

void Scene::tapWater(int x, int y) {
  ripple_x_ = std::clamp(x, 0, kWidth - 1);
  ripple_y_ = std::clamp(y, 24, kHeight - 1);
  ripple_left_ = kTapResponseTime;
}

bool Scene::feed() {
  if (pelletsInWater() > static_cast<int>(pellets_.size()) - kPelletsPerFeeding) {
    return false;
  }
  const float center = 84.0f + (feedings_++ % 5) * 17;
  int i = 0;
  for (Pellet& pellet : pellets_) {
    if (pellet.active) continue;
    pellet = {center + (i * 23 % 63) - 31, -2.0f - i * 6,
              23.0f + (i * 7 % 12), i * 1.63f, true};
    if (++i == kPelletsPerFeeding) break;
  }
  return true;
}

int Scene::pelletsInWater() const {
  return std::count_if(pellets_.begin(), pellets_.end(),
                       [](const Pellet& p) { return p.active; });
}

void Scene::step(float dt) {
  time_ += dt;
  ripple_left_ = std::max(0.0f, ripple_left_ - dt);
  for (Pellet& pellet : pellets_) {
    if (!pellet.active) continue;
    pellet.y += pellet.speed * dt;
    pellet.x += std::sin(pellet.phase + 2 * time_) * 10 * dt;
    if (pellet.y > kFloor) pellet.active = false;
  }
  for (Bite& bite : bites_) bite.life = std::max(0.0f, bite.life - dt);

  for (Fish& fish : fish_) {
    if (!fish.id) continue;
    Pellet* target = nullptr;
    const float nose = 19 * fish.size;
    float nearest = fish.mood == Temperament::kHomebody && !hungry_ ? 88 * 88.0f : 180 * 180.0f;
    const float start_chase = fish.mood == Temperament::kBold ? 18 :
        fish.mood == Temperament::kCautious ? 56 : 30;
    for (Pellet& pellet : pellets_) {
      if (fish.health == Health::kCritical) break;
      if (!pellet.active || pellet.y < start_chase) continue;
      const float dx = pellet.x - (fish.x + fish.facing * nose);
      const float dy = pellet.y - fish.y;
      const float distance = dx * dx + dy * dy;
      if (distance < nearest) {
        nearest = distance;
        target = &pellet;
      }
    }

    const float turn = time_ * 0.91f + fish.phase;
    const float pace = (hungry_ ? 12 : (fish.young ? 31 : (fish.older ? 18 : 23))) +
        5 * std::sin(turn);
    float vx = fish.facing * pace;
    float vy = 12 * std::sin(turn * 1.28f);
    const float rx = ripple_x_ - fish.x, ry = ripple_y_ - fish.y;
    const float reach = fish.mood == Temperament::kBold ? 132 :
        fish.mood == Temperament::kCautious ? 87 : 53;
    if (target) {
      const float dx = target->x - fish.x;
      if (std::abs(dx) > nose + 3) fish.facing = dx < 0 ? -1 : 1;
      const float to_nose = dx - fish.facing * nose;
      const float chase_speed = fish.mood == Temperament::kBold ? 74 :
          fish.mood == Temperament::kCautious ? 55 : 66;
      vx = std::clamp(to_nose * 3.0f, -chase_speed, chase_speed);
      vy = std::clamp((target->y - fish.y) * 4.0f + target->speed, -65.0f, 64.0f);
    } else if (fish.health == Health::kIll || fish.health == Health::kCritical) {
      const float shelter = fish.x < kWidth / 2 ? 43 : kWidth - 43;
      const float speed = fish.health == Health::kCritical ? 8 : 12;
      vx = std::clamp((shelter - fish.x) * 0.35f + 2 * std::sin(turn), -speed, speed);
      vy = (171 + (fish.id % 3) * 9 - fish.y) * 0.25f + 3 * std::sin(turn);
      if (std::abs(vx) > 2) fish.facing = vx < 0 ? -1 : 1;
    } else if (ripple_left_ > 0 && rx * rx + ry * ry < reach * reach) {
      const bool startled = fish.mood == Temperament::kCautious && ripple_left_ > 1.45f;
      const float response = startled ? -1.5f : fish.mood == Temperament::kBold ? 1.9f : 0.85f;
      const float speed = startled || fish.mood == Temperament::kBold ? 49 : 23;
      vx = std::clamp(rx * response, -speed, speed);
      vy = std::clamp(ry * response, -speed * 0.65f, speed * 0.65f);
      if (std::abs(vx) > 2) fish.facing = vx < 0 ? -1 : 1;
    } else if (!hungry_ && pair_.includes(fish.id)) {
      const float cycle = std::sin(time_ * 0.26f);
      const float sheltered = std::clamp((cycle + 0.15f) * 1.4f, 0.0f, 1.0f);
      const float drift_x = 120 + 47 * std::sin(time_ * 0.45f);
      const float plant = pair_.first % 2 ? 42 : 198;
      const float side = fish.id == pair_.first ? -1.0f : 1.0f;
      const float x = drift_x + (plant - drift_x) * sheltered + 15 * side;
      const float y = 113 + 58 * sheltered + 6 * side + 5 * std::sin(time_);
      vx = std::clamp((x - fish.x) * 1.4f, -34.0f, 34.0f);
      vy = std::clamp((y - fish.y) * 1.2f, -28.0f, 28.0f);
      if (std::abs(vx) > 2) fish.facing = vx < 0 ? -1 : 1;
    } else if (!hungry_ && fish.mood == Temperament::kHomebody) {
      const float home = fish.home_right ? kWidth - 58 : 58;
      vx = std::clamp((home + 26 * std::sin(turn * 0.65f) - fish.x) * 0.62f, -21.0f, 21.0f);
      vy = (155 + 23 * std::sin(turn * 0.45f) - fish.y) * 0.35f;
      if (std::abs(vx) > 2) fish.facing = vx < 0 ? -1 : 1;
    } else {
      if (fish.x < 34) fish.facing = 1;
      if (fish.x > kWidth - 34) fish.facing = -1;
      vx = fish.facing * pace;
      const float center = hungry_ ? 58 + (fish.id % 4) * 8 :
          74 + (fish.id % 4) * 27;
      vy += (center - fish.y) * 0.37f;
      for (const auto& other : fish_) {
        if (!other.id || other.id == fish.id || other.facing != fish.facing) continue;
        const float dx = other.x - fish.x, dy = other.y - fish.y;
        if (std::abs(dx) < 65 && std::abs(dy) < 48) {
          vy += (dy - (fish.id < other.id ? 16 : -16)) * 0.13f;
          break;
        }
      }
    }

    const float ease = std::min(dt * (target ? 5.8f : 3.5f), 1.0f);
    fish.vx += (vx - fish.vx) * ease;
    fish.vy += (vy - fish.vy) * ease;
    // Integrate the rate so changes in speed do not jump the tail pose.
    const float speed = std::abs(fish.vx);
    const float cruise_rate = std::min(6.0f + 0.06f * speed, kTailCruiseMaxRate);
    const float sprint = std::clamp((speed - 36.0f) / (64.0f - 36.0f), 0.0f, 1.0f);
    const float tail_rate = cruise_rate + sprint * (kTailSprintMaxRate - cruise_rate);
    fish.tail_phase += tail_rate * dt;
    if (fish.tail_phase >= kTailCycle)
      fish.tail_phase = std::fmod(fish.tail_phase, kTailCycle);
    fish.x = std::clamp(fish.x + fish.vx * dt, 24.0f, kWidth - 24.0f);
    fish.y = std::clamp(fish.y + fish.vy * dt, 30.0f, 201.0f);

    if (target && std::abs(target->x - (fish.x + fish.facing * nose)) < 7 &&
        std::abs(target->y - fish.y) < 7) {
      target->active = false;
      bites_[eaten_ % bites_.size()] = {target->x, target->y, 0.43f};
      ++eaten_;
    }
  }
}

void Scene::draw(Pixel* pixels, const Pixel* backdrop) const {
  std::memcpy(pixels, backdrop, kPixelCount * sizeof(Pixel));
  const float ripple_age = kTapResponseTime - ripple_left_;
  if (ripple_age < kRippleTime) drawTapRipple(pixels, backdrop, ripple_x_, ripple_y_, ripple_age);
  Canvas c(pixels);

  for (int i = 0; i < 17; ++i) {
    const float y = 211 - std::fmod(time_ * (9 + i % 5) + i * 37, 195.0f);
    const float x = 12 + (i * 67 % 217) + 3 * std::sin(time_ * 0.8f + i);
    const float r = 1.0f + (i * 7 % 4) * 0.5f;
    c.dot(x, y - r, rgb(107, 173, 171));
    c.dot(x - r, y - 0.3f, rgb(64, 130, 141));
    c.dot(x + r, y, rgb(47, 107, 125));
    if (r > 1.5f) c.dot(x, y + r, rgb(47, 107, 125));
  }

  for (const Pellet& pellet : pellets_) {
    if (!pellet.active || pellet.y < 0) continue;
    c.oval(pellet.x + 0.5f, pellet.y + 0.5f, 2.7f, 2.3f, rgb(100, 55, 45));
    c.oval(pellet.x, pellet.y, 2.15f, 1.75f, rgb(235, 164, 72));
    c.dot(pellet.x - 1, pellet.y - 0.7f, rgb(255, 222, 146));
  }

  for (auto it = fish_.rbegin(); it != fish_.rend(); ++it) {
    const Fish& f = *it;
    if (!f.id) continue;
    auto palette = fishPalette(f.palette, f.colors);
    if (f.young) {
      palette.body = blend(muted(palette.body), palette.body, 0.45f + 0.55f * f.markings);
      palette.light = blend(palette.body, palette.light, f.markings);
    }
    if (f.health == Health::kIll || f.health == Health::kCritical) {
      palette = {muted(palette.edge), muted(palette.shade), muted(palette.body),
                 muted(palette.light), palette.glint, muted(palette.fin), muted(palette.fin_light)};
    }
    drawFish(c, f.x, f.y, f.size, f.facing,
             std::clamp(f.vy * f.facing * 0.005f, -0.27f, 0.27f),
             f.tail_phase, palette, f.tail, f.markings,
             finPeak(f.male, f.markings));
  }

  for (const Bite& bite : bites_) {
    if (bite.life <= 0) continue;
    const float radius = 2 + (0.43f - bite.life) * 26;
    for (int i = 0; i < 5; ++i) {
      const float angle = i * 1.2566f;
      c.dot(bite.x + std::cos(angle) * radius, bite.y + std::sin(angle) * radius,
            bite.life > 0.20f ? rgb(255, 232, 153) : rgb(134, 173, 155));
    }
  }
}

}  // namespace aquarium
