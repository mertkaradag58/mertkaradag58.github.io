#include "photo_vision.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>

namespace stepviewer {
namespace photo {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;

inline double Sq(double v) { return v * v; }
inline double Clamp(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

double Median(std::vector<double> v) {
  if (v.empty()) return 0;
  const size_t k = v.size() / 2;
  std::nth_element(v.begin(), v.begin() + k, v.end());
  return v[k];
}

double Percentile(std::vector<double> v, double p) {
  if (v.empty()) return 0;
  const size_t k = (size_t)Clamp(p * (v.size() - 1), 0, (double)v.size() - 1);
  std::nth_element(v.begin(), v.begin() + k, v.end());
  return v[k];
}

// n x n doğrusal sistem (Gauss, kısmi pivot). A satır öncelikli, b yerinde çözüme döner.
bool Solve(std::vector<double>& A, std::vector<double>& b, int n) {
  for (int c = 0; c < n; ++c) {
    int p = c;
    for (int r = c + 1; r < n; ++r)
      if (std::fabs(A[r * n + c]) > std::fabs(A[p * n + c])) p = r;
    if (std::fabs(A[p * n + c]) < 1e-14) return false;
    if (p != c) {
      for (int k = 0; k < n; ++k) std::swap(A[p * n + k], A[c * n + k]);
      std::swap(b[p], b[c]);
    }
    for (int r = c + 1; r < n; ++r) {
      const double f = A[r * n + c] / A[c * n + c];
      if (f == 0) continue;
      for (int k = c; k < n; ++k) A[r * n + k] -= f * A[c * n + k];
      b[r] -= f * b[c];
    }
  }
  for (int r = n - 1; r >= 0; --r) {
    double s = b[r];
    for (int k = r + 1; k < n; ++k) s -= A[r * n + k] * b[k];
    b[r] = s / A[r * n + r];
  }
  return true;
}

// Tek kanallı kayan noktalı görüntü.
struct Plane {
  int w = 0, h = 0;
  std::vector<float> v;
  void Init(int W, int H, float f = 0) {
    w = W;
    h = H;
    v.assign((size_t)W * H, f);
  }
  float& at(int x, int y) { return v[(size_t)y * w + x]; }
  float at(int x, int y) const { return v[(size_t)y * w + x]; }
  double Sample(double x, double y) const {
    x = Clamp(x, 0, w - 1.001);
    y = Clamp(y, 0, h - 1.001);
    const int ix = (int)x, iy = (int)y;
    const double fx = x - ix, fy = y - iy;
    const float* p = &v[(size_t)iy * w + ix];
    return (p[0] * (1 - fx) + p[1] * fx) * (1 - fy) + (p[w] * (1 - fx) + p[w + 1] * fx) * fy;
  }
};

void GaussianBlur(Plane& p, double sigma) {
  if (sigma < 0.3) return;
  const int r = std::max(1, (int)std::ceil(sigma * 2.6));
  std::vector<float> k(2 * r + 1);
  double sum = 0;
  for (int i = -r; i <= r; ++i) sum += k[i + r] = (float)std::exp(-0.5 * Sq(i / sigma));
  for (auto& f : k) f = (float)(f / sum);
  std::vector<float> tmp((size_t)p.w * p.h);
  for (int y = 0; y < p.h; ++y) {
    const float* src = &p.v[(size_t)y * p.w];
    float* dst = &tmp[(size_t)y * p.w];
    for (int x = 0; x < p.w; ++x) {
      float s = 0;
      for (int i = -r; i <= r; ++i) {
        const int q = x + i < 0 ? 0 : (x + i >= p.w ? p.w - 1 : x + i);
        s += src[q] * k[i + r];
      }
      dst[x] = s;
    }
  }
  std::fill(p.v.begin(), p.v.end(), 0.f);
  for (int y = 0; y < p.h; ++y) {
    float* dst = &p.v[(size_t)y * p.w];
    for (int i = -r; i <= r; ++i) {
      const int q = y + i < 0 ? 0 : (y + i >= p.h ? p.h - 1 : y + i);
      const float* src = &tmp[(size_t)q * p.w];
      const float f = k[i + r];
      for (int x = 0; x < p.w; ++x) dst[x] += src[x] * f;
    }
  }
}

// Görüntünün bir bölgesini gri olarak (gerekirse küçülterek) alır.
// Çıkış pikseli (i, j) = kaynak (x0 + (i + 0.5) * step - 0.5, ...)
struct GrayCrop {
  Plane p;
  double x0 = 0, y0 = 0, step = 1;
  double SrcX(double x) const { return x0 + (x + 0.5) * step - 0.5; }
  double SrcY(double y) const { return y0 + (y + 0.5) * step - 0.5; }
  double DstX(double x) const { return (x + 0.5 - x0) / step - 0.5; }
  double DstY(double y) const { return (y + 0.5 - y0) / step - 0.5; }
};

struct GraySource {
  const uint8_t* data;
  int w, h, stride, bpp;
  int channel = -1;  // -1 parlaklık, 0..2 tek renk (ahşapta gümüş para yalnız mavide belirgin)
  inline float Get(int x, int y) const {
    const uint8_t* q = data + (size_t)y * stride + (size_t)x * bpp;
    if (bpp == 1) return (float)q[0];
    if (channel >= 0) return (float)q[channel];
    return 0.299f * q[0] + 0.587f * q[1] + 0.114f * q[2];
  }
};

GrayCrop MakeCrop(const GraySource& s, double cx, double cy, double half, int maxSize) {
  GrayCrop c;
  const int x0 = (int)Clamp(std::floor(cx - half), 0, s.w - 2);
  const int y0 = (int)Clamp(std::floor(cy - half), 0, s.h - 2);
  const int x1 = (int)Clamp(std::ceil(cx + half), x0 + 1, s.w - 1);
  const int y1 = (int)Clamp(std::ceil(cy + half), y0 + 1, s.h - 1);
  const int cw = x1 - x0 + 1, ch = y1 - y0 + 1;
  const int st = std::max(1, (int)std::ceil((double)std::max(cw, ch) / maxSize));
  c.x0 = x0;
  c.y0 = y0;
  c.step = st;
  c.p.Init(std::max(1, cw / st), std::max(1, ch / st));
  for (int j = 0; j < c.p.h; ++j)
    for (int i = 0; i < c.p.w; ++i) {
      float sum = 0;
      for (int b = 0; b < st; ++b)
        for (int a = 0; a < st; ++a) sum += s.Get(x0 + i * st + a, y0 + j * st + b);
      c.p.at(i, j) = sum / (st * st);
    }
  return c;
}

void Gradient(const Plane& p, Plane& gx, Plane& gy) {
  gx.Init(p.w, p.h);
  gy.Init(p.w, p.h);
  for (int y = 1; y + 1 < p.h; ++y)
    for (int x = 1; x + 1 < p.w; ++x) {
      const float a = p.at(x - 1, y - 1), b = p.at(x, y - 1), c = p.at(x + 1, y - 1);
      const float d = p.at(x - 1, y), f = p.at(x + 1, y);
      const float g = p.at(x - 1, y + 1), h = p.at(x, y + 1), i = p.at(x + 1, y + 1);
      gx.at(x, y) = ((c + 2 * f + i) - (a + 2 * d + g)) / 8.f;
      gy.at(x, y) = ((g + 2 * h + i) - (a + 2 * b + c)) / 8.f;
    }
}

// Daire: en küçük kareler + dayanıklı ağırlık. Dönüş: ağırlıklı karekök ortalama sapma.
bool FitCircleLsq(const std::vector<double>& x, const std::vector<double>& y,
                  const std::vector<double>* w0, double& cx, double& cy, double& r, double* rms,
                  int iters = 12, double minScale = 1e-4) {
  const size_t n = x.size();
  if (n < 3) return false;
  double mx = 0, my = 0, sw = 0;
  for (size_t i = 0; i < n; ++i) {
    const double w = w0 ? (*w0)[i] : 1;
    mx += w * x[i];
    my += w * y[i];
    sw += w;
  }
  if (sw < 1e-9) return false;
  mx /= sw;
  my /= sw;
  std::vector<double> A(9, 0), b(3, 0);
  for (size_t i = 0; i < n; ++i) {
    const double w = w0 ? (*w0)[i] : 1, X = x[i] - mx, Y = y[i] - my, z = X * X + Y * Y;
    A[0] += w * X * X;
    A[1] += w * X * Y;
    A[2] += w * X;
    A[4] += w * Y * Y;
    A[5] += w * Y;
    A[8] += w;
    b[0] += w * X * z;
    b[1] += w * Y * z;
    b[2] += w * z;
  }
  A[3] = A[1];
  A[6] = A[2];
  A[7] = A[5];
  if (!Solve(A, b, 3)) return false;
  cx = b[0] / 2 + mx;
  cy = b[1] / 2 + my;
  r = std::sqrt(std::max(1e-12, b[2] + Sq(b[0] / 2) + Sq(b[1] / 2)));
  double s = 0;
  for (int it = 0; it < iters; ++it) {
    std::vector<double> res(n), ab(n);
    for (size_t i = 0; i < n; ++i) {
      res[i] = std::hypot(x[i] - cx, y[i] - cy) - r;
      ab[i] = std::fabs(res[i]);
    }
    s = std::max(minScale, 1.4826 * Median(ab));
    const double c = 3.5 * s;
    std::vector<double> M(9, 0), g(3, 0);
    double tw = 0;
    for (size_t i = 0; i < n; ++i) {
      const double u = res[i] / c;
      double w = std::fabs(u) < 1 ? Sq(1 - u * u) : 0;
      if (w0) w *= (*w0)[i];
      if (w <= 0) continue;
      const double d = std::max(1e-9, res[i] + r);
      const double j[3] = {-(x[i] - cx) / d, -(y[i] - cy) / d, -1};
      for (int a = 0; a < 3; ++a) {
        for (int k = 0; k < 3; ++k) M[a * 3 + k] += w * j[a] * j[k];
        g[a] -= w * j[a] * res[i];
      }
      tw += w;
    }
    if (tw < 3 || !Solve(M, g, 3)) break;
    cx += g[0];
    cy += g[1];
    r += g[2];
    if (std::fabs(g[0]) + std::fabs(g[1]) + std::fabs(g[2]) < 1e-7 * (1 + r)) break;
  }
  if (rms) {
    double e = 0, tw = 0;
    const double c = 3.5 * s;
    for (size_t i = 0; i < n; ++i) {
      const double d = std::hypot(x[i] - cx, y[i] - cy) - r;
      if (std::fabs(d) < c) {
        e += d * d;
        tw += 1;
      }
    }
    *rms = tw > 0 ? std::sqrt(e / tw) : 1e9;
  }
  return std::isfinite(cx) && std::isfinite(cy) && std::isfinite(r) && r > 0;
}

struct HoughHit {
  double cx, cy, r, coverage, strength;
};

// Kaba daire arama. Merkez oylaması + her merkez için yarıçap taraması.
// outermost: eş merkezli halkalardan en dıştakini seç (çift renkli paralar).
std::vector<HoughHit> HoughCircles(const Plane& src, const std::vector<uint8_t>* mask, double rMin,
                                   double rMax, double hx, double hy, double hd, int maxHits,
                                   double minCoverage, bool outermost) {
  std::vector<HoughHit> hits;
  if (src.w < 8 || src.h < 8 || rMax < 3) return hits;
  Plane gx, gy;
  Gradient(src, gx, gy);
  std::vector<double> mags;
  mags.reserve(src.v.size() / 4 + 1);
  for (size_t i = 0; i < src.v.size(); i += 3) {
    if (mask && !(*mask)[i]) continue;
    mags.push_back(std::hypot(gx.v[i], gy.v[i]));
  }
  if (mags.size() < 20) return hits;
  const double thr = std::max(1.6, std::max(Percentile(mags, 0.80), 0.18 * Percentile(mags, 0.995)));
  struct E {
    float x, y, dx, dy, m;
  };
  std::vector<E> edges;
  for (int y = 1; y + 1 < src.h; ++y)
    for (int x = 1; x + 1 < src.w; ++x) {
      if (mask && !(*mask)[(size_t)y * src.w + x]) continue;
      const float a = gx.at(x, y), b = gy.at(x, y);
      const float m = std::hypot(a, b);
      if (m < thr) continue;
      // Eğim yönünde yerel en büyük değilse atla (ince kenar)
      const float dx = a / m, dy = b / m;
      const double m1 = std::hypot(gx.Sample(x + dx, y + dy), gy.Sample(x + dx, y + dy));
      const double m2 = std::hypot(gx.Sample(x - dx, y - dy), gy.Sample(x - dx, y - dy));
      if (m < m1 || m < m2) continue;
      edges.push_back({(float)x, (float)y, dx, dy, m});
    }
  if (edges.size() < 12) return hits;
  if (edges.size() > 40000) {
    std::vector<E> e2;
    const size_t st = edges.size() / 40000 + 1;
    for (size_t i = 0; i < edges.size(); i += st) e2.push_back(edges[i]);
    edges.swap(e2);
  }
  const int cell = 2;
  Plane acc;
  acc.Init(src.w / cell + 2, src.h / cell + 2);
  for (const E& e : edges)
    for (int s = -1; s <= 1; s += 2)
      for (double r = rMin; r <= rMax; r += 1.0) {
        const double x = e.x + s * r * e.dx, y = e.y + s * r * e.dy;
        if (x < 0 || y < 0 || x >= src.w || y >= src.h) break;
        if (hd > 0 && Sq(x - hx) + Sq(y - hy) > hd * hd) continue;
        acc.at((int)(x / cell), (int)(y / cell)) += (float)(1.0 / std::sqrt(r));
      }
  GaussianBlur(acc, 1.0);
  const int kBins = 72;
  for (int attempt = 0; attempt < maxHits * 4 && (int)hits.size() < maxHits; ++attempt) {
    size_t best = 0;
    for (size_t i = 1; i < acc.v.size(); ++i)
      if (acc.v[i] > acc.v[best]) best = i;
    if (acc.v[best] <= 0) break;
    const int bx = (int)(best % acc.w), by = (int)(best / acc.w);
    double cx = (bx + 0.5) * cell, cy = (by + 0.5) * cell;
    for (int b = -3; b <= 3; ++b)
      for (int a = -3; a <= 3; ++a) {
        const int x = bx + a, y = by + b;
        if (x >= 0 && y >= 0 && x < acc.w && y < acc.h) acc.at(x, y) = 0;
      }
    HoughHit bestHit{0, 0, 0, 0, 0};
    for (int refine = 0; refine < 3; ++refine) {
      const int nr = (int)(rMax - rMin) + 3;
      std::vector<uint32_t> cov((size_t)nr * kBins, 0);
      std::vector<float> str(nr, 0);
      for (const E& e : edges) {
        const double dx = e.x - cx, dy = e.y - cy, d = std::hypot(dx, dy);
        if (d < rMin - 1 || d > rMax + 1) continue;
        if (std::fabs(dx * e.dx + dy * e.dy) < 0.93 * d) continue;
        int k = (int)((std::atan2(dy, dx) + kPi) / (2 * kPi) * kBins);
        k = std::min(kBins - 1, std::max(0, k));
        const int ri = (int)std::lround(d - rMin) + 1;
        for (int q = std::max(0, ri - 1); q <= std::min(nr - 1, ri + 1); ++q) cov[(size_t)q * kBins + k] = 1;
        if (ri >= 0 && ri < nr) str[ri] += e.m;
      }
      std::vector<double> c(nr, 0);
      double cmax = 0;
      for (int q = 0; q < nr; ++q) {
        int n = 0;
        for (int k = 0; k < kBins; ++k) n += cov[(size_t)q * kBins + k];
        c[q] = (double)n / kBins;
        cmax = std::max(cmax, c[q]);
      }
      if (cmax < 0.3) break;
      int pick = -1;
      if (outermost) {
        for (int q = nr - 1; q >= 0; --q)
          if (c[q] >= 0.82 * cmax && c[q] >= 0.45) {
            pick = q;
            // tepe noktasına in
            while (pick > 0 && c[pick - 1] > c[pick]) --pick;
            break;
          }
      } else {
        for (int q = 0; q < nr; ++q)
          if (pick < 0 || c[q] > c[pick]) pick = q;
      }
      if (pick < 0) break;
      const double r = rMin + pick - 1;
      std::vector<double> xs, ys;
      for (const E& e : edges) {
        const double dx = e.x - cx, dy = e.y - cy, d = std::hypot(dx, dy);
        if (std::fabs(d - r) > (refine ? 2.2 : 3.5)) continue;
        if (std::fabs(dx * e.dx + dy * e.dy) < 0.9 * d) continue;
        xs.push_back(e.x);
        ys.push_back(e.y);
      }
      double fx, fy, fr, rms;
      if (xs.size() < 10 || !FitCircleLsq(xs, ys, nullptr, fx, fy, fr, &rms, 8, 0.2)) break;
      if (std::hypot(fx - cx, fy - cy) > 8 || fr < rMin - 2 || fr > rMax + 2) break;
      cx = fx;
      cy = fy;
      bestHit = {fx, fy, fr, c[pick], str[pick]};
    }
    if (bestHit.r <= 0 || bestHit.coverage < minCoverage) continue;
    bool dup = false;
    for (const HoughHit& h : hits)
      if (std::hypot(h.cx - bestHit.cx, h.cy - bestHit.cy) < 0.25 * h.r + 2 && std::fabs(h.r - bestHit.r) < 0.12 * h.r + 2)
        dup = true;
    if (!dup) hits.push_back(bestHit);
  }
  return hits;
}

// Verilen kaba daire çevresinde ışın ışın alt piksel kenar arar.
// window: yarıçapın +- aralığı (piksel). Dönüşte elips parametreleri doldurulur.
bool RefineCircleEdge(const Plane& p, double& cx, double& cy, double& r, double window, int rays,
                      double sigma, CoinFit& out) {
  std::vector<double> th, rd, ct, wd, ax, ay;
  double e2c = 0, e2s = 0;
  double scale = 1;
  for (int pass = 0; pass < 3; ++pass) {
    th.clear();
    rd.clear();
    ct.clear();
    wd.clear();
    ax.clear();
    ay.clear();
    const double win = pass == 0 ? window : std::max(3.0, window * 0.6);
    const int m = std::max(6, (int)std::ceil(win * 2));  // 0.5 px adım
    std::vector<double> prof(2 * m + 1), g(2 * m + 1);
    for (int k = 0; k < rays; ++k) {
      const double a = 2 * kPi * k / rays, c = std::cos(a), s = std::sin(a);
      const double base = r + e2c * std::cos(2 * a) + e2s * std::sin(2 * a);
      const double da = 0.75 / std::max(4.0, r);  // teğet yönünde küçük ortalama
      if (cx + (base + win) * c < 1 || cx + (base + win) * c > p.w - 2 || cy + (base + win) * s < 1 ||
          cy + (base + win) * s > p.h - 2)
        continue;
      for (int i = -m; i <= m; ++i) {
        const double q = base + i * 0.5;
        double v = 0;
        for (int t = -1; t <= 1; ++t) v += p.Sample(cx + q * std::cos(a + t * da), cy + q * std::sin(a + t * da));
        prof[i + m] = v / 3;
      }
      // Gauss türevi (sigma, 0.5 px örnekleme)
      const int hr = std::max(2, (int)std::ceil(sigma * 2 * 2.5));
      double gmax = 0;
      for (int i = 0; i <= 2 * m; ++i) {
        double sum = 0, nn = 0;
        for (int t = -hr; t <= hr; ++t) {
          const double u = t * 0.5 / sigma, w = u * std::exp(-0.5 * u * u);
          sum += w * prof[std::min(2 * m, std::max(0, i + t))];
          nn += w * t * 0.5;
        }
        g[i] = sum / nn;  // birim: gri / piksel
        if (i >= 2 && i <= 2 * m - 2) gmax = std::max(gmax, std::fabs(g[i]));
      }
      if (gmax < 0.8) continue;
      // En dıştaki güçlü tepe
      int best = -1;
      for (int i = 2 * m - 2; i >= 2; --i) {
        const double v = std::fabs(g[i]);
        if (v >= std::fabs(g[i - 1]) && v >= std::fabs(g[i + 1]) && v > (pass == 0 ? 0.55 : 0.45) * gmax) {
          best = i;
          break;
        }
      }
      if (best < 0) continue;
      const double y0 = std::fabs(g[best - 1]), y1 = std::fabs(g[best]), y2 = std::fabs(g[best + 1]);
      const double den = y0 - 2 * y1 + y2;
      const double off = std::fabs(den) > 1e-9 ? Clamp(0.5 * (y0 - y2) / den, -0.5, 0.5) : 0;
      th.push_back(a);
      rd.push_back(base + (best - m + off) * 0.5);
      ax.push_back(cx + rd.back() * c);
      ay.push_back(cy + rd.back() * s);
      // Basamak: tepenin iki yanındaki seviye farkı
      const int far = std::max(2, (int)std::lround(2 * (2.0 + 2 * sigma)));
      const double step = std::fabs(prof[std::min(2 * m, best + far)] - prof[std::max(0, best - far)]);
      ct.push_back(step);
      wd.push_back(step / std::max(1e-6, y1));
    }
    if ((int)th.size() < rays / 3) return false;
    // r(θ) = r0 + a cos θ + b sin θ + c cos 2θ + d sin 2θ, dayanıklı
    std::vector<double> sol = {Median(rd), 0, 0, e2c, e2s};
    for (int it = 0; it < 12; ++it) {
      std::vector<double> ab(th.size());
      for (size_t i = 0; i < th.size(); ++i)
        ab[i] = std::fabs(rd[i] - (sol[0] + sol[1] * std::cos(th[i]) + sol[2] * std::sin(th[i]) +
                                   sol[3] * std::cos(2 * th[i]) + sol[4] * std::sin(2 * th[i])));
      scale = std::max(0.12, 1.4826 * Median(ab));
      std::vector<double> A(25, 0), b(5, 0);
      for (size_t i = 0; i < th.size(); ++i) {
        const double u = ab[i] / (3.5 * scale);
        if (u >= 1) continue;
        const double w = Sq(1 - u * u);
        const double j[5] = {1, std::cos(th[i]), std::sin(th[i]), std::cos(2 * th[i]), std::sin(2 * th[i])};
        for (int q = 0; q < 5; ++q) {
          for (int k = 0; k < 5; ++k) A[q * 5 + k] += w * j[q] * j[k];
          b[q] += w * j[q] * rd[i];
        }
      }
      if (!Solve(A, b, 5)) return false;
      sol = b;
    }
    if (std::hypot(sol[1], sol[2]) > window * 1.5 + 2) return false;
    cx += sol[1];
    cy += sol[2];
    r = sol[0];
    e2c = sol[3];
    e2s = sol[4];
    if (r < 2) return false;
  }
  out.edge.clear();
  std::vector<double> cts, wds;
  std::vector<uint8_t> bin(72, 0);
  double e = 0;
  int in = 0;
  for (size_t i = 0; i < th.size(); ++i) {
    const double t = std::atan2(ay[i] - cy, ax[i] - cx);
    const double d = std::hypot(ax[i] - cx, ay[i] - cy) - (r + e2c * std::cos(2 * t) + e2s * std::sin(2 * t));
    if (std::fabs(d) > 3.5 * scale + 0.5) continue;
    out.edge.push_back(ax[i]);
    out.edge.push_back(ay[i]);
    e += d * d;
    ++in;
    cts.push_back(ct[i]);
    wds.push_back(wd[i]);
    bin[std::min(71, (int)(th[i] / (2 * kPi) * 72))] = 1;
  }
  if (in < rays / 3) return false;
  out.cx = cx;
  out.cy = cy;
  const double ec = std::hypot(e2c, e2s);
  out.a = r + ec;
  out.b = r - ec;
  out.angle = 0.5 * std::atan2(e2s, e2c);
  out.rms = std::sqrt(e / in);
  out.coverage = std::accumulate(bin.begin(), bin.end(), 0) / 72.0;
  out.contrast = Median(cts);
  out.blur = Median(wds);
  out.ok = true;
  return true;
}

CoinFit FindCoinImpl(GraySource src, double hx, double hy, double hr, int maxCrop, int rays) {
  CoinFit best;
  std::vector<double> radii;
  if (hr > 0) {
    radii.push_back(hr);
  } else {
    const double m = std::min(src.w, src.h);
    for (double r = 0.022 * m; r < 0.17 * m; r *= 1.55) radii.push_back(r);
  }
  double bestScore = -1;
  std::vector<std::pair<CoinFit, double>> cands;
  for (int chn = -1; chn < (src.bpp == 1 ? 0 : 3); ++chn) {
  if (chn == 1) continue;  // yeşil zaten parlaklığa çok yakın
  src.channel = chn;
  for (double R : radii) {
    const double lo = hr > 0 ? 0.6 : 0.78, hi = hr > 0 ? 1.6 : 1.3;
    const double reach = hr > 0 ? 1.0 * R : 0.95 * R;  // merkez kılavuzdan en çok bu kadar uzakta
    GrayCrop c = MakeCrop(src, hx, hy, R * (hi + (hr > 0 ? 1.0 : 0.95)) + 4, maxCrop);
    Plane sm = c.p;
    GaussianBlur(sm, 1.2);
    const double k = 1.0 / c.step;
    const auto hits = HoughCircles(sm, nullptr, std::max(5.0, R * lo * k), R * hi * k, c.DstX(hx), c.DstY(hy),
                                   reach * k, 3, 0.42, true);
    for (const HoughHit& h : hits) {
      // Tam çözünürlükte (en çok ~900 px pencere) incelt
      const double fr = h.r * c.step;
      GrayCrop f = MakeCrop(src, c.SrcX(h.cx), c.SrcY(h.cy), fr * 1.25 + 8, maxCrop * 3);
      double x = f.DstX(c.SrcX(h.cx)), y = f.DstY(c.SrcY(h.cy)), r = fr / f.step;
      GaussianBlur(f.p, 0.6);
      // Kaba arama eş merkezli bir halkayı (kenar kabartması, çift renk) bulmuş olabilir:
      // biraz dışarıdan da dene
      for (double grow : {1.0, 1.075}) {
        CoinFit fit;
        double X = x, Y = y, RR = r * grow;
        const double win = Clamp(0.07 * r, 3.0, 14.0);
        if (!RefineCircleEdge(f.p, X, Y, RR, win, rays, 1.2, fit)) continue;
        if (fit.b / fit.a < 0.78 || fit.coverage < 0.5) continue;
        const double prox = 1 - 0.35 * std::min(1.0, std::hypot(c.SrcX(h.cx) - hx, c.SrcY(h.cy) - hy) / (R * 1.2));
        CoinFit g = fit;
        g.cx = f.SrcX(fit.cx);
        g.cy = f.SrcY(fit.cy);
        g.a = fit.a * f.step;
        g.b = fit.b * f.step;
        g.rms = fit.rms * f.step;
        g.blur = fit.blur * f.step;
        for (size_t i = 0; i < g.edge.size(); i += 2) {
          g.edge[i] = f.SrcX(fit.edge[i]);
          g.edge[i + 1] = f.SrcY(fit.edge[i + 1]);
        }
        const double score = fit.coverage * prox * fit.contrast / (fit.contrast + 45) / (1 + 14 * fit.rms / std::max(6.0, fit.a));
        cands.push_back({g, score});
        bestScore = std::max(bestScore, score);
      }
    }
  }
  }
  // Yeterince iyi (ve en az en iyisi kadar düzgün) adaylardan en büyüğü paranın dış kenarıdır
  double ba = 0, brms = 1e9;
  for (const auto& c : cands)
    if (c.second > 0.55 * bestScore) brms = std::min(brms, c.first.rms);
  for (const auto& c : cands)
    if (c.second > 0.55 * bestScore && c.first.rms < 2.2 * brms + 0.004 * c.first.a && c.first.a > ba) {
      ba = c.first.a;
      best = c.first;
    }
  // Aynı kenarı bulan adaylardan en iyisi
  double bs = 0;
  for (const auto& c : cands)
    if (c.first.a > 0.985 * ba && c.second > bs) {
      bs = c.second;
      best = c.first;
    }
  best.ok = bestScore > 0.1 && best.coverage > 0.55 && best.contrast > 8;
  return best;
}

}  // namespace

CoinFit FindCoin(const ImageView& img, double hx, double hy, double hr) {
  const GraySource s{img.data, img.w, img.h, img.stride, 4, -1};
  return FindCoinImpl(s, hx, hy, hr, 360, 240);
}

CoinFit FindCoinGray(const uint8_t* y, int w, int h, int stride, double hx, double hy, double hr) {
  const GraySource s{y, w, h, stride, 1, -1};
  return FindCoinImpl(s, hx, hy, hr, 220, 96);
}

Quality MeasureQuality(const ImageView& img) {
  Quality q;
  const int st = std::max(1, std::min(img.w, img.h) / 300);
  double n = 0, clip = 0;
  std::vector<double> lum;
  for (int y = 0; y < img.h; y += st)
    for (int x = 0; x < img.w; x += st) {
      const uint8_t* p = img.data + (size_t)y * img.stride + 4 * (size_t)x;
      lum.push_back(0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]);
      clip += p[0] > 251 && p[1] > 251 && p[2] > 251;
      n += 1;
    }
  // Ortalama değil parlak uç: koyu masa ve koyu parça, ışık yeterliyken "karanlık" sayılmasın
  q.brightness = Percentile(std::move(lum), 0.99);
  q.clipped = clip / n;
  return q;
}

// ---------------------------------------------------------------- duruş

namespace {

struct Frame {
  double n[3], e1[3], e2[3];
};

Frame MakeFrame(const double* n) {
  Frame f;
  const double l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
  for (int i = 0; i < 3; ++i) f.n[i] = n[i] / l;
  const double d = f.n[0];
  double e[3] = {1 - d * f.n[0], -d * f.n[1], -d * f.n[2]};
  const double m = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
  for (int i = 0; i < 3; ++i) f.e1[i] = e[i] / m;
  f.e2[0] = f.e1[1] * f.n[2] - f.e1[2] * f.n[1];
  f.e2[1] = f.e1[2] * f.n[0] - f.e1[0] * f.n[2];
  f.e2[2] = f.e1[0] * f.n[1] - f.e1[1] * f.n[0];
  return f;
}

// Piksel -> yükseklik H'deki düzlem (mm)
bool ToPlane(const Pose& p, const Frame& f, double H, double u, double v, double& x, double& y) {
  const double d[3] = {(u - p.cx) / p.f, (v - p.cy) / p.f, 1};
  const double k = d[0] * f.n[0] + d[1] * f.n[1] + d[2] * f.n[2];
  if (k > -1e-3) return false;
  const double l = -H / k;
  x = l * (d[0] * f.e1[0] + d[1] * f.e1[1] + d[2] * f.e1[2]);
  y = l * (d[0] * f.e2[0] + d[1] * f.e2[1] + d[2] * f.e2[2]);
  return true;
}

}  // namespace

Pose SolvePose(const CoinFit& coin, double coinDiameter, double coinThickness, double focalPx,
               int imgW, int imgH, const double* up) {
  Pose p;
  if (!coin.ok || coinDiameter <= 0) return p;
  p.f = focalPx > 0 ? focalPx : 0.78 * std::max(imgW, imgH);
  p.cx = 0.5 * (imgW - 1);
  p.cy = 0.5 * (imgH - 1);
  double n[3] = {0, 0, -1};
  if (up) {
    const double l = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    if (l > 1e-6) {
      n[0] = up[0] / l;
      n[1] = -up[1] / l;
      n[2] = -up[2] / l;
      p.tiltSigma = 0.6;
    }
  }
  if (n[2] > -0.5) return p;  // 60 dereceden fazla eğik
  for (int i = 0; i < 3; ++i) p.n[i] = n[i];
  p.tiltDeg = std::acos(Clamp(-n[2], -1, 1)) / kDeg;
  const Frame f = MakeFrame(p.n);
  std::vector<double> x, y, w;
  double ccx, ccy;
  if (!ToPlane(p, f, 1, coin.cx, coin.cy, ccx, ccy)) return p;
  const double cd = std::max(1e-9, std::hypot(ccx, ccy));
  for (size_t i = 0; i + 1 < coin.edge.size(); i += 2) {
    double a, b;
    if (!ToPlane(p, f, 1, coin.edge[i], coin.edge[i + 1], a, b)) continue;
    x.push_back(a);
    y.push_back(b);
    // Paranın kamera ayağına bakan yanında yan yüzü de görünür: oradaki en dış kenar paranın
    // alt kenarıdır ve daireyi büyük gösterir. Bu yandaki noktalar az ağırlık alır.
    const double q = ((a - ccx) * ccx + (b - ccy) * ccy) / (cd * std::hypot(a - ccx, b - ccy));
    const double side = cd * coinThickness;  // ~ kayma (H = 1 düzleminde mm·birim)
    w.push_back(q > -0.1 || side < 1e-9 ? 1.0 : 0.04);
  }
  if (x.size() < 24) return p;
  double cx, cy, r, rms;
  const double px = 1.0 / p.f;  // H = 1 düzleminde bir piksel
  if (!FitCircleLsq(x, y, &w, cx, cy, r, &rms, 20, 0.12 * px)) return p;
  const double Htop = 0.5 * coinDiameter / r;
  p.height = Htop + coinThickness;
  // Paranın masadaki yeri (üst yüz merkezi, düşey izdüşüm)
  p.coinX = cx * Htop;
  p.coinY = cy * Htop;
  const double rp = r * p.f;  // yaklaşık yarıçap (piksel)
  // Kenar bulma: ölçüm gürültüsü + sistematik (paranın pahı, bulanıklık) payı
  const double sEdge = std::hypot(rms * p.f / std::sqrt(std::max(8.0, x.size() / 6.0)), 0.16 + 0.03 * coin.blur) / rp;
  p.coinError = 1.64 * std::hypot(sEdge, 0.04 / (0.5 * coinDiameter));
  p.ok = std::isfinite(p.height) && p.height > 20 && p.height < 5000;
  return p;
}

bool Rectify(const ImageView& img, const Pose& pose, double coinDiameter, double rot, int maxPx,
             Rectified& out) {
  if (!pose.ok) return false;
  const Frame f = MakeFrame(pose.n);
  const double c = std::cos(rot), s = std::sin(rot);
  double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
  const int kS = 24;
  for (int k = 0; k <= kS; ++k)
    for (int side = 0; side < 4; ++side) {
      const double t = (double)k / kS;
      const double u = side == 0 ? t * (img.w - 1) : side == 1 ? img.w - 1 : side == 2 ? t * (img.w - 1) : 0;
      const double v = side == 0 ? 0 : side == 1 ? t * (img.h - 1) : side == 2 ? img.h - 1 : t * (img.h - 1);
      double X, Y;
      if (!ToPlane(pose, f, pose.height, u, v, X, Y)) return false;
      const double rx = c * X + s * Y, ry = -s * X + c * Y;
      x0 = std::min(x0, rx);
      x1 = std::max(x1, rx);
      y0 = std::min(y0, ry);
      y1 = std::max(y1, ry);
    }
  const double native = pose.height / pose.f;  // tam altta mm / piksel
  double mm = native;
  const double span = std::max(x1 - x0, y1 - y0);
  if (span / mm > maxPx) mm = span / maxPx;
  out.mm = mm;
  out.rot = rot;
  out.x0 = x0;
  out.y0 = y0;
  out.w = std::max(16, (int)std::floor((x1 - x0) / mm) + 1);
  out.h = std::max(16, (int)std::floor((y1 - y0) / mm) + 1);
  out.rgba.assign((size_t)out.w * out.h * 4, 0);
  const int ss = mm > 1.6 * native ? 2 : 1;  // küçültürken hafif süper örnekleme
  const double H = pose.height;
  for (int j = 0; j < out.h; ++j) {
    uint8_t* dst = &out.rgba[(size_t)j * out.w * 4];
    for (int i = 0; i < out.w; ++i, dst += 4) {
      double acc[3] = {0, 0, 0};
      int cnt = 0;
      for (int b = 0; b < ss; ++b)
        for (int a = 0; a < ss; ++a) {
          const double ox = ss == 1 ? 0 : (a - 0.5) * 0.5, oy = ss == 1 ? 0 : (b - 0.5) * 0.5;
          const double rx = x0 + (i + ox) * mm, ry = y0 + (j + oy) * mm;
          const double X = c * rx - s * ry, Y = s * rx + c * ry;
          const double px = -H * f.n[0] + X * f.e1[0] + Y * f.e2[0];
          const double py = -H * f.n[1] + X * f.e1[1] + Y * f.e2[1];
          const double pz = -H * f.n[2] + X * f.e1[2] + Y * f.e2[2];
          if (pz <= 1e-6) continue;
          const double u = pose.f * px / pz + pose.cx, v = pose.f * py / pz + pose.cy;
          if (u < 0 || v < 0 || u > img.w - 1.001 || v > img.h - 1.001) continue;
          const int iu = (int)u, iv = (int)v;
          const double fu = u - iu, fv = v - iv;
          const uint8_t* q = img.data + (size_t)iv * img.stride + 4 * (size_t)iu;
          const uint8_t* q2 = q + img.stride;
          for (int k = 0; k < 3; ++k)
            acc[k] += (q[k] * (1 - fu) + q[k + 4] * fu) * (1 - fv) + (q2[k] * (1 - fu) + q2[k + 4] * fu) * fv;
          ++cnt;
        }
      if (!cnt) continue;
      for (int k = 0; k < 3; ++k) dst[k] = (uint8_t)std::lround(acc[k] / cnt);
      dst[3] = 255;
    }
  }
  const double rx = c * pose.coinX + s * pose.coinY, ry = -s * pose.coinX + c * pose.coinY;
  out.coinX = (rx - x0) / mm;
  out.coinY = (ry - y0) / mm;
  out.coinR = 0.5 * coinDiameter / mm;
  out.footX = -x0 / mm;
  out.footY = -y0 / mm;
  return true;
}

// ---------------------------------------------------------------- ayırma

namespace {

struct Rgb {
  double v[3];
};

inline bool SampleRgb(const ImageView& im, double x, double y, double* out) {
  if (x < 0 || y < 0 || x > im.w - 1.001 || y > im.h - 1.001) return false;
  const int ix = (int)x, iy = (int)y;
  const double fx = x - ix, fy = y - iy;
  const uint8_t* p = im.data + (size_t)iy * im.stride + 4 * (size_t)ix;
  const uint8_t* q = p + im.stride;
  if (p[3] < 200 || p[7] < 200 || q[3] < 200 || q[7] < 200) return false;
  for (int k = 0; k < 3; ++k)
    out[k] = (p[k] * (1 - fx) + p[k + 4] * fx) * (1 - fy) + (q[k] * (1 - fx) + q[k + 4] * fx) * fy;
  return true;
}

void Morph(std::vector<uint8_t>& m, int w, int h, int r, bool dilate) {
  // Ayrık (yatay + dikey) kare yapı elemanı
  std::vector<uint8_t> t(m.size());
  const uint8_t hit = dilate ? 1 : 0;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint8_t v = 1 - hit;
      for (int i = std::max(0, x - r); i <= std::min(w - 1, x + r); ++i)
        if (m[(size_t)y * w + i] == hit) {
          v = hit;
          break;
        }
      t[(size_t)y * w + x] = v;
    }
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint8_t v = 1 - hit;
      for (int j = std::max(0, y - r); j <= std::min(h - 1, y + r); ++j)
        if (t[(size_t)j * w + x] == hit) {
          v = hit;
          break;
        }
      m[(size_t)y * w + x] = v;
    }
}

