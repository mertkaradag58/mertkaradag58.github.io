#include "photo_cad.h"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <BRepTools.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESControl_Writer.hxx>
#include <Interface_Static.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <STEPControl_StepModelType.hxx>
#include <ShapeFix_Shape.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <Standard_Failure.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopTools_ListIteratorOfListOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp_Ax3.hxx>
#include <gp_Circ.hxx>
#include <gp_Pln.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>

namespace stepviewer {

bool DecodeSketch(const double* d, size_t n, Sketch& out) {
  out.clear();
  if (n < 1) return false;
  size_t i = 0;
  const int loops = static_cast<int>(d[i++]);
  for (int l = 0; l < loops; ++l) {
    if (i >= n) return false;
    SketchLoop loop;
    const int type = static_cast<int>(d[i++]);
    if (type == 1) {
      if (i + 3 > n) return false;
      loop.circle = true;
      loop.cx = d[i];
      loop.cy = d[i + 1];
      loop.r = d[i + 2];
      i += 3;
    } else if (type == 2) {
      if (i >= n) return false;
      const size_t pc = static_cast<size_t>(d[i++]);
      if (i + 3 * pc > n) return false;
      for (size_t k = 0; k < pc; ++k, i += 3) {
        loop.pts.push_back(d[i]);
        loop.pts.push_back(d[i + 1]);
        loop.bulge.push_back(d[i + 2]);
      }
    } else {
      if (i >= n) return false;
      const size_t pc = static_cast<size_t>(d[i++]);
      if (i + 2 * pc > n) return false;
      loop.pts.assign(d + i, d + i + 2 * pc);
      i += 2 * pc;
    }
    out.push_back(std::move(loop));
  }
  return !out.empty();
}

std::vector<HoleFeature> DecodeFeatures(const double* d, size_t n) {
  std::vector<HoleFeature> out;
  for (size_t i = 0; i + 7 <= n; i += 7) {
    HoleFeature f;
    f.depth = d[i];
    f.boreD = d[i + 1];
    f.boreDepth = d[i + 2];
    f.sinkD = d[i + 3];
    f.sinkAngle = d[i + 4] > 10 && d[i + 4] < 170 ? d[i + 4] : 90;
    f.tip = d[i + 5] > 0.5;
    f.thread = d[i + 6];
    out.push_back(f);
  }
  return out;
}

namespace {

// Bulge'lı kenarın yay merkezi ve yarıçapı.
void BulgeArc(double ax, double ay, double bx, double by, double b, double& cx, double& cy, double& r) {
  const double th = 4 * std::atan(b), c = std::hypot(bx - ax, by - ay);
  const double R = c / (2 * std::sin(th / 2)), h = R * std::cos(th / 2);
  cx = 0.5 * (ax + bx) - h * (by - ay) / c;
  cy = 0.5 * (ay + by) + h * (bx - ax) / c;
  r = std::fabs(R);
}

// Yayları kısa kirişlere bölerek düz çokgen (alan, kutu ve kesişme denetimi için).
std::vector<double> Flatten(const std::vector<double>& p, const std::vector<double>& b) {
  if (b.empty()) return p;
  std::vector<double> o;
  const size_t n = p.size() / 2;
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    o.push_back(p[2 * i]);
    o.push_back(p[2 * i + 1]);
    if (std::fabs(b[i]) < 1e-9 || std::hypot(p[2 * j] - p[2 * i], p[2 * j + 1] - p[2 * i + 1]) < 1e-9) continue;
    double cx, cy, r;
    BulgeArc(p[2 * i], p[2 * i + 1], p[2 * j], p[2 * j + 1], b[i], cx, cy, r);
    const double th = 4 * std::atan(b[i]), t0 = std::atan2(p[2 * i + 1] - cy, p[2 * i] - cx);
    const int k = std::max(2, static_cast<int>(std::ceil(std::fabs(th) / (M_PI / 36))));
    for (int q = 1; q < k; ++q) {
      o.push_back(cx + r * std::cos(t0 + th * q / k));
      o.push_back(cy + r * std::sin(t0 + th * q / k));
    }
  }
  return o;
}

// 2B taslağın yerleştirileceği düzlem: (u, v) -> origin + u*U + v*V
struct Placement {
  gp_Pnt origin;
  gp_Dir u, v;
  gp_Pnt Map(double a, double b) const {
    return gp_Pnt(origin.X() + a * u.X() + b * v.X(), origin.Y() + a * u.Y() + b * v.Y(),
                  origin.Z() + a * u.Z() + b * v.Z());
  }
  gp_Dir Normal() const { return u.Crossed(v); }
  gp_Ax3 Axes() const { return gp_Ax3(origin, Normal(), u); }
};

struct Box2 {
  double minX = std::numeric_limits<double>::max(), minY = minX;
  double maxX = -std::numeric_limits<double>::max(), maxY = maxX;
  void Add(double x, double y) {
    minX = std::min(minX, x);
    maxX = std::max(maxX, x);
    minY = std::min(minY, y);
    maxY = std::max(maxY, y);
  }
  bool Valid() const { return maxX > minX && maxY > minY; }
};

Box2 OuterBox(const Sketch& s) {
  Box2 b;
  if (s.empty()) return b;
  const SketchLoop& o = s.front();
  if (o.circle) {
    b.Add(o.cx - o.r, o.cy - o.r);
    b.Add(o.cx + o.r, o.cy + o.r);
  } else {
    const std::vector<double> p = Flatten(o.pts, o.bulge);
    for (size_t i = 0; i + 1 < p.size(); i += 2) b.Add(p[i], p[i + 1]);
  }
  return b;
}

// Taslağı dış kutusunun sol alt köşesi (0, 0) olacak şekilde kaydırır.
Sketch Normalized(const Sketch& s) {
  const Box2 b = OuterBox(s);
  Sketch r = s;
  for (SketchLoop& l : r) {
    if (l.circle) {
      l.cx -= b.minX;
      l.cy -= b.minY;
    } else {
      for (size_t i = 0; i + 1 < l.pts.size(); i += 2) {
        l.pts[i] -= b.minX;
        l.pts[i + 1] -= b.minY;
      }
    }
  }
  return r;
}

double SignedArea(const std::vector<double>& p) {
  const size_t n = p.size() / 2;
  double a = 0;
  for (size_t i = 0; i < n; ++i) {
    const size_t j = (i + 1) % n;
    a += p[2 * i] * p[2 * j + 1] - p[2 * j] * p[2 * i + 1];
  }
  return a / 2;
}

// Ardışık çakışan noktaları atar; ccw istenen yöne çevirir (bulge varsa birlikte).
std::vector<double> CleanPolygon(const std::vector<double>& in, bool ccw, std::vector<double>* bulge) {
  std::vector<double> p, b;
  const bool arcs = bulge != nullptr && bulge->size() * 2 == in.size();
  const double eps = 1e-4;
  for (size_t i = 0; i + 1 < in.size(); i += 2) {
    const double bi = arcs ? (*bulge)[i / 2] : 0;
    if (!p.empty() && std::hypot(in[i] - p[p.size() - 2], in[i + 1] - p.back()) < eps) {
      b.back() = bi;
      continue;
    }
    p.push_back(in[i]);
    p.push_back(in[i + 1]);
    b.push_back(bi);
  }
  while (p.size() >= 4 && std::hypot(p[0] - p[p.size() - 2], p[1] - p.back()) < eps) {
    p.pop_back();
    p.pop_back();
    b.pop_back();
  }
  const bool curved = std::any_of(b.begin(), b.end(), [](double v) { return std::fabs(v) > 1e-6; });
  if (p.size() < (curved ? 4u : 6u)) return {};
  if ((SignedArea(Flatten(p, b)) > 0) != ccw) {
    std::vector<double> r, rb;
    const size_t n = p.size() / 2;
    for (size_t k = 0; k < n; ++k) {
      const size_t i = n - 1 - k;
      r.push_back(p[2 * i]);
      r.push_back(p[2 * i + 1]);
      rb.push_back(-b[(i + n - 1) % n]);  // ters dolaşımda i -> i-1 kenarı
    }
    p.swap(r);
    b.swap(rb);
  }
  if (bulge != nullptr) *bulge = curved ? b : std::vector<double>();
  return p;
}

// Bitişik olmayan kenarlar kesişiyor mu (kendini kesen kontur)?
bool SelfIntersects(const std::vector<double>& p) {
  const size_t n = p.size() / 2;
  auto cross = [](double ax, double ay, double bx, double by, double cx, double cy) {
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
  };
  for (size_t i = 0; i < n; ++i) {
    const size_t i2 = (i + 1) % n;
    for (size_t j = i + 1; j < n; ++j) {
      const size_t j2 = (j + 1) % n;
      if (j == i2 || j2 == i) continue;
      const double d1 = cross(p[2 * i], p[2 * i + 1], p[2 * i2], p[2 * i2 + 1], p[2 * j], p[2 * j + 1]);
      const double d2 = cross(p[2 * i], p[2 * i + 1], p[2 * i2], p[2 * i2 + 1], p[2 * j2], p[2 * j2 + 1]);
      const double d3 = cross(p[2 * j], p[2 * j + 1], p[2 * j2], p[2 * j2 + 1], p[2 * i], p[2 * i + 1]);
      const double d4 = cross(p[2 * j], p[2 * j + 1], p[2 * j2], p[2 * j2 + 1], p[2 * i2], p[2 * i2 + 1]);
      if (((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) && ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0)))
        return true;
    }
  }
  return false;
}

