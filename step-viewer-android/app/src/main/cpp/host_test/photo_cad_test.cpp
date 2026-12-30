// Fotoğraftan model çekirdeğinin masaüstü testi: üç yöntemle STEP yazar ve geri okur.
// Kullanım: photo_cad_test cikti_klasoru
#include "../photo_cad.h"
#include <BRepCheck_Analyzer.hxx>
#include <STEPControl_Reader.hxx>
#include <TopExp_Explorer.hxx>

#include <cmath>
#include <cstdio>
#include <string>

using namespace stepviewer;

static bool Check(const char* label, PhotoCadMode mode, const std::vector<double>& a,
                  const std::vector<double>& b, double param, int axis, const std::string& out,
                  double expectVolume, const std::vector<double>& c = {}, int flags = 0,
                  const std::vector<double>& feats = {}) {
  Sketch sa, sb, sc;
  if (!c.empty()) DecodeSketch(c.data(), c.size(), sc);
  if (!DecodeSketch(a.data(), a.size(), sa)) { std::printf("%s: decode a failed\n", label); return false; }
  if (!b.empty() && !DecodeSketch(b.data(), b.size(), sb)) { std::printf("%s: decode b failed\n", label); return false; }
  PhotoCadResult r = BuildPhotoSolid(mode, sa, sb, param, axis, out, label, sc, flags,
                                     DecodeFeatures(feats.data(), feats.size()));
  if (!r.ok) { std::printf("%s: HATA %s\n", label, r.error.c_str()); return false; }
  STEPControl_Reader reader;
  if (reader.ReadFile(out.c_str()) != IFSelect_RetDone || reader.TransferRoots() == 0) {
    std::printf("%s: geri okunamadi\n", label);
    return false;
  }
  const TopoDS_Shape back = reader.OneShape();
  int solids = 0, faces = 0;
  for (TopExp_Explorer e(back, TopAbs_SOLID); e.More(); e.Next()) ++solids;
  for (TopExp_Explorer e(back, TopAbs_FACE); e.More(); e.Next()) ++faces;
  const bool valid = BRepCheck_Analyzer(back).IsValid();
  const double rel = expectVolume > 0 ? std::fabs(r.volume - expectVolume) / expectVolume : 0;
  std::printf("%s: hacim=%.1f (beklenen %.1f, fark %.2f%%) boyut=%.2f x %.2f x %.2f katı=%d yuz=%d gecerli=%d\n",
              label, r.volume, expectVolume, rel * 100, r.size[0], r.size[1], r.size[2],
              solids, faces, valid ? 1 : 0);
  return rel < 0.02 && valid && solids >= 1;
}