struct Component {
  int area = 0;
  double sx = 0, sy = 0;
  int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
  bool border = false;
};

// value'ya eşit pikselleri etiketler (8 komşu: eight).
std::vector<int> Label(const std::vector<uint8_t>& m, int w, int h, uint8_t value, bool eight,
                       std::vector<Component>& comps) {
  std::vector<int> lab(m.size(), -1);
  std::vector<int> stack;
  for (int i0 = 0; i0 < (int)m.size(); ++i0) {
    if (m[i0] != value || lab[i0] >= 0) continue;
    const int id = (int)comps.size();
    comps.emplace_back();
    Component& c = comps.back();
    lab[i0] = id;
    stack.push_back(i0);
    while (!stack.empty()) {
      const int i = stack.back();
      stack.pop_back();
      const int x = i % w, y = i / w;
      c.area++;
      c.sx += x;
      c.sy += y;
      c.x0 = std::min(c.x0, x);
      c.x1 = std::max(c.x1, x);
      c.y0 = std::min(c.y0, y);
      c.y1 = std::max(c.y1, y);
      if (x == 0 || y == 0 || x == w - 1 || y == h - 1) c.border = true;
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          if ((!dx && !dy) || (!eight && dx && dy)) continue;
          const int X = x + dx, Y = y + dy;
          if (X < 0 || Y < 0 || X >= w || Y >= h) continue;
          const int j = Y * w + X;
          if (m[j] != value || lab[j] >= 0) continue;
          lab[j] = id;
          stack.push_back(j);
        }
    }
  }
  return lab;
}

