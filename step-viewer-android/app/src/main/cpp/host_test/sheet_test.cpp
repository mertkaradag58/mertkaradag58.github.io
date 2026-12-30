// Teknik resim sayfası testi (masaüstü).
//   sheet_test --gen klasor             : örnek parça ve montaj STEP dosyaları üretir
//   sheet_test dosya.step cikti [--part i] [--assembly] [--bom] [--paper n] [--orient n]
//              [--nohidden] [--section 0|1|2] [--third]
// Çıktı: cikti.svg (çizim listesinin aynısı, Kotlin çiziminin eşdeğeri)
#include "../drawing_sheet.h"
#include "../step_mesher.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <gp_Pln.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp_Ax2.hxx>
#include <gp_Trsf.hxx>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

using namespace stepviewer;

static TopoDS_Shape Plate() {
  // köşeleri R8 yuvarlatılmış plaka
  TopoDS_Shape s = BRepPrimAPI_MakeBox(gp_Pnt(8, 0, 0), 104, 80, 15).Shape();
  s = BRepAlgoAPI_Fuse(s, BRepPrimAPI_MakeBox(gp_Pnt(0, 8, 0), 120, 64, 15).Shape()).Shape();
  const double cx[4] = {8, 112, 8, 112}, cy[4] = {8, 8, 72, 72};
  for (int i = 0; i < 4; ++i)
    s = BRepAlgoAPI_Fuse(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(cx[i], cy[i], 0), gp::DZ()), 8, 15).Shape()).Shape();
  const double hx[4] = {12, 108, 12, 108}, hy[4] = {12, 12, 68, 68};
  for (int i = 0; i < 4; ++i) {
    s = BRepAlgoAPI_Cut(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(hx[i], hy[i], -1), gp::DZ()), 4, 20).Shape()).Shape();
  }
  // havşalı orta delik
  s = BRepAlgoAPI_Cut(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(60, 40, -1), gp::DZ()), 6.5, 20).Shape()).Shape();
  s = BRepAlgoAPI_Cut(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(60, 40, 9), gp::DZ()), 11, 10).Shape()).Shape();
  // yan kör delik
  s = BRepAlgoAPI_Cut(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(-1, 40, 7.5), gp::DX()), 3, 31).Shape()).Shape();
  // basamak
  s = BRepAlgoAPI_Cut(s, BRepPrimAPI_MakeBox(gp_Pnt(80, -1, 10), 50, 20, 10).Shape()).Shape();
  return s;
}

static TopoDS_Shape Shaft() {
  TopoDS_Shape s = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp::DX()), 15, 40).Shape();
  s = BRepAlgoAPI_Fuse(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(40, 0, 0), gp::DX()), 10, 60).Shape()).Shape();
  s = BRepAlgoAPI_Fuse(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(100, 0, 0), gp::DX()), 8, 30).Shape()).Shape();
  s = BRepAlgoAPI_Cut(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(-1, 0, 0), gp::DX()), 4, 21).Shape()).Shape();
  return s;
}


static TopoDS_Shape Housing() {
  auto cylY = [](double x, double y, double z, double r, double h) {
    return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, z), gp::DY()), r, h).Shape();
  };
  auto cylX = [](double x, double y, double z, double r, double h) {
    return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, z), gp::DX()), r, h).Shape();
  };
  auto cylZ = [](double x, double y, double z, double r, double h) {
    return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, z), gp::DZ()), r, h).Shape();
  };
  TopoDS_Shape s = cylY(350, 0, 280, 200, 410);
  s = BRepAlgoAPI_Fuse(s, BRepPrimAPI_MakeBox(gp_Pnt(120, 0, 0), 460, 410, 120).Shape()).Shape();
  s = BRepAlgoAPI_Fuse(s, cylX(0, 205, 280, 60, 200)).Shape();
  s = BRepAlgoAPI_Fuse(s, cylX(500, 205, 280, 60, 200)).Shape();
  s = BRepAlgoAPI_Fuse(s, BRepPrimAPI_MakeBox(gp_Pnt(250, 100, 440), 200, 210, 60).Shape()).Shape();
  s = BRepAlgoAPI_Cut(s, cylY(350, -1, 280, 150, 412)).Shape();
  s = BRepAlgoAPI_Cut(s, cylX(-1, 205, 280, 25.5, 702)).Shape();
  const double fx[] = {160, 540, 160, 540}, fy[] = {40, 40, 370, 370};
  for (int i = 0; i < 4; ++i) s = BRepAlgoAPI_Cut(s, cylZ(fx[i], fy[i], -1, 7, 41)).Shape();
  for (double y : {150.0, 260.0}) s = BRepAlgoAPI_Cut(s, cylZ(350, y, 467.25, 5.1, 40)).Shape();
  for (int i = 0; i < 4; ++i) {
    const double a = M_PI / 4 + i * M_PI / 2;
    s = BRepAlgoAPI_Cut(s, cylY(350 + 175 * std::cos(a), -1, 280 + 175 * std::sin(a), 5.1, 21)).Shape();
  }
  return s;
}

