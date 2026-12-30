#include "photo_views.h"

#include <algorithm>
#include <array>
#include <cmath>
#ifdef PV_DEBUG
#include <cstdio>
#include <cstdlib>
#endif
#include <cstring>
#include <functional>
#include <memory>

namespace stepviewer {
namespace photo {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180;
constexpr int N = 192;  // görünüş ızgarası
constexpr int W64 = N / 64;

double Clamp(double v, double a, double b) { return std::min(b, std::max(a, v)); }
double Sq(double v) { return v * v; }
double RoundTo(double v, double s) { return s > 0 ? std::round(v / s) * s : v; }

using Bits = std::array<uint64_t, W64>;
void Set(Bits& b, int i) { b[i >> 6] |= 1ull << (i & 63); }
bool Any(const Bits& a, const Bits& b) {
  for (int k = 0; k < W64; ++k)
    if (a[k] & b[k]) return true;
  return false;
}
int Lowest(const Bits& a, const Bits& b) {
  for (int k = 0; k < W64; ++k)
    if (const uint64_t v = a[k] & b[k]) return 64 * k + __builtin_ctzll(v);
  return -1;
}
int Highest(const Bits& a, const Bits& b) {
  for (int k = W64 - 1; k >= 0; --k)
    if (const uint64_t v = a[k] & b[k]) return 64 * k + 63 - __builtin_clzll(v);
  return -1;
}

// Dış konturun kendi kutusuna oranlı ızgarası.
struct Mask {
  std::vector<Bits> row, col, rowRev, colRev;  // row[v]: u bitleri; col[u]: v bitleri; Rev: bitler ters sırada
  int area = 0;
  Mask() : row(N), col(N), rowRev(N), colRev(N) {
    for (auto* m : {&row, &col, &rowRev, &colRev})
      for (Bits& b : *m) b.fill(0);
  }
  void Put(int u, int v) {
    Set(row[v], u);
    Set(rowRev[v], N - 1 - u);
    Set(col[u], v);
    Set(colRev[u], N - 1 - v);
    ++area;
  }
  static Mask Full() {
    Mask m;
    for (int v = 0; v < N; ++v)
      for (int u = 0; u < N; ++u) m.Put(u, v);
    return m;
  }
};

using Poly = std::vector<double>;  // u, v, ...

bool ArcOf(double ax, double ay, double bx, double by, double b, double& cx, double& cy, double& r) {
  const double c = std::hypot(bx - ax, by - ay);
  if (std::fabs(b) < 1e-9 || c < 1e-9) return false;
  const double th = 4 * std::atan(b), R = c / (2 * std::sin(th / 2)), h = R * std::cos(th / 2);
  cx = 0.5 * (ax + bx) - h * (by - ay) / c;
  cy = 0.5 * (ay + by) + h * (bx - ax) / c;
  r = std::fabs(R);
  return true;
}

Poly Flatten(const FitLoop& l) {
  Poly o;
  if (l.circle) {
    for (int i = 0; i < 144; ++i) {
      o.push_back(l.cx + l.r * std::cos(i * kPi / 72));
      o.push_back(l.cy + l.r * std::sin(i * kPi / 72));
    }
    return o;
  }
  const size_t n = l.v.size() / 3;
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    const double ax = l.v[3 * i], ay = l.v[3 * i + 1], b = l.v[3 * i + 2];
    o.push_back(ax);
    o.push_back(ay);
    double cx, cy, r;
    if (!ArcOf(ax, ay, l.v[3 * j], l.v[3 * j + 1], b, cx, cy, r)) continue;
    const double th = 4 * std::atan(b), t0 = std::atan2(ay - cy, ax - cx);
    const int k = std::max(2, (int)std::ceil(std::fabs(th) / (kPi / 48)));
    for (int q = 1; q < k; ++q) {
      o.push_back(cx + r * std::cos(t0 + th * q / k));
      o.push_back(cy + r * std::sin(t0 + th * q / k));
    }
  }
  return o;
}

struct Box {
  double u0 = 1e18, v0 = 1e18, u1 = -1e18, v1 = -1e18;
  void Add(double u, double v) {
    u0 = std::min(u0, u);
    u1 = std::max(u1, u);
    v0 = std::min(v0, v);
    v1 = std::max(v1, v);
  }
  double du() const { return u1 - u0; }
  double dv() const { return v1 - v0; }
};
Box BoxOf(const FitLoop& l) {
  Box b;
  if (l.circle) {
    b.Add(l.cx - l.r, l.cy - l.r);
    b.Add(l.cx + l.r, l.cy + l.r);
    return b;
  }
  const Poly p = Flatten(l);
  for (size_t i = 0; i + 1 < p.size(); i += 2) b.Add(p[i], p[i + 1]);
  // Yayların uç noktaları (kiriş örneklemesi azıcık içeride kalır)
  const size_t n = l.v.size() / 3;
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    double cx, cy, r;
    if (!ArcOf(l.v[3 * i], l.v[3 * i + 1], l.v[3 * j], l.v[3 * j + 1], l.v[3 * i + 2], cx, cy, r)) continue;
    const double th = 4 * std::atan(l.v[3 * i + 2]), t0 = std::atan2(l.v[3 * i + 1] - cy, l.v[3 * i] - cx);
    for (int q = 0; q < 4; ++q) {
      double d = std::fmod(q * kPi / 2 - t0, 2 * kPi);
      if (th > 0 && d < 0) d += 2 * kPi;
      if (th < 0 && d > 0) d -= 2 * kPi;
      if (std::fabs(d) <= std::fabs(th)) b.Add(cx + r * std::cos(q * kPi / 2), cy + r * std::sin(q * kPi / 2));
    }
  }
  return b;
}

// v = sabit (alongU) ya da u = sabit çizgisinin çokgenle kesiştiği aralıklar.
std::vector<std::pair<double, double>> Cross(const Poly& p, bool alongU, double at) {
  std::vector<double> x;
  const size_t n = p.size() / 2;
  const int a = alongU ? 0 : 1, b = 1 - a;
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    const double q0 = p[2 * i + b], q1 = p[2 * j + b];
    if ((q0 > at) == (q1 > at)) continue;
    x.push_back(p[2 * i + a] + (at - q0) / (q1 - q0) * (p[2 * j + a] - p[2 * i + a]));
  }
  std::sort(x.begin(), x.end());
  std::vector<std::pair<double, double>> o;
  for (size_t i = 0; i + 1 < x.size(); i += 2) o.push_back({x[i], x[i + 1]});
  return o;
}
bool Inside(const Poly& p, double u, double v) {
  for (const auto& s : Cross(p, true, v))
    if (u > s.first && u < s.second) return true;
  return false;
}

Mask Raster(const Poly& p, const Box& b) {
  Mask m;
  for (int j = 0; j < N; ++j)
    for (const auto& s : Cross(p, true, b.v0 + (j + 0.5) / N * b.dv())) {
      const int i0 = std::max(0, (int)std::ceil((s.first - b.u0) / b.du() * N - 0.5));
      const int i1 = std::min(N - 1, (int)std::floor((s.second - b.u0) / b.du() * N - 0.5));
      for (int i = i0; i <= i1; ++i) m.Put(i, j);
    }
  return m;
}

// Resim (x sağ, y aşağı) -> görünüş (u sağ, v yukarı): rot kez 90° çevir, karşı yüzse aynala.
struct Turn {
  double m[4] = {1, 0, 0, -1};
  Turn(int rot = 0, bool back = false) {
    double a[2] = {1, 0}, b[2] = {0, 1};  // p = x, q = -y
    for (int k = 0; k < (rot & 3); ++k) {
      const double a0 = a[0], a1 = a[1];
      a[0] = -b[0], a[1] = -b[1];
      b[0] = a0, b[1] = a1;
    }
    if (back) a[0] = -a[0], a[1] = -a[1];
    m[0] = a[0], m[1] = -a[1], m[2] = b[0], m[3] = -b[1];
  }
  void Fwd(double x, double y, double& u, double& v) const {
    u = m[0] * x + m[1] * y;
    v = m[2] * x + m[3] * y;
  }
  void Inv(double u, double v, double& x, double& y) const {  // dik matris
    x = m[0] * u + m[2] * v;
    y = m[1] * u + m[3] * v;
  }
  double Det() const { return m[0] * m[3] - m[1] * m[2]; }
};

FitLoop Mapped(const FitLoop& l, const Turn& t, double u0, double v0, double k) {
  FitLoop o = l;
  if (l.circle) {
    double u, v;
    t.Fwd(l.cx, l.cy, u, v);
    o.cx = (u - u0) * k;
    o.cy = (v - v0) * k;
    o.r = l.r * k;
    return o;
  }
  for (size_t i = 0; i + 2 < l.v.size(); i += 3) {
    double u, v;
    t.Fwd(l.v[i], l.v[i + 1], u, v);
    o.v[i] = (u - u0) * k;
    o.v[i + 1] = (v - v0) * k;
    o.v[i + 2] = l.v[i + 2] * t.Det();
  }
  return o;
}

// Bir görünüşte (u, v) noktasındaki malzemenin masadan yükseklikleri (N basamak).
struct Columns {
  std::vector<Bits> occ;
  Columns() : occ(N * N) {
    for (Bits& b : occ) b.fill(0);
  }
  const Bits* At(double fu, double fv) const {
    const int i = (int)std::floor(fu * N), j = (int)std::floor(fv * N);
    if (i < 0 || j < 0 || i >= N || j >= N) return nullptr;
    return &occ[(size_t)j * N + i];
  }
};

Bits Reversed(const Bits& b) {
  Bits o;
  o.fill(0);
  for (int k = 0; k < N; ++k)
    if (b[k >> 6] >> (k & 63) & 1) Set(o, N - 1 - k);
  return o;
}

// a[i], b[j]: aynı yükseklik sırasındaki bit dizileri. flip: yükseklik ekseni ters.
Columns MakeColumns(const std::vector<Bits>& a, const std::vector<Bits>& b, bool revB, bool flip) {
  Columns c;
  std::vector<Bits> x = a, y = b;
  if (flip) {
    for (Bits& q : x) q = Reversed(q);
    for (Bits& q : y) q = Reversed(q);
  }
  for (int j = 0; j < N; ++j)
    for (int i = 0; i < N; ++i)
      for (int k = 0; k < W64; ++k) c.occ[(size_t)j * N + i][k] = x[i][k] & y[revB ? N - 1 - j : j][k];
  return c;
}

// Görünüş v için sütunlar: 0 üst, 1 ön, 2 sol yan.
Columns ColumnsOf(int v, const Mask& T, const Mask& F, const Mask& S, bool back) {
  // Üst: yükseklik Z. F sütunu u=X; S sütunu u=D-Y (v=Y ile ters)
  if (v == 0) return MakeColumns(F.col, S.col, true, back);
  // Ön: yükseklik D-Y. T sütunu u=X (Y ters bit) ; S satırı v=Z (bitler D-Y)
  if (v == 1) return MakeColumns(T.colRev, S.row, false, back);
  // Yan: yükseklik W-X. T satırı Y = D-u (bitler ters X); F satırı v=Z (ters X)
  std::vector<Bits> a(N);
  for (int i = 0; i < N; ++i) a[i] = T.rowRev[N - 1 - i];
  return MakeColumns(a, F.rowRev, false, back);
}

// Silindirik çıkıntılar: sütunun ucu kutunun değil silindirin yüzeyinde.
void RoundColumns(Columns& c, int view, bool back, const std::vector<Block>& blocks, const double* size) {
  const int ax[3] = {view == 2 ? 1 : 0, view == 0 ? 1 : 2, view == 0 ? 2 : (view == 1 ? 1 : 0)};  // u, v, yükseklik ekseni
  for (const Block& b : blocks) {
    if (b.state != 1 || b.view == view) continue;
    // Bloğun parça eksenlerindeki kutusu
    double lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    if (b.view == 0) lo[0] = b.u0, hi[0] = b.u1, lo[1] = b.v0, hi[1] = b.v1, lo[2] = b.h0, hi[2] = b.h1;
    if (b.view == 1) lo[0] = b.u0, hi[0] = b.u1, lo[2] = b.v0, hi[2] = b.v1, lo[1] = size[1] - b.h1, hi[1] = size[1] - b.h0;
    if (b.view == 2) lo[1] = size[1] - b.u1, hi[1] = size[1] - b.u0, lo[2] = b.v0, hi[2] = b.v1, lo[0] = size[0] - b.h1, hi[0] = size[0] - b.h0;
    const int along = b.view == 0 ? 2 : (b.view == 1 ? 1 : 0), H = ax[2];
    const int p = ax[0] == along ? ax[1] : ax[0];  // silindire dik, resimde görünen eksen
    const double r = 0.5 * (hi[p] - lo[p]), pc = 0.5 * (hi[p] + lo[p]), hc = 0.5 * (hi[H] + lo[H]);
    for (int j = 0; j < N; ++j)
      for (int i = 0; i < N; ++i) {
        Bits& bits = c.occ[(size_t)j * N + i];
        double q[3] = {0, 0, 0};
        q[ax[0]] = (i + 0.5) / N * size[ax[0]];
        q[ax[1]] = (j + 0.5) / N * size[ax[1]];
        if (view == 2) q[1] = size[1] - q[1];  // u = D - Y
        if (q[along] < lo[along] || q[along] > hi[along] || std::fabs(q[p] - pc) >= r) continue;
        const double ch = std::sqrt(r * r - Sq(q[p] - pc));
        // Yükseklik: üstte Z, önde D - Y, yanda W - X (karşı yüzde ters)
        auto up = [&](double w) { return ((view == 0) != back ? w : size[H] - w) / size[H] * N; };
        const double a0 = std::min(up(lo[H]), up(hi[H])), z0 = std::max(up(lo[H]), up(hi[H]));
        const double a = std::min(up(hc - ch), up(hc + ch)), z = std::max(up(hc - ch), up(hc + ch));
        for (int k = std::max(0, (int)std::floor(a0 - 1)); k < std::min((double)N, z0 + 1); ++k)
          if (k + 0.5 < a || k + 0.5 > z) bits[k >> 6] &= ~(1ull << (k & 63));
      }
  }
}

// Görünüşler birbirini doğruluyor mu: kesişimin izdüşümü görünüşün kendisi olmalı.
double Inconsistency(const Mask& T, const Mask& F, const Mask& S) {
  int bad = 0;
  for (int x = 0; x < N; ++x)
    for (int y = 0; y < N; ++y)
      if ((T.col[x][y >> 6] >> (y & 63) & 1) && !Any(F.col[x], S.col[N - 1 - y])) ++bad;
  double e = (double)bad / std::max(1, T.area);
  bad = 0;
  for (int x = 0; x < N; ++x)
    for (int z = 0; z < N; ++z)
      if ((F.col[x][z >> 6] >> (z & 63) & 1) && !Any(T.colRev[x], S.row[z])) ++bad;
  e += (double)bad / std::max(1, F.area);
  bad = 0;
  for (int u = 0; u < N; ++u)
    for (int z = 0; z < N; ++z)
      if ((S.col[u][z >> 6] >> (z & 63) & 1) && !Any(T.row[N - 1 - u], F.row[z])) ++bad;
  return (e + (double)bad / std::max(1, S.area)) / 3;
}

// Kontur noktasının sorgusu: masa düzlemindeki izi (mm, kamera ayağına göre) ve malzemeden dışa normal.
struct EdgeQuery {
  double x = 0, y = 0, nx = 0, ny = 0;
  bool rim = false;  // yüzeyde görünen daire (delik ağzı, çıkıntı kenarı)
};
struct EdgeInfo {
  double z = 0;       // konturu oluşturan ayrıtın masadan yüksekliği (mm)
  double offset = 0;  // gerçek dış sınırın o ayrıta normal boyunca uzaklığı
  double weight = 1;
};
using EdgeFn = std::function<EdgeInfo(const EdgeQuery&)>;

// Masa düzleminde görülen kontur ögesi. Doğrular her yükseklikte doğru kalır (ayak çevresinde
// ölçeklenir); bu yüzden kontur bir kez ögelere ayrılır, sonra her ögeye kendi yüksekliği verilir.
struct Seg {
  bool arc = false;
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  double nx = 0, ny = 0;             // doğru: malzemeden dışa normal
  double cx = 0, cy = 0, r = 0;      // yay
  int dir = 1;                       // yayın dolaşım yönü (+: açı artar)
  double side = 1;                   // yayda dışa normal = side * (p - c) / r
  double len = 0;
  bool radial = false;               // dik ayrıtın izi: planda tek nokta
  double fillet = 0;                 // > 0: iki doğruya teğet köşe yuvarlaması
  bool rim = false;                  // iki yan kenar arasındaki basık yay: silindirin düz ucu olabilir
  double w = 1;
};

struct FootMap {  // düzeltilmiş nokta (mm, ayağa göre) -> fotoğraftaki eski yeri
  bool on = false;
  double vx = 0, vy = 0, H = 1, k = 1;
  void Fwd(double& x, double& y) const {
    if (!on) return;
    const double d[3] = {x, y, -H}, q = 1 / (1 + std::sqrt(std::max(0.0, 1 - vx * vx - vy * vy)));
    const double a[3] = {vy * d[2], -vx * d[2], vx * d[1] - vy * d[0]};
    const double b[3] = {vy * a[2], -vx * a[2], vx * a[1] - vy * a[0]};
    const double r[3] = {d[0] + a[0] + q * b[0], d[1] + a[1] + q * b[1], d[2] + a[2] + q * b[2]};
    x = -H * r[0] / r[2] / k, y = -H * r[1] / r[2] / k;
  }
  void Back(double& x, double& y) const {
    if (!on) return;
    const double d[3] = {x * k, y * k, -H}, q = 1 / (1 + std::sqrt(std::max(0.0, 1 - vx * vx - vy * vy)));
    const double a[3] = {-vy * d[2], vx * d[2], -vx * d[1] + vy * d[0]};
    const double b[3] = {-vy * a[2], vx * a[2], -vx * a[1] + vy * a[0]};
    const double r[3] = {d[0] + a[0] + q * b[0], d[1] + a[1] + q * b[1], d[2] + a[2] + q * b[2]};
    x = -H * r[0] / r[2], y = -H * r[1] / r[2];
  }
};

struct State {
  bool on = false;
  const ViewPhoto* ph = nullptr;
  double H = 0;
  int rot = 0;
  bool back = false;
  double g = 1;                      // ölçek düzeltmesi
  double rot0 = 0;                   // resim eksenlerinden sapma (rad)
  double noise = 0;
  std::vector<FitLoop> flat;         // masa düzlemindeki kontur (kalınlıksız), çevrilmiş
  std::vector<std::vector<Seg>> segs;
  FitLoop cur;                       // düzeltilmiş dış kontur (y aşağı)
  Box box;                           // görünüş yönünde, kaydırılmamış
  Turn turn;
  Mask mask;
  double qu = 1, qv = 1;             // uç kenarların güveni
  FootMap undo;                      // eğim inceltildiyse fotoğrafa geri eşlem
};

// Görünüşteki eksenler: u, v ve yükseklik hangi parça ekseni
constexpr int kAxis[3][3] = {{0, 1, 2}, {0, 2, 1}, {1, 2, 0}};

bool Place(State& s) {
  s.turn = Turn(s.rot, s.back);
  const FitLoop o = Mapped(s.cur, s.turn, 0, 0, 1);
  s.box = BoxOf(o);
  if (!(s.box.du() > 0.5 && s.box.dv() > 0.5)) return false;
  s.mask = Raster(Flatten(o), s.box);
  return s.mask.area > 50;
}

// Basık yay aslında iki doğrunun kırığı mı (dik ayrıt izi + kenar)? Ham noktalara bakılır.
bool Kink(const Seg& s, const Poly& raw, double& kx, double& ky) {
  if (s.len / s.r > 0.6) return false;
  const double c = std::hypot(s.x1 - s.x0, s.y1 - s.y0), ux = (s.x1 - s.x0) / c, uy = (s.y1 - s.y0) / c;
  if (c < 2) return false;
  std::vector<std::pair<double, double>> q;  // kiriş boyunca, kirişe dik
  const double sag = s.r - std::sqrt(std::max(0.0, s.r * s.r - c * c / 4));
  for (size_t i = 0; i + 1 < raw.size(); i += 2) {
    const double x = raw[i] - s.x0, y = raw[i + 1] - s.y0, a = x * ux + y * uy, b = -x * uy + y * ux;
    if (a > 0.02 * c && a < 0.98 * c && std::fabs(b) < 2 * sag + 0.8) q.push_back({a, b});
  }
  if (q.size() < 12) return false;
  std::sort(q.begin(), q.end());
  auto line = [&](size_t i0, size_t i1, double& m, double& k) {
    double n = 0, sa = 0, sb = 0, saa = 0, sab = 0;
    for (size_t i = i0; i < i1; ++i) n += 1, sa += q[i].first, sb += q[i].second, saa += Sq(q[i].first), sab += q[i].first * q[i].second;
    const double d = n * saa - sa * sa;
    m = std::fabs(d) > 1e-12 ? (n * sab - sa * sb) / d : 0;
    k = (sb - m * sa) / n;
    double e = 0;
    for (size_t i = i0; i < i1; ++i) e += Sq(q[i].second - m * q[i].first - k);
    return e;
  };
  double arc = 0;
  for (const auto& a : q) {
    const double x = s.x0 + a.first * ux - a.second * uy, y = s.y0 + a.first * uy + a.second * ux;
    arc += Sq(std::hypot(x - s.cx, y - s.cy) - s.r);
  }
  double best = 1e18, bm0 = 0, bk0 = 0, bm1 = 0, bk1 = 0;
  const size_t n = q.size(), step = std::max<size_t>(1, n / 40);
  for (size_t i = std::max<size_t>(4, n / 12); i + std::max<size_t>(4, n / 12) < n; i += step) {
    double m0, k0, m1, k1;
    const double e = line(0, i, m0, k0) + line(i, n, m1, k1);
    if (e < best) best = e, bm0 = m0, bk0 = k0, bm1 = m1, bk1 = k1;
  }
  if (best > 0.8 * arc + 1e-9 || std::fabs(bm0 - bm1) < 0.02) return false;
  const double a = (bk1 - bk0) / (bm0 - bm1), b = bm0 * a + bk0;
  if (a < 0.03 * c || a > 0.97 * c) return false;
  kx = s.x0 + a * ux - b * uy, ky = s.y0 + a * uy + b * ux;
  return true;
}