// İkili maskenin sınırları (piksel merkezleri ızgarasında; kenar yeri f alanından ara değerle).
// Malzeme sol tarafta kalacak yönde (y aşağı iken dış kontur saat yönünün tersine görünür).
std::vector<std::vector<double>> TraceMask(const std::vector<uint8_t>& m, const Plane& f, double thr,
                                           int w, int h) {
  auto in = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && m[(size_t)y * w + x]; };
  const int W = w + 2;
  auto hid = [&](int x, int y) { return 2 * ((y + 1) * W + (x + 1)); };      // (x,y)-(x+1,y)
  auto vid = [&](int x, int y) { return 2 * ((y + 1) * W + (x + 1)) + 1; };  // (x,y)-(x,y+1)
  std::vector<int> next((size_t)2 * W * (h + 2) + 2, -1);
  std::vector<int> starts;
  for (int y = -1; y < h; ++y)
    for (int x = -1; x < w; ++x) {
      const int a = in(x, y), b = in(x + 1, y), c = in(x + 1, y + 1), d = in(x, y + 1);
      const int k = a | b << 1 | c << 2 | d << 3;
      if (k == 0 || k == 15) continue;
      const int T = hid(x, y), R = vid(x + 1, y), B = hid(x, y + 1), L = vid(x, y);
      auto seg = [&](int p, int q) {
        next[p] = q;
        starts.push_back(p);
      };
      // Yön: malzeme sağda kalacak (y aşağı) — tutarlı olması yeterli
      switch (k) {
        case 1: seg(T, L); break;
        case 2: seg(R, T); break;
        case 3: seg(R, L); break;
        case 4: seg(B, R); break;
        case 5: seg(T, L); seg(B, R); break;
        case 6: seg(B, T); break;
        case 7: seg(B, L); break;
        case 8: seg(L, B); break;
        case 9: seg(T, B); break;
        case 10: seg(R, T); seg(L, B); break;
        case 11: seg(R, B); break;
        case 12: seg(L, R); break;
        case 13: seg(T, R); break;
        case 14: seg(L, T); break;
      }
    }
  std::vector<uint8_t> seen(next.size(), 0);
  std::vector<std::vector<double>> loops;
  for (int s : starts) {
    if (seen[s]) continue;
    std::vector<double> pts;
    int e = s;
    while (e >= 0 && !seen[e]) {
      seen[e] = 1;
      const int q = e / 2, x = q % W - 1, y = q / W - 1;
      const int x2 = e & 1 ? x : x + 1, y2 = e & 1 ? y + 1 : y;
      double t = 0.5;
      if (x >= 0 && y >= 0 && x2 < w && y2 < h) {
        const double a = f.at(x, y) - thr, b = f.at(x2, y2) - thr;
        const bool ia = in(x, y), ib = in(x2, y2);
        if (ia != ib && (a > 0) == ia && (b > 0) == ib && std::fabs(a - b) > 1e-6) t = Clamp(a / (a - b), 0.02, 0.98);
      }
      pts.push_back(x + t * (x2 - x));
      pts.push_back(y + t * (y2 - y));
      e = next[e];
    }
    if (pts.size() >= 12) loops.push_back(std::move(pts));
  }
  return loops;
}

double SignedArea(const std::vector<double>& p) {
  double a = 0;
  const size_t n = p.size() / 2;
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    a += p[2 * i] * p[2 * j + 1] - p[2 * j] * p[2 * i + 1];
  }
  return a / 2;
}

double Perimeter(const std::vector<double>& p) {
  double a = 0;
  const size_t n = p.size() / 2;
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    a += std::hypot(p[2 * j] - p[2 * i], p[2 * j + 1] - p[2 * i + 1]);
  }
  return a;
}

std::vector<double> Resample(const std::vector<double>& p, int n) {
  std::vector<double> out;
  const size_t m = p.size() / 2;
  if (m < 2) return p;
  const double L = Perimeter(p);
  out.reserve(2 * n);
  size_t i = 0;
  double acc = 0;
  double sl = std::hypot(p[2] - p[0], p[3] - p[1]);
  for (int k = 0; k < n; ++k) {
    const double t = L * k / n;
    while (acc + sl < t && i + 1 < m) {
      acc += sl;
      ++i;
      const size_t j = (i + 1) % m;
      sl = std::hypot(p[2 * j] - p[2 * i], p[2 * j + 1] - p[2 * i + 1]);
    }
    const size_t j = (i + 1) % m;
    const double u = sl > 1e-12 ? Clamp((t - acc) / sl, 0, 1) : 0;
    out.push_back(p[2 * i] + u * (p[2 * j] - p[2 * i]));
    out.push_back(p[2 * i + 1] + u * (p[2 * j + 1] - p[2 * i + 1]));
  }
  return out;
}

// Dairesel kayan ortalama (yarı genişlik r örnek)
std::vector<double> SmoothLoop(const std::vector<double>& p, int r) {
  const int n = (int)p.size() / 2;
  std::vector<double> o(p.size());
  for (int i = 0; i < n; ++i) {
    double x = 0, y = 0;
    for (int k = -r; k <= r; ++k) {
      const int j = ((i + k) % n + n) % n;
      x += p[2 * j];
      y += p[2 * j + 1];
    }
    o[2 * i] = x / (2 * r + 1);
    o[2 * i + 1] = y / (2 * r + 1);
  }
  return o;
}

// Kontur noktalarını tam çözünürlükte, normal boyunca en dik geçişe taşır.
void RefineLoop(const ImageView& im, std::vector<double>& p, bool materialRight, double reach, double* contrast) {
  const double L = Perimeter(p);
  const int n = (int)Clamp(L / 1.8, 24, 6000);
  p = Resample(p, n);
  const std::vector<double> s = SmoothLoop(p, 2);
  const int m = (int)std::ceil(reach * 2);
  const int ext = 5;  // seviye ölçmek için kenarlardan taşma (0.5 px)
  std::vector<double> off(n, 0);
  std::vector<uint8_t> good(n, 0);
  std::vector<double> steps;
  const int M = m + ext;
  std::vector<std::array<double, 3>> prof(2 * M + 1);
  std::vector<double> g(2 * M + 1), q(2 * M + 1);
  for (int i = 0; i < n; ++i) {
    const int a = (i + n - 3) % n, b = (i + 3) % n;
    double tx = s[2 * b] - s[2 * a], ty = s[2 * b + 1] - s[2 * a + 1];
    const double l = std::hypot(tx, ty);
    if (l < 1e-9) continue;
    tx /= l;
    ty /= l;
    // İçeriye bakan normal
    double nx = materialRight ? -ty : ty, ny = materialRight ? tx : -tx;
    bool ok = true;
    for (int k = -M; k <= M && ok; ++k) {
      std::array<double, 3> v{0, 0, 0};
      for (int t = -1; t <= 1 && ok; ++t) {
        double c[3];
        ok = SampleRgb(im, p[2 * i] + 0.5 * k * nx + t * 1.2 * tx, p[2 * i + 1] + 0.5 * k * ny + t * 1.2 * ty, c);
        if (ok)
          for (int z = 0; z < 3; ++z) v[z] += c[z] / 3;
      }
      prof[k + M] = v;
    }
    if (!ok) continue;
    // Dış ve iç renk farkı doğrultusuna izdüşür
    double d[3] = {0, 0, 0};
    for (int k = 0; k < ext; ++k)
      for (int z = 0; z < 3; ++z) d[z] += (prof[2 * M - k][z] - prof[k][z]) / ext;
    const double dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (dl < 6) continue;
    for (int k = 0; k <= 2 * M; ++k) q[k] = (prof[k][0] * d[0] + prof[k][1] * d[1] + prof[k][2] * d[2]) / dl;
    const double sig = 1.1;
    double gm = 0;
    const int hr = 6;
    for (int k = 0; k <= 2 * M; ++k) {
      double sum = 0, nn = 0;
      for (int t = -hr; t <= hr; ++t) {
        const double u = 0.5 * t / sig, w = u * std::exp(-0.5 * u * u);
        sum += w * q[std::min(2 * M, std::max(0, k + t))];
        nn += w * 0.5 * t;
      }
      g[k] = sum / nn;
      if (k >= ext && k <= 2 * M - ext) gm = std::max(gm, g[k]);
    }
    if (gm < 1.0) continue;
    // Zeminden parçaya doğru ilk belirgin geçiş: yan yüz görünen kenarda hep alt ayrıt seçilir
    // (gölge yumuşak olduğu için eşiği geçemez).
    int best = -1;
    for (int k = ext; k <= 2 * M - ext && best < 0; ++k)
      if (g[k] >= 0.42 * gm && g[k] >= g[k - 1] && g[k] >= g[k + 1]) best = k;
    if (best < 0) continue;
    const double den = g[best - 1] - 2 * g[best] + g[best + 1];
    const double o = std::fabs(den) > 1e-9 ? Clamp(0.5 * (g[best - 1] - g[best + 1]) / den, -0.5, 0.5) : 0;
    off[i] = 0.5 * (best - M + o);
    good[i] = 1;
    steps.push_back(dl);
  }
  // Ortanca süzgeç: tek tük yanlış kenarı at
  std::vector<double> o2(n, 0);
  for (int i = 0; i < n; ++i) {
    std::vector<double> v;
    for (int k = -6; k <= 6; ++k) {
      const int j = ((i + k) % n + n) % n;
      if (good[j]) v.push_back(off[j]);
    }
    if (v.empty()) continue;
    const double md = Median(v);
    o2[i] = good[i] && std::fabs(off[i] - md) < 0.6 ? off[i] : md;
  }
  std::vector<double> r(p.size());
  for (int i = 0; i < n; ++i) {
    const int a = (i + n - 3) % n, b = (i + 3) % n;
    double tx = s[2 * b] - s[2 * a], ty = s[2 * b + 1] - s[2 * a + 1];
    const double l = std::max(1e-9, std::hypot(tx, ty));
    tx /= l;
    ty /= l;
    const double nx = materialRight ? -ty : ty, ny = materialRight ? tx : -tx;
    r[2 * i] = p[2 * i] + o2[i] * nx;
    r[2 * i + 1] = p[2 * i + 1] + o2[i] * ny;
  }
  p = r;
  if (contrast) *contrast = Median(steps);
}

// Kenar doğrultusu (rad, -45..45): 90 derece kalanına göre ağırlıklı en yoğun açı
double DominantAngle(const std::vector<double>& p0) {
  const double L = Perimeter(p0);
  const int n = (int)Clamp(L / 3, 40, 3000);
  const std::vector<double> p = SmoothLoop(Resample(p0, n), 2);
  std::vector<double> hist(360, 0), ang(n);
  const int k = std::max(3, n / 120);
  for (int i = 0; i < n; ++i) {
    const int a = (i + n - k) % n, b = (i + k) % n;
    double t = std::atan2(p[2 * b + 1] - p[2 * a + 1], p[2 * b] - p[2 * a]) / kDeg;
    t = std::fmod(std::fmod(t, 90) + 90, 90);
    ang[i] = t;
    hist[(int)(t * 4) % 360] += 1;
  }
  int best = 0;
  double bv = -1;
  for (int i = 0; i < 360; ++i) {
    double v = 0;
    for (int d = -3; d <= 3; ++d) v += hist[(i + d + 360) % 360] * (4 - std::abs(d));
    if (v > bv) {
      bv = v;
      best = i;
    }
  }
  const double c = (best + 0.5) / 4;
  double s = 0, w = 0;
  for (double t : ang) {
    double d = t - c;
    if (d > 45) d -= 90;
    if (d < -45) d += 90;
    if (std::fabs(d) < 1.5) {
      s += d;
      w += 1;
    }
  }
  if (w < 0.16 * n) return 0;  // belirgin doğrultu yok (yuvarlak parça)
  double r = c + s / w;
  if (r > 45) r -= 90;
  return r * kDeg;
}

}  // namespace

// Seçilen bölgenin bir kısmı gölge mi? Öyleyse parçayı gölgeden ayıran yeni eşik, değilse 0.
template <class Model>
double ShadowThreshold(const Plane* ch, const std::vector<int>& lab, int pick, int w, int h, const Model& model) {
  std::vector<double> hist(100, 0);
  std::vector<float> ratio((size_t)w * h, -1);
  double bgSum = 0, n = 0;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      if (lab[(size_t)y * w + x] != pick) continue;
      const double b = std::max(1.0, model(0, x, y)), r = ch[0].at(x, y) / b;
      ratio[(size_t)y * w + x] = (float)r;
      hist[(int)Clamp(r * 100, 0, 99)] += 1;
      bgSum += b;
      n += 1;
    }
  if (n < 200 || bgSum / n < 70) return 0;  // koyu zeminde gölge seçilmez
  double sum = 0, wb = 0, sb = 0, best = -1, m1 = 0, m2 = 0, f = 0, var = 0;
  for (int i = 0; i < 100; ++i) sum += i * hist[i];
  for (int i = 0; i < 100; ++i) var += hist[i] * Sq(i - sum / n);
  for (int i = 0; i < 99; ++i) {
    wb += hist[i];
    sb += i * hist[i];
    if (wb < 1 || n - wb < 1) continue;
    const double a = sb / wb, b = (sum - sb) / (n - wb), v = wb * (n - wb) / n * Sq(a - b);
    if (v > best) best = v, m1 = a / 100, m2 = b / 100, f = wb / n;
  }
  if (var <= 0 || best / var < 0.72 || m2 - m1 < 0.17 || m2 < 0.42 || m2 > 0.97 || f < 0.25 || f > 0.985) return 0;
  const double cut = 0.5 * (m1 + m2);
  // Açık sınıf: zemin renginin koyulaşmışı mı, koyu bölgenin dışında ve tek yanında mı?
  double cx[2] = {0, 0}, cy[2] = {0, 0}, cnt[2] = {0, 0}, like = 0;
  std::vector<uint8_t> dark((size_t)w * h, 0);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const double r = ratio[(size_t)y * w + x];
      if (r < 0) continue;
      const int k = r >= cut;
      cx[k] += x;
      cy[k] += y;
      cnt[k] += 1;
      dark[(size_t)y * w + x] = !k;
      if (k) like += std::fabs(ch[1].at(x, y) - r * model(1, x, y)) < 9 && std::fabs(ch[2].at(x, y) - r * model(2, x, y)) < 12;
    }
  if (cnt[0] < 100 || cnt[1] < 20 || like < 0.85 * cnt[1]) return 0;
  std::vector<Component> holes;
  const std::vector<int> hl = Label(dark, w, h, 0, false, holes);
  // Delikten görünen gölgeli zemin gölgenin yönünü etkilemesin: yalnız dışarıdaki bölge sayılır
  double inside = 0;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const size_t i = (size_t)y * w + x;
      if (ratio[i] < cut || dark[i] || holes[hl[i]].border) continue;
      inside += 1;
      cx[1] -= x, cy[1] -= y;
    }
  const double out = cnt[1] - inside;
  if (out < 20 || inside > 0.45 * cnt[1]) return 0;
  const double d = std::hypot(cx[1] / out - cx[0] / cnt[0], cy[1] / out - cy[0] / cnt[0]);
  if (d < 0.22 * std::sqrt(cnt[0])) return 0;
  return 0.8 * (bgSum / n) * (1 - cut);
}

