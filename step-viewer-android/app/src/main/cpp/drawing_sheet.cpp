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
#include <gp_Ax2.hxx>
#include <gp_Ax3.hxx>
#include <gp_Trsf.hxx>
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

size_t Utf8Len(const std::string& s) {
  size_t n = 0;
  for (unsigned char c : s) {
    if ((c & 0xC0) != 0x80) ++n;
  }
  return n;
}

double TextW(const std::string& s, double h) { return static_cast<double>(Utf8Len(s)) * h * 0.64; }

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
    r_.strings.push_back(s);
    r_.ops.insert(r_.ops.end(),
                  {static_cast<float>(kOpText), static_cast<float>(x), static_cast<float>(y),
                   static_cast<float>(h), static_cast<float>(angle), static_cast<float>(ha),
                   static_cast<float>(va), bold ? 1.0f : 0.0f, static_cast<float>(maxW),
                   static_cast<float>(r_.strings.size() - 1)});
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
  std::snprintf(b, sizeof(b), std::fabs(v) < 1.0 ? "%.3f" : "%.2f", v);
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
  double v;
  double area;
};

struct Features {
  std::vector<Cyl> cyls;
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
          const int a = AxisOf(pl.Axis().Direction().XYZ(), ax);
          if (a < 0) continue;
          GProp_GProps gp;
          BRepGProp::SurfaceProperties(face, gp);
          f.levels[a].push_back({pl.Location().XYZ().Dot(ax[a]), gp.Mass()});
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
  int view;
  int side;
  double a, b;      // görünüş koordinatında, ölçülen eksen boyunca (a = taban)
  double ext = NAN; // b ucunun uzatma çizgisinin başladığı dik koordinat (NaN: görünüş kenarı)
  std::string text;
};

struct InDim {  // parça içinden geçen çap ölçüsü (mil)
  int view;
  bool vertical;
  double pos, a, b;
  std::string text;
};

struct Callout {
  int view;
  double ax, ay;   // görünüş koordinatında ok ucu (r > 0 ise çember merkezi)
  std::vector<std::string> lines;
  double r = 0;    // > 0: ok, merkezi (ax, ay) olan çembere yazı tarafından değer
  int side = 0;    // 0 sağ sütun, 1 sol sütun (yerleşimde belirlenir)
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
  double cutF = 0;
  int rotAxis = -1;  // dönel parçanın ekseni (R/U/F), yoksa -1