std::vector<Seg> Segments(const FitLoop& l, bool hole, const Poly& raw) {
  std::vector<Seg> o;
  const size_t n = l.v.size() / 3;
  const Poly p = Flatten(l);
  double area = 0;
  for (size_t i = 0; i + 1 < p.size(); i += 2) {
    const size_t j = (i + 2) % p.size();
    area += p[i] * p[j + 1] - p[j] * p[i + 1];
  }
  const double sg = (area > 0 ? 1 : -1) * (hole ? -1 : 1);
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    Seg s;
    s.x0 = l.v[3 * i], s.y0 = l.v[3 * i + 1], s.x1 = l.v[3 * j], s.y1 = l.v[3 * j + 1];
    const double dx = s.x1 - s.x0, dy = s.y1 - s.y0, c = std::hypot(dx, dy);
    if (c < 1e-6) continue;
    s.nx = sg * dy / c, s.ny = -sg * dx / c;
    s.len = c;
    if (ArcOf(s.x0, s.y0, s.x1, s.y1, l.v[3 * i + 2], s.cx, s.cy, s.r)) {
      const double th = 4 * std::atan(l.v[3 * i + 2]);
      s.arc = true;
      s.dir = th > 0 ? 1 : -1;
      s.side = s.dir * sg;  // alanı dolaşım yönünde dönen yay dışa bombeli
      s.len = s.r * std::fabs(th);
      double kx, ky;
      if (Kink(s, raw, kx, ky)) {
        for (int k = 0; k < 2; ++k) {
          Seg a;
          a.x0 = k ? kx : s.x0, a.y0 = k ? ky : s.y0, a.x1 = k ? s.x1 : kx, a.y1 = k ? s.y1 : ky;
          a.len = std::hypot(a.x1 - a.x0, a.y1 - a.y0);
          a.nx = sg * (a.y1 - a.y0) / a.len, a.ny = -sg * (a.x1 - a.x0) / a.len;
          o.push_back(a);
        }
        continue;
      }
    }
    o.push_back(s);
  }
  // Gölge ya da doku kırıntısı: aynı doğrunun iki parçası arasındaki küçük çıkıntı / çentik
  if (!hole) {
    double whole = 0;
    for (const Seg& s : o) whole += s.len;
    const double high = Clamp(0.004 * whole, 0.8, 2.5), wide = 0.07 * whole;
    for (bool ch = true; ch && o.size() > 5;) {
      ch = false;
      for (size_t i = 0; i < o.size() && !ch; ++i) {
        const Seg a = o[i];
        if (a.arc || a.len < 3) continue;
        double run = 0;
        bool low = true;
        for (size_t d = 1; d + 3 < o.size() && low; ++d) {
          const Seg& b = o[(i + d) % o.size()];
          if (d > 1 && !b.arc && b.len >= 3 && a.nx * b.nx + a.ny * b.ny > 0.999) {
            const double off = a.nx * (0.5 * (b.x0 + b.x1) - a.x0) + a.ny * (0.5 * (b.y0 + b.y1) - a.y0);
            if (std::fabs(off) < 0.35 + 0.002 * whole && a.len + b.len > 1.5 * run) {
              // Araları tek doğru
              Seg n = a.len > b.len ? a : b;
              const double ux = n.ny, uy = -n.nx, sgn = (a.x1 - a.x0) * ux + (a.y1 - a.y0) * uy > 0 ? 1 : -1;
              const double c = n.nx * n.x0 + n.ny * n.y0, t0 = a.x0 * ux + a.y0 * uy, t1 = b.x1 * ux + b.y1 * uy;
              n.x0 = c * n.nx + t0 * ux, n.y0 = c * n.ny + t0 * uy;
              n.x1 = c * n.nx + t1 * ux, n.y1 = c * n.ny + t1 * uy;
              n.len = std::fabs(t1 - t0);
              if ((t1 - t0) * sgn < 1) break;
              std::vector<Seg> q;
              for (size_t k = 0; k < o.size(); ++k) {
                const size_t r = (k + o.size() - i) % o.size();
                if (r == 0) q.push_back(n);
                if (r > d) q.push_back(o[k]);
              }
              o = std::move(q);
              ch = true;
              break;
            }
          }
          run += b.len;
          low = run < wide;
          for (int e = 0; e < 2 && low; ++e) {
            const double x = e ? b.x1 : 0.5 * (b.x0 + b.x1), y = e ? b.y1 : 0.5 * (b.y0 + b.y1);
            low = std::fabs(a.nx * (x - a.x0) + a.ny * (y - a.y0)) < high + (b.arc ? 0.5 : 0);
          }
        }
      }
    }
  }
  // Köşe yuvarlaması: iki yanındaki doğrulara teğet
  const size_t m = o.size();
  for (size_t i = 0; i < m && m >= 3; ++i) {
    Seg& a = o[i];
    const Seg &p0 = o[(i + m - 1) % m], &p1 = o[(i + 1) % m];
    if (!a.arc || p0.arc || p1.arc) continue;
    const double ux = (p0.x1 - p0.x0) / p0.len, uy = (p0.y1 - p0.y0) / p0.len, vx = (p1.x1 - p1.x0) / p1.len, vy = (p1.y1 - p1.y0) / p1.len;
    const double turn = std::atan2(ux * vy - uy * vx, ux * vx + uy * vy), sweep = a.dir * a.len / a.r;
    if (std::fabs(turn) > 0.1 && std::fabs(turn) < 2.8 && std::fabs(turn - sweep) < 0.2) a.fillet = a.r;
    const double c = std::hypot(a.x1 - a.x0, a.y1 - a.y0), tx = (a.x1 - a.x0) / std::max(1e-9, c), ty = (a.y1 - a.y0) / std::max(1e-9, c);
    a.rim = a.fillet <= 0 && std::fabs(sweep) < 1.4 && std::fabs(ux * tx + uy * ty) < 0.5 && std::fabs(vx * tx + vy * ty) < 0.5;
  }
  return o;
}

// Kontur noktasının yüksekliği: dışa bakan kenarda içindeki malzemenin en üstü, kamera ayağına
// bakan kenarda en altı; geride kalıp dışarı taşan basamak varsa onunki.
EdgeFn StepEdge(const State& s, std::shared_ptr<Columns> col, double span) {
  const double H = s.H;
  const Turn t = s.turn;
  const Box b = s.box;
  return [=](const EdgeQuery& q) {
    EdgeInfo e;
    const double cell = std::max(b.du(), b.dv()) / N, out = q.nx * q.x + q.ny * q.y;
    double du, dv;
    t.Fwd(q.nx, q.ny, du, dv);
    // (x, y) noktasının normal boyunca back kadar gerisindeki sütun; boşsa null
    auto at = [&](double x, double y, double back) -> const Bits* {
      double u, v;
      t.Fwd(x, y, u, v);
      const Bits* c = col->At((u - b.u0 - du * back) / b.du(), (v - b.v0 - dv * back) / b.dv());
      return c && Any(*c, *c) ? c : nullptr;
    };
    auto hi = [&](const Bits* c) { return (double)(Highest(*c, *c) + 1) / N * span; };
    auto lo = [&](const Bits* c) { return (double)Lowest(*c, *c) / N * span; };
    if (q.rim) {
      double z = 0.5 * span;
      for (int it = 0; it < 4; ++it) {
        const double k = (H - z) / H;
        const Bits *a = at(q.x * k, q.y * k, 2 * cell), *c = at(q.x * k, q.y * k, -2 * cell);
        z = a || c ? std::max(a ? hi(a) : 0, c ? hi(c) : 0) : span;
      }
      e.z = z;
      return e;
    }
    const bool up = out >= 0;
    const Bits* c = nullptr;
    auto inward = [&](double z) {
      const double k = (H - z) / H;
      const Bits* f = nullptr;
      for (double d = 1.2; d < 0.35 * N && !f; d += d < 8 ? 1.2 : 3) f = at(q.x * k, q.y * k, d * cell);
      return f;
    };
    double z = up ? span : 0;
    for (int it = 0; it < 6; ++it) {
      c = inward(z);
      if (!c) break;
      const double zn = up ? hi(c) : lo(c);
      if (std::fabs(zn - z) < 1e-4) break;
      z = it < 3 ? zn : 0.5 * (z + zn);
    }
    if (!c) {
      // O yükseklikte nokta parçanın yanında kalıyor: sıradaki basamaklara bak
      for (int i = 1; i <= 48 && !c; ++i) {
        const double zi = span * (up ? 48 - i : i) / 48.0;
        const Bits* f = inward(zi);
        if (!f) continue;
        // zi'ye en yakın malzeme ucu
        const int k0 = (int)Clamp(zi / span * N, 0, N - 1);
        for (int d = 0; d < N && !c; ++d) {
          const int k = up ? k0 - d : k0 + d;
          if (k < 0 || k >= N) break;
          if (!((*f)[k >> 6] >> (k & 63) & 1)) continue;
          z = (k + (up ? 1.0 : 0.0)) / N * span;
          c = f;
        }
      }
    }
    if (!c) {
      e.z = up ? span : 0;
      e.weight = 0.2;
      return e;
    }
    const double k0 = (H - z) / H, x0 = q.x * k0, y0 = q.y * k0, s0 = out * k0;
    const double lim = std::fabs(s0) * span / std::max(1.0, H - span) + 2 * cell;
    double best = out, bt = 0, bz = z;
    for (double d = cell; d < lim; d += cell) {
      const Bits* f = at(x0, y0, 1.2 * cell + d);
      if (!f) continue;
      const double zt = s0 - d >= 0 ? hi(f) : lo(f), a = (s0 - d) * H / (H - zt);
      if (a > best + 0.02) best = a, bt = d, bz = zt;
    }
    e.z = bz;
    e.offset = bt;  // geri kaçıklık öteki görünüşlerden biliniyor
    e.weight = 1 / (1 + Sq(bt / (1 + 0.01 * std::max(b.du(), b.dv()))));
    return e;
  };
}

// Eldeki katının (üç görünüşün kesişimi) bu fotoğraftaki dış çizgisi: sorgu noktasının normali
// boyunca en yakın geçiş (t, mm) ve o geçişi oluşturan yükseklik.
struct Probe {
  bool ok = false;
  double t = 0, z = 0;
};
Probe Reproject(const State& s, const Columns& col, double span, const EdgeQuery& q) {
  Probe r;
  const double H = s.H, cell = std::max(s.box.du(), s.box.dv()) / N, c0 = q.nx * q.x + q.ny * q.y;
  const double tx = -q.ny, ty = q.nx, tt = tx * q.x + ty * q.y;
  double nu, nv, tu, tv;
  s.turn.Fwd(q.nx, q.ny, nu, nv);
  s.turn.Fwd(tx, ty, tu, tv);
  const double fu = N / s.box.du(), fv = N / s.box.dv();
  auto find = [&](double a, double b) -> const Bits* {  // normal ve teğet boyunca konum
    const int i = (int)std::floor((a * nu + b * tu - s.box.u0) * fu), j = (int)std::floor((a * nv + b * tv - s.box.v0) * fv);
    if (i < 0 || j < 0 || i >= N || j >= N) return nullptr;
    if (!(s.mask.row[j][i >> 6] >> (i & 63) & 1)) return nullptr;
    return &col.occ[(size_t)j * N + i];
  };
  // Işının katıya değdiği yükseklik (dışa bakanda en üst, ayağa bakanda en alt); yoksa -1
  auto hit = [&](double t) {
    const double a = c0 + t;
    int best = -1;
    for (int n = 0; n < N; ++n) {
      const int k = a >= 0 ? N - 1 - n : n;
      const double f = 1 - (k + 0.5) / N * span / H;
      const Bits* c = find(a * f, tt * f);
      if (c && ((*c)[k >> 6] >> (k & 63) & 1)) {
        best = k;
        break;
      }
    }
    return best;
  };
  const double step = 0.5 * cell, reach = 0.3 * std::max(s.box.du(), s.box.dv());
  int k = hit(0);
  if (k >= 0) {
    double t = step;
    for (; t < reach; t += step) {
      const int m = hit(t);
      if (m < 0) break;
      k = m;
    }
    if (t >= reach) return r;
    r.t = t - 0.5 * step;
  } else {
    double t = -step;
    for (; t > -reach; t -= step)
      if ((k = hit(t)) >= 0) break;
    if (k < 0) return r;
    r.t = t + 0.5 * step;
  }
  r.ok = true;
  const double a = c0 + r.t;
  r.z = (k + (a >= 0 ? 1.0 : 0.0)) / N * span;
  return r;
}

EdgeFn SolidEdge(const State& s, std::shared_ptr<Columns> col, double span, const EdgeFn& other) {
  const State* p = &s;  // sorgu sırasında değişmeyen kopya
  auto keep = std::make_shared<State>();
  keep->H = p->H, keep->box = p->box, keep->turn = p->turn, keep->mask = p->mask;
  return [=](const EdgeQuery& q) {
    if (q.rim) return other(q);
    const Probe r = Reproject(*keep, *col, span, q);
    if (!r.ok) {
      EdgeInfo e = other(q);
      e.weight *= 0.2;
      return e;
    }
    EdgeInfo e;
    e.z = r.z;
    return e;
  };
}

// Doğrultuları eksenlere oturtur, dik ayrıt izlerini işaretler. Dönüş: uygulanan dönme (rad).
double Align(std::vector<std::vector<Seg>>& loops, double H, double span, bool snap) {
  auto radial = [&](const Seg& s) {
    if (s.arc || s.len < 0.8) return false;
    const double mx = 0.5 * (s.x0 + s.x1), my = 0.5 * (s.y0 + s.y1), rad = std::hypot(mx, my), c = std::fabs(s.nx * mx + s.ny * my);
    const double r0 = std::hypot(s.x0, s.y0), r1 = std::hypot(s.x1, s.y1);
    if (rad < 3 || c / rad > Clamp(0.03 + 0.5 / s.len, 0.03, 0.2)) return false;
    return std::max(r0, r1) / std::max(1e-6, std::min(r0, r1)) < 1.06 * H / std::max(1.0, H - span) + 1.5 / rad;
  };
  auto dev = [](const Seg& s) {
    double a = std::fmod(std::atan2(s.y1 - s.y0, s.x1 - s.x0) / kDeg + 720, 90);
    return a > 45 ? a - 90 : a;
  };
  for (auto& l : loops)
    for (Seg& s : l) s.radial = radial(s) && std::fabs(dev(s)) > 1.2;
  double sum = 0, sw = 0;
  for (auto& l : loops)
    for (const Seg& s : l)
      if (!s.arc && !s.radial && std::fabs(dev(s)) < 3.5) sum += dev(s) * s.len * s.len, sw += s.len * s.len;
  const double rot = sw > 0 ? sum / sw * kDeg : 0, c = std::cos(rot), sn = std::sin(rot);
  auto turn = [&](double& x, double& y) {
    const double a = c * x + sn * y, b = -sn * x + c * y;
    x = a, y = b;
  };
  for (auto& l : loops)
    for (Seg& s : l) {
      turn(s.x0, s.y0);
      turn(s.x1, s.y1);
      turn(s.nx, s.ny);
      turn(s.cx, s.cy);
      s.radial = radial(s) && std::fabs(dev(s)) > 1.2;
      if (s.arc || s.radial || !snap) continue;
      const double a = std::atan2(s.y1 - s.y0, s.x1 - s.x0) / kDeg, tol = Clamp(std::atan2(0.5, std::max(1.0, s.len)) / kDeg, 0.6, 5.0);
      double best = a, bd = 1e9;
      for (int k = -12; k <= 12; ++k) {
        const bool main = k % 3 == 0;
        if (!main && k % 2 != 0) continue;
        const double d = std::fabs(a - 15.0 * k);
        if (d < tol * (main ? 1 : 0.5) && d < bd) bd = d, best = 15.0 * k;
      }
      if (bd > 1e8) continue;
      const double mx = 0.5 * (s.x0 + s.x1), my = 0.5 * (s.y0 + s.y1);
      double ux = std::cos(best * kDeg), uy = std::sin(best * kDeg);
      if (std::fabs(ux) < 1e-9) ux = 0;
      if (std::fabs(uy) < 1e-9) uy = 0;
      const double sg = s.nx * uy - s.ny * ux > 0 ? 1 : -1;
      s.nx = sg * uy, s.ny = -sg * ux;
      s.x0 = mx - 0.5 * s.len * ux, s.y0 = my - 0.5 * s.len * uy;
      s.x1 = mx + 0.5 * s.len * ux, s.y1 = my + 0.5 * s.len * uy;
    }
  return rot;
}

// Doğru: n.p = c. Kesişim (paralelse false).
bool Meet(const Seg& a, const Seg& b, double& x, double& y) {
  const double det = a.nx * b.ny - a.ny * b.nx;
  if (std::fabs(det) < 0.03) return false;
  const double ca = a.nx * a.x0 + a.ny * a.y0, cb = b.nx * b.x0 + b.ny * b.y0;
  x = (ca * b.ny - cb * a.ny) / det;
  y = (a.nx * cb - b.nx * ca) / det;
  return true;
}

// Ögelere yüksekliklerini verip kapalı konturu yeniden kurar.
bool Rebuild(const std::vector<Seg>& in, double g, double H, const EdgeFn& fn, double tolMerge, bool flatRims, FitLoop& out) {
  std::vector<Seg> E;
  double whole = 0;
  for (const Seg& s : in) whole += s.len;
  for (size_t at = 0; at < in.size(); ++at) {
    Seg s = in[at];
    // İki dik ayrıt izi arasındaki kırıntı: iç yüzün görünen parçası, kenar değil
    if (!s.radial && s.len < 0.03 * whole && in.size() > 6) {
      bool lone = true;
      for (int d = -1; d <= 1 && lone; d += 2) {
        double gone = s.len;
        size_t k = at;
        do {
          k = (k + in.size() + (size_t)(d + (int)in.size())) % in.size();
          if (!in[k].radial) gone += in[k].len;
        } while (k != at && !in[k].radial && gone < 0.03 * whole);
        lone = in[k].radial && k != at;
      }
      if (lone) continue;
    }
    s.x0 *= g, s.y0 *= g, s.x1 *= g, s.y1 *= g, s.cx *= g, s.cy *= g, s.r *= g, s.len *= g, s.fillet *= g;
    if (s.radial) continue;
    std::vector<double> z, of, w, px, py;
    const int m = 11;
    double t0 = 0, sweep = 0;
    if (s.arc) t0 = std::atan2(s.y0 - s.cy, s.x0 - s.cx), sweep = s.dir * s.len / s.r;
    for (int i = 0; i < m; ++i) {
      const double t = s.arc && !s.rim ? (double)i / (m - 1) : 0.1 + 0.8 * i / (m - 1);  // uçlar köşede: kararsız
      EdgeQuery q;
      if (s.arc) {
        const double a = t0 + sweep * t;
        q.nx = s.side * std::cos(a), q.ny = s.side * std::sin(a);
        q.x = s.cx + s.r * std::cos(a), q.y = s.cy + s.r * std::sin(a);
      } else {
        q.nx = s.nx, q.ny = s.ny;
        q.x = s.x0 + t * (s.x1 - s.x0), q.y = s.y0 + t * (s.y1 - s.y0);
      }
      const EdgeInfo e = fn(q);
      z.push_back(e.z);
      of.push_back(e.offset);
      w.push_back(e.weight);
      px.push_back(q.x * (H - e.z) / H + q.nx * e.offset);
      py.push_back(q.y * (H - e.z) / H + q.ny * e.offset);
    }
    auto med = [](std::vector<double> v) {
      std::nth_element(v.begin(), v.begin() + (long)(v.size() / 2), v.end());
      return v[v.size() / 2];
    };
    const double zm = med(z), om = med(of), k = (H - zm) / H;
    s.w = med(w);
    const double spread = *std::max_element(z.begin(), z.end()) - *std::min_element(z.begin(), z.end());
    const bool flat = s.rim && flatRims;
    const bool slant = !s.arc && std::min(std::fabs(s.nx), std::fabs(s.ny)) > 0.02 && s.len < 0.12 * whole * g;
    if ((s.arc || slant) && (flat || spread > (slant ? 0.3 : std::max(1.0, 0.01 * H)))) {
      // Yüksekliği değişen eğri (yandan görülen silindirin ucu): noktalar düzeltilince çoğu kez doğru
      const double dx = px[m - 1] - px[0], dy = py[m - 1] - py[0], c = std::hypot(dx, dy);
      double worst = 0;
      if (c > 0.5)
        for (int i = 0; i < m; ++i) worst = std::max(worst, std::fabs((px[i] - px[0]) * dy - (py[i] - py[0]) * dx) / c);
      if (c > 0.5 && (flat || worst < std::max(0.6, 0.03 * c))) {
        Seg l;
        // En küçük kareler doğrusu
        double mx = 0, my = 0, sxx = 0, sxy = 0, syy = 0;
        for (int i = 0; i < m; ++i) mx += px[i] / m, my += py[i] / m;
        for (int i = 0; i < m; ++i) sxx += Sq(px[i] - mx), sxy += (px[i] - mx) * (py[i] - my), syy += Sq(py[i] - my);
        const double an = 0.5 * std::atan2(2 * sxy, sxx - syy);
        double ux = std::cos(an), uy = std::sin(an);
        if (ux * dx + uy * dy < 0) ux = -ux, uy = -uy;
        const double a90 = std::round(std::atan2(uy, ux) / (kPi / 2)) * kPi / 2;
        const double near = std::fabs(std::atan2(uy, ux) - a90);
        const bool snapped = near < (slant ? Clamp(std::atan2(0.35, c) / kDeg, 4, 12) : 4) * kDeg;
        if (snapped) ux = std::round(std::cos(a90)), uy = std::round(std::sin(a90));
        const double nm = (s.arc ? s.side * ((px[m / 2] - s.cx) * -uy + (py[m / 2] - s.cy) * ux) : -s.nx * uy + s.ny * ux) > 0 ? 1 : -1;
        l.nx = -uy * nm, l.ny = ux * nm;
        l.len = c;
        l.x0 = mx - 0.5 * c * ux, l.y0 = my - 0.5 * c * uy;
        l.x1 = mx + 0.5 * c * ux, l.y1 = my + 0.5 * c * uy;
        l.w = 0.6 * s.w;
        if (!slant || snapped || spread > std::max(1.0, 0.01 * H)) {
          E.push_back(l);
          continue;
        }
      }
    }
    if (s.arc && spread > std::max(1.0, 0.01 * H)) {
      s.fillet = 0;
      // Uçlardan ve ortadan geçen yay
      const double ax = px[0], ay = py[0], bx = px[m / 2], by = py[m / 2], qx = px[m - 1], qy = py[m - 1];
      const double d = 2 * (ax * (by - qy) + bx * (qy - ay) + qx * (ay - by));
      if (std::fabs(d) < 1e-9) continue;
      s.cx = ((ax * ax + ay * ay) * (by - qy) + (bx * bx + by * by) * (qy - ay) + (qx * qx + qy * qy) * (ay - by)) / d;
      s.cy = ((ax * ax + ay * ay) * (qx - bx) + (bx * bx + by * by) * (ax - qx) + (qx * qx + qy * qy) * (bx - ax)) / d;
      s.r = std::hypot(ax - s.cx, ay - s.cy);
      s.x0 = ax, s.y0 = ay, s.x1 = qx, s.y1 = qy;
      s.w *= 0.4;
      E.push_back(s);
      continue;
    }
    s.x0 = s.x0 * k + s.nx * om * !s.arc, s.y0 = s.y0 * k + s.ny * om * !s.arc;
    s.x1 = s.x1 * k + s.nx * om * !s.arc, s.y1 = s.y1 * k + s.ny * om * !s.arc;
    s.cx *= k, s.cy *= k, s.r = s.r * k + (s.arc ? s.side * om : 0), s.len *= k, s.fillet *= k;
    E.push_back(s);
  }
  // Köşe yuvarlamaları ayrı tutulur: köşe önce keskin kurulur
  std::vector<double> after;
  {
    std::vector<Seg> F;
    std::vector<double> a;
    double lead = 0;
    for (const Seg& s : E) {
      if (s.fillet > 0) {
        if (F.empty())
          lead = s.fillet;
        else
          a.back() = s.fillet;
        continue;
      }
      F.push_back(s);
      a.push_back(0);
    }
    if (lead > 0 && !a.empty()) a.back() = lead;
    E = std::move(F);
    after = std::move(a);
  }
  // Aynı doğrultudaki iki kenar arasında kalan kısa dik parça (dik ayrıtın eksene düşen izi) atılır
  for (size_t i = 0; i < E.size() && E.size() > 4;) {
    const size_t n = E.size();
    const Seg &a = E[(i + n - 1) % n], &m = E[i], &b = E[(i + 1) % n];
    const bool drop = !a.arc && !b.arc && !m.arc && a.nx * b.nx + a.ny * b.ny > 0.9995 && std::fabs(a.nx * m.nx + a.ny * m.ny) < 0.5 &&
                      std::fabs(a.nx * (a.x0 - b.x0) + a.ny * (a.y0 - b.y0)) < tolMerge;
    if (!drop) {
      ++i;
      continue;
    }
    after[(i + n - 1) % n] = 0;
    E.erase(E.begin() + (long)i);
    after.erase(after.begin() + (long)i);
  }
  // Aynı kenarın farklı yükseklikteki parçaları: tek doğru
  for (bool ch = true; ch && E.size() > 2;) {
    ch = false;
    for (size_t i = 0; i < E.size(); ++i) {
      const size_t j = (i + 1) % E.size();
      Seg &a = E[i], &b = E[j];
      if (a.arc || b.arc || a.nx * b.nx + a.ny * b.ny < 0.9995) continue;
      const double ca = a.nx * a.x0 + a.ny * a.y0, cb = a.nx * b.x0 + a.ny * b.y0;
      if (std::fabs(ca - cb) > tolMerge) continue;
      const double wa = a.len * a.w, wb = b.len * b.w, c = (wa * ca + wb * cb) / std::max(1e-9, wa + wb);
      a.x0 += (c - ca) * a.nx, a.y0 += (c - ca) * a.ny;
      a.x1 = b.x1 + (c - cb) * a.nx, a.y1 = b.y1 + (c - cb) * a.ny;
      a.w = (wa * a.w + wb * b.w) / std::max(1e-9, wa + wb);
      a.len = std::hypot(a.x1 - a.x0, a.y1 - a.y0);
      after[i] = after[j];
      E.erase(E.begin() + (long)j);
      after.erase(after.begin() + (long)j);
      ch = true;
      break;
    }
  }
  if (E.size() < 2) return false;
  const size_t n = E.size();
  // Birleşme noktaları
  struct V {
    double x, y, b;
  };
  std::vector<V> vs;
  std::vector<std::array<double, 4>> J(n);  // i -> i+1: bitiş (x, y), başlangıç (x, y)
  for (size_t i = 0; i < n; ++i) {
    const Seg &a = E[i], &b = E[(i + 1) % n];
    const double mx = 0.5 * (a.x1 + b.x0), my = 0.5 * (a.y1 + b.y0), gap = std::hypot(a.x1 - b.x0, a.y1 - b.y0);
    double x = mx, y = my;
    if (!a.arc && !b.arc) {
      if (Meet(a, b, x, y)) {
        if (std::hypot(x - mx, y - my) > 0.35 * std::max(a.len, b.len) + gap + 4) x = mx, y = my;
        J[i] = {x, y, x, y};
      } else {
        // Paralel basamak: araya dik kısa kenar
        const double ux = -a.ny, uy = a.nx, at = ux * mx + uy * my;
        const double ca = a.nx * a.x0 + a.ny * a.y0, cb = a.nx * b.x0 + a.ny * b.y0;
        J[i] = {at * ux + ca * a.nx, at * uy + ca * a.ny, at * ux + cb * a.nx, at * uy + cb * a.ny};
      }
      continue;
    }
    if (a.arc != b.arc) {
      const Seg &l = a.arc ? b : a, &c = a.arc ? a : b;
      const double d = l.nx * l.x0 + l.ny * l.y0 - (l.nx * c.cx + l.ny * c.cy), h2 = c.r * c.r - d * d;
      const double fx = c.cx + d * l.nx, fy = c.cy + d * l.ny;
      if (std::fabs(d) < 1.15 * c.r) {
        const double h = std::sqrt(std::max(0.0, h2)), ux = -l.ny, uy = l.nx;
        const double ax = fx + h * ux, ay = fy + h * uy, bx = fx - h * ux, by = fy - h * uy;
        const bool first = std::hypot(ax - mx, ay - my) < std::hypot(bx - mx, by - my);
        const double qx = first ? ax : bx, qy = first ? ay : by;
        if (std::hypot(qx - mx, qy - my) < 0.4 * c.r + gap + 2) x = qx, y = qy;
      }
    }
    J[i] = {x, y, x, y};
  }
  for (size_t i = 0; i < n; ++i) {
    const std::array<double, 4>&p = J[(i + n - 1) % n], &q = J[i];
    const Seg& s = E[i];
    double b = 0;
    if (s.arc) {
      const double t0 = std::atan2(p[3] - s.cy, p[2] - s.cx), t1 = std::atan2(q[1] - s.cy, q[0] - s.cx);
      double sw = s.dir > 0 ? t1 - t0 : t0 - t1;
      while (sw < 1e-9) sw += 2 * kPi;
      while (sw > 2 * kPi) sw -= 2 * kPi;
      if (sw > 1.9 * kPi && s.len < s.r) sw = 0;
      b = std::tan(std::min(sw, 1.96 * kPi) / 4) * s.dir;
    }
    vs.push_back({p[2], p[3], b});
    if (std::hypot(q[0] - q[2], q[1] - q[3]) > 1e-6) vs.push_back({q[0], q[1], 0});
  }
  // Köşe yuvarlamaları geri konur
  std::vector<V> f;
  {
    // vs içindeki köşe sırası: her öge başlangıcı + paralel ara köşeler
    size_t k = 0;
    std::vector<double> rad(vs.size(), 0);
    for (size_t i = 0; i < n; ++i) {
      ++k;
      const std::array<double, 4>& q = J[i];
      const bool step = std::hypot(q[0] - q[2], q[1] - q[3]) > 1e-6;
      if (step) ++k;
      if (!step && after[i] > 0) rad[k % vs.size()] = after[i];
    }
    const size_t m = vs.size();
    for (size_t i = 0; i < m; ++i) {
      const V &p = vs[(i + m - 1) % m], &c = vs[i], &q = vs[(i + 1) % m];
      const double la = std::hypot(c.x - p.x, c.y - p.y), lb = std::hypot(q.x - c.x, q.y - c.y);
      if (rad[i] <= 0 || std::fabs(p.b) > 1e-9 || std::fabs(c.b) > 1e-9 || la < 1e-6 || lb < 1e-6) {
        f.push_back(c);
        continue;
      }
      const double ux = (c.x - p.x) / la, uy = (c.y - p.y) / la, vx = (q.x - c.x) / lb, vy = (q.y - c.y) / lb;
      const double turn = std::atan2(ux * vy - uy * vx, ux * vx + uy * vy), cut = rad[i] * std::fabs(std::tan(turn / 2));
      if (cut > 0.98 * la || cut > 0.98 * lb || std::fabs(turn) < 0.05) {
        f.push_back(c);
        continue;
      }
      f.push_back({c.x - cut * ux, c.y - cut * uy, std::tan(turn / 4)});
      f.push_back({c.x + cut * vx, c.y + cut * vy, 0});
    }
  }
  out = FitLoop();
  for (size_t i = 0; i < f.size(); ++i) {
    const V &a = f[i], &b = f[(i + 1) % f.size()];
    if (std::hypot(a.x - b.x, a.y - b.y) < 0.03) continue;
    out.v.insert(out.v.end(), {a.x, a.y, a.b});
  }
  return out.v.size() >= 6;
}