// Eşiği kıl payı geçen gölge parçaları (ahşap damarı boyunca saçaklar) maskeden atılır. Gölge artığı
// iki özelliğiyle tanınır: rengi zeminin koyulaşmışıdır ve dış sınırında gerçek bir kenar yoktur,
// gölge maskenin dışında da aynı koyulukta sürer. Rengi zemine benzeyen parçada hiçbir şey yapılmaz.
template <class Model>
void DropShadowScraps(const Plane* ch, std::vector<uint8_t>& mask, int w, int h, const Model& model) {
  std::vector<float> ratio((size_t)w * h, 1);
  std::vector<uint8_t> like((size_t)w * h, 0), core = mask;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const size_t i = (size_t)y * w + x;
      const double r = ch[0].at(x, y) / std::max(1.0, model(0, x, y)), a = r * model(1, x, y), b = r * model(2, x, y), hue = std::hypot(a, b);
      ratio[i] = (float)r;
      like[i] = r > 0.15 && r < 0.97 && hue > 10 && std::hypot(ch[1].at(x, y) - a, ch[2].at(x, y) - b) < 0.35 * hue;
    }
  Morph(core, w, h, 3, false);
  double n = 0, same = 0, area = 0;
  std::vector<double> rs;
  for (size_t i = 0; i < core.size(); ++i) {
    area += mask[i];
    if (!core[i]) continue;
    n += 1, same += like[i];
    if (!like[i]) rs.push_back(ratio[i]);
  }
  if (n < 100 || same > 0.25 * n) return;
  const double part = Median(rs);
  std::vector<uint8_t> shade = mask;
  for (size_t i = 0; i < shade.size(); ++i) shade[i] = mask[i] && like[i];
  Morph(shade, w, h, 1, false);
  Morph(shade, w, h, 1, true);
  for (size_t i = 0; i < shade.size(); ++i) shade[i] = shade[i] && mask[i];
  std::vector<Component> comps;
  const std::vector<int> lab = Label(shade, w, h, 1, true, comps);
  // Her artık için: içi ile maskenin 3 nokta dışı arasındaki koyuluk farkı
  std::vector<double> step(comps.size(), 0), rim(comps.size(), 0), tone(comps.size(), 0);
  const int dx[8] = {1, -1, 0, 0, 1, 1, -1, -1}, dy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
  for (int y = 4; y + 4 < h; ++y)
    for (int x = 4; x + 4 < w; ++x) {
      const int l = lab[(size_t)y * w + x];
      if (l < 0) continue;
      tone[l] += ratio[(size_t)y * w + x];
      for (int k = 0; k < 8; ++k) {
        if (mask[(size_t)(y + dy[k]) * w + x + dx[k]]) continue;
        const size_t o = (size_t)(y + 3 * dy[k]) * w + x + 3 * dx[k];
        if (mask[o]) continue;
        rim[l] += 1;
        step[l] += like[o] ? std::fabs(ratio[o] - ratio[(size_t)y * w + x]) : 0.3;
      }
    }
  std::vector<uint8_t> drop((size_t)w * h, 0);
  bool any = false;
  for (size_t i = 0; i < drop.size(); ++i) {
    const int l = lab[i];
    if (l < 0 || rim[l] < 6 || comps[l].area > 0.2 * area) continue;
    drop[i] = step[l] < 0.10 * rim[l] && std::fabs(tone[l] / comps[l].area - part) > 0.08;
    any = any || drop[i];
  }
  if (!any) return;
  for (size_t i = 0; i < mask.size(); ++i) mask[i] = mask[i] && !drop[i];
  // Artığın çevresinde kalan ince kıymıklar: önce gölge renginde olanlar, sonra tek noktalık uçlar
  std::vector<uint8_t> open = mask, near = drop;
  Morph(near, w, h, 12, true);
  for (int r = 3; r >= 1; r -= 2) {
    open = mask;
    Morph(open, w, h, r, false);
    Morph(open, w, h, r, true);
    for (size_t i = 0; i < mask.size(); ++i) mask[i] = mask[i] && (open[i] || !near[i] || (r > 1 && !like[i]));
  }
  comps.clear();
  const std::vector<int> left = Label(mask, w, h, 1, true, comps);
  size_t big = 0;
  for (size_t k = 1; k < comps.size(); ++k)
    if (comps[k].area > comps[big].area) big = k;
  for (size_t i = 0; i < mask.size(); ++i) mask[i] = left[i] == (int)big;
}

Segmentation SegmentPart(const ImageView& img, const SegmentOptions& opt) {
  Segmentation out;
  const int st = std::max(1, (int)std::ceil(std::max(img.w, img.h) / 1100.0));
  const int w = img.w / st, h = img.h / st;
  if (w < 24 || h < 24) return out;
  // Çalışma görüntüsü: parlaklık + iki renk farkı
  Plane ch[3];
  for (auto& c : ch) c.Init(w, h);
  std::vector<uint8_t> valid((size_t)w * h, 0);
  const double coinR2 = opt.coinR > 0 ? Sq(opt.coinR * 1.22 / st + 3) : 0;
  const double ccx = opt.coinX / st, ccy = opt.coinY / st;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      double c[3] = {0, 0, 0};
      int n = 0;
      for (int b = 0; b < st; ++b) {
        const uint8_t* p = img.data + (size_t)(y * st + b) * img.stride + 4 * (size_t)(x * st);
        for (int a = 0; a < st; ++a, p += 4)
          if (p[3] > 200) {
            c[0] += p[0];
            c[1] += p[1];
            c[2] += p[2];
            ++n;
          }
      }
      if (n < st * st) continue;
      for (double& v : c) v /= n;
      ch[0].at(x, y) = (float)(0.30 * c[0] + 0.59 * c[1] + 0.11 * c[2]);
      ch[1].at(x, y) = (float)(c[0] - c[1]);
      ch[2].at(x, y) = (float)(0.5 * (c[0] + c[1]) - c[2]);
      valid[(size_t)y * w + x] = Sq(x - ccx) + Sq(y - ccy) < coinR2 ? 2 : 1;
    }
  for (auto& c : ch) GaussianBlur(c, 0.7);
  // Geçerli alanın kenarına yakınlık (geçersizden uzaklık yaklaşık): aşındırılmış maske
  std::vector<uint8_t> inner(valid.size());
  for (size_t i = 0; i < valid.size(); ++i) inner[i] = valid[i] != 0;
  Morph(inner, w, h, 2, false);
  for (int x = 0; x < w; ++x) inner[x] = inner[(size_t)(h - 1) * w + x] = 0;
  for (int y = 0; y < h; ++y) inner[(size_t)y * w] = inner[(size_t)y * w + w - 1] = 0;

  // Zemin modeli: her kanal için ikinci derece yüzey, dayanıklı
  std::vector<uint8_t> deep = inner;
  Morph(deep, w, h, std::max(4, (int)(0.10 * std::min(w, h))), false);
  double coef[3][6] = {{0}};
  double noise[3] = {4, 3, 3};
  auto basis = [&](int x, int y, double* b) {
    const double X = 2.0 * x / w - 1, Y = 2.0 * y / h - 1;
    b[0] = 1;
    b[1] = X;
    b[2] = Y;
    b[3] = X * X;
    b[4] = X * Y;
    b[5] = Y * Y;
  };
  const int gs = std::max(2, std::min(w, h) / 160);
  struct S {
    int x, y;
  };
  std::vector<S> band, all;
  for (int y = 0; y < h; y += gs)
    for (int x = 0; x < w; x += gs) {
      const size_t i = (size_t)y * w + x;
      if (!inner[i] || valid[i] != 1) continue;
      all.push_back({x, y});
      if (!deep[i]) band.push_back({x, y});
    }
  if (band.size() < 40) return out;
  auto model = [&](int c, int x, int y) {
    double b[6];
    basis(x, y, b);
    double s = 0;
    for (int k = 0; k < 6; ++k) s += coef[c][k] * b[k];
    return s;
  };
  for (int c = 0; c < 3; ++c) {
    std::vector<double> v;
    for (const S& s : band) v.push_back(ch[c].at(s.x, s.y));
    coef[c][0] = Median(v);
  }
  for (int stage = 0; stage < 9; ++stage) {
    const std::vector<S>& set = stage < 5 ? band : all;
    // Ortak ağırlık: bir nokta bütün kanallarda zemine benziyorsa zemin
    std::vector<double> wt(set.size());
    double sc[3];
    for (int c = 0; c < 3; ++c) {
      std::vector<double> r;
      r.reserve(set.size());
      for (const S& s : set) r.push_back(std::fabs(ch[c].at(s.x, s.y) - model(c, s.x, s.y)));
      const double med = 1.4826 * Median(r);
      sc[c] = std::max(1.2, stage < 5 ? med : std::min(med, noise[c] * 1.3));
    }
    for (size_t i = 0; i < set.size(); ++i) {
      double q = 0;
      for (int c = 0; c < 3; ++c) q = std::max(q, std::fabs(ch[c].at(set[i].x, set[i].y) - model(c, set[i].x, set[i].y)) / (3.2 * sc[c]));
      wt[i] = q < 1 ? Sq(1 - q * q) : 0;
    }
    const int terms = stage < 1 ? 1 : (stage < 3 ? 3 : 6);
    for (int c = 0; c < 3; ++c) {
      std::vector<double> A((size_t)terms * terms, 0), b(terms, 0);
      for (size_t i = 0; i < set.size(); ++i) {
        if (wt[i] <= 0) continue;
        double bs[6];
        basis(set[i].x, set[i].y, bs);
        for (int a = 0; a < terms; ++a) {
          for (int k = 0; k < terms; ++k) A[a * terms + k] += wt[i] * bs[a] * bs[k];
          b[a] += wt[i] * bs[a] * ch[c].at(set[i].x, set[i].y);
        }
      }
      for (int a = 0; a < terms; ++a) A[a * terms + a] += 1e-3 * (a ? 1 : 0) * set.size() * 0.01;
      if (!Solve(A, b, terms)) continue;
      for (int a = 0; a < 6; ++a) coef[c][a] = a < terms ? b[a] : 0;
      double e = 0, n = 0;
      for (size_t i = 0; i < set.size(); ++i)
        if (wt[i] > 0.2) {
          e += Sq(ch[c].at(set[i].x, set[i].y) - model(c, set[i].x, set[i].y));
          n += 1;
        }
      if (n > 20) noise[c] = std::max(0.8, std::sqrt(e / n));
    }
  }
  const double cw[3] = {0.8, 1.3, 1.0};
  Plane D;
  D.Init(w, h);
  std::vector<double> dv;
  dv.reserve((size_t)w * h / 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const size_t i = (size_t)y * w + x;
      if (valid[i] != 1) continue;
      double s = 0;
      for (int c = 0; c < 3; ++c) s += Sq(cw[c] * (ch[c].at(x, y) - model(c, x, y)));
      D.at(x, y) = (float)std::sqrt(s);
      if (inner[i] && !((x | y) & 1)) dv.push_back(D.at(x, y));
    }
  const double nz = std::sqrt(Sq(cw[0] * noise[0]) + Sq(cw[1] * noise[1]) + Sq(cw[2] * noise[2]));
  // Otsu
  const double top = std::max(12.0, Percentile(dv, 0.985));
  std::vector<double> hist(256, 0);
  for (double d : dv) hist[(int)Clamp(d / top * 255, 0, 255)] += 1;
  double tot = 0, sum = 0;
  for (int i = 0; i < 256; ++i) {
    tot += hist[i];
    sum += i * hist[i];
  }
  double wb = 0, sb = 0, bestV = -1;
  int otsu = 128;
  double mLo = 0, mHi = 0;
  for (int i = 0; i < 255; ++i) {
    wb += hist[i];
    sb += i * hist[i];
    if (wb < 1 || tot - wb < 1) continue;
    const double m0 = sb / wb, m1 = (sum - sb) / (tot - wb), v = wb * (tot - wb) * Sq(m0 - m1);
    if (v > bestV) {
      bestV = v;
      otsu = i;
      mLo = m0;
      mHi = m1;
    }
  }
  double thr = 0.5 * (mLo + mHi) / 255 * top;
  thr = std::min(thr, (otsu + 1) / 255.0 * top * 1.6);
  thr *= std::pow(2.0, (0.5 - Clamp(opt.sensitivity, 0, 1)) * 3.0);
  thr = std::max(thr, 3.0 * nz);
  out.contrast = mHi / 255 * top;

  // Gölgeden arınmış fark: zemin renginin koyulaşmışına (s * zemin) olan en küçük uzaklık. Gölge ve
  // ahşap damarı burada kaybolur, parçanın koyu kalan yan yüzleri kalır.
  Plane Dn;
  Dn.Init(w, h);
  double nzN = 0;
  {
    std::vector<double> r;
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const size_t i = (size_t)y * w + x;
        if (valid[i] != 1) continue;
        double cm = 0, mm = 0, m[3];
        for (int c = 0; c < 3; ++c) {
          m[c] = model(c, x, y);
          cm += Sq(cw[c]) * ch[c].at(x, y) * m[c];
          mm += Sq(cw[c] * m[c]);
        }
        const double k = Clamp(mm > 1 ? cm / mm : 1, 0.2, 1);
        double e = 0;
        for (int c = 0; c < 3; ++c) e += Sq(cw[c] * (ch[c].at(x, y) - k * m[c]));
        Dn.at(x, y) = (float)std::sqrt(e);
        if (inner[i] && !deep[i] && !((x | y) & 1)) r.push_back(Dn.at(x, y));
      }
    nzN = r.empty() ? nz : std::max({1.0, 1.4826 * Median(r), 0.4 * Percentile(r, 0.98)});
  }

  std::vector<uint8_t> mask((size_t)w * h, 0);
  std::vector<Component> comps;
  std::vector<int> lab;
  int pick = -1;
  const Plane* used = &D;
  for (int pass = 0;; ++pass) {
    for (size_t i = 0; i < mask.size(); ++i) mask[i] = valid[i] == 1 && inner[i] && used->v[i] > thr;
    // Küçük kopuklukları kapat, tek tük benekleri at
    Morph(mask, w, h, 1, true);
    Morph(mask, w, h, 1, false);
    Morph(mask, w, h, 1, false);
    Morph(mask, w, h, 1, true);
    comps.clear();
    lab = Label(mask, w, h, 1, true, comps);
    pick = -1;
    if (opt.seedX >= 0 && opt.seedY >= 0) {
      const int sx = (int)(opt.seedX / st), sy = (int)(opt.seedY / st);
      int bd = 1 << 30;
      const int R = std::max(6, std::min(w, h) / 20);
      for (int y = std::max(0, sy - R); y <= std::min(h - 1, sy + R); ++y)
        for (int x = std::max(0, sx - R); x <= std::min(w - 1, sx + R); ++x) {
          const int l = lab[(size_t)y * w + x];
          if (l < 0 || comps[l].area < 30) continue;
          const int d = (x - sx) * (x - sx) + (y - sy) * (y - sy);
          if (d < bd) {
            bd = d;
            pick = l;
          }
        }
    }
    if (pick < 0) {
      double bs = 0;
      for (size_t k = 0; k < comps.size(); ++k) {
        const Component& c = comps[k];
        const double dx = c.sx / c.area / w - 0.5, dy = c.sy / c.area / h - 0.5;
        const double near = coinR2 > 0 && Sq(c.sx / c.area - ccx) + Sq(c.sy / c.area - ccy) < coinR2 * 1.3 ? 0.05 : 1;
        const double s = c.area * std::exp(-(dx * dx + dy * dy) / 0.18) * near;
        if (s > bs) {
          bs = s;
          pick = (int)k;
        }
      }
    }
    if (pass || pick < 0) break;
    // Parça, zeminin gölgesinden rengiyle ayrılıyorsa eşik zemine yaklaştırılır (çok tonlu parça)
    {
      std::vector<double> v;
      for (size_t i = 0; i < lab.size(); ++i)
        if (lab[i] == pick) v.push_back(Dn.v[i]);
      const double part = v.empty() ? 0 : Median(v);
      if (part > std::max(20.0, 9 * nzN)) {
        used = &Dn;
        thr = std::max(4.5 * nzN, 0.3 * part) * std::pow(2.0, (0.5 - Clamp(opt.sensitivity, 0, 1)) * 2.0);
        continue;
      }
    }
    // Yüksek parçanın gölgesi de zeminden ayrılır: koyu parçanın bir yanında, zeminin koyulaşmışı
    // olan açık bir bölge varsa eşik parça ile gölgenin arasına çekilir.
    const double t2 = ShadowThreshold(ch, lab, pick, w, h, [&](int c, int x, int y) { return model(c, x, y); });
    if (t2 <= thr) break;
    thr = t2;
  }
  if (pick < 0 || comps[pick].area < 0.0006 * w * h) return out;
  for (size_t i = 0; i < mask.size(); ++i) mask[i] = lab[i] == pick;
  DropShadowScraps(ch, mask, w, h, [&](int c, int x, int y) { return model(c, x, y); });
  // Parça geçerli alanın kenarına değiyor mu?
  {
    std::vector<uint8_t> rim = inner;
    Morph(rim, w, h, 2, false);
    int touch = 0;
    for (size_t i = 0; i < mask.size(); ++i) touch += mask[i] && inner[i] && !rim[i];
    out.touchesBorder = touch > 12;
  }
  // Delikler: parçayla çevrili zemin adaları; küçük olanlar dolgu
  std::vector<Component> bg;
  const std::vector<int> bl = Label(mask, w, h, 0, false, bg);
  const double minHole = std::max(14.0, 0.00025 * comps[pick].area);
  for (size_t i = 0; i < mask.size(); ++i)
    if (!mask[i] && !bg[bl[i]].border && bg[bl[i]].area < minHole) mask[i] = 1;
  auto loops = TraceMask(mask, *used, thr, w, h);
  if (loops.empty()) return out;
  std::sort(loops.begin(), loops.end(), [](const std::vector<double>& a, const std::vector<double>& b) {
    return std::fabs(SignedArea(a)) > std::fabs(SignedArea(b));
  });
  double contrast = 0;
  for (size_t k = 0; k < loops.size(); ++k) {
    // Dış kontur + yalnız delikler (ters yönlü döngüler)
    if (k && (SignedArea(loops[k]) > 0) == (SignedArea(loops[0]) > 0)) continue;
    if (k && std::fabs(SignedArea(loops[k])) < minHole * 0.6) continue;
    RawLoop r;
    r.hole = k > 0;
    r.pts = loops[k];
    for (double& v : r.pts) v = (v + 0.5) * st - 0.5;
    // Dolaşımda malzeme hep aynı yanda: dış döngünün alanı negatifse malzeme sağda
    const bool right = SignedArea(loops[0]) > 0;
    double ct = 0;
    RefineLoop(img, r.pts, right, 1.6 * st + 2.5, &ct);
    RefineLoop(img, r.pts, right, 2.5, &ct);
    if (k == 0) contrast = ct;
    out.loops.push_back(std::move(r));
  }
  out.dominantAngle = DominantAngle(out.loops[0].pts);
  (void)contrast;

  // Derin / eğik görünen deliklerde zemin mercek biçiminde görünür; deliğin ağzını ayrıca ara.
  {
    const GraySource gs2{img.data, img.w, img.h, img.stride, 4, -1};
    for (RawLoop& l : out.loops) {
      if (!l.hole) continue;
      const int n = (int)l.pts.size() / 2;
      std::vector<double> x, y, d;
      double mx = 0, my = 0;
      for (int i = 0; i < n; ++i) {
        x.push_back(l.pts[2 * i]);
        y.push_back(l.pts[2 * i + 1]);
        mx += x.back() / n;
        my += y.back() / n;
      }
      double cx, cy, r, rms, mr = 0;
      for (int i = 0; i < n; ++i) mr += std::hypot(x[i] - mx, y[i] - my) / n;
      if (mr > 0.12 * std::min(img.w, img.h) || mr < 4) continue;
      if (FitCircleLsq(x, y, nullptr, cx, cy, r, &rms)) {
        for (int i = 0; i < n; ++i) d.push_back(std::fabs(std::hypot(x[i] - cx, y[i] - cy) - r));
        if (Percentile(d, 0.95) < std::max(1.2, 0.02 * r)) continue;  // zaten daire
      }
      GrayCrop c = MakeCrop(gs2, mx, my, 5.2 * mr + 6, 320);
      GaussianBlur(c.p, 0.9);
      const double k = 1.0 / c.step;
      const auto hits = HoughCircles(c.p, nullptr, std::max(4.0, 0.75 * mr * k), 3.2 * mr * k, c.DstX(mx), c.DstY(my), 2.4 * mr * k, 10, 0.42, false);
      double bs = 0;
      for (const HoughHit& q : hits) {
        GrayCrop f = MakeCrop(gs2, c.SrcX(q.cx), c.SrcY(q.cy), q.r * c.step * 1.3 + 8, 1200);
        double X = f.DstX(c.SrcX(q.cx)), Y = f.DstY(c.SrcY(q.cy)), R = q.r * c.step / f.step;
        GaussianBlur(f.p, 0.6);
        CoinFit fit;
        if (!RefineCircleEdge(f.p, X, Y, R, Clamp(0.12 * R, 2.5, 8.0), 120, 1.1, fit)) continue;
        if (fit.coverage < 0.62 || fit.b / fit.a < 0.9 || fit.rms > 0.03 * fit.a + 0.5) continue;
        const double fx = f.SrcX(fit.cx), fy = f.SrcY(fit.cy), fr = 0.5 * (fit.a + fit.b) * f.step;
        int in = 0, on = 0, away = 0;
        for (int i = 0; i < n; ++i) {
          const double e = std::hypot(x[i] - fx, y[i] - fy) - fr;
          in += e < 2.5;
          if (std::fabs(e) >= 2.5) continue;
          ++on;
          away += (mx - x[i]) * (x[i] - opt.footX) + (my - y[i]) * (y[i] - opt.footY) > 0;
        }
        if (in < 0.94 * n || on < 0.16 * n) continue;
        // Üst ağız yalnız kameraya yakın yanda sınırdır; uzak yandaki yay deliğin alt ağzıdır
        if (opt.footX >= 0 && away < 0.6 * on) continue;
        const double sc = fit.coverage * fit.contrast / (fit.contrast + 20) / (1 + fit.rms);
        if (sc <= bs) continue;
        bs = sc;
        l.rim = true;
        l.pts.clear();
        for (size_t i = 0; i < fit.edge.size(); i += 2) {
          l.pts.push_back(f.SrcX(fit.edge[i]));
          l.pts.push_back(f.SrcY(fit.edge[i + 1]));
        }
      }
    }
  }

  if (opt.findInner) {
    // Parça yüzünde görünen daireler: kör delik, havşa / fatura halkası
    // (dış konturun içi, delikler dahil: derin deliklerde ağız dairesi zeminden değil yan
    // yüzden ayrılır, zemin yalnız mercek biçiminde görünür)
    std::vector<uint8_t> face = mask;
    for (size_t i = 0; i < face.size(); ++i)
      if (!face[i] && !bg[bl[i]].border) face[i] = 1;
    Morph(face, w, h, 3, false);
    Plane sm = ch[0];
    GaussianBlur(sm, 0.8);
    const Component& c = comps[pick];
    const double rmax = 0.42 * std::min(c.x1 - c.x0, c.y1 - c.y0);
    const auto hits = HoughCircles(sm, &face, 4, std::min(rmax, 160.0), 0, 0, 0, 14, 0.72, false);
    const GraySource gs2{img.data, img.w, img.h, img.stride, 4, -1};
    for (const HoughHit& q : hits) {
      const double cx = (q.cx + 0.5) * st - 0.5, cy = (q.cy + 0.5) * st - 0.5, r = q.r * st;
      GrayCrop f = MakeCrop(gs2, cx, cy, r * 1.3 + 8, 1200);
      double x = f.DstX(cx), y = f.DstY(cy), rr = r / f.step;
      GaussianBlur(f.p, 0.6);
      CoinFit fit;
      if (!RefineCircleEdge(f.p, x, y, rr, Clamp(0.12 * rr, 2.5, 8.0), 120, 1.1, fit)) continue;
      if (fit.coverage < 0.8 || fit.contrast < 7 || fit.b / fit.a < 0.9 || fit.rms > 0.03 * fit.a + 0.4) continue;
      const double fx = f.SrcX(fit.cx), fy = f.SrcY(fit.cy), fr = 0.5 * (fit.a + fit.b) * f.step;
      std::vector<double> ring;
      for (size_t i = 0; i < fit.edge.size(); i += 2) {
        ring.push_back(f.SrcX(fit.edge[i]));
        ring.push_back(f.SrcY(fit.edge[i + 1]));
      }
      // Bulunmuş deliklerin kenarıyla çakışıyorsa: aynı deliğin ağzı
      bool dup = false;
      for (RawLoop& l : out.loops) {
        if (!l.hole && !l.inner) continue;
        if (l.hole && !l.inner && !l.rim) {
          int in = 0, on = 0;
          const int n = (int)l.pts.size() / 2;
          for (int i = 0; i < n; ++i) {
            const double d = std::hypot(l.pts[2 * i] - fx, l.pts[2 * i + 1] - fy) - fr;
            in += d < 2.5;
            on += std::fabs(d) < 2.5;
          }
          if (in > 0.96 * n && on > 0.22 * n) {
            dup = true;
            break;
          }
        }
        double mx = 0, my = 0;
        const size_t n = l.pts.size() / 2;
        for (size_t i = 0; i < n; ++i) {
          mx += l.pts[2 * i];
          my += l.pts[2 * i + 1];
        }
        mx /= n;
        my /= n;
        double mr = 0;
        for (size_t i = 0; i < n; ++i) mr += std::hypot(l.pts[2 * i] - mx, l.pts[2 * i + 1] - my);
        mr /= n;
        if (std::hypot(mx - fx, my - fy) < 0.5 * std::max(mr, fr) && fr < 1.12 * mr + 2) dup = true;
      }
      if (dup) continue;
      RawLoop r2;
      r2.hole = true;
      r2.inner = true;
      r2.pts = ring;
      out.loops.push_back(std::move(r2));
    }
  }
  out.ok = true;
  return out;
}