bool MakeLoopWire(const SketchLoop& l, const Placement& pl, bool outer, TopoDS_Wire& wire) {
  if (l.circle) {
    if (l.r <= 1e-3) return false;
    // Dış döngü düzlem normaline göre saat yönü tersi, delik saat yönü.
    gp_Circ c(gp_Ax2(pl.Map(l.cx, l.cy), pl.Normal(), pl.u), l.r);
    TopoDS_Edge e = BRepBuilderAPI_MakeEdge(c);
    BRepBuilderAPI_MakeWire mw(e);
    if (!mw.IsDone()) return false;
    wire = mw.Wire();
    if (!outer) wire.Reverse();
    return true;
  }
  std::vector<double> bulge = l.bulge;
  const std::vector<double> p = CleanPolygon(l.pts, outer, &bulge);
  if (p.empty() || SelfIntersects(Flatten(p, bulge))) return false;
  if (!bulge.empty()) {
    BRepBuilderAPI_MakeWire mw;
    const size_t n = p.size() / 2;
    std::vector<TopoDS_Vertex> vs(n);
    BRep_Builder bb;
    for (size_t i = 0; i < n; ++i) bb.MakeVertex(vs[i], pl.Map(p[2 * i], p[2 * i + 1]), 1e-5);
    for (size_t i = 0; i < n; ++i) {
      const size_t j = (i + 1) % n;
      if (std::fabs(bulge[i]) < 1e-6) {
        BRepBuilderAPI_MakeEdge me(vs[i], vs[j]);
        if (!me.IsDone()) return false;
        mw.Add(me.Edge());
        continue;
      }
      double cx, cy, r;
      BulgeArc(p[2 * i], p[2 * i + 1], p[2 * j], p[2 * j + 1], bulge[i], cx, cy, r);
      const gp_Dir axis = bulge[i] > 0 ? pl.Normal() : -pl.Normal();
      BRepBuilderAPI_MakeEdge me(gp_Circ(gp_Ax2(pl.Map(cx, cy), axis, pl.u), r), vs[i], vs[j]);
      if (!me.IsDone()) return false;
      mw.Add(me.Edge());
    }
    if (!mw.IsDone()) return false;
    wire = mw.Wire();
    return true;
  }
  BRepBuilderAPI_MakePolygon poly;
  for (size_t i = 0; i + 1 < p.size(); i += 2) poly.Add(pl.Map(p[i], p[i + 1]));
  poly.Close();
  if (!poly.IsDone()) return false;
  wire = poly.Wire();
  return true;
}

