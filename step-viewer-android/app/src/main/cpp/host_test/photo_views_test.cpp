// Üç fotoğraflı ölçüm testi: bilinen bir katı (kutu ve silindirlerden) masaya üst, ön ve yan yüzü
// yukarı gelecek şekilde konur, her duruşta para ile birlikte gerçekçi kamerayla çizilir; çekirdek
// en, derinlik, yükseklik ve kademeleri geri bulmalı.
// Kullanım: photo_views_test [deneme] [--part ad] [--dump klasör] [--turned]
#include "../photo_views.h"
#ifdef WITH_OCCT
#include "../photo_cad.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>

using namespace stepviewer::photo;

namespace {
constexpr double kPi = 3.14159265358979323846;

// Dışbükey ilkel: kutu ya da eksene paralel silindir / koni; add = false ise oyuk.
struct Prim {
  bool add;
  int type;          // 0 kutu, 1/2/3: X/Y/Z eksenli silindir
  double a[6];       // kutu: x0 y0 z0 x1 y1 z1; silindir: merkez (öteki iki eksen), r, uç0, uç1, r1
};
Prim B(double x0, double y0, double z0, double x1, double y1, double z1, bool add = true) { return {add, 0, {x0, y0, z0, x1, y1, z1}}; }
Prim C(int ax, double c0, double c1, double r, double e0, double e1, bool add = true, double r1 = -1) {
  return {add, ax + 1, {c0, c1, r, e0, e1, r1 < 0 ? r : r1}};
}
struct Part {
  std::string name;
  double size[3];
  std::vector<Prim> p;
  bool turned = false;
};

using Hit = std::pair<double, double>;
bool Cast(const Prim& q, const double* o, const double* d, Hit& h, int& nAxis) {
  double t0 = -1e18, t1 = 1e18;
  nAxis = 2;
  auto slab = [&](int k, double a, double b) {
    if (std::fabs(d[k]) < 1e-12) return o[k] > a && o[k] < b;
    double u = (a - o[k]) / d[k], v = (b - o[k]) / d[k];
    if (u > v) std::swap(u, v);
    if (u > t0) t0 = u, nAxis = k;
    t1 = std::min(t1, v);
    return t0 < t1;
  };
  if (q.type == 0) {
    for (int k = 0; k < 3; ++k)
      if (!slab(k, q.a[k], q.a[k + 3])) return false;
    h = {t0, t1};
    return true;
  }
  const int ax = q.type - 1, u = ax == 0 ? 1 : 0, v = ax == 2 ? 1 : 2;
  if (!slab(ax, q.a[3], q.a[4])) return false;
  // r(s) = r0 + k*(s - e0)
  const double k = (q.a[5] - q.a[2]) / (q.a[4] - q.a[3]);
  const double ou = o[u] - q.a[0], ov = o[v] - q.a[1], r0 = q.a[2] + k * (o[ax] - q.a[3]), rd = k * d[ax];
  const double A = d[u] * d[u] + d[v] * d[v] - rd * rd, Bb = ou * d[u] + ov * d[v] - r0 * rd, Cc = ou * ou + ov * ov - r0 * r0;
  if (std::fabs(A) < 1e-15) {
    if (Cc > 0) return false;
  } else {
    const double D = Bb * Bb - A * Cc;
    if (D <= 0) return false;
    double s0 = (-Bb - std::sqrt(D)) / A, s1 = (-Bb + std::sqrt(D)) / A;
    if (s0 > s1) std::swap(s0, s1);
    if (s0 > t0) t0 = s0, nAxis = 3 + ax;
    t1 = std::min(t1, s1);
  }
  h = {t0, t1};
  return t0 < t1;
}

// Işın katıya nerede giriyor; değmiyorsa false.
bool Trace(const Part& part, const double* o, const double* d, double& t, int& nAxis, double tMin = 1e-6) {
  struct E {
    double t;
    int id;
    bool in;
    int n;
  };
  E ev[64];
  int n = 0;
  int inside[32] = {};
  for (size_t i = 0; i < part.p.size(); ++i) {
    Hit h;
    int na;
    if (!Cast(part.p[i], o, d, h, na)) continue;
    ev[n++] = {h.first, (int)i, true, na};
    ev[n++] = {h.second, (int)i, false, na};
  }
  if (!n) return false;
  std::sort(ev, ev + n, [](const E& a, const E& b) { return a.t < b.t; });
  auto solid = [&] {
    bool s = false;
    for (size_t i = 0; i < part.p.size(); ++i)
      if (inside[i]) s = part.p[i].add;  // sonraki ilkel öncekini ezer
    return s;
  };
  for (int i = 0; i < n; ++i) {
    inside[ev[i].id] = ev[i].in;
    if (i + 1 < n && ev[i + 1].t - ev[i].t < 1e-9) continue;
    if (ev[i].t > tMin && solid()) {
      t = ev[i].t;
      nAxis = ev[i].n;
      return true;
    }
  }
  return false;
}

struct Scene {
  double f, cx, cy, H, nx, ny;
  double M[3][3];           // masa -> parça ekseni
  double off[3];            // parça = M * (masa - yer) + off
  double px, py;
  double coinX, coinY, coinR, coinT;
  int bg, metal;
  double lightX, lightY, shadow, noise, blur;
};

void Render(const Part& part, const Scene& s, int W, int H, std::vector<uint8_t>& out, unsigned seed) {
  std::vector<float> buf((size_t)W * H * 3);
  out.assign((size_t)W * H * 4, 255);
  const double n[3] = {s.nx, s.ny, -std::sqrt(1 - s.nx * s.nx - s.ny * s.ny)};
  double e1[3] = {1 - n[0] * n[0], -n[0] * n[1], -n[0] * n[2]};
  const double l = std::sqrt(e1[0] * e1[0] + e1[1] * e1[1] + e1[2] * e1[2]);
  for (double& v : e1) v /= l;
  const double e2[3] = {e1[1] * n[2] - e1[2] * n[1], e1[2] * n[0] - e1[0] * n[2], e1[0] * n[1] - e1[1] * n[0]};
  auto local = [&](const double* w, bool dir, double* o) {  // masa (x, y aşağı, z yukarı) -> parça
    const double a[3] = {w[0] - (dir ? 0 : s.px), -(w[1] - (dir ? 0 : s.py)), w[2]};
    for (int i = 0; i < 3; ++i) o[i] = s.M[i][0] * a[0] + s.M[i][1] * a[1] + s.M[i][2] * a[2] + (dir ? 0 : s.off[i]);
  };
  auto shade = [&](double u, double v, float* o) {
    const double d[3] = {(u - s.cx) / s.f, (v - s.cy) / s.f, 1};
    const double k = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
    const double a = (d[0] * e1[0] + d[1] * e1[1] + d[2] * e1[2]) / -k, b = (d[0] * e2[0] + d[1] * e2[1] + d[2] * e2[2]) / -k;
    const double light = 1 + s.lightX * a + s.lightY * b;
    const double O[3] = {0, 0, s.H}, D[3] = {a, b, -1};
    double po[3], pd[3], t;
    local(O, false, po);
    local(D, true, pd);
    int na = 0;
    double col[3];
    if (Trace(part, po, pd, t, na) && t < s.H + 1e-6) {
      // Yüz yönüne göre aydınlık
      double nn[3] = {0, 0, 0};
      const double p[3] = {po[0] + t * pd[0], po[1] + t * pd[1], po[2] + t * pd[2]};
      if (na < 3) {
        nn[na] = pd[na] > 0 ? -1 : 1;
      } else {
        // Silindir: en yakın eksene göre
        double bd = 1e9;
        for (const Prim& q : part.p) {
          if (q.type != na - 2) continue;
          const int ax = q.type - 1, uu = ax == 0 ? 1 : 0, vv = ax == 2 ? 1 : 2;
          const double r = std::hypot(p[uu] - q.a[0], p[vv] - q.a[1]), e = std::fabs(r - q.a[2]);
          if (e < bd) bd = e, nn[0] = nn[1] = nn[2] = 0, nn[uu] = (p[uu] - q.a[0]) / r * (q.add ? 1 : -1), nn[vv] = (p[vv] - q.a[1]) / r * (q.add ? 1 : -1);
        }
      }
      // parça -> masa yönü (dik matrisin devriği)
      double w[3] = {0, 0, 0};
      for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) w[j] += s.M[i][j] * nn[i];
      const double lum = 0.62 + 0.36 * std::max(0.0, w[2]) + 0.10 * (0.6 * -w[0] + 0.5 * w[1]);
      if (s.metal == 0) col[0] = 86, col[1] = 88, col[2] = 92;
      if (s.metal == 1) col[0] = 172, col[1] = 175, col[2] = 180;
      if (s.metal == 2) col[0] = 180, col[1] = 54, col[2] = 46;
      for (double& q : col) q *= lum;
    } else {
      const double X0 = a * s.H, Y0 = b * s.H, Xc = a * (s.H - s.coinT), Yc = b * (s.H - s.coinT);
      const double r1 = std::hypot(Xc - s.coinX, Yc - s.coinY), r0 = std::hypot(X0 - s.coinX, Y0 - s.coinY);
      if (r1 < s.coinR) {
        const bool inner = r1 < s.coinR * 0.68;
        const double tx = 1 + 0.10 * std::sin(Xc * 3.1) * std::sin(Yc * 2.7) + (r1 > s.coinR * 0.93 ? 0.08 : 0);
        col[0] = (inner ? 172 : 176) * tx, col[1] = (inner ? 140 : 174) * tx, col[2] = (inner ? 84 : 170) * tx;
      } else if (r0 < s.coinR) {
        col[0] = 108, col[1] = 106, col[2] = 102;
      } else {
        if (s.bg == 0) col[0] = 226, col[1] = 224, col[2] = 218;
        if (s.bg == 1) col[0] = 40, col[1] = 43, col[2] = 48;
        if (s.bg == 2) {
          const double g = 1 + 0.06 * std::sin(Y0 * 0.9 + 1.5 * std::sin(X0 * 0.05)) + 0.03 * std::sin(Y0 * 3.1);
          col[0] = 190 * g, col[1] = 150 * g, col[2] = 104 * g;
        }
        if (s.shadow > 0) {
          double sh = 0;
          for (int i = 0; i < 9; ++i) {  // geniş ışık: birkaç gölge ışını
            const double P[3] = {X0, Y0, 0.01}, L[3] = {-0.6 - 0.07 * (i % 3), -0.4 - 0.07 * (i / 3), 1};
            double lp[3], ld[3], tt;
            int nq;
            local(P, false, lp);
            local(L, true, ld);
            if (Trace(part, lp, ld, tt, nq)) sh += 1.0 / 9;
          }
          for (double& q : col) q *= 1 - s.shadow * sh;
        }
      }
    }
    for (int k2 = 0; k2 < 3; ++k2) o[k2] = (float)(col[k2] * light);
  };
  std::vector<std::thread> th;
  const int nt = std::max(1u, std::thread::hardware_concurrency());
  for (int t = 0; t < nt; ++t)
    th.emplace_back([&, t] {
      for (int y = t; y < H; y += nt)
        for (int x = 0; x < W; ++x) {
          float a[3] = {0, 0, 0};
          for (int j = 0; j < 2; ++j) {
            float q[3];
            shade(x + (j ? 0.25 : -0.25), y + (j ? -0.25 : 0.25), q);
            for (int k = 0; k < 3; ++k) a[k] += q[k] / 2;
          }
          for (int k = 0; k < 3; ++k) buf[3 * ((size_t)y * W + x) + k] = a[k];
        }
    });
  for (auto& t : th) t.join();
  const int r = std::max(0, (int)std::lround(s.blur));
  if (r > 0) {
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
    for (int k = 0; k < 3; ++k) out[4 * i + k] = (uint8_t)std::min(255.f, std::max(0.f, buf[3 * i + k] + g(rng)));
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

std::vector<Part> Parts() {
  std::vector<Part> o;
  // L braket: taban 100x60x10, arka duvar 12 mm, 50 yükseklik; tabanda 2, duvarda 2 delik
  o.push_back({"lbraket", {100, 60, 50}, {B(0, 0, 0, 100, 60, 10), B(0, 48, 0, 100, 60, 50), C(2, 25, 24, 5.5, -1, 60, false), C(2, 75, 24, 5.5, -1, 60, false),
                                         C(1, 25, 32, 4.5, 40, 70, false), C(1, 75, 32, 4.5, 40, 70, false)}});
  // Kademeli blok: 80x50x20 taban, üstünde 40x50x20 kademe, boydan boya yan delik
  o.push_back({"kademe", {80, 50, 40}, {B(0, 0, 0, 80, 50, 18), B(0, 0, 0, 44, 50, 40), C(1, 22, 27, 7, -5, 60, false)}});
  // Taban + yuvarlak göbek + ortadan delik
  o.push_back({"gobek", {90, 70, 45}, {B(0, 0, 0, 90, 70, 12), C(2, 45, 35, 20, 0, 45), C(2, 45, 35, 10, -1, 50, false), C(2, 12, 12, 4.5, -1, 20, false),
                                      C(2, 78, 12, 4.5, -1, 20, false), C(2, 78, 58, 4.5, -1, 20, false), C(2, 12, 58, 4.5, -1, 20, false)}});
  // U yatak: taban + iki kulak, kulaklarda karşılıklı delik
  o.push_back({"uyatak", {70, 40, 55}, {B(0, 0, 0, 70, 40, 12), B(0, 0, 0, 12, 40, 55), B(58, 0, 0, 70, 40, 55), C(0, 20, 38, 8, -1, 80, false)}});
  // Küçük, alçak parça
  o.push_back({"kucuk", {40, 30, 16}, {B(0, 0, 0, 40, 30, 6), B(10, 0, 0, 30, 30, 16), C(2, 5, 15, 2.25, -1, 9, false), C(2, 35, 15, 2.25, -1, 9, false)}});
  // Taban + ucu yuvarlak kulak (yan delikli)
  o.push_back({"kulak", {80, 40, 50}, {B(0, 0, 0, 80, 40, 10), B(34, 0, 0, 46, 40, 30), C(0, 20, 30, 20, 34, 46), C(0, 20, 30, 8, -1, 90, false),
                                       C(2, 12, 20, 4.5, -1, 20, false), C(2, 68, 20, 4.5, -1, 20, false)}});
  // Üstten açık yarıklı, kademeli blok
  o.push_back({"yarik", {90, 60, 35}, {B(0, 0, 0, 90, 60, 15), B(0, 0, 0, 50, 60, 35), B(60, 22, -1, 91, 38, 16, false), C(2, 25, 30, 6, -1, 40, false)}});
  // Köşeleri yuvarlak kapak, ortası yuvarlak çıkıntılı
  o.push_back({"kapak", {100, 70, 25}, {B(10, 0, 0, 90, 70, 12), B(0, 10, 0, 100, 60, 12), C(2, 10, 10, 10, 0, 12), C(2, 90, 10, 10, 0, 12), C(2, 90, 60, 10, 0, 12),
                                        C(2, 10, 60, 10, 0, 12), C(2, 50, 35, 18, 0, 25), C(2, 50, 35, 8, -1, 30, false), C(2, 10, 10, 3.5, -1, 20, false),
                                        C(2, 90, 10, 3.5, -1, 20, false), C(2, 90, 60, 3.5, -1, 20, false), C(2, 10, 60, 3.5, -1, 20, false)}});
  // Basamaklı büyük parça
  o.push_back({"merdiven", {120, 70, 60}, {B(0, 0, 0, 120, 70, 20), B(0, 0, 0, 80, 70, 40), B(0, 0, 0, 40, 70, 60), C(2, 100, 35, 6.5, -1, 70, false)}});
  return o;
}
// Kurulan katı ile gerçeğin farkı (hacmin yüzdesi)
bool Within(const std::vector<Prim>& prims, const double* q) {
  bool in = false;
  for (const Prim& p : prims) {
    bool h = true;
    if (p.type == 0) {
      for (int k = 0; k < 3; ++k) h &= q[k] > p.a[k] && q[k] < p.a[k + 3];
    } else {
      const int ax = p.type - 1, u = ax == 0 ? 1 : 0, v = ax == 2 ? 1 : 2;
      const double r = p.a[2] + (p.a[5] - p.a[2]) * (q[ax] - p.a[3]) / (p.a[4] - p.a[3]);
      h = q[ax] > p.a[3] && q[ax] < p.a[4] && std::hypot(q[u] - p.a[0], q[v] - p.a[1]) < r;
    }
    if (h) in = p.add;
  }
  return in;
}
bool InLoop(const FitLoop& l, double u, double v) {
  if (l.circle) return std::hypot(u - l.cx, v - l.cy) < l.r;
  bool in = false;
  const size_t n = l.v.size() / 3;
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    const double ax = l.v[3 * i], ay = l.v[3 * i + 1], bx = l.v[3 * j], by = l.v[3 * j + 1], b = l.v[3 * i + 2];
    const int m = std::fabs(b) > 1e-9 ? 24 : 1;
    double px = ax, py = ay;
    const double th = 4 * std::atan(b), c = std::hypot(bx - ax, by - ay), R = m > 1 ? c / (2 * std::sin(th / 2)) : 0, h = R * std::cos(th / 2);
    const double cx = 0.5 * (ax + bx) - h * (by - ay) / std::max(1e-9, c), cy = 0.5 * (ay + by) + h * (bx - ax) / std::max(1e-9, c);
    for (int k = 1; k <= m; ++k) {
      double x = bx, y = by;
      if (k < m) {
        const double a = std::atan2(ay - cy, ax - cx) + th * k / m;
        x = cx + std::fabs(R) * std::cos(a), y = cy + std::fabs(R) * std::sin(a);
      }
      if ((py > v) != (y > v) && u < px + (v - py) / (y - py) * (x - px)) in = !in;
      px = x, py = y;
    }
  }
  return in;
}
double SolidDiff(const Part& part, const FuseResult& f, std::mt19937& rng) {
  std::uniform_real_distribution<double> U(0, 1);
  int bad = 0, vol = 0;
  for (int i = 0; i < 60000; ++i) {
    double q[3], r[3];
    for (int k = 0; k < 3; ++k) q[k] = U(rng) * part.size[k], r[k] = q[k] / part.size[k] * f.size[k];
    const double uv[3][3] = {{r[0], r[1], r[2]}, {r[0], r[2], f.size[1] - r[1]}, {f.size[1] - r[1], r[2], f.size[0] - r[0]}};
    bool in = true;
    for (int v = 0; v < 3 && in; ++v) {
      if (!f.view[v].present) continue;
      in = InLoop(f.view[v].loops[0], uv[v][0], uv[v][1]);
      for (size_t j = 1; j < f.view[v].loops.size() && in; ++j)
        if (!f.view[v].boss[j] && !f.view[v].loops[j].inner && InLoop(f.view[v].loops[j], uv[v][0], uv[v][1])) in = false;
    }
    for (const Block& b : f.blocks) {
      const double* w = uv[b.view];
      if (!in || w[0] < b.u0 || w[0] > b.u1 || w[1] < b.v0 || w[1] > b.v1 || w[2] < b.h0 || w[2] > b.h1) continue;
      if (b.state == 2) in = false;
      if (b.state == 1 && std::hypot(w[0] - 0.5 * (b.u0 + b.u1), w[1] - 0.5 * (b.v0 + b.v1)) > 0.25 * (b.u1 - b.u0 + b.v1 - b.v0)) in = false;
    }
    const bool t = Within(part.p, q);
    vol += t;
    bad += t != in;
  }
  return 100.0 * bad / std::max(1, vol);
}

#ifdef WITH_OCCT
stepviewer::Sketch ToSketch(const FusedView& v, std::vector<stepviewer::HoleFeature>& feat) {
  stepviewer::Sketch o;
  for (size_t i = 0; i < v.loops.size(); ++i) {
    const FitLoop& l = v.loops[i];
    if (i > 0 && (l.inner || v.boss[i])) continue;
    stepviewer::SketchLoop s;
    s.circle = l.circle;
    s.cx = l.cx, s.cy = l.cy, s.r = l.r;
    for (size_t k = 0; k + 2 < l.v.size(); k += 3) {
      s.pts.push_back(l.v[k]), s.pts.push_back(l.v[k + 1]);
      s.bulge.push_back(l.v[k + 2]);
    }
    o.push_back(std::move(s));
    feat.push_back({});
  }
  return o;
}
stepviewer::PhotoCadResult Build(const FuseResult& f, const std::string& path) {
  stepviewer::ViewsInput in;
  for (int v = 0; v < 3; ++v) {
    if (f.view[v].present) in.view[v] = ToSketch(f.view[v], in.features[v]);
    in.back[v] = f.view[v].back;
    in.size[v] = f.size[v];
  }
  for (const Block& b : f.blocks) in.blocks.push_back({b.view, b.u0, b.v0, b.u1, b.v1, b.h0, b.h1, b.state});
  in.hullVolume = f.hullVolume;
  in.profile = f.profile;
  return stepviewer::BuildViewsSolid(in, path, "test");
}
#endif

double gTruth[2] = {0, 0};  // son fotoğrafta kalan gerçek eğim hatası (düzeltilmiş resim eksenlerinde, rad)
void PutPhoto(FILE* o, const ViewPhoto& p) {
  auto w = [&](const auto& x) { std::fwrite(&x, sizeof(x), 1, o); };
  w(p.mm), w(p.footX), w(p.footY), w(p.coinX), w(p.coinY), w(p.pose), w(p.turn), w(gTruth);
  w(p.loops.size());
  for (const RawLoop& l : p.loops) {
    w(l.hole), w(l.inner), w(l.rim), w(l.pts.size());
    std::fwrite(l.pts.data(), 8, l.pts.size(), o);
  }
}
bool GetPhoto(FILE* o, ViewPhoto& p) {
  bool ok = true;
  auto r = [&](auto& x) { ok = ok && std::fread(&x, sizeof(x), 1, o) == 1; };
  r(p.mm), r(p.footX), r(p.footY), r(p.coinX), r(p.coinY), r(p.pose), r(p.turn), r(gTruth);
  size_t n = 0;
  r(n);
  for (size_t i = 0; i < n && ok; ++i) {
    RawLoop l;
    size_t m = 0;
    r(l.hole), r(l.inner), r(l.rim), r(m);
    l.pts.resize(m);
    ok = ok && std::fread(l.pts.data(), 8, m, o) == m;
    p.loops.push_back(std::move(l));
  }
  p.present = ok;
  return ok;
}
// Sonuç çiziminin fotoğraftaki kenara uzaklığı (mm): ham kontur noktalarından iz çizgisine, %90 değeri.
// eski: tek afin eşlemle çizilseydi.
double TraceGap(const FusedView& f, const ViewPhoto& p, bool old) {
  std::vector<double> all;
  for (size_t i = 0; i < f.loops.size(); ++i) {
    const FitLoop& l = f.loops[i];
    if (l.src < 0 || (size_t)l.src >= p.loops.size() || l.inner) continue;
    std::vector<double> t = i < f.trace.size() ? f.trace[i] : std::vector<double>();
    auto map = [&](double u, double v, double& x, double& y) {
      x = f.toPixel[0] * u + f.toPixel[1] * v + f.toPixel[2], y = f.toPixel[3] * u + f.toPixel[4] * v + f.toPixel[5];
    };
    if (old || t.empty()) {
      t.clear();
      double x, y;
      if (l.circle) {
        map(l.cx, l.cy, x, y);
        t = {x, y, l.r * std::hypot(f.toPixel[0], f.toPixel[3])};
      } else {
        for (size_t q = 0; q + 2 < l.v.size(); q += 3) map(l.v[q], l.v[q + 1], x, y), t.push_back(x), t.push_back(y);
      }
    }
    const std::vector<double>& r = p.loops[(size_t)l.src].pts;
    const double sg = f.toPixel[0] * f.toPixel[4] - f.toPixel[1] * f.toPixel[3] > 0 ? 1 : -1;
    std::vector<double> c = t;
    if (!l.circle && !old && i < f.trace.size() && !f.trace[i].empty()) {  // x, y, kenar
      c.clear();
      for (size_t q = 0; q + 2 < t.size(); q += 3) c.push_back(t[q]), c.push_back(t[q + 1]);
    } else if (!l.circle) {  // yayları aç
      c.clear();
      const size_t n = t.size() / 2;
      for (size_t q = 0; q < n; ++q) {
        const size_t j = (q + 1) % n;
        const double b = l.v[3 * q + 2] * sg, ax = t[2 * q], ay = t[2 * q + 1], bx = t[2 * j], by = t[2 * j + 1];
        for (int k = 0; k < (std::fabs(b) > 1e-9 ? 16 : 1); ++k) {
          const double w = k / 16.0, th = 4 * std::atan(b), len = std::hypot(bx - ax, by - ay);
          if (std::fabs(b) < 1e-9 || len < 1e-9) {
            c.push_back(ax), c.push_back(ay);
            continue;
          }
          const double R = len / (2 * std::sin(th / 2)), h = R * std::cos(th / 2);
          const double cx = 0.5 * (ax + bx) - h * (by - ay) / len, cy = 0.5 * (ay + by) + h * (bx - ax) / len, a0 = std::atan2(ay - cy, ax - cx);
          c.push_back(cx + std::fabs(R) * std::cos(a0 + th * w)), c.push_back(cy + std::fabs(R) * std::sin(a0 + th * w));
        }
      }
    }
    for (size_t k = 0; k + 1 < r.size(); k += 8) {
      double d = 1e18;
      if (l.circle) {
        d = std::fabs(std::hypot(r[k] - c[0], r[k + 1] - c[1]) - c[2]);
      } else {
        const size_t n = c.size() / 2;
        for (size_t q = 0; q < n; ++q) {
          const size_t j = (q + 1) % n;
          const double dx = c[2 * j] - c[2 * q], dy = c[2 * j + 1] - c[2 * q + 1], L = dx * dx + dy * dy;
          const double w = L > 0 ? std::min(1.0, std::max(0.0, ((r[k] - c[2 * q]) * dx + (r[k + 1] - c[2 * q + 1]) * dy) / L)) : 0;
          d = std::min(d, std::hypot(r[k] - c[2 * q] - w * dx, r[k + 1] - c[2 * q + 1] - w * dy));
        }
      }
      all.push_back(d * p.mm);
    }
  }
  if (all.empty()) return 0;
  std::sort(all.begin(), all.end());
  return all[(size_t)(0.9 * (all.size() - 1))];
}
double gBias[2] = {0, 0};  // bütün fotoğraflarda ortak eğim hatası (telefon algılayıcısı + masa), rad
void NewBias(unsigned seed) {
  std::mt19937 r(900 + seed);
  std::normal_distribution<double> G(0, 1);
  const char* b = std::getenv("PV_TILTBIAS");
  for (double& q : gBias) q = b ? std::atof(b) * kPi / 180 * G(r) : 0;
}
// Parçayı kurulan sahnede çizer, uygulamadaki sırayla ölçer.
bool Shoot(const Part& part, const Scene& s, const std::string& tag0, const std::string& dump, unsigned seed, double ox, double oy, std::mt19937& rng, ViewPhoto& q, double& msA) {
  std::normal_distribution<double> G(0, 1);
  const int W = 1920, H = 2560;
  bool ok = true;
  std::vector<uint8_t> im;
  const char* cache = std::getenv("PV_CACHE");
  const std::string& tag = tag0;
  const std::string cf = cache ? std::string(cache) + "/v3_" + tag + ".raw" : "";
  // PV_NOTILT: galeriden gelen fotoğraf gibi eğim bilinmez; PV_TILTNOISE: algılayıcı ile masa arasındaki fark (derece)
  const char* tn = std::getenv("PV_TILTNOISE");
  const double upNoise = tn ? std::atof(tn) * kPi / 180 : 0.006;
  const std::string kind = std::getenv("PV_NOTILT") ? "n" : (tn ? std::string("t") + tn : "") + (std::getenv("PV_TILTBIAS") ? std::string("b") + std::getenv("PV_TILTBIAS") : "");
  const std::string sf = cache ? std::string(cache) + "/s5" + kind + "_" + tag + ".seg" : "";
  if (FILE* in = cache && dump.empty() ? std::fopen(sf.c_str(), "rb") : nullptr) {
    const bool got = GetPhoto(in, q);
    std::fclose(in);
    if (got) return true;
    q = ViewPhoto();
  }
  if (FILE* in = cache ? std::fopen(cf.c_str(), "rb") : nullptr) {
    im.resize((size_t)W * H * 4);
    if (std::fread(im.data(), 1, im.size(), in) != im.size()) return false;
    std::fclose(in);
  } else {
    Render(part, s, W, H, im, seed);
    if (FILE* o = cache ? std::fopen(cf.c_str(), "wb") : nullptr) {
      std::fwrite(im.data(), 1, im.size(), o);
      std::fclose(o);
    }
  }
  const double k = s.f / s.H, hx = s.cx + (s.coinX - ox) * k, hy = s.cy + (s.coinY - oy) * k;
  if (!dump.empty()) {
    WritePpm(dump + "/" + tag + ".ppm", im.data(), W, H);
  }
  const ImageView iv{im.data(), W, H, 4 * W};
  const auto t0 = std::chrono::steady_clock::now();
  const CoinFit coin = FindCoin(iv, hx + 20 * G(rng), hy + 20 * G(rng), s.coinR * k * (1 + 0.1 * G(rng)));
  const double up[3] = {s.nx + gBias[0] + upNoise * G(rng), -(s.ny + gBias[1] + upNoise * G(rng)), std::sqrt(1 - s.nx * s.nx - s.ny * s.ny)};
  // Para dairesi, yer çekimi yönü ve odak: uygulamanın kamerası da bunları fotoğrafla saklar
  if (FILE* o = dump.empty() ? nullptr : std::fopen((dump + "/" + tag + ".txt").c_str(), "w")) {
    std::fprintf(o, "%.4f %.4f %.4f %.5f %.5f %.5f %.4f\n", hx / W, hy / H, s.coinR * k / W, up[0], up[1], up[2], s.f / std::max(W, H));
    std::fclose(o);
  }
  Pose pose = coin.ok ? SolvePose(coin, 26.15, 1.9, s.f * (1 + 0.01 * G(rng)), W, H, std::getenv("PV_NOTILT") ? nullptr : up) : Pose();
  Rectified r0, r1;
  SegmentOptions so;
  ok = pose.ok && Rectify(iv, pose, 26.15, 0, 1000, r0);
  Segmentation g0, g1;
  if (ok) {
    so.coinX = r0.coinX, so.coinY = r0.coinY, so.coinR = r0.coinR, so.findInner = false;
    g0 = SegmentPart({r0.rgba.data(), r0.w, r0.h, r0.w * 4}, so);
    if (g0.ok && TiltFromEdges(pose, coin, 26.15, 1.9, W, H, r0, g0.loops[0]) && Rectify(iv, pose, 26.15, 0, 1000, r0)) {
      so.coinX = r0.coinX, so.coinY = r0.coinY, so.coinR = r0.coinR;
      g0 = SegmentPart({r0.rgba.data(), r0.w, r0.h, r0.w * 4}, so);
    }
    ok = g0.ok && Rectify(iv, pose, 26.15, g0.dominantAngle, 2600, r1);
  }
  if (ok) {
    so.coinX = r1.coinX, so.coinY = r1.coinY, so.coinR = r1.coinR, so.footX = r1.footX, so.footY = r1.footY, so.findInner = true;
    g1 = SegmentPart({r1.rgba.data(), r1.w, r1.h, r1.w * 4}, so);
    ok = g1.ok;
  }
  msA += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  if (!ok) {
    std::printf("%s: olcum basarisiz (para %d poz %d kontur %d %d)\n", tag0.c_str(), coin.ok, pose.ok, g0.ok, g1.ok);
    return false;
  }
  if (!dump.empty()) {
    std::vector<uint8_t> z = r1.rgba;
    for (const RawLoop& l : g1.loops)
      for (size_t i = 0; i < l.pts.size(); i += 2)
        for (int a = -1; a <= 1; ++a)
          for (int b = -1; b <= 1; ++b) {
            const int X = (int)l.pts[i] + a, Y = (int)l.pts[i + 1] + b;
            if (X < 0 || Y < 0 || X >= r1.w || Y >= r1.h) continue;
            uint8_t* zp = &z[4 * ((size_t)Y * r1.w + X)];
            zp[0] = 0, zp[1] = 220, zp[2] = l.inner ? 255 : 0;
          }
    WritePpm(dump + "/" + tag + "_duz.ppm", z.data(), r1.w, r1.h);
  }
  q.present = true;
  q.loops = g1.loops;
  q.mm = r1.mm;
  q.footX = r1.footX, q.footY = r1.footY, q.coinX = r1.coinX, q.coinY = r1.coinY;
  q.pose = pose;
  q.turn = r1.rot;
  {  // gerçek düşeyin düzeltilmiş resimdeki yönü (kalan eğim hatası, rad)
    double e1[3] = {1 - pose.n[0] * pose.n[0], -pose.n[0] * pose.n[1], -pose.n[0] * pose.n[2]};
    const double l = std::sqrt(e1[0] * e1[0] + e1[1] * e1[1] + e1[2] * e1[2]);
    for (double& z : e1) z /= l;
    const double* n = pose.n;
    const double e2[3] = {e1[1] * n[2] - e1[2] * n[1], e1[2] * n[0] - e1[0] * n[2], e1[0] * n[1] - e1[1] * n[0]};
    const double t[3] = {s.nx, s.ny, -std::sqrt(1 - s.nx * s.nx - s.ny * s.ny)};
    const double a = -(t[0] * e1[0] + t[1] * e1[1] + t[2] * e1[2]), b = -(t[0] * e2[0] + t[1] * e2[1] + t[2] * e2[2]);
    const double c = std::cos(r1.rot), z = std::sin(r1.rot);
    gTruth[0] = c * a + z * b, gTruth[1] = -z * a + c * b;
  }
  if (FILE* o = cache ? std::fopen(sf.c_str(), "wb") : nullptr) {
    PutPhoto(o, q);
    std::fclose(o);
  }
  return true;
}

// ---------------------------------------------------------------- döner parçalar
// p: eksen X (y = z = 0) çevresinde silindir / koniler; yatık ve dik duruş burada kurulur.
Prim R(double x0, double x1, double r, double r1 = -1, bool add = true) { return C(0, 0, 0, r, x0, x1, add, r1); }
struct TurnedPart {
  Part part;
  std::vector<double> prof;  // x, r ... gerçek yarım profil
};
std::vector<TurnedPart> TurnedParts() {
  std::vector<TurnedPart> o;
  auto add = [&](const char* name, std::vector<double> prof, std::vector<Prim> extra) {
    TurnedPart t;
    t.part.name = name;
    double L = 0, D = 0;
    for (size_t i = 0; i + 3 < prof.size(); i += 2) {
      if (prof[i + 2] > prof[i] + 1e-6) t.part.p.push_back(R(prof[i], prof[i + 2], prof[i + 1], prof[i + 3]));
      L = std::max(L, prof[i + 2]);
      D = std::max({D, 2 * prof[i + 1], 2 * prof[i + 3]});
    }
    for (const Prim& q : extra) t.part.p.push_back(q);
    t.part.size[0] = L, t.part.size[1] = t.part.size[2] = D;
    t.prof = std::move(prof);
    o.push_back(std::move(t));
  };
  // Kademeli mil: Ø20 / Ø30 / Ø40 / Ø25, uçlarda pah
  add("mil", {0, 9, 1, 10, 35, 10, 35, 15, 75, 15, 75, 20, 90, 20, 90, 12.5, 119, 12.5, 120, 11.5}, {});
  // Burç: Ø50 x 40, delik Ø30
  add("burc", {0, 25, 40, 25}, {R(-1, 41, 15, 15, false)});
  // Göbekli flanş: Ø100 x 12 + Ø50 x 40, delik Ø25, 6 x Ø9 (Ø78)
  std::vector<Prim> h = {R(-1, 60, 12.5, 12.5, false)};
  for (int i = 0; i < 6; ++i) h.push_back(C(0, 39 * std::cos(i * kPi / 3 + 0.3), 39 * std::sin(i * kPi / 3 + 0.3), 4.5, -1, 13, false));
  add("flans", {0, 50, 12, 50, 12, 25, 40, 25}, h);
  // Konik uçlu pim
  add("konik", {0, 6, 25, 12, 60, 12, 60, 18, 72, 18}, {});
  // Enine delikli mil
  add("delikmil", {0, 12, 80, 12}, {C(1, 20, 0, 4, -20, 20, false), C(1, 60, 0, 3, -20, 20, false)});
  // Kısa kasnak: kanallı
  add("kasnak", {0, 30, 6, 30, 6, 22, 18, 22, 18, 30, 24, 30}, {R(-1, 30, 8, 8, false)});
  return o;
}

double ProfR(const std::vector<double>& p, int step, double x) {
  double r = 0;
  for (size_t i = 0; i + (size_t)step + 1 < p.size(); i += (size_t)step) {
    const double a = p[i], b = p[i + (size_t)step];
    if (x < a - 1e-9 || x > b + 1e-9 || b - a < 1e-9) continue;
    r = std::max(r, p[i + 1] + (x - a) / (b - a) * (p[i + (size_t)step + 1] - p[i + 1]));
  }
  return r;
}

int TurnedTest(int trials, const std::string& only, const std::string& dump) {
  int bad = 0, runs = 0;
  for (const TurnedPart& tp : TurnedParts()) {
    const Part& part = tp.part;
    if (!only.empty() && part.name != only) continue;
    const double L = part.size[0], D = part.size[1];
    // Masaya değdiği doğru: ağırlık merkezinin altındaki dışbükey zarf kenarı
    double m = 0, c = 0;
    for (double x = 0.05; x < L; x += 0.1) m += std::pow(ProfR(tp.prof, 2, x), 2), c += x * std::pow(ProfR(tp.prof, 2, x), 2);
    c /= m;
    double k = 0, r0 = 0, best = 1e18;
    for (size_t i = 0; i < tp.prof.size(); i += 2)
      for (size_t j = i + 2; j < tp.prof.size(); j += 2) {
        const double x0 = tp.prof[i], x1 = tp.prof[j];
        if (x0 > c || x1 < c || x1 - x0 < 1e-6) continue;
        const double kk = (tp.prof[j + 1] - tp.prof[i + 1]) / (x1 - x0), rr = tp.prof[i + 1] - kk * x0;
        bool under = true;
        for (size_t q = 0; q < tp.prof.size(); q += 2) under = under && tp.prof[q + 1] <= rr + kk * tp.prof[q] + 1e-6;
        if (under && rr + kk * c < best) best = rr + kk * c, k = kk, r0 = rr;
      }
    if (part.name == "flans" || part.name == "kasnak") k = 0, r0 = D / 2;  // altına destek konmuş
    const double al = std::atan(k), ca = std::cos(al), sa = std::sin(al);  // eksen yukarı doğru eğik: z = r0*ca + ...
    for (int t = std::getenv("PV_ONLY") ? std::atoi(std::getenv("PV_ONLY")) : 0; t < trials; ++t) {
      std::mt19937 rng(300 + t * 19 + (unsigned)part.name.size());
      std::normal_distribution<double> G(0, 1);
      std::uniform_real_distribution<double> U(0, 1);
      ViewPhoto ph[2];
      double msA = 0;
      bool ok = true;
      NewBias(31 * t + (unsigned)part.name.size());
      const int bg = t % 3, metal = bg == 1 ? 1 : (bg == 2 ? 0 : (t % 2 ? 2 : 0));
      for (int v = 0; v < (L > 1.5 * D ? 1 : 2) && ok; ++v) {
        const int W = 1920, H = 2560;
        Scene s;
        const double big = std::max(L, D), field = big < 90 ? 210 : big < 170 ? 320 : 470;
        s.f = 0.78 * H;
        s.cx = 0.5 * (W - 1), s.cy = 0.5 * (H - 1);
        s.H = field * s.f / W;
        const double tilt = 5 * U(rng) * kPi / 180, az = 2 * kPi * U(rng);
        s.nx = std::sin(tilt) * std::cos(az), s.ny = std::sin(tilt) * std::sin(az);
        const double ox = s.H * s.nx, oy = s.H * s.ny;
        const double rot = (v == 0 && t % 3 == 2 ? kPi / 2 : 0) + 0.1 * G(rng);
        s.px = ox + 6 * G(rng), s.py = oy + field * 0.10 + 4 * G(rng);
        // satır: parça ekseni (x boyunca), sütun: masa ekseni (x sağ, y yukarı, z)
        const double cr = std::cos(rot), sr = std::sin(rot), roll = 2 * kPi * U(rng) * (part.name == "delikmil" ? 0 : 1);
        double ex[3], ey[3], ez[3];  // parçanın x, y, z eksenleri masada
        if (v == 0) {
          const double a[3] = {cr * ca, sr * ca, sa}, b[3] = {-sr, cr, 0}, n[3] = {-cr * sa, -sr * sa, ca};
          for (int q = 0; q < 3; ++q) ex[q] = a[q], ey[q] = std::cos(roll) * b[q] + std::sin(roll) * n[q], ez[q] = -std::sin(roll) * b[q] + std::cos(roll) * n[q];
          if (part.name == "delikmil")
            for (int q = 0; q < 3; ++q) ey[q] = n[q], ez[q] = -b[q];  // delik ekseni yukarı bakar
        } else {
          // Sağ uç yukarı
          const double a[3] = {0, 0, 1}, b[3] = {cr, sr, 0}, n[3] = {-sr, cr, 0};
          for (int q = 0; q < 3; ++q) ex[q] = a[q], ey[q] = b[q], ez[q] = n[q];
        }
        for (int q = 0; q < 3; ++q) s.M[0][q] = ex[q], s.M[1][q] = ey[q], s.M[2][q] = ez[q];
        // Yatık: eksen x = c'de masadan r0*cos + ... yükseklikte
        const double zc = v == 0 ? r0 * ca + c * k * ca + 0.0 : 0;
        for (int q = 0; q < 3; ++q) s.off[q] = (q == 0 ? (v == 0 ? c : 0) : 0) - (v == 0 ? s.M[q][2] * zc : 0);
        s.coinR = 26.15 / 2, s.coinT = 1.9;
        s.coinX = ox - field * 0.32 + 3 * G(rng);
        s.coinY = oy - field * 0.34 * H / W + 3 * G(rng);
        s.bg = bg, s.metal = metal;
        s.lightX = 0.2 * G(rng), s.lightY = 0.2 * G(rng), s.shadow = 0.35 * U(rng), s.noise = 2 + 2 * U(rng), s.blur = U(rng) < 0.5 ? 1 : 2;
        ok = Shoot(part, s, part.name + "_t" + std::to_string(t) + (v ? "_uc" : "_yan"), dump, 11 * t + v + 1, ox, oy, rng, ph[v], msA);
      }
      ++runs;
      if (!ok) {
        ++bad;
        continue;
      }
      if (std::getenv("PV_TWO")) ph[1].present = false;
      FuseOptions fo;
      if (const char* r = std::getenv("PV_ROUND")) fo.roundStep = std::atof(r);
      const auto t0 = std::chrono::steady_clock::now();
      const FuseResult f = FuseTurned(ph[0], ph[1], fo);
      const double msB = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      if (!f.ok) {
        std::printf("%s #%d: birlestirme basarisiz\n", part.name.c_str(), t);
        ++bad;
        continue;
      }
      // Profil farkı (sağ-sol yönü serbest)
      double wd[2] = {0, 0}, vol = 0;
      for (int fl = 0; fl < 2; ++fl)
        for (double x = 0.0025; x < 1; x += 0.005) {
          const double a = ProfR(tp.prof, 2, x * L), b = ProfR(f.profile, 3, (fl ? 1 - x : x) * f.size[0]);
          wd[fl] += std::fabs(a * a - b * b);
          if (!fl) vol += a * a;
        }
      const int fl = wd[1] < wd[0];
      const double e = std::max(std::fabs(f.size[0] - L), std::fabs(f.size[1] - D));
      std::printf("%-9s #%d  boy %.2f (%g) cap %.2f (%g) hata %.2f profil %%%.2f%s | tahmin ±%.2f %.2f | fark %.2f%s | yatis %.2f (%.2f)%s%s | kose %zu (%zu) | %.0f + %.0f ms\n", part.name.c_str(), t, f.size[0], L, f.size[1], D, e,
                  100 * wd[fl] / vol, fl ? " ters" : "", f.error[0], f.error[1], f.diff[1], f.mismatch[1] ? " UYUSMAZ" : "", f.tiltDeg, al * 180 / kPi, f.endFlipped ? " ucters" : "", f.notRound ? " YUVARLAKDEGIL" : "",
                  f.profile.size() / 3, tp.prof.size() / 2, msA, msB);
      if (e > 1 || 100 * wd[fl] / vol > 4) ++bad;
      if (std::getenv("PV_DEBUG")) {
        for (size_t i = 0; i < f.profile.size(); i += 3) std::printf(" (%.2f Ø%.2f%s)", f.profile[i], 2 * f.profile[i + 1], std::fabs(f.profile[i + 2]) > 1e-9 ? " y" : "");
        std::printf("\n");
        for (int v = 0; v < 2; ++v)
          for (size_t i = 1; i < f.view[v].loops.size(); ++i) {
            const FitLoop& l = f.view[v].loops[i];
            if (l.circle) std::printf("   %s daire %.2f %.2f cap %.2f%s (eksenden %.2f, %.1f derece)\n", v ? "yan" : "uc", l.cx, l.cy, 2 * l.r, l.inner ? " ic" : "", std::hypot(l.cx - f.size[1] / 2, l.cy - f.size[1] / 2),
                                      std::atan2(l.cy - f.size[1] / 2, l.cx - f.size[1] / 2) * 180 / kPi);
          }
      }
#ifdef WITH_OCCT
      const char* dir = std::getenv("PV_OUT");
      const stepviewer::PhotoCadResult r = Build(f, std::string(dir ? dir : "/tmp") + "/" + part.name + "_" + std::to_string(t) + ".step");
      double tv = 0;
      {
        std::uniform_real_distribution<double> U1(0, 1);
        std::mt19937 r2(5);
        int in = 0;
        for (int i = 0; i < 400000; ++i) {
          const double q[3] = {U1(r2) * L, (U1(r2) - 0.5) * D, (U1(r2) - 0.5) * D};
          in += Within(part.p, q);
        }
        tv = L * D * D * in / 400000.0;
      }
      std::printf("   kati: %s %s hacim %.0f (gercek %.0f, fark %%%.2f)\n", r.ok ? "tamam" : "HATA", r.error.c_str(), r.volume, tv, 100 * (r.volume - tv) / tv);
      if (!r.ok) ++bad;
#endif
      std::fflush(stdout);
    }
  }
  std::printf("%d denemede %d sorunlu\n", runs, bad);
  return bad * 5 > runs;
}
}  // namespace