// Ham konturun noktaları (çevrilmiş, masa düzleminde) kendi yüksekliklerine indirilip daireye
// uydurulur: derin deliğin merceği, üst + alt ağzın yaylarından tam daireye tamamlanır.
bool CircleOf(const State& s, const RawLoop& raw, const EdgeFn& fn, bool flat, FitLoop& out, double* quality, bool loose = false) {
  const size_t n = raw.pts.size() / 2;
  if (n < 12) return false;
  const double c = std::cos(s.rot0), sn = std::sin(s.rot0), k0 = s.ph->mm * s.g;
  std::vector<double> x(n), y(n);
  double area = 0;
  for (size_t i = 0; i < n; ++i) {
    const double a = (raw.pts[2 * i] - s.ph->footX) * k0, b = (raw.pts[2 * i + 1] - s.ph->footY) * k0;
    x[i] = c * a + sn * b, y[i] = -sn * a + c * b;
  }
  for (size_t i = 0; i < n; ++i) area += x[i] * y[(i + 1) % n] - x[(i + 1) % n] * y[i];
  const double sg = (area > 0 ? 1 : -1) * (raw.hole ? -1 : 1);
  std::vector<double> pts, w;
  const size_t step = std::max<size_t>(1, n / 240), r = std::max<size_t>(2, n / 60);
  if (flat) {  // hepsi tek yüzde
    double mx = 0, my = 0;
    std::vector<double> z;
    for (size_t i = 0; i < n; ++i) mx += x[i] / n, my += y[i] / n;
    for (size_t i = 0; i < n; i += std::max<size_t>(1, n / 40)) {
      const double l = std::max(1e-9, std::hypot(x[i] - mx, y[i] - my));
      EdgeQuery q{x[i], y[i], (mx - x[i]) / l, (my - y[i]) / l, true};
      z.push_back(fn(q).z);
    }
    std::nth_element(z.begin(), z.begin() + (long)(z.size() / 2), z.end());
    const double k = (s.H - z[z.size() / 2]) / s.H;
    for (size_t i = 0; i < n; i += step) pts.push_back(x[i] * k), pts.push_back(y[i] * k);
  } else {
    for (size_t i = 0; i < n; i += step) {
      const size_t a = (i + n - r) % n, b = (i + r) % n;
      const double dx = x[b] - x[a], dy = y[b] - y[a], l = std::max(1e-9, std::hypot(dx, dy));
      EdgeQuery q{x[i], y[i], sg * dy / l, -sg * dx / l, false};
      const EdgeInfo e = fn(q);
      pts.push_back(x[i] * (s.H - e.z) / s.H + q.nx * e.offset);
      pts.push_back(y[i] * (s.H - e.z) / s.H + q.ny * e.offset);
      // Ayağa doğru bakan kenar parçaları (üst / alt geçişi) kararsız
      const double rad = std::max(1e-6, std::hypot(x[i], y[i]));
      w.push_back(e.weight * (0.15 + 0.85 * std::min(1.0, 3 * std::fabs(q.nx * x[i] + q.ny * y[i]) / rad)));
    }
  }
  CircleFit cf;
  if (!FitCirclePoints(pts, w, std::max(0.06, s.ph->mm), cf)) return false;
  const double full = raw.hole && !flat ? 0.25 : 0.88;
  if (cf.coverage < (loose ? 0.22 : full) || cf.gap > (loose ? 0.72 : (raw.hole ? 0.6 : 0.15))) return false;
  const double tol = cf.coverage > 0.85 ? std::max({0.3, 3 * s.ph->mm, 0.03 * cf.r}) : std::max({0.22, 2 * s.ph->mm, 0.03 * cf.r});
  if (cf.p90 > (flat ? 2 * tol : tol)) return false;
  out = FitLoop();
  out.circle = true;
  out.cx = cf.cx, out.cy = cf.cy, out.r = cf.r;
  if (quality) *quality = cf.coverage;
  return true;
}

// Kameranın gerçek düşeyi masayı (fx, fy) noktasında deliyormuş: bütün noktalar doğru masa düzlemine
// taşınır, paranın ölçeği korunur.
bool TiltPhoto(ViewPhoto& p, double fx, double fy, FootMap& undo) {
  const double H = p.pose.height;
  // Doğru düşey (fx, fy, -H) -> (0, 0, -1): R = I + K + K^2 / (1 + c), v = g x (0, 0, -1)
  const double n = std::sqrt(fx * fx + fy * fy + H * H);
  undo = {true, -fy / n, fx / n, H, 1};
  const double cx = (p.coinX - p.footX) * p.mm, cy = (p.coinY - p.footY) * p.mm;
  double x0 = cx - 1, y0 = cy, x1 = cx + 1, y1 = cy, x2 = cx, y2 = cy - 1, x3 = cx, y3 = cy + 1;
  undo.Fwd(x0, y0), undo.Fwd(x1, y1), undo.Fwd(x2, y2), undo.Fwd(x3, y3);
  const double k = std::sqrt(std::hypot(x1 - x0, y1 - y0) * std::hypot(x3 - x2, y3 - y2)) / 2;  // para ölçeği korunur
  if (!(k > 0.8 && k < 1.25)) {
    undo = FootMap();
    return false;
  }
  undo.k = k;
  auto move = [&](double& px, double& py) {
    double x = (px - p.footX) * p.mm, y = (py - p.footY) * p.mm;
    undo.Fwd(x, y);
    px = x / p.mm + p.footX, py = y / p.mm + p.footY;
  };
  for (RawLoop& l : p.loops)
    for (size_t i = 0; i + 1 < l.pts.size(); i += 2) move(l.pts[i], l.pts[i + 1]);
  move(p.coinX, p.coinY);
  p.pose.height = H / k;
  return true;
}

// Dik ayrıtların izleri kameranın tam altında buluşur: en az iki iz varsa ayak noktası (ve
// kameranın eğimi) bunlardan inceltilir; bütün noktalar yeni masa düzlemine taşınır.
bool RefineFoot(ViewPhoto& p, const std::vector<Seg>& segs, double span, FootMap& undo, double* seen) {
  const double H = p.pose.height, prior = Clamp(p.pose.tiltSigma, 0.6, 2.5) * kDeg * H;
  struct L {
    double nx, ny, c, s;
  };
  std::vector<L> ls;
  // Kenarların genel doğrultusu
  double sum = 0, sw = 0;
  auto dev = [](const Seg& s) {
    double a = std::fmod(std::atan2(s.y1 - s.y0, s.x1 - s.x0) / kDeg + 720, 90);
    return a > 45 ? a - 90 : a;
  };
  for (const Seg& s : segs)
    if (!s.arc && std::fabs(dev(s)) < 3.5) sum += dev(s) * s.len * s.len, sw += s.len * s.len;
  const double base = sw > 0 ? sum / sw : 0;
  for (const Seg& s : segs) {
    if (s.arc || s.len < 3 || std::fabs(dev(s) - base) < 2.0) continue;
    const double mx = 0.5 * (s.x0 + s.x1), my = 0.5 * (s.y0 + s.y1), rad = std::hypot(mx, my), c = s.nx * mx + s.ny * my;
    if (rad < 8 || std::fabs(c) > 2.6 * prior + 1) continue;
    const double r0 = std::hypot(s.x0, s.y0), r1 = std::hypot(s.x1, s.y1), ratio = std::max(r0, r1) / std::max(1e-6, std::min(r0, r1));
    if (ratio > 1.12 * H / std::max(1.0, H - span)) continue;
    ls.push_back({s.nx, s.ny, c, std::hypot(0.12, 0.25 / s.len * rad)});
  }
  if (ls.size() < 2) return false;
  // Aykırı değere dayanıklı: her çiftin kesişimi denenir
  double best = 1e18, fx = 0, fy = 0;
  auto cost = [&](double x, double y) {
    double e = (x * x + y * y) / Sq(prior);
    for (const L& l : ls) e += std::min(6.0, Sq((l.nx * x + l.ny * y - l.c) / l.s));
    return e;
  };
  for (size_t i = 0; i < ls.size(); ++i)
    for (size_t j = i + 1; j < ls.size(); ++j) {
      const double det = ls[i].nx * ls[j].ny - ls[i].ny * ls[j].nx;
      if (std::fabs(det) < 0.25) continue;
      const double x = (ls[i].c * ls[j].ny - ls[j].c * ls[i].ny) / det, y = (ls[i].nx * ls[j].c - ls[j].nx * ls[i].c) / det, e = cost(x, y);
      if (e < best) best = e, fx = x, fy = y;
    }
  if (best > 1e17) return false;
  double cxx = 0, cyy = 0;
  int used = 0;
  for (int it = 0; it < 4; ++it) {
    double A = 1 / Sq(prior), B = 0, C = A, u = 0, v = 0;
    used = 0;
    for (const L& l : ls) {
      const double r = (l.nx * fx + l.ny * fy - l.c) / l.s;
      if (std::fabs(r) > 2.5) continue;
      ++used;
      const double w = 1 / Sq(l.s);
      A += w * l.nx * l.nx, B += w * l.nx * l.ny, C += w * l.ny * l.ny;
      u += w * l.nx * l.c, v += w * l.ny * l.c;
    }
    const double det = A * C - B * B;
    fx = (C * u - B * v) / det, fy = (A * v - B * u) / det;
    cxx = C / det, cyy = A / det;
  }
  if (used < 2 || std::hypot(fx, fy) > 3 * prior) return false;
  const double sigma = std::sqrt(std::max(cxx, cyy));
  if (sigma > 0.6 * prior) return false;
  if (!TiltPhoto(p, fx, fy, undo)) return false;
  p.pose.tiltSigma = std::max(0.15, sigma / H / kDeg);
  seen[0] = fx / H, seen[1] = fy / H, seen[2] = sigma / H;
  return true;
}

// 3 bilinmeyenli simetrik denklem; ters matrisi de verir.
bool Solve3(double A[3][3], const double b[3], double x[3], double inv[3][3]) {
  const double d = A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) +
                   A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
  if (std::fabs(d) < 1e-30) return false;
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      const int a = (j + 1) % 3, c = (j + 2) % 3, p = (i + 1) % 3, q = (i + 2) % 3;
      inv[i][j] = (A[a][p] * A[c][q] - A[a][q] * A[c][p]) / d;
    }
  for (int i = 0; i < 3; ++i) x[i] = inv[i][0] * b[0] + inv[i][1] * b[1] + inv[i][2] * b[2];
  return true;
}

// Tek fotoğrafın ölçek belirsizliği (1 sigma, bağıl): para kenarı + eğim.
double ScaleSigma(const ViewPhoto& p) {
  const double H = std::max(50.0, p.pose.height), tilt = Clamp(p.pose.tiltSigma, 0.15, 2.5) * kDeg;
  // Paranın parça ortasına uzaklığı
  double x = 0, y = 0;
  const std::vector<double>& o = p.loops[0].pts;
  for (size_t i = 0; i + 1 < o.size(); i += 2) x += o[i], y += o[i + 1];
  x /= std::max<size_t>(1, o.size() / 2);
  y /= std::max<size_t>(1, o.size() / 2);
  const double dist = std::hypot(x - p.coinX, y - p.coinY) * p.mm;
  return std::max(0.0008, std::hypot(p.pose.coinError / 1.64, tilt * dist / H));
}
double EdgeSigma(const ViewPhoto& p, double noise, double L, double q) {
  const double H = std::max(50.0, p.pose.height), tilt = Clamp(p.pose.tiltSigma, 0.15, 2.5) * kDeg;
  return std::hypot(0.05 + 0.7 * noise, tilt * L / H * 0.35 * L) / std::sqrt(Clamp(q, 0.03, 1));
}

// Tek eksendeki konum haritası: ölçülen -> birleşik.
struct AxisMap {
  std::vector<std::pair<double, double>> k;
  double operator()(double x) const {
    if (k.size() < 2) return x;
    size_t i = 1;
    while (i + 1 < k.size() && x > k[i].first) ++i;
    const auto &a = k[i - 1], &b = k[i];
    return a.second + (x - a.first) * (b.second - a.second) / std::max(1e-9, b.first - a.first);
  }
};

struct Level {
  double at, w;
  bool line;  // doğru kenar (yay ucu değil)
};

// Eksene dik kenarların (ve yay uçlarının) konumları. comp 0: u, 1: v.
std::vector<Level> LevelsOf(const std::vector<FitLoop>& loops, int comp, double size) {
  std::vector<Level> o;
  auto add = [&](double at, double w, bool line) {
    for (Level& l : o)
      if (std::fabs(l.at - at) < 0.05) {
        l.at = (l.at * l.w + at * w) / (l.w + w);
        l.w += w;
        l.line |= line;
        return;
      }
    o.push_back({at, w, line});
  };
  for (const FitLoop& l : loops) {
    if (l.inner) continue;
    if (l.circle) {
      if (&l != &loops[0]) continue;
      const double c = comp ? l.cy : l.cx;
      add(c - l.r, l.r, false);
      add(c + l.r, l.r, false);
      continue;
    }
    const size_t n = l.v.size() / 3;
    for (size_t i = 0; i < n; ++i) {
      const size_t j = (i + 1) % n;
      const double a = l.v[3 * i + comp], b = l.v[3 * j + comp];
      const double len = std::fabs(l.v[3 * j + 1 - comp] - l.v[3 * i + 1 - comp]);
      double cx, cy, r;
      if (!ArcOf(l.v[3 * i], l.v[3 * i + 1], l.v[3 * j], l.v[3 * j + 1], l.v[3 * i + 2], cx, cy, r)) {
        if (std::fabs(a - b) < 0.02 + 0.002 * len && len > std::max(0.8, 0.01 * size)) add(0.5 * (a + b), len, true);
        continue;
      }
      if (&l != &loops[0]) continue;
      const double th = 4 * std::atan(l.v[3 * i + 2]), t0 = std::atan2(l.v[3 * i + 1] - cy, l.v[3 * i] - cx);
      for (int q = 0; q < 2; ++q) {
        const double ang = q * kPi + (comp ? kPi / 2 : 0);
        double d = std::fmod(ang - t0, 2 * kPi);
        if (th > 0 && d < 0) d += 2 * kPi;
        if (th < 0 && d > 0) d -= 2 * kPi;
        if (std::fabs(d) < std::fabs(th) - 0.12 && std::fabs(d) > 0.12) add((comp ? cy : cx) + (q ? -r : r), 0.6 * r, false);
      }
    }
  }
  std::sort(o.begin(), o.end(), [](const Level& a, const Level& b) { return a.at < b.at; });
  return o;
}

struct Knot {
  double a = NAN, b = NAN;  // iki görünüşteki yeri
  double z = 0;             // birleşik
};

// Aynı eksendeki iki görünüşün kenarlarını eşler, yuvarlar ve düzeltmeleri uygular.
void FuseAxis(std::vector<Level> A, std::vector<Level> B, double wa, double wb, double size, double exact, double noise,
              const FuseOptions& opt, int axis, AxisMap& ma, AxisMap& mb, double& out) {
  std::vector<Knot> K;
  const double L = exact > 0 ? exact : (opt.roundStep > 0 ? std::max(opt.roundStep, RoundTo(size, opt.roundStep)) : size);
  auto ends = [&](std::vector<Level>& v) {
    v.erase(std::remove_if(v.begin(), v.end(), [&](const Level& l) { return l.at < 0.12 || l.at > size - 0.12; }), v.end());
  };
  ends(A);
  ends(B);
  K.push_back({0, 0, 0});
  K.push_back({size, size, L});
  // Karşılıklı en yakın çiftler
  const double tol = std::max({0.45, 3 * noise, 0.008 * size});
  auto near = [](const std::vector<Level>& v, double at) {
    int b = -1;
    for (size_t i = 0; i < v.size(); ++i)
      if (b < 0 || std::fabs(v[i].at - at) < std::fabs(v[b].at - at)) b = (int)i;
    return b;
  };
  std::vector<bool> ub(B.size(), false);
  std::vector<Level> rest;
  for (const Level& l : A) {
    const int j = near(B, l.at);
    const bool hit = j >= 0 && std::fabs(B[j].at - l.at) < tol && &l == &A[near(A, B[j].at)] && (l.line || B[j].line);
    if (!hit) {
      if (l.line) K.push_back({l.at, NAN, 0});
      continue;
    }
    ub[j] = true;
    K.push_back({l.at, B[j].at, (wa * l.at + wb * B[j].at) / (wa + wb) * L / size});
  }
  for (size_t j = 0; j < B.size(); ++j)
    if (!ub[j] && B[j].line) K.push_back({NAN, B[j].at, 0});
  // Tek görünüşteki kenarlar eşleşenlerin arasına oranla yerleşir
  auto build = [&](bool second) {
    AxisMap m;
    for (const Knot& k : K) {
      const double x = second ? k.b : k.a;
      if (!std::isnan(x)) m.k.push_back({x, k.z});
    }
    std::sort(m.k.begin(), m.k.end());
    // Sıra bozulursa düğüm atılır
    for (size_t i = 1; i + 1 < m.k.size();)
      if (m.k[i].second <= m.k[i - 1].second + 1e-4 || m.k[i].second >= m.k.back().second - 1e-4)
        m.k.erase(m.k.begin() + (long)i);
      else
        ++i;
    return m;
  };
  {
    std::vector<Knot> all = K;
    K.erase(std::remove_if(K.begin(), K.end(), [](const Knot& k) { return std::isnan(k.a) || std::isnan(k.b); }), K.end());
    const AxisMap m0 = build(false), m1 = build(true);
    for (Knot k : all)
      if (std::isnan(k.a) || std::isnan(k.b)) {
        k.z = std::isnan(k.b) ? m0(k.a) : m1(k.b);
        K.push_back(k);
      }
  }
  std::sort(K.begin(), K.end(), [](const Knot& p, const Knot& q) { return p.z < q.z; });
  if (opt.tidy) {  // simetrik çiftler ve ortadaki kenarlar tam simetrik
    for (Knot& k : K)
      for (Knot& q : K)
        if (&k != &q && k.z < L / 2 && k.z > 1e-9 && std::fabs(k.z + q.z - L) < 0.25 + 0.002 * L) {
          const double o = 0.5 * (q.z - k.z);
          k.z = L / 2 - o;
          q.z = L / 2 + o;
        }
  }
  if (opt.roundStep > 0) {
    const std::vector<Knot> o = K;
    for (size_t i = 0; i < K.size(); ++i) {
      const double z = o[i].z;
      if (z < 1e-9 || z > L - 1e-9) continue;
      bool pair = false;
      for (size_t j = 0; j < o.size() && !pair; ++j) pair = i != j && std::fabs(o[j].z + z - L) < 1e-6;
      K[i].z = pair ? L / 2 + 0.5 * RoundTo(2 * z - L, opt.roundStep) : RoundTo(z, opt.roundStep);
    }
  }
  for (const LevelEdit& e : opt.edits) {
    if (e.axis != axis || e.value <= 0) continue;
    auto find = [&](double at) {
      int b = -1;
      for (size_t i = 0; i < K.size(); ++i)
        if (b < 0 || std::fabs(K[i].z - at) < std::fabs(K[b].z - at)) b = (int)i;
      return b >= 0 && std::fabs(K[b].z - at) < 1.5 ? b : -1;
    };
    int i = find(std::min(e.from, e.to)), j = find(std::max(e.from, e.to));
    if (i < 0 || j < 0 || i == j) continue;
    const double z = K[j].z, delta = e.value - (z - K[i].z);
    for (Knot& k : K)
      if (k.z >= z - 1e-6) k.z += delta;
  }
  ma = build(false);
  mb = build(true);
  out = ma.k.back().second;
}