int main(int argc, char** argv) {
  const std::string dir = argc > 1 ? argv[1] : ".";
  bool ok = true;
  // 1) Plaka: 100x60, sağ üst köşede 20x20 çentik, Ø20 delik, 10 mm kalınlık.
  //    Noktalar resimdeki gibi saat yönünde verilir (y yukarıda negatif).
  std::vector<double> plate = {2,
      0, 6,  0, 0,  0, -60,  100, -60,  100, -20,  80, -20,  80, 0,
      1, 30, -30, 10};
  ok &= Check("plaka", PhotoCadMode::Extrude, plate, {}, 10, 0, dir + "/plaka.step",
              (100 * 60 - 20 * 20 - M_PI * 100) * 10);
  // Kendini kesen kontur hata vermeli
  std::vector<double> bow = {1, 0, 4, 0, 0, 10, 10, 10, 0, 0, 10};
  {
    Sketch s; DecodeSketch(bow.data(), bow.size(), s);
    PhotoCadResult r = BuildPhotoSolid(PhotoCadMode::Extrude, s, {}, 5, 0, dir + "/bow.step", "bow");
    std::printf("kendini kesen: ok=%d hata=%s\n", r.ok, r.error.c_str());
  }
  // 2) İki görünüş: üst 80x40 dikdörtgen, ön L profil (80 genişlik, 50 yükseklik, 30x30 boşluk)
  std::vector<double> top = {1, 0, 4, 0, 0, 80, 0, 80, 40, 0, 40};
  std::vector<double> front = {1, 0, 6, 0, 0, 80, 0, 80, 20, 30, 20, 30, 50, 0, 50};
  ok &= Check("iki_gorunus", PhotoCadMode::TwoView, top, front, 0, 0, dir + "/iki.step",
              (80 * 20 + 30 * 30) * 40.0);
  // 3) Döndürme: kademeli mil yan görünüşü (eksen yatay): Ø40x30 + Ø20x50 (tam siluet)
  std::vector<double> shaft = {1, 0, 8, 0, -20, 30, -20, 30, -10, 80, -10, 80, 10, 30, 10, 30, 20, 0, 20};
  ok &= Check("mil", PhotoCadMode::Revolve, shaft, {}, 0, 0, dir + "/mil.step",
              M_PI * 400 * 30 + M_PI * 100 * 50);
  // 4) Disk: dış daire Ø50, iç Ø20 delik, 5 mm
  std::vector<double> disk = {2, 1, 0, 0, 25, 1, 0, 0, 10};
  ok &= Check("disk", PhotoCadMode::Extrude, disk, {}, 5, 0, dir + "/disk.step",
              M_PI * (625 - 100) * 5);
  // 5) Döndürme dikey eksen: flanş (Ø60x10 + Ø30x20) dikey duran
  std::vector<double> flange = {1, 0, 8, -30, 0, 30, 0, 30, 10, 15, 10, 15, 30, -15, 30, -15, 10, -30, 10};
  ok &= Check("flans", PhotoCadMode::Revolve, flange, {}, 0, 1, dir + "/flans.step",
              M_PI * 900 * 10 + M_PI * 225 * 20);
  // 6) Üç görünüş: üst 60x40 kare, ön 60x30 kare, yan (soldan) 40 genişlik: önde 10 mm yüksek
  //    basamak, arkada 30 mm. Soldan bakışta resimde sağ = ön: ön (sağ) kısım alçak.
  //    Beklenen: ön 20 mm derinlik x 10 yükseklik + arka 20 x 30 => (20*10 + 20*30) * 60
  std::vector<double> top3 = {1, 0, 4, 0, 0, 60, 0, 60, 40, 0, 40};
  std::vector<double> front3 = {1, 0, 4, 0, 0, 60, 0, 60, 30, 0, 30};
  std::vector<double> side3 = {1, 0, 6, 0, 0, 40, 0, 40, 10, 20, 10, 20, 30, 0, 30};
  ok &= Check("uc_gorunus", PhotoCadMode::TwoView, top3, front3, 0, 0, dir + "/uc.step",
              (20 * 10 + 20 * 30) * 60.0, side3);
  // Sağdan bakış + üst görünüş ters: hacim aynı kalmalı
  ok &= Check("uc_gorunus_ters", PhotoCadMode::TwoView, top3, front3, 0, 0, dir + "/uc2.step",
              (20 * 10 + 20 * 30) * 60.0, side3, kFlipTop | kSideRight);
  // 7) Yaylı kontur + delik tipleri: 100x60 R8 plaka (saat yönünde, y yukarı), 15 mm.
  //    Faturalı Ø9/Ø15x8, kör Ø10x9 (118° uç), havşa Ø5/Ø10x90°, boydan yarık 30x10, cep 24x16 R4 x 5
  {
    const double q = -std::tan(M_PI / 8);
    std::vector<double> d = {6,
        2, 8, 8, 0, 0, 92, 0, q, 100, -8, 0, 100, -52, q, 92, -60, 0, 8, -60, q, 0, -52, 0, 0, -8, q,
        1, 15, -15, 4.5,
        1, 15, -45, 5,
        1, 85, -15, 2.5,
        2, 4, 40, -10, 0, 60, -10, -1, 60, -20, 0, 40, -20, -1,
        2, 8, 42, -37, 0, 58, -37, q, 62, -41, 0, 62, -49, q, 58, -53, 0, 42, -53, q, 38, -49, 0, 38, -41, q};
    std::vector<double> ft = {0, 0, 0, 0, 90, 0, 0,   0, 15, 8, 0, 90, 0, 0,   9, 0, 0, 0, 90, 1, 0,
                              0, 0, 0, 10, 90, 0, 6,  0, 0, 0, 0, 90, 0, 0,    5, 0, 0, 0, 90, 0, 0};
    const double plateA = 6000 - (4 - M_PI) * 64;
    double v = plateA * 15 - M_PI * 4.5 * 4.5 * 15 - M_PI * (7.5 * 7.5 - 4.5 * 4.5) * 8;
    v -= M_PI * 25 * 9 + M_PI * 25 * (5 / std::tan(59 * M_PI / 180)) / 3;
    v -= M_PI * 6.25 * 15 + (M_PI * 2.5 / 3 * (25 + 12.5 + 6.25) - M_PI * 6.25 * 2.5);
    v -= (20 * 10 + M_PI * 25) * 15;
    v -= (24 * 16 - (4 - M_PI) * 16) * 5;
    ok &= Check("delik_tipleri", PhotoCadMode::Extrude, d, {}, 15, 0, dir + "/delikler.step", v, {}, 0, ft);
    Sketch s;
    DecodeSketch(d.data(), d.size(), s);
    const bool dx = WriteSketchDxf(s, DecodeFeatures(ft.data(), ft.size()), dir + "/delikler.dxf");
    std::printf("dxf yazildi: %d\n", dx);
    ok &= dx;
  }
  std::printf(ok ? "TUMU TAMAM\n" : "BASARISIZ\n");
  return ok ? 0 : 1;
}
