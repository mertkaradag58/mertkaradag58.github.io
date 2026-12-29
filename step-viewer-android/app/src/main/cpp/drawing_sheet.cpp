#include "drawing_sheet.h"

#include "hole_finder.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepGProp.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRepLib.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <GProp_GProps.hxx>
#include <HLRAlgo_Projector.hxx>
#include <HLRBRep_PolyAlgo.hxx>
#include <HLRBRep_PolyHLRToShape.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Ax2.hxx>
#include <gp_Ax3.hxx>
#include <gp_Trsf.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <unordered_map>

namespace stepviewer {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kPapers[5][2] = {{297, 210}, {420, 297}, {594, 420}, {841, 594}, {1189, 841}};
const char* const kPaperNames[5] = {"A4", "A3", "A2", "A1", "A0"};
constexpr int kZoneCols[5] = {6, 8, 12, 16, 24};
constexpr int kZoneRows[5] = {4, 6, 8, 12, 16};
constexpr double kScales[] = {50, 20, 10, 5, 2, 1, 0.5, 0.2, 0.1, 0.05, 0.02, 0.01, 0.005, 0.002, 0.001};
constexpr int kScaleCount = sizeof(kScales) / sizeof(kScales[0]);

constexpr double kDimText = 3.5;    // ölçü yazısı yüksekliği
constexpr double kDimFirst = 9.0;   // görünüşten ilk ölçü çizgisine
constexpr double kDimStep = 7.0;    // ardışık ölçü çizgileri arası
constexpr double kTitleW = 180.0;   // antet genişliği (ISO 7200)
constexpr double kTitleH = 40.0;
constexpr double kBomRow = 6.0;

enum ViewId { kFront = 0, kTop = 1, kSide = 2, kIso = 3, kSection = 4, kViewCount = 5 };
enum Side { kSideTop = 0, kSideBottom = 1, kSideLeft = 2, kSideRight = 3 };

// ------------------------------------------------------------------ yardımcılar

// Ölçü sembolleri (özel kullanım kod noktaları): Out::Text bunları çizgi olarak çizer; PDF ve
// ASCII DXF'te yazı tipine bağlı kalmaz.
#define SYM_DEPTH "\xEE\x80\x81"  // U+E001 derinlik (ISO 129-1)
#define SYM_BORE "\xEE\x80\x82"   // U+E002 düz (silindirik) havşa
#define SYM_SINK "\xEE\x80\x83"   // U+E003 konik havşa
const char* const kSymDepth = SYM_DEPTH;
const char* const kSymBore = SYM_BORE;
const char* const kSymSink = SYM_SINK;

// Arial / Roboto'da yaklaşık karakter genişliği (büyük harf yüksekliğinin katı).
double CharW(unsigned c) {
  if (c >= 0xE001 && c <= 0xE003) return 1.5;
  if (c >= '0' && c <= '9') return 0.78;
  switch (c) {
    case ' ': case 'i': case 'l': case 'j': case '.': case ',': case '\'': case 'I': case '|': case ':':
    case ';': case '!': case 0x130: case 0x131:
      return 0.39;
    case 'f': case 't': case 'r': case '(': case ')': case '-': case '/': case 0xB0:
      return 0.5;
    case 'm': case 'w': return 1.17;
    case 'M': case 'W': case '%': return 1.2;
    case 0xD8: case 0xD7: case 0xB1: case '=': case '+': return 0.95;
    default: break;
  }
  return c >= 'A' && c <= 'Z' ? 0.95 : (c > 0x7F ? 0.86 : 0.76);
}

// UTF-8 çözümle: s[i]'den bir kod noktası, i ilerler.
unsigned NextCp(const std::string& s, size_t& i) {
  const unsigned char c = static_cast<unsigned char>(s[i++]);
  int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  unsigned v = n == 3 ? c & 7 : n == 2 ? c & 15 : n == 1 ? c & 31 : c;
  while (n-- > 0 && i < s.size()) v = (v << 6) | (static_cast<unsigned char>(s[i++]) & 63);
  return v;
}

double TextW(const std::string& s, double h) {
  double w = 0;
  for (size_t i = 0; i < s.size();) w += CharW(NextCp(s, i));
  return w * h;
}

struct Seg {
  double x1, y1, x2, y2;
};

struct Poly2 {
  std::vector<double> xy;
};

class Out {
 public:
  explicit Out(DrawingSheetResult& r) : r_(r) {}

  void Poly(int style, const std::vector<double>& xy) {
    if (xy.size() < 4) return;
    r_.ops.push_back(kOpPolyline);
    r_.ops.push_back(static_cast<float>(style));
    r_.ops.push_back(static_cast<float>(xy.size() / 2));
    for (double v : xy) r_.ops.push_back(static_cast<float>(v));
  }
  void Line(int style, double x1, double y1, double x2, double y2) { Poly(style, {x1, y1, x2, y2}); }
  void Rect(int style, double l, double t, double r, double b) { Poly(style, {l, t, r, t, r, b, l, b, l, t}); }
  void Fill(const std::vector<double>& xy) {
    if (xy.size() < 6) return;
    r_.ops.push_back(kOpFill);
    r_.ops.push_back(static_cast<float>(xy.size() / 2));
    for (double v : xy) r_.ops.push_back(static_cast<float>(v));
  }
  void Circle(int style, double cx, double cy, double rad) {
    r_.ops.insert(r_.ops.end(), {static_cast<float>(kOpCircle), static_cast<float>(style),
                                 static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(rad)});
  }
  void Text(double x, double y, double h, double angle, int ha, int va, bool bold, double maxW,
            const std::string& s) {
    if (s.empty()) return;
    if (s.find("\xEE\x80") != std::string::npos) {
      Rich(x, y, h, angle, ha, va, bold, s);
      return;
    }
    r_.strings.push_back(s);
    r_.ops.insert(r_.ops.end(),
                  {static_cast<float>(kOpText), static_cast<float>(x), static_cast<float>(y),
                   static_cast<float>(h), static_cast<float>(angle), static_cast<float>(ha),
                   static_cast<float>(va), bold ? 1.0f : 0.0f, static_cast<float>(maxW),
                   static_cast<float>(r_.strings.size() - 1)});
  }
  // Sembol içeren yazı: sembol çizgilerle, aralar ayrı metinlerle
  void Rich(double x, double y, double h, double angle, int ha, int va, bool bold, const std::string& s) {
    const double a = angle * kPi / 180, ux = std::cos(a), uy = -std::sin(a), vx = -std::sin(a), vy = -std::cos(a);
    double u = ha == 1 ? -0.5 * TextW(s, h) : ha == 2 ? -TextW(s, h) : 0;
    const double v0 = va == 1 ? -0.5 * h : va == 2 ? -h : 0;
    auto X = [&](double p, double q) { return x + ux * p + vx * (v0 + q); };
    auto Y = [&](double p, double q) { return y + uy * p + vy * (v0 + q); };
    auto line = [&](std::initializer_list<double> uv) {
      std::vector<double> xy;
      for (auto it = uv.begin(); it != uv.end(); it += 2) {
        xy.push_back(X(u + it[0] * h, it[1] * h));
        xy.push_back(Y(u + it[0] * h, it[1] * h));
      }
      Poly(kStyleThin, xy);
    };
    std::string run;
    auto flush = [&]() {
      if (run.empty()) return;
      const double w = TextW(run, h);
      size_t b = run.find_first_not_of(' ');
      if (b != std::string::npos) {
        const double lead = TextW(run.substr(0, b), h);
        Text(X(u + lead, 0), Y(u + lead, 0), h, angle, 0, 0, bold, 0, run.substr(b));
      }
      u += w;
      run.clear();
    };
    for (size_t i = 0; i < s.size();) {
      const size_t i0 = i;
      const unsigned c = NextCp(s, i);
      if (c < 0xE001 || c > 0xE003) {
        run.append(s, i0, i - i0);
        continue;
      }
      flush();
      if (c == 0xE001) {
        line({0.15, 1.0, 1.15, 1.0});
        line({0.65, 1.0, 0.65, 0.35});
        Fill({X(u + 0.65 * h, 0), Y(u + 0.65 * h, 0), X(u + 0.42 * h, 0.5 * h), Y(u + 0.42 * h, 0.5 * h),
              X(u + 0.88 * h, 0.5 * h), Y(u + 0.88 * h, 0.5 * h)});
      } else if (c == 0xE002) {
        line({0.1, 0.62, 0.1, 0.05, 1.2, 0.05, 1.2, 0.62});
      } else {
        line({0.1, 0.75, 0.65, 0.05, 1.2, 0.75});
      }
      u += 1.5 * h;
    }
    flush();
  }
  // Ok başı: uç (tx, ty), (dx, dy) okun gösterdiği yön.
  void Arrow(double tx, double ty, double dx, double dy, double len = 3.0) {
    const double l = std::hypot(dx, dy);
    if (l < 1e-9) return;
    dx /= l;
    dy /= l;
    const double w = len * 0.17;
    Fill({tx, ty, tx - dx * len - dy * w, ty - dy * len + dx * w, tx - dx * len + dy * w,
          ty - dy * len - dx * w});
  }
  void Dot(double x, double y, double rad) {
    std::vector<double> xy;
    for (int i = 0; i < 12; ++i) {
      const double a = i * kPi / 6;
      xy.push_back(x + rad * std::cos(a));
      xy.push_back(y + rad * std::sin(a));
    }
    Fill(xy);
  }

 private:
  DrawingSheetResult& r_;
};

std::string Num(double v, const std::string& dec) {
  if (std::fabs(v) < 0.005) v = 0;
  char b[48];
  // küçük parçalarda (ör. 0,075) iki hane yetmez
  std::snprintf(b, sizeof(b), std::fabs(v) < 0.1 ? "%.3f" : "%.2f", v);
  std::string s(b);
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  const size_t p = s.find('.');
  if (p != std::string::npos) s.replace(p, 1, dec);
  return s;
}

std::string T(const DrawingSheetRequest& req, const char* key, const char* fallback = "") {
  auto it = req.text.find(key);
  return it == req.text.end() ? std::string(fallback) : it->second;
}

// Kullanıcının ölçüye eklediği tolerans: "H7", "±0,1", "+0,02 / 0" (metin anahtarı "tol:<ölçü anahtarı>")
std::string WithTol(const DrawingSheetRequest& req, const std::string& key, const std::string& text) {
  const std::string t = T(req, ("tol:" + key).c_str());
  return t.empty() ? text : text + " " + t;
}

// Yerel ayardan bağımsız ondalık sayı okur ("8.5").
double ToNumber(const std::string& s) {
  double v = 0, k = 0;
  for (char c : s) {
    if (c == '.') {
      k = 1;
    } else if (c >= '0' && c <= '9') {
      if (k > 0) {
        k *= 0.1;
        v += k * (c - '0');
      } else {
        v = 10 * v + (c - '0');
      }
    }
  }
  return v;
}

// Matkap ya da diş dibi çapından metrik kaba diş (yoksa 0). Yalnız karışma ihtimali düşük çaplar;
// Ø5 ve Ø14 geçiş deliği de olabildiğinden yalnız kör delikte diş sayılır.
// hint: fotoğraftan modelde kullanıcının seçtiği dişler, "çap:diş;çap:diş" (diş 0: düz delik).
double ThreadOf(double d, bool through, const std::string& hint = "") {
  for (size_t i = 0; i < hint.size();) {
    const size_t e = std::min(hint.find(';', i), hint.size()), c = hint.find(':', i);
    if (c != std::string::npos && c < e && std::fabs(ToNumber(hint.substr(i, c - i)) - d) < 0.006)
      return ToNumber(hint.substr(c + 1, e - c - 1));
    i = e + 1;
  }
  static const double tap[][3] = {
      {2.5, 2.459, 3}, {3.3, 3.242, 4}, {4.2, 4.134, 5}, {5.0, 4.917, 6}, {6.8, 6.647, 8}, {8.5, 8.376, 10},
      {10.2, 10.106, 12}, {14.0, 13.835, 16}, {17.5, 17.294, 20}, {21.0, 20.752, 24}, {26.5, 26.211, 30}};
  for (const auto& t : tap) {
    const bool drill = std::fabs(d - t[0]) < 0.011, minor = std::fabs(d - t[1]) < 0.006;
    if (!drill && !minor) continue;
    if (drill && through && std::fabs(t[0] - std::lround(t[0])) < 1e-6) return 0;
    return t[2];
  }
  return 0;
}

// Genel düzlemsellik değeri (ISO 2768-2 K), boya göre
std::string GeoTol(double len, const std::string& dec) {
  return Num(len <= 10 ? 0.05 : len <= 30 ? 0.1 : len <= 100 ? 0.2 : len <= 300 ? 0.4 : len <= 1000 ? 0.6 : 0.8, dec);
}

std::string ScaleText(double s) {
  char b[32];
  if (s >= 1) {
    std::snprintf(b, sizeof(b), "%d:1", static_cast<int>(std::lround(s)));
  } else {
    std::snprintf(b, sizeof(b), "1:%ld", std::lround(1.0 / s));
  }
  return b;
}

// ------------------------------------------------------------------ HLR

void AddEdges(const TopoDS_Shape& s, std::vector<Seg>& out) {
  if (s.IsNull()) return;
  try {
    BRepLib::BuildCurves3d(s);
  } catch (const Standard_Failure&) {
  }
  for (TopExp_Explorer ex(s, TopAbs_EDGE); ex.More(); ex.Next()) {
    const TopoDS_Edge& e = TopoDS::Edge(ex.Current());
    if (BRep_Tool::Degenerated(e)) continue;
    try {
      BRepAdaptor_Curve c(e);
      const double f = c.FirstParameter(), l = c.LastParameter();
      if (c.GetType() == GeomAbs_Line) {
        const gp_Pnt a = c.Value(f), b = c.Value(l);
        out.push_back({a.X(), a.Y(), b.X(), b.Y()});
        continue;
      }
      GCPnts_QuasiUniformDeflection disc(c, 0.005, f, l);
      if (!disc.IsDone() || disc.NbPoints() < 2) continue;
      gp_Pnt prev = disc.Value(1);
      for (int i = 2; i <= disc.NbPoints(); ++i) {
        const gp_Pnt p = disc.Value(i);
        out.push_back({prev.X(), prev.Y(), p.X(), p.Y()});
        prev = p;
      }
    } catch (const Standard_Failure&) {
    }
  }
}

struct PtKey {
  long long x, y;
  bool operator==(const PtKey& o) const { return x == o.x && y == o.y; }
};
struct PtKeyHash {
  size_t operator()(const PtKey& k) const {
    return std::hash<long long>()(k.x * 73856093LL ^ k.y * 19349663LL);
  }
};

PtKey Key(double x, double y) { return {std::llround(x * 2000.0), std::llround(y * 2000.0)}; }

// Uç uca eklenen segmentleri çoklu çizgiye birleştirir (kesikli desen kopmasın, DXF küçülsün).
void Chain(const std::vector<Seg>& segs, std::vector<Poly2>& out) {
  std::unordered_map<PtKey, std::vector<int>, PtKeyHash> ends;
  ends.reserve(segs.size() * 2);
  std::vector<char> used(segs.size(), 0);
  for (size_t i = 0; i < segs.size(); ++i) {
    const Seg& s = segs[i];
    if (std::hypot(s.x2 - s.x1, s.y2 - s.y1) < 1e-6) {
      used[i] = 1;
      continue;
    }
    ends[Key(s.x1, s.y1)].push_back(static_cast<int>(i * 2));
    ends[Key(s.x2, s.y2)].push_back(static_cast<int>(i * 2 + 1));
  }
  auto take = [&](double x, double y, double& nx, double& ny) -> bool {
    auto it = ends.find(Key(x, y));
    if (it == ends.end()) return false;
    for (int ref : it->second) {
      const int si = ref / 2;
      if (used[static_cast<size_t>(si)]) continue;
      used[static_cast<size_t>(si)] = 1;
      const Seg& s = segs[static_cast<size_t>(si)];
      if (ref % 2 == 0) {
        nx = s.x2;
        ny = s.y2;
      } else {
        nx = s.x1;
        ny = s.y1;
      }
      return true;
    }
    return false;
  };
  for (size_t i = 0; i < segs.size(); ++i) {
    if (used[i]) continue;
    used[i] = 1;
    std::vector<double> fwd = {segs[i].x2, segs[i].y2};
    std::vector<double> back = {segs[i].x1, segs[i].y1};
    double nx, ny;
    while (take(fwd[fwd.size() - 2], fwd.back(), nx, ny)) {
      fwd.push_back(nx);
      fwd.push_back(ny);
    }
    while (take(back[back.size() - 2], back.back(), nx, ny)) {
      back.push_back(nx);
      back.push_back(ny);
    }
    Poly2 p;
    for (size_t k = back.size(); k >= 2; k -= 2) {
      p.xy.push_back(back[k - 2]);
      p.xy.push_back(back[k - 1]);
    }
    p.xy.insert(p.xy.end(), fwd.begin(), fwd.end());
    // Doğrusal ara noktaları at
    Poly2 q;
    for (size_t k = 0; k + 1 < p.xy.size(); k += 2) {
      const double x = p.xy[k], y = p.xy[k + 1];
      if (q.xy.size() >= 4) {
        const size_t n = q.xy.size();
        const double ax = q.xy[n - 4], ay = q.xy[n - 3], bx = q.xy[n - 2], by = q.xy[n - 1];
        const double ux = bx - ax, uy = by - ay, vx = x - bx, vy = y - by;
        const double lu = std::hypot(ux, uy), lv = std::hypot(vx, vy);
        if (lu > 0 && lv > 0 && std::fabs(ux * vy - uy * vx) / (lu * lv) < 2e-4 && ux * vx + uy * vy > 0) {
          q.xy[n - 2] = x;
          q.xy[n - 1] = y;
          continue;
        }
      }
      q.xy.push_back(x);
      q.xy.push_back(y);
    }
    if (q.xy.size() >= 4) out.push_back(std::move(q));
  }
}

struct ViewDef {
  gp_XYZ dir, xdir, ydir;
  bool used = false;
  std::vector<Poly2> vis, hid;
  // Görünüş kutusu (görünüş koordinatı, y yukarı)
  double x0 = 0, y0 = 0, x1 = 1, y1 = 1;
  gp_Pnt2d P(const gp_XYZ& p) const { return gp_Pnt2d(p.Dot(xdir), p.Dot(ydir)); }
  double W() const { return x1 - x0; }
  double H() const { return y1 - y0; }
};

void Bounds(ViewDef& v) {
  double a = 1e300, b = 1e300, c = -1e300, d = -1e300;
  for (const auto* lst : {&v.vis, &v.hid}) {
    for (const Poly2& p : *lst) {
      for (size_t i = 0; i + 1 < p.xy.size(); i += 2) {
        a = std::min(a, p.xy[i]);
        c = std::max(c, p.xy[i]);
        b = std::min(b, p.xy[i + 1]);
        d = std::max(d, p.xy[i + 1]);
      }
    }
  }
  if (a > c) {
    a = b = 0;
    c = d = 1;
  }
  v.x0 = a;
  v.y0 = b;
  v.x1 = c;
  v.y1 = d;
}

// Görünen bir çizginin üzerine düşen gizli parçaları atar (arka yüzün kenarı ön kenarla çakışınca
// gizli çizgi görünen çizginin üstüne biner; CAD'de kesikli renkli çizgi olarak görünür).
void DropCoveredHidden(const std::vector<Seg>& vis, std::vector<Seg>& hid) {
  if (vis.empty() || hid.empty()) return;
  double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
  for (const Seg& s : vis) {
    x0 = std::min({x0, s.x1, s.x2});
    x1 = std::max({x1, s.x1, s.x2});
    y0 = std::min({y0, s.y1, s.y2});
    y1 = std::max({y1, s.y1, s.y2});
  }
  const double size = std::max(x1 - x0, y1 - y0);
  if (!(size > 0)) return;
  const double tol = std::max(1e-4, size * 2e-4);
  const double cell = std::max(size / 256.0, 4 * tol);
  auto ck = [&](double x, double y) {
    return PtKey{static_cast<long long>(std::floor((x - x0) / cell)), static_cast<long long>(std::floor((y - y0) / cell))};
  };
  std::unordered_map<PtKey, std::vector<int>, PtKeyHash> grid;
  for (size_t i = 0; i < vis.size(); ++i) {
    const Seg& s = vis[i];
    // çizgi boyunca örnekle; komşu hücreler (cell > tol) toleransı karşılar
    const int n = 1 + static_cast<int>(std::hypot(s.x2 - s.x1, s.y2 - s.y1) / (0.5 * cell));
    PtKey last{LLONG_MIN, LLONG_MIN};
    for (int k = 0; k <= n; ++k) {
      const double t = static_cast<double>(k) / n;
      const PtKey c = ck(s.x1 + t * (s.x2 - s.x1), s.y1 + t * (s.y2 - s.y1));
      if (c == last) continue;
      last = c;
      for (long long gx = c.x - 1; gx <= c.x + 1; ++gx)
        for (long long gy = c.y - 1; gy <= c.y + 1; ++gy) {
          auto& v = grid[{gx, gy}];
          if (v.empty() || v.back() != static_cast<int>(i)) v.push_back(static_cast<int>(i));
        }
    }
  }
  auto near = [&](double x, double y) {
    auto it = grid.find(ck(x, y));
    if (it == grid.end()) return false;
    for (int i : it->second) {
      const Seg& s = vis[static_cast<size_t>(i)];
      const double dx = s.x2 - s.x1, dy = s.y2 - s.y1, l2 = dx * dx + dy * dy;
      double t = l2 > 0 ? ((x - s.x1) * dx + (y - s.y1) * dy) / l2 : 0;
      t = std::max(0.0, std::min(1.0, t));
      if (std::hypot(s.x1 + t * dx - x, s.y1 + t * dy - y) < tol) return true;
    }
    return false;
  };
  std::vector<Seg> keep;
  keep.reserve(hid.size());
  for (const Seg& h : hid) {
    if (near(h.x1, h.y1) && near(h.x2, h.y2) && near(0.5 * (h.x1 + h.x2), 0.5 * (h.y1 + h.y2))) continue;
    keep.push_back(h);
  }
  hid.swap(keep);
}

void RunHlr(const std::vector<TopoDS_Shape>& shapes, ViewDef& v, bool hidden,
            std::vector<std::vector<Poly2>>* perShape) {
  Handle(HLRBRep_PolyAlgo) algo = new HLRBRep_PolyAlgo();
  for (const auto& s : shapes) {
    if (!s.IsNull()) algo->Load(s);
  }
  algo->Projector(HLRAlgo_Projector(gp_Ax2(gp::Origin(), gp_Dir(v.dir), gp_Dir(v.xdir))));
  algo->Update();
  HLRBRep_PolyHLRToShape hlr;
  hlr.Update(algo);
  std::vector<Seg> segs;
  AddEdges(hlr.VCompound(), segs);
  AddEdges(hlr.OutLineVCompound(), segs);
  Chain(segs, v.vis);
  if (hidden) {
    std::vector<Seg> hs;
    AddEdges(hlr.HCompound(), hs);
    AddEdges(hlr.OutLineHCompound(), hs);
    DropCoveredHidden(segs, hs);
    Chain(hs, v.hid);
  }
  if (perShape) {
    perShape->assign(shapes.size(), {});
    for (size_t i = 0; i < shapes.size(); ++i) {
      if (shapes[i].IsNull()) continue;
      segs.clear();
      try {
        AddEdges(hlr.VCompound(shapes[i]), segs);
        AddEdges(hlr.OutLineVCompound(shapes[i]), segs);
      } catch (const Standard_Failure&) {
      }
      Chain(segs, (*perShape)[i]);
    }
  }
}

int AxisOf(const gp_XYZ& d, const gp_XYZ ax[3]);

// Eksenlere eğik duran tek parçayı (montaj koordinatında kaydedilmiş parça) en büyük düz yüzlerine
// göre eksenlere hizalar; zaten hizalıysa dokunmaz.
void AlignToPrincipal(TopoDS_Shape& shape) {
  struct Dir {
    gp_XYZ n;
    double area;
  };
  std::vector<Dir> dirs;
  double total = 0;
  for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
    const TopoDS_Face& face = TopoDS::Face(ex.Current());
    try {
      BRepAdaptor_Surface s(face);
      gp_XYZ n;
      if (s.GetType() == GeomAbs_Plane) n = s.Plane().Axis().Direction().XYZ();
      else if (s.GetType() == GeomAbs_Cylinder) n = s.Cylinder().Axis().Direction().XYZ();
      else continue;
      GProp_GProps gp;
      BRepGProp::SurfaceProperties(face, gp);
      // silindir ekseni düzlem normali kadar güçlü bir yön değil
      const double a = gp.Mass() * (s.GetType() == GeomAbs_Plane ? 1.0 : 0.5);
      total += a;
      bool found = false;
      for (Dir& d : dirs) {
        if (std::fabs(d.n.Dot(n)) > 0.9995) { d.area += a; found = true; break; }
      }
      if (!found) dirs.push_back({n, a});
    } catch (const Standard_Failure&) {
    }
  }
  if (dirs.empty() || total <= 0) return;
  std::sort(dirs.begin(), dirs.end(), [](const Dir& p, const Dir& q) { return p.area > q.area; });
  const gp_XYZ n1 = dirs[0].n;
  const Dir* second = nullptr;
  for (const Dir& d : dirs) {
    if (std::fabs(d.n.Dot(n1)) < 1e-3) { second = &d; break; }
  }
  const gp_XYZ ax[3] = {gp_XYZ(1, 0, 0), gp_XYZ(0, 1, 0), gp_XYZ(0, 0, 1)};
  const bool n1ok = AxisOf(n1, ax) >= 0;
  if (n1ok && (second == nullptr || AxisOf(second->n, ax) >= 0)) return;  // zaten hizalı
  if (dirs[0].area < 0.1 * total) return;  // belirgin bir ana yön yok (serbest biçim)
  gp_XYZ n2;
  if (second) {
    n2 = second->n;
  } else {
    n2 = std::fabs(n1.X()) < 0.9 ? gp_XYZ(1, 0, 0) : gp_XYZ(0, 1, 0);
    n2 -= n1 * n2.Dot(n1);
    n2.Normalize();
  }
  try {
    gp_Trsf t;
    t.SetTransformation(gp_Ax3(gp::Origin(), gp_Dir(n1), gp_Dir(n2)));  // n1 -> Z, n2 -> X
    BRepBuilderAPI_Transform tr(shape, t, true);
    if (tr.IsDone() && !tr.Shape().IsNull()) shape = tr.Shape();
  } catch (const Standard_Failure&) {
  }
}