// Taslaktan düzlemsel yüz. Delikler dış konturun içinde varsayılır.
bool MakeSketchFace(const Sketch& s, const Placement& pl, bool withHoles, TopoDS_Face& face,
                    std::string& error) {
  TopoDS_Wire outer;
  if (s.empty() || !MakeLoopWire(s.front(), pl, true, outer)) {
    error = (!s.empty() && !s.front().circle && s.front().pts.size() >= 6) ? "bad_profile" : "open_profile";
    return false;
  }
  BRepBuilderAPI_MakeFace mf(gp_Pln(pl.Axes()), outer);
  if (!mf.IsDone()) {
    error = "bad_profile";
    return false;
  }
  if (withHoles) {
    for (size_t i = 1; i < s.size(); ++i) {
      TopoDS_Wire w;
      if (MakeLoopWire(s[i], pl, false, w)) mf.Add(w);
    }
  }
  face = mf.Face();
  if (!BRepCheck_Analyzer(face).IsValid()) {
    ShapeFix_Shape fix(face);
    fix.Perform();
    TopExp_Explorer ex(fix.Shape(), TopAbs_FACE);
    if (!ex.More()) {
      error = "bad_profile";
      return false;
    }
    face = TopoDS::Face(ex.Current());
    if (!BRepCheck_Analyzer(face).IsValid()) {
      error = "bad_profile";  // kendini kesen kontur
      return false;
    }
  }
  return true;
}

TopoDS_Shape Prism(const TopoDS_Face& f, const gp_Vec& v) {
  BRepPrimAPI_MakePrism mp(f, v);
  mp.Build();
  return mp.IsDone() ? mp.Shape() : TopoDS_Shape();
}

// Kör delik, fatura, havşa ve cep için oyma katıları (üst yüz z = h).
void AddHoleTools(const SketchLoop& l, const HoleFeature& f, double h, TopTools_ListOfShape& tools) {
  const bool blind = f.depth > 0 && f.depth < h - 1e-6;
  const double up = 1.0;  // üst yüzden taşma: eş düzlemli yüzlerden kaçınır
  if (!l.circle) {
    if (!blind) return;
    Placement p{gp_Pnt(0, 0, h - f.depth), gp::DX(), gp::DY()};
    Sketch s(1, l);
    TopoDS_Face face;
    std::string err;
    if (!MakeSketchFace(s, p, false, face, err)) return;
    const TopoDS_Shape t = Prism(face, gp_Vec(0, 0, f.depth + up));
    if (!t.IsNull()) tools.Append(t);
    return;
  }
  if (l.r <= 1e-3) return;
  auto cyl = [&](double r, double depth) {
    const gp_Ax2 ax(gp_Pnt(l.cx, l.cy, h + up), -gp::DZ());
    BRepPrimAPI_MakeCylinder mk(ax, r, depth + up);
    mk.Build();
    if (mk.IsDone()) tools.Append(mk.Shape());
  };
  if (blind) {
    cyl(l.r, f.depth);
    const double tip = l.r / std::tan(59.0 * M_PI / 180.0);
    if (f.tip && f.depth + tip < h - 1e-3) {
      BRepPrimAPI_MakeCone mk(gp_Ax2(gp_Pnt(l.cx, l.cy, h - f.depth), -gp::DZ()), l.r, 0, tip);
      mk.Build();
      if (mk.IsDone()) tools.Append(mk.Shape());
    }
  }
  if (f.boreD > 2 * l.r + 1e-3 && f.boreDepth > 0) cyl(0.5 * f.boreD, std::min(f.boreDepth, h));
  if (f.sinkD > 2 * l.r + 1e-3) {
    const double t = std::tan(0.5 * f.sinkAngle * M_PI / 180.0);
    double r1 = 0.5 * f.sinkD, r0 = l.r, dz = (r1 - r0) / t;
    if (dz > h) {  // saca havşa: koni saç kalınlığında kesilir
      dz = h;
      r0 = r1 - dz * t;
    }
    // Koni üst yüzden biraz yukarı uzatılır (aynı açıyla)
    BRepPrimAPI_MakeCone mk(gp_Ax2(gp_Pnt(l.cx, l.cy, h + up), -gp::DZ()), r1 + up * t, r0, dz + up);
    mk.Build();
    if (mk.IsDone()) tools.Append(mk.Shape());
  }
}