// ---------------------------------------------------------------- çizim ögeleri

namespace {

struct Pt {
  double x, y;
};

struct Prim {
  bool arc = false;
  // Doğru: p üzerinde, birim doğrultu d
  Pt p{0, 0}, d{1, 0};
  // Yay: merkez, yarıçap, dönüş yönü (+1: açı artar)
  double cx = 0, cy = 0, r = 0;
  int dir = 1;
  int i0 = 0, i1 = 0;     // örnek aralığı (i1 > i0, dairesel)
  bool fillet = false;    // komşu iki doğruya teğet köşe yuvarlaması
  bool slotEnd = false;   // iki paralel doğruya teğet yarım daire
  double len = 0;
  double rms = 0;
};

struct Prefix {
  std::vector<double> x, y, xx, xy, yy, xz, yz, z, zz;
  std::vector<double> c;
  void Build(const std::vector<Pt>& p, const std::vector<double>& w) {
    const size_t n = p.size();
    for (auto* v : {&x, &y, &xx, &xy, &yy, &xz, &yz, &z, &zz, &c}) v->assign(n + 1, 0);
    for (size_t i = 0; i < n; ++i) {
      const double X = p[i].x, Y = p[i].y, Z = X * X + Y * Y, W = w[i];
      c[i + 1] = c[i] + W;
      x[i + 1] = x[i] + W * X;
      y[i + 1] = y[i] + W * Y;
      xx[i + 1] = xx[i] + W * X * X;
      xy[i + 1] = xy[i] + W * X * Y;
      yy[i + 1] = yy[i] + W * Y * Y;
      xz[i + 1] = xz[i] + W * X * Z;
      yz[i + 1] = yz[i] + W * Y * Z;
      z[i + 1] = z[i] + W * Z;
      zz[i + 1] = zz[i] + W * Z * Z;
    }
  }
  // [a, b) aralığı
  double LineSse(int a, int b) const {
    const double n = c[b] - c[a];
    if (b - a < 2 || n < 1e-9) return 0;
    const double mx = (x[b] - x[a]) / n, my = (y[b] - y[a]) / n;
    const double sxx = xx[b] - xx[a] - n * mx * mx, sxy = xy[b] - xy[a] - n * mx * my,
                 syy = yy[b] - yy[a] - n * my * my;
    const double t = 0.5 * (sxx + syy), q = std::sqrt(std::max(0.0, Sq(0.5 * (sxx - syy)) + sxy * sxy));
    return std::max(0.0, t - q);
  }
  double ArcSse(int a, int b, double& r) const {
    const double n = c[b] - c[a];
    r = 0;
    if (b - a < 4 || n < 1e-9) return 1e18;
    const double mx = (x[b] - x[a]) / n, my = (y[b] - y[a]) / n, mz = (z[b] - z[a]) / n;
    const double sxx = xx[b] - xx[a] - n * mx * mx, sxy = xy[b] - xy[a] - n * mx * my,
                 syy = yy[b] - yy[a] - n * my * my, sxz = xz[b] - xz[a] - n * mx * mz,
                 syz = yz[b] - yz[a] - n * my * mz, szz = zz[b] - zz[a] - n * mz * mz;
    const double det = sxx * syy - sxy * sxy;
    if (det < 1e-9 * (sxx + syy) * (sxx + syy)) return 1e18;
    const double B = (sxz * syy - syz * sxy) / det, C = (syz * sxx - sxz * sxy) / det;
    const double r2 = mz - B * mx - C * my + 0.25 * (B * B + C * C);
    if (r2 <= 0) return 1e18;
    r = std::sqrt(r2);
    return std::max(0.0, szz - B * sxz - C * syz) / (4 * r2);
  }
};

// Dairesel nokta dizisini en az sayıda doğru / yaya böler (dinamik programlama).
std::vector<Prim> SplitLoop(const std::vector<Pt>& P, const std::vector<double>& W, int start, double sigma,
                            double weight, double size, double* total) {
  const int n = (int)P.size();
  std::vector<Pt> q(n + 1);
  std::vector<double> qw(n + 1, 1);
  for (int i = 0; i <= n; ++i) {
    q[i] = P[(start + i) % n];
    if (!W.empty()) qw[i] = W[(start + i) % n];
  }
  Prefix pf;
  pf.Build(q, qw);
  const double w = weight / (sigma * sigma);
  const double kLine = 16, kArc = 26;
  std::vector<double> cost(n + 1, 1e300);
  std::vector<int> from(n + 1, -1);
  std::vector<uint8_t> isArc(n + 1, 0);
  cost[0] = 0;
  for (int j = 2; j <= n; ++j)
    for (int i = 0; i <= j - 2; ++i) {
      if (cost[i] >= cost[j]) continue;
      // Uç noktalar komşuyla paylaşılır; köşe bulanıklığı sayılmasın diye içerden ölç
      const int a = j - i >= 6 ? i + 1 : i, b = j - i >= 6 ? j : j + 1;
      const double lc = cost[i] + kLine + w * pf.LineSse(a, b);
      if (lc < cost[j]) {
        cost[j] = lc;
        from[j] = i;
        isArc[j] = 0;
      }
      if (j - i >= 4 && cost[i] + kArc < cost[j]) {
        double r;
        const double s = pf.ArcSse(a, b, r);
        if (r < 6 * size) {
          const double ac = cost[i] + kArc + w * s;
          if (ac < cost[j]) {
            cost[j] = ac;
            from[j] = i;
            isArc[j] = 1;
          }
        }
      }
    }
  std::vector<Prim> out;
  for (int j = n; j > 0; j = from[j]) {
    if (from[j] < 0) return {};
    Prim p;
    p.arc = isArc[j];
    p.i0 = start + from[j];
    p.i1 = start + j;
    out.push_back(p);
  }
  std::reverse(out.begin(), out.end());
  if (total) *total = cost[n];
  return out;
}

double PrimDist(const Prim& p, const Pt& q) {
  if (p.arc) return std::hypot(q.x - p.cx, q.y - p.cy) - p.r;
  return -(q.x - p.p.x) * p.d.y + (q.y - p.p.y) * p.d.x;
}

void FitLineRobust(const std::vector<Pt>& q, Prim& p, double sigma) {
  std::vector<double> w(q.size(), 1);
  for (int it = 0; it < 8; ++it) {
    double sw = 0, mx = 0, my = 0;
    for (size_t i = 0; i < q.size(); ++i) {
      sw += w[i];
      mx += w[i] * q[i].x;
      my += w[i] * q[i].y;
    }
    if (sw < 1e-6) return;
    mx /= sw;
    my /= sw;
    double a = 0, b = 0, c = 0;
    for (size_t i = 0; i < q.size(); ++i) {
      const double X = q[i].x - mx, Y = q[i].y - my;
      a += w[i] * X * X;
      b += w[i] * X * Y;
      c += w[i] * Y * Y;
    }
    const double t = 0.5 * std::atan2(2 * b, a - c);
    Pt d{std::cos(t), std::sin(t)};
    const Pt e{q.back().x - q.front().x, q.back().y - q.front().y};
    if (d.x * e.x + d.y * e.y < 0) d = {-d.x, -d.y};
    p.p = {mx, my};
    p.d = d;
    std::vector<double> ab;
    for (const Pt& z : q) ab.push_back(std::fabs(PrimDist(p, z)));
    const double s = std::max(0.4 * sigma, 1.4826 * Median(ab));
    double er = 0;
    for (size_t i = 0; i < q.size(); ++i) {
      const double u = ab[i] / (3 * s);
      w[i] = u < 1 ? Sq(1 - u * u) : 0;
      er += Sq(ab[i]);
    }
    p.rms = std::sqrt(er / q.size());
  }
}

int ArcDirection(const std::vector<Pt>& q, double cx, double cy) {
  double s = 0;
  for (size_t i = 0; i + 1 < q.size(); ++i)
    s += (q[i].x - cx) * (q[i + 1].y - cy) - (q[i + 1].x - cx) * (q[i].y - cy);
  return s >= 0 ? 1 : -1;
}

void FitArcRobust(const std::vector<Pt>& q, Prim& p, double sigma) {
  std::vector<double> x, y;
  for (const Pt& z : q) {
    x.push_back(z.x);
    y.push_back(z.y);
  }
  double rms = 0;
  if (!FitCircleLsq(x, y, nullptr, p.cx, p.cy, p.r, &rms, 12, 0.4 * sigma)) return;
  p.rms = rms;
  p.dir = ArcDirection(q, p.cx, p.cy);
}

bool Intersect(const Prim& a, const Prim& b, const Pt& near, Pt& out) {
  if (!a.arc && !b.arc) {
    const double det = a.d.x * b.d.y - a.d.y * b.d.x;
    if (std::fabs(det) < 0.02) return false;
    const double t = ((b.p.x - a.p.x) * b.d.y - (b.p.y - a.p.y) * b.d.x) / det;
    out = {a.p.x + t * a.d.x, a.p.y + t * a.d.y};
    return true;
  }
  if (a.arc && b.arc) {
    const double dx = b.cx - a.cx, dy = b.cy - a.cy, d = std::hypot(dx, dy);
    if (d < 1e-6) return false;
    const double u = (d * d + a.r * a.r - b.r * b.r) / (2 * d), h2 = a.r * a.r - u * u;
    const double h = h2 > 0 ? std::sqrt(h2) : 0;
    if (h2 < -Sq(0.2 * std::min(a.r, b.r))) return false;
    const Pt m{a.cx + u * dx / d, a.cy + u * dy / d};
    const Pt p1{m.x - h * dy / d, m.y + h * dx / d}, p2{m.x + h * dy / d, m.y - h * dx / d};
    out = Sq(p1.x - near.x) + Sq(p1.y - near.y) < Sq(p2.x - near.x) + Sq(p2.y - near.y) ? p1 : p2;
    return true;
  }
  const Prim& l = a.arc ? b : a;
  const Prim& c = a.arc ? a : b;
  const double t0 = (c.cx - l.p.x) * l.d.x + (c.cy - l.p.y) * l.d.y;
  const Pt f{l.p.x + t0 * l.d.x, l.p.y + t0 * l.d.y};
  const double d2 = Sq(f.x - c.cx) + Sq(f.y - c.cy), h2 = c.r * c.r - d2;
  if (h2 <= 0) {  // teğet ya da az farkla değmiyor
    if (std::sqrt(d2) > 1.15 * c.r) return false;
    out = f;
    return true;
  }
  const double h = std::sqrt(h2);
  const Pt p1{f.x + h * l.d.x, f.y + h * l.d.y}, p2{f.x - h * l.d.x, f.y - h * l.d.y};
  out = Sq(p1.x - near.x) + Sq(p1.y - near.y) < Sq(p2.x - near.x) + Sq(p2.y - near.y) ? p1 : p2;
  return true;
}

// İki doğruya teğet, yarıçapı r olan yayın merkezi (yay örneklerinin bulunduğu yanda).
bool TangentCenter(const Prim& a, const Prim& b, double r, const Pt& mid, Pt& c) {
  Pt corner;
  if (!Intersect(a, b, mid, corner)) return false;
  // Merkez, her iki doğrunun iç tarafında: a'nın geldiği ve b'nin gittiği yana bakan köşe
  const double sa = (a.d.x * b.d.y - a.d.y * b.d.x) > 0 ? 1 : -1;
  const Prim A = a, B = b;
  Prim oa = A, ob = B;
  oa.p = {A.p.x - sa * r * A.d.y, A.p.y + sa * r * A.d.x};
  ob.p = {B.p.x - sa * r * B.d.y, B.p.y + sa * r * B.d.x};
  return Intersect(oa, ob, mid, c);
}

struct FittedLoop {
  int src = -1;
  bool circle = false, inner = false, hole = false;
  bool loose = false;      // yarıçap kaba
  double cx = 0, cy = 0, r = 0, rms = 0;
  std::vector<Pt> pts;     // düzeltilmiş kontur (mm)
  std::vector<double> w;   // nokta ağırlığı (yan yüz görünen kenarda düşük)
  double cost = 0;
  std::vector<Prim> prims;
};

std::vector<Pt> Range(const std::vector<Pt>& P, const Prim& p, double trimFrac, int trimMin) {
  const int n = (int)P.size(), m = p.i1 - p.i0 + 1;
  int t = std::max(trimMin, (int)(trimFrac * m));
  if (m - 2 * t < 4) t = std::max(0, (m - 4) / 2);
  std::vector<Pt> q;
  for (int i = p.i0 + t; i <= p.i1 - t; ++i) q.push_back(P[((i % n) + n) % n]);
  return q;
}

void FitOutline(FittedLoop& L, double sigma, double weight, double step, double kTop, double pxmm) {
  const std::vector<Pt>& P = L.pts;
  const int n = (int)P.size();
  double x0 = 1e18, x1 = -1e18, y0 = 1e18, y1 = -1e18;
  for (const Pt& p : P) {
    x0 = std::min(x0, p.x);
    x1 = std::max(x1, p.x);
    y0 = std::min(y0, p.y);
    y1 = std::max(y1, p.y);
  }
  const double size = std::max(x1 - x0, y1 - y0);
  // Başlangıç: en keskin köşe
  int s0 = 0;
  double bc = -2;
  const int k = std::max(2, n / 60);
  for (int i = 0; i < n; ++i) {
    const Pt &a = P[(i + n - k) % n], &b = P[i], &c = P[(i + k) % n];
    const double ux = b.x - a.x, uy = b.y - a.y, vx = c.x - b.x, vy = c.y - b.y;
    const double ct = -(ux * vx + uy * vy) / std::max(1e-12, std::hypot(ux, uy) * std::hypot(vx, vy));
    if (ct > bc) {
      bc = ct;
      s0 = i;
    }
  }
  std::vector<Prim> pr = SplitLoop(P, L.w, s0, sigma, weight, size, &L.cost);
  if (pr.size() > 1) {
    // İlk başlangıç noktası rastgele bir yerde kalmış olabilir: bulunan bir kırılmadan yeniden başla
    double c2 = 0;
    const std::vector<Prim> p2 = SplitLoop(P, L.w, pr[pr.size() / 2].i0 % n, sigma, weight, size, &c2);
    if (!p2.empty() && c2 <= L.cost) {
      pr = p2;
      L.cost = c2;
    }
  }
  if (pr.empty()) return;
  // Kısa parazit yaylar: keskin köşenin bulanıklığından doğar
  auto lenOf = [&](const Prim& p) { return (p.i1 - p.i0) * step; };
  for (bool ch = true; ch && pr.size() > 2;) {
    ch = false;
    for (size_t i = 0; i < pr.size(); ++i) {
      const double l = lenOf(pr[i]);
      if (l > std::max(5.0 * sigma, 2.6 * step)) continue;
      Prim& a = pr[(i + pr.size() - 1) % pr.size()];
      Prim& b = pr[(i + 1) % pr.size()];
      const int mid = (pr[i].i0 + pr[i].i1) / 2;
      a.i1 = a.i1 > pr[i].i0 ? mid + n * ((a.i1 - pr[i].i0) / n) : mid;
      a.i1 = a.i0 + (((mid - a.i0) % n) + n) % n;
      b.i0 = b.i1 - ((((b.i1 - mid) % n) + n) % n);
      pr.erase(pr.begin() + i);
      ch = true;
      break;
    }
  }
  for (Prim& p : pr) {
    p.len = lenOf(p);
    const std::vector<Pt> q = Range(P, p, 0.10, p.len > 12 * step ? 2 : 1);
    if (p.arc)
      FitArcRobust(q, p, sigma);
    else
      FitLineRobust(q, p, sigma);
    if (p.arc) {
      // Çok basık yay aslında doğru
      const double sag = p.r - std::sqrt(std::max(0.0, p.r * p.r - Sq(0.5 * std::min(p.len, 2 * p.r))));
      if (p.r <= 0 || (p.len < p.r && sag < 2.2 * sigma)) {
        p.arc = false;
        FitLineRobust(q, p, sigma);
      }
    }
  }
  // Köşelerdeki yalancı kısa ögeler: (1) bulanık köşe, (2) dik ayrıtın izi. Yan yüzü görünen
  // köşede üst ve alt ayrıt arasında kamera ayağına doğru uzanan kısa bir parça kalır.
  for (bool ch = true; ch && pr.size() > 3;) {
    ch = false;
    const size_t m = pr.size();
    for (size_t i = 0; i < m; ++i) {
      const Prim& p = pr[i];
      const Pt a0 = P[((p.i0 % n) + n) % n], a1 = P[((p.i1 % n) + n) % n];
      const Pt md{0.5 * (a0.x + a1.x), 0.5 * (a0.y + a1.y)};
      const double chord = std::hypot(a1.x - a0.x, a1.y - a0.y), rad = std::hypot(md.x, md.y);
      const double al = chord > 1e-9 && rad > 1e-9 ? std::fabs((a1.x - a0.x) * md.y - (a1.y - a0.y) * md.x) / (chord * rad) : 1;
      const bool tiny = p.len < std::max(4.5 * step, 7 * pxmm);
      const bool edge = kTop < 0.999 && al < 0.3 && p.len < 1.35 * rad * (1 - kTop) + 5 * step;
      if (!tiny && !edge) continue;
      const Prim &l0 = pr[(i + m - 1) % m], &l1 = pr[(i + 1) % m];
      if (l0.len < p.len || l1.len < p.len) continue;
      if (l0.arc && l1.arc) continue;
      if (!l0.arc && !l1.arc && std::fabs(l0.d.x * l1.d.y - l0.d.y * l1.d.x) < 0.17) continue;
      Pt x;
      if (!Intersect(l0, l1, md, x) || std::hypot(x.x - md.x, x.y - md.y) > 0.9 * p.len + 3 * sigma) continue;
      const int mid = (p.i0 + p.i1) / 2;
      Prim &A = pr[(i + m - 1) % m], &B = pr[(i + 1) % m];
      A.i1 = A.i0 + (((mid - A.i0) % n) + n) % n;
      B.i0 = B.i1 - ((((B.i1 - mid) % n) + n) % n);
      pr.erase(pr.begin() + i);
      ch = true;
      break;
    }
  }
  // Aynı doğrultudaki komşu doğrular tek doğru
  for (bool ch = true; ch && pr.size() > 2;) {
    ch = false;
    for (size_t i = 0; i < pr.size(); ++i) {
      const size_t j = (i + 1) % pr.size();
      if (i == j || pr[i].arc || pr[j].arc) continue;
      if (std::fabs(pr[i].d.x * pr[j].d.y - pr[i].d.y * pr[j].d.x) > 0.02 || pr[i].d.x * pr[j].d.x + pr[i].d.y * pr[j].d.y < 0) continue;
      if (std::fabs(PrimDist(pr[i], pr[j].p)) > 2.5 * sigma) continue;
      Prim m = pr[i];
      m.i1 = m.i0 + (((pr[j].i1 - m.i0) % n) + n) % n;
      if (m.i1 == m.i0) m.i1 += n;
      m.len = lenOf(m);
      FitLineRobust(Range(P, m, 0.1, 2), m, sigma);
      pr[i] = m;
      pr.erase(pr.begin() + j);
      ch = true;
      break;
    }
  }
  // Köşe yuvarlamaları ve yarık uçları
  const size_t m = pr.size();
  for (size_t i = 0; i < m && m >= 3; ++i) {
    Prim& a = pr[i];
    if (!a.arc) continue;
    const Prim& l0 = pr[(i + m - 1) % m];
    const Prim& l1 = pr[(i + 1) % m];
    if (l0.arc || l1.arc) continue;
    const double cr = l0.d.x * l1.d.y - l0.d.y * l1.d.x, dt = l0.d.x * l1.d.x + l0.d.y * l1.d.y;
    const std::vector<Pt> q = Range(P, a, 0.0, 0);
    const Pt mid = q[q.size() / 2];
    if (std::fabs(cr) < 0.06 && dt < 0) {
      // Yarık ucu: yarıçap iki doğrunun aralığının yarısı
      const double gap = std::fabs(PrimDist(l0, l1.p));
      if (std::fabs(0.5 * gap - a.r) < std::max(0.12 * a.r, 3 * sigma) && a.len > 2.2 * a.r) a.slotEnd = true;
      continue;
    }
    if (std::fabs(cr) < 0.08) continue;
    // Teğetlik: yayın uçlarındaki açı doğrularla uyuşuyor mu?
    auto cost = [&](double r) {
      Pt c;
      if (!TangentCenter(l0, l1, r, mid, c)) return 1e9;
      std::vector<double> d;
      for (const Pt& z : q) {
        // Yay bölgesinin dışındaki noktalar doğrulara uzaklıkla ölçülür
        const double e = std::fabs(std::hypot(z.x - c.x, z.y - c.y) - r);
        d.push_back(std::min(e, std::min(std::fabs(PrimDist(l0, z)), std::fabs(PrimDist(l1, z))) + 0.3 * sigma));
      }
      double s = 0;
      for (double v : d) s += v;
      return s / d.size();
    };
    double best = 0, bv = 1e9;
    for (double r = std::max(0.3 * a.r, step); r <= 2.2 * a.r; r *= 1.04) {
      const double v = cost(r);
      if (v < bv) {
        bv = v;
        best = r;
      }
    }
    for (double h = best * 0.03; h > 1e-4 * best; h *= 0.5) {
      for (double r : {best - h, best + h}) {
        const double v = cost(r);
        if (v < bv) {
          bv = v;
          best = r;
        }
      }
    }
    if (best > 0 && bv < std::max(1.3 * sigma, 1.5 * a.rms + 0.3 * sigma)) {
      a.fillet = true;
      a.r = best;
    }
  }
  L.prims = pr;
}

// Teğet yayların merkezini güncel doğrulardan yeniden hesaplar.
void UpdateTangents(FittedLoop& L, bool free) {
  const size_t m = L.prims.size();
  const int n = (int)L.pts.size();
  for (size_t i = 0; i < m; ++i) {
    Prim& a = L.prims[i];
    if (!a.arc || !(a.fillet || a.slotEnd)) continue;
    const Prim& l0 = L.prims[(i + m - 1) % m];
    const Prim& l1 = L.prims[(i + 1) % m];
    const Pt mid = L.pts[(((a.i0 + a.i1) / 2) % n + n) % n];
    if (a.fillet) {
      Pt c;
      if (TangentCenter(l0, l1, a.r, mid, c)) {
        a.cx = c.x;
        a.cy = c.y;
        a.dir = l0.d.x * l1.d.y - l0.d.y * l1.d.x > 0 ? 1 : -1;
      }
      continue;
    }
    // Yarık ucu
    const double h = PrimDist(l0, l1.p);
    a.r = std::fabs(h) / 2;
    const Pt nrm{-l0.d.y, l0.d.x};
    const Pt base{l0.p.x + 0.5 * h * nrm.x, l0.p.y + 0.5 * h * nrm.y};
    a.dir = h > 0 ? 1 : -1;
    if (free) {
      const std::vector<Pt> q = Range(L.pts, a, 0.08, 1);
      std::vector<double> t;
      for (const Pt& z : q) {
        const double u = (z.x - base.x) * l0.d.x + (z.y - base.y) * l0.d.y;
        const double v = (z.x - base.x) * nrm.x + (z.y - base.y) * nrm.y;
        const double s = a.r * a.r - v * v;
        if (s > 0.35 * a.r * a.r) t.push_back(u - std::sqrt(s));
      }
      if (!t.empty()) {
        const double c = Median(t);
        a.cx = base.x + c * l0.d.x;
        a.cy = base.y + c * l0.d.y;
      }
    } else {
      const double c = (a.cx - base.x) * l0.d.x + (a.cy - base.y) * l0.d.y;
      a.cx = base.x + c * l0.d.x;
      a.cy = base.y + c * l0.d.y;
    }
  }
}

FitLoop ToVertices(const FittedLoop& L) {
  FitLoop o;
  o.inner = L.inner;
  if (L.circle) {
    o.circle = true;
    o.cx = L.cx;
    o.cy = L.cy;
    o.r = L.r;
    return o;
  }
  const size_t m = L.prims.size();
  const int n = (int)L.pts.size();
  if (m < 2) return o;
  std::vector<Pt> v(m);  // v[i]: i. ögenin başlangıcı
  for (size_t i = 0; i < m; ++i) {
    const Prim& a = L.prims[(i + m - 1) % m];
    const Prim& b = L.prims[i];
    const Pt near = L.pts[((b.i0 % n) + n) % n];
    Pt p = near;
    // Teğet birleşme: yayın merkezinden doğruya dikme ayağı
    const Prim* arc = a.arc && (a.fillet || a.slotEnd) ? &a : (b.arc && (b.fillet || b.slotEnd) ? &b : nullptr);
    const Prim* ln = arc == &a ? &b : &a;
    if (arc && !ln->arc) {
      const double t = (arc->cx - ln->p.x) * ln->d.x + (arc->cy - ln->p.y) * ln->d.y;
      p = {ln->p.x + t * ln->d.x, ln->p.y + t * ln->d.y};
    } else if (!Intersect(a, b, near, p) || std::hypot(p.x - near.x, p.y - near.y) > 0.25 * std::max(a.len, b.len) + 3) {
      // Kesişmiyor: iki ögeye izdüşümün ortası
      auto proj = [&](const Prim& q) {
        if (q.arc) {
          const double d = std::max(1e-9, std::hypot(near.x - q.cx, near.y - q.cy));
          return Pt{q.cx + (near.x - q.cx) * q.r / d, q.cy + (near.y - q.cy) * q.r / d};
        }
        const double t = (near.x - q.p.x) * q.d.x + (near.y - q.p.y) * q.d.y;
        return Pt{q.p.x + t * q.d.x, q.p.y + t * q.d.y};
      };
      const Pt u = proj(a), w = proj(b);
      p = {0.5 * (u.x + w.x), 0.5 * (u.y + w.y)};
    }
    v[i] = p;
  }
  for (size_t i = 0; i < m; ++i) {
    const Prim& a = L.prims[i];
    const Pt &p = v[i], &q = v[(i + 1) % m];
    double bulge = 0;
    if (a.arc) {
      const double t0 = std::atan2(p.y - a.cy, p.x - a.cx), t1 = std::atan2(q.y - a.cy, q.x - a.cx);
      double sw = a.dir > 0 ? t1 - t0 : t0 - t1;
      while (sw < 1e-9) sw += 2 * kPi;
      while (sw > 2 * kPi) sw -= 2 * kPi;
      // Teğet yay hemen hemen sıfıra inmişse 2π'ye sarmasın
      if (sw > 1.9 * kPi && a.len < a.r) sw = 0;
      bulge = std::tan(std::min(sw, 1.96 * kPi) / 4) * a.dir;
    }
    if (std::hypot(q.x - p.x, q.y - p.y) < 1e-4) continue;
    o.v.push_back(p.x);
    o.v.push_back(p.y);
    o.v.push_back(bulge);
  }
  return o;
}

void Bounds(const FitLoop& l, double& x0, double& y0, double& x1, double& y1) {
  auto add = [&](double x, double y) {
    x0 = std::min(x0, x);
    x1 = std::max(x1, x);
    y0 = std::min(y0, y);
    y1 = std::max(y1, y);
  };
  if (l.circle) {
    add(l.cx - l.r, l.cy - l.r);
    add(l.cx + l.r, l.cy + l.r);
    return;
  }
  const size_t n = l.v.size() / 3;
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    const double ax = l.v[3 * i], ay = l.v[3 * i + 1], b = l.v[3 * i + 2], bx = l.v[3 * j], by = l.v[3 * j + 1];
    add(ax, ay);
    if (std::fabs(b) < 1e-9) continue;
    const double th = 4 * std::atan(b), c = std::hypot(bx - ax, by - ay);
    const double r = c / (2 * std::sin(th / 2));
    const double h = r * std::cos(th / 2);
    const double cx = 0.5 * (ax + bx) - h * (by - ay) / c, cy = 0.5 * (ay + by) + h * (bx - ax) / c;
    const double R = std::fabs(r), t0 = std::atan2(ay - cy, ax - cx);
    for (int q = 0; q < 4; ++q) {
      double d = q * kPi / 2 - t0;
      if (th > 0)
        while (d < 0) d += 2 * kPi;
      else
        while (d > 0) d -= 2 * kPi;
      if (std::fabs(d) < std::fabs(th)) add(cx + R * std::cos(q * kPi / 2), cy + R * std::sin(q * kPi / 2));
    }
  }
}