// ------------------------------------------------------------------ özellikler

struct Cyl {
  gp_XYZ loc, dir;  // eksen (dir birim)
  double r = 0;
  double span = 0;  // toplam açı (rad)
  double t0 = 1e300, t1 = -1e300;  // eksen boyunca kapsam
  bool hole = false;
  gp_XYZ mid;       // yüzey orta noktası (yay açıklaması için)
  int axis = -1;    // 0 R, 1 U, 2 F (eksen paralelse)
};

struct Level {
  double v = 0;
  double area = 0;
  double lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};  // yüzün R / U / F kapsamı
  double ext = NAN;
  double cr = 0;  // dış sınırı tek daire ise yarıçapı (delik dibi, havşa tabanı)
  gp_XYZ cc;
};

struct ConeF {  // pah olabilecek koni
  gp_XYZ loc, dir;
  double angle = 0, r0 = 0, r1 = 0, t0 = 0, t1 = 0;
  bool hole = false;
  int axis = -1;
};

struct Slant {  // eksenlere eğik düz yüz: bir eksen boyunca (along) uzanır, iki ucu p0 - p1
  int along;
  gp_XYZ p0, p1;
};

struct SlantLevel {
  int axis, view;
  double v, ext;
};

struct HoleRow {
  std::string tag, desc, key;
  double x = 0, y = 0, r = 0;
};

struct Features {
  std::vector<Cyl> cyls;
  std::vector<ConeF> cones;
  std::vector<Slant> slants;
  std::vector<Level> levels[3];
};

int AxisOf(const gp_XYZ& d, const gp_XYZ ax[3]) {
  for (int k = 0; k < 3; ++k) {
    if (std::fabs(d.Dot(ax[k])) > 0.9995) return k;
  }
  return -1;
}

void CollectFeatures(const std::vector<TopoDS_Shape>& shapes, const gp_XYZ ax[3], Features& f) {
  for (const auto& sh : shapes) {
    for (TopExp_Explorer ex(sh, TopAbs_FACE); ex.More(); ex.Next()) {
      const TopoDS_Face& face = TopoDS::Face(ex.Current());
      try {
        BRepAdaptor_Surface s(face);
        if (s.GetType() == GeomAbs_Plane) {
          const gp_Pln pl = s.Plane();
          const gp_XYZ nrm = pl.Axis().Direction().XYZ();
          const int a = AxisOf(nrm, ax);
          double lo[3] = {1e300, 1e300, 1e300}, hi[3] = {-1e300, -1e300, -1e300};
          std::vector<gp_XYZ> vs;
          for (TopExp_Explorer ev(face, TopAbs_VERTEX); ev.More(); ev.Next()) {
            const gp_XYZ p = BRep_Tool::Pnt(TopoDS::Vertex(ev.Current())).XYZ();
            vs.push_back(p);
            for (int k = 0; k < 3; ++k) {
              lo[k] = std::min(lo[k], p.Dot(ax[k]));
              hi[k] = std::max(hi[k], p.Dot(ax[k]));
            }
          }
          if (a < 0) {
            // Bir eksene paralel eğik yüz: pah ya da eğik kenar
            for (int k = 0; k < 3; ++k) {
              if (std::fabs(nrm.Dot(ax[k])) > 1e-4 || vs.size() < 2) continue;
              gp_XYZ t = ax[k] ^ nrm;
              t.Normalize();
              const gp_XYZ *p0 = &vs[0], *p1 = &vs[0];
              for (const gp_XYZ& p : vs) {
                if (p.Dot(t) < p0->Dot(t)) p0 = &p;
                if (p.Dot(t) > p1->Dot(t)) p1 = &p;
              }
              if (p1->Dot(t) - p0->Dot(t) > 1e-3) f.slants.push_back({k, *p0, *p1});
              break;
            }
            continue;
          }
          GProp_GProps gp;
          BRepGProp::SurfaceProperties(face, gp);
          Level lv;
          lv.v = pl.Location().XYZ().Dot(ax[a]);
          lv.area = gp.Mass();
          for (int k = 0; k < 3; ++k) {
            lv.lo[k] = lo[k] < 1e299 ? lo[k] : lv.v;
            lv.hi[k] = hi[k] > -1e299 ? hi[k] : lv.v;
          }
          bool round = true;
          for (TopExp_Explorer ee(face, TopAbs_EDGE); ee.More() && round; ee.Next()) {
            BRepAdaptor_Curve c(TopoDS::Edge(ee.Current()));
            if (c.GetType() != GeomAbs_Circle) round = false;
            else if (c.Circle().Radius() > lv.cr) {
              lv.cr = c.Circle().Radius();
              lv.cc = c.Circle().Location().XYZ();
            }
          }
          if (!round) lv.cr = 0;
          f.levels[a].push_back(lv);
        } else if (s.GetType() == GeomAbs_Cone) {
          const gp_Cone cn = s.Cone();
          double u0, u1, v0, v1;
          BRepTools::UVBounds(face, u0, u1, v0, v1);
          if (u1 - u0 < 2 * kPi - 0.2) continue;
          ConeF c;
          c.dir = cn.Axis().Direction().XYZ();
          c.loc = cn.Location().XYZ();
          c.angle = cn.SemiAngle();
          const double t0 = c.loc.Dot(c.dir) + v0 * std::cos(c.angle), t1 = c.loc.Dot(c.dir) + v1 * std::cos(c.angle);
          c.r0 = cn.RefRadius() + v0 * std::sin(c.angle);
          c.r1 = cn.RefRadius() + v1 * std::sin(c.angle);
          c.t0 = std::min(t0, t1);
          c.t1 = std::max(t0, t1);
          c.axis = AxisOf(c.dir, ax);
          BRepLProp_SLProps props(s, 0.5 * (u0 + u1), 0.5 * (v0 + v1), 1, 1e-7);
          if (props.IsNormalDefined()) {
            gp_XYZ n = props.Normal().XYZ();
            if (face.Orientation() == TopAbs_REVERSED) n.Reverse();
            gp_XYZ radial = props.Value().XYZ() - c.loc;
            radial -= c.dir * radial.Dot(c.dir);
            c.hole = n.Dot(radial) < 0;
          }
          f.cones.push_back(c);
        } else if (s.GetType() == GeomAbs_Cylinder) {
          const gp_Cylinder cy = s.Cylinder();
          double u0, u1, v0, v1;
          BRepTools::UVBounds(face, u0, u1, v0, v1);
          Cyl c;
          c.dir = cy.Axis().Direction().XYZ();
          c.loc = cy.Location().XYZ();
          c.r = cy.Radius();
          c.span = std::min(u1 - u0, 2 * kPi);
          const gp_XYZ pa = (cy.Location().XYZ() + c.dir * v0);
          const gp_XYZ pb = (cy.Location().XYZ() + c.dir * v1);
          c.t0 = std::min(pa.Dot(c.dir), pb.Dot(c.dir));
          c.t1 = std::max(pa.Dot(c.dir), pb.Dot(c.dir));
          const double um = 0.5 * (u0 + u1), vm = 0.5 * (v0 + v1);
          BRepLProp_SLProps props(s, um, vm, 1, 1e-7);
          const gp_Pnt pm = props.Value();
          c.mid = pm.XYZ();
          if (props.IsNormalDefined()) {
            gp_XYZ n = props.Normal().XYZ();
            if (face.Orientation() == TopAbs_REVERSED) n.Reverse();
            gp_XYZ radial = pm.XYZ() - c.loc;
            radial -= c.dir * radial.Dot(c.dir);
            c.hole = n.Dot(radial) < 0;
          }
          c.axis = AxisOf(c.dir, ax);
          // Aynı silindirin parçalarını birleştir
          bool merged = false;
          for (Cyl& o : f.cyls) {
            if (std::fabs(o.r - c.r) > 1e-4 || std::fabs(o.dir.Dot(c.dir)) < 0.9999 || o.hole != c.hole) continue;
            gp_XYZ d = c.loc - o.loc;
            d -= o.dir * d.Dot(o.dir);
            if (d.Modulus() > 1e-3) continue;
            const double s0 = (c.loc + c.dir * (c.t0 - c.loc.Dot(c.dir))).Dot(o.dir);
            const double s1 = (c.loc + c.dir * (c.t1 - c.loc.Dot(c.dir))).Dot(o.dir);
            // eksen boyunca ayrık parçalar (iki yandaki göbekler) ayrı kalır
            if (std::min(s0, s1) > o.t1 + 1e-3 || std::max(s0, s1) < o.t0 - 1e-3) continue;
            o.t0 = std::min(o.t0, std::min(s0, s1));
            o.t1 = std::max(o.t1, std::max(s0, s1));
            {
              // Birleşik yayın ortası: parçaların açı ağırlıklı ortalaması
              auto radial = [&](const Cyl& k) {
                gp_XYZ v = k.mid - o.loc;
                v -= o.dir * v.Dot(o.dir);
                return v;
              };
              gp_XYZ v = radial(o) * o.span + radial(c) * c.span;
              if (v.Modulus() > 1e-6 * o.r) {
                v.Normalize();
                o.mid = o.loc + o.dir * (o.mid - o.loc).Dot(o.dir) + v * o.r;
              }
            }
            o.span = std::min(o.span + c.span, 2 * kPi);
            merged = true;
            break;
          }
          if (!merged) f.cyls.push_back(c);
        }
      } catch (const Standard_Failure&) {
      }
    }
  }
}

// ------------------------------------------------------------------ ölçüler

struct LinDim {
  int view = 0;
  int side = 0;
  double a = 0, b = 0;         // görünüş koordinatında, ölçülen eksen boyunca
  double ea = NAN, eb = NAN;   // uzatma çizgilerinin başladığı dik koordinatlar (NaN: görünüş kenarı)
  int prio = 1;                // 0 delik konumu, 1 kademe, 2 tam boy
  std::string text, key;
  bool skip = false;
  int row = 0;                 // görünüşten uzaklık sırası (PackDims)
  int outside = 0;             // yazı ok çizgisinin dışında: -1 küçük, +1 büyük koordinat yanında
};

struct InDim {  // parça içinden geçen çap ölçüsü (mil)
  int view;
  bool vertical;
  double pos, a, b;
  double span0 = 0, span1 = 0;  // silindirin eksen boyunca kapsamı (görünüş koordinatı)
  std::string text, key;
};

struct Callout {
  int view;
  double ax, ay;   // görünüş koordinatında ok ucu (r > 0 ise çember merkezi)
  std::vector<std::string> lines;
  double r = 0;    // > 0: ok, merkezi (ax, ay) olan çembere yazı tarafından değer
  int side = 0;    // 0 sağ sütun, 1 sol sütun (yerleşimde belirlenir)
  std::string key; // ilk satırın tolerans anahtarı
  double size = 0; // küçük ayrıntının boyu (ayrıntı görünüşüne aday; 0: değil)
  bool groove = false;
  int detail = 0;  // hangi ayrıntı görünüşünde (1..), 0: ana görünüş
  double bx = NAN, by = NAN;  // karşı sütuna geçerse kullanılacak ok yeri (gruptaki en yakın delik)
};

struct PcdCircle {  // bölüm dairesi (eksen çizgisi)
  int view;
  double cx, cy, r;
};

struct CMark {
  int view;
  double cx, cy, r;
};

struct AxisLn {
  int view;
  double x1, y1, x2, y2;
};

struct Balloon {
  int item;
  int view;
  double ax, ay;  // görünüş koordinatı
};

// Görünüşte bir model ekseni: hangi görünüş ekseni (0 x, 1 y, -1 yok) ve işaret.
struct AxisMap {
  int va = -1;
  double sign = 1;
};

// ------------------------------------------------------------------ yerleşim

struct Placed {
  double cx = 0, cy = 0;    // kâğıtta görünüş kutusu merkezi
  double mx = 0, my = 0;    // görünüş koordinatında kutu merkezi
  double s = 1;
  double X(double x) const { return cx + s * (x - mx); }
  double Y(double y) const { return cy - s * (y - my); }
};

struct Margins {
  double l = 6, r = 6, t = 6, b = 6;
};

}  // namespace

// =================================================================== MakeSheet