bool WriteStep(const TopoDS_Shape& shape, const std::string& path, const std::string& name) {
  Handle(TDocStd_Document) doc = new TDocStd_Document("BinXCAF");
  Handle(XCAFDoc_ShapeTool) tool = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
  TDF_Label label = tool->AddShape(shape, false);
  TDataStd_Name::Set(label, TCollection_ExtendedString(name.c_str(), true));
  Interface_Static::SetCVal("write.step.unit", "MM");
  Interface_Static::SetIVal("write.step.schema", 4);  // AP214
  STEPCAFControl_Writer w;
  if (!w.Transfer(doc, STEPControl_AsIs)) return false;
  return w.Write(path.c_str()) == IFSelect_RetDone;
}

// Yüzleri birleştirir, hacim ve ölçüyü okur, STEP + IGES + BREP yazar.
PhotoCadResult Finish(TopoDS_Shape shape, const std::string& outPath, const std::string& name) {
  PhotoCadResult res;
  if (shape.IsNull()) {
    res.error = "build_failed";
    return res;
  }
  // Çokgen kenarlardan oluşan eş düzlemli yüzleri birleştir (daha temiz STEP).
  try {
    ShapeUpgrade_UnifySameDomain unify(shape, true, true, true);
    unify.Build();
    if (!unify.Shape().IsNull() && BRepCheck_Analyzer(unify.Shape()).IsValid())
      shape = unify.Shape();
  } catch (const Standard_Failure&) {
  }

  GProp_GProps props;
  BRepGProp::VolumeProperties(shape, props);
  res.volume = std::fabs(props.Mass());
  if (res.volume < 1e-6) {
    res.error = "empty_result";
    return res;
  }
  Bnd_Box box;
  BRepBndLib::Add(shape, box);
  if (!box.IsVoid()) {
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    res.size[0] = x1 - x0;
    res.size[1] = y1 - y0;
    res.size[2] = z1 - z0;
  }
  if (!WriteStep(shape, outPath, name)) {
    res.error = "write_failed";
    return res;
  }
  // Aynı adla IGES ve BREP kopyaları (kaydetme seçenekleri için); hata olursa yok sayılır.
  const size_t dot = outPath.find_last_of('.');
  const std::string base = dot == std::string::npos ? outPath : outPath.substr(0, dot);
  try {
    IGESControl_Writer iges("MM", 1);  // 1 = BRep (katı) modu
    if (iges.AddShape(shape)) {
      iges.ComputeModel();
      iges.Write((base + ".igs").c_str());
    }
    BRepTools::Write(shape, (base + ".brep").c_str());
  } catch (const Standard_Failure&) {
  }
  res.ok = true;
  return res;
}

// Görünüşün yerel ekseni: x = u, y = v, z = kameraya doğru (0 .. L). back: karşı yüzden.
gp_Trsf ViewFrame(int view, const double* size, bool back) {
  gp_Trsf t;
  if (view == 0) t.SetValues(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0);
  if (view == 1) t.SetValues(1, 0, 0, 0, 0, 0, -1, size[1], 0, 1, 0, 0);
  if (view == 2) t.SetValues(0, 0, -1, size[0], -1, 0, 0, size[1], 0, 1, 0, 0);
  if (!back) return t;
  gp_Trsf m;
  const double L = view == 0 ? size[2] : (view == 1 ? size[1] : size[0]);
  m.SetMirror(gp_Ax2(gp_Pnt(0, 0, L / 2), gp::DZ()));
  return t * m;
}

TopoDS_Shape Moved(const TopoDS_Shape& s, const gp_Trsf& t) {
  BRepBuilderAPI_Transform tr(s, t, true);
  return tr.IsDone() ? tr.Shape() : TopoDS_Shape();
}

TopoDS_Shape OneSolid(const TopoDS_Shape& s) {
  TopExp_Explorer sx(s, TopAbs_SOLID);
  if (!sx.More()) return TopoDS_Shape();
  const TopoDS_Shape one = sx.Current();
  sx.Next();
  return sx.More() ? s : one;
}

double VolumeOf(const TopoDS_Shape& s) {
  GProp_GProps p;
  BRepGProp::VolumeProperties(s, p);
  return std::fabs(p.Mass());
}

template <class Op>
TopoDS_Shape Boolean(const TopoDS_Shape& a, const TopTools_ListOfShape& tools, double fuzzy) {
  TopTools_ListOfShape args;
  args.Append(a);
  Op op;
  op.SetArguments(args);
  op.SetTools(tools);
  op.SetFuzzyValue(fuzzy);
  op.Build();
  return op.IsDone() ? op.Shape() : TopoDS_Shape();
}