static TopoDS_Shape CylOf(double x, double y, double z, const gp_Dir& d, double r, double h) {
  return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, z), d), r, h).Shape();
}
static TopoDS_Shape BoxOf(double x, double y, double z, double a, double b, double c) {
  return BRepPrimAPI_MakeBox(gp_Pnt(x, y, z), a, b, c).Shape();
}

// Göbekli flanş: 6 delik bölüm dairesinde, konik havşa, pah
static TopoDS_Shape Flange() {
  TopoDS_Shape s = CylOf(0, 0, 0, gp::DY(), 60, 14);
  s = BRepAlgoAPI_Fuse(s, CylOf(0, 14, 0, gp::DY(), 30, 22)).Shape();
  s = BRepAlgoAPI_Fuse(s, BRepPrimAPI_MakeCone(gp_Ax2(gp_Pnt(0, 36, 0), gp::DY()), 30, 28, 2).Shape()).Shape();
  s = BRepAlgoAPI_Cut(s, CylOf(0, -1, 0, gp::DY(), 17.5, 50)).Shape();
  s = BRepAlgoAPI_Cut(s, CylOf(0, -1, 0, gp::DY(), 23.5, 11)).Shape();
  for (int i = 0; i < 6; ++i) {
    const double a = i * M_PI / 3, x = 45 * std::cos(a), z = 45 * std::sin(a);
    s = BRepAlgoAPI_Cut(s, CylOf(x, -1, z, gp::DY(), 4.5, 20)).Shape();
    s = BRepAlgoAPI_Cut(s, BRepPrimAPI_MakeCone(gp_Ax2(gp_Pnt(x, 9.5, z), gp::DY()), 4.5, 9, 4.5).Shape()).Shape();
  }
  return s;
}

// Kademeli mil: pahlar, segman kanalı, kama yuvası, diş deliği
static TopoDS_Shape Shaft2() {
  TopoDS_Shape s = BRepPrimAPI_MakeCone(gp_Ax2(gp_Pnt(0, 0, 0), gp::DX()), 11.5, 12.5, 1).Shape();
  s = BRepAlgoAPI_Fuse(s, CylOf(1, 0, 0, gp::DX(), 12.5, 39)).Shape();
  s = BRepAlgoAPI_Fuse(s, CylOf(40, 0, 0, gp::DX(), 17.5, 60)).Shape();
  s = BRepAlgoAPI_Fuse(s, CylOf(100, 0, 0, gp::DX(), 12.5, 34)).Shape();
  s = BRepAlgoAPI_Fuse(s, BRepPrimAPI_MakeCone(gp_Ax2(gp_Pnt(134, 0, 0), gp::DX()), 12.5, 11.5, 1).Shape()).Shape();
  TopoDS_Shape ring = BRepAlgoAPI_Cut(CylOf(129, 0, 0, gp::DX(), 20, 1.3), CylOf(128, 0, 0, gp::DX(), 11.95, 4)).Shape();
  s = BRepAlgoAPI_Cut(s, ring).Shape();
  TopoDS_Shape key = BoxOf(57, -5, 12.5, 26, 10, 10);
  key = BRepAlgoAPI_Fuse(key, CylOf(57, 0, 12.5, gp::DZ(), 5, 10)).Shape();
  key = BRepAlgoAPI_Fuse(key, CylOf(83, 0, 12.5, gp::DZ(), 5, 10)).Shape();
  s = BRepAlgoAPI_Cut(s, key).Shape();
  s = BRepAlgoAPI_Cut(s, CylOf(-1, 0, 0, gp::DX(), 3.4, 21)).Shape();
  return s;
}

