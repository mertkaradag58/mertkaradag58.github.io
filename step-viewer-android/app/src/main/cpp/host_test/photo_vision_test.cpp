// Sentetik fotoğraf testi: bilinen ölçüde bir parça + madeni para, gerçekçi kamera (perspektif,
// eğim, gürültü, bulanıklık, ışık değişimi, yan yüzler, gölge) ile çizilir; çekirdek ölçüyü geri
// bulmalı. Kullanım: photo_vision_test [deneme sayısı] [--dump klasör] [--part ad]
#include "../photo_vision.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace stepviewer::photo;

namespace {
constexpr double kPi = 3.14159265358979323846;

struct V {
  double x, y, b;
  double cx = 0, cy = 0, r2 = 0;  // yay merkezi (Prepare)
  V(double X, double Y, double B) : x(X), y(Y), b(B) {}
};
struct Loop {
  bool circle;
  double cx, cy, r;
  std::vector<V> v;
};
struct Hole {
  double cx, cy, r;
};
struct Part {
  std::string name;
  Loop outer;
  std::vector<Loop> holes;
  std::vector<Hole> marks;  // yüzeyde kör delik (koyu daire)
  double T;
};

Loop Circle(double x, double y, double r) { return {true, x, y, r, {}}; }
Loop RoundRect(double w, double h, double r) {
  const double b = std::tan(kPi / 8), a = w / 2, c = h / 2;
  if (r <= 0) return {false, 0, 0, 0, {{-a, -c, 0}, {a, -c, 0}, {a, c, 0}, {-a, c, 0}}};
  return {false, 0, 0, 0,
          {{-a + r, -c, 0}, {a - r, -c, b}, {a, -c + r, 0}, {a, c - r, b}, {a - r, c, 0}, {-a + r, c, b}, {-a, c - r, 0}, {-a, -c + r, b}}};
}
Loop Slot(double x, double y, double len, double w) {  // len: uçtan uca
  const double a = len / 2 - w / 2, r = w / 2;
  return {false, 0, 0, 0, {{x - a, y - r, 0}, {x + a, y - r, 1}, {x + a, y + r, 0}, {x - a, y + r, 1}}};
}

bool ArcOf(const V& p, const V& q, double& cx, double& cy, double& r) {
  const double th = 4 * std::atan(p.b), c = std::hypot(q.x - p.x, q.y - p.y);
  const double R = c / (2 * std::sin(th / 2)), h = R * std::cos(th / 2);
  cx = 0.5 * (p.x + q.x) - h * (q.y - p.y) / c;
  cy = 0.5 * (p.y + q.y) + h * (q.x - p.x) / c;
  r = std::fabs(R);
  return true;
}

bool Inside(const Loop& l, double x, double y) {
  if (l.circle) return (x - l.cx) * (x - l.cx) + (y - l.cy) * (y - l.cy) < l.r * l.r;
  bool in = false;
  const size_t n = l.v.size();
  for (size_t i = 0; i < n; ++i) {
    const V &p = l.v[i], &q = l.v[(i + 1) % n];
    if ((p.y > y) != (q.y > y) && x < p.x + (y - p.y) / (q.y - p.y) * (q.x - p.x)) in = !in;
  }
  for (size_t i = 0; i < n; ++i) {
    const V &p = l.v[i], &q = l.v[(i + 1) % n];
    if (p.b == 0) continue;
    if ((x - p.cx) * (x - p.cx) + (y - p.cy) * (y - p.cy) >= p.r2) continue;
    const double side = (q.x - p.x) * (y - p.y) - (q.y - p.y) * (x - p.x);  // <0: kirişin sağı
    if ((p.b > 0) == (side < 0)) in = !in;
  }
  return in;
}
void Prepare(Loop& l) {
  for (size_t i = 0; i < l.v.size(); ++i) {
    V& p = l.v[i];
    if (p.b == 0) continue;
    double r;
    ArcOf(p, l.v[(i + 1) % l.v.size()], p.cx, p.cy, r);
    p.r2 = r * r;
  }
}
bool InPart(const Part& p, double x, double y) {
  if (std::fabs(x) > 90 || std::fabs(y) > 60) return false;
  if (!Inside(p.outer, x, y)) return false;
  for (const Loop& h : p.holes)
    if (Inside(h, x, y)) return false;
  return true;
}

struct Scene {
  double f, cx, cy, H, nx, ny;     // eğim
  double px, py, rot;              // parçanın masadaki yeri
  double coinX, coinY, coinR, coinT;
  int bg = 0;                      // 0 açık kağıt, 1 koyu, 2 ahşap
  int metal = 0;                   // 0 koyu gri, 1 parlak alüminyum, 2 kırmızı
  double lightX, lightY, shadow, noise, blur;
};

struct Img {
  int w, h;
  std::vector<uint8_t> d;
};

void Render(const Part& part, const Scene& s, int W, int H, Img& out, unsigned seed) {
  out.w = W;
  out.h = H;
  out.d.assign((size_t)W * H * 4, 255);
  std::vector<float> buf((size_t)W * H * 3);
  double n[3] = {s.nx, s.ny, -std::sqrt(1 - s.nx * s.nx - s.ny * s.ny)};
  double e1[3] = {1 - n[0] * n[0], -n[0] * n[1], -n[0] * n[2]};
  const double l = std::sqrt(e1[0] * e1[0] + e1[1] * e1[1] + e1[2] * e1[2]);
  for (double& v : e1) v /= l;
  const double e2[3] = {e1[1] * n[2] - e1[2] * n[1], e1[2] * n[0] - e1[0] * n[2], e1[0] * n[1] - e1[1] * n[0]};
  const double c = std::cos(s.rot), sn = std::sin(s.rot);
  auto local = [&](double X, double Y, double& x, double& y) {
    x = c * (X - s.px) + sn * (Y - s.py);
    y = -sn * (X - s.px) + c * (Y - s.py);
  };
  auto shade = [&](double u, double v, float* o) {
    const double d[3] = {(u - s.cx) / s.f, (v - s.cy) / s.f, 1};
    const double k = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
    const double a = (d[0] * e1[0] + d[1] * e1[1] + d[2] * e1[2]) / -k, b = (d[0] * e2[0] + d[1] * e2[1] + d[2] * e2[2]) / -k;
    const double light = 1 + s.lightX * a + s.lightY * b;
    // Parça: üst yüzden tabana doğru ışını izle
    const double X1 = a * (s.H - part.T), Y1 = b * (s.H - part.T), X0 = a * s.H, Y0 = b * s.H;
    double x, y;
    local(X1, Y1, x, y);
    double col[3];
    if (InPart(part, x, y)) {
      double t = 1;
      if (s.metal == 0) col[0] = 82, col[1] = 84, col[2] = 88;
      if (s.metal == 1) {
        t = 1 + 0.05 * std::sin(x * 2.1) + 0.05 * std::sin(y * 0.13 + 1);
        col[0] = 168, col[1] = 171, col[2] = 176;
      }
      if (s.metal == 2) col[0] = 176, col[1] = 52, col[2] = 44;
      for (const Hole& h : part.marks)
        if (std::hypot(x - h.cx, y - h.cy) < h.r) t *= 0.55;
      for (double& q : col) q *= t;
    } else {
      bool wall = false;
      const int m = std::fabs(x) > 100 || std::fabs(y) > 80 ? 0 : 10;
      for (int i = 1; i <= m && !wall; ++i) {
        const double t = (double)i / m;
        local(X1 + t * (X0 - X1), Y1 + t * (Y0 - Y1), x, y);
        wall = InPart(part, x, y);
      }
      if (wall) {
        const double w = 0.72;
        if (s.metal == 0) col[0] = 82 * w, col[1] = 84 * w, col[2] = 88 * w;
        if (s.metal == 1) col[0] = 150 * w, col[1] = 153 * w, col[2] = 160 * w;
        if (s.metal == 2) col[0] = 176 * w, col[1] = 52 * w, col[2] = 44 * w;
      } else {
        // Para (kalınlığıyla)
        const double Xc = a * (s.H - s.coinT), Yc = b * (s.H - s.coinT);
        const double r1 = std::hypot(Xc - s.coinX, Yc - s.coinY), r0 = std::hypot(X0 - s.coinX, Y0 - s.coinY);
        if (r1 < s.coinR) {
          const bool inner = r1 < s.coinR * 0.68;
          const double tx = 1 + 0.10 * std::sin(Xc * 3.1) * std::sin(Yc * 2.7) + (r1 > s.coinR * 0.93 ? 0.08 : 0);
          col[0] = (inner ? 172 : 176) * tx;
          col[1] = (inner ? 140 : 174) * tx;
          col[2] = (inner ? 84 : 170) * tx;
        } else if (r0 < s.coinR) {
          col[0] = 108, col[1] = 106, col[2] = 102;
        } else {
          if (s.bg == 0) col[0] = 226, col[1] = 224, col[2] = 218;
          if (s.bg == 1) col[0] = 40, col[1] = 43, col[2] = 48;
          if (s.bg == 2) {
            const double g = 1 + 0.06 * std::sin(Y0 * 0.9 + 1.5 * std::sin(X0 * 0.05)) + 0.03 * std::sin(Y0 * 3.1);
            col[0] = 190 * g, col[1] = 150 * g, col[2] = 104 * g;
          }
          // Yumuşak gölge: ışık sol üstten
          if (s.shadow > 0) {
            double sh = 0;
            for (int i = 1; i <= 6; ++i) {
              const double t = i / 6.0;
              local(X0 - t * part.T * 0.7, Y0 - t * part.T * 0.45, x, y);
              if (InPart(part, x, y)) sh += 1.0 / 6;
            }
            for (double& q : col) q *= 1 - s.shadow * sh;
          }
        }
      }
    }
    for (int k2 = 0; k2 < 3; ++k2) o[k2] = (float)(col[k2] * light);
  };
  const int nt = std::max(1u, std::thread::hardware_concurrency());
  std::vector<std::thread> th;
  for (int t = 0; t < nt; ++t)
    th.emplace_back([&, t] {
      for (int y = t; y < H; y += nt)
        for (int x = 0; x < W; ++x) {
          float a[3] = {0, 0, 0};
          for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 2; ++i) {
              float q[3];
              shade(x + (i - 0.5) * 0.5, y + (j - 0.5) * 0.5, q);
              for (int k = 0; k < 3; ++k) a[k] += q[k] / 4;
            }
          for (int k = 0; k < 3; ++k) buf[3 * ((size_t)y * W + x) + k] = a[k];
        }
    });
  for (auto& t : th) t.join();
  // Bulanıklık (3 geçiş kutu ~ gauss)
  const int r = std::max(0, (int)std::lround(s.blur));
  if (r > 0)
    for (int pass = 0; pass < 2; ++pass) {
      std::vector<float> tmp(buf.size());
      for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
          for (int k = 0; k < 3; ++k) {
            float q = 0;
            for (int i = -r; i <= r; ++i) q += buf[3 * ((size_t)y * W + std::min(W - 1, std::max(0, x + i))) + k];
            tmp[3 * ((size_t)y * W + x) + k] = q / (2 * r + 1);
          }
      for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
          for (int k = 0; k < 3; ++k) {
            float q = 0;
            for (int i = -r; i <= r; ++i) q += tmp[3 * ((size_t)std::min(H - 1, std::max(0, y + i)) * W + x) + k];
            buf[3 * ((size_t)y * W + x) + k] = q / (2 * r + 1);
          }
    }
  std::mt19937 rng(seed);
  std::normal_distribution<float> g(0, (float)s.noise);
  for (size_t i = 0; i < (size_t)W * H; ++i)
    for (int k = 0; k < 3; ++k) out.d[4 * i + k] = (uint8_t)std::min(255.f, std::max(0.f, buf[3 * i + k] + g(rng)));
}