// Birbirini kesen komşu kenarlar (yakın iki seviye arasında kalan kıymık) kesişme noktasında
// birleştirilir; aradaki küçük ilmek atılır.
void Untangle(FitLoop& l) {
  if (l.circle) return;
  for (int guard = 0; guard < 40; ++guard) {
    const size_t n = l.v.size() / 3;
    if (n < 5) return;
    double total = 0;
    for (size_t i = 0; i < n; ++i) {
      const size_t j = (i + 1) % n;
      total += 0.5 * (l.v[3 * i] * l.v[3 * j + 1] - l.v[3 * j] * l.v[3 * i + 1]);
    }
    bool cut = false;
    for (size_t i = 0; i < n && !cut; ++i)
      for (size_t d = 2; d + 1 < n && !cut; ++d) {
        const size_t j = (i + d) % n, i1 = (i + 1) % n, j1 = (j + 1) % n;
        if (std::fabs(l.v[3 * i + 2]) > 1e-9 || std::fabs(l.v[3 * j + 2]) > 1e-9) continue;
        const double ax = l.v[3 * i], ay = l.v[3 * i + 1], rx = l.v[3 * i1] - ax, ry = l.v[3 * i1 + 1] - ay;
        const double bx = l.v[3 * j], by = l.v[3 * j + 1], sx = l.v[3 * j1] - bx, sy = l.v[3 * j1 + 1] - by;
        const double det = rx * sy - ry * sx;
        if (std::fabs(det) < 1e-9) continue;
        const double t = ((bx - ax) * sy - (by - ay) * sx) / det, u = ((bx - ax) * ry - (by - ay) * rx) / det;
        if (t <= 1e-9 || t >= 1 - 1e-9 || u <= 1e-9 || u >= 1 - 1e-9) continue;
        const double x = ax + t * rx, y = ay + t * ry;
        // i+1 .. j arasındaki ilmeğin alanı
        double area = 0, px = x, py = y;
        for (size_t k = i1;; k = (k + 1) % n) {
          area += 0.5 * (px * l.v[3 * k + 1] - l.v[3 * k] * py);
          px = l.v[3 * k], py = l.v[3 * k + 1];
          if (k == j) break;
        }
        area += 0.5 * (px * y - x * py);
        if (std::fabs(area) > 0.04 * std::fabs(total)) continue;  // büyük olan kalır; öteki yönden de denenir
        std::vector<double> o{x, y, 0};
        for (size_t k = j1; k != i1; k = (k + 1) % n) o.insert(o.end(), {l.v[3 * k], l.v[3 * k + 1], l.v[3 * k + 2]});
        l.v = std::move(o);
        cut = true;
      }
    if (!cut) return;
  }
}

// Yumuşatma yaylarını (iki doğruya teğet) konumlar kaydıktan sonra yeniden teğet yapar.
void Retangent(FitLoop& l, double radiusStep) {
  const size_t n = l.v.size() / 3;
  if (l.circle || n < 4) return;
  const std::vector<double> v = l.v;
  auto P = [&](size_t i, int c) { return v[3 * (i % n) + c]; };
  for (size_t i = 0; i < n; ++i) {
    const size_t p = (i + n - 1) % n, j = (i + 1) % n, q = (i + 2) % n;
    if (std::fabs(P(i, 2)) < 1e-6 || std::fabs(P(p, 2)) > 1e-6 || std::fabs(P(j, 2)) > 1e-6 || p == q) continue;
    const double ax = P(i, 0) - P(p, 0), ay = P(i, 1) - P(p, 1), bx = P(q, 0) - P(j, 0), by = P(q, 1) - P(j, 1);
    const double la = std::hypot(ax, ay), lb = std::hypot(bx, by);
    if (la < 1e-6 || lb < 1e-6) continue;
    const double dax = ax / la, day = ay / la, dbx = bx / lb, dby = by / lb;
    const double cr = dax * dby - day * dbx, dt = dax * dbx + day * dby;
    const double turn = std::atan2(cr, dt), th = 4 * std::atan(P(i, 2));
    // Yarık ucu
    if (std::fabs(cr) < 0.02 && dt < 0 && std::fabs(std::fabs(P(i, 2)) - 1) < 0.12) {
      const double nx = -day, ny = dax;
      const double gap = (P(j, 0) - P(i, 0)) * nx + (P(j, 1) - P(i, 1)) * ny;
      const double along = 0.5 * ((P(j, 0) - P(i, 0)) * dax + (P(j, 1) - P(i, 1)) * day);
      const double x = P(i, 0) + along * dax, y = P(i, 1) + along * day;
      l.v[3 * i] = x, l.v[3 * i + 1] = y;
      l.v[3 * j] = x + gap * nx, l.v[3 * j + 1] = y + gap * ny;
      l.v[3 * i + 2] = gap > 0 ? 1 : -1;
      continue;
    }
    if (std::fabs(cr) < 0.08 || std::fabs(th - turn) > 0.2) continue;
    double cx, cy, r;
    if (!ArcOf(P(i, 0), P(i, 1), P(j, 0), P(j, 1), P(i, 2), cx, cy, r)) continue;
    if (radiusStep > 0) r = std::max(radiusStep, RoundTo(r, radiusStep));
    const double t = ((P(j, 0) - P(i, 0)) * dby - (P(j, 1) - P(i, 1)) * dbx) / cr;  // köşe
    const double X = P(i, 0) + t * dax, Y = P(i, 1) + t * day;
    const double cut = r * std::fabs(std::tan(turn / 2));
    const double ra = std::hypot(X - P(p, 0), Y - P(p, 1)), rb = std::hypot(X - P(q, 0), Y - P(q, 1));
    if (t <= 0 || cut > ra - 1e-3 || cut > rb - 1e-3) continue;
    l.v[3 * i] = X - cut * dax, l.v[3 * i + 1] = Y - cut * day;
    l.v[3 * j] = X + cut * dbx, l.v[3 * j + 1] = Y + cut * dby;
    l.v[3 * i + 2] = std::tan(turn / 4);
  }
}

void ApplyMaps(std::vector<FitLoop>& loops, const AxisMap& mu, const AxisMap& mv, double du, double dv, double step, bool tidy) {
  const double ku = mu.k.size() > 1 ? mu.k.back().second / std::max(1e-9, mu.k.back().first) : 1;
  const double kv = mv.k.size() > 1 ? mv.k.back().second / std::max(1e-9, mv.k.back().first) : 1;
  const double rs = step > 0 ? std::min(step, 0.5) : 0;
  for (FitLoop& l : loops) {
    if (l.circle) {
      l.cx = mu(l.cx);
      l.cy = mv(l.cy);
      l.r *= std::sqrt(ku * kv);
      if (&l == &loops[0]) l.r = 0.25 * (du + dv), l.cx = du / 2, l.cy = dv / 2;
      if (rs > 0) l.r = std::max(0.5 * rs, RoundTo(2 * l.r, rs) / 2);
      continue;
    }
    for (size_t i = 0; i + 2 < l.v.size(); i += 3) {
      l.v[i] = mu(l.v[i]);
      l.v[i + 1] = mv(l.v[i + 1]);
    }
    Retangent(l, rs);
  }
  if (!tidy && step <= 0) return;
  // Delik merkezleri: ortadaki tam ortada, simetrik çiftler simetrik, kalanlar yuvarlanır
  for (int c = 0; c < 2; ++c) {
    const double L = c ? dv : du;
    std::vector<double*> p;
    for (size_t i = 1; i < loops.size(); ++i)
      if (loops[i].circle) p.push_back(c ? &loops[i].cy : &loops[i].cx);
    std::vector<double> o;
    for (double* q : p) o.push_back(*q);
    for (size_t i = 0; i < p.size(); ++i) {
      const double tol = 0.15 + 0.001 * L;
      double z = o[i];
      if (tidy && std::fabs(z - L / 2) < tol) {
        *p[i] = L / 2;
        continue;
      }
      // Simetrik eş: en yakın
      double sum = 0;
      int cnt = 0;
      for (size_t j = 0; j < p.size(); ++j)
        if (j != i && std::fabs(o[j] + z - L) < 2 * tol) sum += 0.5 * std::fabs(o[j] - z), ++cnt;
      if (tidy && cnt) {
        double off = sum / cnt;
        if (step > 0) off = 0.5 * RoundTo(2 * off, step);
        z = z > L / 2 ? L / 2 + off : L / 2 - off;
      } else if (step > 0) {
        z = RoundTo(z, step);
      }
      *p[i] = z;
    }
  }
}

// Fotoğrafın ayıramayacağı küçük farklar: aynı hizadaki kenarlar tek hizaya getirilir, köşedeki
// kırıntı pahlar keskin köşe olur, delikler ortak hizaya oturur. Uçtaki kenarlar yerinde kalır.
void SnapEdges(std::vector<FitLoop>& loops) {
  if (loops.empty()) return;
  const Box box = BoxOf(loops[0]);
  const double big = std::max(box.du(), box.dv());
  for (FitLoop& l : loops) {
    if (l.circle) continue;
    for (size_t i = 0; l.v.size() / 3 > 4 && i < l.v.size() / 3; ++i) {
      const size_t n = l.v.size() / 3, p = (i + n - 1) % n, j = (i + 1) % n, q = (i + 2) % n;
      if (std::fabs(l.v[3 * i + 2]) > 1e-9 || std::fabs(l.v[3 * p + 2]) > 1e-9 || std::fabs(l.v[3 * j + 2]) > 1e-9) continue;
      const double dx = std::fabs(l.v[3 * j] - l.v[3 * i]), dy = std::fabs(l.v[3 * j + 1] - l.v[3 * i + 1]);
      if (std::min(dx, dy) < 0.02 || std::min(dx, dy) > 0.6 || std::max(dx, dy) > 1.5 + 0.02 * big) continue;
      auto axis = [&](size_t a, size_t b) {
        const double ex = std::fabs(l.v[3 * b] - l.v[3 * a]), ey = std::fabs(l.v[3 * b + 1] - l.v[3 * a + 1]);
        return std::max(ex, ey) < 1 ? 0 : ex < 0.02 * ey ? 1 : ey < 0.02 * ex ? 2 : 0;
      };
      const int a = axis(p, i), b = axis(j, q);
      if (a == 0 || b == 0 || a == b) continue;
      const double x = a == 1 ? l.v[3 * i] : l.v[3 * j], y = a == 2 ? l.v[3 * i + 1] : l.v[3 * j + 1];
      l.v[3 * i] = x, l.v[3 * i + 1] = y;
      l.v.erase(l.v.begin() + (long)(3 * j), l.v.begin() + (long)(3 * j + 3));
    }
  }
  // Aynı dairenin art arda parçaları tek yay
  for (FitLoop& l : loops)
    for (size_t i = 0; !l.circle && l.v.size() / 3 > 3 && i < l.v.size() / 3;) {
      const size_t n = l.v.size() / 3, j = (i + 1) % n, q = (i + 2) % n;
      double ax, ay, ar, bx, by, br;
      const double t = 4 * (std::atan(l.v[3 * i + 2]) + std::atan(l.v[3 * j + 2]));
      if (l.v[3 * i + 2] * l.v[3 * j + 2] <= 0 || std::fabs(t) > 1.8 * kPi ||
          !ArcOf(l.v[3 * i], l.v[3 * i + 1], l.v[3 * j], l.v[3 * j + 1], l.v[3 * i + 2], ax, ay, ar) ||
          !ArcOf(l.v[3 * j], l.v[3 * j + 1], l.v[3 * q], l.v[3 * q + 1], l.v[3 * j + 2], bx, by, br) ||
          std::hypot(ax - bx, ay - by) > 0.4 + 0.04 * std::max(ar, br) || std::fabs(ar - br) > 0.4 + 0.04 * std::max(ar, br)) {
        ++i;
        continue;
      }
      l.v[3 * i + 2] = std::tan(t / 4);
      l.v.erase(l.v.begin() + (long)(3 * j), l.v.begin() + (long)(3 * j + 3));
      i = 0;
    }
  for (int c = 0; c < 2; ++c) {
    const double lo = c ? box.v0 : box.u0, hi = c ? box.v1 : box.u1, L = hi - lo, tol = 0.15 + 0.0015 * L;
    struct Edge {
      double at, w;
      std::vector<double*> p;
    };
    std::vector<Edge> E;
    for (FitLoop& l : loops) {
      if (l.circle) continue;
      const size_t n = l.v.size() / 3;
      for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        double &a = l.v[3 * i + (size_t)c], &b = l.v[3 * j + (size_t)c];
        const double len = std::fabs(l.v[3 * i + 1 - (size_t)c] - l.v[3 * j + 1 - (size_t)c]);
        if (std::fabs(l.v[3 * i + 2]) > 1e-9 || std::fabs(a - b) > 0.02 + 0.002 * len || len < 0.3) continue;
        E.push_back({0.5 * (a + b), len, {&a, &b}});
      }
    }
    std::sort(E.begin(), E.end(), [](const Edge& a, const Edge& b) { return a.at < b.at; });
    for (size_t i = 0; i < E.size();) {
      size_t j = i;
      double sum = 0, w = 0;
      while (j < E.size() && E[j].at - E[i].at < tol) sum += E[j].at * E[j].w, w += E[j].w, ++j;
      double at = sum / w;
      if (E[i].at < lo + tol) at = lo;
      if (E[j - 1].at > hi - tol) at = hi;
      for (size_t k = i; k < j; ++k)
        for (double* p : E[k].p) *p = at;
      i = j;
    }
    // Delik merkezleri
    std::vector<double*> h;
    for (size_t i = 1; i < loops.size(); ++i)
      if (loops[i].circle && !loops[i].inner) h.push_back(c ? &loops[i].cy : &loops[i].cx);
    std::sort(h.begin(), h.end(), [](const double* a, const double* b) { return *a < *b; });
    const double th = 0.3 + 0.002 * L;
    for (size_t i = 0; i < h.size();) {
      size_t j = i;
      double sum = 0;
      const double first = *h[i];
      while (j < h.size() && *h[j] - first < th) sum += *h[j], ++j;
      for (size_t k = i; k < j; ++k) *h[k] = sum / (double)(j - i);
      i = j;
    }
  }
  // Üst üste binen ve aynı doğrudaki köşeler atılır
  for (FitLoop& l : loops) {
    if (l.circle) continue;
    for (size_t i = 0; l.v.size() / 3 > 3 && i < l.v.size() / 3;) {
      const size_t n = l.v.size() / 3, p = (i + n - 1) % n, j = (i + 1) % n;
      const double ax = l.v[3 * i] - l.v[3 * p], ay = l.v[3 * i + 1] - l.v[3 * p + 1], bx = l.v[3 * j] - l.v[3 * i], by = l.v[3 * j + 1] - l.v[3 * i + 1];
      const double la = std::hypot(ax, ay), lb = std::hypot(bx, by);
      const bool same = lb < 1e-6, line = std::fabs(l.v[3 * p + 2]) < 1e-9 && std::fabs(l.v[3 * i + 2]) < 1e-9 && la > 1e-6 && std::fabs(ax * by - ay * bx) < 1e-6 * la * std::max(1e-6, lb) && ax * bx + ay * by > 0;
      if (!same && !line) {
        ++i;
        continue;
      }
      l.v.erase(l.v.begin() + (long)(3 * i), l.v.begin() + (long)(3 * i + 3));
      i = 0;
    }
  }
}

double HullVolume(const FuseResult& r) {
  Mask m[3];
  for (int v = 0; v < 3; ++v) {
    if (!r.view[v].present) {
      m[v] = Mask::Full();
      continue;
    }
    const Poly p = Flatten(r.view[v].loops[0]);
    Box b;
    b.Add(0, 0);
    b.Add(r.size[kAxis[v][0]], r.size[kAxis[v][1]]);
    m[v] = Raster(p, b);
  }
  long long n = 0;
  for (int x = 0; x < N; ++x)
    for (int y = 0; y < N; ++y) {
      if (!(m[0].col[x][y >> 6] >> (y & 63) & 1)) continue;
      for (int k = 0; k < W64; ++k) n += __builtin_popcountll(m[1].col[x][k] & m[2].col[N - 1 - y][k]);
    }
  return r.size[0] * r.size[1] * r.size[2] * (double)n / ((double)N * N * N);
}

// Görünüşlerin kesişiminde dikdörtgen çıkan çıkıntılar: yuvarlak mı, köşeli mi, yok mu?
void FindBlocks(FuseResult& r, const FuseOptions& opt, double loose = 1) {
  Poly P[3];
  for (int v = 0; v < 3; ++v)
    if (r.view[v].present) P[v] = Flatten(r.view[v].loops[0]);
  for (int v = 0; v < 3; ++v) {
    FusedView& V = r.view[v];
    if (!V.present) continue;
    V.boss.assign(V.loops.size(), false);
    const int hAxis = kAxis[v][2];
    const double Hh = r.size[hAxis];
    // Bu görünüşün u ve v aralıklarını veren öteki görünüşler ve onların yükseklik yönü
    int gu = -1, gv = -1;
    bool guV = false, gvV = false, guRev = false, gvRev = false;  // yükseklik v ekseninde mi, ters mi
    bool flipU = false;                                           // aralık ters eksende mi
    if (v == 0) gu = 1, guV = true, gv = 2, gvV = true, flipU = false;
    if (v == 1) gu = 0, guV = true, guRev = true, gv = 2, gvV = false;
    if (v == 2) gu = 0, guV = false, guRev = true, gv = 1, gvV = false, gvRev = true;
    if (!r.view[gu].present || !r.view[gv].present) continue;
    // Seviye sınırları
    std::vector<double> lv{0, Hh};
    for (const Level& l : LevelsOf({r.view[gu].loops[0]}, guV ? 1 : 0, Hh)) lv.push_back(guRev ? Hh - l.at : l.at);
    for (const Level& l : LevelsOf({r.view[gv].loops[0]}, gvV ? 1 : 0, Hh)) lv.push_back(gvRev ? Hh - l.at : l.at);
    std::sort(lv.begin(), lv.end());
    lv.erase(std::unique(lv.begin(), lv.end(), [](double a, double b) { return b - a < 0.25; }), lv.end());
    std::vector<Block> found;
    auto spans = [&](double h, std::vector<std::pair<double, double>>& U, std::vector<std::pair<double, double>>& Vv) {
      U = Cross(P[gu], guV, guRev ? Hh - h : h);
      Vv = Cross(P[gv], gvV, gvRev ? Hh - h : h);
      if (v == 2)  // T satırından Y aralığı: u = D - Y
        for (auto& s : U) s = {r.size[1] - s.second, r.size[1] - s.first};
      if (v == 0)  // yan görünüşün u'su D - Y: v = Y
        for (auto& s : Vv) s = {r.size[1] - s.second, r.size[1] - s.first};
      (void)flipU;
      std::sort(U.begin(), U.end());
      std::sort(Vv.begin(), Vv.end());
    };
    for (size_t i = 0; i + 1 < lv.size(); ++i) {
      const double h0 = lv[i], h1 = lv[i + 1];
      if (h1 - h0 < 0.3) continue;
      std::vector<std::pair<double, double>> U, S, U2, S2;
      spans(h0 + 0.12 * (h1 - h0), U, S);
      spans(h1 - 0.12 * (h1 - h0), U2, S2);
      if (U.size() != U2.size() || S.size() != S2.size()) continue;
      std::vector<Block> band;
      for (size_t a = 0; a < U.size(); ++a)
        for (size_t b = 0; b < S.size(); ++b) {
          if (std::fabs(U[a].first - U2[a].first) + std::fabs(U[a].second - U2[a].second) > 0.3) continue;
          if (std::fabs(S[b].first - S2[b].first) + std::fabs(S[b].second - S2[b].second) > 0.3) continue;
          Block k;
          k.view = v;
          k.u0 = U[a].first, k.u1 = U[a].second, k.v0 = S[b].first, k.v1 = S[b].second;
          k.h0 = h0, k.h1 = h1;
          const double du = k.u1 - k.u0, dv = k.v1 - k.v0, mu = 0.5 * (k.u0 + k.u1), mv = 0.5 * (k.v0 + k.v1);
          if (std::min(du, dv) < 1.2) continue;
          if (!Inside(P[v], mu, mv)) continue;
          // Daire görünüyor mu
          const bool equal = std::fabs(du - dv) < loose * std::max(0.7, 0.03 * std::max(du, dv));
          for (size_t q = 1; q < V.loops.size() && equal; ++q) {
            const FitLoop& l = V.loops[q];
            if (l.circle && l.inner && std::hypot(l.cx - mu, l.cy - mv) < 0.12 * du + 0.8 && std::fabs(2 * l.r - du) < 0.12 * du + 0.8) {
              k.seen = true;
              V.boss[q] = true;
            }
          }
          const double e = 0.7;
          const int free = Inside(P[v], k.u0 - e, mv) + Inside(P[v], k.u1 + e, mv) + Inside(P[v], mu, k.v0 - e) + Inside(P[v], mu, k.v1 + e);
          const bool ghost = U.size() > 1 && S.size() > 1;
          if (!ghost && !(equal && (free == 4 || (k.seen && free >= 3)))) continue;
          k.state = equal && free == 4 ? 1 : 0;
          k.ask = !k.seen;
          band.push_back(k);
        }
      const size_t need = std::max(U.size(), S.size());
      size_t seen = 0;
      for (const Block& k : band) seen += k.seen;
      if (U.size() > 1 && S.size() > 1 && seen >= need)
        for (Block& k : band)
          if (!k.seen) k.state = 2, k.ask = false;
      for (const Block& k : band) {
        bool merged = false;
        for (Block& o : found)
          if (std::fabs(o.h1 - k.h0) < 0.3 && std::fabs(o.u0 - k.u0) + std::fabs(o.u1 - k.u1) + std::fabs(o.v0 - k.v0) + std::fabs(o.v1 - k.v1) < 0.3) {
            o.h1 = k.h1;
            o.seen |= k.seen;
            o.ask = !o.seen && (o.ask || k.ask);
            merged = true;
          }
        if (!merged) found.push_back(k);
      }
    }
    r.blocks.insert(r.blocks.end(), found.begin(), found.end());
  }
  for (Block& b : r.blocks)
    for (const BlockChoice& c : opt.choices)
      if (c.view == b.view && std::hypot(c.u - 0.5 * (b.u0 + b.u1), c.v - 0.5 * (b.v0 + b.v1)) < 4 && std::fabs(c.h - 0.5 * (b.h0 + b.h1)) < 4) {
        b.state = c.state;
        b.ask = false;
      }
}

void PixelFrame(const State& s, const ViewPhoto& ph, double du, double dv, double* o) {
  // Ham konturun kutusu (piksel) -> görünüş ölçüsü
  const double c = std::cos(s.rot0), sn = std::sin(s.rot0);
  Box b;
  const std::vector<double>& p = ph.loops[0].pts;
  for (size_t i = 0; i + 1 < p.size(); i += 2) {
    const double x = p[i] - ph.footX, y = p[i + 1] - ph.footY;
    double u, v;
    s.turn.Fwd(c * x + sn * y, -sn * x + c * y, u, v);
    b.Add(u, v);
  }
  auto px = [&](double u, double v, double& X, double& Y) {
    double x, y;
    s.turn.Inv(b.u0 + u / du * b.du(), b.v0 + v / dv * b.dv(), x, y);
    X = c * x - sn * y + ph.footX;
    Y = sn * x + c * y + ph.footY;
  };
  double x0, y0, x1, y1, x2, y2;
  px(0, 0, x0, y0);
  px(1, 0, x1, y1);
  px(0, 1, x2, y2);
  o[0] = x1 - x0, o[1] = x2 - x0, o[2] = x0, o[3] = y1 - y0, o[4] = y2 - y0, o[5] = y0;
}