// L braket: yarık, eğik kenar, dişli ve geçiş delikleri
static TopoDS_Shape Bracket() {
  TopoDS_Shape s = BoxOf(0, 0, 0, 90, 60, 10);
  s = BRepAlgoAPI_Fuse(s, BoxOf(0, 50, 0, 90, 10, 55)).Shape();
  TopoDS_Shape w = BoxOf(0, 49, 0, 40, 12, 40);
  gp_Trsf r;
  r.SetRotation(gp_Ax1(gp_Pnt(65, 55, 55), gp::DY()), 0.6);
  w = BRepBuilderAPI_Transform(BoxOf(65, 40, 55, 60, 30, 40), r, true).Shape();
  s = BRepAlgoAPI_Cut(s, w).Shape();
  TopoDS_Shape slot = BRepAlgoAPI_Fuse(BoxOf(25, 20, -1, 40, 9, 20), CylOf(25, 24.5, -1, gp::DZ(), 4.5, 20)).Shape();
  slot = BRepAlgoAPI_Fuse(slot, CylOf(65, 24.5, -1, gp::DZ(), 4.5, 20)).Shape();
  s = BRepAlgoAPI_Cut(s, slot).Shape();
  for (double x : {15.0, 45.0}) s = BRepAlgoAPI_Cut(s, CylOf(x, 48, 38, gp::DY(), 3.4, 20)).Shape();
  s = BRepAlgoAPI_Cut(s, CylOf(75, 8, -1, gp::DZ(), 5.5, 20)).Shape();
  return s;
}

// Çok delikli levha (delik tablosu)
static TopoDS_Shape HolePlate() {
  TopoDS_Shape s = BoxOf(0, 0, 0, 240, 160, 12);
  const double p[][3] = {{15, 15, 4.5}, {225, 15, 4.5}, {15, 145, 4.5}, {225, 145, 4.5}, {40, 40, 3.4}, {62, 51, 3.4},
                         {84, 47, 3.4}, {130, 30, 6}, {155, 66, 6}, {170, 110, 6}, {100, 120, 10}, {60, 118, 2.5},
                         {72, 101, 2.5}, {190, 45, 2.5}, {205, 88, 5.1}, {33, 84, 5.1}};
  for (const auto& h : p) s = BRepAlgoAPI_Cut(s, CylOf(h[0], h[1], -1, gp::DZ(), h[2], 20)).Shape();
  s = BRepAlgoAPI_Cut(s, BoxOf(105, 70, 7, 40, 25, 10)).Shape();
  return s;
}

static bool WriteStep(const std::string& path, const std::vector<std::pair<std::string, TopoDS_Shape>>& parts,
                      const std::vector<std::pair<int, gp_Trsf>>& placements, const std::string& assyName) {
  Handle(XCAFApp_Application) app = XCAFApp_Application::GetApplication();
  Handle(TDocStd_Document) doc;
  app->NewDocument("MDTV-XCAF", doc);
  Handle(XCAFDoc_ShapeTool) st = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
  std::vector<TDF_Label> labels;
  for (const auto& p : parts) {
    TDF_Label l = st->AddShape(p.second, false);
    TDataStd_Name::Set(l, TCollection_ExtendedString(p.first.c_str(), true));
    labels.push_back(l);
  }
  if (!placements.empty()) {
    TDF_Label assy = st->NewShape();
    TDataStd_Name::Set(assy, TCollection_ExtendedString(assyName.c_str(), true));
    for (const auto& pl : placements) st->AddComponent(assy, labels[static_cast<size_t>(pl.first)], TopLoc_Location(pl.second));
    st->UpdateAssemblies();
  }
  STEPCAFControl_Writer w;
  w.SetNameMode(true);
  if (!w.Transfer(doc, STEPControl_AsIs)) return false;
  return w.Write(path.c_str()) == IFSelect_RetDone;
}