// Çokgenin u = sabit (ya da v = sabit) çizgisindeki iç aralıkları.
std::vector<std::pair<double, double>> Spans(const SketchLoop& l, bool atU, double at) {
  std::vector<double> x;
  if (l.circle) {
    const double c = atU ? l.cx : l.cy, o = atU ? l.cy : l.cx, h = l.r * l.r - (at - c) * (at - c);
    if (h <= 0) return {};
    return {{o - std::sqrt(h), o + std::sqrt(h)}};
  }
  const std::vector<double> p = Flatten(l.pts, l.bulge);
  const size_t n = p.size() / 2;
  const int a = atU ? 1 : 0, b = 1 - a;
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

// (u, v) noktasında kameraya en yakın yüzün derinliği (yerel z; back ise karşı yüzden).
double SurfaceAt(const ViewsInput& in, int view, double u, double v) {
  const double W = in.size[0], D = in.size[1], Z = in.size[2];
  const double L = view == 0 ? Z : (view == 1 ? D : W);
  std::vector<std::pair<double, double>> a{{0, L}}, b{{0, L}};
  auto flip = [&](std::vector<std::pair<double, double>> s) {
    for (auto& q : s) q = {L - q.second, L - q.first};
    return s;
  };
  if (view == 0) {
    if (!in.view[1].empty()) a = Spans(in.view[1][0], true, u);
    if (!in.view[2].empty()) b = Spans(in.view[2][0], true, D - v);
  } else if (view == 1) {  // z = D - Y
    if (!in.view[0].empty()) a = flip(Spans(in.view[0][0], true, u));
    if (!in.view[2].empty()) b = Spans(in.view[2][0], false, v);
  } else {  // z = W - X
    if (!in.view[0].empty()) a = flip(Spans(in.view[0][0], false, D - u));
    if (!in.view[1].empty()) b = flip(Spans(in.view[1][0], false, v));
  }
  double top = -1, low = 1e18;
  for (const auto& p : a)
    for (const auto& q : b) {
      double lo = std::max(p.first, q.first), hi = std::min(p.second, q.second);
      if (hi - lo < 1e-3) continue;
      // Yuvarlatılan / kaldırılan çıkıntının dışında kalan nokta
      for (const ViewBlock& k : in.blocks) {
        if (k.view != view || k.state == 0 || u < k.u0 || u > k.u1 || v < k.v0 || v > k.v1) continue;
        const bool out = k.state == 2 || std::hypot(u - 0.5 * (k.u0 + k.u1), v - 0.5 * (k.v0 + k.v1)) > 0.25 * (k.u1 - k.u0 + k.v1 - k.v0);
        if (out && std::fabs(hi - k.h1) < 0.5) hi = k.h0;
        if (out && std::fabs(lo - k.h0) < 0.5 && k.h0 < 0.5) lo = k.h1;
      }
      if (hi - lo < 1e-3) continue;
      top = std::max(top, hi);
      low = std::min(low, lo);
    }
  if (top < 0) return L;
  return in.back[view] ? L - low : top;
}

// Görünüşteki deliklerin oyma katıları, parça eksenlerinde.
void ViewTools(const ViewsInput& in, int view, const gp_Trsf& frame, double L, const std::function<double(double, double)>& surface,
               TopTools_ListOfShape& tools) {
  const Sketch& s = in.view[view];
  for (size_t i = 1; i < s.size(); ++i) {
    const HoleFeature f = i < in.features[view].size() ? in.features[view][i] : HoleFeature();
    double cu = s[i].cx, cv = s[i].cy;
    if (!s[i].circle) {
      Sketch one(1, s[i]);
      const Box2 b = OuterBox(one);
      cu = 0.5 * (b.minX + b.maxX), cv = 0.5 * (b.minY + b.maxY);
    }
    const double h = surface(cu, cv);
    TopTools_ListOfShape local;
    AddHoleTools(s[i], f, h, local);
    if (!(f.depth > 0 && f.depth < h - 1e-6)) {  // boydan boya
      Sketch one(1, s[i]);
      TopoDS_Face face;
      std::string err;
      if (MakeSketchFace(one, Placement{gp_Pnt(0, 0, -1), gp::DX(), gp::DY()}, false, face, err)) {
        const TopoDS_Shape t = Prism(face, gp_Vec(0, 0, L + 2));
        if (!t.IsNull()) local.Append(t);
      }
    }
    for (TopTools_ListIteratorOfListOfShape it(local); it.More(); it.Next()) {
      const TopoDS_Shape t = Moved(it.Value(), frame);
      if (!t.IsNull()) tools.Append(t);
    }
  }
}

}  // namespace