bool MakeSheet(const DrawingSheetRequest& req, DrawingSheetResult& res) {
  res = DrawingSheetResult();
  Out out(res);
  const std::string dec = T(req, "dec", ",");

  // ---- Şekiller
  std::vector<TopoDS_Shape> shapes;
  for (const auto& p : req.parts) {
    if (!p.shape.IsNull()) shapes.push_back(p.shape);
  }
  if (shapes.empty() && !req.bomOnly) return false;
  if (!req.assembly && !req.bomOnly && req.orientation == 0 && shapes.size() == 1) {
    AlignToPrincipal(shapes[0]);
  }

  Bnd_Box box;
  for (const auto& s : shapes) BRepBndLib::AddOptimal(s, box, false, false);
  double bx0 = 0, by0 = 0, bz0 = 0, bx1 = 1, by1 = 1, bz1 = 1;
  if (!box.IsVoid()) box.Get(bx0, by0, bz0, bx1, by1, bz1);
  const double ext[3] = {bx1 - bx0, by1 - by0, bz1 - bz0};
  const double diag = std::sqrt(ext[0] * ext[0] + ext[1] * ext[1] + ext[2] * ext[2]);

  // Tek parça: ince üçgenlenmiş kopya
  std::vector<TopoDS_Shape> work = shapes;
  if (!req.assembly && !req.bomOnly && req.fineMesh) {
    for (auto& s : work) {
      try {
        BRepBuilderAPI_Copy cp(s, true, false);
        TopoDS_Shape c = cp.Shape();
        BRepMesh_IncrementalMesh(c, std::max(diag * 6e-4, 1e-3), false, 0.12, true);
        s = c;
      } catch (const Standard_Failure&) {
      }
    }
  }

  // ---- Yön: R (ön görünüş sağı), U (yukarı), F (göze doğru); R x U = F
  const gp_XYZ X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1);
  const gp_XYZ axes[3] = {X, Y, Z};
  const int upAxis = req.zUp ? 2 : 1;
  gp_XYZ R = X, U = req.zUp ? Z : Y, F = req.zUp ? gp_XYZ(0, -1, 0) : Z;
  int orient = req.orientation;
  if (orient == 0) {
    const double aFront = req.zUp ? ext[0] * ext[2] : ext[0] * ext[1];
    const double aMax = std::max({ext[0] * ext[1], ext[0] * ext[2], ext[1] * ext[2]});
    if (aFront >= 0.6 * aMax || req.assembly) {
      orient = 1;
    } else {
      int thin = 0;
      for (int k = 1; k < 3; ++k) {
        if (ext[k] < ext[thin]) thin = k;
      }
      F = axes[thin];
      if (thin == 1 && req.zUp) F = gp_XYZ(0, -1, 0);
      const int o1 = (thin + 1) % 3, o2 = (thin + 2) % 3;
      const int shortA = ext[o1] <= ext[o2] ? o1 : o2;
      U = axes[shortA];
      R = U ^ F;
      res.orientationUsed = 0;
    }
  }
  if (orient >= 2 && orient <= 7) {
    const int a = (orient - 2) / 2;
    const double sg = (orient % 2 == 0) ? 1.0 : -1.0;
    F = axes[a] * sg;
    if (a != upAxis) {
      U = axes[upAxis];
    } else {
      U = req.zUp ? Y : gp_XYZ(0, 0, -1);
    }
    R = U ^ F;
    res.orientationUsed = orient;
  } else if (orient == 1) {
    res.orientationUsed = 1;
  }
  const gp_XYZ ruf[3] = {R, U, F};
  auto range = [&](const gp_XYZ& a, double& lo, double& hi) {
    lo = 1e300;
    hi = -1e300;
    for (int i = 0; i < 8; ++i) {
      const gp_XYZ p((i & 1) ? bx1 : bx0, (i & 2) ? by1 : by0, (i & 4) ? bz1 : bz0);
      const double v = p.Dot(a);
      lo = std::min(lo, v);
      hi = std::max(hi, v);
    }
  };
  double rmin, rmax, umin, umax, fmin, fmax;
  range(R, rmin, rmax);
  range(U, umin, umax);
  range(F, fmin, fmax);
  const double mins[3] = {rmin, umin, fmin};
  const double maxs[3] = {rmax, umax, fmax};

  // ---- Görünüş tanımları
  ViewDef views[kViewCount];
  views[kFront].dir = F; views[kFront].xdir = R;
  views[kTop].dir = U; views[kTop].xdir = R;
  if (req.firstAngle) {
    views[kSide].dir = R.Reversed(); views[kSide].xdir = F;
  } else {
    views[kSide].dir = R; views[kSide].xdir = F.Reversed();
  }
  {
    gp_XYZ d = R + U + F;
    d.Normalize();
    gp_XYZ x = R - F;
    x.Normalize();
    views[kIso].dir = d;
    views[kIso].xdir = x;
  }
  views[kSection].dir = F; views[kSection].xdir = R;
  for (auto& v : views) v.ydir = v.dir ^ v.xdir;

  // Model ekseni -> görünüş ekseni
  AxisMap amap[kViewCount][3];
  for (int vi : {kFront, kTop, kSide, kSection}) {
    for (int a = 0; a < 3; ++a) {
      const double dx = ruf[a].Dot(views[vi].xdir), dy = ruf[a].Dot(views[vi].ydir);
      if (std::fabs(dx) > 0.5) amap[vi][a] = {0, dx > 0 ? 1.0 : -1.0};
      else if (std::fabs(dy) > 0.5) amap[vi][a] = {1, dy > 0 ? 1.0 : -1.0};
    }
  }
  auto boxFromRanges = [&](ViewDef& v, int vi) {
    double lo[2] = {0, 0}, hi[2] = {1, 1};
    for (int a = 0; a < 3; ++a) {
      const AxisMap m = amap[vi][a];
      if (m.va < 0) continue;
      lo[m.va] = m.sign > 0 ? mins[a] : -maxs[a];
      hi[m.va] = m.sign > 0 ? maxs[a] : -mins[a];
    }
    v.x0 = lo[0]; v.y0 = lo[1]; v.x1 = hi[0]; v.y1 = hi[1];
  };

  std::vector<LinDim> lins;
  std::vector<InDim> indims;
  std::vector<Callout> callouts;
  std::vector<CMark> marks;
  std::vector<PcdCircle> pcds;
  std::string extraNote;  // ör. "Belirtilmeyen radyüsler R10"
  std::vector<AxisLn> axlines;
  std::vector<Balloon> balloons;
  std::vector<Seg> hatchSegs;   // kesit yüzeyi sınırları (görünüş koordinatı), yüz başına ayrı listeler
  std::vector<size_t> hatchFaceStart;
  std::vector<PcdCircle> threadArcs;  // dişli delik: anma çapında 3/4 ince daire
  std::vector<AxisLn> threadLines;    // kesitte diş dibi yanındaki ince çizgiler
  std::vector<SlantLevel> slantLv;
  std::vector<HoleRow> holeRows;      // delik tablosu
  int tableView = -1;
  int nSlant = 0;
  int secView = -1, secAxis = -1, traceView = -1;  // kesit görünüşü, düzlemin ekseni, izin olduğu görünüş
  double secV = 0, secD = 0;                       // düzlemin eksen ve göz yönü koordinatı
  int rotAxis = -1;  // dönel parçanın ekseni (R/U/F), yoksa -1

  if (!req.bomOnly) {
    const bool assembly = req.assembly;
    const bool hidden = req.hidden && !assembly;  // montaj resminde gizli kenar çizilmez
    bool remesh = false;
    gp_XYZ rotLoc;
    // Tek parça, otomatik yön: ön görünüş ayrıntının çok olduğu yüzden; diskte bir delik tepeye gelir
    size_t faceCount = 0;
    for (const auto& w : work)
      for (TopExp_Explorer ex(w, TopAbs_FACE); ex.More(); ex.Next()) ++faceCount;
    if (!assembly && req.orientation == 0 && faceCount < 3000) {
      try {
        ViewDef a = views[kFront], b = views[kFront];
        b.dir.Reverse();
        b.xdir.Reverse();
        b.ydir = b.dir ^ b.xdir;
        RunHlr(work, a, true, nullptr);
        RunHlr(work, b, true, nullptr);
        auto len = [](const std::vector<Poly2>& l) {
          double t = 0;
          for (const Poly2& p : l)
            for (size_t i = 0; i + 3 < p.xy.size(); i += 2) t += std::hypot(p.xy[i + 2] - p.xy[i], p.xy[i + 3] - p.xy[i + 1]);
          return t;
        };
        if (len(b.hid) < 0.75 * len(a.hid) - 0.02 * diag) {
          // Parçayı U çevresinde 180° döndür: yön tanımları değişmeden arka yüz öne gelir
          gp_Trsf t;
          t.SetRotation(gp_Ax1(gp_Pnt(0.5 * (bx0 + bx1), 0.5 * (by0 + by1), 0.5 * (bz0 + bz1)), gp_Dir(U)), kPi);
          for (auto& w : work) w = BRepBuilderAPI_Transform(w, t, true).Shape();
          remesh = true;
        }
      } catch (const Standard_Failure&) {
      }
    }

    // ---- Özellikler ve delikler (kesit yeri, açıklamalar ve konum ölçüleri için)
    Features feat;
    std::vector<HoleInfo> holes;
    auto collect = [&]() {
      feat = Features();
      holes.clear();
      CollectFeatures(work, ruf, feat);
      std::vector<TopoDS_Face> faces;
      std::vector<int32_t> offs = {0};
      for (const auto& s : work) {
        for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) faces.push_back(TopoDS::Face(ex.Current()));
        offs.push_back(static_cast<int32_t>(faces.size()));
      }
      try {
        FindHoles(faces, offs, work, holes);
      } catch (const Standard_Failure&) {
      }
    };
    if (!assembly) collect();

    // ---- Dönel parça: eksene dik iki görünüş aynıysa birini çizme (mil, flanş)
    if (!assembly) {
      double bestR = 0;
      const Cyl* main = nullptr;
      for (const Cyl& c : feat.cyls) {
        if (c.axis >= 0 && !c.hole && c.span > 2 * kPi - 0.2 && c.r > bestR) {
          bestR = c.r;
          main = &c;
        }
      }
      if (main) {
        const int a = main->axis;
        const int o1 = (a + 1) % 3, o2 = (a + 2) % 3;
        const double e1 = maxs[o1] - mins[o1], e2 = maxs[o2] - mins[o2];
        const double m1 = 0.5 * (maxs[o1] + mins[o1]), m2 = 0.5 * (maxs[o2] + mins[o2]);
        const double tol = 0.005 * std::max(e1, e2) + 1e-3;
        if (std::fabs(e1 - 2 * bestR) < tol && std::fabs(e2 - 2 * bestR) < tol &&
            std::fabs(main->loc.Dot(ruf[o1]) - m1) < tol && std::fabs(main->loc.Dot(ruf[o2]) - m2) < tol) {
          rotAxis = a;
          rotLoc = main->loc;
        }
      }
    }

    // Disk / flanş: bölüm dairesindeki bir deliği tepeye döndür; düşey kesit hem deliği hem göbeği keser
    if (rotAxis == 2 && req.orientation == 0 && feat.levels[0].empty() && feat.levels[1].empty() && feat.slants.empty()) {
      double best = 1e300;
      bool any = false;
      for (const HoleInfo& h : holes) {
        if (AxisOf(gp_XYZ(h.dir[0], h.dir[1], h.dir[2]), ruf) != 2) continue;
        const gp_XYZ v = gp_XYZ(h.entry[0], h.entry[1], h.entry[2]) - rotLoc;
        const double x = v.Dot(R), y = v.Dot(U);
        if (std::hypot(x, y) < 0.05 * diag) continue;
        any = true;
        const double a = 0.5 * kPi - std::atan2(y, x);  // tepeye gelmesi için gereken dönme
        const double w = std::atan2(std::sin(a), std::cos(a));
        if (std::fabs(w) < std::fabs(best)) best = w;
      }
      if (any && std::fabs(best) > 1e-4) {
        gp_Trsf t;
        t.SetRotation(gp_Ax1(gp_Pnt(rotLoc), gp_Dir(F)), best);
        for (auto& w : work) w = BRepBuilderAPI_Transform(w, t, true).Shape();
        remesh = true;
        collect();
      }
    }
    if (remesh && req.fineMesh) {
      for (auto& w : work) {
        BRepTools::Clean(w);
        BRepMesh_IncrementalMesh(w, std::max(diag * 6e-4, 1e-3), false, 0.12, true);
      }
    }

    // ---- HLR
    std::vector<std::vector<Poly2>> perPart;
    for (int vi : {kFront, kTop, kSide, kIso}) {
      try {
        RunHlr(work, views[vi], hidden && vi != kIso, (assembly && vi == kIso) ? &perPart : nullptr);
        views[vi].used = true;
      } catch (const Standard_Failure&) {
      }
    }
    for (int vi : {kFront, kTop, kSide}) boxFromRanges(views[vi], vi);
    Bounds(views[kIso]);
    // Dönel parçada özdeş görünüş çizilmez; o yönden görünen ayrıntı (kama yuvası, çapraz delik) varsa kalır
    if (rotAxis >= 0) {
      const int dropAxis = rotAxis == 1 ? 0 : 1;
      bool need = false;
      for (const HoleInfo& h : holes) need = need || AxisOf(gp_XYZ(h.dir[0], h.dir[1], h.dir[2]), ruf) == dropAxis;
      for (const Cyl& c : feat.cyls) need = need || (c.axis == dropAxis && c.hole && c.span > 1.0);
      if (!need) views[rotAxis == 1 ? kSide : kTop].used = false;
    }

    // Delik dipleri ve havşa tabanları delik açıklamasında yazar; ayrıca kademe ölçüsü olmaz
    for (int a = 0; a < 3; ++a) {
      auto& lv = feat.levels[a];
      lv.erase(std::remove_if(lv.begin(), lv.end(), [&](const Level& l) {
                 if (l.cr <= 0) return false;
                 for (const HoleInfo& h : holes) {
                   if (std::fabs(l.cr - 0.5 * h.diameter) > 2e-3 && std::fabs(l.cr - 0.5 * h.cboreDiameter) > 2e-3) continue;
                   const gp_XYZ d(h.dir[0], h.dir[1], h.dir[2]);
                   gp_XYZ v = l.cc - gp_XYZ(h.entry[0], h.entry[1], h.entry[2]);
                   v -= d * v.Dot(d);
                   if (v.Modulus() < 1e-2) return true;
                 }
                 return false;
               }), lv.end());
    }

    // ---- Kesit: düzlem, en çok iç ayrıntıyı (kör, havşalı, derin delik) gösteren eksenden geçer.
    // F'ye dik düzlem ayrı bir görünüş olur; R / U'ya dik düzlem yan / üst görünüşün yerini alır.
    if (!assembly && req.section != 0) {
      struct Cand {
        int axis;
        double v, w;
      };
      std::vector<Cand> cand;
      auto vote = [&](int a, double v, double w) {
        if (rotAxis >= 0 && a != rotAxis && std::fabs(v - 0.5 * (mins[a] + maxs[a])) > 1e-3 * std::max(1.0, diag)) return;
        const double edge = 0.02 * (maxs[a] - mins[a]);
        if (v < mins[a] + edge || v > maxs[a] - edge) return;
        for (Cand& c : cand) {
          if (c.axis == a && std::fabs(c.v - v) < 1e-3 * std::max(1.0, diag)) {
            c.w += w;
            return;
          }
        }
        cand.push_back({a, v, w});
      };
      for (const HoleInfo& h : holes) {
        const int ha = AxisOf(gp_XYZ(h.dir[0], h.dir[1], h.dir[2]), ruf);
        if (ha < 0) continue;
        const gp_XYZ e(h.entry[0], h.entry[1], h.entry[2]);
        double w = 0.2;
        if (h.cboreDiameter > 0 || h.csinkDiameter > 0) w = 3;
        else if (!h.through) w = 2.2;
        else if (h.depth > 2.5 * h.diameter) w = 1.0;
        w *= 1 + 0.5 * std::min(1.0, h.diameter / (0.2 * diag));
        for (int a = 0; a < 3; ++a)
          if (a != ha) vote(a, e.Dot(ruf[a]), w);
      }
      // Delik sayılmayan iç silindirler (kanal, gövde boşluğu)
      for (const Cyl& c : feat.cyls) {
        if (!c.hole || c.axis < 0 || c.span < 3.0 || c.r < 0.08 * diag) continue;
        if (c.axis == 2 && c.t1 - c.t0 < 0.5 * c.r) continue;
        for (int a = 0; a < 3; ++a)
          if (a != c.axis) vote(a, c.loc.Dot(ruf[a]), 1.2);
      }
      auto viewOf = [&](int a) { return a == 2 ? static_cast<int>(kSection) : (a == 0 ? static_cast<int>(kSide) : static_cast<int>(kTop)); };
      // Yerine kesit konacak görünüşten bakınca görünen kanal ve kör delikler kaybolmasın
      bool shows[3] = {false, false, false};
      for (const HoleInfo& h : holes) {
        const int ha = AxisOf(gp_XYZ(h.dir[0], h.dir[1], h.dir[2]), ruf);
        if (ha >= 0 && !h.through) shows[ha] = true;
      }
      for (const Cyl& c : feat.cyls)
        if (c.axis >= 0 && c.hole && c.span < 5.0 && c.span > 1.0) shows[c.axis] = true;
      Cand best{-1, 0, 0};
      for (const Cand& c : cand) {
        if (c.axis != 2 && (!views[viewOf(c.axis)].used || shows[c.axis])) continue;
        // Eşitlikte yan görünüş yerine geçen kesit yeğlenir (ek görünüş gerekmez)
        const double w = c.w * (c.axis == 0 ? 1.06 : (c.axis == 1 ? 1.0 : 0.97)) *
                         (1 + 0.05 * (1 - std::fabs(2 * (c.v - mins[c.axis]) / std::max(1e-9, maxs[c.axis] - mins[c.axis]) - 1)));
        if (w > best.w) best = {c.axis, c.v, w};
      }
      size_t hiddenCount = 0;
      for (const Poly2& p : views[kFront].hid) hiddenCount += p.xy.size() / 2;
      bool want = best.axis >= 0 && best.w >= 1.0;
      if (!want && (req.section == 2 || (hidden && views[kFront].hid.size() >= 3 && hiddenCount >= 8))) {
        want = true;
        if (best.axis < 0) best = {2, 0.5 * (fmin + fmax), 1};
      }
      if (want) {
        const int sv = viewOf(best.axis);
        ViewDef cutView = views[sv];
        const double cutD = best.v * (cutView.dir.Dot(ruf[best.axis]) > 0 ? 1.0 : -1.0);
        try {
          TopoDS_Compound comp;
          BRep_Builder bb;
          bb.MakeCompound(comp);
          for (const auto& s : work) bb.Add(comp, s);
          const double m = diag + 10;
          double lx, hx, ly, hy, ld, hd;
          range(cutView.xdir, lx, hx);
          range(cutView.ydir, ly, hy);
          range(cutView.dir, ld, hd);
          const gp_XYZ corner = cutView.xdir * (lx - m) + cutView.ydir * (ly - m) + cutView.dir * cutD;
          BRepPrimAPI_MakeBox mk(gp_Ax2(gp_Pnt(corner), gp_Dir(cutView.dir), gp_Dir(cutView.xdir)), hx - lx + 2 * m,
                                 hy - ly + 2 * m, (hd - cutD) + m);
          BRepAlgoAPI_Cut cut(comp, mk.Shape());
          if (cut.IsDone() && !cut.Shape().IsNull()) {
            TopoDS_Shape cs = cut.Shape();
            BRepMesh_IncrementalMesh(cs, std::max(diag * 6e-4, 1e-3), false, 0.12, true);
            cutView.vis.clear();
            cutView.hid.clear();
            RunHlr({cs}, cutView, false, nullptr);
            for (TopExp_Explorer ex(cs, TopAbs_FACE); ex.More(); ex.Next()) {
              const TopoDS_Face& face = TopoDS::Face(ex.Current());
              BRepAdaptor_Surface s(face);
              if (s.GetType() != GeomAbs_Plane) continue;
              const gp_Pln pl = s.Plane();
              if (std::fabs(pl.Axis().Direction().XYZ().Dot(cutView.dir)) < 0.9999) continue;
              if (std::fabs(pl.Location().XYZ().Dot(cutView.dir) - cutD) > 1e-3 * std::max(1.0, diag)) continue;
              hatchFaceStart.push_back(hatchSegs.size());
              for (TopExp_Explorer ee(face, TopAbs_EDGE); ee.More(); ee.Next()) {
                const TopoDS_Edge& e = TopoDS::Edge(ee.Current());
                if (BRep_Tool::Degenerated(e)) continue;
                BRepAdaptor_Curve c(e);
                GCPnts_QuasiUniformDeflection disc(c, std::max(diag * 3e-4, 1e-3), c.FirstParameter(), c.LastParameter());
                if (!disc.IsDone() || disc.NbPoints() < 2) continue;
                gp_Pnt2d prev = cutView.P(disc.Value(1).XYZ());
                for (int i = 2; i <= disc.NbPoints(); ++i) {
                  const gp_Pnt2d q = cutView.P(disc.Value(i).XYZ());
                  hatchSegs.push_back({prev.X(), prev.Y(), q.X(), q.Y()});
                  prev = q;
                }
              }
            }
            if (!cutView.vis.empty() && !hatchSegs.empty()) {
              cutView.used = true;
              views[sv] = cutView;
              boxFromRanges(views[sv], sv);
              secView = sv;
              secAxis = best.axis;
              secV = best.v;
              secD = cutD;
              traceView = best.axis == 2 ? (views[kTop].used ? static_cast<int>(kTop) : static_cast<int>(kSide)) : static_cast<int>(kFront);
              res.sectionShown = true;
            }
          }
        } catch (const Standard_Failure&) {
        }
      }
    }

    // ---- Eksen ve merkez çizgileri
    // Her ortogonal görünüşte: eksen göze paralelse merkez işareti, düzlemdeyse eksen çizgisi
    for (const Cyl& c : feat.cyls) {
      if (c.axis < 0 || c.span < kPi - 1e-3) continue;
      // Yarım daireler (yarık ucu, köşe) yalnız dairesel göründükleri yerde işaretlenir
      const bool partial = c.span < 2 * kPi - 0.2;
      for (int vi : {kFront, kTop, kSide, kSection}) {
        if (!views[vi].used) continue;
        const double dd = std::fabs(c.dir.Dot(views[vi].dir));
        const double tolD = 1e-3 * std::max(1.0, diag);
        if (dd > 0.999) {
          if (vi == secView) {
            // Kesitte yalnız kesit düzlemini delen silindirler görünür
            const double fa0 = (c.loc + c.dir * (c.t0 - c.loc.Dot(c.dir))).Dot(views[vi].dir);
            const double fa1 = (c.loc + c.dir * (c.t1 - c.loc.Dot(c.dir))).Dot(views[vi].dir);
            if (std::min(fa0, fa1) > secD + tolD || std::max(fa0, fa1) < secD - tolD) continue;
          }
          const gp_Pnt2d p = views[vi].P(c.loc);
          marks.push_back({vi, p.X(), p.Y(), c.r});
        } else if (dd < 1e-3 && !partial) {
          if (vi == secView) {
            // Kesitte yalnız düzlemden geçen ya da görünen dış eksenler
            const double d0 = c.loc.Dot(views[vi].dir);
            if (d0 > secD + tolD || (c.hole && d0 < secD - tolD)) continue;
          } else if (secView >= 0 && c.hole && !hidden) {
            // Gizli çizgi yokken görünmeyen deliklerin ekseni yalnız kısa iz olarak kalır
          }
          const gp_XYZ a = c.loc + c.dir * (c.t0 - c.loc.Dot(c.dir));
          const gp_XYZ b = c.loc + c.dir * (c.t1 - c.loc.Dot(c.dir));
          const gp_Pnt2d pa = views[vi].P(a), pb = views[vi].P(b);
          axlines.push_back({vi, pa.X(), pa.Y(), pb.X(), pb.Y()});
        }
      }
    }

    // Eş merkezli işaretleri ve aynı doğru üzerindeki eksenleri birleştir
    {
      std::vector<CMark> mk;
      for (const CMark& m : marks) {
        bool same = false;
        for (CMark& o : mk) {
          if (o.view == m.view && std::hypot(o.cx - m.cx, o.cy - m.cy) < 1e-3 * std::max(1.0, diag)) {
            o.r = std::max(o.r, m.r);
            same = true;
          }
        }
        if (!same) mk.push_back(m);
      }
      marks.swap(mk);
      std::vector<AxisLn> al;
      for (AxisLn a : axlines) {
        const bool hz = std::fabs(a.x2 - a.x1) > std::fabs(a.y2 - a.y1);
        if (hz ? a.x1 > a.x2 : a.y1 > a.y2) {
          std::swap(a.x1, a.x2);
          std::swap(a.y1, a.y2);
        }
        bool same = false;
        for (AxisLn& o : al) {
          const bool oh = std::fabs(o.x2 - o.x1) > std::fabs(o.y2 - o.y1);
          const double gap = 0.03 * diag;
          if (o.view != a.view || oh != hz || std::fabs(hz ? o.y1 - a.y1 : o.x1 - a.x1) > 1e-3 * std::max(1.0, diag)) continue;
          if (hz ? (a.x1 > o.x2 + gap || a.x2 < o.x1 - gap) : (a.y1 > o.y2 + gap || a.y2 < o.y1 - gap)) continue;
          if (hz) {
            o.x1 = std::min(o.x1, a.x1);
            o.x2 = std::max(o.x2, a.x2);
          } else {
            o.y1 = std::min(o.y1, a.y1);
            o.y2 = std::max(o.y2, a.y2);
          }
          same = true;
          break;
        }
        if (!same) al.push_back(a);
      }
      axlines.swap(al);
    }

    if (req.dims) {
      // Görünüş kenarı -> ölçü tarafı
      auto sideFor = [&](int vi, int va) -> int {
        if (vi == kFront) return va == 0 ? kSideTop : kSideLeft;
        if (vi == kTop) return va == 0 ? kSideBottom : kSideLeft;
        return va == 0 ? kSideTop : kSideRight;  // yan görünüş
      };
      auto tolOf = [&](int a) { return std::max(1e-3, (maxs[a] - mins[a]) * 1e-4); };
      std::vector<std::pair<double, double>> donePairs[3];
      // v0 - v1 arası ölçü; e0 / e1: uzatma çizgisinin başladığı dik koordinat (NaN: görünüş kenarı)
      auto addDim = [&](int vi, int a, double v0, double v1, double e0, double e1, int prio,
                        const std::string& txt = std::string()) -> bool {
        const AxisMap m = amap[vi][a];
        if (m.va < 0 || !views[vi].used) return false;
        const double lo = std::min(v0, v1), hi = std::max(v0, v1);
        const double tol = tolOf(a);
        if (hi - lo < tol) return false;
        for (const auto& d : donePairs[a])
          if (std::fabs(d.first - lo) < tol && std::fabs(d.second - hi) < tol) return false;
        donePairs[a].push_back({lo, hi});
        LinDim d;
        d.view = vi;
        d.side = sideFor(vi, m.va);
        d.a = m.sign * v0;
        d.b = m.sign * v1;
        d.ea = e0;
        d.eb = e1;
        d.prio = prio;
        char kb[64];
        std::snprintf(kb, sizeof(kb), "L%d:%.2f:%.2f", a, lo - mins[a], hi - mins[a]);
        d.key = kb;
        d.text = WithTol(req, d.key, txt.empty() ? Num(hi - lo, dec) : txt);
        lins.push_back(d);
        return true;
      };
      auto isMid = [&](int a, double v) {
        return std::fabs(v - 0.5 * (mins[a] + maxs[a])) < 0.005 * (maxs[a] - mins[a]) + 1e-3;
      };
      // Dairesel görünen görünüş: eksen F -> ön, U -> üst, R -> yan
      auto circleView = [](int a) { return a == 2 ? kFront : (a == 1 ? kTop : kSide); };
      // 1) Tam boylar (dönel parçada çap zaten verilir)
      if (rotAxis < 0 || rotAxis == 0) addDim(kFront, 0, rmin, rmax, NAN, NAN, 2);
      if (rotAxis < 0 || rotAxis == 1) addDim(kFront, 1, umin, umax, NAN, NAN, 2);
      if (rotAxis < 0 || rotAxis == 2) {
        if (!addDim(kSide, 2, fmin, fmax, NAN, NAN, 2)) addDim(kTop, 2, fmin, fmax, NAN, NAN, 2);
      }
      // Görünüş taban kenarı (sol / alt)
      auto baseOf = [&](int vi, int a) { return amap[vi][a].sign > 0 ? mins[a] : maxs[a]; };

      // 2) Delikler
      struct HoleGroup {
        int axis;
        HoleInfo h;
        std::vector<gp_XYZ> centers;
        double thread;
        bool table = false;
      };
      std::vector<HoleGroup> groups;
      const bool threads = T(req, "threads", "1") != "0";
      const double maxExt0 = std::max({ext[0], ext[1], ext[2]});
      const double maxExt = std::max({maxs[0] - mins[0], maxs[1] - mins[1], maxs[2] - mins[2]});
      for (const HoleInfo& h : holes) {
        const gp_XYZ dir(h.dir[0], h.dir[1], h.dir[2]);
        const int a = AxisOf(dir, ruf);
        if (a < 0) continue;
        bool found = false;
        auto same = [](double p, double q) { return std::fabs(p - q) < 0.021; };
        for (HoleGroup& g : groups) {
          if (g.axis == a && same(g.h.diameter, h.diameter) && g.h.through == h.through &&
              (h.through || same(g.h.depth, h.depth)) && same(g.h.cboreDiameter, h.cboreDiameter) &&
              same(g.h.cboreDepth, h.cboreDepth) && same(g.h.csinkDiameter, h.csinkDiameter)) {
            g.centers.push_back(gp_XYZ(h.entry[0], h.entry[1], h.entry[2]));
            found = true;
            break;
          }
        }
        if (!found)
          groups.push_back({a, h, {gp_XYZ(h.entry[0], h.entry[1], h.entry[2])},
                            threads && h.cboreDiameter <= 0 ? ThreadOf(h.diameter, h.through, T(req, "threadhint")) : 0});
      }
      // Dişli deliklerde anma çapında 3/4 ince daire (ISO 6410)
      for (const HoleGroup& g : groups) {
        if (g.thread <= 0) continue;
        if (secView >= 0) {
          const gp_XYZ d(g.h.dir[0], g.h.dir[1], g.h.dir[2]);
          for (const gp_XYZ& c : g.centers) {
            if (std::fabs(d.Dot(views[secView].dir)) > 1e-3 || std::fabs(c.Dot(views[secView].dir) - secD) > 1e-3 * std::max(1.0, diag)) continue;
            const gp_Pnt2d p0 = views[secView].P(c), p1 = views[secView].P(c + d * g.h.depth);
            const double l = std::max(1e-9, std::hypot(p1.X() - p0.X(), p1.Y() - p0.Y()));
            const double nx = -(p1.Y() - p0.Y()) / l * 0.5 * g.thread, ny = (p1.X() - p0.X()) / l * 0.5 * g.thread;
            for (double sg : {-1.0, 1.0})
              threadLines.push_back({secView, p0.X() + sg * nx, p0.Y() + sg * ny, p1.X() + sg * nx, p1.Y() + sg * ny});
          }
        }
        const int vi = circleView(g.axis);
        if (!views[vi].used || vi == secView) continue;
        for (const gp_XYZ& c : g.centers) {
          // yalnız ağzı göze bakan delikler
          const gp_XYZ d(g.h.dir[0], g.h.dir[1], g.h.dir[2]);
          if (!g.h.through && d.Dot(views[vi].dir) > 0) continue;
          const gp_Pnt2d p = views[vi].P(c);
          threadArcs.push_back({vi, p.X(), p.Y(), 0.5 * g.thread});
        }
      }
      // Kör / ters yüzdeki delikler dairesel görünüşte gizli kalabilir: açıklama yine o görünüşte
      struct Pos {
        double v, ext;
      };
      std::vector<Pos> pos[kViewCount][3];
      auto addPos = [&](int vi, int a, double v, double perp, double half) {
        const AxisMap m = amap[vi][a];
        if (m.va < 0) return;
        const int side = sideFor(vi, m.va);
        const bool up = side == kSideTop || side == kSideRight;
        const double ext = up ? perp + half : perp - half;
        for (Pos& p : pos[vi][a]) {
          if (std::fabs(p.v - v) < tolOf(a) * 3) {
            p.ext = up ? std::max(p.ext, ext) : std::min(p.ext, ext);
            return;
          }
        }
        pos[vi][a].push_back({v, ext});
      };
      auto centrePos = [&](int vi, int axis, const gp_XYZ& c, double half) {
        const gp_Pnt2d p = views[vi].P(c);
        for (int a = 0; a < 3; ++a) {
          if (a == axis) continue;
          const AxisMap m = amap[vi][a];
          if (m.va < 0) continue;
          const double v = c.Dot(ruf[a]);
          if (rotAxis >= 0 && a != rotAxis && isMid(a, v)) continue;
          addPos(vi, a, v, m.va == 0 ? p.Y() : p.X(), half);
        }
      };
      const std::string wPcd = T(req, "W_pcd", "bölüm dairesi");
      auto holeText = [&](const HoleGroup& g, bool count) {
        std::vector<std::string> lines;
        std::string l1;
        char kb[96];
        std::snprintf(kb, sizeof(kb), "H%d:%.2f:%.2f:%.2f", g.axis, g.h.diameter, g.h.through ? 0 : g.h.depth, g.h.cboreDiameter);
        if (count && g.centers.size() > 1) l1 = std::to_string(g.centers.size()) + "× ";
        if (g.thread > 0) {
          l1 += "M" + Num(g.thread, dec);
          if (g.h.through) l1 += " (Ø" + Num(g.h.diameter, dec) + ")";
          lines.push_back(WithTol(req, kb, l1));
          if (!g.h.through) {
            std::string l2 = "Ø" + Num(g.h.diameter, dec);
            if (g.h.depth > 0) l2 += std::string(" ") + kSymDepth + Num(g.h.depth, dec);
            lines.push_back(l2);
          }
        } else {
          l1 = WithTol(req, kb, l1 + "Ø" + Num(g.h.diameter, dec));
          if (!g.h.through && g.h.depth > 0) l1 += std::string(" ") + kSymDepth + Num(g.h.depth, dec);
          lines.push_back(l1);
        }
        if (g.h.cboreDiameter > 0) {
          lines.push_back(std::string(kSymBore) + "Ø" + Num(g.h.cboreDiameter, dec) + " " + kSymDepth + Num(g.h.cboreDepth, dec));
        } else if (g.h.csinkDiameter > 0) {
          lines.push_back(std::string(kSymSink) + "Ø" + Num(g.h.csinkDiameter, dec) + " × " + Num(g.h.csinkAngle, dec) + "°");
        }
        return std::make_pair(std::string(kb), lines);
      };
      // Bölüm dairesi: >= 3 delik ortak merkezden eşit uzaklıkta
      struct PcdInfo {
        bool ok = false;
        gp_Pnt2d c;
        double r = 0;
      };
      auto pcdOf = [&](const HoleGroup& g, int vi) {
        PcdInfo pi;
        if (g.centers.size() < 3) return pi;
        double mx = 0, my = 0;
        for (const gp_XYZ& c : g.centers) {
          const gp_Pnt2d p = views[vi].P(c);
          mx += p.X() / static_cast<double>(g.centers.size());
          my += p.Y() / static_cast<double>(g.centers.size());
        }
        double dmin = 1e300, dmax = 0;
        for (const gp_XYZ& c : g.centers) {
          const gp_Pnt2d p = views[vi].P(c);
          const double d = std::hypot(p.X() - mx, p.Y() - my);
          dmin = std::min(dmin, d);
          dmax = std::max(dmax, d);
        }
        // Dört delik kare köşesinde de eşit uzaklıktadır: yalnız merkezde yuvarlak bir gövde ya da
        // göbek varsa daire say; 3 ya da 5+ delik her durumda daire
        bool coaxial = g.centers.size() == 3 || g.centers.size() > 4;
        for (const Cyl& c : feat.cyls) {
          if (coaxial) break;
          if (std::fabs(c.dir.Dot(views[vi].dir)) < 0.999 || c.r < 0.5 * dmax) continue;
          const gp_Pnt2d q = views[vi].P(c.loc);
          if (std::hypot(q.X() - mx, q.Y() - my) < 0.01 * dmax) coaxial = true;
        }
        if (dmax > 1e-6 && dmax - dmin < 0.005 * dmax && coaxial) {
          pi.ok = true;
          pi.c = gp_Pnt2d(mx, my);
          pi.r = dmax;
        }
        return pi;
      };
      // Delik tablosu: çok sayıda ya da çok farklı konumda delik varsa zincir ölçü okunmaz olur
      {
        size_t nHole[kViewCount] = {};
        for (const HoleGroup& g : groups) {
          const int vi = circleView(g.axis);
          if (views[vi].used && !pcdOf(g, vi).ok) nHole[vi] += g.centers.size();
        }
        int vt = -1;
        for (int vi : {kFront, kTop, kSide})
          if (nHole[vi] > 12 && (vt < 0 || nHole[vi] > nHole[vt])) vt = vi;
        if (vt < 0) {
          for (int vi : {kFront, kTop, kSide}) {
            std::vector<double> xs, ys;
            auto put = [](std::vector<double>& l, double v) {
              for (double q : l)
                if (std::fabs(q - v) < 0.02) return;
              l.push_back(v);
            };
            for (const HoleGroup& g : groups) {
              if (circleView(g.axis) != vi || !views[vi].used || pcdOf(g, vi).ok) continue;
              for (const gp_XYZ& c : g.centers) {
                const gp_Pnt2d p = views[vi].P(c);
                put(xs, p.X());
                put(ys, p.Y());
              }
            }
            if ((xs.size() > 7 || ys.size() > 7) && nHole[vi] <= 60) vt = vi;
          }
        }
        if (vt >= 0 && nHole[vt] <= 80) {
          tableView = vt;
          int gi = 0;
          for (HoleGroup& g : groups) {
            if (circleView(g.axis) != vt || pcdOf(g, vt).ok) continue;
            g.table = true;
            const char letter = static_cast<char>('A' + std::min(gi++, 25));
            std::vector<gp_Pnt2d> ps;
            for (const gp_XYZ& c : g.centers) ps.push_back(views[vt].P(c));
            std::sort(ps.begin(), ps.end(), [](const gp_Pnt2d& p, const gp_Pnt2d& q) {
              return std::fabs(p.Y() - q.Y()) > 0.02 ? p.Y() > q.Y() : p.X() < q.X();
            });
            const auto ht = holeText(g, false);
            std::string desc;
            for (const std::string& l : ht.second) desc += (desc.empty() ? "" : "  ") + l;
            int k = 1;
            for (const gp_Pnt2d& p : ps) {
              HoleRow r;
              r.tag = std::string(1, letter) + std::to_string(k++);
              r.x = p.X();
              r.y = p.Y();
              r.r = 0.5 * std::max(g.h.diameter, g.h.cboreDiameter);
              r.desc = desc;
              r.key = ht.first;
              holeRows.push_back(r);
            }
          }
        }
      }
      for (const HoleGroup& g : groups) {
        if (g.table) continue;
        const int vi = circleView(g.axis);
        if (!views[vi].used) continue;
        auto ht = holeText(g, true);
        std::vector<std::string>& lines = ht.second;
        const PcdInfo pi = pcdOf(g, vi);
        if (pi.ok) {
          pcds.push_back({vi, pi.c.X(), pi.c.Y(), pi.r});
          lines.push_back(wPcd + " Ø" + Num(2 * pi.r, dec));
          const gp_XYZ c3 = views[vi].xdir * pi.c.X() + views[vi].ydir * pi.c.Y();
          centrePos(vi, g.axis, c3, 0);
        } else {
          for (const gp_XYZ& c : g.centers) centrePos(vi, g.axis, c, 0.5 * std::max(g.h.diameter, g.h.cboreDiameter));
        }
        // Ok: sağ sütuna en yakın delik; grubun çoğu solda ise sol sütun
        const double rr = 0.5 * std::max(g.h.diameter, std::max(g.h.cboreDiameter, g.h.csinkDiameter));
        double mean = 0;
        for (const gp_XYZ& c : g.centers) mean += views[vi].P(c).X() / static_cast<double>(g.centers.size());
        const bool left = mean < 0.5 * (views[vi].x0 + views[vi].x1) - 1e-6;
        gp_Pnt2d bestP = views[vi].P(g.centers[0]);
        for (const gp_XYZ& c : g.centers) {
          const gp_Pnt2d p = views[vi].P(c);
          const double dx = left ? bestP.X() - p.X() : p.X() - bestP.X();
          if (dx > 1e-6 || (std::fabs(dx) < 1e-6 && p.Y() > bestP.Y())) bestP = p;
        }
        gp_Pnt2d otherP = bestP;
        for (const gp_XYZ& c : g.centers) {
          const gp_Pnt2d p = views[vi].P(c);
          const double dx = left ? p.X() - otherP.X() : otherP.X() - p.X();
          if (dx > 1e-6 || (std::fabs(dx) < 1e-6 && p.Y() > otherP.Y())) otherP = p;
        }
        Callout co{vi, bestP.X(), bestP.Y(), lines};
        co.bx = otherP.X();
        co.by = otherP.Y();
        co.r = rr;
        co.side = left ? 1 : 0;
        co.key = ht.first;
        if (T(req, "gdt") == "1" && rotAxis < 0 && g.axis == 2)
          co.lines.push_back(std::string("\x02") + "pos;Ø" + GeoTol(maxExt0, dec) + ";A;B;C");
        callouts.push_back(co);
      }

      // Yarıklar: karşılıklı iki yarım silindir
      std::vector<char> usedCyl(feat.cyls.size(), 0);
      struct SlotGroup {
        int vi;
        double w, l;
        int n;
        gp_Pnt2d lo, hi;  // en soldaki ve en sağdaki uç yayının merkezi
      };
      std::vector<SlotGroup> slots;
      std::vector<std::pair<int, double>> skipLv;  // başka açıklamada verilen düz yüzler (yarık yanı, kanal)
      for (size_t i = 0; i < feat.cyls.size(); ++i) {
        const Cyl& c = feat.cyls[i];
        if (!c.hole || c.axis < 0 || usedCyl[i] || std::fabs(c.span - kPi) > 0.05) continue;
        for (size_t j = i + 1; j < feat.cyls.size(); ++j) {
          const Cyl& d = feat.cyls[j];
          if (!d.hole || usedCyl[j] || d.axis != c.axis || std::fabs(d.r - c.r) > 2e-3 || std::fabs(d.span - kPi) > 0.05) continue;
          if (std::fabs(c.t0 - d.t0) > 1e-2 && std::fabs(c.t0 + d.t0) > 1e-2 && std::fabs(c.t1 - d.t1) > 1e-2) continue;
          gp_XYZ v = d.loc - c.loc;
          v -= c.dir * v.Dot(c.dir);
          const double dist = v.Modulus();
          if (dist < 1e-3) continue;
          // Yay ortaları birbirinden dışa bakmalı
          if ((c.mid - c.loc).Dot(v) > 0 || (d.mid - d.loc).Dot(v) < 0) continue;
          if (std::fabs((c.mid - c.loc).Dot(v)) < 0.9 * c.r * dist) continue;
          usedCyl[i] = usedCyl[j] = 1;
          const int vi = circleView(c.axis);
          if (!views[vi].used) break;
          const gp_XYZ m = c.loc + v * 0.5;
          const gp_Pnt2d p = views[vi].P(m), dv = gp_Pnt2d(v.Dot(views[vi].xdir) / dist, v.Dot(views[vi].ydir) / dist);
          centrePos(vi, c.axis, m, std::fabs(dv.X()) > 0.7 ? c.r : 0.5 * dist + c.r);
          for (int a = 0; a < 3; ++a) {
            if (a == c.axis || std::fabs(v.Dot(ruf[a])) > 1e-3 * dist) continue;
            skipLv.push_back({a, m.Dot(ruf[a]) - c.r});
            skipLv.push_back({a, m.Dot(ruf[a]) + c.r});
          }
          // Ok, yarığın yazı tarafındaki uç yayına değer (düz kenara değerse çizgiyle çakışır)
          gp_Pnt2d e0(p.X() - 0.5 * dist * dv.X(), p.Y() - 0.5 * dist * dv.Y()), e1(p.X() + 0.5 * dist * dv.X(), p.Y() + 0.5 * dist * dv.Y());
          if (std::fabs(e0.X() - e1.X()) < 1e-3) {  // dik yarık: üstteki uç
            if (e0.Y() > e1.Y()) e1 = e0;
            e0 = e1;
          } else if (e0.X() > e1.X()) {
            std::swap(e0, e1);
          }
          bool found = false;
          for (SlotGroup& s : slots) {
            if (s.vi == vi && std::fabs(s.w - 2 * c.r) < 0.02 && std::fabs(s.l - dist - 2 * c.r) < 0.02) {
              ++s.n;
              if (e0.X() < s.lo.X()) s.lo = e0;
              if (e1.X() > s.hi.X()) s.hi = e1;
              found = true;
              break;
            }
          }
          if (!found) slots.push_back({vi, 2 * c.r, dist + 2 * c.r, 1, e0, e1});
          break;
        }
      }
      for (const SlotGroup& s : slots) {
        char kb[64];
        std::snprintf(kb, sizeof(kb), "S%d:%.2f:%.2f", s.vi, s.w, s.l);
        const bool left = 0.5 * (s.lo.X() + s.hi.X()) < 0.5 * (views[s.vi].x0 + views[s.vi].x1) - 1e-6;
        const gp_Pnt2d &at = left ? s.lo : s.hi, &other = left ? s.hi : s.lo;
        Callout co{s.vi, at.X(), at.Y(),
                   {WithTol(req, kb, (s.n > 1 ? std::to_string(s.n) + "× " : std::string()) + T(req, "W_slot", "kanal") + " " + Num(s.w, dec) + " × " + Num(s.l, dec))}};
        co.key = kb;
        co.r = 0.5 * s.w;
        co.bx = other.X();
        co.by = other.Y();
        co.side = left ? 1 : 0;
        callouts.push_back(co);
      }

      // Göbek / mil merkezleri de konum zincirine girer
      for (const Cyl& c : feat.cyls) {
        if (c.axis < 0 || c.hole || c.span < 2 * kPi - 0.2) continue;
        const int vi = circleView(c.axis);
        if (!views[vi].used) continue;
        bool off = false;
        for (int a = 0; a < 3; ++a)
          if (a != c.axis && !isMid(a, c.loc.Dot(ruf[a]))) off = true;
        if (off) centrePos(vi, c.axis, c.loc, 0);
      }

      // Zincir ölçüler: taban kenarından ilk deliğe, sonra delikten deliğe
      for (int vi : {kFront, kTop, kSide}) {
        if (!views[vi].used) continue;
        for (int a = 0; a < 3; ++a) {
          std::vector<Pos>& ps = pos[vi][a];
          if (ps.empty() || amap[vi][a].va < 0) continue;
          const double sg = amap[vi][a].sign;
          std::sort(ps.begin(), ps.end(), [&](const Pos& p, const Pos& q) { return sg * p.v < sg * q.v; });
          double prev = baseOf(vi, a), pe = NAN;
          size_t i = 0;
          // Eş merkezli tek delik ve simetrik parça: konum eksenden bellidir ama yine de verilir
          while (i < ps.size()) {
            const double d0 = std::fabs(ps[i].v - prev);
            size_t j = i;
            while (j + 1 < ps.size() && !std::isnan(pe) && std::fabs(std::fabs(ps[j + 1].v - ps[j].v) - d0) < 0.011) ++j;
            const size_t n = j - i + 1;
            if (!std::isnan(pe) && n >= 3) {
              addDim(vi, a, prev, ps[j].v, pe, ps[j].ext, 0,
                     std::to_string(n) + "× " + Num(d0, dec) + " (=" + Num(d0 * static_cast<double>(n), dec) + ")");
              prev = ps[j].v;
              pe = ps[j].ext;
              i = j + 1;
              continue;
            }
            addDim(vi, a, prev, ps[i].v, pe, ps[i].ext, 0);
            prev = ps[i].v;
            pe = ps[i].ext;
            ++i;
          }
        }
      }

      // 3) Dış silindirler (miller, göbekler) ve yarıçaplar
      std::vector<std::pair<int, double>> doneDia;
      std::map<std::pair<int, long>, int> radiusCount;
      std::map<std::pair<int, long>, gp_Pnt2d> radiusAnchor;
      std::map<std::pair<int, long>, bool> bigArc;  // yarım daireden büyük yay çapla ölçülür
      for (size_t ci = 0; ci < feat.cyls.size(); ++ci) {
        const Cyl& c = feat.cyls[ci];
        if (c.axis < 0 || usedCyl[ci]) continue;
        if (c.span > 2 * kPi - 0.2 && !c.hole) {
          bool seen = false;
          for (const auto& d : doneDia) {
            if (d.first == c.axis && std::fabs(d.second - c.r) < 1e-3) seen = true;
          }
          if (seen || doneDia.size() >= 8) continue;
          doneDia.push_back({c.axis, c.r});
          // Faturalı mil kanalı (segman, taşlama): iki yanı da büyük çaplı dar silindir
          if (rotAxis == c.axis && c.axis != 2 && c.t1 - c.t0 < 0.06 * maxExt) {
            int bigger = 0;
            for (const Cyl& o : feat.cyls) {
              if (&o == &c || o.hole || o.axis != c.axis || o.r <= c.r + 1e-3) continue;
              if (std::fabs(o.t0 - c.t1) < 1e-2 || std::fabs(o.t1 - c.t0) < 1e-2) ++bigger;
            }
            if (bigger >= 2) {
              const gp_Pnt2d q = views[kFront].P(c.loc + c.dir * (0.5 * (c.t0 + c.t1) - c.loc.Dot(c.dir)));
              char kg[48];
              std::snprintf(kg, sizeof(kg), "G%d:%.2f:%.2f", c.axis, c.t1 - c.t0, c.r);
              Callout co{kFront, c.axis == 0 ? q.X() : q.X() + c.r, c.axis == 0 ? q.Y() + c.r : q.Y(),
                         {WithTol(req, kg, T(req, "W_groove", "kanal") + " " + Num(c.t1 - c.t0, dec) + " × Ø" + Num(2 * c.r, dec))}};
              co.key = kg;
              co.size = c.t1 - c.t0;
              co.groove = true;
              callouts.push_back(co);
              const double s1 = c.loc.Dot(ruf[c.axis]) + (c.dir.Dot(ruf[c.axis]) > 0 ? 1 : -1) * (c.t1 - c.loc.Dot(c.dir));
              const double s0 = c.loc.Dot(ruf[c.axis]) + (c.dir.Dot(ruf[c.axis]) > 0 ? 1 : -1) * (c.t0 - c.loc.Dot(c.dir));
              skipLv.push_back({c.axis, amap[kFront][c.axis].sign > 0 ? std::max(s0, s1) : std::min(s0, s1)});
              continue;
            }
          }
          char kb[48];
          std::snprintf(kb, sizeof(kb), "D%d:%.2f", c.axis, 2 * c.r);
          const std::string txt = WithTol(req, kb, "Ø" + Num(2 * c.r, dec));
          if (c.axis == 2) {
            // Yan görünüş varsa çap orada iki uzatma çizgisiyle; yoksa ön görünüşte okla
            const gp_Pnt2d p = views[kFront].P(c.loc);
            Callout co{kFront, p.X(), p.Y(), {txt}};
            co.r = c.r;
            co.key = kb;
            callouts.push_back(co);
          } else {
            const gp_XYZ m = c.loc + c.dir * (0.5 * (c.t0 + c.t1) - c.loc.Dot(c.dir));
            const gp_Pnt2d p = views[kFront].P(m);
            InDim d;
            d.view = kFront;
            d.vertical = c.axis == 0;  // eksen yatay -> çap dikey
            d.pos = d.vertical ? p.X() : p.Y();
            const gp_Pnt2d e0 = views[kFront].P(c.loc + c.dir * (c.t0 - c.loc.Dot(c.dir)));
            const gp_Pnt2d e1 = views[kFront].P(c.loc + c.dir * (c.t1 - c.loc.Dot(c.dir)));
            d.span0 = d.vertical ? std::min(e0.X(), e1.X()) : std::min(e0.Y(), e1.Y());
            d.span1 = d.vertical ? std::max(e0.X(), e1.X()) : std::max(e0.Y(), e1.Y());
            const double ctr = d.vertical ? p.Y() : p.X();
            d.a = ctr - c.r;
            d.b = ctr + c.r;
            d.text = txt;
            d.key = kb;
            indims.push_back(d);
          }
        } else if (c.span < 2 * kPi - 0.2 && c.span > 0.5 && c.r > 0.2) {
          const int vi = circleView(c.axis);
          if (!views[vi].used) continue;
          const auto key = std::make_pair(vi, std::lround(c.r * 100));
          const gp_Pnt2d p = views[vi].P(c.mid);
          if (c.span > kPi + 0.05) bigArc[key] = true;
          // en sağ üstteki yay
          if (radiusCount[key]++ == 0 || p.X() + p.Y() > radiusAnchor[key].X() + radiusAnchor[key].Y() + 1e-6) radiusAnchor[key] = p;
        }
      }
      // En sık küçük yarıçap (döküm / kaynak köşeleri) not olarak yazılır
      std::map<long, int> rTotal;
      for (const auto& rc : radiusCount) rTotal[rc.first.second] += rc.second;
      long noteR = -1;
      int noteN = 0;
      for (const auto& rt : rTotal) {
        if (rt.second >= 5 && rt.second > noteN && rt.first / 100.0 < 0.06 * maxExt) {
          noteN = rt.second;
          noteR = rt.first;
        }
      }
      if (noteR >= 0) extraNote = T(req, "W_rnote", "Belirtilmeyen radyüsler") + " R" + Num(noteR / 100.0, dec);
      int perViewR[kViewCount] = {};
      for (auto it = radiusCount.rbegin(); it != radiusCount.rend(); ++it) {
        const int vi = it->first.first;
        if (it->first.second == noteR) continue;
        if (perViewR[vi]++ >= 4) continue;
        char kb[48];
        std::snprintf(kb, sizeof(kb), "R%d:%ld", vi, it->first.second);
        std::string txt;
        if (it->second > 1) txt = std::to_string(it->second) + "× ";
        txt = WithTol(req, kb, txt + (bigArc.count(it->first) ? "Ø" + Num(it->first.second / 50.0, dec) : "R" + Num(it->first.second / 100.0, dec)));
        const gp_Pnt2d p = radiusAnchor[it->first];
        Callout co{vi, p.X(), p.Y(), {txt}};
        co.key = kb;
        co.size = it->first.second / 100.0;
        if (p.X() < 0.5 * (views[vi].x0 + views[vi].x1)) co.side = 1;
        callouts.push_back(co);
      }

      // 4) Pahlar: eş boyutlular tek açıklamada
      struct Bevel {
        int vi;
        double c, ang;
        int n;
        gp_Pnt2d p;
      };
      std::vector<Bevel> bevels;
      auto addBevel = [&](int vi, double c, double ang, const gp_Pnt2d& p) {
        for (Bevel& b : bevels) {
          if (b.vi == vi && std::fabs(b.c - c) < 0.011 && std::fabs(b.ang - ang) < 0.1) {
            ++b.n;
            if (p.X() + p.Y() > b.p.X() + b.p.Y()) b.p = p;
            return;
          }
        }
        bevels.push_back({vi, c, ang, 1, p});
      };
      for (const ConeF& c : feat.cones) {
        if (c.axis < 0 || c.hole || c.t1 - c.t0 > 0.12 * maxExt) continue;
        const int vi = c.axis == 2 ? kSide : kFront;
        if (!views[vi].used) continue;
        const gp_XYZ m = c.loc + c.dir * (0.5 * (c.t0 + c.t1) - c.loc.Dot(c.dir));
        const gp_Pnt2d q = views[vi].P(m), ad = gp_Pnt2d(c.dir.Dot(views[vi].xdir), c.dir.Dot(views[vi].ydir));
        const double rm = 0.5 * (c.r0 + c.r1);
        const gp_Pnt2d p = std::fabs(ad.X()) > 0.5 ? gp_Pnt2d(q.X(), q.Y() + rm) : gp_Pnt2d(q.X() + rm, q.Y());
        addBevel(vi, c.t1 - c.t0, std::fabs(c.angle) * 180 / kPi, p);
      }
      for (const Slant& s : feat.slants) {
        const int vi = circleView(s.along);
        if (!views[vi].used) continue;
        const gp_Pnt2d p0 = views[vi].P(s.p0), p1 = views[vi].P(s.p1);
        const double dx = std::fabs(p1.X() - p0.X()), dy = std::fabs(p1.Y() - p0.Y());
        if (std::fabs(dx - dy) > 0.003 * (dx + dy) + 0.002 && std::hypot(dx, dy) < 0.02 * diag) continue;  // dilimli eğri parçası
        const gp_Pnt2d m(0.5 * (p0.X() + p1.X()), 0.5 * (p0.Y() + p1.Y()));
        if (std::fabs(dx - dy) < 0.003 * (dx + dy) + 0.002) {
          addBevel(vi, dx, 45, m);
          continue;
        }
        if (nSlant++ >= 4) continue;
        // Eğik kenar: açı + iki ucun konumu
        const double ang = std::atan2(dy, dx) * 180 / kPi;
        Callout co{vi, m.X(), m.Y(), {Num(ang, dec) + "°"}};
        if (m.X() < 0.5 * (views[vi].x0 + views[vi].x1)) co.side = 1;
        callouts.push_back(co);
        for (int a = 0; a < 3; ++a) {
          if (amap[vi][a].va < 0) continue;
          for (const gp_XYZ& q : {s.p0, s.p1}) {
            const double v = q.Dot(ruf[a]);
            if (std::fabs(v - mins[a]) < tolOf(a) || std::fabs(v - maxs[a]) < tolOf(a)) continue;
            const gp_Pnt2d w = views[vi].P(q);
            slantLv.push_back({a, vi, v, amap[vi][a].va == 0 ? w.Y() : w.X()});
          }
        }
      }
      std::sort(bevels.begin(), bevels.end(), [](const Bevel& p, const Bevel& q) { return p.n > q.n; });
      for (size_t i = 0; i < bevels.size() && i < 5; ++i) {
        const Bevel& b = bevels[i];
        char kb[48];
        std::snprintf(kb, sizeof(kb), "C%d:%.2f", b.vi, b.c);
        Callout co{b.vi, b.p.X(), b.p.Y(),
                   {WithTol(req, kb, (b.n > 1 ? std::to_string(b.n) + "× " : std::string()) + Num(b.c, dec) + "×" + Num(b.ang, dec) + "°")}};
        co.key = kb;
        co.size = b.c;
        if (b.p.X() < 0.5 * (views[b.vi].x0 + views[b.vi].x1)) co.side = 1;
        callouts.push_back(co);
      }

      // 5) Düz yüzey kademeleri: R ve U ön görünüşte, F yan (kesit) ya da üst görünüşte.
      //    Ortaya göre simetrik iki yüzey tek genişlik ölçüsü olur; diğerleri taban kenarından.
      for (int a = 0; a < 3; ++a) {
        int vi = a == 2 ? (views[kSide].used ? kSide : kTop) : kFront;
        if (!views[vi].used || amap[vi][a].va < 0) continue;
        const int va = amap[vi][a].va;
        const int side = sideFor(vi, va);
        const bool up = side == kSideTop || side == kSideRight;
        std::vector<Level> uniq;
        for (const Level& l : feat.levels[a]) {
          if (std::fabs(l.v - mins[a]) < tolOf(a) || std::fabs(l.v - maxs[a]) < tolOf(a)) continue;
          bool given = false;
          for (const auto& k : skipLv) given = given || (k.first == a && std::fabs(k.second - l.v) < 2e-3);
          if (given) continue;
          // Yüzün bu görünüşteki dik kapsamı: uzatma çizgisi oradan başlar
          double e = NAN;
          for (int b = 0; b < 3; ++b) {
            const AxisMap m = amap[vi][b];
            if (b == a || m.va < 0) continue;
            const double x = std::max(m.sign * l.lo[b], m.sign * l.hi[b]), n = std::min(m.sign * l.lo[b], m.sign * l.hi[b]);
            e = up ? x : n;
          }
          bool same = false;
          for (Level& u : uniq) {
            if (std::fabs(u.v - l.v) < 1e-3) {
              u.area += l.area;
              u.ext = up ? std::max(u.ext, e) : std::min(u.ext, e);
              same = true;
              break;
            }
          }
          if (!same) {
            uniq.push_back(l);
            uniq.back().ext = e;
          }
        }
        for (const SlantLevel& s : slantLv)
          if (s.axis == a && s.view == vi) {
            bool same = false;
            for (const Level& u : uniq) same = same || std::fabs(u.v - s.v) < 1e-2;
            if (!same) {
              Level l;
              l.v = s.v;
              l.area = 1e6;
              l.ext = s.ext;
              uniq.push_back(l);
            }
          }
        std::sort(uniq.begin(), uniq.end(), [](const Level& p, const Level& q) { return p.area > q.area; });
        const size_t maxLv = rotAxis == a ? 7 : 5;
        if (uniq.size() > maxLv) uniq.resize(maxLv);
        std::vector<char> used(uniq.size(), 0);
        for (size_t i = 0; i < uniq.size(); ++i) {
          if (used[i]) continue;
          for (size_t j = i + 1; j < uniq.size() && rotAxis != a; ++j) {
            if (used[j] || std::fabs(uniq[i].v + uniq[j].v - mins[a] - maxs[a]) > 3 * tolOf(a)) continue;
            used[i] = used[j] = 1;
            addDim(vi, a, uniq[i].v, uniq[j].v, uniq[i].ext, uniq[j].ext, 1);
            break;
          }
          if (used[i]) continue;
          addDim(vi, a, baseOf(vi, a), uniq[i].v, NAN, uniq[i].ext, 1);
        }
      }
    }

    // ---- Montaj balonları (izometrik)
    if (assembly && views[kIso].used) {
      std::vector<char> doneItem(4096, 0);
      size_t si = 0;
      for (size_t pi = 0; pi < req.parts.size(); ++pi) {
        if (req.parts[pi].shape.IsNull()) continue;
        const int item = req.parts[pi].item;
        const size_t idx = si++;
        if (item <= 0 || item >= 4096 || doneItem[static_cast<size_t>(item)]) continue;
        if (idx >= perPart.size()) continue;
        // En uzun görünen çizginin ortası
        double bestLen = 0, ax = 0, ay = 0;
        for (const Poly2& p : perPart[idx]) {
          for (size_t k = 0; k + 3 < p.xy.size(); k += 2) {
            const double l = std::hypot(p.xy[k + 2] - p.xy[k], p.xy[k + 3] - p.xy[k + 1]);
            if (l > bestLen) {
              bestLen = l;
              ax = 0.5 * (p.xy[k] + p.xy[k + 2]);
              ay = 0.5 * (p.xy[k + 1] + p.xy[k + 3]);
            }
          }
        }
        if (bestLen <= 0) continue;
        doneItem[static_cast<size_t>(item)] = 1;
        balloons.push_back({item, kIso, ax, ay});
      }
    }
  }

  // ================================================================ yerleşim
  struct Area {
    double l, t, r, b;
    double W() const { return r - l; }
    double H() const { return b - t; }
  };
  const bool fa = req.firstAngle;
  const bool hasSide = views[kSide].used, hasTop = views[kTop].used, hasIso = views[kIso].used;
  const bool hasSec = views[kSection].used;
  const bool gdt = !req.assembly && req.dims && rotAxis < 0 && T(req, "gdt") == "1";
  const bool cutTrace = secView >= 0 && traceView >= 0 && views[traceView].used;
  const bool traceVertical = cutTrace && amap[traceView][secAxis].va == 0;

  // Açıklama okları ölçü çizgilerini kesmesin: ölçüler bir yanda toplandıysa ve açıklama azsa
  // hepsi boş yandaki sütuna geçer.
  for (int vi = 0; vi < kViewCount; ++vi) {
    int dimN[2] = {}, coN[2] = {};
    for (const LinDim& d : lins)
      if (d.view == vi && (d.side == kSideRight || d.side == kSideLeft)) ++dimN[d.side == kSideLeft];
    for (const Callout& c : callouts)
      if (c.view == vi) ++coN[c.side];
    for (int sd = 0; sd < 2; ++sd) {
      if (dimN[sd] == 0 || dimN[1 - sd] > 0 || coN[sd] == 0 || coN[0] + coN[1] > 5) continue;
      for (Callout& c : callouts) {
        if (c.view != vi || c.side != sd) continue;
        c.side = 1 - sd;
        if (!std::isnan(c.bx)) {
          std::swap(c.ax, c.bx);
          std::swap(c.ay, c.by);
        }
      }
      break;
    }
  }

  // Kenardaki ölçüleri satırlara dağıtır: kısa ölçü içte, yazı ve oklar birbirine binmez.
  struct SideRows {
    int rows = 0;
    double first = kDimFirst;
    double ovLo = 0, ovHi = 0;  // dışa taşan yazıların görünüş kutusunu aşması (kâğıt mm)
  };
  SideRows sr[kViewCount][4];
  Margins mg[kViewCount];
  double coW[kViewCount][2] = {}, coH[kViewCount][2] = {};
  const double kLineH = 5.4;
  auto lineH = [&](const std::string& l) { return !l.empty() && l[0] == '\x02' ? 8.0 : kLineH; };
  auto frameW = [&](const std::string& l) {  // geometrik tolerans çerçevesi
    double w = 7;
    size_t p = l.find(';');
    while (p != std::string::npos) {
      const size_t e = l.find(';', p + 1);
      w += TextW(l.substr(p + 1, (e == std::string::npos ? l.size() : e) - p - 1), 3.0) + 2.6;
      p = e;
    }
    return w;
  };
  auto lineW = [&](const std::string& l) { return !l.empty() && l[0] == '\x02' ? frameW(l) : TextW(l, kDimText); };
  auto packSide = [&](int vi, int side, double s) {
    std::vector<LinDim*> ds;
    for (LinDim& d : lins)
      if (d.view == vi && d.side == side) ds.push_back(&d);
    std::sort(ds.begin(), ds.end(), [](const LinDim* p, const LinDim* q) {
      if ((p->prio == 2) != (q->prio == 2)) return q->prio == 2;
      const double lp = std::fabs(p->b - p->a), lq = std::fabs(q->b - q->a);
      return std::fabs(lp - lq) > 1e-6 ? lp < lq : p->a < q->a;
    });
    // Kâğıtta üst üste binecek kadar yakın kademe ölçülerinden yalnız biri kalır
    for (size_t i = 0; i < ds.size(); ++i) {
      ds[i]->skip = false;
      if (ds[i]->prio != 1) continue;
      if (s * std::fabs(ds[i]->b - ds[i]->a) < 0.6) ds[i]->skip = true;
      for (size_t j = 0; j < i && !ds[i]->skip; ++j)
        if (!ds[j]->skip && std::fabs(ds[j]->a - ds[i]->a) * s < 0.01 && std::fabs(ds[j]->b - ds[i]->b) * s < 1.2) ds[i]->skip = true;
    }
    ds.erase(std::remove_if(ds.begin(), ds.end(), [](const LinDim* d) { return d->skip; }), ds.end());
    std::vector<std::vector<std::pair<double, double>>> rows;
    auto freeIn = [&](size_t r, double lo, double hi) {
      if (r >= rows.size()) return true;
      for (const auto& iv : rows[r])
        if (lo < iv.second - 0.02 && hi > iv.first + 0.02) return false;
      return true;
    };
    for (LinDim* d : ds) {
      const double lo = s * std::min(d->a, d->b), hi = s * std::max(d->a, d->b), tw = TextW(d->text, kDimText);
      const bool in = hi - lo > tw + 1.6;
      size_t r = 0;
      for (;; ++r) {
        if (in) {
          const double e = hi - lo > 7.5 ? 0 : 5;
          if (!freeIn(r, lo - e, hi + e)) continue;
          d->outside = 0;
          if (rows.size() <= r) rows.resize(r + 1);
          rows[r].push_back({lo - e, hi + e});
          break;
        }
        const double mid = 0.5 * s * (side == kSideTop || side == kSideBottom ? views[vi].x0 + views[vi].x1 : views[vi].y0 + views[vi].y1);
        const int pref = 0.5 * (lo + hi) < mid ? -1 : 1;
        int o = 0;
        for (int c : {pref, -pref}) {
          const double a = c < 0 ? lo - 5 - tw : lo - 5, b = c < 0 ? hi + 5 : hi + 5 + tw;
          if (!freeIn(r, a, b)) continue;
          o = c;
          if (rows.size() <= r) rows.resize(r + 1);
          rows[r].push_back({a, b});
          break;
        }
        if (o != 0) {
          d->outside = o;
          break;
        }
      }
      d->row = static_cast<int>(r);
      const bool hz = side == kSideTop || side == kSideBottom;
      sr[vi][side].ovLo = std::max(sr[vi][side].ovLo, s * (hz ? views[vi].x0 : views[vi].y0) - rows[r].back().first);
      sr[vi][side].ovHi = std::max(sr[vi][side].ovHi, rows[r].back().second - s * (hz ? views[vi].x1 : views[vi].y1));
    }
    return static_cast<int>(rows.size());
  };
  double overK = 1;  // taşan yazıya ayrılan payın oranı (dar kâğıtta düşürülür)
  // Verilen ölçekte görünüş payları
  auto measure = [&](double s) {
    for (int vi = 0; vi < kViewCount; ++vi) {
      Margins& m = mg[vi];
      double st[4];
      for (int side = 0; side < 4; ++side) {
        SideRows& r = sr[vi][side];
        r.ovLo = r.ovHi = 0;
        r.rows = views[vi].used ? packSide(vi, side, s) : 0;
        r.first = kDimFirst;
        const bool traceEnd = cutTrace && vi == traceView &&
                              (traceVertical ? (side == kSideTop || side == kSideBottom) : (side == kSideLeft || side == kSideRight));
        if (traceEnd) r.first = 15;
        if (gdt && ((vi == kFront && (side == kSideBottom || side == kSideLeft)) || (vi == kSide && side == (fa ? kSideLeft : kSideRight)) ||
                    (vi == kTop && !hasSide && side == kSideTop)))
          r.first = std::max(r.first, 14.0);
        st[side] = r.rows > 0 ? r.first + (r.rows - 1) * kDimStep + 5.5 : (r.first > kDimFirst ? r.first : 5.0);
      }
      auto over = [&](int s0, int s1, bool hi) {
        const double v = hi ? std::max(sr[vi][s0].ovHi, sr[vi][s1].ovHi) : std::max(sr[vi][s0].ovLo, sr[vi][s1].ovLo);
        return v > 0 ? overK * v + 2 : 0.0;
      };
      m.t = std::max(st[kSideTop], over(kSideLeft, kSideRight, true));
      m.b = std::max(st[kSideBottom], over(kSideLeft, kSideRight, false));
      for (int sd = 0; sd < 2; ++sd) {
        coW[vi][sd] = coH[vi][sd] = 0;
        for (const Callout& c : callouts) {
          if (c.view != vi || c.side != sd || !views[vi].used || c.detail) continue;
          double w = 0, h = 2.5;
          for (const auto& l : c.lines) {
            w = std::max(w, lineW(l));
            h += lineH(l);
          }
          coW[vi][sd] = std::max(coW[vi][sd], w + 12);
          coH[vi][sd] += h;
        }
        const double need = coH[vi][sd] - (s * views[vi].H() + m.t + m.b - 4);
        if (need > 0) m.b += need;
      }
      m.l = std::max(st[kSideLeft] + coW[vi][1], over(kSideTop, kSideBottom, false));
      m.r = std::max(st[kSideRight] + coW[vi][0], over(kSideTop, kSideBottom, true));
      if (vi == secView) m.t += 9;  // "A-A" yazısı
      if (vi == kIso && req.assembly && !balloons.empty()) {
        const double half = 0.5 * static_cast<double>((balloons.size() + 1) / 2) * 12.0;
        m.l += 22;
        m.r += 22;
        m.t = std::max(m.t, half);
        m.b = std::max(m.b, half);
      }
    }
  };

  // Izgara: satır 0 = ön satırı (ön, yan, ek kesit), satır 1 = üst satırı; sütun 0 = ön sütunu.
  // Sütun 0 görünüşleri x'te, satır 0 görünüşleri y'de hizalıdır (izdüşüm bağı). Detay resminde
  // izometrik, delik tablosu ve ayrıntı görünüşleri ızgaraya girmez: kalan boş alana yerleşir.
  const int nBom = static_cast<int>(req.bom.size());
  const bool bomOnSheet = req.assembly && nBom > 0 && !req.bomOnly;
  auto frameOf = [&](int p) { return Area{20.0, 10.0, kPapers[p][0] - 10.0, kPapers[p][1] - 10.0}; };
  constexpr double kTabTag = 12, kTabXY = 17, kTabRow = 5;
  double tabDesc = 0;
  for (const HoleRow& r : holeRows) tabDesc = std::max(tabDesc, TextW(r.desc, 2.6) + 3);
  const double tabW = kTabTag + 2 * kTabXY + std::max(tabDesc, 24.0);

  struct Lay {
    bool ok = false;
    int paper = 0;
    double s = 1;
    Placed pl[kViewCount];
    bool on[kViewCount] = {};
    Area box[kViewCount];
    double isoS = 0;
    Area table{0, 0, 0, 0};
    int tabCols = 0, tabRows = 0;
    std::vector<Area> obst;
    Area area{0, 0, 1, 1};
  };
  // Engeller dışında kalan en uygun boş dikdörtgen; score(genişlik, yükseklik) en büyük olan
  auto freeRect = [](const Area& a, const std::vector<Area>& obst, const std::function<double(const Area&)>& score, Area& best) {
    std::vector<double> xs = {a.l, a.r}, ys = {a.t, a.b};
    for (const Area& o : obst) {
      for (double x : {o.l, o.r})
        if (x > a.l && x < a.r) xs.push_back(x);
      for (double y : {o.t, o.b})
        if (y > a.t && y < a.b) ys.push_back(y);
    }
    std::sort(xs.begin(), xs.end());
    std::sort(ys.begin(), ys.end());
    double bs = 0;
    for (size_t i = 0; i < xs.size(); ++i)
      for (size_t j = i + 1; j < xs.size(); ++j) {
        if (xs[j] - xs[i] < 8) continue;
        for (size_t k = 0; k < ys.size(); ++k)
          for (size_t m = k + 1; m < ys.size(); ++m) {
            if (ys[m] - ys[k] < 8) continue;
            const Area c{xs[i], ys[k], xs[j], ys[m]};
            bool hit = false;
            for (const Area& o : obst)
              if (o.l < c.r - 0.01 && o.r > c.l + 0.01 && o.t < c.b - 0.01 && o.b > c.t + 0.01) {
                hit = true;
                break;
              }
            if (hit) continue;
            const double v = score(c);
            if (v > bs) {
              bs = v;
              best = c;
            }
          }
      }
    return bs;
  };
  auto stdScale = [&](double s) {
    for (double c : kScales)
      if (c <= s * 1.0001) return c;
    return kScales[kScaleCount - 1];
  };
  // alt: ek kesit ön görünüşün altına (uzun parça); isoMin: izometriğin ana ölçeğe en az oranı
  auto layoutAt = [&](int p, double s, int alt, double isoMin) {
    Lay L;
    L.paper = p;
    L.s = s;
    measure(s);
    int sc[kViewCount], srw[kViewCount];
    for (int i = 0; i < kViewCount; ++i) sc[i] = srw[i] = -1;
    sc[kFront] = srw[kFront] = 0;
    if (hasTop) { sc[kTop] = 0; srw[kTop] = 1; }
    if (hasSide) { sc[kSide] = 1; srw[kSide] = 0; }
    if (hasIso && req.assembly) { sc[kIso] = 1; srw[kIso] = 1; }
    if (hasSec) {
      if (alt == 1) { sc[kSection] = 0; srw[kSection] = hasTop ? 2 : 1; }
      else { sc[kSection] = hasSide ? 2 : 1; srw[kSection] = 0; }
    }
    int nc = 0, nr = 0;
    double cl[3] = {}, cr[3] = {}, cw[3] = {}, rt[3] = {}, rb[3] = {}, rh[3] = {};
    for (int vi = 0; vi < kViewCount; ++vi) {
      if (sc[vi] < 0 || !views[vi].used) continue;
      const int c = sc[vi], r = srw[vi];
      nc = std::max(nc, c + 1);
      nr = std::max(nr, r + 1);
      cl[c] = std::max(cl[c], mg[vi].l + (c == 0 ? 0 : 0.5 * s * views[vi].W()));
      cr[c] = std::max(cr[c], mg[vi].r + (c == 0 ? 0 : 0.5 * s * views[vi].W()));
      if (c == 0) cw[c] = std::max(cw[c], s * views[vi].W());
      rt[r] = std::max(rt[r], mg[vi].t + (r == 0 ? 0 : 0.5 * s * views[vi].H()));
      rb[r] = std::max(rb[r], mg[vi].b + (r == 0 ? 0 : 0.5 * s * views[vi].H()));
      if (r == 0) rh[r] = std::max(rh[r], s * views[vi].H());
    }
    double totW = 0, totH = 0;
    for (int c = 0; c < nc; ++c) totW += cl[c] + cr[c] + cw[c];
    for (int r = 0; r < nr; ++r) totH += rt[r] + rb[r] + rh[r];
    const Area fr = frameOf(p);
    const double bomH = bomOnSheet ? (nBom + 1) * kBomRow : 0.0;
    std::vector<Area> opts = {{fr.l + 3, fr.t + 3, fr.r - 3, fr.b - kTitleH - bomH - 3}};
    if (bomOnSheet) opts.push_back({fr.l + 3, fr.t + 3, fr.r - kTitleW - 6, fr.b - kTitleH - 3});
    for (const Area& a : opts) {
      if (totW > a.W() || totH > a.H()) continue;
      double need = isoMin;
      for (int gi = 0; gi < 30; ++gi) {
        static const double capY[5] = {45, 30, 18, 8, 0}, capX[6] = {45, 30, 20, 12, 6, 0};
        const double cap = capX[gi % 6], capV = capY[gi / 6];
        Lay T0 = L;
        T0.area = a;
        const double gx = std::min(cap, (a.W() - totW) / (nc + 1)), gy = std::min(capV, (a.H() - totH) / (nr + 1));
        // Büyük boşluk kalıyorsa görünüş grubu ortaya yaklaşır
        const double spare = cap >= 20 ? 0.4 : 0, spareV = capV >= 18 ? 0.4 : 0;
        double x = a.l + gx + spare * std::max(0.0, a.W() - totW - (nc + 1) * gx), colC[3] = {}, rowC[3] = {};
        for (int c = 0; c < nc; ++c) {
          colC[c] = x + cl[c] + 0.5 * cw[c];
          x += cl[c] + cr[c] + cw[c] + gx;
        }
        // Birinci açı: ön satırı üstte; üçüncü açı: üst görünüş satırı üstte; ek kesit en altta
        const int order[3] = {fa || !hasTop ? 0 : 1, fa || !hasTop ? 1 : 0, 2};
        double y = a.t + gy + spareV * std::max(0.0, a.H() - totH - (nr + 1) * gy);
        for (int k = 0; k < 3; ++k) {
          const int r = order[k];
          if (r >= nr) continue;
          rowC[r] = y + rt[r] + 0.5 * rh[r];
          y += rt[r] + rb[r] + rh[r] + gy;
        }
        for (int vi = 0; vi < kViewCount; ++vi) {
          if (sc[vi] < 0 || !views[vi].used) continue;
          Placed& q = T0.pl[vi];
          T0.on[vi] = true;
          q.s = s;
          q.cx = colC[sc[vi]];
          q.cy = rowC[srw[vi]];
          q.mx = 0.5 * (views[vi].x0 + views[vi].x1);
          q.my = 0.5 * (views[vi].y0 + views[vi].y1);
          const double hw = 0.5 * s * views[vi].W(), hh = 0.5 * s * views[vi].H();
          T0.box[vi] = {q.cx - hw - mg[vi].l, q.cy - hh - mg[vi].t, q.cx + hw + mg[vi].r, q.cy + hh + mg[vi].b};
          T0.obst.push_back(T0.box[vi]);
        }
        if (!holeRows.empty()) {
          const int n = static_cast<int>(holeRows.size());
          Area best{0, 0, 0, 0};
          int cols = 0, rows = 0;
          for (int c = 1; c <= 3 && cols == 0; ++c) {
            const int rw = (n + c - 1) / c;
            const double w = c * tabW + (c - 1) * 3 + 4, h = (rw + 1) * kTabRow + 10;
            if (freeRect(a, T0.obst, [&](const Area& f) { return f.W() >= w && f.H() >= h ? 1e6 + f.r - 0.2 * f.t : 0.0; }, best) > 0) {
              cols = c;
              rows = rw;
              T0.table = {best.r - w + 2, best.t + 8, best.r - 2, best.t + 8 + (rw + 1) * kTabRow};
            }
          }
          if (cols == 0) continue;
          T0.tabCols = cols;
          T0.tabRows = rows;
          T0.obst.push_back({T0.table.l - 3, T0.table.t - 8, T0.table.r + 3, T0.table.b + 3});
        }
        if (hasIso && !req.assembly) {
          Area best{0, 0, 0, 0};
          const double f = freeRect(a, T0.obst, [&](const Area& q) {
            return std::min((q.W() - 8) / std::max(views[kIso].W(), 1e-9), (q.H() - 14) / std::max(views[kIso].H(), 1e-9));
          }, best);
          const double st = f > 0 ? std::min(s, stdScale(f)) : 0;
          if (st >= s * need && st > 0) {
            Placed& q = T0.pl[kIso];
            q.s = T0.isoS = st;
            // Boş alan çok genişse izometrik görünüşlere yakın dursun
            const double w = st * views[kIso].W(), h = st * views[kIso].H();
            q.cx = std::min(0.5 * (best.l + best.r), best.l + 0.5 * w + 30);
            q.cy = std::min(0.5 * (best.t + best.b), best.t + 0.5 * h + 25);
            q.mx = 0.5 * (views[kIso].x0 + views[kIso].x1);
            q.my = 0.5 * (views[kIso].y0 + views[kIso].y1);
            T0.on[kIso] = true;
            T0.box[kIso] = {q.cx - 0.5 * w - 4, q.cy - 0.5 * h - 4, q.cx + 0.5 * w + 4, q.cy + 0.5 * h + 10};
            T0.obst.push_back(T0.box[kIso]);
          } else if (need > 0) {
            continue;
          }
        }
        T0.ok = true;
        return T0;
      }
    }
    return L;
  };

  Lay lay;
  int paper = req.paper;
  if (req.bomOnly) {
    // Seçilen kâğıda sığmayan satırlar kaybolmasın: gerekirse daha büyük kâğıda geçilir.
    paper = req.paper >= 0 && req.paper < 5 ? req.paper : 0;
    for (int p = paper; p < 5; ++p) {
      const Area f = frameOf(p);
      const int perBlock = static_cast<int>((f.b - f.t - kTitleH - 17) / kBomRow) - 1;  // çizimdeki hesapla aynı
      const int blocks = static_cast<int>((f.r - f.l - 8) / (kTitleW + 8));
      paper = p;
      if (perBlock * std::max(blocks, 1) >= nBom) break;
    }
  } else {
    const double maxDim = std::max({ext[0], ext[1], ext[2]});
    // Kâğıtta en uygun ölçek: izometrik ana ölçekte, sonra yarı ölçekte, sonra ne kadar sığarsa
    auto bestOn = [&](int p, double cap) {
      Lay best;
      for (double isoMin : {0.99, 0.49, 0.19, 0.0}) {
        for (double sc : kScales) {
          if (sc * maxDim > cap || (best.ok && sc < 1.9 * best.s)) continue;
          for (int alt = 0; alt < (hasSec ? 2 : 1); ++alt) {
            const Lay L = layoutAt(p, sc, alt, isoMin);
            if (L.ok && (!best.ok || L.s > best.s * 1.0001)) best = L;
          }
          if (best.ok && sc <= best.s) break;
        }
      }
      return best;
    };
    if (req.paper >= 0 && req.paper < 5) {
      lay = bestOn(req.paper, 1e9);
    } else {
      // Hedef: en büyük boy kâğıtta 150 mm'yi (montajda 200) geçmeyen en büyük standart ölçek.
      // Bu ölçek ya da en az 85 mm'lik görünüş sığan en küçük kâğıt seçilir.
      const double limit = req.assembly ? 200.0 : 150.0;
      const double target = stdScale(limit / std::max(maxDim, 1e-9));
      const int maxPaper = req.assembly ? 4 : 3;
      for (int p = 0; p <= maxPaper; ++p) {
        const Lay L = bestOn(p, std::max(limit, target * maxDim * 1.0001));
        if (!L.ok) continue;
        if (!lay.ok || L.s > lay.s * 1.0001) lay = L;
        const bool isoOk = req.assembly || !hasIso || L.isoS >= 0.39 * L.s;
        if (isoOk && L.s >= lay.s * 0.9999) lay = L;
        if (isoOk && (lay.s >= target * 0.9999 || lay.s * maxDim >= (req.assembly ? 130 : 85))) break;
      }
    }
    if (lay.ok && req.paper < 0) {
      // Kâğıt boş kalıyorsa aynı kâğıtta bir üst ölçek
      const Lay L = bestOn(lay.paper, 1e9);
      if (L.ok && L.s > lay.s * 1.0001 && (req.assembly || L.isoS >= 0.49 * L.s)) lay = L;
    }
    if (!lay.ok) {
      // Sığmayan uç durum: en büyük kâğıt, en küçük ölçek
      const int p = req.paper >= 0 && req.paper < 5 ? req.paper : 4;
      lay = layoutAt(p, kScales[kScaleCount - 1], 0, 0.0);
      lay.paper = p;
    }
    if (lay.s * maxDim < 60) {
      // Dar kâğıt: taşan yazı paylarını kısıp daha büyük ölçek dene
      const Lay keep = lay;
      overK = 0.3;
      const Lay L = bestOn(lay.paper, 1e9);
      if (L.ok && L.s > keep.s * 1.0001) lay = L;
      else overK = 1;
    }
    paper = lay.paper;
    measure(lay.s);
  }
  const double scale = req.bomOnly ? 1.0 : lay.s;
  res.paper = paper;
  res.paperW = kPapers[paper][0];
  res.paperH = kPapers[paper][1];
  res.scale = scale;
  res.scaleText = req.bomOnly ? "-" : ScaleText(scale);
  const Area fr = frameOf(paper);

  // ================================================================ çizim
  // ---- Çerçeve, bölge işaretleri, ortalama işaretleri (ISO 5457)
  {
    const double W = res.paperW, H = res.paperH;
    out.Rect(kStyleThin, 5, 5, W - 5, H - 5);
    out.Rect(kStyleThick, fr.l, fr.t, fr.r, fr.b);
    const int zc = kZoneCols[paper], zr = kZoneRows[paper];
    for (int i = 0; i < zc; ++i) {
      const double x0 = fr.l + (fr.r - fr.l) * i / zc;
      const double x1 = fr.l + (fr.r - fr.l) * (i + 1) / zc;
      if (i > 0) {
        out.Line(kStyleThin, x0, 5, x0, fr.t);
        out.Line(kStyleThin, x0, fr.b, x0, H - 5);
      }
      const std::string n = std::to_string(i + 1);
      out.Text(0.5 * (x0 + x1), 0.5 * (5 + fr.t), 2.5, 0, 1, 1, false, 0, n);
      out.Text(0.5 * (x0 + x1), 0.5 * (fr.b + H - 5), 2.5, 0, 1, 1, false, 0, n);
    }
    for (int i = 0; i < zr; ++i) {
      const double y0 = fr.t + (fr.b - fr.t) * i / zr;
      const double y1 = fr.t + (fr.b - fr.t) * (i + 1) / zr;
      if (i > 0) {
        out.Line(kStyleThin, 5, y0, fr.l, y0);
        out.Line(kStyleThin, fr.r, y0, W - 5, y0);
      }
      const std::string n(1, static_cast<char>('A' + i));
      out.Text(0.5 * (5 + fr.l), 0.5 * (y0 + y1), 2.5, 0, 1, 1, false, 0, n);
      out.Text(0.5 * (fr.r + W - 5), 0.5 * (y0 + y1), 2.5, 0, 1, 1, false, 0, n);
    }
    // ortalama işaretleri
    out.Line(kStyleThick, W / 2, 5, W / 2, fr.t);
    out.Line(kStyleThick, W / 2, H - 5, W / 2, fr.b);
    out.Line(kStyleThick, 5, H / 2, fr.l, H / 2);
    out.Line(kStyleThick, W - 5, H / 2, fr.r, H / 2);
  }

  // ---- Antet (ISO 7200 düzeni)
  const double tx0 = fr.r - kTitleW, ty0 = fr.b - kTitleH;
  {
    auto cell = [&](double x, double y, double w, double h, const std::string& label, const std::string& value,
                    double vh, bool bold) {
      out.Rect(kStyleThin, x, y, x + w, y + h);
      if (!label.empty()) out.Text(x + 1.2, y + 0.7, 1.8, 0, 0, 2, false, w - 2, label);
      if (!value.empty()) out.Text(x + 1.5, y + h - 1.4, vh, 0, 0, 0, bold, w - 3, value);
    };
    const double rh = 8;
    // A sütunu: firma + çizen/kontrol/onay
    cell(tx0, ty0, 55, 2 * rh, T(req, "L_company"), T(req, "company"), 5, true);
    cell(tx0, ty0 + 2 * rh, 35, rh, T(req, "L_drawn"), T(req, "drawn"), 3, false);
    cell(tx0 + 35, ty0 + 2 * rh, 20, rh, T(req, "L_date"), T(req, "date"), 2.5, false);
    cell(tx0, ty0 + 3 * rh, 35, rh, T(req, "L_checked"), T(req, "checked"), 3, false);
    cell(tx0 + 35, ty0 + 3 * rh, 20, rh, T(req, "L_date"), "", 2.5, false);
    cell(tx0, ty0 + 4 * rh, 35, rh, T(req, "L_approved"), T(req, "approved"), 3, false);
    cell(tx0 + 35, ty0 + 4 * rh, 20, rh, T(req, "L_date"), "", 2.5, false);
    // B sütunu: başlık, malzeme, tolerans, kütle, yüzey
    const double bx = tx0 + 55;
    cell(bx, ty0, 75, 2 * rh, T(req, "L_title"), T(req, "title"), 5.5, true);
    cell(bx, ty0 + 2 * rh, 75, rh, T(req, "L_material"), T(req, "material"), 3.0, false);
    cell(bx, ty0 + 3 * rh, 75, rh, T(req, "L_tol"), T(req, "tol"), 3.0, false);
    cell(bx, ty0 + 4 * rh, 37.5, rh, T(req, "L_mass"), T(req, "mass"), 3.0, false);
    cell(bx + 37.5, ty0 + 4 * rh, 37.5, rh, T(req, "L_surface"), T(req, "surface"), 3.0, false);
    // C sütunu: ölçek, kâğıt, izdüşüm, birim, resim no, rev, sayfa
    const double cx = tx0 + 130;
    cell(cx, ty0, 25, rh, T(req, "L_scale"), res.scaleText, 3.0, true);
    cell(cx + 25, ty0, 25, rh, T(req, "L_paper"), kPaperNames[paper], 3.0, false);
    cell(cx, ty0 + rh, 25, rh, T(req, "L_proj"), "", 3, false);
    cell(cx + 25, ty0 + rh, 25, rh, T(req, "L_unit"), "mm", 3.0, false);
    cell(cx, ty0 + 2 * rh, 50, 2 * rh, T(req, "L_dwgno"), T(req, "dwgno"), 4.5, true);
    cell(cx, ty0 + 4 * rh, 15, rh, T(req, "L_rev"), T(req, "rev"), 3.0, false);
    cell(cx + 15, ty0 + 4 * rh, 35, rh, T(req, "L_sheet"), T(req, "sheet"), 3.0, false);
    out.Rect(kStyleThick, tx0, ty0, fr.r, fr.b);
    // İzdüşüm sembolü (ISO 128 / ISO 5456-2)
    {
      const double sx = cx + (fa ? 17.2 : 14.6), sy = ty0 + rh + 4.6, h = 4.0;
      const double coneX = fa ? sx - 8 : sx + 1.5;
      const double circX = fa ? sx + 5 : sx - 5.5;
      out.Poly(kStyleThin, {coneX, sy - h * 0.25, coneX + 6.5, sy - h / 2, coneX + 6.5, sy + h / 2, coneX,
                            sy + h * 0.25, coneX, sy - h * 0.25});
      out.Circle(kStyleThin, circX, sy, h / 2);
      out.Circle(kStyleThin, circX, sy, h * 0.25);
      out.Line(kStyleCenter, coneX - 1, sy, coneX + 7.5, sy);
      out.Line(kStyleCenter, circX - h / 2 - 1, sy, circX + h / 2 + 1, sy);
      out.Line(kStyleCenter, circX, sy - h / 2 - 1, circX, sy + h / 2 + 1);
    }
    out.Text(fr.r, res.paperH - 2.2, 1.8, 0, 2, 0, false, 0, T(req, "app"));
  }

  // ---- Notlar ve genel tolerans tablosu (antetin solu)
  {
    const double nx0 = fr.l + 3, nx1 = tx0 - 4;
    if (nx1 - nx0 > 50) {
      double y = ty0 + 3.5;
      std::string notes = T(req, "notes");
      if (!extraNote.empty()) notes = notes.empty() ? extraNote : notes + "|" + extraNote;
      const std::string title = T(req, "L_notes");
      if (!notes.empty()) {
        if (!title.empty()) {
          out.Text(nx0, y + 0.5, 3.2, 0, 0, 0, true, 0, title);
          y += 5.2;
        }
        size_t start = 0;
        int k = 1;
        while (start <= notes.size()) {
          size_t e = notes.find('|', start);
          if (e == std::string::npos) e = notes.size();
          const std::string line = notes.substr(start, e - start);
          if (!line.empty() && y < fr.b - (req.assembly ? 2 : 14)) {
            out.Text(nx0, y, 2.6, 0, 0, 0, false, nx1 - nx0, std::to_string(k++) + ". " + line);
            y += 4.2;
          }
          start = e + 1;
        }
      }
      // Değişiklik tablosu: notların sağında (dar kâğıtta antetteki revizyon yeter)
      const std::string rl = T(req, "L_revdesc");
      if (!rl.empty() && nx1 - nx0 > 190 && !req.bomOnly) {
        const double cw[4] = {12, 50, 22, 26};
        double x0 = nx1 - 110;
        const std::string rows[2][4] = {{T(req, "L_rev"), rl, T(req, "L_date"), T(req, "L_drawn")},
                                        {T(req, "rev"), T(req, "revdesc"), T(req, "date"), T(req, "drawn")}};
        for (int r = 0; r < 4; ++r) {
          double x = x0;
          for (int c = 0; c < 4; ++c) {
            out.Rect(kStyleThin, x, ty0 + 5 * r, x + cw[c], ty0 + 5 * (r + 1));
            if (r < 2) out.Text(x + 1.2, ty0 + 5 * r + 3.6, 2.2, 0, 0, 0, r == 0, cw[c] - 2, rows[r][c]);
            x += cw[c];
          }
        }
        out.Rect(kStyleThick, x0, ty0, nx1, ty0 + 20);
      }
      // ISO 2768-1 tablosu
      const std::string tc = T(req, "tolclass");
      if (!req.assembly && !req.bomOnly && !tc.empty()) {
        const std::string rng[8] = {Num(0.5, dec) + "-3", "3-6", "6-30", "30-120", "120-400", "400-1000", "1000-2000", "2000-4000"};
        static const double tf[8] = {0.05, 0.05, 0.1, 0.15, 0.2, 0.3, 0.5, -1};
        static const double tm[8] = {0.1, 0.1, 0.2, 0.3, 0.5, 0.8, 1.2, 2};
        static const double tcc[8] = {0.2, 0.3, 0.5, 0.8, 1.2, 2, 3, 4};
        static const double tv[8] = {-1, 0.5, 1, 1.5, 2.5, 4, 6, 8};
        const double* tab = tc == "f" ? tf : tc == "c" ? tcc : tc == "v" ? tv : tm;
        const double tw = std::min(nx1 - nx0, 140.0);
        const int nCol = tw < 110 ? 5 : 8;
        const double c0 = 20, cw = (tw - c0) / nCol, rr = 5.0, r0 = fr.b - 2 * rr - 1;
        out.Rect(kStyleThin, nx0, r0, nx0 + tw, r0 + 2 * rr);
        out.Line(kStyleThin, nx0, r0 + rr, nx0 + tw, r0 + rr);
        out.Text(nx0 + 1, r0 + rr - 1.2, 2.2, 0, 0, 0, true, c0 - 2, "ISO 2768-" + tc);
        out.Text(nx0 + 1, r0 + 2 * rr - 1.2, 2.2, 0, 0, 0, false, c0 - 2, "±");
        for (int i = 0; i < nCol; ++i) {
          const double x = nx0 + c0 + i * cw;
          out.Line(kStyleThin, x, r0, x, r0 + 2 * rr);
          out.Text(x + cw / 2, r0 + rr - 1.2, 2.0, 0, 1, 0, false, cw - 0.6, rng[i]);
          out.Text(x + cw / 2, r0 + 2 * rr - 1.2, 2.4, 0, 1, 0, false, cw - 0.6,
                   tab[i] < 0 ? "-" : Num(tab[i], dec));
        }
        // Genel yüzey pürüzlülüğü sembolü (ISO 1302): talaşlı, Ra
        const std::string surf = T(req, "surface");
        if (!surf.empty() && nx0 + tw + 30 < nx1) {
          const double sx = nx0 + tw + 6, sy = r0 + 2 * rr;
          out.Poly(kStyleThin, {sx, sy - 4, sx + 2.3, sy, sx + 7, sy - 8.2, sx + 15, sy - 8.2});
          out.Line(kStyleThin, sx, sy - 4, sx + 4.6, sy - 4);
          out.Text(sx + 7.5, sy - 8.8, 2.5, 0, 0, 0, false, 0, surf);
        }
      }
    }
  }

  // ---- Parça listesi (ISO 7573): antetin üstünde, başlık altta, numaralar yukarı
  const double bomCols[6] = {12, 12, 66, 30, 38, 22};
  const char* bomKeys[6] = {"B_pos", "B_qty", "B_name", "B_mat", "B_size", "B_mass"};
  auto drawBomRow = [&](double x, double y, const std::vector<std::string>& cells, bool header) {
    double cx = x;
    for (int c = 0; c < 6; ++c) {
      out.Rect(kStyleThin, cx, y, cx + bomCols[c], y + kBomRow);
      const std::string v = c < static_cast<int>(cells.size()) ? cells[static_cast<size_t>(c)] : "";
      const bool center = c < 2 || c == 5;
      out.Text(center ? cx + bomCols[c] / 2 : cx + 1.2, y + kBomRow - 1.8, header ? 2.2 : 2.5, 0,
               center ? 1 : 0, 0, header, bomCols[c] - 2, v);
      cx += bomCols[c];
    }
  };
  std::vector<std::string> bomHead;
  for (const char* k : bomKeys) bomHead.push_back(T(req, k));
  if (bomOnSheet) {
    double y = ty0 - kBomRow;
    drawBomRow(tx0, y, bomHead, true);
    for (int i = 0; i < nBom; ++i) {
      y -= kBomRow;
      drawBomRow(tx0, y, req.bom[static_cast<size_t>(i)], false);
    }
    out.Rect(kStyleThick, tx0, y, fr.r, ty0);
  }
  if (req.bomOnly) {
    const double top = fr.t + 9;
    const int perBlock = std::max(1, static_cast<int>((ty0 - 8 - top) / kBomRow) - 1);
    const std::string title = T(req, "L_bomtitle");
    if (!title.empty()) out.Text(fr.l + 6, top - 1.5, 4, 0, 0, 0, true, 0, title);
    int i = 0;
    double x = fr.l + 6;
    while (i < nBom && x + kTitleW <= fr.r - 2) {
      double y = top + 2;
      drawBomRow(x, y, bomHead, true);
      const double y0 = y;
      for (int k = 0; k < perBlock && i < nBom; ++k, ++i) {
        y += kBomRow;
        drawBomRow(x, y, req.bom[static_cast<size_t>(i)], false);
      }
      out.Rect(kStyleThick, x, y0, x + kTitleW, y + kBomRow);
      x += kTitleW + 8;
    }
    if (i < nBom) {
      // A0'a da sığmayan (750+ satır) liste: eksik kalanı açıkça yaz
      out.Text(fr.l + 6, ty0 - 3, 3.5, 0, 0, 0, true, 0,
               "... +" + std::to_string(nBom - i) + " (" + T(req, "B_pos") + " " + req.bom[static_cast<size_t>(i)][0] + "...)");
    }
    return true;
  }

  // ---- Görünüşler
  {
    Placed pl[kViewCount + 1];
    bool on[kViewCount];
    for (int vi = 0; vi < kViewCount; ++vi) {
      pl[vi] = lay.pl[vi];
      on[vi] = lay.on[vi] && views[vi].used;
    }
    auto viewEdge = [&](int vi, int side) -> double {  // kâğıt koordinatı
      const Placed& p = pl[vi];
      switch (side) {
        case kSideTop: return p.Y(views[vi].y1);
        case kSideBottom: return p.Y(views[vi].y0);
        case kSideLeft: return p.X(views[vi].x0);
        default: return p.X(views[vi].x1);
      }
    };

    // ---- Ayrıntı görünüşleri: ana ölçekte okunmayan küçük pah, radyüs ve kanallar büyütülür
    struct Detail {
      int view;
      double cx, cy, r;  // görünüş koordinatı
      double s, px, py;  // ayrıntı ölçeği ve kâğıttaki merkezi
      char letter;
    };
    std::vector<Detail> details;
    char nextLetter = secView >= 0 ? 'B' : 'A';
    if (req.dims && !req.assembly && T(req, "details", "1") != "0") {
      const double rp = paper == 0 ? 16.0 : 20.0;  // kâğıtta ayrıntı yarıçapı
      for (int turn = 0; turn < 2; ++turn) {
        double bestScore = 1.99;
        Detail bd{};
        for (const Callout& c : callouts) {
          if (c.detail || c.size <= 0 || c.size * scale >= 3.0 || !on[c.view]) continue;
          double ds = 0;
          for (int k = kScaleCount - 1; k >= 0 && ds == 0; --k)
            if (kScales[k] >= 1.99 * scale && c.size * kScales[k] >= 4.5) ds = kScales[k];
          if (ds == 0) ds = kScales[0] > 1.99 * scale ? kScales[0] : 0;
          if (ds == 0) continue;
          const double rm = rp / ds;
          double score = 0;
          for (const Callout& o : callouts)
            if (!o.detail && o.view == c.view && o.size > 0 && o.size * scale < 3.0 && std::hypot(o.ax - c.ax, o.ay - c.ay) < 0.8 * rm)
              score += o.groove ? 2 : 1;
          if (score > bestScore) {
            bestScore = score;
            bd = {c.view, c.ax, c.ay, rm, ds, 0, 0, nextLetter};
          }
        }
        if (bestScore < 2) break;
        double tw = 0, th = 0;
        std::vector<Callout*> in;
        for (Callout& o : callouts)
          if (!o.detail && o.view == bd.view && o.size > 0 && o.size * scale < 3.0 && std::hypot(o.ax - bd.cx, o.ay - bd.cy) < 0.8 * bd.r) {
            in.push_back(&o);
            for (const auto& l : o.lines) tw = std::max(tw, lineW(l));
            th += kLineH * static_cast<double>(o.lines.size()) + 3;
          }
        const double w = 2 * rp + tw + 18, h = std::max(2 * rp, th) + 14;
        Area best{0, 0, 0, 0};
        auto fits = [&](const Area& f) { return f.W() >= w && f.H() >= h ? 1e5 - f.W() * f.H() : 0.0; };
        if (freeRect(lay.area, lay.obst, fits, best) <= 0) {
          // İzometriği küçültüp yer aç
          if (!on[kIso] || details.size() > 0) break;
          std::vector<Area> obst = lay.obst;
          obst.erase(std::remove_if(obst.begin(), obst.end(), [&](const Area& o) { return o.l == lay.box[kIso].l && o.t == lay.box[kIso].t; }), obst.end());
          if (freeRect(lay.area, obst, fits, best) <= 0) break;
          const Area keep{best.l, best.t, best.l + w, best.t + h};
          std::vector<Area> with = obst;
          with.push_back(keep);
          Area ib{0, 0, 0, 0};
          const double f = freeRect(lay.area, with, [&](const Area& q) {
            return std::min((q.W() - 8) / std::max(views[kIso].W(), 1e-9), (q.H() - 14) / std::max(views[kIso].H(), 1e-9));
          }, ib);
          const double st = f > 0 ? std::min(scale, stdScale(f)) : 0;
          if (st < 0.19 * scale) break;
          pl[kIso].s = st;
          pl[kIso].cx = 0.5 * (ib.l + ib.r);
          pl[kIso].cy = 0.5 * (ib.t + ib.b);
          const double hw = 0.5 * st * views[kIso].W(), hh = 0.5 * st * views[kIso].H();
          obst.push_back({pl[kIso].cx - hw - 4, pl[kIso].cy - hh - 4, pl[kIso].cx + hw + 4, pl[kIso].cy + hh + 10});
          lay.obst.swap(obst);
          best = keep;
        }
        const double ox = best.l + std::min(0.5 * (best.W() - w), 12.0), oy = best.t + std::min(0.5 * (best.H() - h), 12.0);
        bd.px = ox + rp + 4;
        bd.py = oy + 10 + 0.5 * (h - 14);
        lay.obst.push_back({ox, oy, ox + w, oy + h});
        details.push_back(bd);
        for (Callout* o : in) o->detail = static_cast<int>(details.size());
        ++nextLetter;
      }
    }

    if (on[kIso] && !req.assembly && std::fabs(pl[kIso].s - scale) > 1e-9)
      out.Text(pl[kIso].cx, pl[kIso].Y(views[kIso].y0) + 8, 3.5, 0, 1, 0, false, 0, "(" + ScaleText(pl[kIso].s) + ")");

    // ---- Kesit taraması (45°); görünüş ve onun ayrıntıları için
    auto clipLine = [](double cx, double cy, double r, double& ax, double& ay, double& bx, double& by) {
      const double dx = bx - ax, dy = by - ay, fx = ax - cx, fy = ay - cy;
      const double a = dx * dx + dy * dy, b = 2 * (fx * dx + fy * dy), c = fx * fx + fy * fy - r * r;
      const double disc = b * b - 4 * a * c;
      if (a < 1e-18 || disc <= 0) return false;
      const double q = std::sqrt(disc), t0 = std::max(0.0, (-b - q) / (2 * a)), t1 = std::min(1.0, (-b + q) / (2 * a));
      if (t1 - t0 < 1e-9) return false;
      bx = ax + dx * t1;
      by = ay + dy * t1;
      ax += dx * t0;
      ay += dy * t0;
      return true;
    };
    auto hatch = [&](const Placed& p, double clipR) {
      for (size_t fi = 0; fi < hatchFaceStart.size(); ++fi) {
        const size_t s0 = hatchFaceStart[fi];
        const size_t s1 = fi + 1 < hatchFaceStart.size() ? hatchFaceStart[fi + 1] : hatchSegs.size();
        const double c = std::cos(kPi / 4), s = std::sin(kPi / 4);
        std::vector<Seg> rs;
        double ymn = 1e300, ymx = -1e300, area2 = 0;
        for (size_t k = s0; k < s1; ++k) {
          const Seg& g = hatchSegs[k];
          const double ax = p.X(g.x1), ay = p.Y(g.y1), bx = p.X(g.x2), by = p.Y(g.y2);
          Seg r{ax * c + ay * s, -ax * s + ay * c, bx * c + by * s, -bx * s + by * c};
          ymn = std::min({ymn, r.y1, r.y2});
          ymx = std::max({ymx, r.y1, r.y2});
          area2 += ax * by - bx * ay;
          rs.push_back(r);
        }
        // Tarama aralığı alanla büyür: büyük kesitte sık tarama resmi karartır
        const double sp = std::max(1.6, std::min(3.5, 0.045 * (ymx - ymn)));
        for (double yy = std::ceil(ymn / sp) * sp; yy < ymx; yy += sp) {
          std::vector<double> xs;
          for (const Seg& r : rs) {
            const double lo = std::min(r.y1, r.y2), hi = std::max(r.y1, r.y2);
            if (yy < lo || yy >= hi || hi - lo < 1e-12) continue;
            xs.push_back(r.x1 + (yy - r.y1) * (r.x2 - r.x1) / (r.y2 - r.y1));
          }
          std::sort(xs.begin(), xs.end());
          for (size_t k = 0; k + 1 < xs.size(); k += 2) {
            double ax = xs[k] * c - yy * s, ay = xs[k] * s + yy * c;
            double bx = xs[k + 1] * c - yy * s, by = xs[k + 1] * s + yy * c;
            if (clipR > 0 && !clipLine(p.cx, p.cy, clipR, ax, ay, bx, by)) continue;
            out.Line(kStyleThin, ax, ay, bx, by);
          }
        }
      }
    };
    if (secView >= 0 && on[secView]) hatch(pl[secView], 0);

    // ---- Görünüş çizgileri
    for (int vi = 0; vi < kViewCount; ++vi) {
      if (!on[vi]) continue;
      const Placed& p = pl[vi];
      for (int k = 0; k < 2; ++k) {
        for (const Poly2& poly : k == 0 ? views[vi].vis : views[vi].hid) {
          std::vector<double> xy(poly.xy.size());
          for (size_t i = 0; i + 1 < poly.xy.size(); i += 2) {
            xy[i] = p.X(poly.xy[i]);
            xy[i + 1] = p.Y(poly.xy[i + 1]);
          }
          out.Poly(k == 0 ? kStyleVisible : kStyleHidden, xy);
        }
      }
    }

    // ---- Diş gösterimi (ISO 6410): ağızdan bakışta 3/4 ince daire, kesitte ince çizgi
    for (const PcdCircle& c : threadArcs) {
      if (!on[c.view]) continue;
      const Placed& p = pl[c.view];
      std::vector<double> xy;
      for (int i = 0; i <= 36; ++i) {
        const double a = kPi * (0.5 + 0.03 + (1.5 - 0.06) * i / 36.0);
        xy.push_back(p.X(c.cx) + p.s * c.r * std::cos(a));
        xy.push_back(p.Y(c.cy) - p.s * c.r * std::sin(a));
      }
      out.Poly(kStyleThin, xy);
    }
    for (const AxisLn& t : threadLines) {
      if (!on[t.view]) continue;
      const Placed& p = pl[t.view];
      out.Line(kStyleThin, p.X(t.x1), p.Y(t.y1), p.X(t.x2), p.Y(t.y2));
    }

    // ---- Merkez işaretleri ve eksenler (çizgiler merkezde kesişir)
    auto centreLine = [&](double x0, double y0, double x1, double y1) {
      const double l = std::hypot(x1 - x0, y1 - y0);
      if (l < 1e-6) return;
      if (l < 16) {
        out.Line(kStyleThin, x0, y0, x1, y1);
        return;
      }
      // Uzun çizgi ortalı: iki uçta da uzun parça kalsın
      const double mx = 0.5 * (x0 + x1), my = 0.5 * (y0 + y1), ux = (x1 - x0) / l, uy = (y1 - y0) / l;
      const double unit = 16.0, half = 0.5 * l;
      const int n = static_cast<int>(std::ceil((half - 6) / unit));
      std::vector<std::pair<double, double>> dash = {{-6, 6}};
      for (int i = 1; i <= n; ++i) {
        const double a = 6 + (i - 1) * unit;
        for (int sg : {-1, 1}) {
          dash.push_back({sg * (a + 1.5), sg * (a + 2.5)});
          dash.push_back({sg * (a + 4.0), sg * (a + 16.0)});
        }
      }
      for (const auto& d : dash) {
        const double a = std::max(-half, std::min(half, d.first)), b = std::max(-half, std::min(half, d.second));
        if (std::fabs(b - a) < 0.3) continue;
        out.Line(kStyleThin, mx + ux * a, my + uy * a, mx + ux * b, my + uy * b);
      }
    };
    for (const CMark& m : marks) {
      if (!on[m.view]) continue;
      const Placed& p = pl[m.view];
      const double cx = p.X(m.cx), cy = p.Y(m.cy), r = scale * m.r;
      const double e = r + std::min(3.0, std::max(1.2, r * 0.35));
      centreLine(cx - e, cy, cx + e, cy);
      centreLine(cx, cy - e, cx, cy + e);
    }
    for (const AxisLn& a : axlines) {
      if (!on[a.view]) continue;
      const Placed& p = pl[a.view];
      double x1 = p.X(a.x1), y1 = p.Y(a.y1), x2 = p.X(a.x2), y2 = p.Y(a.y2);
      const double l = std::hypot(x2 - x1, y2 - y1);
      if (l < 1e-6) continue;
      const double ux = (x2 - x1) / l, uy = (y2 - y1) / l;
      centreLine(x1 - ux * 2.5, y1 - uy * 2.5, x2 + ux * 2.5, y2 + uy * 2.5);
    }
    for (const PcdCircle& c : pcds) {
      if (on[c.view]) out.Circle(kStyleCenter, pl[c.view].X(c.cx), pl[c.view].Y(c.cy), pl[c.view].s * c.r);
    }

    // ---- Kesit düzlemi izi ve etiketi
    if (cutTrace && on[traceView] && on[secView]) {
      const Placed& p = pl[traceView];
      const double c = amap[traceView][secAxis].sign * secV;
      double ax, ay, bx, by;
      if (traceVertical) {
        ax = bx = p.X(c);
        ay = viewEdge(traceView, kSideTop) - 7;
        by = viewEdge(traceView, kSideBottom) + 7;
      } else {
        ay = by = p.Y(c);
        ax = viewEdge(traceView, kSideLeft) - 7;
        bx = viewEdge(traceView, kSideRight) + 7;
      }
      const gp_XYZ look = views[secView].dir.Reversed();
      double dx = look.Dot(views[traceView].xdir), dy = -look.Dot(views[traceView].ydir);
      out.Line(kStyleCut, ax, ay, bx, by);
      const double l = std::hypot(bx - ax, by - ay);
      const double ux = (bx - ax) / l, uy = (by - ay) / l;
      out.Line(kStyleThick, ax, ay, ax + ux * 5, ay + uy * 5);
      out.Line(kStyleThick, bx - ux * 5, by - uy * 5, bx, by);
      for (int e = 0; e < 2; ++e) {
        const double sg = e == 0 ? 1 : -1;
        const double px = (e == 0 ? ax : bx) + sg * ux * 1.5, py = (e == 0 ? ay : by) + sg * uy * 1.5;
        out.Line(kStyleThin, px, py, px + dx * 5, py + dy * 5);
        out.Arrow(px + dx * 8.5, py + dy * 8.5, dx, dy, 3.5);
        // Harf: okun arkasında, izin dış ucunda
        out.Text(px - dx * 4 - sg * ux * (traceVertical ? 0 : 1), py - dy * 4 - sg * uy * 1, 5, 0, 1, 1, true, 0, "A");
      }
      out.Text(pl[secView].cx, viewEdge(secView, kSideTop) - (mg[secView].t - 6.5), 5, 0, 1, 0, true, 0, "A-A");
    }

    // ---- Doğrusal ölçüler
    auto tag = [&](const std::string& key, const std::string& text, double x, double y, double w, double h) {
      if (key.empty()) return;
      res.keys.push_back(key);
      res.keyTexts.push_back(text);
      res.keyRects.insert(res.keyRects.end(), {static_cast<float>(x), static_cast<float>(y), static_cast<float>(x + w), static_cast<float>(y + h)});
    };
    for (int vi = 0; vi < kViewCount; ++vi) {
      if (!on[vi]) continue;
      for (int side = 0; side < 4; ++side) {
        const bool horiz = side == kSideTop || side == kSideBottom;
        const double dirOut = (side == kSideTop || side == kSideLeft) ? -1 : 1;
        const Placed& p = pl[vi];
        const double edge = viewEdge(vi, side);
        for (const LinDim& d : lins) {
          if (d.view != vi || d.side != side || d.skip) continue;
          const double off = edge + dirOut * (sr[vi][side].first + d.row * kDimStep);
          // u: ölçü boyunca, v: dik doğrultu
          auto U = [&](double q) { return horiz ? p.X(q) : p.Y(q); };
          auto V = [&](double q) { return horiz ? p.Y(q) : p.X(q); };
          auto line = [&](double u0, double v0, double u1, double v1) {
            if (horiz) out.Line(kStyleThin, u0, v0, u1, v1);
            else out.Line(kStyleThin, v0, u0, v1, u1);
          };
          auto arrow = [&](double u, double du) {
            if (horiz) out.Arrow(u, off, du, 0);
            else out.Arrow(off, u, 0, du);
          };
          double ua = U(d.a), ub = U(d.b), ea = std::isnan(d.ea) ? edge : V(d.ea), eb = std::isnan(d.eb) ? edge : V(d.eb);
          if (ua > ub) {
            std::swap(ua, ub);
            std::swap(ea, eb);
          }
          line(ua, ea + dirOut * 1.0, ua, off + dirOut * 1.5);
          line(ub, eb + dirOut * 1.0, ub, off + dirOut * 1.5);
          const double tw = TextW(d.text, kDimText);
          double uc = 0.5 * (ua + ub);
          if (ub - ua > 7.5) {
            line(ua, off, ub, off);
            arrow(ua, -1);
            arrow(ub, 1);
          } else {
            // Oklar dışarıdan; yazı sığmıyorsa kuyruğun üstünde
            arrow(ua, 1);
            arrow(ub, -1);
          }
          // Dikey eksende kâğıt y'si aşağı artar: paketlemede +1 = görünüşte yukarı
          const int o = d.outside * (horiz ? 1 : -1);
          if (o == 0) {
            if (ub - ua <= 7.5) line(ua - 4.5, off, ub + 4.5, off);
            // Dış satırların uzatma çizgileri yazının içinden geçmesin
            std::vector<double> avoid;
            for (const LinDim& q : lins)
              if (&q != &d && !q.skip && q.view == vi && q.side == side && q.row > d.row)
                for (double w : {q.a, q.b}) avoid.push_back(U(w));
            const double hw = 0.5 * tw + 1.0, lo = ua + hw + 0.4, hi = ub - hw - 0.4;
            double bestShift = 1e9, bu = uc;
            for (double step = 0; step <= std::max(0.0, hi - lo); step += 0.5) {
              for (double sg : {1.0, -1.0}) {
                const double u = uc + sg * step;
                if (step > 0 && (u < lo || u > hi)) continue;
                bool hit = false;
                for (double w : avoid) hit = hit || std::fabs(w - u) < hw;
                if (!hit && step < bestShift) {
                  bestShift = step;
                  bu = u;
                }
              }
              if (bestShift < 1e8) break;
            }
            uc = bu;
          } else {
            line(ua - (o < 0 ? 5 + tw : 4.5), off, ub + (o > 0 ? 5 + tw : 4.5), off);
            uc = o > 0 ? ub + 4.2 + 0.5 * tw : ua - 4.2 - 0.5 * tw;
          }
          if (horiz) {
            out.Text(uc, off - 0.9, kDimText, 0, 1, 0, false, 0, d.text);
            tag(d.key, d.text, uc - 0.5 * tw, off - 0.9 - kDimText, tw, kDimText);
          } else {
            out.Text(off - 0.9, uc, kDimText, 90, 1, 0, false, 0, d.text);
            tag(d.key, d.text, off - 0.9 - kDimText, uc - 0.5 * tw, kDimText, tw);
          }
        }
      }
    }

    // ---- Çap ölçüleri (mil kademeleri) ön görünüşün içinden; yazı eksen çizgisine binmez
    for (const InDim& d : indims) {
      if (!on[d.view]) continue;
      const Placed& p = pl[d.view];
      const double tw = TextW(d.text, kDimText);
      const double c = d.vertical ? p.X(d.pos) : p.Y(d.pos);
      double u0 = d.vertical ? p.Y(d.a) : p.X(d.a), u1 = d.vertical ? p.Y(d.b) : p.X(d.b);
      if (u0 > u1) std::swap(u0, u1);
      const double width = scale * (d.span1 - d.span0);
      const bool inside = req.hidden == false && 0.5 * (u1 - u0) > tw + 3.5 && width > 6;
      auto line = [&](double a, double b) {
        if (d.vertical) out.Line(kStyleThin, c, a, c, b);
        else out.Line(kStyleThin, a, c, b, c);
      };
      auto arrow = [&](double u, double du) {
        if (d.vertical) out.Arrow(c, u, 0, du);
        else out.Arrow(u, c, du, 0);
      };
      double ut;
      if (inside) {
        line(u0, u1);
        arrow(u0, -1);
        arrow(u1, 1);
        ut = 0.5 * (u0 + 0.5 * (u0 + u1)) + 0.5;
      } else {
        // Yazı parçanın altında, ölçü çizgisinin uzantısında
        const bool small = u1 - u0 < 7.5;
        line(small ? u0 - 5 : u0, u1 + 2.5 + tw);
        arrow(u0, small ? 1 : -1);
        arrow(u1, small ? -1 : 1);
        ut = u1 + 1.8 + 0.5 * tw + (small ? 2.0 : 0);
      }
      if (d.vertical) {
        out.Text(c - 0.9, ut, kDimText, 90, 1, 0, false, 0, d.text);
        tag(d.key, d.text, c - 0.9 - kDimText, ut - 0.5 * tw, kDimText, tw);
      } else {
        out.Text(ut, c - 0.9, kDimText, 0, 1, 0, false, 0, d.text);
        tag(d.key, d.text, ut - 0.5 * tw, c - 0.9 - kDimText, tw, kDimText);
      }
    }

    // ---- Açıklamalar (delik, çap, yarıçap, pah): görünüşün yanında sütun, ayrıntıda sağda
    auto drawFrame = [&](double x, double y, const std::string& l) {  // y: çerçevenin üstü, 6 mm yüksek
      const double h = 6;
      size_t p = l.find(';');
      const std::string sym = l.substr(1, p - 1);
      double cx = x + 7;
      out.Rect(kStyleThin, x, y, cx, y + h);
      if (sym == "pos") {
        out.Circle(kStyleThin, x + 3.5, y + 3, 1.3);
        out.Line(kStyleThin, x + 1.2, y + 3, x + 5.8, y + 3);
        out.Line(kStyleThin, x + 3.5, y + 0.7, x + 3.5, y + 5.3);
      } else if (sym == "perp") {
        out.Line(kStyleThin, x + 1.4, y + 4.8, x + 5.6, y + 4.8);
        out.Line(kStyleThin, x + 3.5, y + 4.8, x + 3.5, y + 1.2);
      } else {
        out.Poly(kStyleThin, {x + 1.2, y + 4.5, x + 2.6, y + 1.5, x + 5.8, y + 1.5, x + 4.4, y + 4.5, x + 1.2, y + 4.5});
      }
      while (p != std::string::npos) {
        const size_t e = l.find(';', p + 1);
        const std::string v = l.substr(p + 1, (e == std::string::npos ? l.size() : e) - p - 1);
        const double w = TextW(v, 3.0) + 2.6;
        out.Rect(kStyleThin, cx, y, cx + w, y + h);
        out.Text(cx + 0.5 * w, y + 4.5, 3.0, 0, 1, 0, false, 0, v);
        cx += w;
        p = e;
      }
    };
    auto column = [&](std::vector<const Callout*> cs, const Placed& p, double x0, double dirX, double yTop, double yMid) {
      std::sort(cs.begin(), cs.end(), [&](const Callout* a, const Callout* b) { return p.Y(a->ay) < p.Y(b->ay); });
      double total = 0;
      for (const Callout* c : cs) {
        total += 2.5;
        for (const auto& l : c->lines) total += lineH(l);
      }
      // Delik ve çap okları eğik çıkar: merkez çizgisiyle çakışmaz
      auto liftOf = [&](const Callout* c) { return c->r > 0 ? std::min(14.0, 5.0 + 0.71 * p.s * c->r) : 0.0; };
      double nextY = std::max(yTop, std::min(yMid - total / 2, p.Y(cs.front()->ay) - 6 - liftOf(cs.front())));
      for (const Callout* c : cs) {
        double ax = p.X(c->ax), ay = p.Y(c->ay);
        const double lift = liftOf(c);
        double ty = std::max(nextY + kLineH, ay - lift);
        double w = 0;
        for (const auto& l : c->lines) w = std::max(w, lineW(l));
        // Dirsek: ok 45° ile yazı hizasına, oradan yatay
        const double dyc = std::fabs(ty - ay);
        double ex = x0;
        if (dyc > 0.5 && std::fabs(x0 - ax) > dyc + 1) ex = ax + dirX * dyc;
        if (c->r > 0) {
          const double rr = p.s * c->r;
          double dx = ex - ax, dy = ty - ay, dl = std::hypot(dx, dy);
          if (dl <= rr + 4.5) {  // dirsek çemberin içinde kalır: doğrudan
            ex = x0;
            dx = ex - ax;
            dl = std::hypot(dx, dy);
          }
          if (dl > rr + 1e-6) {
            ax += dx / dl * rr;
            ay += dy / dl * rr;
          }
        }
        double y = ty;
        const double xt = dirX > 0 ? x0 + 1.5 : x0 - 1.5 - w;
        for (size_t k = 0; k < c->lines.size(); ++k) {
          const std::string& l = c->lines[k];
          if (!l.empty() && l[0] == '\x02') {
            drawFrame(xt, y - 3.6, l);
            y += lineH(l);
            continue;
          }
          out.Text(xt, y - 1, kDimText, 0, 0, 0, false, 0, l);
          if (k == 0) tag(c->key, l, xt, y - 1 - kDimText, lineW(l), kDimText);
          y += kLineH;
        }
        out.Poly(kStyleThin, {x0 + dirX * (w + 2.5), ty, ex, ty, ax, ay});
        out.Arrow(ax, ay, ax - ex, ay - ty);
        nextY = y - kLineH + 2.5;
      }
    };
    for (int vi = 0; vi < kViewCount; ++vi) {
      if (!on[vi]) continue;
      for (int sd = 0; sd < 2; ++sd) {
        std::vector<const Callout*> cs;
        for (const Callout& c : callouts)
          if (c.view == vi && c.side == sd && !c.detail) cs.push_back(&c);
        if (cs.empty()) continue;
        const SideRows& r = sr[vi][sd == 0 ? kSideRight : kSideLeft];
        const double off = r.rows > 0 ? r.first + (r.rows - 1) * kDimStep + 6 : (r.first > kDimFirst ? r.first : 8);
        column(cs, pl[vi], sd == 0 ? viewEdge(vi, kSideRight) + off : viewEdge(vi, kSideLeft) - off, sd == 0 ? 1 : -1,
               viewEdge(vi, kSideTop) - mg[vi].t + (vi == secView ? 9 : 0) + 1, pl[vi].cy);
      }
    }

    // ---- Ayrıntı görünüşleri
    for (size_t di = 0; di < details.size(); ++di) {
      const Detail& d = details[di];
      const Placed& p0 = pl[d.view];
      Placed p;
      p.s = d.s;
      p.cx = d.px;
      p.cy = d.py;
      p.mx = d.cx;
      p.my = d.cy;
      const double rp = d.r * d.s, r0 = std::max(2.5, d.r * scale);
      const std::string L(1, d.letter);
      const double mx = p0.X(d.cx), my = p0.Y(d.cy);
      out.Circle(kStyleThin, mx, my, r0);
      out.Line(kStyleThin, mx - 0.707 * r0, my - 0.707 * r0, mx - 0.707 * r0 - 3, my - 0.707 * r0 - 3);
      out.Text(mx - 0.707 * r0 - 5.2, my - 0.707 * r0 - 3, 5, 0, 1, 0, true, 0, L);
      out.Circle(kStyleThin, d.px, d.py, rp);
      out.Text(d.px, d.py - rp - 3, 5, 0, 1, 0, true, 0, L + " (" + ScaleText(d.s) + ")");
      if (d.view == secView) hatch(p, rp);
      for (const Poly2& poly : views[d.view].vis) {
        std::vector<double> run;
        for (size_t i = 0; i + 3 < poly.xy.size(); i += 2) {
          double ax = p.X(poly.xy[i]), ay = p.Y(poly.xy[i + 1]), bx = p.X(poly.xy[i + 2]), by = p.Y(poly.xy[i + 3]);
          if (!clipLine(d.px, d.py, rp, ax, ay, bx, by)) continue;
          if (run.size() >= 2 && std::hypot(run[run.size() - 2] - ax, run.back() - ay) < 1e-4) {
            run.push_back(bx);
            run.push_back(by);
          } else {
            out.Poly(kStyleVisible, run);
            run = {ax, ay, bx, by};
          }
        }
        out.Poly(kStyleVisible, run);
      }
      std::vector<const Callout*> cs;
      for (const Callout& c : callouts)
        if (c.detail == static_cast<int>(di) + 1) cs.push_back(&c);
      if (!cs.empty()) column(cs, p, d.px + rp + 7, 1, d.py - rp - 4, d.py);
    }

    // ---- Delik tablosu ve etiketleri
    if (!holeRows.empty() && tableView >= 0 && on[tableView]) {
      const Placed& p = pl[tableView];
      const double ox = p.X(views[tableView].x0), oy = p.Y(views[tableView].y0);
      // Başlangıç (0, 0): görünüşün sol alt köşesi
      out.Dot(ox, oy, 0.9);
      out.Line(kStyleThin, ox, oy, ox + 11, oy);
      out.Arrow(ox + 12, oy, 1, 0);
      out.Line(kStyleThin, ox, oy, ox, oy - 11);
      out.Arrow(ox, oy - 12, 0, -1);
      out.Text(ox + 13, oy + 3.6, 3, 0, 0, 0, true, 0, "X");
      out.Text(ox - 3.6, oy - 11, 3, 0, 0, 0, true, 0, "Y");
      for (const HoleRow& r : holeRows) {
        const double e = p.s * r.r * 0.75 + 0.6;
        out.Text(p.X(r.x) + e, p.Y(r.y) - e, 2.5, 0, 0, 0, true, 0, r.tag);
      }
      const int n = static_cast<int>(holeRows.size());
      out.Text(lay.table.l, lay.table.t - 2.5, 3.5, 0, 0, 0, true, 0, T(req, "L_holetable", "DELİK TABLOSU"));
      for (int c = 0; c < lay.tabCols; ++c) {
        const double x = lay.table.l + c * (tabW + 3);
        const double cw[4] = {kTabTag, kTabXY, kTabXY, tabW - kTabTag - 2 * kTabXY};
        auto row = [&](double y, const std::string v[4], bool head) {
          double cx = x;
          for (int k = 0; k < 4; ++k) {
            out.Rect(kStyleThin, cx, y, cx + cw[k], y + kTabRow);
            if (k == 1 || k == 2) out.Text(cx + cw[k] - 1.5, y + kTabRow - 1.3, 2.6, 0, 2, 0, head, 0, v[k]);
            else out.Text(cx + 1.3, y + kTabRow - 1.3, 2.6, 0, 0, 0, head, 0, v[k]);
            cx += cw[k];
          }
        };
        const std::string head[4] = {T(req, "B_pos", "Poz"), "X", "Y", T(req, "W_hole", "Delik")};
        row(lay.table.t, head, true);
        double y = lay.table.t + kTabRow;
        for (int k = c * lay.tabRows; k < std::min(n, (c + 1) * lay.tabRows); ++k, y += kTabRow) {
          const HoleRow& r = holeRows[static_cast<size_t>(k)];
          const std::string v[4] = {r.tag, Num(r.x - views[tableView].x0, dec), Num(r.y - views[tableView].y0, dec), r.desc};
          row(y, v, false);
          tag(r.key, r.desc, x + kTabTag + 2 * kTabXY, y, cw[3], kTabRow);
        }
        out.Rect(kStyleThick, x, lay.table.t, x + tabW, y);
      }
    }

    // ---- Referans (datum) üçgenleri ve düzlemsellik
    if (gdt) {
      auto datum = [&](double x, double y, double dx, double dy, const char* name) {
        out.Fill({x, y, x + dx * 3 - dy * 1.8, y + dy * 3 - dx * 1.8, x + dx * 3 + dy * 1.8, y + dy * 3 + dx * 1.8});
        out.Line(kStyleThin, x + dx * 3, y + dy * 3, x + dx * 6, y + dy * 6);
        const double cx = x + dx * 9, cy = y + dy * 9;
        out.Rect(kStyleThin, cx - 3, cy - 3, cx + 3, cy + 3);
        out.Text(cx, cy, 3.5, 0, 1, 1, false, 0, name);
      };
      const double fx = viewEdge(kFront, kSideLeft), fy = viewEdge(kFront, kSideBottom);
      const double fw = scale * views[kFront].W(), fh = scale * views[kFront].H();
      datum(fx + 0.75 * fw, fy, 0, 1, "B");
      datum(fx, fy - 0.25 * fh, -1, 0, "C");
      const std::string flat = std::string("\x02") + "flat;" + GeoTol(std::max(ext[0], std::max(ext[1], ext[2])), dec);
      if (on[kSide]) {
        // Arka yüz (F en küçük): birinci açıda yan görünüşün solunda
        const double x = viewEdge(kSide, fa ? kSideLeft : kSideRight), y = viewEdge(kSide, kSideBottom) - 0.3 * scale * views[kSide].H();
        datum(x, y, fa ? -1 : 1, 0, "A");
        const double y2 = viewEdge(kSide, kSideBottom) + 9, x2 = viewEdge(kSide, kSideLeft);
        drawFrame(x2 + 4, y2 - 3, flat);
        out.Line(kStyleThin, x2 + 4, y2, x - (fa ? 3 : -3), y2);
        out.Line(kStyleThin, x - (fa ? 3 : -3), y2, x, viewEdge(kSide, kSideBottom) - 3);
      } else if (on[kTop]) {
        const double y = viewEdge(kTop, fa ? kSideTop : kSideBottom), x = viewEdge(kTop, kSideLeft) + 0.75 * scale * views[kTop].W();
        datum(x, y, 0, fa ? -1 : 1, "A");
      }
    }

    // ---- Balonlar
    if (!balloons.empty() && on[kIso]) {
      const Placed& p = pl[kIso];
      std::vector<const Balloon*> left, right;
      std::vector<const Balloon*> all;
      for (const Balloon& b : balloons) all.push_back(&b);
      std::sort(all.begin(), all.end(), [&](const Balloon* a, const Balloon* b) { return p.X(a->ax) < p.X(b->ax); });
      for (size_t i = 0; i < all.size(); ++i) (i < (all.size() + 1) / 2 ? left : right).push_back(all[i]);
      const double r = 4.5;
      for (int sideK = 0; sideK < 2; ++sideK) {
        auto& col = sideK == 0 ? left : right;
        std::sort(col.begin(), col.end(), [&](const Balloon* a, const Balloon* b) { return p.Y(a->ay) < p.Y(b->ay); });
        const double x = sideK == 0 ? p.X(views[kIso].x0) - 14 : p.X(views[kIso].x1) + 14;
        const double span = (col.size() > 0 ? (col.size() - 1) : 0) * (2 * r + 2.5);
        double y = std::max(p.Y(views[kIso].y1), p.cy - span / 2);
        if (y + span > p.Y(views[kIso].y0)) y = p.cy - span / 2;
        for (const Balloon* b : col) {
          const double ax = p.X(b->ax), ay = p.Y(b->ay);
          const double dx = ax - x, dy = ay - y, l = std::hypot(dx, dy);
          out.Circle(kStyleThin, x, y, r);
          if (l > r) out.Line(kStyleThin, x + dx / l * r, y + dy / l * r, ax, ay);
          out.Dot(ax, ay, 0.6);
          out.Text(x, y, 3.5, 0, 1, 1, true, 0, std::to_string(b->item));
          y += 2 * r + 2.5;
        }
      }
    }
  }
  return true;
}