// Değerleri tolerans içinde kümeler; her kümenin ağırlıklı ortalamasını yazar.
int Cluster(std::vector<double>& v, const std::vector<double>& w, double tol, double rel) {
  std::vector<int> id(v.size());
  std::iota(id.begin(), id.end(), 0);
  std::sort(id.begin(), id.end(), [&](int a, int b) { return v[a] < v[b]; });
  int merged = 0;
  for (size_t i = 0; i < id.size();) {
    size_t j = i + 1;
    double s = v[id[i]] * w[id[i]], sw = w[id[i]];
    while (j < id.size() && v[id[j]] - s / sw < std::max(tol, rel * std::fabs(s / sw))) {
      s += v[id[j]] * w[id[j]];
      sw += w[id[j]];
      ++j;
    }
    if (j - i > 1) merged += (int)(j - i);
    for (size_t k = i; k < j; ++k) v[id[k]] = s / sw;
    i = j;
  }
  return merged;
}

double RoundTo(double v, double s) { return s > 0 ? std::round(v / s) * s : v; }

}  // namespace

// 45 derecelik pahların uçları da yuvarlanır (20,03 x 45 yerine 20 x 45). Yatay / düşey komşu
// kenarın verdiği ölçü değişmez; başka açıdaki kenarların açısı korunur.
static void SnapBevels(FitLoop& l, double x0, double y0, double step) {
  const size_t n = l.v.size() / 3;
  if (l.circle || n < 3) return;
  auto kind = [&](size_t i) {  // 0 başka, 1 yatay, 2 düşey, 3 pah
    const size_t j = (i + 1) % n;
    const double dx = std::fabs(l.v[3 * j] - l.v[3 * i]), dy = std::fabs(l.v[3 * j + 1] - l.v[3 * i + 1]);
    if (std::fabs(l.v[3 * i + 2]) > 1e-9) return 0;
    if (dy < 1e-6) return 1;
    if (dx < 1e-6) return 2;
    return std::fabs(dx - dy) < 2e-3 * std::max(dx, dy) && dx > 2 * step ? 3 : 0;
  };
  std::vector<int> k(n);
  for (size_t i = 0; i < n; ++i) k[i] = kind(i);
  std::vector<double> v = l.v;
  for (size_t i = 0; i < n; ++i) {
    const int a = k[(i + n - 1) % n], b = k[i];
    if (a != 3 && b != 3) continue;
    const int o = a == 3 ? b : a;
    // Pahın öteki ucu da düz kenara bağlı olmalı, yoksa açı bozulur
    const int far = a == 3 ? k[(i + n - 2) % n] : k[(i + 1) % n];
    if ((o != 1 && o != 2) || (far != 1 && far != 2)) continue;
    if (o == 1) v[3 * i] = x0 + RoundTo(l.v[3 * i] - x0, step);
    if (o == 2) v[3 * i + 1] = y0 + RoundTo(l.v[3 * i + 1] - y0, step);
  }
  l.v = v;
}