void WritePpm(const std::string& f, const uint8_t* d, int w, int h) {
  FILE* o = std::fopen(f.c_str(), "wb");
  if (!o) return;
  std::fprintf(o, "P6 %d %d 255\n", w, h);
  std::vector<uint8_t> row(3 * w);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x)
      for (int k = 0; k < 3; ++k) row[3 * x + k] = d[4 * ((size_t)y * w + x) + k];
    std::fwrite(row.data(), 1, row.size(), o);
  }
  std::fclose(o);
}

double Pct(std::vector<double> v, double p) {
  if (v.empty()) return -1;
  std::sort(v.begin(), v.end());
  return v[(size_t)(p * (v.size() - 1) + 0.5)];
}
}  // namespace

int main(int argc, char** argv) {
  int trials = 6;
  std::string dump, only;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--dump") && i + 1 < argc)
      dump = argv[++i];
    else if (!std::strcmp(argv[i], "--part") && i + 1 < argc)
      only = argv[++i];
    else
      trials = std::atoi(argv[i]);
  }
  std::vector<Part> parts;
  {
    Part p{"flans", RoundRect(100, 60, 8), {Circle(-40, -20, 4.5), Circle(40, -20, 4.5), Circle(40, 20, 4.5), Circle(-40, 20, 4.5), Circle(0, 0, 14)}, {}, 10};
    parts.push_back(p);
  }
  {
    Part p{"disk", Circle(0, 0, 40), {Circle(0, 0, 12), Circle(28, 0, 3.3), Circle(-14, 24.25, 3.3), Circle(-14, -24.25, 3.3)}, {}, 8};
    parts.push_back(p);
  }
  {
    // L braket, 20x20 pah, yarık
    Loop o{false, 0, 0, 0, {{-60, -45, 0}, {60, -45, 0}, {60, -10, 0}, {5, -10, 0}, {-15, 10, 0}, {-15, 45, 0}, {-60, 45, 0}}};
    Part p{"braket", o, {Slot(25, -28, 40, 11), Circle(-38, 28, 5.5)}, {{-38, -10, 8}}, 5};
    parts.push_back(p);
  }
  {
    Part p{"kucuk", RoundRect(40, 25, 0), {Circle(-12, 0, 2.75), Circle(12, 0, 2.75)}, {{0, 0, 5}}, 15};
    parts.push_back(p);
  }
  {
    Part p{"levha", RoundRect(170, 110, 0), {Circle(-70, -40, 5), Circle(70, -40, 5), Circle(70, 40, 5), Circle(-70, 40, 5), Slot(0, 0, 60, 16)}, {}, 3};
    parts.push_back(p);
  }
  for (Part& p : parts) {
    Prepare(p.outer);
    for (Loop& h : p.holes) Prepare(h);
  }
  std::mt19937 rng(7);
  std::normal_distribution<double> N(0, 1);
  std::uniform_real_distribution<double> U(0, 1);
  int fails = 0, runs = 0;
  std::vector<double> relErr, calErr, ratio;
  for (const Part& part : parts) {
    if (!only.empty() && part.name != only) continue;
    std::vector<double> eW, eH, eHole, ePos, eCal;
    int bad = 0;
    double ms = 0;
    for (int t = 0; t < trials; ++t) {
      const int W = 1920, H = 2560;
      double bx = 0, by = 0;
      for (const V& v : part.outer.v) bx = std::max(bx, std::fabs(v.x)), by = std::max(by, std::fabs(v.y));
      if (part.outer.circle) bx = by = part.outer.r;
      double field = std::max({120.0, 2 * bx + 40, (2 * by + 75) * 1.0});  // kısa kenarın gördüğü mm
      if (const char* ff = std::getenv("PV_FIELD")) field = std::max(field, std::atof(ff));  // uygulamadaki sabit alan
      Scene s;
      s.f = 0.78 * H * (1 + 0.0 * N(rng));
      s.cx = 0.5 * (W - 1);
      s.cy = 0.5 * (H - 1);
      s.H = field * s.f / W;
      const double tilt = 5 * U(rng) * kPi / 180, az = 2 * kPi * U(rng);
      s.nx = std::sin(tilt) * std::cos(az);
      s.ny = std::sin(tilt) * std::sin(az);
      s.rot = 0.12 * N(rng);
      // Kamera ayağı görüntü merkezinden kayar: parçayı görüntü ortasına koy
      const double ox = s.H * s.nx, oy = s.H * s.ny;  // yaklaşık: merkez ışınının masadaki yeri
      s.px = ox + 6 * N(rng);
      s.py = oy + field * 0.12 + 4 * N(rng);
      s.coinR = 26.15 / 2;
      s.coinT = 1.9;
      s.coinX = ox - field * 0.5 + 22 + 3 * N(rng);
      s.coinY = oy - field * 0.5 * H / W + 24 + 3 * N(rng);
      if (part.name == "kucuk") s.coinY = s.py - by - 26;
      s.bg = t % 3;
      s.metal = s.bg == 1 ? 1 : (s.bg == 2 ? 0 : (t % 2 ? 2 : 0));
      s.lightX = 0.25 * N(rng);
      s.lightY = 0.25 * N(rng);
      s.shadow = 0.35 * U(rng);
      s.noise = 2 + 3 * U(rng);
      s.blur = U(rng) < 0.5 ? 1 : 2;
      Img im;
      // PV_CACHE klasörü verilirse çizilen fotoğraflar yeniden kullanılır
      const char* cache = std::getenv("PV_CACHE");
      const std::string cf = cache ? std::string(cache) + "/" + part.name + "_" + std::to_string(t) + ".raw" : "";
      FILE* in = cache ? std::fopen(cf.c_str(), "rb") : nullptr;
      if (in) {
        im.w = W;
        im.h = H;
        im.d.resize((size_t)W * H * 4);
        if (std::fread(im.d.data(), 1, im.d.size(), in) != im.d.size()) return 2;
        std::fclose(in);
      } else {
        Render(part, s, W, H, im, (unsigned)(t + 1));
        if (FILE* o = cache ? std::fopen(cf.c_str(), "wb") : nullptr) {
          std::fwrite(im.d.data(), 1, im.d.size(), o);
          std::fclose(o);
        }
      }
      const ImageView iv{im.d.data(), W, H, 4 * W};
      const std::string tag = dump + "/" + part.name + "_" + std::to_string(t);
      if (!dump.empty()) WritePpm(tag + "_foto.ppm", im.d.data(), W, H);
      // Kılavuz daire: gerçek yerin biraz uzağı
      const double k = s.f / s.H;
      const double hx = s.cx + (s.coinX - ox) * k, hy = s.cy + (s.coinY - oy) * k;
      if (!dump.empty()) {  // telefondaki deneme için paranın yeri (oranla)
        if (FILE* o = std::fopen((tag + "_para.txt").c_str(), "w")) {
          std::fprintf(o, "%.4f %.4f %.4f\n", hx / W, hy / H, s.coinR * k / W);
          std::fclose(o);
        }
      }
      const auto t0 = std::chrono::steady_clock::now();
      const CoinFit coin = FindCoin(iv, hx + 25 * N(rng), hy + 25 * N(rng), s.coinR * k * (1 + 0.12 * N(rng)));
      ++runs;
      if (!coin.ok) {
        std::printf("%s #%d: para bulunamadi\n", part.name.c_str(), t);
        ++bad;
        continue;
      }
      // Telefon algılayıcısı: 0,5 derece hatalı yukarı yönü, odak %1 hatalı
      const double up[3] = {s.nx + 0.0087 * N(rng) * 0.7, -(s.ny + 0.0087 * N(rng) * 0.7), std::sqrt(1 - s.nx * s.nx - s.ny * s.ny)};
      // PV_NOTILT: galeriden gelen fotoğraf gibi, eğim ve odak bilinmez
      const bool noTilt = std::getenv("PV_NOTILT") != nullptr;
      Pose pose = SolvePose(coin, 26.15, 1.9, s.f * (1 + 0.01 * N(rng)), W, H, noTilt ? nullptr : up);
      Rectified r0, r1;
      SegmentOptions so;
      bool ok = pose.ok && Rectify(iv, pose, 26.15, 0, 1000, r0);
      Segmentation g0, g1;
      if (ok) {
        so.coinX = r0.coinX;
        so.coinY = r0.coinY;
        so.coinR = r0.coinR;
        so.findInner = false;
        g0 = SegmentPart({r0.rgba.data(), r0.w, r0.h, r0.w * 4}, so);
        if (g0.ok && std::getenv("PV_NOEDGE") == nullptr) {
          const bool found = TiltFromEdges(pose, coin, 26.15, 1.9, W, H, r0, g0.loops[0]);
          std::printf("  kenardan egim: %d, bulunan %.2f %.2f gercek %.2f %.2f, belirsizlik %.2f\n", found, pose.n[0] * 57.3,
                      pose.n[1] * 57.3, s.nx * 57.3, s.ny * 57.3, pose.tiltSigma);
          if (found && Rectify(iv, pose, 26.15, 0, 1000, r0)) {
            so.coinX = r0.coinX;
            so.coinY = r0.coinY;
            so.coinR = r0.coinR;
            g0 = SegmentPart({r0.rgba.data(), r0.w, r0.h, r0.w * 4}, so);
          }
        }
        ok = g0.ok && Rectify(iv, pose, 26.15, g0.dominantAngle, 2600, r1);
      }
      if (ok) {
        so.coinX = r1.coinX;
        so.coinY = r1.coinY;
        so.coinR = r1.coinR;
        so.findInner = true;
        so.footX = r1.footX;
        so.footY = r1.footY;
        g1 = SegmentPart({r1.rgba.data(), r1.w, r1.h, r1.w * 4}, so);
        ok = g1.ok;
      }
      FitOptions fo;
      FitResult fr;
      if (ok) {
        fo.mm = r1.mm;
        fo.height = pose.height;
        fo.footX = r1.footX;
        fo.footY = r1.footY;
        fo.thickness = part.T;
        fr = FitLoops(g1.loops, fo);
        ok = fr.ok;
      }
      ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      if (!dump.empty() && r1.w) {
        // Konturu düzeltilmiş görüntü üzerine çiz
        std::vector<uint8_t> v = r1.rgba;
        auto dot = [&](double x, double y, int a, int b, int c) {
          const int X = (int)std::lround(x), Y = (int)std::lround(y);
          for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i) {
              if (X + i < 0 || Y + j < 0 || X + i >= r1.w || Y + j >= r1.h) continue;
              uint8_t* q = &v[4 * ((size_t)(Y + j) * r1.w + X + i)];
              q[0] = a, q[1] = b, q[2] = c;
            }
        };
        for (const RawLoop& l : g1.loops)
          for (size_t i = 0; i < l.pts.size(); i += 2) dot(l.pts[i], l.pts[i + 1], 0, 220, l.inner ? 255 : 0);
        WritePpm(tag + "_duz.ppm", v.data(), r1.w, r1.h);
      }
      if (!ok) {
        std::printf("%s #%d: basarisiz (poz %d kontur %d %d)\n", part.name.c_str(), t, pose.ok, g0.ok, g1.ok);
        ++bad;
        continue;
      }
      if (std::getenv("PV_DEBUG")) {
        const double top = s.coinR * s.f / (s.H - s.coinT);
        std::printf("   para gercek r %.2f px, bulunan a %.2f b %.2f, kapsama %.2f kontrast %.1f; H gercek %.1f bulunan %.1f\n", top, coin.a, coin.b, coin.coverage, coin.contrast, s.H, pose.height);
        for (const FitLoop& l : fr.loops) {
          if (l.circle) {
            std::printf("   daire %.2f %.2f r %.3f %s\n", l.cx, l.cy, l.r, l.inner ? "ic" : "");
            continue;
          }
          for (size_t i = 0; i < l.v.size(); i += 3) std::printf("   (%.2f %.2f b%.3f)", l.v[i], l.v[i + 1], l.v[i + 2]);
          std::printf("\n");
        }
      }
      // Beklenen
      double tw = 2 * bx, tthh = 2 * by;
      double fw = fr.width, fh = fr.heightMm;
      if (std::fabs(fw - tthh) + std::fabs(fh - tw) < std::fabs(fw - tw) + std::fabs(fh - tthh)) std::swap(fw, fh);
      eW.push_back(std::fabs(fw - tw));
      eH.push_back(std::fabs(fh - tthh));
      const double cd = std::hypot(s.coinX - s.px, s.coinY - s.py);
      const double est = EstimateError(pose, std::max(tw, tthh), cd, part.T, fr.noise, false);
      ratio.push_back(std::fabs((tw >= tthh ? fw - tw : fh - tthh)) / est);
      const double cal = tw >= tthh ? tw / fw : tthh / fh;  // uzun kenar kumpasla
      eCal.push_back(std::fabs(tw >= tthh ? fh * cal - tthh : fw * cal - tw));
      int circ = 0, poly = 0, inner = 0, arcs = 0, lines = 0;
      double hw = 0;
      std::vector<double> want, got;
      for (const Loop& h : part.holes)
        if (h.circle) want.push_back(2 * h.r);
      for (const FitLoop& l : fr.loops) {
        if (l.inner) {
          ++inner;
          continue;
        }
        if (l.circle) {
          ++circ;
          if (&l != &fr.loops[0]) got.push_back(2 * l.r);
        } else {
          ++poly;
          for (size_t i = 2; i < l.v.size(); i += 3) (std::fabs(l.v[i]) > 1e-9 ? arcs : lines)++;
        }
      }
      std::sort(want.begin(), want.end());
      std::sort(got.begin(), got.end());
      if (want.size() == got.size()) {
        for (size_t i = 0; i < want.size(); ++i) hw = std::max(hw, std::fabs(want[i] - got[i]));
        eHole.push_back(hw);
      }
      int wa = 0, wl = 0, wc = (int)want.size() + part.outer.circle;
      for (const Loop* l : [&] { std::vector<const Loop*> v{&part.outer}; for (auto& h : part.holes) v.push_back(&h); return v; }())
        for (const V& v : l->v) (v.b != 0 ? wa : wl)++;
      const int mk = (int)part.marks.size();
      const bool shapeOk = (circ == wc || (circ + inner == wc + mk)) && arcs == wa && lines == wl;
      if (!shapeOk) ++bad;
      std::printf("%-7s #%d zemin%d %6.2f x %6.2f (%g x %g)  para %+.2f%%  delik farki %.2f  daire %d/%d yay %d/%d dogru %d/%d ic %d  tahmin ±%.2f  egim %.1f para rms %.2f px bulanik %.1f gurultu %.3f %s\n",
                  part.name.c_str(), t, s.bg, fw, fh, tw, tthh, 100 * ((coin.a + coin.b) / 2 / (s.coinR * s.f / (s.H - s.coinT)) - 1), hw, circ, wc, arcs, wa, lines, wl, inner, est, pose.tiltDeg, coin.rms, coin.blur, fr.noise, shapeOk ? "" : "  <-- SEKIL");
    }
    std::printf("== %s: genislik hata ort. %.2f / %%90 %.2f mm, yukseklik %.2f / %.2f, delik %.2f / %.2f, kumpasli %.2f / %.2f, sorunlu %d/%d, %.0f ms\n\n",
                part.name.c_str(), Pct(eW, 0.5), Pct(eW, 0.9), Pct(eH, 0.5), Pct(eH, 0.9), Pct(eHole, 0.5), Pct(eHole, 0.9), Pct(eCal, 0.5), Pct(eCal, 0.9), bad, trials, ms / trials);
    fails += bad;
  }
  std::printf("hata / tahmin: ortanca %.2f, %%90 %.2f (1'in alti: tahmin guvenli)\n", Pct(ratio, 0.5), Pct(ratio, 0.9));
  std::printf("toplam %d deneme, %d sorunlu\n", runs, fails);
  return fails * 5 > runs ? 1 : 0;
}