// Döngünün fotoğraftaki izi (piksel): her kenar kendi yüksekliğinden masa düzlemine geri taşınır.
// l: kendi yüksekliğinde, kamera ayağına göre (mm, y aşağı, çevrilmiş); rims: daire delik ağzıdır.
std::vector<double> TraceOf(const State& s, const EdgeFn& fn, const FitLoop& l, bool hole, double span) {
  auto scale = [&](double x, double y, double nx, double ny, bool rim) {
    double z = rim || nx * x + ny * y >= 0 ? span : 0;
    for (int it = 0; it < 5; ++it) {
      const double k = s.H / std::max(1.0, s.H - z), zn = fn({x * k, y * k, nx, ny, rim}).z;
      if (std::fabs(zn - z) < 0.01) break;
      z = it < 3 ? zn : 0.5 * (z + zn);
    }
    return s.H / std::max(1.0, s.H - z);
  };
  const double c = std::cos(s.rot0), sn = std::sin(s.rot0);
  auto pixel = [&](double x, double y, std::vector<double>& o) {
    x /= s.g, y /= s.g;
    double X = c * x - sn * y, Y = sn * x + c * y;
    s.undo.Back(X, Y);
    o.push_back(X / s.ph->mm + s.ph->footX);
    o.push_back(Y / s.ph->mm + s.ph->footY);
  };
  std::vector<double> o;
  if (l.circle) {
    std::vector<double> k;
    for (int i = 0; i < 24; ++i) {
      const double a = i * kPi / 12, q = hole ? -1 : 1;
      k.push_back(scale(l.cx + l.r * std::cos(a), l.cy + l.r * std::sin(a), q * std::cos(a), q * std::sin(a), hole));
    }
    std::nth_element(k.begin(), k.begin() + 12, k.end());
    std::vector<double> e;
    pixel(l.cx * k[12], l.cy * k[12], o);
    pixel((l.cx + l.r) * k[12], l.cy * k[12], e);
    pixel(l.cx * k[12], (l.cy + l.r) * k[12], e);
    o.push_back(0.5 * (std::hypot(e[0] - o[0], e[1] - o[1]) + std::hypot(e[2] - o[0], e[3] - o[1])));
    return o;
  }
  const size_t n = l.v.size() / 3;
  if (n < 2) return o;
  double area = 0;
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    area += l.v[3 * i] * l.v[3 * j + 1] - l.v[3 * j] * l.v[3 * i + 1];
  }
  const double sg = (area > 0 ? 1 : -1) * (hole ? -1 : 1);
  // Kenar boyunca yükseklik değişebilir (önde alçak taban, arkada yüksek duvar): her basamak kendi
  // yüksekliğinde çizilir, aradaki dik ayrıt fotoğraftaki gibi eğik görünür
  struct Pt {
    double x, y;
    size_t e;
  };
  std::vector<Pt> P;
  auto add = [&](double x, double y, size_t e) {
    if (P.empty() || std::hypot(P.back().x - x, P.back().y - y) > 0.02) P.push_back({x, y, e});
    else P.back().e = e;
  };
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    const double ax = l.v[3 * i], ay = l.v[3 * i + 1], bx = l.v[3 * j], by = l.v[3 * j + 1], len = std::hypot(bx - ax, by - ay);
    if (len < 1e-6) continue;
    double cx, cy, r;
    const bool arc = ArcOf(ax, ay, bx, by, l.v[3 * i + 2], cx, cy, r);
    const double th = 4 * std::atan(l.v[3 * i + 2]), a0 = arc ? std::atan2(ay - cy, ax - cx) : 0, w = (l.v[3 * i + 2] > 0 ? 1 : -1) * sg;
    auto at = [&](double t, double& x, double& y, double& k, bool height) {
      double nx = sg * (by - ay) / len, ny = -sg * (bx - ax) / len;
      x = ax + t * (bx - ax), y = ay + t * (by - ay);
      if (arc) x = cx + r * std::cos(a0 + th * t), y = cy + r * std::sin(a0 + th * t), nx = w * std::cos(a0 + th * t), ny = w * std::sin(a0 + th * t);
      if (height) k = scale(x, y, nx, ny, false);
    };
    const int m = (int)Clamp(arc ? 16 * std::fabs(th) + 6 : len / 2, 7, 48);
    std::vector<double> k((size_t)m), f((size_t)m);
    double x, y, z;
    for (int q = 0; q < m; ++q) at((q + 0.5) / m, x, y, k[(size_t)q], true);
    for (int q = 0; q < m; ++q) {  // tek kalan sıçramalar atılır
      double u[3] = {k[(size_t)std::max(0, q - 1)], k[(size_t)q], k[(size_t)std::min(m - 1, q + 1)]};
      std::sort(u, u + 3);
      f[(size_t)q] = u[1];
    }
    f[0] = f[1], f[(size_t)m - 1] = f[(size_t)m - 2];
    at(0, x, y, z, false), add(x * f[0], y * f[0], i);
    for (int q = 0; q < m; ++q) {
      const double kq = f[(size_t)q];
      at((q + 0.5) / m, x, y, z, false), add(x * kq, y * kq, i);
      if (q + 1 == m || std::fabs(f[(size_t)q + 1] - kq) * std::hypot(x, y) < 0.25) continue;
      double lo = (q + 0.5) / m, hi = (q + 1.5) / m;
      for (int it = 0; it < 6; ++it) {
        const double t = 0.5 * (lo + hi);
        at(t, x, y, z, true);
        (std::fabs(z - kq) < std::fabs(z - f[(size_t)q + 1]) ? lo : hi) = t;
      }
      at(0.5 * (lo + hi), x, y, z, false), add(x * kq, y * kq, i), add(x * f[(size_t)q + 1], y * f[(size_t)q + 1], i);
    }
    at(1, x, y, z, false), add(x * f[(size_t)m - 1], y * f[(size_t)m - 1], i);
  }
  while (P.size() > 3 && std::hypot(P.back().x - P[0].x, P.back().y - P[0].y) < 0.02) P.pop_back();
  // İç köşede iki basamağın çizgisi çaprazlanır: arkada kalan küçük ilmek kesilir
  double all = 0;
  for (size_t i = 0; i < P.size(); ++i) all += std::hypot(P[(i + 1) % P.size()].x - P[i].x, P[(i + 1) % P.size()].y - P[i].y);
  for (bool cut = true; cut && P.size() > 4;) {
    cut = false;
    const size_t m = P.size();
    for (size_t i = 0; i < m && !cut; ++i) {
      double way = 0;
      for (size_t g = 1; g + 1 < m && !cut; ++g) {
        const Pt a = P[i], b = P[(i + 1) % m], c = P[(i + g) % m], e = P[(i + g + 1) % m];
        if (g > 1) way += std::hypot(c.x - P[(i + g - 1) % m].x, c.y - P[(i + g - 1) % m].y);
        if (way > 0.2 * all) break;
        if (g < 2) continue;
        const double rx = b.x - a.x, ry = b.y - a.y, qx = e.x - c.x, qy = e.y - c.y, det = rx * qy - ry * qx;
        if (std::fabs(det) < 1e-9) continue;
        const double t = ((c.x - a.x) * qy - (c.y - a.y) * qx) / det, u = ((c.x - a.x) * ry - (c.y - a.y) * rx) / det;
        if (t < 0 || t > 1 || u < 0 || u > 1) continue;
        const Pt x{a.x + t * rx, a.y + t * ry, c.e};
        std::vector<Pt> Q{x};
        for (size_t z = i + g + 1; z <= i + m; ++z) Q.push_back(P[z % m]);
        P = std::move(Q);
        cut = true;
      }
    }
  }
  // Aynı doğrudaki ara noktalar atılır (kenarı değişmeyenler)
  for (size_t i = 1; i + 1 < P.size();) {
    const Pt &a = P[i - 1], &q = P[i], &b = P[i + 1];
    const double dx = b.x - a.x, dy = b.y - a.y, d = std::hypot(dx, dy);
    if (a.e == q.e && d > 1e-9 && std::fabs((q.x - a.x) * dy - (q.y - a.y) * dx) / d < 0.02) P.erase(P.begin() + (long)i);
    else ++i;
  }
  for (const Pt& q : P) pixel(q.x, q.y, o), o.push_back((double)q.e);
  return o;
}


// Üç fotoğrafın eğimleri birlikte: her görünüşün ölçtüğü boyların eğime duyarlılığı.
struct Joint {
  struct View {
    bool on = false;
    double at[2] = {0, 0};               // uygulanmış eğim düzeltmesi (düzeltilmiş resim eksenlerinde, rad)
    double seen[3] = {0, 0, 0};          // dik ayrıtlardan okunan eğim ve belirsizliği (0: okunamadı)
    double L[2] = {0, 0};                // ln(boy), ölçek dengesinden önce
    double J[2][2] = {{0, 0}, {0, 0}};   // d ln(boy) / d eğim
    double edge[2] = {0, 0};             // kenar bulma payı (bağıl)
  } v[3];
  double cost = 1e9;
};