// =================================================================== parça stoğu

void AnalyzePartStock(const TopoDS_Shape& shape, PartStock& out) {
  out = PartStock();
  if (shape.IsNull()) return;
  try {
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, false, false);
    if (box.IsVoid()) return;
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    double e[3] = {x1 - x0, y1 - y0, z1 - z0};
    double s[3] = {e[0], e[1], e[2]};
    std::sort(s, s + 3, [](double a, double b) { return a > b; });
    for (int i = 0; i < 3; ++i) out.size[i] = s[i];
    bool solid = false;
    for (TopExp_Explorer ex(shape, TopAbs_SOLID); ex.More(); ex.Next()) solid = true;
    if (solid) {
      GProp_GProps gp;
      BRepGProp::VolumeProperties(shape, gp);
      out.volume = std::fabs(gp.Mass());
    }
    // Yuvarlak çubuk: eksen bir koordinat eksenine paralel en büyük dış silindir,
    // çapı diğer iki boyuta eşit
    const gp_XYZ ax[3] = {gp_XYZ(1, 0, 0), gp_XYZ(0, 1, 0), gp_XYZ(0, 0, 1)};
    double bestR = 0;
    int bestA = -1;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
      BRepAdaptor_Surface sf(TopoDS::Face(ex.Current()));
      if (sf.GetType() != GeomAbs_Cylinder) continue;
      const gp_Cylinder c = sf.Cylinder();
      const int a = AxisOf(c.Axis().Direction().XYZ(), ax);
      if (a < 0) continue;
      if (c.Radius() > bestR) {
        bestR = c.Radius();
        bestA = a;
      }
    }
    if (bestA >= 0) {
      const double d = 2 * bestR;
      const double o1 = e[(bestA + 1) % 3], o2 = e[(bestA + 2) % 3];
      if (std::fabs(o1 - d) < 0.01 * d + 0.01 && std::fabs(o2 - d) < 0.01 * d + 0.01) {
        out.roundDiameter = d;
        out.roundLength = e[bestA];
      }
    }
  } catch (const Standard_Failure&) {
  }
}

}  // namespace stepviewer