// Yüzeydeki kör delik / kir gibi koyu lekeler zemine benzerse parçada tırtıklı bir "delik" görünür:
// çok sayıda kısa doğru ve ortasına kadar giren girintiler. Böyle bir iz delik sayılmaz, çevresini
// saran daire olarak önerilir (kullanıcı karar verir). Frezeli / kamalı delikler etkilenmez.
static bool RaggedToCircle(FitLoop& l, double partSize) {
  const size_t n = l.v.size() / 3;
  if (l.circle || l.inner || n < 6) return false;
  double per = 0, x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
  std::vector<double> len(n);
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    len[i] = std::hypot(l.v[3 * j] - l.v[3 * i], l.v[3 * j + 1] - l.v[3 * i + 1]);
    per += len[i];
    x0 = std::min(x0, l.v[3 * i]);
    x1 = std::max(x1, l.v[3 * i]);
    y0 = std::min(y0, l.v[3 * i + 1]);
    y1 = std::max(y1, l.v[3 * i + 1]);
  }
  if (std::max(x1 - x0, y1 - y0) > 0.4 * partSize) return false;
  int shortLines = 0;
  for (size_t i = 0; i < n; ++i) shortLines += std::fabs(l.v[3 * i + 2]) < 1e-9 && len[i] < 0.115 * per;
  if (shortLines < 3) return false;
  const double cx = 0.5 * (x0 + x1), cy = 0.5 * (y0 + y1);
  double r = 0, rIn = 1e18;
  for (size_t i = 0; i < n; ++i) {
    const double q = std::hypot(l.v[3 * i] - cx, l.v[3 * i + 1] - cy);
    r = std::max(r, q);
    rIn = std::min(rIn, q);
  }
  if (rIn > 0.5 * r) return false;
  l.circle = l.inner = true;
  l.cx = cx;
  l.cy = cy;
  l.r = r;
  l.v.clear();
  return true;
}

// Deliğin yarısından çoğu tek bir çemberin üstündeyse ve kalanı bu çemberin içine giriyorsa
// (gölge ya da taban ışığı) delik yuvarlaktır. D delik ve kama yuvası bu koşula girmez.
static bool MostlyCircle(FitLoop& l) {
  const size_t n = l.v.size() / 3;
  if (l.circle || l.inner || n < 5) return false;
  struct Arc { double cx, cy, r, a; };
  std::vector<Arc> arcs;
  for (size_t i = 0; i < n; ++i) {
    const double b = l.v[3 * i + 2];
    if (std::fabs(b) < 0.05) continue;
    const size_t j = (i + 1) % n;
    const double ax = l.v[3 * i], ay = l.v[3 * i + 1];
    const double dx = l.v[3 * j] - ax, dy = l.v[3 * j + 1] - ay;
    const double c = std::hypot(dx, dy);
    if (c < 1e-9) continue;
    const double k = (1 - b * b) / (4 * b);
    arcs.push_back({ax + 0.5 * dx - k * dy, ay + 0.5 * dy + k * dx,
                    c * (1 + b * b) / (4 * std::fabs(b)), 4 * std::atan(std::fabs(b))});
  }
  for (const Arc& g : arcs) {
    double sum = 0;
    for (const Arc& o : arcs)
      if (std::hypot(o.cx - g.cx, o.cy - g.cy) < 0.06 * g.r && std::fabs(o.r - g.r) < 0.06 * g.r) sum += o.a;
    if (sum < 3.3) continue;
    bool inside = true;
    for (size_t i = 0; i < n && inside; ++i)
      inside = std::hypot(l.v[3 * i] - g.cx, l.v[3 * i + 1] - g.cy) < 1.05 * g.r;
    if (!inside) continue;
    const double cx = g.cx, cy = g.cy, r = g.r;
    l.circle = l.inner = true;
    l.cx = cx;
    l.cy = cy;
    l.r = r;
    l.v.clear();
    return true;
  }
  return false;
}

FitResult FitLoops(const std::vector<RawLoop>& loops, const FitOptions& opt) {
  FitResult out;
  if (loops.empty()) return out;
  const double H = opt.height;
  const bool persp = H > 1 && opt.thickness > 0 && opt.thickness < 0.8 * H;
  const double base = opt.mm * opt.extraScale;
  const double kTop = persp ? (H - opt.thickness) / H : 1.0;
  out.scale = base * kTop;
  std::vector<FittedLoop> F;
  const double pxmm = base;  // taban düzleminde bir piksel
  double noise = 0;
  int noiseN = 0;
  double partSize = 0;
  {
    double a0 = 1e18, a1 = -1e18, b0 = 1e18, b1 = -1e18;
    for (size_t i = 0; i + 1 < loops[0].pts.size(); i += 2) {
      a0 = std::min(a0, loops[0].pts[i]);
      a1 = std::max(a1, loops[0].pts[i]);
      b0 = std::min(b0, loops[0].pts[i + 1]);
      b1 = std::max(b1, loops[0].pts[i + 1]);
    }
    partSize = std::max(a1 - a0, b1 - b0) * out.scale;
  }
  for (const RawLoop& raw : loops) {
    if (raw.pts.size() < 16) continue;
    FittedLoop L;
    L.src = (int)(&raw - loops.data());
    L.hole = raw.hole;
    L.inner = raw.inner;
    std::vector<double> p = raw.pts;
    std::vector<double> x, y;
    if (raw.inner || raw.rim) {
      const size_t n = p.size() / 2;
      for (size_t i = 0; i < n; ++i) {
        x.push_back((p[2 * i] - opt.footX) * out.scale);
        y.push_back((p[2 * i + 1] - opt.footY) * out.scale);
      }
      L.circle = true;
      if (!FitCircleLsq(x, y, nullptr, L.cx, L.cy, L.r, &L.rms)) continue;
      F.push_back(L);
      continue;
    }
    // Yükseklik düzeltmesi: dışa bakan yüzü kameradan uzağa dönük kenarda üst ayrıt, kameraya
    // dönük kenarda (yan yüz görünür) alt ayrıt sınırdır. Yan yüz zeminle aynı renkteyse alt ayrıt
    // seçilemez, sınır her yerde üst ayrıttır: iki varsayım da denenir, düzgün olan kalır.
    const int nr = (int)p.size() / 2;
    const std::vector<double> sm = SmoothLoop(p, 2);
    const double sg = (SignedArea(p) > 0 ? 1.0 : -1.0) * (raw.hole ? -1.0 : 1.0);
    double band = 0;
    auto build = [&](bool allTop, FittedLoop& O, double& step, double& sigma, double& per) {
      std::vector<double> q(2 * nr), wt(nr, 1);
      for (int i = 0; i < nr; ++i) {
        const int a = (i + nr - 4) % nr, b = (i + 4) % nr;
        const double tx = sm[2 * b] - sm[2 * a], ty = sm[2 * b + 1] - sm[2 * a + 1];
        const double l = std::max(1e-9, std::hypot(tx, ty)), nx = ty * sg / l, ny = -tx * sg / l;
        const double rx = p[2 * i] - opt.footX, ry = p[2 * i + 1] - opt.footY;
        const double out2 = nx * rx + ny * ry;
        const double f = !persp ? 1.0 : (allTop || out2 >= 0 ? kTop : 1.0);
        q[2 * i] = rx * base * f;
        q[2 * i + 1] = ry * base * f;
        if (persp && !allTop && out2 < 0) {
          // Alt / üst ayrıt karışabilir: belirsizlik payı kadar gevşet
          const double e = -out2 * base * (1 - kTop);
          band = std::max(band, e);
          wt[i] = 1 / (1 + Sq(0.22 * e / (0.9 * pxmm + 0.03)));
        }
      }
      per = Perimeter(q);
      step = std::max({per / 900, 1.8 * pxmm, 0.02});
      const int n = std::max(24, (int)(per / step));
      step = per / n;
      // Ağırlıklar eşit aralıklı örneklere taşınır (nokta sırası korunur)
      std::vector<double> cum(nr + 1, 0);
      for (int i = 0; i < nr; ++i) {
        const int j = (i + 1) % nr;
        cum[i + 1] = cum[i] + std::hypot(q[2 * j] - q[2 * i], q[2 * j + 1] - q[2 * i + 1]);
      }
      const std::vector<double> r = Resample(q, n);
      O.pts.resize(n);
      O.w.assign(n, 1);
      for (int i = 0, k = 0; i < n; ++i) {
        O.pts[i] = {r[2 * i], r[2 * i + 1]};
        while (k + 1 < nr && cum[k + 1] < per * i / n) ++k;
        O.w[i] = wt[k];
      }
      std::vector<double> hf;
      for (int i = 0; i < n; ++i) {
        const Pt &a = O.pts[(i + n - 3) % n], &b = O.pts[i], &c = O.pts[(i + 3) % n];
        hf.push_back(std::fabs(b.x - 0.5 * (a.x + c.x)) + std::fabs(b.y - 0.5 * (a.y + c.y)));
      }
      sigma = std::max({0.8 * pxmm, 0.9 * Median(hf), 0.045}) * std::pow(2.0, (0.5 - Clamp(opt.detail, 0, 1)) * 3.0);
    };
    auto circle = [&](FittedLoop& O, double sigma, double per, double extra) {
      std::vector<double> d;
      x.clear();
      y.clear();
      for (const Pt& z : O.pts) {
        x.push_back(z.x);
        y.push_back(z.y);
      }
      double r, rms;
      if (!FitCircleLsq(x, y, &O.w, O.cx, O.cy, r, &rms, 12, 0.3 * sigma)) return 1e9;
      for (size_t i = 0; i < x.size(); ++i) d.push_back(std::fabs(std::hypot(x[i] - O.cx, y[i] - O.cy) - r));
      const double p90 = Percentile(d, 0.92);
      O.r = r;
      O.rms = rms;
      if (per < 0.82 * 2 * kPi * r || per > 1.2 * 2 * kPi * r) return 1e9;
      const double tol = std::max({2.2 * sigma, 0.018 * r, std::min(extra, 0.09 * r)});
      return p90 / tol;
    };
    double st1, sg1, p1, st2, sg2, p2;
    FittedLoop T;
    build(false, L, st1, sg1, p1);
    const double c1 = circle(L, sg1, p1, 0.35 * band);
    double c2 = 1e9;
    if (persp && band > 0) {
      build(true, T, st2, sg2, p2);
      T.hole = L.hole;
      T.src = L.src;
      c2 = circle(T, sg2, p2, 0);
    }
    // Küçük ve derin deliğin yalnız merceği görünüyorsa daire kaba bulunur (loose): eş deliklerden
    // düzeltilir.
    const bool loose = L.hole && c1 >= 1 && c2 >= 1 && band > 0 && std::min(c1, c2) < 3.2 && L.r < 0.16 * partSize && band > 0.12 * L.r;
    if (c1 < 1 || c2 < 1 || loose) {
      const bool top = c2 < 0.7 * c1;
      if (top) L = T;
      L.circle = true;
      L.loose = loose;
      noise += L.rms * L.rms * L.pts.size();
      noiseN += (int)L.pts.size();
      F.push_back(L);
      continue;
    }
    FitOutline(L, sg1, std::min(1.0, st1 / (4.5 * pxmm)), st1, kTop, pxmm);
    if (persp && band > 0) {
      FitOutline(T, sg2, std::min(1.0, st2 / (4.5 * pxmm)), st2, kTop, pxmm);
      if (T.prims.size() >= 2 && T.cost < L.cost - 20 && T.prims.size() <= L.prims.size()) L = T;
    }
    if (L.prims.size() < 2) {
      // Son çare: çokgen
      const int n = (int)L.pts.size(), c = std::min(n, 60);
      L.prims.clear();
      for (int i = 0; i < c; ++i) {
        Prim z;
        z.i0 = i * n / c;
        z.i1 = (i + 1) * n / c;
        z.len = (z.i1 - z.i0) * st1;
        FitLineRobust(Range(L.pts, z, 0.05, 0), z, sg1);
        L.prims.push_back(z);
      }
    }
    for (const Prim& z : L.prims) {
      const int cnt = z.i1 - z.i0;
      noise += z.rms * z.rms * cnt;
      noiseN += cnt;
    }
    F.push_back(std::move(L));
  }
  if (F.empty() || F[0].hole) return out;
  out.noise = noiseN ? std::sqrt(noise / noiseN) : 0;

  if (opt.tidy) {
    // 1) Genel doğrultu: 0 / 90'a yakın doğruların ağırlıklı ortalaması
    double s = 0, sw = 0;
    for (const FittedLoop& L : F)
      for (const Prim& p : L.prims) {
        if (p.arc) continue;
        double a = std::fmod(std::atan2(p.d.y, p.d.x) / kDeg + 720, 90);
        if (a > 45) a -= 90;
        if (std::fabs(a) < 3) {
          s += a * p.len * p.len;
          sw += p.len * p.len;
        }
      }
    const double rot = sw > 0 ? s / sw * kDeg : 0;
    out.rot = rot;
    const double c = std::cos(rot), sn = std::sin(rot);
    auto turn = [&](Pt& p) { p = {c * p.x + sn * p.y, -sn * p.x + c * p.y}; };
    for (FittedLoop& L : F) {
      Pt z{L.cx, L.cy};
      turn(z);
      L.cx = z.x;
      L.cy = z.y;
      for (Pt& p : L.pts) turn(p);
      for (Prim& p : L.prims) {
        turn(p.p);
        turn(p.d);
        Pt q{p.cx, p.cy};
        turn(q);
        p.cx = q.x;
        p.cy = q.y;
        if (p.arc) continue;
        // 2) 0 / 45 / 90 (ve daha dar toleransla 30 / 60) derecelere oturt
        const double a = std::atan2(p.d.y, p.d.x) / kDeg;
        const double tol = Clamp(std::atan2(0.5, std::max(1.0, p.len)) / kDeg, 0.5, 4.0);
        double best = a, bd = 1e9;
        for (int k = -12; k <= 12; ++k) {
          const double t = k * 15.0;
          const bool main = k % 3 == 0;
          if (!main && k % 2 != 0) continue;
          const double d = std::fabs(a - t);
          if (d < tol * (main ? 1 : 0.5) && d < bd) {
            bd = d;
            best = t;
          }
        }
        if (bd < 1e8) p.d = {std::cos(best * kDeg), std::sin(best * kDeg)};
        if (std::fabs(p.d.x) < 1e-9) p.d.x = 0;
        if (std::fabs(p.d.y) < 1e-9) p.d.y = 0;
      }
    }
  }
  for (FittedLoop& L : F) UpdateTangents(L, true);
  // Uçları hesaplanınca neredeyse sıfıra inen ögeleri at
  for (FittedLoop& L : F)
    for (bool ch = true; ch && L.prims.size() > 2;) {
      ch = false;
      const FitLoop v = ToVertices(L);
      const size_t m = v.v.size() / 3;
      if (m != L.prims.size()) break;
      for (size_t i = 0; i < m; ++i) {
        const size_t j = (i + 1) % m;
        if (std::hypot(v.v[3 * j] - v.v[3 * i], v.v[3 * j + 1] - v.v[3 * i + 1]) > std::max(0.3, 5 * pxmm)) continue;
        L.prims.erase(L.prims.begin() + i);
        UpdateTangents(L, true);
        ch = true;
        break;
      }
    }

  // Dış sınır
  auto bounds = [&](double& x0, double& y0, double& x1, double& y1) {
    x0 = y0 = 1e18;
    x1 = y1 = -1e18;
    Bounds(ToVertices(F[0]), x0, y0, x1, y1);
  };
  double x0, y0, x1, y1;
  bounds(x0, y0, x1, y1);
  const double size = std::max(x1 - x0, y1 - y0);

  if (opt.tidy) {
    const double tolP = 0.25 + 0.002 * size + 0.5 * pxmm;
    // 3) Eş çaplı delikler ve eş köşe yarıçapları
    std::vector<double> v, w;
    std::vector<double*> ref;
    for (FittedLoop& L : F)
      if (L.circle && L.hole && !L.loose) {
        v.push_back(L.r);
        w.push_back(1);
        ref.push_back(&L.r);
      }
    if (v.size() > 1) {
      out.equalHoles = Cluster(v, w, 0.5 * tolP, 0.035);
      for (size_t i = 0; i < ref.size(); ++i) *ref[i] = v[i];
    }
    for (FittedLoop& L : F) {
      if (!L.loose) continue;
      double bd = 0.22 * L.r, br = L.r;
      for (double r : v)
        if (std::fabs(r - L.r) < bd) {
          bd = std::fabs(r - L.r);
          br = r;
        }
      L.r = br;
    }
    v.clear();
    w.clear();
    ref.clear();
    for (FittedLoop& L : F)
      for (Prim& p : L.prims)
        if (p.arc && p.fillet) {
          v.push_back(p.r);
          w.push_back(p.len);
          ref.push_back(&p.r);
        }
    if (v.size() > 1) {
      Cluster(v, w, 0.35, 0.10);
      for (size_t i = 0; i < ref.size(); ++i) *ref[i] = v[i];
    }
    // 4) Simetri: eksene paralel doğrular ve delik merkezleri parça ortasına göre eşlenir
    for (int ax = 0; ax < 2; ++ax) {
      const double lo = ax ? y0 : x0, hi = ax ? y1 : x1, mid = 0.5 * (lo + hi);
      std::vector<double*> pos;
      std::vector<double> off, wt;
      for (FittedLoop& L : F) {
        if (L.circle && L.hole) {
          pos.push_back(ax ? &L.cy : &L.cx);
          wt.push_back(4 * L.r);
        }
        for (Prim& p : L.prims) {
          if (!p.arc && std::fabs(ax ? p.d.y : p.d.x) < 1e-6) {
            pos.push_back(ax ? &p.p.y : &p.p.x);
            wt.push_back(p.len);
          }
          if (p.arc && p.slotEnd) {
            pos.push_back(ax ? &p.cy : &p.cx);
            wt.push_back(p.len);
          }
        }
      }
      for (double* q : pos) off.push_back(std::fabs(*q - mid));
      out.symmetric += Cluster(off, wt, tolP, 0);
      for (size_t i = 0; i < pos.size(); ++i) {
        const double sgn = *pos[i] >= mid ? 1 : -1;
        *pos[i] = mid + (off[i] < tolP ? 0 : sgn * off[i]);
      }
    }
    for (FittedLoop& L : F) UpdateTangents(L, false);
  }
  if (opt.roundStep > 0) {
    bounds(x0, y0, x1, y1);
    const double st = opt.roundStep;
    const double rs = std::min(st, 0.5);
    for (int ax = 0; ax < 2; ++ax) {
      const double lo = ax ? y0 : x0, hi = ax ? y1 : x1, mid = 0.5 * (lo + hi);
      const double W = std::max(st, RoundTo(hi - lo, st));
      std::vector<double*> pos;
      for (FittedLoop& L : F) {
        if (L.circle && L.hole) pos.push_back(ax ? &L.cy : &L.cx);
        for (Prim& p : L.prims) {
          if (!p.arc && std::fabs(ax ? p.d.y : p.d.x) < 1e-6) pos.push_back(ax ? &p.p.y : &p.p.x);
          if (p.arc && p.slotEnd) pos.push_back(ax ? &p.cy : &p.cx);
        }
      }
      std::vector<double> nv(pos.size());
      for (size_t i = 0; i < pos.size(); ++i) {
        const double o = *pos[i] - mid;
        bool pair = std::fabs(o) < 1e-6;
        for (size_t j = 0; j < pos.size() && !pair; ++j) pair = i != j && std::fabs(*pos[j] - mid + o) < 1e-6;
        // Simetrik çift: aralarındaki ölçü yuvarlanır; tekler sol / üst kenardan
        nv[i] = pair ? mid + 0.5 * RoundTo(2 * o, st) : (mid - 0.5 * W) + RoundTo(*pos[i] - lo, st);
      }
      for (size_t i = 0; i < pos.size(); ++i) *pos[i] = nv[i];
    }
    for (FittedLoop& L : F) {
      if (L.circle) L.r = std::max(0.5 * rs, RoundTo(2 * L.r, rs) / 2);
      for (Prim& p : L.prims)
        if (p.arc && p.fillet) p.r = std::max(rs, RoundTo(p.r, rs));
    }
    for (FittedLoop& L : F) UpdateTangents(L, false);
  }
  for (const FittedLoop& L : F) {
    FitLoop l = ToVertices(L);
    l.src = L.src;
    if (L.hole && !MostlyCircle(l)) RaggedToCircle(l, size);
    if (l.circle || l.v.size() >= 6) out.loops.push_back(std::move(l));
  }
  if (out.loops.empty() || out.loops[0].inner) return out;
  x0 = y0 = 1e18;
  x1 = y1 = -1e18;
  Bounds(out.loops[0], x0, y0, x1, y1);
  if (opt.roundStep > 0)
    for (FitLoop& l : out.loops) SnapBevels(l, x0, y0, opt.roundStep);
  out.width = x1 - x0;
  out.heightMm = y1 - y0;
  out.ok = out.width > 0 && out.heightMm > 0;
  return out;
}