  if (!req.bomOnly) {
    const bool assembly = req.assembly;
    const bool hidden = req.hidden;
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

    // ---- Özellikler
    Features feat;
    if (!assembly) {
      CollectFeatures(work, ruf, feat);
    }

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
          if (a == 1) views[kSide].used = false;
          else views[kTop].used = false;
          rotAxis = a;
        }
      }
    }

    // ---- Kesit
    bool wantSection = false;
    if (!assembly && req.section != 0) {
      size_t hiddenCount = 0;
      for (const Poly2& p : views[kFront].hid) hiddenCount += p.xy.size() / 2;
      wantSection = req.section == 2 || (hidden && views[kFront].hid.size() >= 3 && hiddenCount >= 8);
      if (!hidden && req.section == 1) {
        // Gizli çizgi kapalıyken de iç boşluk varsa kesit göster
        for (const Cyl& c : feat.cyls) {
          if (c.hole && c.axis >= 0 && c.axis != 2) { wantSection = true; break; }
        }
      }
    }
    if (wantSection) {
      // Kesit düzlemi: ön görünüşe paralel eksenli silindirlerin en sık geçtiği derinlik
      std::vector<std::pair<double, double>> cand;
      for (const Cyl& c : feat.cyls) {
        if (c.axis < 0 || c.axis == 2 || c.span < 3.0) continue;
        const double f = c.loc.Dot(F);
        bool found = false;
        for (auto& cd : cand) {
          if (std::fabs(cd.first - f) < 1e-3) { cd.second += c.r * (c.hole ? 2 : 1); found = true; break; }
        }
        if (!found) cand.push_back({f, c.r * (c.hole ? 2 : 1)});
      }
      cutF = 0.5 * (fmin + fmax);
      double best = 0;
      const double edge = 0.02 * (fmax - fmin);
      for (const auto& cd : cand) {
        if (cd.first > fmin + edge && cd.first < fmax - edge && cd.second > best) {
          best = cd.second;
          cutF = cd.first;
        }
      }
      try {
        TopoDS_Compound comp;
        BRep_Builder bb;
        bb.MakeCompound(comp);
        for (const auto& s : work) bb.Add(comp, s);
        const double m = diag + 10;
        const gp_XYZ corner = R * (rmin - m) + U * (umin - m) + F * cutF;
        BRepPrimAPI_MakeBox mk(gp_Ax2(gp_Pnt(corner), gp_Dir(F), gp_Dir(R)), rmax - rmin + 2 * m,
                               umax - umin + 2 * m, (fmax - cutF) + m);
        BRepAlgoAPI_Cut cut(comp, mk.Shape());
        if (cut.IsDone() && !cut.Shape().IsNull()) {
          TopoDS_Shape cs = cut.Shape();
          BRepMesh_IncrementalMesh(cs, std::max(diag * 6e-4, 1e-3), false, 0.12, true);
          RunHlr({cs}, views[kSection], false, nullptr);
          // Kesit yüzleri: düzlemde kalan düz yüzler
          for (TopExp_Explorer ex(cs, TopAbs_FACE); ex.More(); ex.Next()) {
            const TopoDS_Face& face = TopoDS::Face(ex.Current());
            BRepAdaptor_Surface s(face);
            if (s.GetType() != GeomAbs_Plane) continue;
            const gp_Pln pl = s.Plane();
            if (std::fabs(pl.Axis().Direction().XYZ().Dot(F)) < 0.9999) continue;
            if (std::fabs(pl.Location().XYZ().Dot(F) - cutF) > 1e-3 * std::max(1.0, diag)) continue;
            hatchFaceStart.push_back(hatchSegs.size());
            for (TopExp_Explorer ee(face, TopAbs_EDGE); ee.More(); ee.Next()) {
              const TopoDS_Edge& e = TopoDS::Edge(ee.Current());
              if (BRep_Tool::Degenerated(e)) continue;
              BRepAdaptor_Curve c(e);
              GCPnts_QuasiUniformDeflection disc(c, std::max(diag * 3e-4, 1e-3), c.FirstParameter(), c.LastParameter());
              if (!disc.IsDone() || disc.NbPoints() < 2) continue;
              gp_Pnt2d prev = views[kSection].P(disc.Value(1).XYZ());
              for (int i = 2; i <= disc.NbPoints(); ++i) {
                const gp_Pnt2d q = views[kSection].P(disc.Value(i).XYZ());
                hatchSegs.push_back({prev.X(), prev.Y(), q.X(), q.Y()});
                prev = q;
              }
            }
          }
          if (!views[kSection].vis.empty() && !hatchSegs.empty()) {
            views[kSection].used = true;
            boxFromRanges(views[kSection], kSection);
            res.sectionShown = true;
          }
        }
      } catch (const Standard_Failure&) {
      }
    }

    // ---- Eksen ve merkez çizgileri
    // Her ortogonal görünüşte: eksen göze paralelse merkez işareti, düzlemdeyse eksen çizgisi
    for (const Cyl& c : feat.cyls) {
      if (c.axis < 0 || c.span < kPi - 1e-3) continue;
      for (int vi : {kFront, kTop, kSide, kSection}) {
        if (!views[vi].used) continue;
        const double dd = std::fabs(c.dir.Dot(views[vi].dir));
        if (dd > 0.999) {
          if (vi == kSection) {
            // Kesitte yalnız kesit düzlemini delen silindirler görünür (arkada, malzeme içinde
            // kalan kör deliklerin merkez işareti çizilmez)
            const double fa0 = (c.loc + c.dir * (c.t0 - c.loc.Dot(c.dir))).Dot(F);
            const double fa1 = (c.loc + c.dir * (c.t1 - c.loc.Dot(c.dir))).Dot(F);
            const double tolF = 1e-3 * std::max(1.0, diag);
            if (std::min(fa0, fa1) > cutF + tolF || std::max(fa0, fa1) < cutF - tolF) continue;
          }
          const gp_Pnt2d p = views[vi].P(c.loc);
          marks.push_back({vi, p.X(), p.Y(), c.r});
        } else if (dd < 1e-3) {
          if (vi == kSection) {
            // Kesitte yalnız kesilen tarafta kalan eksenler
            if (c.loc.Dot(F) > cutF + 1e-6) continue;
          }
          const gp_XYZ a = c.loc + c.dir * (c.t0 - c.loc.Dot(c.dir));
          const gp_XYZ b = c.loc + c.dir * (c.t1 - c.loc.Dot(c.dir));
          const gp_Pnt2d pa = views[vi].P(a), pb = views[vi].P(b);
          axlines.push_back({vi, pa.X(), pa.Y(), pb.X(), pb.Y()});
        }
      }
    }

    if (req.dims) {
      // Görünüş kenarı -> ölçü tarafı
      auto sideFor = [&](int vi, int va) -> int {
        if (vi == kFront) return va == 0 ? kSideTop : kSideLeft;
        if (vi == kTop) return va == 0 ? kSideBottom : kSideLeft;
        return va == 0 ? kSideTop : kSideRight;  // yan görünüş
      };
      std::vector<double> done[3];
      auto isDone = [&](int a, double v) {
        const double tol = std::max(1e-3, (maxs[a] - mins[a]) * 1e-4);
        if (std::fabs(v - mins[a]) < tol || std::fabs(v - maxs[a]) < tol) return false;  // tam boy ayrı
        for (double d : done[a]) {
          if (std::fabs(d - v) < tol) return true;
        }
        return false;
      };
      int perSide[kViewCount][4] = {};
      auto addLevel = [&](int vi, int a, double v, double ext) -> bool {
        const AxisMap m = amap[vi][a];
        if (m.va < 0 || !views[vi].used) return false;
        const double tol = std::max(1e-3, (maxs[a] - mins[a]) * 1e-4);
        if (std::fabs(v - mins[a]) < tol && !std::isnan(ext)) return false;
        if (isDone(a, v)) return false;
        const int side = sideFor(vi, m.va);
        if (perSide[vi][side] >= 5) return false;
        // taban: görünüşün sol / alt kenarı
        const double base = m.sign > 0 ? mins[a] : maxs[a];
        const double len = std::fabs(v - base);
        if (len < tol) return false;
        LinDim d;
        d.view = vi;
        d.side = side;
        d.a = m.sign * base;
        d.b = m.sign * v;
        d.ext = ext;
        d.text = Num(len, dec);
        lins.push_back(d);
        ++perSide[vi][side];
        done[a].push_back(v);
        return true;
      };
      // 1) Tam boylar (dönel parçada çap zaten verilir)
      if (rotAxis < 0 || rotAxis == 0) addLevel(kFront, 0, rmax, NAN);
      if (rotAxis < 0 || rotAxis == 1) addLevel(kFront, 1, umax, NAN);
      if (rotAxis < 0 || rotAxis == 2) addLevel(kSide, 2, req.firstAngle ? fmax : fmin, NAN);
      if (rotAxis == 1) addLevel(kTop, 1, umax, NAN);

      // 2) Delikler
      std::vector<TopoDS_Face> faces;
      std::vector<int32_t> offs = {0};
      for (const auto& s : work) {
        for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) faces.push_back(TopoDS::Face(ex.Current()));
        offs.push_back(static_cast<int32_t>(faces.size()));
      }
      std::vector<HoleInfo> holes;
      if (!assembly) {
        try {
          FindHoles(faces, offs, work, holes);
        } catch (const Standard_Failure&) {
        }
      }
      struct HoleGroup {
        int axis;
        HoleInfo h;
        std::vector<gp_XYZ> centers;
      };
      std::vector<HoleGroup> groups;
      for (const HoleInfo& h : holes) {
        const gp_XYZ dir(h.dir[0], h.dir[1], h.dir[2]);
        const int a = AxisOf(dir, ruf);
        if (a < 0) continue;
        bool found = false;
        auto same = [](double p, double q) { return std::fabs(p - q) < 0.01; };
        for (HoleGroup& g : groups) {
          if (g.axis == a && same(g.h.diameter, h.diameter) && g.h.through == h.through &&
              (h.through || same(g.h.depth, h.depth)) && same(g.h.cboreDiameter, h.cboreDiameter) &&
              same(g.h.cboreDepth, h.cboreDepth) && same(g.h.csinkDiameter, h.csinkDiameter)) {
            g.centers.push_back(gp_XYZ(h.entry[0], h.entry[1], h.entry[2]));
            found = true;
            break;
          }
        }
        if (!found) groups.push_back({a, h, {gp_XYZ(h.entry[0], h.entry[1], h.entry[2])}});
      }
      const std::string wDepth = T(req, "W_depth", "derinlik");
      const std::string wCbore = T(req, "W_cbore", "havşa");
      const std::string wCsink = T(req, "W_csink", "konik havşa");
      const std::string wThru = T(req, "W_thru", "");
      // Dairesel görünen görünüş: eksen F -> ön, U -> üst, R -> yan
      auto circleView = [](int a) { return a == 2 ? kFront : (a == 1 ? kTop : kSide); };
      for (const HoleGroup& g : groups) {
        const int vi = circleView(g.axis);
        if (!views[vi].used) continue;
        std::vector<std::string> lines;
        std::string l1;
        if (g.centers.size() > 1) l1 = std::to_string(g.centers.size()) + "× ";
        l1 += "Ø" + Num(g.h.diameter, dec);
        if (!g.h.through && g.h.depth > 0) l1 += " " + wDepth + " " + Num(g.h.depth, dec);
        else if (g.h.through && !wThru.empty()) l1 += " " + wThru;
        lines.push_back(l1);
        if (g.h.cboreDiameter > 0) {
          lines.push_back(wCbore + " Ø" + Num(g.h.cboreDiameter, dec) + " × " + Num(g.h.cboreDepth, dec));
        } else if (g.h.csinkDiameter > 0) {
          lines.push_back(wCsink + " Ø" + Num(g.h.csinkDiameter, dec) + " × " + Num(g.h.csinkAngle, dec) + "°");
        }
        // Bölüm dairesi: >= 3 delik ortak merkezden eşit uzaklıkta
        bool onPcd = false;
        if (g.centers.size() >= 3) {
          double mx = 0, my = 0;
          for (const gp_XYZ& c : g.centers) {
            const gp_Pnt2d p = views[vi].P(c);
            mx += p.X();
            my += p.Y();
          }
          mx /= static_cast<double>(g.centers.size());
          my /= static_cast<double>(g.centers.size());
          double dmin = 1e300, dmax = 0;
          for (const gp_XYZ& c : g.centers) {
            const gp_Pnt2d p = views[vi].P(c);
            const double d = std::hypot(p.X() - mx, p.Y() - my);
            dmin = std::min(dmin, d);
            dmax = std::max(dmax, d);
          }
          // Dört delik kare köşesinde de eşit uzaklıktadır: yalnız merkezde bir eksen (göbek,
          // delik) varsa daire say; 3 ya da 5+ delik her durumda daire
          bool coaxial = g.centers.size() == 3 || g.centers.size() > 4;
          for (const Cyl& c : feat.cyls) {
            if (coaxial) break;
            if (std::fabs(c.dir.Dot(views[vi].dir)) < 0.999 || c.r < 0.2 * dmax) continue;
            const gp_Pnt2d q = views[vi].P(c.loc);
            if (std::hypot(q.X() - mx, q.Y() - my) < 0.01 * dmax) coaxial = true;
          }
          if (dmax > 1e-6 && dmax - dmin < 0.005 * dmax && coaxial) {
            onPcd = true;
            pcds.push_back({vi, mx, my, dmax});
            lines.push_back(T(req, "W_pcd", "bölüm dairesi") + " Ø" + Num(2 * dmax, dec));
          }
        }
        // Ok: çember üzerindeki noktayı yerleşimde seçeriz; burada sağ sütuna en yakın delik
        const double rr = g.h.diameter * 0.5;
        {
          gp_Pnt2d best = views[vi].P(g.centers[0]);
          for (const gp_XYZ& c : g.centers) {
            const gp_Pnt2d p = views[vi].P(c);
            if (p.X() > best.X() + 1e-6 || (std::fabs(p.X() - best.X()) < 1e-6 && p.Y() > best.Y())) best = p;
          }
          Callout co{vi, best.X(), best.Y(), lines};
          co.r = rr;
          // grubun çoğu solda ise sol sütun ve en soldaki delik
          double mean = 0;
          for (const gp_XYZ& c : g.centers) mean += views[vi].P(c).X();
          mean /= static_cast<double>(g.centers.size());
          if (mean < 0.5 * (views[vi].x0 + views[vi].x1) - 1e-6) {
            gp_Pnt2d lb = views[vi].P(g.centers[0]);
            for (const gp_XYZ& c : g.centers) {
              const gp_Pnt2d p = views[vi].P(c);
              if (p.X() < lb.X() - 1e-6 || (std::fabs(p.X() - lb.X()) < 1e-6 && p.Y() > lb.Y())) lb = p;
            }
            co.ax = lb.X();
            co.ay = lb.Y();
            co.side = 1;
          }
          callouts.push_back(co);
        }
        // Konum ölçüleri (bölüm dairesindekiler hariç)
        for (const gp_XYZ& c : g.centers) {
          if (onPcd) break;
          for (int a = 0; a < 3; ++a) {
            if (a == g.axis) continue;
            const AxisMap m = amap[vi][a];
            if (m.va < 0) continue;
            // uzatma çizgisi deliğin merkezinden başlasın
            const gp_Pnt2d p = views[vi].P(c);
            const double perp = m.va == 0 ? p.Y() : p.X();
            const double cv = c.Dot(ruf[a]);
            if (rotAxis >= 0 && std::fabs(cv - 0.5 * (mins[a] + maxs[a])) < 0.005 * (maxs[a] - mins[a]) + 1e-3) continue;
            const int side = sideFor(vi, m.va);
            double ext = perp;
            if (side == kSideTop || side == kSideRight) ext = perp + rr;
            else ext = perp - rr;
            addLevel(vi, a, c.Dot(ruf[a]), ext);
          }
        }
      }

      // 3) Dış silindirler (miller, göbekler) ve yarıçaplar
      std::vector<std::pair<int, double>> doneDia;
      std::map<std::pair<int, long>, int> radiusCount;
      std::map<std::pair<int, long>, gp_Pnt2d> radiusAnchor;
      for (const Cyl& c : feat.cyls) {
        if (c.axis < 0) continue;
        if (c.span > 2 * kPi - 0.2 && !c.hole) {
          bool seen = false;
          for (const auto& d : doneDia) {
            if (d.first == c.axis && std::fabs(d.second - c.r) < 1e-3) seen = true;
          }
          if (seen || doneDia.size() >= 6) continue;
          doneDia.push_back({c.axis, c.r});
          const std::string txt = "Ø" + Num(2 * c.r, dec);
          if (c.axis == 2) {
            if (!views[kFront].used) continue;
            const gp_Pnt2d p = views[kFront].P(c.loc);
            Callout co{kFront, p.X(), p.Y(), {txt}};
            co.r = c.r;
            callouts.push_back(co);
          } else {
            const gp_XYZ m = c.loc + c.dir * (0.5 * (c.t0 + c.t1) - c.loc.Dot(c.dir));
            const gp_Pnt2d p = views[kFront].P(m);
            InDim d;
            d.view = kFront;
            d.vertical = c.axis == 0;  // eksen yatay -> çap dikey
            d.pos = d.vertical ? p.X() : p.Y();
            const double ctr = d.vertical ? p.Y() : p.X();
            d.a = ctr - c.r;
            d.b = ctr + c.r;
            d.text = txt;
            indims.push_back(d);
          }
        } else if (!c.hole && c.span < 2 * kPi - 0.2 && c.span > 0.5 && c.r > 0.2) {
          const int vi = circleView(c.axis);
          if (!views[vi].used) continue;
          const auto key = std::make_pair(vi, std::lround(c.r * 100));
          const gp_Pnt2d p = views[vi].P(c.mid);
          if (radiusCount[key]++ == 0) radiusAnchor[key] = p;
        } else if (c.hole && c.span < 2 * kPi - 0.2 && c.span > 0.5 && c.r > 0.2) {
          const int vi = circleView(c.axis);
          if (!views[vi].used) continue;
          const auto key = std::make_pair(vi, std::lround(c.r * 100));
          const gp_Pnt2d p = views[vi].P(c.mid);
          if (radiusCount[key]++ == 0) radiusAnchor[key] = p;
        }
      }
      // En sık küçük yarıçap (döküm / kaynak köşeleri) not olarak yazılır
      std::map<long, int> rTotal;
      for (const auto& rc : radiusCount) rTotal[rc.first.second] += rc.second;
      long noteR = -1;
      int noteN = 0;
      const double maxExt = std::max({maxs[0] - mins[0], maxs[1] - mins[1], maxs[2] - mins[2]});
      for (const auto& rt : rTotal) {
        if (rt.second >= 3 && rt.second > noteN && rt.first / 100.0 < 0.06 * maxExt) {
          noteN = rt.second;
          noteR = rt.first;
        }
      }
      if (noteR >= 0) extraNote = T(req, "W_rnote", "Belirtilmeyen radyüsler") + " R" + Num(noteR / 100.0, dec);
      int perViewR[kViewCount] = {};
      for (auto it = radiusCount.rbegin(); it != radiusCount.rend(); ++it) {
        const int vi = it->first.first;
        if (it->first.second == noteR) continue;
        if (perViewR[vi]++ >= 2) continue;
        std::string txt;
        if (it->second > 1) txt = std::to_string(it->second) + "× ";
        txt += "R" + Num(it->first.second / 100.0, dec);
        const gp_Pnt2d p = radiusAnchor[it->first];
        Callout co{vi, p.X(), p.Y(), {txt}};
        if (p.X() < 0.5 * (views[vi].x0 + views[vi].x1)) co.side = 1;
        callouts.push_back(co);
      }
      // Göbek / mil merkez konumları
      for (const Cyl& c : feat.cyls) {
        if (c.axis < 0 || c.hole || c.span < 2 * kPi - 0.2) continue;
        const int vi = circleView(c.axis);
        if (!views[vi].used) continue;
        for (int a = 0; a < 3; ++a) {
          if (a == c.axis) continue;
          const double v = c.loc.Dot(ruf[a]);
          // simetri ekseni (parçanın ortası) ayrıca ölçülmez
          if (std::fabs(v - 0.5 * (mins[a] + maxs[a])) < 0.005 * (maxs[a] - mins[a]) + 1e-3) continue;
          addLevel(vi, a, v, NAN);
        }
      }

      // 4) Düz yüzey kademeleri: R ve U ön görünüşte, F yan görünüşte
      for (int a = 0; a < 3; ++a) {
        std::vector<Level> lv = feat.levels[a];
        std::sort(lv.begin(), lv.end(), [](const Level& p, const Level& q) { return p.area > q.area; });
        // aynı seviyeleri birleştir
        std::vector<Level> uniq;
        for (const Level& l : lv) {
          bool same = false;
          for (Level& u : uniq) {
            if (std::fabs(u.v - l.v) < 1e-3) { u.area += l.area; same = true; break; }
          }
          if (!same) uniq.push_back(l);
        }
        std::sort(uniq.begin(), uniq.end(), [](const Level& p, const Level& q) { return p.area > q.area; });
        const int vi = a == 2 ? kSide : kFront;
        int n = 0;
        for (const Level& l : uniq) {
          if (n >= 3) break;
          if (addLevel(vi, a, l.v, NAN)) ++n;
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
  // Görünüş kenar payları (kâğıt mm)
  Margins mg[kViewCount];
  int sideCount[kViewCount][4] = {};
  for (const LinDim& d : lins) ++sideCount[d.view][d.side];
  double calloutW[kViewCount][2] = {};
  for (const Callout& c : callouts) {
    double w = 0;
    for (const auto& l : c.lines) w = std::max(w, TextW(l, kDimText));
    calloutW[c.view][c.side] = std::max(calloutW[c.view][c.side], w + 11);
  }
  int balloonSide[2] = {0, 0};
  for (int vi = 0; vi < kViewCount; ++vi) {
    Margins& m = mg[vi];
    auto stack = [](int n) { return n > 0 ? kDimFirst + (n - 1) * kDimStep + 5 : 6.0; };
    m.t = stack(sideCount[vi][kSideTop]);
    m.b = stack(sideCount[vi][kSideBottom]);
    m.l = stack(sideCount[vi][kSideLeft]) + calloutW[vi][1];
    m.r = stack(sideCount[vi][kSideRight]) + calloutW[vi][0];
    if (vi == kSection) m.t += 9;  // "A-A" yazısı
  }
  if (!balloons.empty()) {
    mg[kIso].l += 22;
    mg[kIso].r += 22;
    balloonSide[0] = static_cast<int>((balloons.size() + 1) / 2);
    balloonSide[1] = static_cast<int>(balloons.size() / 2);
  }
  // Kesit düzlemi izi üst görünüşte taşar
  if (res.sectionShown) {
    for (int vi : {views[kTop].used ? static_cast<int>(kTop) : static_cast<int>(kSide)}) {
      mg[vi].l = std::max(mg[vi].l, 16.0);
      mg[vi].r = std::max(mg[vi].r, 16.0);
      mg[vi].t = std::max(mg[vi].t, 16.0);
      mg[vi].b = std::max(mg[vi].b, 16.0);
    }
  }

  // Izgara yuvaları: mantıksal satır 0 = ön satırı (ön, yan, kesit), satır 1 = üst satırı
  // (üst, izometrik); sütun 0 = ön sütunu. Sütun 0 görünüşleri x'te, satır 0 görünüşleri
  // y'de hizalıdır (izdüşüm bağı).
  const bool fa = req.firstAngle;
  const bool hasSide = views[kSide].used, hasTop = views[kTop].used, hasIso = views[kIso].used;
  const bool hasSec = views[kSection].used;
  int slotC[kViewCount], slotR[kViewCount];
  for (int i = 0; i < kViewCount; ++i) slotC[i] = slotR[i] = -1;
  slotC[kFront] = 0; slotR[kFront] = 0;
  if (hasTop) { slotC[kTop] = 0; slotR[kTop] = 1; }
  if (hasSide) { slotC[kSide] = 1; slotR[kSide] = 0; }
  if (hasIso) { slotC[kIso] = 1; slotR[kIso] = 1; }
  if (hasSec) {
    if (!hasTop) { slotC[kSection] = 0; slotR[kSection] = 1; }
    else if (!hasSide) { slotC[kSection] = 1; slotR[kSection] = 0; }
    else { slotC[kSection] = 2; slotR[kSection] = 0; }
  }
  // Detay resminde izometrik ızgaraya girmez: ön sütununun sağında, ön satırının altında kalan
  // boş alana sığdığı en büyük ölçekle (en çok ana ölçek) yerleşir. Boş alan yoksa ızgarada
  // ana ölçeğin %60'ı ile çizilir.
  const bool isoFree = !req.assembly && hasIso && (hasSide || (hasSec && slotC[kSection] >= 1)) &&
                       (hasTop || (hasSec && slotR[kSection] >= 1));
  if (isoFree) {
    slotC[kIso] = slotR[kIso] = -1;
  } else if (!req.assembly && hasIso) {
    for (Poly2& p : views[kIso].vis) for (double& v : p.xy) v *= 0.6;
    Bounds(views[kIso]);
  }
  if (!balloons.empty()) {
    mg[kIso].t = std::max(mg[kIso].t, 0.5 * (std::max(balloonSide[0], balloonSide[1]) * 12.0));
    mg[kIso].b = std::max(mg[kIso].b, 0.5 * (std::max(balloonSide[0], balloonSide[1]) * 12.0));
  }
  struct LinearSize {
    double a = 0, b = 0;  // boy = a + s*b
  };
  int ncols = 0, nrows = 0;
  auto countGrid = [&]() {
    ncols = nrows = 0;
    for (int i = 0; i < kViewCount; ++i) {
      ncols = std::max(ncols, slotC[i] + 1);
      nrows = std::max(nrows, slotR[i] + 1);
    }
  };
  countGrid();
  auto colSize = [&](int col) -> LinearSize {
    LinearSize ls;
    double l = 0, r = 0, w = 0, tot = 0, totB = 0;
    for (int vi = 0; vi < kViewCount; ++vi) {
      if (slotC[vi] != col) continue;
      l = std::max(l, mg[vi].l);
      r = std::max(r, mg[vi].r);
      w = std::max(w, views[vi].W());
      tot = std::max(tot, mg[vi].l + mg[vi].r);
      totB = std::max(totB, views[vi].W());
    }
    ls.a = col == 0 ? l + r : tot;
    ls.b = col == 0 ? w : totB;
    return ls;
  };
  auto rowSize = [&](int row) -> LinearSize {
    LinearSize ls;
    double t = 0, b = 0, h = 0, tot = 0;
    for (int vi = 0; vi < kViewCount; ++vi) {
      if (slotR[vi] != row) continue;
      t = std::max(t, mg[vi].t);
      b = std::max(b, mg[vi].b);
      h = std::max(h, views[vi].H());
      tot = std::max(tot, mg[vi].t + mg[vi].b);
    }
    ls.a = row == 0 ? t + b : tot;
    ls.b = h;
    return ls;
  };
  const double gapMin = 4;

  // Antet, liste ve not alanları
  const int nBom = static_cast<int>(req.bom.size());
  const bool bomOnSheet = req.assembly && nBom > 0 && !req.bomOnly;
  auto fitScale = [&](double areaW, double areaH, double& s) -> bool {
    LinearSize cw = {0, 0}, rh = {0, 0};
    for (int c = 0; c < ncols; ++c) {
      const LinearSize l = colSize(c);
      cw.a += l.a + gapMin;
      cw.b += l.b;
    }
    for (int r = 0; r < nrows; ++r) {
      const LinearSize l = rowSize(r);
      rh.a += l.a + gapMin;
      rh.b += l.b;
    }
    const double sw = (areaW - cw.a) / std::max(cw.b, 1e-9);
    const double sh = (areaH - rh.a) / std::max(rh.b, 1e-9);
    s = std::min(sw, sh);
    return s > 0;
  };

  struct Area {
    double l, t, r, b;
  };
  // Verilen ölçekte görünüşlerin kapladığı oran (en dolu doğrultu)
  auto fillAt = [&](const Area& a, double s) {
    double w = 0, h = 0;
    for (int c = 0; c < ncols; ++c) {
      const LinearSize l = colSize(c);
      w += l.a + gapMin + s * l.b;
    }
    for (int r = 0; r < nrows; ++r) {
      const LinearSize l = rowSize(r);
      h += l.a + gapMin + s * l.b;
    }
    return std::max(w / std::max(a.r - a.l, 1e-9), h / std::max(a.b - a.t, 1e-9));
  };
  auto frameOf = [&](int p) {
    return Area{20.0, 10.0, kPapers[p][0] - 10.0, kPapers[p][1] - 10.0};
  };
  auto viewAreas = [&](int p, std::vector<Area>& opts) {
    const Area fr = frameOf(p);
    opts.clear();
    const double bomH = bomOnSheet ? (nBom + 1) * kBomRow : 0.0;
    opts.push_back({fr.l + 4, fr.t + 4, fr.r - 4, fr.b - kTitleH - bomH - 4});
    if (bomOnSheet) opts.push_back({fr.l + 4, fr.t + 4, fr.r - kTitleW - 8, fr.b - kTitleH - 4});
  };

  int paper = req.paper;
  double scale = 1;
  Area area = {0, 0, 1, 1};
  if (req.bomOnly) {
    // Satır sayısına göre kâğıt
    // Seçilen kâğıda sığmayan satırlar kaybolmasın: gerekirse daha büyük kâğıda geçilir.
    paper = req.paper >= 0 && req.paper < 5 ? req.paper : 0;
    {
      for (int p = paper; p < 5; ++p) {
        const Area fr = frameOf(p);
        const int perBlock = static_cast<int>((fr.b - fr.t - kTitleH - 17) / kBomRow) - 1;  // çizimdeki hesapla aynı
        const int blocks = static_cast<int>((fr.r - fr.l - 8) / (kTitleW + 8));
        paper = p;
        if (perBlock * std::max(blocks, 1) >= nBom) break;
      }
    }
  } else {
    auto tryPaper = [&](int p, double& sOut, Area& aOut) {
      std::vector<Area> opts;
      viewAreas(p, opts);
      double bestS = -1;
      for (const Area& a : opts) {
        double s;
        if (fitScale(a.r - a.l, a.b - a.t, s) && s > bestS) {
          bestS = s;
          aOut = a;
        }
      }
      sOut = bestS;
    };
    const double maxDim = std::max({ext[0], ext[1], ext[2]});
    auto stdScale = [&](double s) {
      for (double c : kScales) {
        if (c <= s * 1.0001) return c;
      }
      return kScales[kScaleCount - 1];
    };
    auto select = [&](int& paperOut, double& scaleOut, Area& areaOut) {
      if (req.paper >= 0 && req.paper < 5) {
        double s;
        tryPaper(req.paper, s, areaOut);
        paperOut = req.paper;
        scaleOut = stdScale(s);
      } else {
        // Hedef ölçek: en büyük boy kâğıtta ~150 mm'yi geçmesin. Her kâğıtta sığan en büyük
        // standart ölçek alınır; görünüşlerin kâğıdı en az %60 doldurduğu en küçük kâğıt seçilir
        // (boş A2'de minik görünüşler yerine A1'de okunur bir resim).
        const double limit = req.assembly ? 200.0 : 150.0;
        int ti = kScaleCount - 1;
        for (int i = 0; i < kScaleCount; ++i) {
          if (kScales[i] * maxDim <= limit) { ti = i; break; }
        }
        double fits[5];
        Area areas[5];
        for (int p = 0; p < 5; ++p) tryPaper(p, fits[p], areas[p]);
        const int maxPaper = req.assembly ? 4 : 3;
        // Hedef ölçek sığan en küçük kâğıt; bir alt ölçek ancak kâğıdı yeterince dolduruyorsa
        int bestP = -1;
        double bestS = -1;
        for (int p = 0; p <= maxPaper; ++p) {
          if (fits[p] <= 0) continue;
          const double sp = std::min(stdScale(fits[p]), kScales[ti]);
          if (sp >= kScales[ti] * 0.9999) { bestP = p; break; }
          if (ti + 1 < kScaleCount && sp >= kScales[ti + 1] * 0.9999 && sp >= 0.7 * fits[p]) { bestP = p; break; }
          if (sp > bestS * 1.0001) { bestS = sp; bestP = p; }
        }
        if (bestP < 0) bestP = 4;
        paperOut = bestP;
        scaleOut = std::min(stdScale(std::max(fits[bestP], 1e-9)), kScales[ti]);
        areaOut = areas[bestP];
      }
    };
    select(paper, scale, area);
    // Uzun parçalarda kesiti ön görünüşün hizasında alta almak daha büyük ölçek verebilir
    if (hasSec && hasTop && hasSide) {
      const int oc = slotC[kSection], orr = slotR[kSection];
      slotC[kSection] = 0;
      slotR[kSection] = 2;
      countGrid();
      int p2 = paper;
      double s2 = scale;
      Area a2 = area;
      select(p2, s2, a2);
      if (s2 > scale * 1.0001 || (s2 > scale * 0.9999 && p2 < paper)) {
        paper = p2;
        scale = s2;
        area = a2;
      } else {
        slotC[kSection] = oc;
        slotR[kSection] = orr;
        countGrid();
      }
    }
  }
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
      if (!label.empty()) out.Text(x + 1.2, y + 0.8, 2.0, 0, 0, 2, false, w - 2, label);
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
    cell(bx, ty0 + 2 * rh, 75, rh, T(req, "L_material"), T(req, "material"), 3.2, false);
    cell(bx, ty0 + 3 * rh, 75, rh, T(req, "L_tol"), T(req, "tol"), 3.2, false);
    cell(bx, ty0 + 4 * rh, 37.5, rh, T(req, "L_mass"), T(req, "mass"), 3.2, false);
    cell(bx + 37.5, ty0 + 4 * rh, 37.5, rh, T(req, "L_surface"), T(req, "surface"), 3.2, false);
    // C sütunu: ölçek, kâğıt, izdüşüm, birim, resim no, rev, sayfa
    const double cx = tx0 + 130;
    cell(cx, ty0, 25, rh, T(req, "L_scale"), res.scaleText, 3.2, true);
    cell(cx + 25, ty0, 25, rh, T(req, "L_paper"), kPaperNames[paper], 3.2, false);
    cell(cx, ty0 + rh, 25, rh, T(req, "L_proj"), "", 3, false);
    cell(cx + 25, ty0 + rh, 25, rh, T(req, "L_unit"), "mm", 3.2, false);
    cell(cx, ty0 + 2 * rh, 50, 2 * rh, T(req, "L_dwgno"), T(req, "dwgno"), 4.5, true);
    cell(cx, ty0 + 4 * rh, 15, rh, T(req, "L_rev"), T(req, "rev"), 3.2, false);
    cell(cx + 15, ty0 + 4 * rh, 35, rh, T(req, "L_sheet"), T(req, "sheet"), 3.2, false);
    out.Rect(kStyleThick, tx0, ty0, fr.r, fr.b);
    // İzdüşüm sembolü (ISO 128 / ISO 5456-2)
    {
      const double sx = cx + 12.5, sy = ty0 + rh + 4.8, h = 4.6;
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
        const double c0 = 20, cw = (tw - c0) / 8, rr = 5.0, r0 = fr.b - 2 * rr - 1;
        out.Rect(kStyleThin, nx0, r0, nx0 + tw, r0 + 2 * rr);
        out.Line(kStyleThin, nx0, r0 + rr, nx0 + tw, r0 + rr);
        out.Text(nx0 + 1, r0 + rr - 1.2, 2.2, 0, 0, 0, true, c0 - 2, "ISO 2768-" + tc);
        out.Text(nx0 + 1, r0 + 2 * rr - 1.2, 2.2, 0, 0, 0, false, c0 - 2, "±");
        for (int i = 0; i < 8; ++i) {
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

  // ---- Görünüş yerleşimi
  {
    // Sütun genişlikleri / satır yükseklikleri
    double colW[3] = {0, 0, 0}, rowH[3] = {0, 0, 0};
    for (int c = 0; c < ncols; ++c) {
      const LinearSize l = colSize(c);
      colW[c] = l.a + scale * l.b;
    }
    for (int r = 0; r < nrows; ++r) {
      const LinearSize l = rowSize(r);
      rowH[r] = l.a + scale * l.b;
    }
    double totW = 0, totH = 0;
    for (int c = 0; c < ncols; ++c) totW += colW[c];
    for (int r = 0; r < nrows; ++r) totH += rowH[r];
    double gx = gapMin, gy = gapMin;
    double colX[3] = {0, 0, 0}, rowY[3] = {0, 0, 0};
    // birinci açı: ön satırı üstte; üçüncü açı: üst görünüş satırı üstte
    // fiziksel sıra (yukarıdan aşağı): birinci açı ön, üst, alt kesit; üçüncü açı üst, ön, alt kesit
    const int order[3] = {fa ? 0 : 1, fa ? 1 : 0, 2};
    auto grid = [&](double gcap) {
      gx = std::max(gapMin, std::min(gcap, ((area.r - area.l) - totW) / (ncols + 1)));
      gy = std::max(gapMin, std::min(gcap, ((area.b - area.t) - totH) / (nrows + 1)));
      double x = area.l + gx;
      for (int c = 0; c < ncols; ++c) { colX[c] = x; x += colW[c] + gx; }
      double y = area.t + gy;
      for (int k = 0; k < 3; ++k) {
        const int r = order[k];
        if (r >= nrows) continue;
        rowY[r] = y;
        y += rowH[r] + gy;
      }
    };
    // Serbest izometrik için aday boş alanlar: (1) ön sütununun sağı, ön satırının dışı;
    // (2) tüm ızgaranın altı; (3) tüm ızgaranın sağı. İzometriğin en büyük çıktığı seçilir.
    Area isoArea = {0, 0, 0, 0};
    auto isoFit = [&]() {
      double gridR = area.l, gridB = area.t;
      for (int c = 0; c < ncols; ++c) gridR = std::max(gridR, colX[c] + colW[c]);
      for (int r = 0; r < nrows; ++r) gridB = std::max(gridB, rowY[r] + rowH[r]);
      std::vector<Area> cands;
      const double cx0 = colX[0] + colW[0] + 0.5 * gx;
      if (fa) {
        cands.push_back({cx0, rowY[0] + rowH[0] + 0.5 * gy, area.r, area.b});
      } else {
        cands.push_back({cx0, area.t, area.r, rowY[0] - 0.5 * gy});
        cands.push_back({cx0, rowY[0] + rowH[0] + 0.5 * gy, area.r, area.b});
      }
      cands.push_back({area.l, gridB + 0.5 * gy, area.r, area.b});
      cands.push_back({gridR + 0.5 * gx, area.t, area.r, area.b});
      double fit = 0;
      for (const Area& c : cands) {
        const double f = std::min((c.r - c.l - 10) / std::max(views[kIso].W(), 1e-9),
                                  (c.b - c.t - 14) / std::max(views[kIso].H(), 1e-9));
        if (f > fit) {
          fit = f;
          isoArea = c;
        }
      }
      return fit;
    };
    grid(1e9);
    double isoFitS = 0;
    if (isoFree) {
      // Boşluklar eşit dağıtılınca izometrik ana ölçeğe sığmıyorsa ızgarayı sıkılaştır
      isoFitS = isoFit();
      if (isoFitS < scale * 0.9999) {
        grid(22.0);
        isoFitS = isoFit();
      }
    }
    Placed pl[kViewCount];
    for (auto& p : pl) p.s = scale;
    double l0 = 0, t0 = 0, w0 = 0, h0 = 0;
    for (int vi = 0; vi < kViewCount; ++vi) {
      if (slotC[vi] == 0) { l0 = std::max(l0, mg[vi].l); w0 = std::max(w0, views[vi].W()); }
      if (slotR[vi] == 0) { t0 = std::max(t0, mg[vi].t); h0 = std::max(h0, views[vi].H()); }
    }
    const double col0Center = colX[0] + l0 + scale * w0 / 2;
    const double row0Center = rowY[0] + t0 + scale * h0 / 2;
    for (int vi = 0; vi < kViewCount; ++vi) {
      if (slotC[vi] < 0 || !views[vi].used) continue;
      const int c = slotC[vi], r = slotR[vi];
      double cx, cy;
      if (c == 0) {
        cx = col0Center;
      } else {
        const double w = mg[vi].l + mg[vi].r + scale * views[vi].W();
        cx = colX[c] + 0.5 * (colW[c] - w) + mg[vi].l + scale * views[vi].W() / 2;
      }
      if (r == 0) {
        cy = row0Center;
      } else {
        const double h = mg[vi].t + mg[vi].b + scale * views[vi].H();
        cy = rowY[r] + 0.5 * (rowH[r] - h) + mg[vi].t + scale * views[vi].H() / 2;
      }
      pl[vi].cx = cx;
      pl[vi].cy = cy;
      pl[vi].mx = 0.5 * (views[vi].x0 + views[vi].x1);
      pl[vi].my = 0.5 * (views[vi].y0 + views[vi].y1);
    }
    double isoScale = scale;
    if (isoFree) {
      const double fit = isoFitS;
      const double x0 = isoArea.l, x1 = isoArea.r, y0 = isoArea.t, y1 = isoArea.b;
      if (fit > 0) {
        double st = kScales[kScaleCount - 1];
        for (double c : kScales) {
          if (c <= fit * 1.0001) { st = c; break; }
        }
        isoScale = std::min(scale, st);
        pl[kIso].s = isoScale;
        pl[kIso].cx = 0.5 * (x0 + x1);
        pl[kIso].cy = 0.5 * (y0 + y1);
        pl[kIso].mx = 0.5 * (views[kIso].x0 + views[kIso].x1);
        pl[kIso].my = 0.5 * (views[kIso].y0 + views[kIso].y1);
        if (std::fabs(isoScale - scale) > 1e-9) {
          out.Text(pl[kIso].cx, pl[kIso].Y(views[kIso].y0) + 7, 3.5, 0, 1, 0, false, 0, "(" + ScaleText(isoScale) + ")");
        }
      } else {
        views[kIso].used = false;
      }
    }

    // ---- Kesit taraması
    if (hasSec) {
      const Placed& p = pl[kSection];
      for (size_t fi = 0; fi < hatchFaceStart.size(); ++fi) {
        const size_t s0 = hatchFaceStart[fi];
        const size_t s1 = fi + 1 < hatchFaceStart.size() ? hatchFaceStart[fi + 1] : hatchSegs.size();
        // 45° döndürülmüş çerçevede yatay tarama
        const double c = std::cos(kPi / 4), s = std::sin(kPi / 4);
        std::vector<Seg> rs;
        double ymn = 1e300, ymx = -1e300;
        for (size_t k = s0; k < s1; ++k) {
          const Seg& g = hatchSegs[k];
          const double ax = p.X(g.x1), ay = p.Y(g.y1), bx = p.X(g.x2), by = p.Y(g.y2);
          Seg r{ax * c + ay * s, -ax * s + ay * c, bx * c + by * s, -bx * s + by * c};
          ymn = std::min({ymn, r.y1, r.y2});
          ymx = std::max({ymx, r.y1, r.y2});
          rs.push_back(r);
        }
        const double sp = 2.5;
        for (double yy = std::ceil(ymn / sp) * sp; yy < ymx; yy += sp) {
          std::vector<double> xs;
          for (const Seg& r : rs) {
            const double lo = std::min(r.y1, r.y2), hi = std::max(r.y1, r.y2);
            if (yy < lo || yy >= hi || hi - lo < 1e-12) continue;
            xs.push_back(r.x1 + (yy - r.y1) * (r.x2 - r.x1) / (r.y2 - r.y1));
          }
          std::sort(xs.begin(), xs.end());
          for (size_t k = 0; k + 1 < xs.size(); k += 2) {
            const double ax = xs[k] * c - yy * s, ay = xs[k] * s + yy * c;
            const double bx = xs[k + 1] * c - yy * s, by = xs[k + 1] * s + yy * c;
            out.Line(kStyleThin, ax, ay, bx, by);
          }
        }
      }
    }

    // ---- Görünüş çizgileri
    for (int vi = 0; vi < kViewCount; ++vi) {
      if (!views[vi].used) continue;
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

    // ---- Merkez işaretleri ve eksenler
    for (const CMark& m : marks) {
      const Placed& p = pl[m.view];
      const double cx = p.X(m.cx), cy = p.Y(m.cy), r = scale * m.r;
      const double e = r + std::min(3.0, std::max(1.5, r * 0.3));
      const int st = r >= 2.5 ? kStyleCenter : kStyleThin;
      out.Line(st, cx - e, cy, cx + e, cy);
      out.Line(st, cx, cy - e, cx, cy + e);
    }
    for (const AxisLn& a : axlines) {
      const Placed& p = pl[a.view];
      double x1 = p.X(a.x1), y1 = p.Y(a.y1), x2 = p.X(a.x2), y2 = p.Y(a.y2);
      const double l = std::hypot(x2 - x1, y2 - y1);
      if (l < 1e-6) continue;
      const double ux = (x2 - x1) / l, uy = (y2 - y1) / l;
      x1 -= ux * 3; y1 -= uy * 3; x2 += ux * 3; y2 += uy * 3;
      out.Line(kStyleCenter, x1, y1, x2, y2);
    }

    // ---- Kesit düzlemi izi (üst ya da yan görünüşte) ve etiket
    if (hasSec && (hasTop || hasSide)) {
      const int hv = hasTop ? kTop : kSide;
      const Placed& p = pl[hv];
      const AxisMap m = amap[hv][2];
      const double c = m.sign * cutF;
      double ax, ay, bx, by, dx, dy;  // iz uçları ve bakış yönü (kâğıtta)
      if (m.va == 1) {
        ay = by = p.Y(c);
        ax = p.X(views[hv].x0) - 8;
        bx = p.X(views[hv].x1) + 8;
        dx = 0;
        dy = m.sign;  // -F yönü: görünüş y'si -sign -> kâğıtta +sign
      } else {
        ax = bx = p.X(c);
        ay = p.Y(views[hv].y1) - 8;
        by = p.Y(views[hv].y0) + 8;
        dx = -m.sign;
        dy = 0;
      }
      out.Line(kStyleCut, ax, ay, bx, by);
      const double l = std::hypot(bx - ax, by - ay);
      const double ux = (bx - ax) / l, uy = (by - ay) / l;
      out.Line(kStyleThick, ax, ay, ax + ux * 6, ay + uy * 6);
      out.Line(kStyleThick, bx - ux * 6, by - uy * 6, bx, by);
      for (int e = 0; e < 2; ++e) {
        const double px = e == 0 ? ax + ux * 3 : bx - ux * 3;
        const double py = e == 0 ? ay + uy * 3 : by - uy * 3;
        out.Line(kStyleThin, px, py, px + dx * 6, py + dy * 6);
        out.Arrow(px + dx * 9, py + dy * 9, dx, dy);
        out.Text(px + dx * 12.5 - (dy == 0 ? 0 : 0), py + dy * 12.5 + (dx == 0 ? (dy < 0 ? 0 : 3.5) : 1.75), 5, 0, 1,
                 0, true, 0, "A");
      }
      const Placed& q = pl[kSection];
      out.Text(q.cx, q.Y(views[kSection].y1) - mg[kSection].t + 7, 5, 0, 1, 0, true, 0, "A-A");
    }

    // ---- Doğrusal ölçüler
    auto viewEdge = [&](int vi, int side) -> double {  // kâğıt koordinatı
      const Placed& p = pl[vi];
      switch (side) {
        case kSideTop: return p.Y(views[vi].y1);
        case kSideBottom: return p.Y(views[vi].y0);
        case kSideLeft: return p.X(views[vi].x0);
        default: return p.X(views[vi].x1);
      }
    };
    for (int vi = 0; vi < kViewCount; ++vi) {
      for (int side = 0; side < 4; ++side) {
        std::vector<const LinDim*> ds;
        for (const LinDim& d : lins) {
          if (d.view == vi && d.side == side) ds.push_back(&d);
        }
        if (ds.empty()) continue;
        std::sort(ds.begin(), ds.end(), [](const LinDim* p, const LinDim* q) {
          return std::fabs(p->b - p->a) < std::fabs(q->b - q->a);
        });
        // Kâğıtta çok yakın ölçüleri ele (yazılar üst üste binmesin)
        std::vector<const LinDim*> keep;
        for (const LinDim* d : ds) {
          bool close = false;
          for (const LinDim* k : keep) {
            if (std::fabs(k->b - d->b) * scale < 1.2) close = true;
          }
          if (!close) keep.push_back(d);
        }
        const Placed& p = pl[vi];
        const double edge = viewEdge(vi, side);
        const bool horiz = side == kSideTop || side == kSideBottom;
        const double out_ = (side == kSideTop || side == kSideLeft) ? -1 : 1;
        for (size_t i = 0; i < keep.size(); ++i) {
          const LinDim& d = *keep[i];
          const double off = edge + out_ * (kDimFirst + i * kDimStep);
          if (horiz) {
            const double xa = p.X(d.a), xb = p.X(d.b);
            const double eb = std::isnan(d.ext) ? edge : p.Y(d.ext);
            out.Line(kStyleThin, xa, edge + out_ * 1.0, xa, off + out_ * 1.5);
            out.Line(kStyleThin, xb, eb + out_ * 1.0, xb, off + out_ * 1.5);
            out.Line(kStyleThin, xa, off, xb, off);
            const double dir = xb > xa ? 1 : -1;
            const double tw = TextW(d.text, kDimText);
            if (std::fabs(xb - xa) > 7) {
              out.Arrow(xa, off, -dir, 0);
              out.Arrow(xb, off, dir, 0);
            } else {
              out.Arrow(xa, off, dir, 0);
              out.Arrow(xb, off, -dir, 0);
              out.Line(kStyleThin, xa - dir * 5, off, xa, off);
              out.Line(kStyleThin, xb, off, xb + dir * 5, off);
            }
            if (std::fabs(xb - xa) > tw + 2) {
              out.Text(0.5 * (xa + xb), off - 0.8, kDimText, 0, 1, 0, false, 0, d.text);
            } else {
              out.Text(xb + dir * 6, off - 0.8, kDimText, 0, dir > 0 ? 0 : 2, 0, false, 0, d.text);
            }
          } else {
            const double ya = p.Y(d.a), yb = p.Y(d.b);
            const double eb = std::isnan(d.ext) ? edge : p.X(d.ext);
            out.Line(kStyleThin, edge + out_ * 1.0, ya, off + out_ * 1.5, ya);
            out.Line(kStyleThin, eb + out_ * 1.0, yb, off + out_ * 1.5, yb);
            out.Line(kStyleThin, off, ya, off, yb);
            const double dir = yb > ya ? 1 : -1;
            const double tw = TextW(d.text, kDimText);
            if (std::fabs(yb - ya) > 7) {
              out.Arrow(off, ya, 0, -dir);
              out.Arrow(off, yb, 0, dir);
            } else {
              out.Arrow(off, ya, 0, dir);
              out.Arrow(off, yb, 0, -dir);
              out.Line(kStyleThin, off, ya - dir * 5, off, ya);
              out.Line(kStyleThin, off, yb, off, yb + dir * 5);
            }
            if (std::fabs(yb - ya) > tw + 2) {
              out.Text(off - 0.8, 0.5 * (ya + yb), kDimText, 90, 1, 0, false, 0, d.text);
            } else {
              out.Text(off - 0.8, yb + dir * 6, kDimText, 90, dir > 0 ? 2 : 0, 0, false, 0, d.text);
            }
          }
        }
      }
    }

    // ---- Çap ölçüleri (mil kademeleri) ön görünüşün içinden
    for (const InDim& d : indims) {
      const Placed& p = pl[d.view];
      if (d.vertical) {
        const double x = p.X(d.pos), ya = p.Y(d.a), yb = p.Y(d.b);
        out.Line(kStyleThin, x, ya, x, yb);
        out.Arrow(x, ya, 0, ya > yb ? 1 : -1);
        out.Arrow(x, yb, 0, yb > ya ? 1 : -1);
        out.Text(x - 0.8, 0.5 * (ya + yb), kDimText, 90, 1, 0, false, 0, d.text);
      } else {
        const double y = p.Y(d.pos), xa = p.X(d.a), xb = p.X(d.b);
        out.Line(kStyleThin, xa, y, xb, y);
        out.Arrow(xa, y, xa > xb ? 1 : -1, 0);
        out.Arrow(xb, y, xb > xa ? 1 : -1, 0);
        out.Text(0.5 * (xa + xb), y - 0.8, kDimText, 0, 1, 0, false, 0, d.text);
      }
    }

    // ---- Açıklamalar (delik, çap, yarıçap): görünüşün sağında / solunda sütun
    for (int vi = 0; vi < kViewCount; ++vi) {
      for (int sd = 0; sd < 2; ++sd) {
        std::vector<const Callout*> cs;
        for (const Callout& c : callouts) {
          if (c.view == vi && c.side == sd) cs.push_back(&c);
        }
        if (cs.empty()) continue;
        const Placed& p = pl[vi];
        std::sort(cs.begin(), cs.end(), [&](const Callout* a, const Callout* b) { return p.Y(a->ay) < p.Y(b->ay); });
        const int dimSide = sd == 0 ? kSideRight : kSideLeft;
        const double off = sideCount[vi][dimSide] > 0 ? kDimFirst + (sideCount[vi][dimSide] - 1) * kDimStep + 6 : 8;
        const double x0 = sd == 0 ? viewEdge(vi, kSideRight) + off : viewEdge(vi, kSideLeft) - off;
        const double dirX = sd == 0 ? 1 : -1;
        const double lineH = 5.5;
        double total = 0;
        for (const Callout* c : cs) total += lineH * static_cast<double>(c->lines.size()) + 3;
        // yazılar, okların hizasında; sığmazsa görünüş ortasına göre dağıt
        double nextY = std::max(p.Y(views[vi].y1) + 3, std::min(p.cy - total / 2, p.Y(cs.front()->ay)));
        for (const Callout* c : cs) {
          double ax = p.X(c->ax), ay = p.Y(c->ay);
          double ty = std::max(nextY + 4, ay);
          double w = 0;
          for (const auto& l : c->lines) w = std::max(w, TextW(l, kDimText));
          if (c->r > 0) {
            // ok çemberin yazıya bakan noktasına
            const double rr = p.s * c->r;
            const double dx = x0 - ax, dy = ty - ay;
            const double dl = std::hypot(dx, dy);
            if (dl > rr + 1e-6) {
              ax += dx / dl * rr;
              ay += dy / dl * rr;
            }
          }
          for (size_t k = 0; k < c->lines.size(); ++k) {
            out.Text(sd == 0 ? x0 + 1 : x0 - 1, ty - 1 + lineH * static_cast<double>(k), kDimText, 0, sd == 0 ? 0 : 2,
                     0, false, 0, c->lines[k]);
          }
          out.Line(kStyleThin, x0, ty, x0 + dirX * (w + 2), ty);
          out.Line(kStyleThin, x0, ty, ax, ay);
          out.Arrow(ax, ay, ax - x0, ay - ty);
          nextY = ty + lineH * static_cast<double>(c->lines.size() - 1) + 3;
        }
      }
    }
    // ---- Bölüm daireleri
    for (const PcdCircle& c : pcds) {
      const Placed& p = pl[c.view];
      out.Circle(kStyleCenter, p.X(c.cx), p.Y(c.cy), p.s * c.r);
    }

    // ---- Balonlar
    if (!balloons.empty()) {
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