static void WriteSvg(const DrawingSheetResult& r, const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "w");
  if (!f) return;
  std::fprintf(f, "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 %.1f %.1f' width='%.0fmm' height='%.0fmm'>\n",
               r.paperW, r.paperH, r.paperW, r.paperH);
  std::fprintf(f, "<rect width='100%%' height='100%%' fill='white'/>\n");
  const char* stroke[6] = {"stroke-width='0.5'", "stroke-width='0.25'", "stroke-width='0.35' stroke-dasharray='3,1.5'",
                           "stroke-width='0.25' stroke-dasharray='12,1.5,1,1.5'", "stroke-width='0.7'",
                           "stroke-width='0.25' stroke-dasharray='12,1.5,1,1.5'"};
  size_t i = 0;
  const auto& o = r.ops;
  while (i < o.size()) {
    const int op = static_cast<int>(o[i]);
    if (op == kOpPolyline) {
      const int st = static_cast<int>(o[i + 1]);
      const int n = static_cast<int>(o[i + 2]);
      std::fprintf(f, "<polyline fill='none' stroke='black' stroke-linecap='round' stroke-linejoin='round' %s points='", stroke[st]);
      for (int k = 0; k < n; ++k) std::fprintf(f, "%.3f,%.3f ", o[i + 3 + 2 * k], o[i + 4 + 2 * k]);
      std::fprintf(f, "'/>\n");
      i += 3 + 2 * static_cast<size_t>(n);
    } else if (op == kOpFill) {
      const int n = static_cast<int>(o[i + 1]);
      std::fprintf(f, "<polygon fill='black' points='");
      for (int k = 0; k < n; ++k) std::fprintf(f, "%.3f,%.3f ", o[i + 2 + 2 * k], o[i + 3 + 2 * k]);
      std::fprintf(f, "'/>\n");
      i += 2 + 2 * static_cast<size_t>(n);
    } else if (op == kOpCircle) {
      std::fprintf(f, "<circle fill='none' stroke='black' %s cx='%.3f' cy='%.3f' r='%.3f'/>\n",
                   stroke[static_cast<int>(o[i + 1])], o[i + 2], o[i + 3], o[i + 4]);
      i += 5;
    } else if (op == kOpText) {
      const float x = o[i + 1], y = o[i + 2], h = o[i + 3], ang = o[i + 4];
      const int ha = static_cast<int>(o[i + 5]), va = static_cast<int>(o[i + 6]);
      const bool bold = o[i + 7] > 0.5f;
      const float maxW = o[i + 8];
      const std::string& s = r.strings[static_cast<size_t>(o[i + 9])];
      const char* anchor = ha == 0 ? "start" : ha == 1 ? "middle" : "end";
      const char* base = va == 0 ? "alphabetic" : va == 1 ? "central" : "hanging";
      std::string esc;
      for (char c : s) {
        if (c == '<') esc += "&lt;"; else if (c == '&') esc += "&amp;"; else esc += c;
      }
      std::fprintf(f, "<text x='%.3f' y='%.3f' font-family='Roboto,Arial,sans-serif' font-size='%.3f' text-anchor='%s' dominant-baseline='%s' %s %s transform='rotate(%.1f %.3f %.3f)'>%s</text>\n",
                   x, y, h / 0.72, anchor, base, bold ? "font-weight='bold'" : "",
                   (maxW > 0 && s.size() * h * 0.62 > maxW) ? ("textLength='" + std::to_string(maxW) + "' lengthAdjust='spacingAndGlyphs'").c_str() : "", -ang, x, y, esc.c_str());
      i += 10;
    } else {
      break;
    }
  }
  std::fprintf(f, "</svg>\n");
  std::fclose(f);
}

static void Texts(DrawingSheetRequest& req, const std::string& title) {
  const char* kv[][2] = {
      {"dec", ","}, {"L_company", "Firma"}, {"company", "ÖRNEK MAKİNA A.Ş."}, {"L_title", "Parça adı"},
      {"L_drawn", "Çizen"}, {"drawn", "Mert Karadağ"}, {"L_date", "Tarih"}, {"date", "30.11.2026"},
      {"L_checked", "Kontrol"}, {"L_approved", "Onay"}, {"L_material", "Malzeme"}, {"material", "S235JR"},
      {"L_tol", "Genel tolerans"}, {"tol", "ISO 2768-mK"}, {"L_mass", "Kütle"}, {"mass", "1,23 kg"},
      {"L_surface", "Yüzey"}, {"surface", "Ra 3,2"}, {"L_scale", "Ölçek"}, {"L_paper", "Kâğıt"},
      {"L_proj", "İzdüşüm"}, {"L_unit", "Birim"}, {"L_dwgno", "Resim no"}, {"dwgno", "CC-0001-01"},
      {"L_rev", "Rev."}, {"rev", "A"}, {"L_sheet", "Sayfa"}, {"sheet", "1 / 3"}, {"app", "Cepte CAD ile hazırlandı"},
      {"L_notes", "NOTLAR"},
      {"notes", "Ölçüler mm'dir.|Belirtilmeyen toleranslar ISO 2768-mK.|Keskin kenarları 0,5×45° kırınız.|Çapaklar alınacaktır."},
      {"tolclass", "m"}, {"W_depth", "derinlik"}, {"W_cbore", "havşa"}, {"W_csink", "konik havşa"},
      {"B_pos", "Poz"}, {"B_qty", "Adet"}, {"B_name", "Parça adı"}, {"B_mat", "Malzeme"}, {"B_size", "Ham ölçü"},
      {"B_mass", "Kütle kg"}, {"L_revdesc", "Açıklama"}, {"revdesc", "İlk yayın"}, {"W_hole", "Delik"},
      {"W_slot", "kanal"}, {"W_groove", "kanal"}, {"L_holetable", "DELİK TABLOSU"}, {"L_bomtitle", "PARÇA LİSTESİ"},
  };
  for (auto& p : kv) req.text[p[0]] = p[1];
  req.text["title"] = title;
}