FuseResult FuseOnce(const ViewPhoto input[3], const FuseOptions& opt, const double (*tilt)[3], Joint& joint) {
  FuseResult res;
  ViewPhoto photos[3] = {input[0], input[1], input[2]};  // eğimi inceltilen kopya
  State st[3];
  double raw[3][2] = {};  // masa düzlemindeki kutu (resim eksenlerinde)
  for (int v = 0; v < 3; ++v) {
    State& s = st[v];
    s.on = photos[v].present && !photos[v].loops.empty();
    if (!s.on) continue;
    s.ph = &photos[v];
    s.H = photos[v].pose.height;
    if (s.H < 20) return res;
    FitOptions o;
    o.mm = photos[v].mm;
    o.footX = photos[v].footX;
    o.footY = photos[v].footY;
    o.detail = photos[v].detail;
    o.tidy = false;
    if (photos[v].pose.tiltSigma <= 0) photos[v].pose.tiltSigma = 0.6;
    Joint::View& jv = joint.v[v];
    jv = Joint::View();
    jv.on = true;
    if (tilt) {
      if (std::hypot(tilt[v][0], tilt[v][1]) > 1e-6) {
        if (!TiltPhoto(photos[v], tilt[v][0] * s.H, tilt[v][1] * s.H, s.undo)) return res;
        jv.at[0] = tilt[v][0], jv.at[1] = tilt[v][1];
        s.H = photos[v].pose.height;
      }
      photos[v].pose.tiltSigma = tilt[v][2];
    }
    FitResult fr = FitLoops(photos[v].loops, o);
    if (!fr.ok) return res;
    if (!fr.loops[0].circle && !tilt) {
      Poly raw = photos[v].loops[0].pts;
      for (size_t k = 0; k + 1 < raw.size(); k += 2) raw[k] = (raw[k] - o.footX) * o.mm, raw[k + 1] = (raw[k + 1] - o.footY) * o.mm;
      double big = 0;
      for (int q = 0; q < 3; ++q)
        if (photos[q].present && !photos[q].loops.empty()) {
          Box b;
          const std::vector<double>& t = photos[q].loops[0].pts;
          for (size_t k = 0; k + 1 < t.size(); k += 2) b.Add(t[k] * photos[q].mm, t[k + 1] * photos[q].mm);
          big = std::max({big, b.du(), b.dv()});
        }
      if (RefineFoot(photos[v], Segments(fr.loops[0], false, raw), std::min(big, 0.6 * photos[v].pose.height), s.undo, jv.seen)) {
        jv.at[0] = jv.seen[0], jv.at[1] = jv.seen[1];
        fr = FitLoops(photos[v].loops, o);
        if (!fr.ok) return res;
        s.H = photos[v].pose.height;
      }
    }
    s.noise = fr.noise;
    s.flat = fr.loops;
    s.back = photos[v].back == 1;
    const Box b = BoxOf(fr.loops[0]);
    raw[v][0] = b.du();
    raw[v][1] = b.dv();
  }
  if (!st[0].on || !st[1].on) return res;
  const Mask full = st[2].on ? Mask() : Mask::Full();

  // Ölçülerin ilk tahmini: yükseklik düzeltmesi öteki görünüşlerden gelen boyla
  auto solveSize = [&](int rf, int rs, double* z) {
    const double tu = raw[0][0], tv = raw[0][1], fu = raw[1][rf & 1], fv = raw[1][1 - (rf & 1)];
    const double su = st[2].on ? raw[2][rs & 1] : 0, sv = st[2].on ? raw[2][1 - (rs & 1)] : 0;
    double W = tu, D = tv, Z = fv, mm = 0;
    for (int it = 0; it < 60; ++it) {
      const double kt = std::max(0.3, 1 - Z / st[0].H), kf = std::max(0.3, 1 - D / st[1].H);
      const double ks = st[2].on ? std::max(0.3, 1 - W / st[2].H) : 1;
      const double w1 = tu * kt, w2 = fu * kf, d1 = tv * kt, d2 = su * ks, z1 = fv * kf, z2 = sv * ks;
      W = 0.5 * W + 0.25 * (w1 + w2);
      D = st[2].on ? 0.5 * D + 0.25 * (d1 + d2) : 0.5 * (D + d1);
      Z = st[2].on ? 0.5 * Z + 0.25 * (z1 + z2) : 0.5 * (Z + z1);
      mm = std::fabs(w1 - w2) / W;
      if (st[2].on) mm = std::max({mm, std::fabs(d1 - d2) / D, std::fabs(z1 - z2) / Z});
    }
    z[0] = W, z[1] = D, z[2] = Z;
    return mm;
  };
  double size[3];
  solveSize(0, 0, size);
  for (int v = 0; v < 3; ++v) {
    State& s = st[v];
    if (!s.on) continue;
    s.segs.clear();
    for (size_t i = 0; i < s.flat.size(); ++i) {
      if (s.flat[i].circle) {
        s.segs.push_back({});
        continue;
      }
      Poly raw = photos[v].loops[(size_t)s.flat[i].src].pts;
      for (size_t k = 0; k + 1 < raw.size(); k += 2) raw[k] = (raw[k] - s.ph->footX) * s.ph->mm, raw[k + 1] = (raw[k + 1] - s.ph->footY) * s.ph->mm;
      s.segs.push_back(Segments(s.flat[i], i > 0, raw));
    }
    s.rot0 = Align(s.segs, s.H, std::max({size[0], size[1], size[2]}), opt.tidy);
    const double c = std::cos(s.rot0), sn = std::sin(s.rot0);
    for (FitLoop& l : s.flat)
      if (l.circle) {
        const double x = c * l.cx + sn * l.cy, y = -sn * l.cx + c * l.cy;
        l.cx = x, l.cy = y;
      }
  }
  bool flatRims = true;  // ilk turlarda basık yaylar düz sayılır; yüksekliğiyle düzelmeyen yay kalır
  auto outline = [&](State& s, const EdgeFn& fn, double tol) {
    FitLoop o;
    if (!CircleOf(s, s.ph->loops[0], fn, false, o, nullptr)) {
      if (s.segs[0].empty()) {  // düz ölçekte daire: noktaları kendi yüksekliğine indir
        o = s.flat[0];
        const EdgeInfo e = fn({o.cx + o.r, o.cy, 1, 0, false});
        const double k = s.g * (s.H - e.z) / s.H;
        o.cx *= k, o.cy *= k, o.r *= k;
      } else if (!Rebuild(s.segs[0], s.g, s.H, fn, tol, flatRims, o)) {
        return false;
      }
    }
    s.cur = o;
    return Place(s);
  };
  auto extent = [&](int v, int k) { return k ? st[v].box.dv() : st[v].box.du(); };
  // Kutu varsayımı: dışa bakan kenar üst, kameraya bakan kenar alt ayrıtta
  auto boxFit = [&](int passes) {
    for (int it = 0; it < passes; ++it) {
      for (int v = 0; v < 3; ++v) {
        if (!st[v].on) continue;
        const double span = size[kAxis[v][2]];
        if (span > 0.8 * st[v].H) return false;
        if (!outline(st[v], [span](const EdgeQuery& q) {
              EdgeInfo e;
              e.z = q.rim || q.nx * q.x + q.ny * q.y >= 0 ? span : 0;
              return e;
            }, 0.02 * std::max({size[0], size[1], size[2]})))
          return false;
      }
      double z[3] = {}, n[3] = {};
      for (int v = 0; v < 3; ++v)
        for (int k = 0; k < 2 && st[v].on; ++k) z[kAxis[v][k]] += extent(v, k), n[kAxis[v][k]] += 1;
      for (int a = 0; a < 3; ++a) size[a] = z[a] / n[a];
    }
    return true;
  };
  // Yön adayları, iyiden kötüye: resim 90° dönük ya da karşı yüz çekilmiş olabilir
  auto plain = [](int o) { return ((o & 3) == 0 ? 0.0 : (o & 1) ? 0.003 : 0.005) + (o >= 4 ? 0.003 : 0); };
  auto poses = [&]() {
    std::vector<Mask> F, S;
    for (int c = 0; c < 8; ++c) {
      const FitLoop a = Mapped(st[1].cur, Turn(c & 3, c >= 4), 0, 0, 1);
      F.push_back(Raster(Flatten(a), BoxOf(a)));
      if (!st[2].on) continue;
      const FitLoop b = Mapped(st[2].cur, Turn(c & 3, c >= 4), 0, 0, 1);
      S.push_back(Raster(Flatten(b), BoxOf(b)));
    }
    double mm[2][2], tmp[3];
    for (int a = 0; a < 2; ++a)
      for (int b = 0; b < 2; ++b) mm[a][b] = solveSize(a, b, tmp);
    std::vector<std::pair<double, std::pair<int, int>>> o;
    for (int f = 0; f < 8; ++f) {
      if (photos[1].back >= 0 && (f >= 4) != (photos[1].back == 1)) continue;
      for (int s = 0; s < (st[2].on ? 8 : 1); ++s) {
        if (st[2].on && photos[2].back >= 0 && (s >= 4) != (photos[2].back == 1)) continue;
        const double c = 0.7 * std::max(0.0, mm[f & 1][s & 1] - 0.02) + Inconsistency(st[0].mask, F[f], st[2].on ? S[s] : full);
        o.push_back({c + plain(f) + (st[2].on ? plain(s) : 0), {f, s}});
      }
    }
    std::sort(o.begin(), o.end());
    return o;
  };
  if (!boxFit(3)) return res;

  double cov[3][3] = {};
  double sEdge[3][2] = {};
  // Ölçekleri birlikte dengele: her görünüş çifti ortak eksende aynı boyu vermeli
  auto balance = [&]() {
    double A[3][3] = {}, b[3] = {};
    for (int v = 0; v < 3; ++v) A[v][v] += 1 / Sq(st[v].on ? ScaleSigma(photos[v]) : 1);
    double L0[3][2] = {};
    for (int v = 0; v < 3; ++v)
      for (int k = 0; k < 2 && st[v].on; ++k) {
        L0[v][k] = std::log(extent(v, k) / st[v].g);
        sEdge[v][k] = EdgeSigma(photos[v], st[v].noise, extent(v, k), k ? st[v].qv : st[v].qu) / extent(v, k);
      }
    for (int ax = 0; ax < 3; ++ax)
      for (int v = 0; v < 3; ++v)
        for (int k = 0; k < 2; ++k) {
          if (!st[v].on || kAxis[v][k] != ax) continue;
          if (opt.caliper[ax] > 0) {
            const double w = 1 / (Sq(sEdge[v][k]) + 1e-8);
            A[v][v] += w;
            b[v] += w * (std::log(opt.caliper[ax]) - L0[v][k]);
          }
          for (int q = v + 1; q < 3; ++q)
            for (int m = 0; m < 2; ++m) {
              if (!st[q].on || kAxis[q][m] != ax) continue;
              const double w = 1 / (Sq(sEdge[v][k]) + Sq(sEdge[q][m]) + 1e-8), d = L0[q][m] - L0[v][k];
              A[v][v] += w, A[q][q] += w, A[v][q] -= w, A[q][v] -= w;
              b[v] += w * d, b[q] -= w * d;
            }
        }
    double x[3];
    if (!Solve3(A, b, x, cov)) return;
    for (int v = 0; v < 3; ++v)
      if (st[v].on) {
        // Para ölçeği en çok birkaç yüzde yanılır; daha büyük fark yanlış okunmuş ayrıttır
        const double lim = std::max(0.02, 4 * ScaleSigma(photos[v]));
        st[v].g = std::exp(Clamp(x[v], -lim, lim));
      }
  };
  auto fuseSize = [&]() {
    double z[3] = {}, w[3] = {};
    for (int v = 0; v < 3; ++v)
      for (int k = 0; k < 2 && st[v].on; ++k) {
        const double q = 1 / Sq(std::max(1e-5, sEdge[v][k]));
        z[kAxis[v][k]] += q * extent(v, k);
        w[kAxis[v][k]] += q;
      }
    for (int a = 0; a < 3; ++a) size[a] = opt.caliper[a] > 0 ? opt.caliper[a] : z[a] / w[a];
  };
  // O anki kesişimdeki silindirik çıkıntılar (yükseklikler buna göre)
  auto columns = [&](std::shared_ptr<Columns>* col) {
    FuseResult t;
    for (int a = 0; a < 3; ++a) t.size[a] = size[a];
    for (int v = 0; v < 3; ++v) {
      t.view[v].present = st[v].on;
      if (!st[v].on) continue;
      FitLoop o = Mapped(st[v].cur, st[v].turn, st[v].box.u0, st[v].box.v0, 1);
      const double ku = size[kAxis[v][0]] / st[v].box.du(), kv = size[kAxis[v][1]] / st[v].box.dv();
      if (!o.circle)
        for (size_t i = 0; i + 2 < o.v.size(); i += 3) o.v[i] *= ku, o.v[i + 1] *= kv;
      else
        o.cx *= ku, o.cy *= kv, o.r *= std::sqrt(ku * kv);
      t.view[v].loops.push_back(std::move(o));
    }
    FindBlocks(t, opt, 3);  // çap daha oturmadı
    const Mask& S = st[2].on ? st[2].mask : full;
    for (int v = 0; v < 3; ++v) {
      if (!st[v].on) continue;
      col[v] = std::make_shared<Columns>(ColumnsOf(v, st[0].mask, st[1].mask, S, st[v].back));
      RoundColumns(*col[v], v, st[v].back, t.blocks, size);
    }
  };
  std::shared_ptr<Columns> col[3];
  auto edges = [&](int v, int method) {
    const double span = size[kAxis[v][2]];
    const EdgeFn a = StepEdge(st[v], col[v], span);
    return method ? SolidEdge(st[v], col[v], span, a) : a;
  };
  // Kurulan katı fotoğraflardaki dış çizgilere ne kadar oturuyor (mm, sınırlı ortalama)
  auto residual = [&]() {
    columns(col);
    double sum = 0, len = 0;
    const double cap = 0.05 * std::max({size[0], size[1], size[2]}) + 1;
    for (int v = 0; v < 3; ++v) {
      if (!st[v].on) continue;
      for (const Seg& e : st[v].segs[0]) {
        if (e.radial || e.fillet > 0) continue;
        const int m = 7;
        for (int i = 0; i < m; ++i) {
          const double t = 0.1 + 0.8 * i / (m - 1);
          EdgeQuery q;
          if (e.arc) {
            const double a = std::atan2(e.y0 - e.cy, e.x0 - e.cx) + e.dir * e.len / e.r * t;
            q.nx = e.side * std::cos(a), q.ny = e.side * std::sin(a);
            q.x = e.cx + e.r * std::cos(a), q.y = e.cy + e.r * std::sin(a);
          } else {
            q.nx = e.nx, q.ny = e.ny;
            q.x = e.x0 + t * (e.x1 - e.x0), q.y = e.y0 + t * (e.y1 - e.y0);
          }
          q.x *= st[v].g, q.y *= st[v].g;
          const Probe r = Reproject(st[v], *col[v], size[kAxis[v][2]], q);
          sum += e.len / m * (r.ok ? std::min(cap, std::fabs(r.t)) : cap);
        }
        len += e.len;
      }
    }
    return sum / std::max(1e-9, len);
  };
  // Bir ayrıt iki türlü açıklanabilir (yakındaki alçak ya da uzaktaki yüksek basamak): farklı
  // yollardan kurulan katılardan fotoğraflara en iyi oturan ve en yalın olanı seçilir.
  struct Saved {
    bool ok = false;
    double cost = 1e9, fit = 0, off = 0, size[3] = {0, 0, 0}, g[3] = {1, 1, 1};
    FitLoop cur[3];
    int rot[3] = {0, 0, 0}, method = 0;
    bool back[3] = {false, false, false};
  } best;
  // Eksendeki kenar konumları (parça ekseninde, uçlar hariç); görünüşte yoksa boş
  struct AxisView {
    int v, k;
  };
  constexpr AxisView kSeen[3][2] = {{{0, 0}, {1, 0}}, {{0, 1}, {2, 0}}, {{1, 1}, {2, 1}}};
  auto levels = [&](int ax, int side) {
    std::vector<double> o;
    const AxisView a = kSeen[ax][side];
    const State& s = st[a.v];
    if (!s.on) return o;
    const double L = a.k ? s.box.dv() : s.box.du();
    for (const Level& l : LevelsOf({Mapped(s.cur, s.turn, s.box.u0, s.box.v0, 1)}, a.k, L)) {
      const double at = l.at * size[ax] / L;
      if (!l.line || at < 0.02 * size[ax] || at > 0.98 * size[ax]) continue;
      o.push_back(a.v == 2 && a.k == 0 ? size[ax] - at : at);
    }
    std::sort(o.begin(), o.end());
    return o;
  };
  auto lonely = [&](int ax, int side) {  // öteki görünüşte karşılığı olmayanlar
    std::vector<double> o;
    const std::vector<double> a = levels(ax, side), b = levels(ax, 1 - side);
    for (double x : a) {
      double d = 1e9;
      for (double y : b) d = std::min(d, std::fabs(x - y));
      if (d > std::max(0.6, 0.012 * size[ax])) o.push_back(x);
    }
    return o;
  };
  // İki fotoğrafın aynı eksende verdiği boyların bağıl farkı (ölçek dengesinden sonra)
  auto disagree = [&]() {
    double m = 0;
    for (int ax = 0; ax < 3; ++ax) {
      const AxisView a = kSeen[ax][0], b = kSeen[ax][1];
      if (st[a.v].on && st[b.v].on) m = std::max(m, std::fabs(std::log(extent(a.v, a.k) / extent(b.v, b.k))));
    }
    return m;
  };
  auto keep = [&](int method) {
    const double fit = residual(), off = disagree();
    double c = fit + 20 * std::max(0.0, off - 0.006);
    for (int v = 0; v < 3; ++v)
      if (st[v].on) c += 0.012 * (double)(st[v].cur.v.size() / 3);
    c += plain(st[1].rot + 4 * st[1].back) + plain(st[2].rot + 4 * st[2].back);
    for (int ax = 0; ax < 3; ++ax) c += 0.04 * (double)std::min(lonely(ax, 0).size(), lonely(ax, 1).size());
    if (c >= best.cost - 1e-3) return;
    best.ok = true, best.cost = c, best.fit = fit, best.off = off, best.method = method;
    for (int v = 0; v < 3; ++v) {
      best.size[v] = size[v], best.g[v] = st[v].g, best.cur[v] = st[v].cur;
      best.rot[v] = st[v].rot, best.back[v] = st[v].back;
    }
  };
  auto run = [&](int method) {
    int left = 14;
    for (int it = 0; left > 0; ++it, --left) {
      flatRims = it < 3;
      columns(col);
      const double old[3] = {size[0], size[1], size[2]};
      const double tol = 0.3 + (it < 3 ? 0.012 : 0.006) * std::max({size[0], size[1], size[2]});
      for (int v = 0; v < 3; ++v)
        if (st[v].on && (size[kAxis[v][2]] > 0.8 * st[v].H || !outline(st[v], edges(v, method), tol))) return false;
      balance();
      fuseSize();
      if (it >= 3) keep(method);
      if (it > 4 && std::fabs(old[0] - size[0]) + std::fabs(old[1] - size[1]) + std::fabs(old[2] - size[2]) < 0.01) left = 1;
    }
    return true;
  };
  auto load = [&]() {
    for (int v = 0; v < 3; ++v) {
      size[v] = best.size[v];
      if (!st[v].on) continue;
      st[v].g = best.g[v], st[v].cur = best.cur[v];
      st[v].rot = best.rot[v], st[v].back = best.back[v];
      Place(st[v]);
    }
  };
  auto start = [&]() {
    for (State& s : st) s.g = 1;
    solveSize(st[1].rot, st[2].rot, size);
    return boxFit(3);
  };
  // Oturmuş sayılan: ortalama sapma küçük ve iki fotoğrafın verdiği boylar tutarlı
  auto settled = [&]() { return best.ok && best.off < 0.012 && best.fit < 0.15 + 0.0015 * std::max({best.size[0], best.size[1], best.size[2]}); };
  const std::vector<std::pair<double, std::pair<int, int>>> order = poses();
  run(1);
  if (!settled() && start()) run(0);
  int tried = 0;
  for (const auto& o : order) {
    if (settled() || tried >= 5) break;
    const int f = o.second.first, q = o.second.second;
    if (f == (photos[1].back == 1 ? 4 : 0) && q == (st[2].on && photos[2].back == 1 ? 4 : 0)) continue;  // denendi
    ++tried;
    st[1].rot = f & 3, st[1].back = f >= 4;
    st[2].rot = q & 3, st[2].back = q >= 4;
    if (start()) run(1);
  }
  if (!best.ok) return res;
  load();
  run(1 - best.method);
  // Yakın basamakları birleştirip yeniden dene: öteki görünüşte olmayan kenarı oradakine taşı,
  // ince dudağı kaldır
  auto shift = [&](int v, int k, double from, double to, double L) {
    State& s = st[v];
    FitLoop o = Mapped(s.cur, s.turn, s.box.u0, s.box.v0, 1);
    if (o.circle) return false;
    const double have = k ? s.box.dv() : s.box.du();
    if (v == 2 && k == 0) from = L - from, to = L - to;
    from *= have / L, to *= have / L;
    bool any = false;
    for (size_t i = 0; i + 2 < o.v.size(); i += 3)
      if (std::fabs(o.v[i + k] - from) < 0.3 + 0.004 * have) o.v[i + k] = to, any = true;
    if (!any) return false;
    for (size_t i = 0; i + 2 < o.v.size(); i += 3) {
      double x, y;
      s.turn.Inv(o.v[i] + s.box.u0, o.v[i + 1] + s.box.v0, x, y);
      s.cur.v[i] = x, s.cur.v[i + 1] = y;
    }
    return Place(s);
  };
  int budget = 12;
  for (bool better = true; better && budget > 0;) {
    better = false;
    load();
    struct Move {
      int ax, side;  // side 2: iki görünüşte birden
      double from, to;
    };
    std::vector<Move> moves;
    for (int ax = 0; ax < 3; ++ax) {
      const std::vector<double> a = lonely(ax, 0), b = lonely(ax, 1);
      for (double x : a)
        for (double y : b)
          if (std::fabs(x - y) < 0.25 * size[ax]) moves.push_back({ax, 0, x, y}), moves.push_back({ax, 1, y, x});
      // Uca yakın, öteki fotoğrafta karşılığı olmayan basamak: büyük olasılıkla yanlış okunmuş ayrıt
      for (int side = 0; side < 2; ++side)
        for (double x : side ? b : a) {
          const double to = x < size[ax] / 2 ? 0 : size[ax];
          if (std::fabs(to - x) < 0.06 * size[ax] && st[kSeen[ax][1 - side].v].on) moves.push_back({ax, side, x, to});
        }
      for (double x : levels(ax, 0)) {
        double to = x < size[ax] / 2 ? 0 : size[ax];
        for (double y : levels(ax, 1))
          if (std::fabs(x - y) < std::max(0.6, 0.012 * size[ax]) && std::fabs(to - x) < 0.08 * size[ax]) {
            moves.push_back({ax, 2, x, to});
            break;
          }
      }
    }
    std::sort(moves.begin(), moves.end(), [&](const Move& p, const Move& q) { return std::fabs(p.from - p.to) < std::fabs(q.from - q.to); });
    for (const Move& m : moves) {
      if (budget-- <= 0) break;
      load();
      bool ok = false;
      for (int side = 0; side < 2; ++side)
        if (m.side == side || m.side == 2) ok |= st[kSeen[m.ax][side].v].on && shift(kSeen[m.ax][side].v, kSeen[m.ax][side].k, m.from, m.to, size[m.ax]);
      const double was = best.cost;
      if (ok) run(1);
      if (best.cost < was - 1e-3) {
        better = true;
        break;
      }
    }
  }
  load();
  const int method = best.method;
  // Yüksek çıkıntının fotoğraftaki ayrıtı bazen kenarda sığ bir çentik gibi okunur: genişliği tam
  // çıkıntınınki kadarsa çentik değildir, kenara oturtulur
  for (int v = 0; v < 3; ++v)
    for (int k = 0; k < 2 && st[v].on; ++k) {
      const int ax = kAxis[v][k], w = kAxis[v][1 - k], side = kSeen[w][0].v == v ? 1 : 0;
      const FitLoop o = Mapped(st[v].cur, st[v].turn, st[v].box.u0, st[v].box.v0, 1);
      if (o.circle || !st[kSeen[w][side].v].on) continue;
      const std::vector<double> other = levels(w, side);
      const double L = k ? st[v].box.dv() : st[v].box.du(), M = k ? st[v].box.du() : st[v].box.dv();
      auto seen = [&](double x) {
        x *= size[w] / M;
        if (v == 2 && k == 1) x = size[w] - x;
        for (double y : other)
          if (std::fabs(x - y) < 0.4 + 0.006 * size[w]) return true;
        return false;
      };
      for (size_t i = 0, n = o.v.size() / 3; i < n; ++i) {
        const size_t j = (i + 1) % n;
        const double at = o.v[3 * i + (size_t)k] * size[ax] / L, end = at < size[ax] / 2 ? 0 : size[ax], d = std::fabs(at - end);
        if (std::fabs(o.v[3 * i + 2]) > 1e-9 || std::fabs(o.v[3 * i + (size_t)k] - o.v[3 * j + (size_t)k]) > 0.05 || d < 0.05 ||
            d > std::min(2.5, 0.3 + 0.05 * size[ax]) || !seen(o.v[3 * i + 1 - (size_t)k]) || !seen(o.v[3 * j + 1 - (size_t)k]))
          continue;
        const bool flip = v == 2 && k == 0;
        shift(v, k, flip ? size[ax] - at : at, flip ? size[ax] - end : end, size[ax]);
        break;
      }
    }
  balance();
  res.fit = best.fit;
  columns(col);
  joint.cost = best.cost;
  for (int v = 0; v < 3; ++v) {
    if (!st[v].on) continue;
    Joint::View& jv = joint.v[v];
    const double tol = 0.3 + 0.006 * std::max({size[0], size[1], size[2]}), c = std::cos(st[v].rot0), sn = std::sin(st[v].rot0), d = 0.4 * kDeg;
    const EdgeFn fn = edges(v, method);
    auto measure = [&](double tx, double ty, double* L) {
      State s = st[v];
      ViewPhoto p = photos[v];
      FootMap m;
      if (std::hypot(tx, ty) > 0 && !TiltPhoto(p, tx * p.pose.height, ty * p.pose.height, m)) return false;
      s.ph = &p, s.H = p.pose.height;
      auto move = [&](double& x, double& y) {
        double X = c * x - sn * y, Y = sn * x + c * y;
        m.Fwd(X, Y);
        x = c * X + sn * Y, y = -sn * X + c * Y;
      };
      for (Seg& q : s.segs[0]) {
        const double cx = q.cx, cy = q.cy;
        double ex = q.cx + q.r, ey = q.cy, fx = q.cx, fy = q.cy + q.r;
        const double nx = q.nx, ny = q.ny;
        move(q.x0, q.y0), move(q.x1, q.y1);
        if (q.arc) {
          move(q.cx, q.cy), move(ex, ey), move(fx, fy);
          const double k = 0.5 * (std::hypot(ex - q.cx, ey - q.cy) + std::hypot(fx - q.cx, fy - q.cy)) / std::max(1e-9, q.r);
          q.r *= k, q.len *= k, q.fillet *= k;
        } else {
          // Eksen yönü korunur: dönme ayrıca hizalanıyor
          (void)cx, (void)cy, (void)nx, (void)ny;
        }
      }
      if (!outline(s, fn, tol)) return false;
      L[0] = std::log(s.box.du() / s.g), L[1] = std::log(s.box.dv() / s.g);
      return true;
    };
    double L[4][2];
    jv.on = measure(0, 0, jv.L) && measure(d, 0, L[0]) && measure(-d, 0, L[1]) && measure(0, d, L[2]) && measure(0, -d, L[3]);
    for (int k = 0; k < 2; ++k) {
      jv.J[k][0] = (L[0][k] - L[1][k]) / (2 * d), jv.J[k][1] = (L[2][k] - L[3][k]) / (2 * d);
      jv.L[k] = std::log(extent(v, k) / st[v].g);
      jv.edge[k] = (0.05 + 0.7 * st[v].noise) / std::sqrt(Clamp(k ? st[v].qv : st[v].qu, 0.03, 1)) / extent(v, k);
    }
  }
  // Delikler ve yüzeydeki daireler
  std::vector<FitLoop> shape[3];
  std::vector<std::vector<double>> trace[3];
  std::vector<size_t> traced[3];  // iz çıkarılırkenki köşe sayısı
  for (int v = 0; v < 3; ++v) {
    State& s = st[v];
    if (!s.on) continue;
    const EdgeFn fn = edges(v, method);
    shape[v].push_back(s.cur);
    shape[v][0].src = 0;
    std::vector<double> rel;
    for (size_t i = 1; i < s.flat.size(); ++i) {
      const FitLoop& f = s.flat[i];
      const RawLoop& r = photos[v].loops[(size_t)f.src];
      FitLoop o;
      double q = 1;
      const bool onFace = r.rim || r.inner || f.inner;
      if (CircleOf(s, r, fn, onFace, o, &q)) {
        rel.push_back(q);
      } else if (f.circle) {
        o = f;
        const double k = s.g * (s.H - fn({f.cx * s.g + f.r, f.cy * s.g, -1, 0, true}).z) / s.H;
        o.cx *= k, o.cy *= k, o.r *= k;
        rel.push_back(0.3);
      } else if (Rebuild(s.segs[i], s.g, s.H, fn, 0.4, false, o)) {
        rel.push_back(1);
      } else {
        continue;
      }
      o.src = f.src;
      o.inner = f.inner;
      shape[v].push_back(std::move(o));
    }
    std::vector<double> eq(shape[v].size(), 0);
    if (opt.tidy)  // eş çaplı delikler
      for (size_t i = 1; i < shape[v].size(); ++i) {
        if (!shape[v][i].circle || shape[v][i].inner) continue;
        double a = 0, w = 0;
        const double r = shape[v][i].r;
        for (size_t j = 1; j < shape[v].size(); ++j) {
          const FitLoop& l = shape[v][j];
          if (!l.circle || l.inner || std::fabs(l.r - r) > 0.12 + 0.03 * r) continue;
          const double q = Sq(rel[j - 1]);
          a += q * l.r, w += q;
        }
        eq[i] = a / w;
      }
    if (opt.tidy)
      for (size_t i = 1; i < shape[v].size(); ++i)
        if (shape[v][i].circle && !shape[v][i].inner) shape[v][i].r = eq[i];
    if (opt.tidy) SnapEdges(shape[v]);
    for (size_t i = 0; i < shape[v].size(); ++i) trace[v].push_back(TraceOf(s, fn, shape[v][i], i > 0, size[kAxis[v][2]])), traced[v].push_back(shape[v][i].v.size());
  }
  res.inconsistency = Inconsistency(st[0].mask, st[1].mask, st[2].on ? st[2].mask : full);

  // Eksenlerdeki fark (dengelemeden önce) ve tahmini hata
  for (int ax = 0; ax < 3; ++ax) {
    int v[2] = {-1, -1}, k[2] = {0, 0}, n = 0;
    for (int q = 0; q < 3; ++q)
      for (int m = 0; m < 2; ++m)
        if (st[q].on && kAxis[q][m] == ax) v[n] = q, k[n++] = m;
    double var = 0, edge = 0;
    if (n == 2) {
      const double a = extent(v[0], k[0]) / st[v[0]].g, b = extent(v[1], k[1]) / st[v[1]].g;
      res.diff[ax] = a - b;
      const double sg = std::sqrt(Sq(ScaleSigma(photos[v[0]])) + Sq(ScaleSigma(photos[v[1]])) +
                                  Sq(sEdge[v[0]][k[0]]) + Sq(sEdge[v[1]][k[1]]));
      res.mismatch[ax] = std::fabs(a - b) > std::max({1.0, 0.02 * size[ax], 3.2 * sg * size[ax]});
      var = 0.25 * (cov[v[0]][v[0]] + cov[v[1]][v[1]] + 2 * cov[v[0]][v[1]]);
      edge = 1 / (1 / Sq(sEdge[v[0]][k[0]]) + 1 / Sq(sEdge[v[1]][k[1]]));
    } else if (n == 1) {
      var = cov[v[0]][v[0]];
      edge = Sq(sEdge[v[0]][k[0]]);
    }
    res.error[ax] = opt.caliper[ax] > 0 ? 0.05 : 1.64 * size[ax] * std::sqrt(std::max(0.0, var) + edge);
  }

  // Ortak kenarları eşle, yuvarla, düzelt
  std::vector<FitLoop> loops[3];
  for (int v = 0; v < 3; ++v) {
    if (!st[v].on) continue;
    const double ku = size[kAxis[v][0]] / st[v].box.du(), kv = size[kAxis[v][1]] / st[v].box.dv();
    for (const FitLoop& l : shape[v]) {
      FitLoop o = Mapped(l, st[v].turn, st[v].box.u0, st[v].box.v0, 1);
      if (o.circle) {
        o.cx *= ku;
        o.cy *= kv;
        o.r *= std::sqrt(ku * kv);
      } else {
        for (size_t i = 0; i + 2 < o.v.size(); i += 3) o.v[i] *= ku, o.v[i + 1] *= kv;
      }
      loops[v].push_back(std::move(o));
    }
  }
  AxisMap map[3][2];
  double final[3];
  auto reversed = [&](std::vector<Level> l, double L) {
    for (Level& q : l) q.at = L - q.at;
    std::reverse(l.begin(), l.end());
    return l;
  };
  auto flip = [](const AxisMap& m) {  // D - Y ekseni için
    AxisMap o;
    const double a = m.k.back().first, b = m.k.back().second;
    for (auto it = m.k.rbegin(); it != m.k.rend(); ++it) o.k.push_back({a - it->first, b - it->second});
    return o;
  };
  auto weight = [&](int v, int k) { return 1 / Sq(std::max(1e-5, sEdge[v][k])); };
  const double ns = std::max({st[0].noise, st[1].noise, st[2].noise});
  FuseAxis(LevelsOf(loops[0], 0, size[0]), LevelsOf(loops[1], 0, size[0]), weight(0, 0), weight(1, 0), size[0], opt.caliper[0], ns,
           opt, 0, map[0][0], map[1][0], final[0]);
  {
    AxisMap m;
    FuseAxis(LevelsOf(loops[0], 1, size[1]), st[2].on ? reversed(LevelsOf(loops[2], 0, size[1]), size[1]) : std::vector<Level>(),
             weight(0, 1), st[2].on ? weight(2, 0) : 1, size[1], opt.caliper[1], ns, opt, 1, map[0][1], m, final[1]);
    map[2][0] = flip(m);
  }
  FuseAxis(LevelsOf(loops[1], 1, size[2]), st[2].on ? LevelsOf(loops[2], 1, size[2]) : std::vector<Level>(), weight(1, 1),
           st[2].on ? weight(2, 1) : 1, size[2], opt.caliper[2], ns, opt, 2, map[1][1], map[2][1], final[2]);
  for (int a = 0; a < 3; ++a) res.size[a] = final[a];
  for (int v = 0; v < 3; ++v) {
    FusedView& f = res.view[v];
    f.present = st[v].on;
    if (!f.present) continue;
    const double du = final[kAxis[v][0]], dv = final[kAxis[v][1]];
    ApplyMaps(loops[v], map[v][0], map[v][1], du, dv, opt.roundStep, opt.tidy);
    for (FitLoop& l : loops[v]) Untangle(l);
    f.loops = std::move(loops[v]);
    f.trace = std::move(trace[v]);
    f.trace.resize(f.loops.size());
    for (size_t i = 0; i < f.loops.size(); ++i)  // köşe sayısı değiştiyse kenar numaraları tutmaz
      if (!f.loops[i].circle && (i >= traced[v].size() || traced[v][i] != f.loops[i].v.size())) f.trace[i].clear();
    f.boss.assign(f.loops.size(), false);
    f.rot = st[v].rot;
    f.back = st[v].back;
    f.noise = st[v].noise;
    PixelFrame(st[v], input[v], du, dv, f.toPixel);
  }
  FindBlocks(res, opt);
  res.hullVolume = HullVolume(res);
  res.ok = true;
  return res;
}

// Fotoğraflar arası tutarlılıktan eğim: telefonun algılayıcı hatası ve masanın eğikliği üç
// fotoğrafta ortaktır; her boy iki fotoğrafta aynı çıkmalı, dik ayrıtlar düşeyi göstermeli.
// tilt: görünüş başına düzeltme (x, y, rad) ve kalan belirsizlik (derece).
bool SolveTilt(const ViewPhoto photos[3], const FuseOptions& opt, const Joint& j, double tilt[3][3], double& chi) {
  constexpr int M = 14;  // ortak eğim 2, görünüş eğimleri 6, para ölçekleri 3, ln(boylar) 3
  double A[M][M] = {}, b[M] = {};
  std::vector<std::array<double, M + 2>> rows;  // katsayılar, sağ taraf, belirsizlik
  auto put = [&](std::initializer_list<std::pair<int, double>> c, double rhs, double sigma) {
    std::array<double, M + 2> r{};
    for (const auto& q : c) r[(size_t)q.first] += q.second;
    r[M] = rhs, r[M + 1] = sigma;
    rows.push_back(r);
  };
  bool sensor = true;
  for (int v = 0; v < 3; ++v)
    if (photos[v].present && photos[v].pose.tiltSigma > 0.7) sensor = false;
  for (int k = 0; k < 2; ++k) put({{k, 1}}, 0, (sensor ? 0.7 : 0.01) * kDeg);
  for (int a = 0; a < 3; ++a) {
    put({{11 + a, 1}}, 4.5, 3);
    if (opt.caliper[a] > 0) put({{11 + a, 1}}, std::log(opt.caliper[a]), 1e-4);
  }
  for (int v = 0; v < 3; ++v) {
    const Joint::View& q = j.v[v];
    const int e = 2 + 2 * v;
    const double c = std::cos(photos[v].turn), s = std::sin(photos[v].turn);
    for (int k = 0; k < 2; ++k) put({{e + k, 1}}, 0, (sensor ? 0.45 : photos[v].pose.tiltSigma) * kDeg);
    put({{8 + v, 1}}, 0, std::max(0.0008, photos[v].pose.coinError / 1.64));
    if (!q.on) continue;
    // Düzeltilmiş resim eksenlerinde: x = c X + s Y, y = -s X + c Y
    if (q.seen[2] > 0) {
      const double sg = std::max(0.12 * kDeg, q.seen[2]);
      put({{0, c}, {1, s}, {e, c}, {e + 1, s}}, q.seen[0], sg);
      put({{0, -s}, {1, c}, {e, -s}, {e + 1, c}}, q.seen[1], sg);
    }
    for (int k = 0; k < 2; ++k) {
      const double x = q.J[k][0] * c - q.J[k][1] * s, y = q.J[k][0] * s + q.J[k][1] * c;
      put({{0, x}, {1, y}, {e, x}, {e + 1, y}, {8 + v, 1}, {11 + kAxis[v][k], -1}},
          q.J[k][0] * q.at[0] + q.J[k][1] * q.at[1] - q.L[k], std::hypot(q.edge[k], 0.0006));
    }
  }
  for (const auto& r : rows)
    for (int i = 0; i < M; ++i) {
      const double w = r[(size_t)i] / Sq(r[M + 1]);
      if (w == 0) continue;
      for (int k = 0; k < M; ++k) A[i][k] += w * r[(size_t)k];
      b[i] += w * r[M];
    }
  // Ters matris (Gauss-Jordan)
  double I[M][M] = {};
  for (int i = 0; i < M; ++i) I[i][i] = 1;
  for (int i = 0; i < M; ++i) {
    int p = i;
    for (int k = i + 1; k < M; ++k)
      if (std::fabs(A[k][i]) > std::fabs(A[p][i])) p = k;
    if (std::fabs(A[p][i]) < 1e-12) return false;
    if (p != i)
      for (int k = 0; k < M; ++k) std::swap(A[p][k], A[i][k]), std::swap(I[p][k], I[i][k]);
    const double d = 1 / A[i][i];
    for (int k = 0; k < M; ++k) A[i][k] *= d, I[i][k] *= d;
    for (int q = 0; q < M; ++q) {
      const double f = A[q][i];
      if (q == i || f == 0) continue;
      for (int k = 0; k < M; ++k) A[q][k] -= f * A[i][k], I[q][k] -= f * I[i][k];
    }
  }
  double x[M] = {};
  for (int i = 0; i < M; ++i)
    for (int k = 0; k < M; ++k) x[i] += I[i][k] * b[k];
  chi = 0;
  for (const auto& r : rows) {
    double e = -r[M];
    for (int i = 0; i < M; ++i) e += r[(size_t)i] * x[i];
    chi += Sq(e / r[M + 1]);
  }
  for (int v = 0; v < 3; ++v) {
    const int e = 2 + 2 * v;
    const double c = std::cos(photos[v].turn), s = std::sin(photos[v].turn), X = x[0] + x[e], Y = x[1] + x[e + 1];
    tilt[v][0] = c * X + s * Y, tilt[v][1] = -s * X + c * Y;
    double var = 0;
    for (int k = 0; k < 2; ++k) var += 0.5 * (I[k][k] + I[e + k][e + k] + 2 * I[k][e + k]);
    tilt[v][2] = Clamp(std::sqrt(std::max(0.0, var)) / kDeg, 0.12, 2.5);
  }
  return true;
}

}  // namespace