PhotoCadResult BuildPhotoSolid(PhotoCadMode mode, const Sketch& aIn, const Sketch& bIn,
                               double param, int axis, const std::string& outPath,
                               const std::string& name, const Sketch& cIn, int flags,
                               const std::vector<HoleFeature>& features) {
  PhotoCadResult res;
  try {
    const Sketch a = Normalized(aIn);
    const Box2 ba = OuterBox(a);
    if (!ba.Valid()) {
      res.error = "open_profile";
      return res;
    }
    TopoDS_Shape shape;
    std::string err;

    if (mode == PhotoCadMode::Extrude) {
      if (param <= 0) {
        res.error = "bad_param";
        return res;
      }
      Placement top{gp_Pnt(0, 0, 0), gp::DX(), gp::DY()};
      TopoDS_Face f;
      // Boydan boya olanlar yüzün deliği; kör delik ve cepler sonradan oyulur
      Sketch through;
      for (size_t i = 0; i < a.size(); ++i) {
        const double d = i < features.size() ? features[i].depth : 0;
        if (i == 0 || d <= 0 || d >= param - 1e-6) through.push_back(a[i]);
      }
      if (!MakeSketchFace(through, top, true, f, err)) {
        res.error = err;
        return res;
      }
      shape = Prism(f, gp_Vec(0, 0, param));
      TopTools_ListOfShape tools;
      for (size_t i = 1; i < a.size() && i < features.size(); ++i) AddHoleTools(a[i], features[i], param, tools);
      if (!tools.IsEmpty() && !shape.IsNull()) {
        TopTools_ListOfShape args;
        args.Append(shape);
        BRepAlgoAPI_Cut cut;
        cut.SetArguments(args);
        cut.SetTools(tools);
        cut.Build();
        if (!cut.IsDone()) {
          res.error = "build_failed";
          return res;
        }
        shape = cut.Shape();
        // Tek katılı bileşiği aç
        TopExp_Explorer sx(shape, TopAbs_SOLID);
        if (sx.More()) {
          const TopoDS_Shape one = sx.Current();
          sx.Next();
          if (!sx.More()) shape = one;
        }
      }
    } else if (mode == PhotoCadMode::TwoView) {
      const Sketch b = Normalized(bIn);
      const Box2 bb = OuterBox(b);
      if (!bb.Valid()) {
        res.error = "open_profile";
        return res;
      }
      // Üst görünüş: x sağa, resimde yukarı = arka (+y); kFlipTop ile resimde yukarı = ön.
      // Ön görünüş: x sağa, resimde yukarı = z. Yan görünüş: soldan bakışta resimde sağ = ön (-y).
      const Sketch c = cIn.empty() ? Sketch() : Normalized(cIn);
      const Box2 bc = OuterBox(c);
      const bool hasSide = bc.Valid();
      const double depthTop = ba.maxY - ba.minY, height = bb.maxY - bb.minY;
      const double depth = hasSide ? std::max(depthTop, bc.maxX - bc.minX) : depthTop;
      const double width = std::max(ba.maxX - ba.minX, bb.maxX - bb.minX);
      Placement top = (flags & kFlipTop) ? Placement{gp_Pnt(0, depthTop, -1), gp::DX(), -gp::DY()}
                                         : Placement{gp_Pnt(0, 0, -1), gp::DX(), gp::DY()};
      Placement front{gp_Pnt(0, -1, 0), gp::DX(), gp::DZ()};
      TopoDS_Face fa, fb;
      if (!MakeSketchFace(a, top, true, fa, err) || !MakeSketchFace(b, front, true, fb, err)) {
        res.error = err;
        return res;
      }
      TopoDS_Shape pa = Prism(fa, gp_Vec(0, 0, height + 2));
      TopoDS_Shape pb = Prism(fb, gp_Vec(0, depth + 2, 0));
      if (pa.IsNull() || pb.IsNull()) {
        res.error = "build_failed";
        return res;
      }
      if (hasSide) {
        const double ds = bc.maxX - bc.minX;
        Placement side = (flags & kSideRight) ? Placement{gp_Pnt(-1, 0, 0), gp::DY(), gp::DZ()}
                                              : Placement{gp_Pnt(-1, ds, 0), -gp::DY(), gp::DZ()};
        TopoDS_Face fc;
        if (!MakeSketchFace(c, side, true, fc, err)) {
          res.error = err;
          return res;
        }
        TopoDS_Shape pc = Prism(fc, gp_Vec(width + 2, 0, 0));
        if (pc.IsNull()) {
          res.error = "build_failed";
          return res;
        }
        BRepAlgoAPI_Common c1(pa, pc);
        if (!c1.IsDone()) {
          res.error = "build_failed";
          return res;
        }
        pa = c1.Shape();
      }
      BRepAlgoAPI_Common common(pa, pb);
      if (!common.IsDone()) {
        res.error = "build_failed";
        return res;
      }
      shape = common.Shape();
    } else {
      // Döndürme: yan görünüş XZ düzleminde; yatay eksen = X yönü, dikey eksen = Z yönü.
      Placement side{gp_Pnt(0, 0, 0), gp::DX(), gp::DZ()};
      TopoDS_Face f;
      if (!MakeSketchFace(a, side, false, f, err)) {
        res.error = err;
        return res;
      }
      const double cu = (ba.minX + ba.maxX) / 2, cv = (ba.minY + ba.maxY) / 2;
      const double m = 1.0;
      Sketch half(1);
      if (axis == 0) {
        half[0].pts = {ba.minX - m, cv, ba.maxX + m, cv, ba.maxX + m, ba.maxY + m,
                       ba.minX - m, ba.maxY + m};
      } else {
        half[0].pts = {cu, ba.minY - m, ba.maxX + m, ba.minY - m, ba.maxX + m, ba.maxY + m,
                       cu, ba.maxY + m};
      }
      TopoDS_Face hf;
      if (!MakeSketchFace(half, side, false, hf, err)) {
        res.error = "build_failed";
        return res;
      }
      BRepAlgoAPI_Common common(f, hf);
      if (!common.IsDone()) {
        res.error = "build_failed";
        return res;
      }
      const gp_Ax1 ax = axis == 0 ? gp_Ax1(gp_Pnt(0, 0, cv), gp::DX())
                                  : gp_Ax1(gp_Pnt(cu, 0, 0), gp::DZ());
      BRep_Builder builder;
      TopoDS_Compound comp;
      builder.MakeCompound(comp);
      int solids = 0;
      for (TopExp_Explorer ex(common.Shape(), TopAbs_FACE); ex.More(); ex.Next()) {
        BRepPrimAPI_MakeRevol rev(ex.Current(), ax, 2 * M_PI);
        rev.Build();
        if (!rev.IsDone()) continue;
        builder.Add(comp, rev.Shape());
        ++solids;
      }
      if (solids == 0) {
        res.error = "build_failed";
        return res;
      }
      shape = solids == 1 ? TopoDS_Shape(TopoDS_Iterator(comp).Value()) : TopoDS_Shape(comp);
    }

    return Finish(shape, outPath, name);
  } catch (const Standard_Failure& e) {
    res.error = std::string("build_failed");
  } catch (const std::exception&) {
    res.error = "build_failed";
  }
  return res;
}