int main(int argc, char** argv) {
  int trials = 3, fixedSwap = -1;
  std::string only, dump;
  bool turnedOnly = false;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--part") && i + 1 < argc)
      only = argv[++i];
    else if (!std::strcmp(argv[i], "--dump") && i + 1 < argc)
      dump = argv[++i];
    else if (!std::strcmp(argv[i], "--turned"))
      turnedOnly = true;
    else if (!std::strcmp(argv[i], "--turn") && i + 1 < argc)
      fixedSwap = std::atoi(argv[++i]);  // ön / yan fotoğraf yanlış duruşta
    else
      trials = std::atoi(argv[i]);
  }
  if (turnedOnly) return TurnedTest(trials, only, dump);
  std::vector<double> all;
  int bad = 0, runs = 0;
  for (const Part& part : Parts()) {
    if (!only.empty() && part.name != only) continue;
    for (int t = std::getenv("PV_ONLY") ? std::atoi(std::getenv("PV_ONLY")) : 0; t < trials; ++t) {
      std::mt19937 rng(100 + t * 17 + (unsigned)part.name.size());
      std::normal_distribution<double> G(0, 1);
      std::uniform_real_distribution<double> U(0, 1);
      ViewPhoto ph[3];
      const char* names[3] = {"ust", "on", "yan"};
      double msA = 0;
      bool ok = true;
      NewBias(31 * t + (unsigned)part.name.size());
      const int bg = t % 3, metal = bg == 1 ? 1 : (bg == 2 ? 0 : (t % 2 ? 2 : 0));
      double truth[3][2] = {};
      for (int v = 0; v < 3 && ok; ++v) {
        const int W = 1920, H = 2560;
        // masa -> parça: görünüşte sağ = u, resimde yukarı = v, kameraya doğru = w
        double u[3] = {1, 0, 0}, vv[3] = {0, 1, 0}, w[3] = {0, 0, 1};
        if (v == 1) vv[1] = 0, vv[2] = 1, w[2] = 0, w[1] = -1;                        // ön
        if (v == 2) u[0] = 0, u[1] = -1, vv[1] = 0, vv[2] = 1, w[2] = 0, w[0] = -1;   // sol yan
        const bool wrong = fixedSwap >= 0 && v == (fixedSwap % 2 ? 2 : 1);
        if (wrong && fixedSwap < 2) {  // karşı yüz
          for (int k = 0; k < 3; ++k) u[k] = -u[k], w[k] = -w[k];
        } else if (wrong) {  // 90 derece dönük
          double q[3];
          for (int k = 0; k < 3; ++k) q[k] = u[k], u[k] = vv[k], vv[k] = -q[k];
        }
        Scene s;
        auto span = [&](const double* d) { return std::fabs(d[0]) * part.size[0] + std::fabs(d[1]) * part.size[1] + std::fabs(d[2]) * part.size[2]; };
        const double su = span(u), sv = span(vv), sw = span(w);
        const double big = std::max({part.size[0], part.size[1], part.size[2]});
        const double field = big < 90 ? 210 : big < 170 ? 320 : 470;
        s.f = 0.78 * H;
        s.cx = 0.5 * (W - 1), s.cy = 0.5 * (H - 1);
        s.H = field * s.f / W;
        const double tilt = 5 * U(rng) * kPi / 180, az = 2 * kPi * U(rng);
        s.nx = std::sin(tilt) * std::cos(az), s.ny = std::sin(tilt) * std::sin(az);
        const double ox = s.H * s.nx, oy = s.H * s.ny, rot = 0.1 * G(rng);
        s.px = ox + 6 * G(rng), s.py = oy + field * 0.10 + 4 * G(rng);
        // satır: parça ekseni, sütun: masa ekseni (x sağ, y yukarı, z)
        const double c = std::cos(rot), sn = std::sin(rot);
        for (int k = 0; k < 3; ++k) {
          s.M[k][0] = c * u[k] - sn * vv[k];
          s.M[k][1] = sn * u[k] + c * vv[k];
          s.M[k][2] = w[k];
          // parça ortası (px, py) üstünde, alt yüzü masada
          s.off[k] = part.size[k] / 2 - w[k] * sw / 2;
        }
        s.coinR = 26.15 / 2, s.coinT = 1.9;
        s.coinX = ox - field * 0.32 + 3 * G(rng);
        s.coinY = oy - field * 0.34 * H / W + 3 * G(rng);
        s.bg = bg, s.metal = metal;
        s.lightX = 0.2 * G(rng), s.lightY = 0.2 * G(rng), s.shadow = 0.35 * U(rng), s.noise = 2 + 2 * U(rng), s.blur = U(rng) < 0.5 ? 1 : 2;
        (void)su, (void)sv;
        ok = Shoot(part, s, part.name + "_" + std::to_string(t) + "_" + names[v] + (fixedSwap >= 0 ? "_w" + std::to_string(fixedSwap) : ""), dump, 7 * t + v + 1, ox, oy, rng, ph[v], msA);
        truth[v][0] = gTruth[0], truth[v][1] = gTruth[1];
      }
      ++runs;
      if (!ok) {
        ++bad;
        continue;
      }
      if (std::getenv("PV_TWO")) ph[2].present = false;
      FuseOptions fo;
      if (const char* r = std::getenv("PV_ROUND")) fo.roundStep = std::atof(r);
      if (const char* r = std::getenv("PV_CAL")) fo.caliper[0] = part.size[0] * std::atof(r);
      const auto t0 = std::chrono::steady_clock::now();
      const FuseResult f = FuseViews(ph, fo);
      // Uygulama düzeltmelerden sonra bulunan eğimlerle yeniden hesaplar: sonuç değişmemeli
      if (f.ok && f.tiltMode == 1) {
        FuseOptions again = fo;
        again.tiltMode = 1;
        std::copy(&f.tilts[0][0], &f.tilts[0][0] + 9, &again.tilts[0][0]);
        const FuseResult g = FuseViews(ph, again);
        for (int a = 0; a < 3; ++a)
          if (!g.ok || std::fabs(g.size[a] - f.size[a]) > 0.02) std::printf("!! yeniden hesap farkli: eksen %d %.3f / %.3f\n", a, f.size[a], g.ok ? g.size[a] : -1);
      }
      const double msB = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      if (!f.ok) {
        std::printf("%s #%d: birlestirme basarisiz\n", part.name.c_str(), t);
        ++bad;
        continue;
      }
      double e = 0;
      for (int a = 0; a < 3; ++a) {
        e = std::max(e, std::fabs(f.size[a] - part.size[a]));
        all.push_back(std::fabs(f.size[a] - part.size[a]));
      }
      std::mt19937 r2(5);
      const double sd = SolidDiff(part, f, r2);
      std::printf("%-9s #%d  %.2f x %.2f x %.2f  (%g x %g x %g) hata %.2f kati %%%.2f artik %.2f | tahmin ±%.2f %.2f %.2f | fark %.2f %.2f %.2f%s | tutarsizlik %.3f | yon %d%s %d%s | %.0f + %.0f ms\n",
                  part.name.c_str(), t, f.size[0], f.size[1], f.size[2], part.size[0], part.size[1], part.size[2], e, sd, f.fit, f.error[0], f.error[1], f.error[2],
                  f.diff[0], f.diff[1], f.diff[2], f.mismatch[0] || f.mismatch[1] || f.mismatch[2] ? " UYUSMAZ" : "", f.inconsistency,
                  f.view[1].rot, f.view[1].back ? "a" : "", f.view[2].rot, f.view[2].back ? "a" : "", msA, msB);
      if (e > 1.0 || sd > 4) ++bad;
#ifdef WITH_OCCT
      {
        std::uniform_real_distribution<double> U1(0, 1);
        int in = 0;
        for (int i = 0; i < 400000; ++i) {
          double q[3];
          for (int k = 0; k < 3; ++k) q[k] = U1(r2) * part.size[k];
          in += Within(part.p, q);
        }
        const double vol = part.size[0] * part.size[1] * part.size[2] * in / 400000.0;
        const char* dir = std::getenv("PV_OUT");
        const auto t1 = std::chrono::steady_clock::now();
        const stepviewer::PhotoCadResult r = Build(f, std::string(dir ? dir : "/tmp") + "/" + part.name + "_" + std::to_string(t) + ".step");
        std::printf("   kati: %s %s hacim %.0f (gercek %.0f, fark %%%.2f) olcu %.2f %.2f %.2f, %.0f ms\n", r.ok ? "tamam" : "HATA", r.error.c_str(), r.volume, vol,
                    100 * (r.volume - vol) / vol, r.size[0], r.size[1], r.size[2],
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count());
        if (!r.ok) ++bad;
      }
#endif
      std::printf("   egim hatasi (derece):");
      for (int v = 0; v < 3; ++v) std::printf(" %s %.2f %.2f", names[v], truth[v][0] * 180 / kPi, truth[v][1] * 180 / kPi);
      std::printf("\n   iz:");
      for (int v = 0; v < 3; ++v)
        if (f.view[v].present) std::printf(" %s %.2f (eski %.2f)", names[v], TraceGap(f.view[v], ph[v], false), TraceGap(f.view[v], ph[v], true));
      std::printf("\n");
      if (FILE* o = std::getenv("PV_SVG") ? std::fopen((std::string(std::getenv("PV_SVG")) + "/" + part.name + "_" + std::to_string(t) + ".txt").c_str(), "w") : nullptr) {
        // ham kontur (R) ve iz (T), piksel
        for (int v = 0; v < 3; ++v) {
          for (const RawLoop& l : ph[v].loops) {
            std::fprintf(o, "R %d", v);
            for (double q : l.pts) std::fprintf(o, " %.1f", q);
            std::fprintf(o, "\n");
          }
          for (size_t i = 0; i < f.view[v].trace.size(); ++i) {
            std::fprintf(o, "%s %d", f.view[v].loops[i].circle ? "C" : "T", v);
            const std::vector<double>& tr = f.view[v].trace[i];
            for (size_t q = 0; q < tr.size(); ++q)
              if (f.view[v].loops[i].circle || q % 3 < 2) std::fprintf(o, " %.1f", tr[q]);
            std::fprintf(o, "\n");
          }
        }
        std::fclose(o);
      }
      if (std::getenv("PV_DEBUG"))
        for (int v = 0; v < 3; ++v) {
          for (size_t i = 0; i < f.view[v].loops.size(); ++i) {
            const FitLoop& l = f.view[v].loops[i];
            std::printf("   %s ", names[v]);
            if (l.circle)
              std::printf("daire %.2f %.2f cap %.2f%s%s\n", l.cx, l.cy, 2 * l.r, l.inner ? " ic" : "", f.view[v].boss[i] ? " cikinti" : "");
            else {
              for (size_t q = 0; q + 2 < l.v.size(); q += 3) {
                const size_t j = (q + 3) % l.v.size();
                const double b = l.v[q + 2], c = std::hypot(l.v[j] - l.v[q], l.v[j + 1] - l.v[q + 1]);
                std::printf("(%.2f %.2f%s) ", l.v[q], l.v[q + 1], std::fabs(b) > 1e-9 ? (" R" + std::to_string(c / 2 / std::fabs(std::sin(2 * std::atan(b))))).substr(0, 6).c_str() : "");
              }
              std::printf("\n");
            }
          }
        }
      for (const Block& b : f.blocks)
        std::printf("   cikinti %s [%.1f..%.1f, %.1f..%.1f] h %.1f..%.1f gorundu %d sor %d durum %d\n", names[b.view], b.u0, b.u1, b.v0, b.v1, b.h0, b.h1, b.seen, b.ask, b.state);
      std::fflush(stdout);
    }
  }
  std::sort(all.begin(), all.end());
  if (!all.empty())
    std::printf("toplam ölçü hatası: ortanca %.2f, %%90 %.2f, en çok %.2f mm; %d denemede %d sorunlu\n", all[all.size() / 2],
                all[(size_t)(0.9 * (all.size() - 1))], all.back(), runs, bad);
  return bad * 5 > runs;
}
