// Birden çok fotoğraftan tek parça (OCCT'siz, masaüstünde de derlenir).
//
// Kademeli parça: üst, ön ve (isteğe bağlı) sol yan yüz, parça çevrilerek ve her karede madeni
// para ile çekilir. Görünüşler birbirinin yükseklik bilgisidir: bir kenarın masadan ne kadar
// yukarıda olduğu öteki görünüşlerden okunur, perspektif kayması buna göre düzeltilir ve ölçüler
// yakınsayana kadar tekrarlanır. En, derinlik ve yükseklik ikişer fotoğraftan çıkar; üç fotoğrafın
// ölçekleri birlikte dengelenir (kumpas ölçüsü varsa hepsine yayılır).
//
// Döner parça: yandan (yatık) profil + isteğe bağlı uçtan görünüş.
//
// Koordinatlar: X sağ, Y arka, Z yukarı; sıfır parçanın sol-ön-alt köşesi. Görünüş düzlemleri
// (u sağ, v yukarı): üst u=X v=Y; ön u=X v=Z; sol yan u=D-Y v=Z.
#pragma once

#include "photo_vision.h"

#include <vector>

namespace stepviewer {
namespace photo {

struct ViewPhoto {
  bool present = false;
  std::vector<RawLoop> loops;
  double mm = 1;                // mm / piksel (masada)
  double footX = 0, footY = 0;  // piksel
  double coinX = 0, coinY = 0;  // piksel
  double turn = 0;              // düzeltilmiş resmin fotoğrafa göre dönüklüğü (rad): telefonun ortak eğim hatası için
  double detail = 0.5;
  Pose pose;                    // yükseklik, eğim ve para belirsizliği
  int back = -1;                // -1 kendisi bulsun, 0 beklenen yüz, 1 karşı yüz çekilmiş
};

// Yalnız bir ölçüyü değiştirir: axis yönünde from ile to arasındaki uzaklık value olur, to'nun
// ötesindeki her şey birlikte kayar. Döner parçada axis 0 boy, axis 1 çaptır (to: eski çap, value: yeni).
struct LevelEdit {
  int axis = 0;
  double from = 0, to = 0, value = 0;
};

// Kullanıcının çıkıntı seçimi (yeri view düzleminde u, v ve derinlik ortası h ile tanınır).
struct BlockChoice {
  int view = 0;
  double u = 0, v = 0, h = 0;
  int state = 0;
};

struct FuseOptions {
  bool tidy = true;
  double roundStep = 0;
  double caliper[3] = {0, 0, 0};  // X, Y, Z toplam ölçüsü (0: yok)
  std::vector<LevelEdit> edits;
  std::vector<BlockChoice> choices;
  // Önceki çözümde bulunan eğimler (FuseResult.tilts): 0 ara, 1 bunları kullan, 2 arama
  int tiltMode = 0;
  double tilts[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
};

// Görünüşlerin kesişiminde köşeli çıkan ama silindirik olabilecek (ya da hiç olmayan) çıkıntı.
struct Block {
  int view = 0;                          // hangi yönden bakınca daire / dikdörtgen
  double u0 = 0, v0 = 0, u1 = 0, v1 = 0; // o görünüşün düzleminde
  double h0 = 0, h1 = 0;                 // o görünüşte masadan yükseklik (beklenen yüz için)
  bool seen = false;                     // dairesi fotoğrafta görüldü
  bool ask = false;                      // emin değil: kullanıcıya sorulur
  int state = 0;                         // 0 köşeli, 1 silindirik, 2 yok
};

struct FusedView {
  bool present = false;
  std::vector<FitLoop> loops;  // u, v (mm, v yukarı); ilki dış kontur
  std::vector<bool> boss;      // döngü bir çıkıntının kenarı mı
  int rot = 0;                 // resim kaç kez 90° (saat yönü tersi) çevrildi
  bool back = false;           // karşı yüz çekilmiş
  double toPixel[6] = {0};     // px = a*u + b*v + c, py = d*u + e*v + f (yaklaşık, masada)
  // Döngünün fotoğraftaki izi (piksel): daire cx, cy, r; ötekiler x, y, kenar sırası. Her kenar kendi
  // yüksekliğindeki yerinde durur, bu yüzden çizim fotoğrafın üstüne tam oturur. Boş: bilinmiyor.
  std::vector<std::vector<double>> trace;
  double noise = 0;
};

struct FuseResult {
  bool ok = false;
  FusedView view[3];
  double size[3] = {0, 0, 0};     // X, Y, Z
  double error[3] = {0, 0, 0};    // tahmini hata (%90, mm)
  double diff[3] = {0, 0, 0};     // iki fotoğrafın farkı (mm); tek fotoğraftan ölçülende 0
  bool mismatch[3] = {false, false, false};
  double fit = 0;                 // kurulan katının fotoğraflardaki dış çizgilerden ortalama sapması (mm)
  double inconsistency = 0;       // 0..1: görünüşler aynı parçayı anlatmıyorsa büyür
  std::vector<Block> blocks;
  double hullVolume = 0;          // görünüş kesişiminin hacmi (mm³, delikler ve bloklar hariç)
  // Döner parça
  std::vector<double> profile;    // x, r, bulge ...: yarım profil (artan x; bulge x sağ, r yukarı düzleminde)
  double tiltDeg = 0;             // parçanın masadaki yatışı
  int tiltMode = 2;               // üç fotoğraf: sonraki çözümde FuseOptions.tiltMode olarak verilir
  double tilts[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
  bool endFlipped = false;        // uçtan fotoğrafta sol uç yukarıda
  bool notRound = false;          // uçtan görünüş daire değil
};

// photos: 0 üst, 1 ön, 2 sol yan (yan olmayabilir)
FuseResult FuseViews(const ViewPhoto photos[3], const FuseOptions& opt);

// side: yatık parça; end: dik duran parçanın üst ucu (present = false olabilir).
// Sonuç: view[1] profil, view[0] uçtan görünüş (merkezi eksen, D/2 kaydırılmış), size = {L, D, D}.
FuseResult FuseTurned(const ViewPhoto& side, const ViewPhoto& end, const FuseOptions& opt);

}  // namespace photo
}  // namespace stepviewer