PhotoCadResult BuildViewsSolid(const ViewsInput& in, const std::string& outPath, const std::string& name) {
  PhotoCadResult res;
  const double W = in.size[0], D = in.size[1], Z = in.size[2];
  if (!(W > 0.1 && D > 0.1 && Z > 0.1)) {
    res.error = "bad_param";
    return res;
  }
  try {
    std::string err;
    TopoDS_Shape shape;
    TopTools_ListOfShape tools;
    if (!in.profile.empty()) {
      // Döner parça: yarım profil X ekseni çevresinde döndürülür
      Sketch half(1);
      std::vector<double>&p = half[0].pts, &bg = half[0].bulge;
      const size_t pn = in.profile.size() / 3;
      if (pn < 2) {
        res.error = "bad_profile";
        return res;
      }
      p = {in.profile[0], 0};
      bg = {0};
      for (size_t i = 0; i < pn; ++i) {
        p.push_back(in.profile[3 * i]), p.push_back(std::max(0.0, in.profile[3 * i + 1]));
        bg.push_back(i + 1 < pn ? in.profile[3 * i + 2] : 0);
      }
      p.push_back(in.profile[3 * pn - 3]), p.push_back(0);
      bg.push_back(0);
      const std::vector<double> fine = Flatten(p, bg);
      TopoDS_Face f;
      if (!MakeSketchFace(half, Placement{gp_Pnt(0, D / 2, Z / 2), gp::DX(), gp::DZ()}, false, f, err)) {
        res.error = err;
        return res;
      }
      BRepPrimAPI_MakeRevol rev(f, gp_Ax1(gp_Pnt(0, D / 2, Z / 2), gp::DX()), 2 * M_PI);
      rev.Build();
      if (!rev.IsDone()) {
        res.error = "build_failed";
        return res;
      }
      shape = rev.Shape();
      // Uçtan görünüş: sağ uçtan bakış u = Y, v = Z, kameraya doğru X
      gp_Trsf end;
      end.SetValues(0, 0, 1, 0, 1, 0, 0, 0, 0, 1, 0, 0);
      if (in.back[0]) end.SetValues(0, 0, -1, W, -1, 0, 0, D, 0, 1, 0, 0);
      auto radius = [&](double x) {
        double r = 0;
        for (size_t i = 0; i + 3 < fine.size(); i += 2) {
          const double a = fine[i], b = fine[i + 2];
          if (x < std::min(a, b) - 1e-9 || x > std::max(a, b) + 1e-9) continue;
          const double t = std::fabs(b - a) < 1e-9 ? (fine[i + 1] > fine[i + 3] ? 0 : 1) : (x - a) / (b - a);
          r = std::max(r, fine[i + 1] + t * (fine[i + 3] - fine[i + 1]));
        }
        return r;
      };
      ViewTools(in, 0, end, W, [&](double u, double v) {
        // Bu yarıçapta uca en yakın yüz
        const double rho = std::hypot(u - D / 2, v - Z / 2);
        for (int i = 0; i <= 2000; ++i) {
          const double x = in.back[0] ? W * i / 2000 : W - W * i / 2000;
          if (radius(x) > rho + 1e-6) return in.back[0] ? W - x : x;
        }
        return W;
      }, tools);
      ViewTools(in, 1, ViewFrame(1, in.size, in.back[1]), D, [&](double u, double) { return D / 2 + radius(u); }, tools);
    } else {
      if (in.view[0].empty() || in.view[1].empty()) {
        res.error = "open_profile";
        return res;
      }
      const double len[3] = {Z, D, W};
      for (int v = 0; v < 3; ++v) {
        if (in.view[v].empty()) continue;
        TopoDS_Face f;
        if (!MakeSketchFace(in.view[v], Placement{gp_Pnt(0, 0, -1), gp::DX(), gp::DY()}, false, f, err)) {
          res.error = err;
          return res;
        }
        const TopoDS_Shape p = Moved(Prism(f, gp_Vec(0, 0, len[v] + 2)), ViewFrame(v, in.size, false));
        if (p.IsNull()) {
          res.error = "build_failed";
          return res;
        }
        if (shape.IsNull()) {
          shape = p;
          continue;
        }
        TopTools_ListOfShape t;
        t.Append(p);
        shape = Boolean<BRepAlgoAPI_Common>(shape, t, 0);
        if (shape.IsNull()) {
          res.error = "build_failed";
          return res;
        }
      }
      if (in.hullVolume > 0 && std::fabs(VolumeOf(shape) - in.hullVolume) > 0.05 * in.hullVolume) {
        res.error = "build_failed";
        return res;
      }
      // Yuvarlak ya da olmayan çıkıntılar: köşeli hali kesilir, silindiri eklenir
      TopTools_ListOfShape cut, add;
      for (const ViewBlock& b : in.blocks) {
        if (b.state == 0) continue;
        const gp_Trsf fr = ViewFrame(b.view, in.size, false);
        const double du = b.u1 - b.u0, dv = b.v1 - b.v0, dh = b.h1 - b.h0;
        if (du < 0.1 || dv < 0.1 || dh < 0.1) continue;
        BRepPrimAPI_MakeBox box(gp_Pnt(b.u0, b.v0, b.h0), du, dv, dh);
        cut.Append(Moved(box.Shape(), fr));
        if (b.state != 1) continue;
        BRepPrimAPI_MakeCylinder cyl(gp_Ax2(gp_Pnt(0.5 * (b.u0 + b.u1), 0.5 * (b.v0 + b.v1), b.h0), gp::DZ()), 0.25 * (du + dv), dh);
        add.Append(Moved(cyl.Shape(), fr));
      }
      if (!cut.IsEmpty()) {
        shape = Boolean<BRepAlgoAPI_Cut>(shape, cut, 1e-5);
        if (!shape.IsNull() && !add.IsEmpty()) {
          if (TopExp_Explorer(shape, TopAbs_SOLID).More()) {
            shape = Boolean<BRepAlgoAPI_Fuse>(shape, add, 1e-5);
          } else {  // parçanın tamamı yuvarlak
            shape = add.First();
            TopTools_ListOfShape rest = add;
            rest.RemoveFirst();
            if (!rest.IsEmpty()) shape = Boolean<BRepAlgoAPI_Fuse>(shape, rest, 1e-5);
          }
        }
        if (shape.IsNull()) {
          res.error = "build_failed";
          return res;
        }
      }
      for (int v = 0; v < 3; ++v)
        if (!in.view[v].empty())
          ViewTools(in, v, ViewFrame(v, in.size, in.back[v]), len[v], [&, v](double a, double b) { return SurfaceAt(in, v, a, b); }, tools);
    }
    if (!tools.IsEmpty()) {
      const TopoDS_Shape before = shape;
      shape = Boolean<BRepAlgoAPI_Cut>(shape, tools, 0);
      if (shape.IsNull() || !BRepCheck_Analyzer(shape).IsValid()) shape = Boolean<BRepAlgoAPI_Cut>(before, tools, 1e-4);
    }
    shape = shape.IsNull() ? shape : OneSolid(shape);
    if (shape.IsNull()) {
      res.error = "empty_result";
      return res;
    }
    return Finish(shape, outPath, name);
  } catch (const Standard_Failure&) {
    res.error = "build_failed";
  } catch (const std::exception&) {
    res.error = "build_failed";
  }
  return res;
}