bool FitCirclePoints(const std::vector<double>& pts, const std::vector<double>& weight, double sigma, CircleFit& out) {
  std::vector<double> x, y;
  for (size_t i = 0; i + 1 < pts.size(); i += 2) {
    x.push_back(pts[i]);
    y.push_back(pts[i + 1]);
  }
  const size_t n = x.size();
  if (n < 12) return false;
  if (!FitCircleLsq(x, y, weight.size() == n ? &weight : nullptr, out.cx, out.cy, out.r, &out.rms, 12, 0.3 * sigma)) return false;
  std::vector<double> d;
  std::array<int, 24> bin{};
  for (size_t i = 0; i < n; ++i) {
    d.push_back(std::fabs(std::hypot(x[i] - out.cx, y[i] - out.cy) - out.r));
    ++bin[(int)((std::atan2(y[i] - out.cy, x[i] - out.cx) / kPi + 1) * 12) % 24];
  }
  int seen = 0, gap = 0, run = 0;
  for (int i = 0; i < 48; ++i) {
    run = bin[i % 24] ? 0 : run + 1;
    gap = std::max(gap, run);
    if (i < 24) seen += bin[i] > 0;
  }
  out.p90 = Percentile(d, 0.92);
  out.coverage = seen / 24.0;
  out.gap = std::min(gap, 24) / 24.0;
  return out.r > 0;
}

bool TiltFromEdges(Pose& pose, const CoinFit& coin, double coinDiameter, double coinThickness,
                   int imgW, int imgH, const Rectified& rect, const RawLoop& outer) {
  const int n = (int)(outer.pts.size() / 2);
  if (!pose.ok || n < 40) return false;
  auto X = [&](int i) { return outer.pts[2 * (size_t)(((i % n) + n) % n)]; };
  auto Y = [&](int i) { return outer.pts[2 * (size_t)(((i % n) + n) % n) + 1]; };
  double bx0 = 1e18, by0 = 1e18, bx1 = -1e18, by1 = -1e18;
  int i0 = 0;
  for (int i = 0; i < n; ++i) {
    if (X(i) + Y(i) < X(i0) + Y(i0)) i0 = i;
    bx0 = std::min(bx0, X(i));
    bx1 = std::max(bx1, X(i));
    by0 = std::min(by0, Y(i));
    by1 = std::max(by1, Y(i));
  }
  const double diag = std::hypot(bx1 - bx0, by1 - by0);
  // Kaba çokgen (Douglas-Peucker), sonra her uzun kenara ham noktalardan doğru
  int far = i0;
  double fd = 0;
  for (int i = 0; i < n; ++i) {
    const double d = std::hypot(X(i) - X(i0), Y(i) - Y(i0));
    if (d > fd) {
      fd = d;
      far = i;
    }
  }
  if (far < i0) far += n;
  std::vector<int> keep{i0, far};
  std::vector<std::pair<int, int>> todo{{i0, far}, {far, i0 + n}};
  while (!todo.empty()) {
    const auto [a, b] = todo.back();
    todo.pop_back();
    const double dx = X(b) - X(a), dy = Y(b) - Y(a), l = std::max(1e-9, std::hypot(dx, dy));
    double md = 0;
    int mi = -1;
    for (int i = a + 1; i < b; ++i) {
      const double d = std::fabs((X(i) - X(a)) * dy - (Y(i) - Y(a)) * dx) / l;
      if (d > md) {
        md = d;
        mi = i;
      }
    }
    if (md > 1.8 && mi > a) {
      keep.push_back(mi);
      todo.push_back({a, mi});
      todo.push_back({mi, b});
    }
  }
  std::sort(keep.begin(), keep.end());
  struct Seg {
    double u0, v0, u1, v1, sigma, a;
  };
  std::vector<Seg> segs;
  const Frame f0 = MakeFrame(pose.n);
  auto toPhoto = [&](double i, double j, double& u, double& v) {
    const double px = rect.x0 + i * rect.mm, py = rect.y0 + j * rect.mm, H = pose.height;
    double q[3];
    for (int k = 0; k < 3; ++k) q[k] = -H * f0.n[k] + px * f0.e1[k] + py * f0.e2[k];
    if (q[2] < 1e-6) return false;
    u = pose.f * q[0] / q[2] + pose.cx;
    v = pose.f * q[1] / q[2] + pose.cy;
    return true;
  };
  for (size_t k = 0; k < keep.size(); ++k) {
    const int a = keep[k], b = k + 1 < keep.size() ? keep[k + 1] : keep[0] + n;
    const double len = std::hypot(X(b) - X(a), Y(b) - Y(a));
    if (len < std::max(36.0, 0.12 * diag)) continue;
    const int cut = std::max(3, (int)(0.08 * (b - a)));  // köşe ve radyüs payı
    double sx = 0, sy = 0, sxx = 0, sxy = 0, syy = 0;
    int m = 0;
    for (int i = a + cut; i <= b - cut; ++i, ++m) {
      sx += X(i);
      sy += Y(i);
    }
    if (m < 12) continue;
    sx /= m;
    sy /= m;
    for (int i = a + cut; i <= b - cut; ++i) {
      sxx += Sq(X(i) - sx);
      syy += Sq(Y(i) - sy);
      sxy += (X(i) - sx) * (Y(i) - sy);
    }
    const double th = 0.5 * std::atan2(2 * sxy, sxx - syy), c = std::cos(th), s = std::sin(th);
    const double rms = std::sqrt(std::max(0.0, (sxx * s * s - 2 * sxy * s * c + syy * c * c) / m));
    if (rms > 1.3) continue;
    Seg g{};
    if (!toPhoto(sx - 0.5 * len * c, sy - 0.5 * len * s, g.u0, g.v0) || !toPhoto(sx + 0.5 * len * c, sy + 0.5 * len * s, g.u1, g.v1)) continue;
    g.sigma = 0.15 * kDeg + 0.6 / len;
    segs.push_back(g);
  }
  if (segs.size() < 3) return false;
  // Algılayıcı varsa yalnız küçük bir düzeltme yapılabilir (algılayıcı payı + masanın eğimi)
  const bool sensor = pose.tiltSigma < 1;
  const double priorSigma = (sensor ? 0.7 : 4.0) * kDeg;
  auto fold = [](double a) { return a - 0.5 * kPi * std::round(a / (0.5 * kPi)); };
  auto normal = [&](double tx, double ty, double* o) {
    for (int k = 0; k < 3; ++k) o[k] = f0.n[k] + tx * f0.e1[k] + ty * f0.e2[k];
  };
  // Verilen eğimde kenarların ortak dik eksen takımından sapması
  auto cost = [&](double tx, double ty, bool prior) {
    double nn[3];
    normal(tx, ty, nn);
    const Frame f = MakeFrame(nn);
    double c4 = 0, s4 = 0;
    for (Seg& g : segs) {
      double ax, ay, bx, by;
      if (!ToPlane(pose, f, 1, g.u0, g.v0, ax, ay) || !ToPlane(pose, f, 1, g.u1, g.v1, bx, by)) return 1e18;
      g.a = std::atan2(by - ay, bx - ax);
      c4 += std::cos(4 * g.a) / Sq(g.sigma);
      s4 += std::sin(4 * g.a) / Sq(g.sigma);
    }
    const double ref = 0.25 * std::atan2(s4, c4);
    double e = prior ? (Sq(tx) + Sq(ty)) / Sq(priorSigma) : 0;
    for (Seg& g : segs) {
      g.a = fold(g.a - ref);
      e += Sq(g.a / g.sigma);
    }
    return e;
  };
  // Dik takıma uymayan (eğik) kenarlar baştan ayrılır. Eksen, en çok kenar uzunluğunu toplayan yöndür.
  {
    cost(0, 0, false);
    double best = -1, ref = 0;
    for (const Seg& r : segs) {
      double w = 0;
      for (const Seg& g : segs)
        if (std::fabs(fold(g.a - r.a)) < 5 * kDeg) w += std::hypot(g.u1 - g.u0, g.v1 - g.v0);
      if (w > best) {
        best = w;
        ref = r.a;
      }
    }
    std::vector<Seg> in;
    for (const Seg& g : segs)
      if (std::fabs(fold(g.a - ref)) < 5 * kDeg) in.push_back(g);
    segs.swap(in);
  }
  if (segs.size() < 3) return false;
  double tx = 0, ty = 0, best = cost(0, 0, true);
  for (double st = 1.0 * kDeg; st > 0.01 * kDeg; st *= 0.5)
    for (int it = 0; it < 24; ++it) {
      double nx = tx, ny = ty, nb = best;
      for (int a = -1; a <= 1; ++a)
        for (int b = -1; b <= 1; ++b) {
          const double e = cost(tx + a * st, ty + b * st, true);
          if (e < nb) {
            nb = e;
            nx = tx + a * st;
            ny = ty + b * st;
          }
        }
      if (nb >= best) break;
      tx = nx;
      ty = ny;
      best = nb;
    }
  const double chi = cost(tx, ty, false);
  if (chi > 9.0 * segs.size() || std::hypot(tx, ty) > (sensor ? 2.0 : 14.0) * kDeg)
    return false;  // parça dik kenarlı değil (ör. hafif konik)
  // Belirsizlik: maliyetin eğriliğinden (iki yönün kötüsü)
  const double h = 0.3 * kDeg, c0 = cost(tx, ty, true);
  const double hxx = (cost(tx + h, ty, true) - 2 * c0 + cost(tx - h, ty, true)) / (h * h);
  const double hyy = (cost(tx, ty + h, true) - 2 * c0 + cost(tx, ty - h, true)) / (h * h);
  const double hxy = (cost(tx + h, ty + h, true) - cost(tx + h, ty - h, true) - cost(tx - h, ty + h, true) + cost(tx - h, ty - h, true)) / (4 * h * h);
  const double mean = 0.5 * (hxx + hyy), dif = std::hypot(0.5 * (hxx - hyy), hxy), low = std::max(1e-9, mean - dif);
  double nn[3];
  normal(tx, ty, nn);
  const double up[3] = {nn[0], -nn[1], -nn[2]};
  Pose q = SolvePose(coin, coinDiameter, coinThickness, pose.f, imgW, imgH, up);
  if (!q.ok) return false;
  q.tiltSigma = sensor ? 0.6 : Clamp(1.3 * std::sqrt(2.0 / low) / kDeg, 0.8, 2.5);
  pose = q;
  return true;
}

double EstimateError(const Pose& pose, double L, double coinDistance, double thickness, double noise,
                     bool calibrated) {
  const double H = std::max(50.0, pose.height);
  const double sTilt = Clamp(pose.tiltSigma, 0.6, 2.5) * kDeg;
  const double edge = 0.05 + 0.7 * noise;
  // Eğim hatası ölçeği konuma göre değiştirir: para ile parça arası ve parça boyunca
  const double inPart = sTilt * L / H * 0.35 * L;
  if (calibrated) return 1.64 * std::hypot(edge, 0.35 * inPart);
  const double coin = pose.coinError / 1.64 * L;
  const double tilt = sTilt * coinDistance / H * L;
  const double thick = 0.02 * thickness / H * L + 0.15 / H * L;
  return 1.64 * std::sqrt(Sq(coin) + Sq(tilt) + Sq(inPart) + Sq(thick) + Sq(edge));
}

}  // namespace photo
}  // namespace stepviewer
