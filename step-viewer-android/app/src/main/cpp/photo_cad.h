// Fotoğraftan kaba katı model: kullanıcının fotoğraf üzerinde çıkardığı/düzelttiği 2B
// konturlardan (mm) OCCT ile katı oluşturur ve STEP olarak yazar.
//
// Yöntemler:
//   Ekstrüzyon  : tek görünüş (üstten), verilen kalınlık kadar çekilir.
//   İki görünüş : üst görünüş Z yönünde, ön görünüş Y yönünde çekilip kesişimi alınır.
//   Döndürme    : yan görünüşün eksenin bir yanındaki yarısı eksen etrafında döndürülür.
#pragma once

#include <string>
#include <vector>

namespace stepviewer {

struct SketchLoop {
  bool circle = false;
  double cx = 0, cy = 0, r = 0;      // daire
  std::vector<double> pts;           // çokgen: x0, y0, x1, y1, ... (mm, y yukarı)
  // İsteğe bağlı, köşe başına bir şişkinlik (bulge = tan(açı/4), + saat yönü tersi):
  // i. köşeden sonraki kenar yaydır. Boşsa bütün kenarlar düz.
  std::vector<double> bulge;
};

// Ekstrüzyonda deliğin (ya da kapalı iç konturun) işlenişi. Hepsi 0 ise boydan boya.
struct HoleFeature {
  double depth = 0;      // 0 boydan boya, > 0 kör delik / cep derinliği (mm)
  double boreD = 0;      // silindirik fatura çapı
  double boreDepth = 0;
  double sinkD = 0;      // havşa ağız çapı
  double sinkAngle = 90; // havşa açısı
  bool tip = false;      // kör delikte 118° matkap ucu
  double thread = 0;     // anma çapı (M8 = 8); modelde matkap çapı işlenir, DXF'te işaretlenir
};

// İlk döngü dış kontur, diğerleri delik.
using Sketch = std::vector<SketchLoop>;

// Kotlin'den gelen düz dizi:
// [döngü sayısı, (tür 0: n, x0, y0, ... | tür 1: cx, cy, r | tür 2: n, x0, y0, b0, ...)...]
bool DecodeSketch(const double* data, size_t count, Sketch& out);

// Döngü başına 7 sayı: depth, boreD, boreDepth, sinkD, sinkAngle, tip, thread
std::vector<HoleFeature> DecodeFeatures(const double* data, size_t count);

enum class PhotoCadMode { Extrude = 0, TwoView = 1, Revolve = 2 };

struct PhotoCadResult {
  bool ok = false;
  std::string error;   // open_profile, bad_profile, build_failed, empty_result, write_failed
  double volume = 0;   // mm³
  double size[3] = {0, 0, 0};
};

// Görünüş yönü bayrakları (çok görünüşte)
constexpr int kFlipTop = 1;    // üst görünüşte parçanın önü resmin üstünde (ISO E teknik resim)
constexpr int kSideRight = 2;  // yan görünüş sağdan bakış (varsayılan: soldan bakış)

// a: ana görünüş (ekstrüzyon: üst, çok görünüş: üst, döndürme: yan), b: çok görünüşte ön,
// c: çok görünüşte isteğe bağlı yan görünüş (boş olabilir).
// param: ekstrüzyon kalınlığı (mm). axis: döndürmede 0 = yatay eksen, 1 = dikey eksen.
PhotoCadResult BuildPhotoSolid(PhotoCadMode mode, const Sketch& a, const Sketch& b, double param,
                               int axis, const std::string& outPath, const std::string& name,
                               const Sketch& c = Sketch(), int flags = 0,
                               const std::vector<HoleFeature>& features = {});

// Çok fotoğraflı parça. Görünüş düzlemleri (u sağ, v yukarı): 0 üst u=X v=Y; 1 ön u=X v=Z;
// 2 sol yan u=D-Y v=Z. Taslaklar parça ölçüsünde, (0, 0) sol alt köşede (kaydırılmaz).
struct ViewBlock {
  int view = 0;
  double u0 = 0, v0 = 0, u1 = 0, v1 = 0;  // görünüş düzleminde
  double h0 = 0, h1 = 0;                  // o görünüşün derinliğinde, arkadan öne
  int state = 0;                          // 0 köşeli, 1 silindirik, 2 yok
};
struct ViewsInput {
  Sketch view[3];                   // ilk döngü dış kontur, diğerleri delik (yoksa boş)
  std::vector<HoleFeature> features[3];
  bool back[3] = {false, false, false};  // delikler karşı yüzden açılıyor
  double size[3] = {0, 0, 0};       // X, Y, Z
  std::vector<ViewBlock> blocks;
  double hullVolume = 0;            // beklenen hacim (delik ve bloklar hariç); 0: denetleme
  // Döner parça: eksen X, yarım profil x, r, bulge ... (artan x). view[0] uçtan görünüş
  // (merkezi D/2, D/2; back: sol uçtan), view[1] yandan görünüş (yalnız enine delikler için).
  std::vector<double> profile;
};
PhotoCadResult BuildViewsSolid(const ViewsInput& in, const std::string& outPath, const std::string& name);

// Lazer / su jeti kesim için 1:1 DXF (R12, mm). Katmanlar: KESIM (boydan boya konturlar),
// ISARET (kör delik, havşa, diş ve cep çizgileri).
bool WriteSketchDxf(const Sketch& s, const std::vector<HoleFeature>& features, const std::string& path);

}  // namespace stepviewer
