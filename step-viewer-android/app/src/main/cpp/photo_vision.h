// Fotoğraftan ölçü çıkarma çekirdeği (OCCT'siz, masaüstünde de derlenir):
//   1) Madeni parayı bulur ve kenarını alt piksel hassasiyetle ölçer.
//   2) Telefon eğimi (yerçekimi) + para çapından kameranın masaya göre duruşunu hesaplar.
//   3) Fotoğrafı tam tepeden bakışa çevirir (perspektif düzeltme).
//   4) Parçayı zeminden ayırır, konturları tam çözünürlükte alt piksel hassasiyetle izler.
//   5) Konturu doğru / yay / daireye çevirir; diklik, simetri, eş delik gibi düzeltmeler yapar.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace stepviewer {
namespace photo {

// RGBA8888 görüntü (kopyalanmaz). stride: satır başına bayt.
struct ImageView {
  const uint8_t* data = nullptr;
  int w = 0, h = 0;
  int stride = 0;
};

struct CoinFit {
  bool ok = false;
  double cx = 0, cy = 0;      // piksel
  double a = 0, b = 0;        // büyük / küçük yarı eksen (piksel)
  double angle = 0;           // büyük eksenin açısı (rad)
  double rms = 0;             // kenar noktalarının elipsten sapması (piksel)
  double coverage = 0;        // 0..1: kenarın bulunabildiği açı oranı
  double contrast = 0;        // kenarın ortalama basamağı (0..255)
  double blur = 0;            // kenar geçişinin genişliği (piksel): büyükse fotoğraf bulanık
  std::vector<double> edge;   // x, y, ... kenar noktaları (piksel)
};

// hx, hy, hr: ekrandaki kılavuz dairenin merkezi ve yarıçapı (piksel). Para, kılavuza yakın
// ve 0.6..1.6 katı büyüklükte aranır. hr = 0: büyüklük bilinmiyor (galeriden gelen fotoğrafta
// kullanıcı yalnız paraya dokunur), geniş aralıkta aranır.
CoinFit FindCoin(const ImageView& img, double hx, double hy, double hr);

// Canlı önizleme için hafif sürüm: gri düzlem (Y), satır aralığı stride.
CoinFit FindCoinGray(const uint8_t* y, int w, int h, int stride, double hx, double hy, double hr);

struct Quality {
  double brightness = 0;  // 0..255, en parlak %1'in sınırı
  double clipped = 0;     // 0..1 patlamış (bembeyaz) piksel oranı
};
Quality MeasureQuality(const ImageView& img);

// Kameranın masa düzlemine göre duruşu.
struct Pose {
  bool ok = false;
  double f = 0;                 // odak (piksel)
  double cx = 0, cy = 0;        // görüntü merkezi
  double n[3] = {0, 0, -1};     // düzlem normali (kameraya doğru), kamera ekseninde
  double height = 0;            // kameranın masaya dik uzaklığı (mm)
  double tiltDeg = 0;
  double coinError = 0;         // bağıl ölçek belirsizliği (%90, 0.01 = %1)
  double coinX = 0, coinY = 0;  // paranın düzlemdeki yeri (mm, kamera ayağı = 0)
  double tiltSigma = 2.5;       // eğim belirsizliği (derece): algılayıcı 0.6, bilinmiyorsa 2.5
};

// up: ekran koordinatında yukarı yön (x sağ, y yukarı, z ekrandan kullanıcıya); null ise
// telefonun tam düz tutulduğu varsayılır.
Pose SolvePose(const CoinFit& coin, double coinDiameter, double coinThickness, double focalPx,
               int imgW, int imgH, const double* up);

// Düzeltilmiş (tepeden) görüntü. Piksel (i, j) -> düzlem mm: x = x0 + i*mm, y = y0 + j*mm
// (y aşağı), ardından rot kadar döndürülmüş eksende.
struct Rectified {
  int w = 0, h = 0;
  double mm = 1;             // mm / piksel
  double x0 = 0, y0 = 0;
  double rot = 0;            // rad
  std::vector<uint8_t> rgba;
  double coinX = 0, coinY = 0, coinR = 0;  // piksel
  double footX = 0, footY = 0;             // kamera ayağı, piksel
};
bool Rectify(const ImageView& img, const Pose& pose, double coinDiameter, double rot, int maxPx,
             Rectified& out);

// ---------------------------------------------------------------- kontur

struct RawLoop {
  bool hole = false;
  bool rim = false;             // deliğin üst ağzı doğrudan ölçüldü (bütün noktalar üst yüzde)
  bool inner = false;           // zemin değil, parça üzerinde görünen daire (kör delik / havşa halkası)
  std::vector<double> pts;      // x, y (düzeltilmiş görüntü pikseli)
};

struct SegmentOptions {
  double sensitivity = 0.5;     // 0..1
  double seedX = -1, seedY = -1;
  double coinX = 0, coinY = 0, coinR = 0;  // 0 ise para yok
  double footX = -1, footY = -1;           // kameranın tam altı (piksel), biliniyorsa
  bool findInner = true;
};

struct Segmentation {
  bool ok = false;
  std::vector<RawLoop> loops;   // ilki dış kontur
  double dominantAngle = 0;     // baskın kenar doğrultusu (rad, -45..45 derece)
  bool touchesBorder = false;   // parça fotoğraftan taşıyor
  double contrast = 0;          // parça / zemin farkı
};
Segmentation SegmentPart(const ImageView& img, const SegmentOptions& opt);

// Telefonun eğimini parçanın dik ve paralel kenarlarından bulur (galeriden gelen fotoğrafta tek
// bilgi budur, kamerada algılayıcıyı düzeltir): eğik çekimde paralel kenarlar yaklaşır. outer, pose ile ve rot = 0 alınmış
// düzeltilmiş görüntüdeki dış konturdur. Yeterli kenar yoksa ya da tutarsızsa false; pose değişmez.
bool TiltFromEdges(Pose& pose, const CoinFit& coin, double coinDiameter, double coinThickness,
                   int imgW, int imgH, const Rectified& rect, const RawLoop& outer);

// Çizim ögeleri: köşe + şişkinlik (bulge = tan(açı/4), DXF ile aynı işaret; y aşağı).
struct FitLoop {
  bool circle = false;
  bool inner = false;
  double cx = 0, cy = 0, r = 0;
  std::vector<double> v;        // x, y, bulge ...
  int src = -1;                 // hangi ham konturdan geldiği (FitLoops girişindeki sıra)
};

struct FitOptions {
  double mm = 1;                // mm / piksel (masa düzleminde)
  double height = 0;            // kamera yüksekliği (mm), 0 ise kalınlık düzeltmesi yok
  double footX = 0, footY = 0;  // piksel
  double thickness = 0;         // parçanın kalınlığı: üst yüzünün masadan yüksekliği (mm)
  double extraScale = 1;        // kumpas ölçüsünden gelen düzeltme
  double detail = 0.5;          // 0 sade .. 1 ince ayrıntı
  double roundStep = 0;         // 0 kapalı, 0.5, 1 ... mm
  bool tidy = true;             // simetri, eş çap, hiza
};

struct FitResult {
  bool ok = false;
  std::vector<FitLoop> loops;   // mm, y aşağı, düzeltilmiş görüntünün eksenlerinde
  double noise = 0;             // konturun çizim ögelerinden sapması (mm, ortalama karekök)
  double width = 0, heightMm = 0;
  // Ekranda göstermek için: mm = R(-rot) * (piksel - ayak) * scale
  double rot = 0, scale = 1;
  int equalHoles = 0, symmetric = 0;  // yapılan düzeltmeler (bilgi)
};
FitResult FitLoops(const std::vector<RawLoop>& loops, const FitOptions& opt);

// Noktalara (x, y ...) dayanıklı daire. coverage: çevrenin görülen oranı, gap: en büyük boşluk (0..1).
struct CircleFit {
  double cx = 0, cy = 0, r = 0, rms = 0, p90 = 0, coverage = 0, gap = 1;
};
bool FitCirclePoints(const std::vector<double>& pts, const std::vector<double>& weight, double sigma, CircleFit& out);

// L uzunluğundaki bir ölçünün tahmini hatası (%90, mm). coinDistance: para ile parça ortası
// arasındaki uzaklık (mm); calibrated: ölçek bir kumpas ölçüsünden geliyor.
double EstimateError(const Pose& pose, double L, double coinDistance, double thickness, double noise,
                     bool calibrated);

}  // namespace photo
}  // namespace stepviewer