bool WriteSketchDxf(const Sketch& in, const std::vector<HoleFeature>& features, const std::string& path) {
  if (in.empty()) return false;
  const Sketch s = Normalized(in);
  const Box2 box = OuterBox(s);
  if (!box.Valid()) return false;
  std::string o;
  char buf[96];
  auto code = [&](int c, const char* v) {
    std::snprintf(buf, sizeof buf, "%3d\r\n%s\r\n", c, v);
    o += buf;
  };
  auto num = [&](int c, double v) {
    std::snprintf(buf, sizeof buf, "%3d\r\n%.6f\r\n", c, std::fabs(v) < 5e-7 ? 0.0 : v);
    o += buf;
  };
  auto integer = [&](int c, int v) {
    std::snprintf(buf, sizeof buf, "%3d\r\n%6d\r\n", c, v);
    o += buf;
  };
  code(0, "SECTION");
  code(2, "HEADER");
  code(9, "$ACADVER");
  code(1, "AC1009");
  code(9, "$INSUNITS");
  integer(70, 4);
  code(9, "$MEASUREMENT");
  integer(70, 1);
  code(9, "$EXTMIN");
  num(10, box.minX);
  num(20, box.minY);
  num(30, 0);
  code(9, "$EXTMAX");
  num(10, box.maxX);
  num(20, box.maxY);
  num(30, 0);
  code(0, "ENDSEC");
  code(0, "SECTION");
  code(2, "TABLES");
  code(0, "TABLE");
  code(2, "LTYPE");
  integer(70, 1);
  code(0, "LTYPE");
  code(2, "CONTINUOUS");
  integer(70, 0);
  code(3, "Solid line");
  integer(72, 65);
  integer(73, 0);
  num(40, 0);
  code(0, "ENDTAB");
  code(0, "TABLE");
  code(2, "LAYER");
  integer(70, 3);
  const struct {
    const char* n;
    int c;
  } layers[] = {{"0", 7}, {"KESIM", 7}, {"ISARET", 1}};
  for (const auto& l : layers) {
    code(0, "LAYER");
    code(2, l.n);
    integer(70, 0);
    integer(62, l.c);
    code(6, "CONTINUOUS");
  }
  code(0, "ENDTAB");
  code(0, "ENDSEC");
  code(0, "SECTION");
  code(2, "ENTITIES");
  auto circle = [&](double x, double y, double r, const char* layer) {
    code(0, "CIRCLE");
    code(8, layer);
    num(10, x);
    num(20, y);
    num(30, 0);
    num(40, r);
  };
  for (size_t i = 0; i < s.size(); ++i) {
    const SketchLoop& l = s[i];
    const HoleFeature f = i < features.size() ? features[i] : HoleFeature();
    const char* layer = i > 0 && f.depth > 0 ? "ISARET" : "KESIM";
    if (l.circle) {
      circle(l.cx, l.cy, l.r, layer);
      if (i > 0) {
        if (f.boreD > 2 * l.r) circle(l.cx, l.cy, f.boreD / 2, "ISARET");
        if (f.sinkD > 2 * l.r) circle(l.cx, l.cy, f.sinkD / 2, "ISARET");
        if (f.thread > 2 * l.r) circle(l.cx, l.cy, f.thread / 2, "ISARET");
      }
      continue;
    }
    std::vector<double> b = l.bulge;
    const std::vector<double> p = CleanPolygon(l.pts, true, &b);
    if (p.empty()) return false;
    code(0, "POLYLINE");
    code(8, layer);
    integer(66, 1);
    num(10, 0);
    num(20, 0);
    num(30, 0);
    integer(70, 1);
    for (size_t k = 0; k + 1 < p.size(); k += 2) {
      code(0, "VERTEX");
      code(8, layer);
      num(10, p[k]);
      num(20, p[k + 1]);
      num(30, 0);
      if (!b.empty() && std::fabs(b[k / 2]) > 1e-9) num(42, b[k / 2]);
    }
    code(0, "SEQEND");
    code(8, layer);
  }
  code(0, "ENDSEC");
  code(0, "EOF");
  FILE* fp = std::fopen(path.c_str(), "wb");
  if (fp == nullptr) return false;
  const bool ok = std::fwrite(o.data(), 1, o.size(), fp) == o.size();
  return std::fclose(fp) == 0 && ok;
}

}  // namespace stepviewer