int main(int argc, char** argv) {
  if (argc >= 3 && std::strcmp(argv[1], "--gen") == 0) {
    const std::string dir = argv[2];
    TopoDS_Shape plate = Plate(), shaft = Shaft();
    TopoDS_Shape block = BRepPrimAPI_MakeBox(40, 30, 20).Shape();
    WriteStep(dir + "/plate.step", {{"Taban plakası", plate}}, {}, "");
    WriteStep(dir + "/shaft.step", {{"Kademeli mil", shaft}}, {}, "");
    WriteStep(dir + "/housing.step", {{"FS-P0005", Housing()}}, {}, "");
    WriteStep(dir + "/flange.step", {{"Flanş", Flange()}}, {}, "");
    WriteStep(dir + "/shaft2.step", {{"Çıkış mili", Shaft2()}}, {}, "");
    WriteStep(dir + "/bracket.step", {{"Braket", Bracket()}}, {}, "");
    WriteStep(dir + "/holes.step", {{"Delikli levha", HolePlate()}}, {}, "");
    gp_Trsf t1, t2, t3, t4;
    t2.SetTranslation(gp_Vec(-5, 20, 15));
    gp_Trsf r;
    r.SetRotation(gp_Ax1(gp::Origin(), gp::DZ()), M_PI / 2);
    t3.SetTranslation(gp_Vec(10, 70, 15));
    t4.SetTranslation(gp_Vec(70, 30, 15));
    WriteStep(dir + "/assembly.step", {{"Taban plakası", plate}, {"Kademeli mil", shaft}, {"Blok", block}},
              {{0, t1}, {1, t2}, {1, t3}, {2, t4}}, "Test montajı");
    // Uç durumlar
    {
      gp_Trsf rot;
      rot.SetRotation(gp_Ax1(gp::Origin(), gp_Dir(1, 1, 0.3)), 0.6);
      WriteStep(dir + "/rotated.step", {{"Eğik plaka", BRepBuilderAPI_Transform(plate, rot, true).Shape()}}, {}, "");
      gp_Trsf sm;
      sm.SetScale(gp::Origin(), 0.01);
      WriteStep(dir + "/tiny.step", {{"Mini parça", BRepBuilderAPI_Transform(plate, sm, true).Shape()}}, {}, "");
      gp_Trsf big;
      big.SetScale(gp::Origin(), 60);
      WriteStep(dir + "/huge.step", {{"Dev şase", BRepBuilderAPI_Transform(plate, big, true).Shape()}}, {}, "");
      WriteStep(dir + "/sheet.step", {{"Sac 2 mm", BRepPrimAPI_MakeBox(600, 300, 2).Shape()}}, {}, "");
      WriteStep(dir + "/sphere.step", {{"Küre", BRepPrimAPI_MakeSphere(25).Shape()}}, {}, "");
      // yalnız yüzey (katı yok)
      WriteStep(dir + "/face.step", {{"Yüzey", BRepBuilderAPI_MakeFace(gp_Pln(gp::XOY()), 0, 50, 0, 30).Shape()}}, {}, "");
      // 30 parçalı montaj, Türkçe ve uzun adlar
      std::vector<std::pair<std::string, TopoDS_Shape>> ps;
      std::vector<std::pair<int, gp_Trsf>> pls;
      for (int i = 0; i < 30; ++i) {
        ps.push_back({"Çelik ŞİŞ İĞNE ğüöç %% Ø" + std::to_string(i) + " çok uzun parça adı deneme metni",
                      BRepPrimAPI_MakeCylinder(gp_Ax2(gp::Origin(), gp::DZ()), 3 + i * 0.5, 20 + i * 3).Shape()});
        gp_Trsf t;
        t.SetTranslation(gp_Vec((i % 6) * 40.0, (i / 6) * 40.0, 0));
        pls.push_back({i, t});
      }
      WriteStep(dir + "/many.step", ps, pls, "Büyük montaj");
    }
    std::printf("ok\n");
    return 0;
  }
  if (argc < 3) return 2;
  MeshData mesh;
  std::string err;
  if (!LoadModelFile(argv[1], MeshOptions(), mesh, err)) {
    std::fprintf(stderr, "HATA %s\n", err.c_str());
    return 1;
  }
  DrawingSheetRequest req;
  int part = -1;
  int bomRows = 40;
  for (int a = 3; a < argc; ++a) {
    if (!std::strcmp(argv[a], "--part") && a + 1 < argc) part = std::atoi(argv[++a]);
    else if (!std::strcmp(argv[a], "--assembly")) req.assembly = true;
    else if (!std::strcmp(argv[a], "--bom")) req.bomOnly = true;
    else if (!std::strcmp(argv[a], "--paper") && a + 1 < argc) req.paper = std::atoi(argv[++a]);
    else if (!std::strcmp(argv[a], "--orient") && a + 1 < argc) req.orientation = std::atoi(argv[++a]);
    else if (!std::strcmp(argv[a], "--section") && a + 1 < argc) req.section = std::atoi(argv[++a]);
    else if (!std::strcmp(argv[a], "--nohidden")) req.hidden = false;
    else if (!std::strcmp(argv[a], "--third")) req.firstAngle = false;
    else if (!std::strcmp(argv[a], "--bomrows") && a + 1 < argc) bomRows = std::atoi(argv[++a]);
    else if (!std::strcmp(argv[a], "--nodims")) req.dims = false;
    else if (!std::strcmp(argv[a], "--gdt")) req.text["gdt"] = "1";
    else if (!std::strcmp(argv[a], "--threads") && a + 1 < argc) req.text["threadhint"] = argv[++a];
  }
  Texts(req, part >= 0 ? "Parça " + std::to_string(part) : "Montaj");
  for (int p = 0; p < mesh.partCount(); ++p) {
    if (part >= 0 && p != part) continue;
    DrawingSheetPart sp;
    sp.shape = part >= 0 ? mesh.partShapes[static_cast<size_t>(p)].Located(TopLoc_Location()) : mesh.partShapes[static_cast<size_t>(p)];
    sp.item = p + 1;
    req.parts.push_back(sp);
  }
  if (req.assembly || req.bomOnly) {
    int n = req.bomOnly ? bomRows : mesh.partCount();
    for (int i = 0; i < n; ++i) {
      req.bom.push_back({std::to_string(i + 1), "1", "Parça " + std::to_string(i + 1), "S235JR", "120 × 80 × 15", "1,1"});
    }
  }
  DrawingSheetResult res;
  const auto t0 = std::chrono::steady_clock::now();
  const bool ok = MakeSheet(req, res);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::printf("%s %s %s kesit=%d yon=%d ops=%zu metin=%zu %.0f ms\n", ok ? "OK" : "HATA",
              res.paper == 0 ? "A4" : res.paper == 1 ? "A3" : res.paper == 2 ? "A2" : res.paper == 3 ? "A1" : "A0",
              res.scaleText.c_str(), res.sectionShown, res.orientationUsed, res.ops.size(), res.strings.size(), ms);
  for (int p = 0; p < mesh.partCount(); ++p) {
    PartStock ps;
    AnalyzePartStock(mesh.partShapes[static_cast<size_t>(p)].Located(TopLoc_Location()), ps);
    std::printf("  parca %d: %.2f x %.2f x %.2f hacim=%.1f yuvarlak=%.2fx%.2f\n", p, ps.size[0], ps.size[1], ps.size[2],
                ps.volume, ps.roundDiameter, ps.roundLength);
  }
  WriteSvg(res, std::string(argv[2]) + ".svg");
  // Ham çizim listesi (DXF dönüştürücüsünü masaüstünde denemek için)
  if (FILE* f = std::fopen((std::string(argv[2]) + ".ops").c_str(), "wb")) {
    const double info[3] = {res.paperW, res.paperH, res.scale};
    std::fwrite(info, sizeof(double), 3, f);
    std::fwrite(res.ops.data(), sizeof(float), res.ops.size(), f);
    std::fclose(f);
  }
  if (FILE* f = std::fopen((std::string(argv[2]) + ".str").c_str(), "wb")) {
    for (size_t k = 0; k < res.strings.size(); ++k) {
      if (k) std::fputc(1, f);
      std::fwrite(res.strings[k].data(), 1, res.strings[k].size(), f);
    }
    std::fclose(f);
  }
  return ok ? 0 : 1;
}