FuseResult FuseViews(const ViewPhoto input[3], const FuseOptions& opt) {
  Joint j;
  if (opt.tiltMode == 1) {
    FuseResult r = FuseOnce(input, opt, opt.tilts, j);
    r.tiltMode = 1;
    std::copy(&opt.tilts[0][0], &opt.tilts[0][0] + 9, &r.tilts[0][0]);
    if (r.ok) return r;
  }
  FuseResult r = FuseOnce(input, opt, nullptr, j);
  if (!r.ok || opt.tiltMode == 2) return r;
#ifdef PV_DEBUG
  if (std::getenv("PV_NOJOINT")) return r;
#endif
  // Kontur baştan yanlışsa (gölge, zemin deseni) eğim aranmaz
  if (r.fit > 0.3 + 0.002 * std::max({r.size[0], r.size[1], r.size[2]})) return r;
  double have = j.cost;
  for (int it = 0; it < 2; ++it) {
    double tilt[3][3], chi = 0;
    if (!SolveTilt(input, opt, j, tilt, chi)) break;
    double far = 0;
    for (int v = 0; v < 3; ++v) far = std::max(far, std::hypot(tilt[v][0] - j.v[v].at[0], tilt[v][1] - j.v[v].at[1]) / kDeg);
    if (it && far < 0.12) break;
    Joint j2;
    FuseResult r2 = FuseOnce(input, opt, tilt, j2);
#ifdef PV_DEBUG
    if (std::getenv("PV_JOINT"))
      std::printf("   ortak %d: maliyet %.3f -> %.3f chi %.1f uzak %.2f  %.2f %.2f %.2f -> %.2f %.2f %.2f\n", it, have, j2.cost, chi, far, r.size[0], r.size[1], r.size[2], r2.size[0], r2.size[1], r2.size[2]);
#endif
    // Fotoğraflara daha kötü oturuyorsa düzeltme yanlıştır (ör. bir kenar başka ayrıtla eşleşti)
    if (!r2.ok || j2.cost > have + 0.01) break;
    for (int v = 0; v < 3; ++v) std::copy(j.v[v].seen, j.v[v].seen + 3, j2.v[v].seen);
    r = std::move(r2), j = j2, have = std::min(have, j2.cost);
    r.tiltMode = 1;
    std::copy(&tilt[0][0], &tilt[0][0] + 9, &r.tilts[0][0]);
  }
  return r;
}

// ---------------------------------------------------------------- döner parça

namespace {

// Eksen (3B doğru) ve kameradan geçen ışınlarla yarım profil.
struct Axis3 {
  double y = 0, w = 0;       // masa düzleminde: eksen y = y + w * x (x eksene yakın doğrultu)
  double z0 = 0, b = 0;      // yükseklik z = z0 + b * x
};

struct ProfilePoint {
  double s, r;
};

// Yarım profil: artan s. En büyük yarıçap [s0, s1] aralığında.
double MaxRadius(const std::vector<ProfilePoint>& p, double s0, double s1) {
  double r = 0;
  for (const ProfilePoint& q : p)
    if (q.s >= s0 && q.s <= s1) r = std::max(r, q.r);
  return r;
}

// s noktasındaki yarıçap (kademede büyük olan)
double RadiusAt(const std::vector<ProfilePoint>& p, double s) {
  double r = 0;
  for (size_t i = 0; i + 1 < p.size(); ++i) {
    const double a = p[i].s, b = p[i + 1].s;
    if (s < std::min(a, b) - 1e-9 || s > std::max(a, b) + 1e-9) continue;
    const double t = std::fabs(b - a) < 1e-9 ? (p[i].r > p[i + 1].r ? 0 : 1) : (s - a) / (b - a);
    r = std::max(r, p[i].r + t * (p[i + 1].r - p[i].r));
  }
  return r;
}

double Median2(std::vector<double> v, double q) {
  const size_t k = std::min(v.size() - 1, (size_t)(q * (double)v.size()));
  std::nth_element(v.begin(), v.begin() + (long)k, v.end());
  return v[k];
}

struct Turned {
  double H = 0, mm = 1;
  std::vector<double> x, y;          // kontur (mm, ayağa göre; x eksen doğrultusunda, y yukarı)
  std::vector<double> nx, ny;        // dışa normal
  std::vector<ProfilePoint> side[2]; // alın dışındaki noktalar: eksenin üstü / altı
  std::vector<ProfilePoint> half[2]; // soldan sağa sıralı yarım profil noktaları
  double spread = 0;                 // alın çemberlerinin bir düzleme oturma hatası (mm)
  double faces = 0;                  // bu hatanın ölçülebildiği alın uzunluğu (nokta)
  Axis3 ax;
};

// Konturun her noktasını parçanın yüzeyindeki yerine taşır. Yanal yüzeyde ışın yüzeye teğettir
// (eksene en yakın geçiş yarıçapı verir); alınlarda görünen çizgi alın çemberinin üst ya da alt
// yayıdır: ışının o yarıçaplı silindirle kesişimi, hepsi aynı s'te olmalıdır.
void MapHalves(Turned& t, const std::vector<ProfilePoint>& prof) {
  const Axis3& a = t.ax;
  const double n = std::sqrt(1 + a.w * a.w + a.b * a.b), u[3] = {1 / n, a.w / n, a.b / n};
  const size_t N = t.x.size();
  std::vector<double> rc(N), sc(N), qa(N), du(N), wuu(N), kk(N);
  std::vector<int> side(N), disc(N, -1);
  for (size_t i = 0; i < N; ++i) {
    // Işın C + k d, C = (0, 0, H), d = (x, y, -H); eksen A + s u, A = (0, y, z0)
    const double d[3] = {t.x[i], t.y[i], -t.H}, w[3] = {0, -a.y, t.H - a.z0};
    du[i] = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
    const double wu = wuu[i] = w[0] * u[0] + w[1] * u[1] + w[2] * u[2];
    double A = 0, B = 0, C = 0;
    for (int k = 0; k < 3; ++k) {
      const double pd = d[k] - du[i] * u[k], pw = w[k] - wu * u[k];
      A += pd * pd, B += pd * pw, C += pw * pw;
    }
    kk[i] = -B / A;
    qa[i] = A;
    rc[i] = std::sqrt(std::max(0.0, C - B * B / A));
    sc[i] = wu + kk[i] * du[i];
    // Üst / alt yarı: ışın eksenin hangi yanından geçiyor (d x u'nun yönü)
    const double cx = d[1] * u[2] - d[2] * u[1], cy = d[2] * u[0] - d[0] * u[2], cz = d[0] * u[1] - d[1] * u[0];
    side[i] = cx * w[0] + cy * w[1] + cz * w[2] < 0 ? 0 : 1;
  }
  auto onDisc = [&](size_t i, double R, double sg, double at) {
    const double q = R > rc[i] ? std::sqrt((R * R - rc[i] * rc[i]) / qa[i]) : 0;
    const bool facing = sg * (wuu[i] - at) > 0;  // alın kameraya bakıyor: görünen dış çizgi alt yay
    return wuu[i] + (kk[i] + (facing ? q : -q)) * du[i];
  };
  struct Run {
    size_t a, n;
    double s, r0, r1;  // r0 / r1: konturdaki önceki / sonraki yarıçap (alt yarıda eksi)
  };
  std::vector<Run> runs;
  double sum = 0, cnt = 0;
  if (!prof.empty()) {
    size_t st = 0;
    while (st < N && std::fabs(t.nx[st]) > 0.75) ++st;
    for (size_t k = 0; k < N;) {
      size_t i = (st + k) % N;
      if (std::fabs(t.nx[i]) <= 0.75) {
        ++k;
        continue;
      }
      size_t m = 0;
      const double sg = t.nx[i] > 0 ? 1 : -1;
      while (k + m < N && std::fabs(t.nx[(i + m) % N]) > 0.75 && t.nx[(i + m) % N] * sg > 0) ++m;
      k += m;
      if (m < 4) continue;
      const double at = sc[(i + m / 2) % N];
      // Alnın ait olduğu silindir: dışa bakan yönün tersinde
      std::vector<double> near;
      for (double reach : {2.2, 4.0, 8.0}) {
        for (const ProfilePoint& q : prof)
          if ((q.s - at) * -sg > -0.6 && (q.s - at) * -sg < reach) near.push_back(q.r);
        if (near.size() >= 2) break;
        near.clear();
      }
      if (near.empty()) continue;
      double R = Median2(near, 0.7);
      double hi = 0;
      for (size_t q = 0; q < m; ++q) hi = std::max(hi, rc[(i + q) % N]);
      R = std::max(R, hi);
      // Işınla kesişim, sonra komşulara doğru uzat
      double c = at;
      std::vector<double> v;
      for (int pass = 0; pass < 2; ++pass) {
        v.clear();
        for (size_t q = 0; q < m; ++q) v.push_back(onDisc((i + q) % N, R, sg, c));
        c = Median2(v, 0.5);
      }
      double dev = 0;
      for (double q : v) dev += std::min(4.0, std::fabs(q - c));
      dev /= (double)m;
      const double tol = 0.22 + 1.6 * t.mm;
      if (dev > 3 * tol && m * t.mm > 3) {
        // Kubbe / koni ucu: alın çemberi değil
        double tangent = 0;
        for (size_t q = 0; q < m; ++q) tangent += std::fabs(sc[(i + q) % N] - at) / (double)m;
        if (tangent > 1.5) continue;
      }
      sum += dev * (double)m, cnt += (double)m;
      size_t b = i, e = m;
      for (int dir = 0; dir < 2; ++dir)
        for (size_t q = 1, miss = 0; q < N / 6 && miss < 3; ++q) {
          const size_t j = dir ? (i + m - 1 + q) % N : (i + N - q) % N;
          if (disc[j] >= 0 || rc[j] > R + tol) break;
          if (std::fabs(onDisc(j, R, sg, c) - c) > tol || (rc[j] > R - 0.05 && q > 2)) {
            ++miss;
            continue;
          }
          miss = 0;
          if (dir)
            e = (j + N - b) % N + 1;
          else
            e += (b + N - j) % N, b = j;
        }
      if (e >= N / 2) continue;
      const size_t before = (b + N - 1) % N, after = (b + e) % N;
      for (size_t q = 0; q < e; ++q) disc[(b + q) % N] = (int)runs.size();
      Run r{b, e, c, side[before] ? -rc[before] : rc[before], side[after] ? -rc[after] : rc[after]};
      // Büyük çap tarafı tam R
      if (std::fabs(std::fabs(r.r0) - R) < 3 * tol) r.r0 = r.r0 < 0 ? -R : R;
      if (std::fabs(std::fabs(r.r1) - R) < 3 * tol) r.r1 = r.r1 < 0 ? -R : R;
      runs.push_back(r);
    }
  }
  t.spread = cnt > 0 ? sum / cnt : 0;
  t.faces = cnt;
  for (int h = 0; h < 2; ++h) t.side[h].clear(), t.half[h].clear();
  // Kontur sırasıyla: sol uçtan sağ uca iki yol
  std::vector<std::pair<ProfilePoint, int>> path;  // nokta, yarı
  std::vector<size_t> cut;                          // eksenin geçildiği yerler
  size_t from = 0;
  for (size_t i = 0; i < N; ++i)
    if (disc[i] < 0 && disc[(i + N - 1) % N] >= 0) from = i;
  for (size_t k = 0; k < N; ++k) {
    const size_t i = (from + k) % N;
    if (disc[i] < 0) {
      t.side[side[i]].push_back({sc[i], rc[i]});
      path.push_back({{sc[i], rc[i]}, side[i]});
      continue;
    }
    const Run& r = runs[(size_t)disc[i]];
    if (i != r.a) continue;
    const int m = std::max(2, (int)std::ceil(std::fabs(r.r1 - r.r0) / (1.5 * t.mm)));
    if (r.r0 * r.r1 < 0) {  // uç alın: iki yarının köşesi
      path.push_back({{r.s, std::fabs(r.r0)}, r.r0 < 0});
      path.push_back({{r.s, std::fabs(r.r1)}, r.r1 < 0});
      continue;
    }
    for (int q = 0; q <= m; ++q) path.push_back({{r.s, std::fabs(r.r0 + (r.r1 - r.r0) * q / m)}, r.r0 < 0});
  }
  for (int h = 0; h < 2; ++h) {
    // En uzun kesintisiz aynı yarı dizisi
    size_t bestAt = 0, bestLen = 0;
    const size_t P = path.size();
    for (size_t i = 0; i < P; ++i) {
      if (path[i].second != h || path[(i + P - 1) % P].second == h) continue;
      size_t len = 0;
      while (len < P && path[(i + len) % P].second == h) ++len;
      if (len > bestLen) bestLen = len, bestAt = i;
    }
    for (size_t q = 0; q < bestLen; ++q) t.half[h].push_back(path[(bestAt + q) % P].first);
    if (t.half[h].size() > 1 && t.half[h].front().s > t.half[h].back().s) std::reverse(t.half[h].begin(), t.half[h].end());
  }
}

// Işınla görülen kenar noktalarından s'e göre yarıçap (kaba, aralıklı).
std::vector<ProfilePoint> Envelope(const std::vector<ProfilePoint>& p, double s0, double s1, int n) {
  std::vector<std::vector<double>> v((size_t)n);
  for (const ProfilePoint& q : p) {
    const int i = (int)std::floor((q.s - s0) / (s1 - s0) * n);
    if (i >= 0 && i < n) v[(size_t)i].push_back(q.r);
  }
  std::vector<ProfilePoint> o;
  for (int i = 0; i < n; ++i) {
    if (v[(size_t)i].empty()) continue;
    std::nth_element(v[(size_t)i].begin(), v[(size_t)i].begin() + (long)(v[(size_t)i].size() / 2), v[(size_t)i].end());
    o.push_back({s0 + (i + 0.5) / n * (s1 - s0), v[(size_t)i][v[(size_t)i].size() / 2]});
  }
  return o;
}

// Masaya değen iki nokta: ağırlık merkezinin üstündeki alt teğet doğrusu -> eksenin yüksekliği.
void Rest(const std::vector<ProfilePoint>& p, double& at0, double& slope) {
  double m = 0, c = 0;
  for (size_t i = 0; i + 1 < p.size(); ++i) {
    const double d = p[i + 1].s - p[i].s, q = p[i].r * p[i].r * d;
    m += q, c += q * 0.5 * (p[i].s + p[i + 1].s);
  }
  c /= std::max(1e-9, m);
  // Üst dışbükey zarf
  std::vector<ProfilePoint> h;
  for (const ProfilePoint& q : p) {
    while (h.size() >= 2) {
      const ProfilePoint &a = h[h.size() - 2], &b = h.back();
      if ((b.s - a.s) * (q.r - a.r) - (b.r - a.r) * (q.s - a.s) < 0) break;
      h.pop_back();
    }
    h.push_back(q);
  }
  slope = 0;
  at0 = 0;
  for (const ProfilePoint& q : h) at0 = std::max(at0, q.r);
  for (size_t i = 0; i + 1 < h.size(); ++i)
    if (c >= h[i].s && c <= h[i + 1].s) {
      // Eksene dik ölçülen r için: z0 + s sin a = r cos a, yani dr/ds = tan a
      const double k = (h[i + 1].r - h[i].r) / std::max(1e-9, h[i + 1].s - h[i].s);
      if (std::fabs(k) > 0.95) return;
      slope = k;
      at0 = h[i].r - k * h[i].s;
      return;
    }
}

// Yarım profili çizim ögelerine çevirir (x, r, bulge).
bool FitHalf(const std::vector<ProfilePoint>& in, double mm, double detail, std::vector<double>& out, double& noise) {
  if (in.size() < 10) return false;
  std::vector<ProfilePoint> p = in;
  double s0 = 1e18, s1 = -1e18;
  for (const ProfilePoint& q : p) s0 = std::min(s0, q.s), s1 = std::max(s1, q.s);
  RawLoop l;
  auto put = [&](double s, double r) { l.pts.push_back(s / mm), l.pts.push_back(-r / mm); };
  // Eksen boyunca yoğun nokta gerekmez; uç alınlar eksene kadar iner
  auto down = [&](double s, double from, double to) {
    const int n = std::max(2, (int)std::ceil(std::fabs(to - from) / (1.5 * mm)));
    for (int i = 0; i < n; ++i) put(s, from + (to - from) * i / n);
  };
  const double sa = p.front().s, sb = p.back().s;
  down(sa, -p.front().r, p.front().r);
  for (const ProfilePoint& q : p) put(q.s, q.r);
  down(sb, p.back().r, -p.back().r);
  for (size_t i = p.size(); i-- > 0;) put(p[i].s, -p[i].r);
  FitOptions o;
  o.mm = mm;
  o.detail = detail;
  o.tidy = true;
  const FitResult f = FitLoops({l}, o);
  if (!f.ok || f.loops.empty() || f.loops[0].circle) return false;
  noise = f.noise;
  // Üst yarı: eksenin üstünde kalan köşeler, soldan sağa
  const std::vector<double>& v = f.loops[0].v;
  const size_t n = v.size() / 3;
  std::vector<size_t> up;
  double tol = 0;
  for (size_t i = 0; i < n; ++i) tol = std::max(tol, std::fabs(v[3 * i + 1]));
  tol *= 0.02;
  // y aşağı: r = -y
  size_t start = n;
  double area = 0;
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    area += v[3 * i] * v[3 * j + 1] - v[3 * j] * v[3 * i + 1];
  }
  const int dir = area > 0 ? 1 : -1;  // y aşağı düzlemde alan > 0: üst yarı soldan sağa
  for (size_t i = 0; i < n; ++i) {
    const size_t q = (i + (dir > 0 ? n - 1 : 1)) % n;
    if (-v[3 * i + 1] > tol && -v[3 * q + 1] <= tol) start = i;
  }
  if (start == n) return false;
  out.clear();
  for (size_t k = 0, i = start; k < n; ++k, i = (i + (dir > 0 ? 1 : n - 1)) % n) {
    if (-v[3 * i + 1] <= tol) break;
    const size_t j = dir > 0 ? i : (i + n - 1) % n;  // i'den sonraki kenarın yayı
    double b = dir > 0 ? v[3 * j + 2] : -v[3 * j + 2];
    out.insert(out.end(), {v[3 * i], -v[3 * i + 1], -b});  // y çevrildi: yayın işareti de
  }
  out.back() = 0;
  return out.size() >= 6;
}

double ArcPoint(const std::vector<double>& p, size_t i, double t, double& r) {
  const double ax = p[3 * i], ay = p[3 * i + 1], bx = p[3 * i + 3], by = p[3 * i + 4], b = p[3 * i + 2];
  double cx, cy, R;
  if (!ArcOf(ax, ay, bx, by, b, cx, cy, R)) {
    r = ay + t * (by - ay);
    return ax + t * (bx - ax);
  }
  const double a = std::atan2(ay - cy, ax - cx) + 4 * std::atan(b) * t;
  r = cy + R * std::sin(a);
  return cx + R * std::cos(a);
}

std::vector<ProfilePoint> Dense(const std::vector<double>& p) {
  std::vector<ProfilePoint> o;
  const size_t n = p.size() / 3;
  for (size_t i = 0; i + 1 < n; ++i) {
    const int m = std::fabs(p[3 * i + 2]) > 1e-9 ? 24 : 12;
    for (int k = 0; k < m; ++k) {
      double r;
      const double s = ArcPoint(p, i, (double)k / m, r);
      o.push_back({s, r});
    }
  }
  o.push_back({p[3 * n - 3], p[3 * n - 2]});
  return o;
}

}  // namespace

FuseResult FuseTurned(const ViewPhoto& side, const ViewPhoto& end, const FuseOptions& opt) {
  FuseResult res;
  if (!side.present || side.loops.empty()) return res;
  const double H = side.pose.height;
  if (H < 20) return res;
  // Kontur: mm, ayağa göre, y yukarı
  auto contour = [](const RawLoop& l, const ViewPhoto& p) {
    std::vector<double> o;
    const size_t n = l.pts.size() / 2, m = std::min<size_t>(n, 1600);
    for (size_t i = 0; i < m; ++i) {
      const size_t k = i * n / m;
      o.push_back((l.pts[2 * k] - p.footX) * p.mm);
      o.push_back(-(l.pts[2 * k + 1] - p.footY) * p.mm);
    }
    return o;
  };
  const std::vector<double> c0 = contour(side.loops[0], side);
  FitOptions fo;
  fo.mm = side.mm, fo.footX = side.footX, fo.footY = side.footY, fo.detail = side.detail, fo.tidy = false;
  const FitResult flat = FitLoops(side.loops, fo);
  if (!flat.ok) return res;
#ifdef PV_DEBUG
  if (std::getenv("PV_MODE")) std::printf("   konturgurultu %.3f\n", flat.noise);
#endif
  std::vector<std::vector<Seg>> segs(1);
  if (!flat.loops[0].circle) segs[0] = Segments(flat.loops[0], false, {});
  const double rot0 = segs[0].empty() ? 0 : -Align(segs, H, 1, false);  // y yukarı düzlemde

  struct Try {
    bool ok = false;
    double asym = 1e9, L = 0, noise = 0, rot = 0;
    double cover = 0;  // iki yarının birlikte göründüğü uzunluk oranı
    double cost = 1e9;
    std::vector<double> prof;
    Turned t;
  } best;
  for (int axis = 0; axis < 2; ++axis) {
    Try base;
    base.rot = rot0 + axis * kPi / 2;
    const double cs = std::cos(base.rot), sn = std::sin(base.rot);
    {
      Turned& t = base.t;
      t.H = H, t.mm = side.mm;
      const size_t n = c0.size() / 2;
      double area = 0;
      for (size_t i = 0; i < n; ++i) {
        t.x.push_back(cs * c0[2 * i] + sn * c0[2 * i + 1]);
        t.y.push_back(-sn * c0[2 * i] + cs * c0[2 * i + 1]);
      }
      for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        area += t.x[i] * t.y[j] - t.x[j] * t.y[i];
      }
      const double sg = area > 0 ? 1 : -1;
      const size_t d = std::max<size_t>(3, n / 200);
      for (size_t i = 0; i < n; ++i) {
        const size_t a = (i + n - d) % n, e = (i + d) % n;
        const double dx = t.x[e] - t.x[a], dy = t.y[e] - t.y[a], l = std::max(1e-9, std::hypot(dx, dy));
        t.nx.push_back(sg * dy / l);
        t.ny.push_back(-sg * dx / l);
      }
    }
    Box b;
    for (size_t i = 0; i < base.t.x.size(); ++i) b.Add(base.t.x[i], base.t.y[i]);
    const double R = 0.5 * b.dv() * H / (H + 0.5 * b.dv());
    if (R > 0.4 * H) continue;
    // Parça iki noktasına yaslanıp eğik durur; altına destek konmuşsa ekseni masaya paraleldir
    Try mode[2];
    for (int level = 0; level < 2; ++level) {
      Try q = base;
      Turned& t = q.t;
      t.ax.z0 = R;
      t.ax.y = 0.5 * (b.v0 + b.v1) * (H - R) / H;
      std::vector<ProfilePoint> prof;
      double asym = 1e9, L0 = b.du(), slope = 0, cover = 0;
      for (int it = 0; it < 14; ++it) {
        MapHalves(t, prof);
        if (t.side[0].size() < 20 || t.side[1].size() < 20) break;
        std::vector<double> ss;
        for (auto& h : t.side)
          for (const ProfilePoint& p : h) ss.push_back(p.s);
        const double s0 = Median2(ss, 0.004), s1 = Median2(ss, 0.996);
        L0 = s1 - s0;
        if (!(L0 > 0.5)) break;
        const int bins = (int)Clamp(L0 / 0.5, 24, 160);
        const std::vector<ProfilePoint> A = Envelope(t.side[0], s0, s1, bins), B = Envelope(t.side[1], s0, s1, bins);
        // Eksen düzeltmesi: iki yarının farkı
        double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0, e = 0, ne = 0;
        std::vector<ProfilePoint> mid;
        std::vector<double> diff;
        for (size_t i = 0, j = 0; i < A.size(); ++i) {
          while (j < B.size() && B[j].s < A[i].s - 1e-6) ++j;
          if (j >= B.size() || std::fabs(B[j].s - A[i].s) > 1e-6) continue;
          mid.push_back({A[i].s, 0.5 * (A[i].r + B[j].r)});
          diff.push_back(0.5 * (A[i].r - B[j].r));
        }
        if (mid.size() < 8) break;
        cover = (double)mid.size() / bins;
        const double md = Median2(diff, 0.5);
        for (size_t i = 0; i < mid.size(); ++i) {
          const double w = 1 / (1 + Sq((diff[i] - md) / 0.3));
          sw += w, sx += w * mid[i].s, sy += w * diff[i], sxx += w * Sq(mid[i].s), sxy += w * mid[i].s * diff[i];
          e += std::min(3.0, std::fabs(diff[i])), ne += 1;
        }
        const double det = sw * sxx - sx * sx, k1 = std::fabs(det) > 1e-9 ? (sw * sxy - sx * sy) / det : 0, k0 = (sy - k1 * sx) / sw;
        t.ax.y += k0;
        t.ax.w += Clamp(k1, -0.05, 0.05);
        asym = e / ne;
        // Tek başına sıçrayan aralıklar (alın kenarına düşen nokta) ayıklanır
        prof.clear();
        for (size_t i = 0; i < mid.size(); ++i) {
          const double a = mid[i ? i - 1 : i + 2].r, c = mid[i + 1 < mid.size() ? i + 1 : i - 2].r, m = mid[i].r;
          const double md3 = std::max(std::min(a, m), std::min(std::max(a, m), c));
          if (std::fabs(m - md3) < 0.4 + 0.02 * m) prof.push_back(mid[i]);
        }
        mid = prof;
        if (mid.size() < 6) break;
        double at0, sl;
        Rest(mid, at0, sl);
        slope = sl;
        if (it >= 1) {
          t.ax.z0 = level ? MaxRadius(mid, -1e18, 1e18) : at0 / std::sqrt(1 + sl * sl);
          t.ax.b = level ? 0 : sl;
        }
      }
      if (prof.empty() || !(L0 > 0.5)) continue;
      q.asym = asym / std::max(1.0, MaxRadius(prof, -1e18, 1e18));
      q.L = L0;
      q.cover = cover;
      q.ok = t.half[0].size() > 5 && t.half[1].size() > 5;
      mode[level] = q;
      if (level == 0 && std::fabs(slope) < 0.02) break;
    }
#ifdef PV_DEBUG
    if (std::getenv("PV_MODE"))
      std::printf("   eksen %d: ok %d %d L %.1f R %.1f asim %.4f yayilma %.2f kapsam %.2f %.2f\n", axis, mode[0].ok, mode[1].ok, mode[0].L, R, mode[0].asym, mode[0].t.spread, mode[0].cover, mode[1].cover);
    if (std::getenv("PV_MODE") && mode[0].ok && mode[1].ok)
      std::printf("   eksen %d: egik %.1f yayilma %.3f asim %.4f | duz yayilma %.3f asim %.4f R %.1f alin %.0f %.0f\n", axis, std::atan(mode[0].t.ax.b) / kDeg, mode[0].t.spread, mode[0].asym, mode[1].t.spread, mode[1].asym, R, mode[0].t.faces, mode[1].t.faces);
#endif
    // Alnı bulunamayan duruşun hatası da ölçülememiştir; ölçülemeyen uzunluk 2 mm hata sayılır
    const double faces = std::max(1.0, std::max(mode[0].t.faces, mode[1].t.faces));
    auto cost = [&](const Try& m) { return (m.t.spread * m.t.faces + 2.0 * (faces - m.t.faces)) / faces + m.asym * R; };
    Try& q = mode[1].ok && (!mode[0].ok || cost(mode[1]) < 0.7 * cost(mode[0]) - 0.02) ? mode[1] : mode[0];
    if (!q.ok) continue;
#ifdef PV_DEBUG
    if (std::getenv("PV_MODE")) std::printf("   secim %d %.3f %.3f %.4f %.3f %.3f %.4f\n", axis, q.L, R, q.asym, q.cover, q.t.spread, q.t.faces * q.t.mm / R);
#endif
    // Yanlış eksende yanlar eğri, alınlar düz görünür; iki yarı da ancak kısa bir boyda birlikte
    // görünür. Üçü de mm cinsinden hatadır, toplamı küçük olan eksen doğrudur.
    q.cost = q.t.spread + q.asym * R + 2.0 * std::max(0.0, 0.8 - q.cover) + (q.t.faces * q.t.mm < 0.4 * R ? 1.0 : 0.0);
    if (!best.ok || q.cost < best.cost) best = q;
  }
  if (!best.ok) return res;
  Turned& t = best.t;
  // İki yarıyı ayrı ayrı çizim ögelerine çevir, uyuşuyorsa ortala
  std::vector<double> P[2];
  double ns[2] = {1e9, 1e9};
  for (int h = 0; h < 2; ++h)
    if (!FitHalf(t.half[h], t.mm, side.detail, P[h], ns[h])) P[h].clear();
  std::vector<double> prof;
  if (!P[0].empty() && P[0].size() == P[1].size()) {
    prof = P[0];
    bool same = true;
    for (size_t i = 0; i < prof.size(); i += 3) same = same && std::fabs(P[0][i] - P[1][i]) < 1.5 && std::fabs(P[0][i + 1] - P[1][i + 1]) < 1.0 && (std::fabs(P[0][i + 2]) > 1e-9) == (std::fabs(P[1][i + 2]) > 1e-9);
    if (same)
      for (size_t i = 0; i < prof.size(); ++i) prof[i] = 0.5 * (P[0][i] + P[1][i]);
    else
      prof = ns[0] <= ns[1] ? P[0] : P[1];
  } else {
    const int h = P[0].empty() ? 1 : (P[1].empty() ? 0 : (P[0].size() != P[1].size() ? (P[0].size() < P[1].size() ? 0 : 1) : (ns[0] <= ns[1] ? 0 : 1)));
    prof = P[h];
  }
  if (prof.size() < 6) return res;
  // Düz çizgiler: eksene paralel ya da dik
  const size_t np = prof.size() / 3;
  for (size_t i = 0; i + 1 < np; ++i) {
    if (std::fabs(prof[3 * i + 2]) > 1e-9) continue;
    double &x0 = prof[3 * i], &r0 = prof[3 * i + 1], &x1 = prof[3 * i + 3], &r1 = prof[3 * i + 4];
    const double dx = std::fabs(x1 - x0), dr = std::fabs(r1 - r0);
    if (dr < 0.02 * dx + 0.06 && dx > 2 * dr) r0 = r1 = 0.5 * (r0 + r1);
    if (dx < 0.03 * dr + 0.12 && dr > 1.2 * dx) x0 = x1 = 0.5 * (x0 + x1);
  }
  const double left = prof[0];
  for (size_t i = 0; i < np; ++i) prof[3 * i] -= left;
  double L = prof[3 * (np - 1)], D = 0;
  for (const ProfilePoint& q : Dense(prof)) D = std::max(D, 2 * q.r);
  if (!(L > 0.3 && D > 0.3)) return res;
  res.tiltDeg = std::atan(t.ax.b) / kDeg;

  // Uçtan fotoğraf: çap ikinci kez, delikler
  const double sSide = ScaleSigma(side), eSide = EdgeSigma(side, flat.noise, L, 1);
  double kx = 1, kr = 1, Dend = 0, sEnd = 1;
  struct Hole {
    FitLoop l;
    double rho, ang;
    std::vector<double> trace;
  };
  std::vector<Hole> holes;
  double ex = 0, ey = 0;
  if (end.present && !end.loops.empty() && end.pose.height > 20 && L < 0.8 * end.pose.height) {
    State s;
    s.ph = &end;
    s.H = end.pose.height;
    struct Fit {
      bool ok = false;
      double cx, cy, r, p90, err = 1e9;
    } fit[2];
    // Yarıçapı rho'dan büyük olan en üst / en alt yükseklik
    auto range = [&](double rho, bool flip, double& lo, double& hi) {
      lo = 1e18, hi = -1;
      for (const ProfilePoint& q : Dense(prof)) {
        if (q.r < rho) continue;
        const double z = flip ? L - q.s : q.s;
        lo = std::min(lo, z), hi = std::max(hi, z);
      }
      if (hi < 0) lo = 0, hi = L;
    };
    const std::vector<double> c1 = contour(end.loops[0], end);
    const size_t n = c1.size() / 2;
    for (int f = 0; f < 2; ++f) {
      double lo, hi, cx = 0, cy = 0;
      range(0.5 * D * 0.985, f == 1, lo, hi);
      double area = 0;
      for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        area += c1[2 * i] * c1[2 * j + 1] - c1[2 * j] * c1[2 * i + 1];
      }
      const double sg = area > 0 ? 1 : -1;
      std::vector<double> pts, w;
      const size_t r = std::max<size_t>(3, n / 60);
      for (size_t i = 0; i < n; i += std::max<size_t>(1, n / 240)) {
        const size_t a = (i + n - r) % n, b = (i + r) % n;
        const double dx = c1[2 * b] - c1[2 * a], dy = c1[2 * b + 1] - c1[2 * a + 1], l = std::max(1e-9, std::hypot(dx, dy));
        const double nx = sg * dy / l, ny = -sg * dx / l, x = c1[2 * i], y = c1[2 * i + 1], out = nx * x + ny * y;
        const double k = (s.H - (out >= 0 ? hi : lo)) / s.H;
        pts.push_back(x * k), pts.push_back(y * k);
        w.push_back(0.15 + 0.85 * std::min(1.0, 3 * std::fabs(out) / std::max(1e-6, std::hypot(x, y))));
      }
      CircleFit cf;
      if (!FitCirclePoints(pts, w, std::max(0.06, end.mm), cf)) continue;
      cx = cf.cx, cy = cf.cy;
      fit[f] = {true, cx, cy, cf.r, cf.p90, std::fabs(2 * cf.r - D) / D + 2 * cf.p90 / D};
    }
    const int f = fit[1].ok && (!fit[0].ok || fit[1].err < 0.6 * fit[0].err - 0.004) ? 1 : 0;
    if (fit[f].ok) {
      res.endFlipped = f == 1;
      res.notRound = fit[f].p90 > std::max(0.5, 0.02 * D);
      ex = fit[f].cx, ey = fit[f].cy;
      if (!res.notRound) {
        Dend = 2 * fit[f].r;
        sEnd = std::hypot(ScaleSigma(end), 0.1 / D);
      }
      // Delikler: yüzeyi eksene uzaklığına göre profilden
      for (size_t q = 1; q < end.loops.size(); ++q) {
        const RawLoop& raw = end.loops[q];
        const EdgeFn fn = [&, f](const EdgeQuery& e) {
          EdgeInfo o;
          double z = 0.5 * L, lo = 0, hi = L;
          for (int it = 0; it < 3; ++it) {
            const double k = (s.H - z) / s.H;
            range(std::hypot(e.x * k - ex, -e.y * k - ey) + 0.4, f == 1, lo, hi);
            z = e.rim || e.nx * e.x + e.ny * e.y >= 0 ? hi : lo;
          }
          o.z = z;
          return o;
        };
        FitLoop o;
        double ql = 1;
        if (!CircleOf(s, raw, fn, raw.rim || raw.inner, o, &ql)) continue;
        const double u = o.cx - ex, v = -o.cy - ey, rho = std::hypot(u, v);
        if (o.r > 0.49 * D) continue;
        // Profilin kendi basamak dairesi delik değildir
        bool own = false;
        if (rho < 0.03 * D + 0.5)
          for (size_t i = 0; i < np; ++i) own = own || (raw.inner && std::fabs(prof[3 * i + 1] - o.r) < 0.04 * D + 0.4);
        if (own) continue;
        o.inner = raw.inner;
        o.src = (int)q;
        const std::vector<double> tr = TraceOf(s, fn, o, true, L);
        o.cx = u, o.cy = v;
        holes.push_back({o, rho, std::atan2(v, u), tr});
      }
    }
  }
  // Ölçek dengesi: kumpas > iki fotoğrafın ağırlıklı çapı
  if (Dend > 0 && std::fabs(Dend - D) < 0.08 * D) {
    const double ws = 1 / Sq(sSide), we = 1 / Sq(sEnd), k = std::exp(we * std::log(Dend / D) / (ws + we));
    kx = kr = k;
  }
  res.diff[1] = Dend > 0 ? D - Dend : 0;
  res.mismatch[1] = Dend > 0 && std::fabs(D - Dend) > std::max({1.0, 0.025 * D, 3.2 * D * std::hypot(sSide, sEnd)});
  const double sg = Dend > 0 && !res.mismatch[1] ? 1 / std::sqrt(1 / Sq(sSide) + 1 / Sq(sEnd)) : sSide;
  res.error[0] = 1.64 * std::hypot(L * sg, eSide);
  res.error[1] = 1.64 * std::hypot(D * sg, 0.08 + 0.5 * flat.noise);
  if (opt.caliper[0] > 0) kx = opt.caliper[0] / L, res.error[0] = 0.05;
  if (opt.caliper[1] > 0) kr = opt.caliper[1] / D, res.error[1] = 0.05;
  if (opt.caliper[0] > 0 && opt.caliper[1] <= 0) kr = kx, res.error[1] = std::min(res.error[1], 0.05 * D / L + 0.15);
  if (opt.caliper[1] > 0 && opt.caliper[0] <= 0) kx = kr, res.error[0] = std::min(res.error[0], 0.05 * L / D + 0.15);
  for (size_t i = 0; i < np; ++i) prof[3 * i] *= kx, prof[3 * i + 1] *= kr;
  // Eş çaplar, yuvarlama, düzeltmeler
  auto rx = [&](double v) { return opt.roundStep > 0 ? RoundTo(v, opt.roundStep) : v; };
  if (opt.tidy)
    for (size_t i = 0; i < np; ++i)
      for (size_t j = i + 1; j < np; ++j)
        if (std::fabs(prof[3 * i + 1] - prof[3 * j + 1]) < 0.08 + 0.004 * D) prof[3 * j + 1] = prof[3 * i + 1];
  for (size_t i = 0; i < np; ++i) {
    prof[3 * i] = rx(prof[3 * i]);
    prof[3 * i + 1] = opt.roundStep > 0 ? 0.5 * RoundTo(2 * prof[3 * i + 1], opt.roundStep) : prof[3 * i + 1];
  }
  for (const LevelEdit& e : opt.edits) {
    if (e.value <= 0) continue;
    if (e.axis == 1) {
      for (size_t i = 0; i < np; ++i)
        if (std::fabs(2 * prof[3 * i + 1] - e.to) < 0.25) prof[3 * i + 1] = 0.5 * e.value;
      continue;
    }
    if (e.axis != 0) continue;
    const double a = std::min(e.from, e.to), b = std::max(e.from, e.to);
    const double delta = e.value - (b - a);
    for (size_t i = 0; i < np; ++i)
      if (prof[3 * i] >= b - 0.25) prof[3 * i] += delta;
  }
  // Üst üste binen köşeler
  std::vector<double> clean;
  for (size_t i = 0; i < np; ++i) {
    if (!clean.empty() && std::hypot(prof[3 * i] - clean[clean.size() - 3], prof[3 * i + 1] - clean[clean.size() - 2]) < 0.03) {
      clean.back() = prof[3 * i + 2];
      continue;
    }
    if (!clean.empty() && prof[3 * i] < clean[clean.size() - 3]) prof[3 * i] = clean[clean.size() - 3];
    clean.insert(clean.end(), {prof[3 * i], std::max(0.05, prof[3 * i + 1]), prof[3 * i + 2]});
  }
  clean.back() = 0;
  if (clean.size() < 6) return res;
  res.profile = clean;
  L = clean[clean.size() - 3];
  D = 0;
  for (const ProfilePoint& q : Dense(clean)) D = std::max(D, 2 * q.r);
  res.size[0] = L, res.size[1] = res.size[2] = D;
  res.error[2] = res.error[1];

  // Yandan görünüş: profil + eksen altına yansısı
  FusedView& a = res.view[1];
  a.present = true;
  a.noise = flat.noise;
  FitLoop o;
  o.src = 0;
  const size_t m = clean.size() / 3;
  for (size_t i = 0; i < m; ++i) o.v.insert(o.v.end(), {clean[3 * i], D / 2 + clean[3 * i + 1], i + 1 < m ? clean[3 * i + 2] : 0.0});
  for (size_t i = m; i-- > 0;) o.v.insert(o.v.end(), {clean[3 * i], D / 2 - clean[3 * i + 1], i > 0 ? clean[3 * (i - 1) + 2] : 0.0});
  a.loops.push_back(o);
  a.boss.push_back(false);
  // Enine delikler
  {
    State s;
    s.ph = &side;
    s.H = H;
    const double cs = std::cos(best.rot), sn = std::sin(best.rot);
    for (size_t q = 1; q < side.loops.size(); ++q) {
      const RawLoop& raw = side.loops[q];
      auto local = [&](double x, double y, double z, double& u, double& v) {  // y aşağı -> parça
        const double k = (H - z) / H, X = (cs * x - sn * y) * k, Y = (-sn * x - cs * y) * k;
        u = (X - left) * kx;
        v = (Y - (t.ax.y + t.ax.w * X)) * kr;
      };
      const std::vector<ProfilePoint> dn = Dense(clean);
      const EdgeFn fn = [&](const EdgeQuery& e) {
        EdgeInfo i;
        double z = t.ax.z0 + 0.5 * D;
        const bool top = e.rim || e.nx * e.x + e.ny * e.y >= 0;
        for (int it = 0; it < 4; ++it) {
          double u, v;
          local(e.x, e.y, z, u, v);
          const double r = RadiusAt(dn, u), h = std::sqrt(std::max(0.0, r * r - v * v));
          z = std::max(0.0, t.ax.z0 + t.ax.b * (u + left) + (top ? h : -h));
        }
        i.z = z;
        return i;
      };
      FitLoop c;
      double seen = 0;
      if (!CircleOf(s, raw, fn, raw.rim || raw.inner, c, &seen, true)) continue;
      double u, v;
      local(c.cx, c.cy, 0, u, v);
      if (c.r > 0.46 * D || (seen < 0.85 && std::fabs(v) > 0.07 * D + 0.3)) continue;  // az görünen yay ancak eksendeyse deliktir
      // Yalnız kapalı görünen (dibi parlak ya da karanlık) daire, eksen üstündeyse enine deliktir;
      // değilse yüzeydeki ışık oyunu olabilir
      if (raw.inner && std::fabs(v) > 0.1 * D + 0.3) continue;
      c.inner = false;
      c.cx = u, c.cy = std::fabs(v) < 0.04 * D + 0.3 ? D / 2 : D / 2 + v, c.r = opt.roundStep > 0 ? RoundTo(2 * c.r * kr, std::min(0.5, opt.roundStep)) / 2 : c.r * kr;
      if (c.r < 0.4 || c.cx < 0 || c.cx > L) continue;
      c.src = (int)q;
      a.loops.push_back(c);
      a.boss.push_back(false);
    }
  }
  {
    // Piksel eşlemi: parçanın yandan kutusu
    const double cs = std::cos(best.rot), sn = std::sin(best.rot), k = H / std::max(1.0, H - t.ax.z0);
    auto px = [&](double u, double v, double& X, double& Y) {
      const double x = (u / kx + left) * k, y = ((v - D / 2) / kr + t.ax.y + t.ax.w * (u / kx + left)) * k;
      X = (cs * x - sn * y) / side.mm + side.footX;
      Y = -(sn * x + cs * y) / side.mm + side.footY;
    };
    double x0, y0, x1, y1, x2, y2;
    px(0, 0, x0, y0), px(1, 0, x1, y1), px(0, 1, x2, y2);
    const double w[6] = {x1 - x0, x2 - x0, x0, y1 - y0, y2 - y0, y0};
    std::copy(w, w + 6, a.toPixel);
  }

  // Uçtan görünüş
  if (end.present && !end.loops.empty()) {
    FusedView& e = res.view[0];
    e.present = true;
    e.back = res.endFlipped;
    FitLoop c;
    c.circle = true;
    c.cx = c.cy = c.r = D / 2;
    c.src = 0;
    e.loops.push_back(c);
    e.boss.push_back(false);
    // Delik dairesi: ortadakiler tam ortada; ötekiler eş aralıklı ve tek dairede ise düzeltilir
    const double kE = Dend > 0 ? D / Dend : 1;
    std::vector<size_t> ring;
    for (size_t i = 0; i < holes.size(); ++i) {
      Hole& h = holes[i];
      h.l.r *= kE, h.rho *= kE;
      if (h.rho < 0.35 + 0.006 * D) h.rho = 0;
      if (h.rho > 0) ring.push_back(i);
    }
    double turn = 0;
    if (!ring.empty()) {
      // Döndürme serbest: ilk delik yukarıda
      size_t top = ring[0];
      for (size_t i : ring)
        if (std::fabs(std::remainder(holes[i].ang - kPi / 2, 2 * kPi)) < std::fabs(std::remainder(holes[top].ang - kPi / 2, 2 * kPi))) top = i;
      turn = kPi / 2 - holes[top].ang;
      for (size_t i : ring) holes[i].ang += turn;
      if (opt.tidy) {
        std::vector<bool> done(holes.size(), false);
        for (size_t i : ring) {
          if (done[i]) continue;
          std::vector<size_t> g;
          for (size_t j : ring)
            if (!done[j] && std::fabs(holes[j].rho - holes[i].rho) < 0.5 + 0.01 * D && std::fabs(holes[j].l.r - holes[i].l.r) < 0.2 + 0.05 * holes[i].l.r) g.push_back(j);
          double rho = 0, r = 0;
          for (size_t j : g) rho += holes[j].rho / (double)g.size(), r += holes[j].l.r / (double)g.size(), done[j] = true;
          for (size_t j : g) holes[j].rho = rho, holes[j].l.r = r;
          if (g.size() < 2) continue;
          // Eş aralık (eksik delik olabilir): açı adımı 360 / n
          for (int n = (int)g.size(); n <= 12; ++n) {
            double worst = 0;
            for (size_t j : g) worst = std::max(worst, std::fabs(std::remainder(holes[j].ang - holes[g[0]].ang, 2 * kPi / n)));
            if (worst * rho > 0.6 + 0.01 * D) continue;
            for (size_t j : g) holes[j].ang = holes[g[0]].ang + std::round((holes[j].ang - holes[g[0]].ang) / (2 * kPi / n)) * 2 * kPi / n;
            break;
          }
        }
      }
    }
    const double ds = opt.roundStep > 0 ? std::min(0.5, opt.roundStep) : 0;
    for (Hole& h : holes) {
      h.l.r = ds > 0 ? std::max(0.25, RoundTo(2 * h.l.r, ds) / 2) : h.l.r;
      if (opt.roundStep > 0) h.rho = RoundTo(2 * h.rho, opt.roundStep) / 2;
      h.l.cx = D / 2 + h.rho * std::cos(h.ang);
      h.l.cy = D / 2 + h.rho * std::sin(h.ang);
      e.loops.push_back(h.l);
      e.boss.push_back(false);
      e.trace.resize(e.loops.size());
      e.trace.back() = h.trace;
    }
    const double k = end.pose.height / std::max(1.0, end.pose.height - L), c1 = std::cos(turn), s1 = std::sin(turn);
    auto px = [&](double u, double v, double& X, double& Y) {
      const double a0 = (u - D / 2) / kE, b0 = (v - D / 2) / kE, x = (c1 * a0 + s1 * b0 + ex) * k, y = (-s1 * a0 + c1 * b0 + ey) * k;
      X = x / end.mm + end.footX;
      Y = -y / end.mm + end.footY;
    };
    double x0, y0, x1, y1, x2, y2;
    px(0, 0, x0, y0), px(1, 0, x1, y1), px(0, 1, x2, y2);
    const double w[6] = {x1 - x0, x2 - x0, x0, y1 - y0, y2 - y0, y0};
    std::copy(w, w + 6, e.toPixel);
  }
  const std::vector<ProfilePoint> dn = Dense(clean);
  for (size_t i = 0; i + 1 < dn.size(); ++i)
    res.hullVolume += kPi * (dn[i + 1].s - dn[i].s) * (Sq(dn[i].r) + dn[i].r * dn[i + 1].r + Sq(dn[i + 1].r)) / 3;
  res.fit = best.asym * D / 2;
  res.ok = true;
  return res;
}

}  // namespace photo
}  // namespace stepviewer
