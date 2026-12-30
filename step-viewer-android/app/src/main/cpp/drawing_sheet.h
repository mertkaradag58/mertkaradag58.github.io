// Profesyonel teknik resim sayfası: ISO görünüşler (HLR), gizli çizgiler, tam kesit, eksen ve
// merkez çizgileri, otomatik ölçülendirme, delik/yarıçap açıklamaları, montajda balonlar ve
// parça listesi, ISO 5457 çerçeve + bölge işaretleri, ISO 7200 tarzı antet, notlar, ISO 2768
// genel tolerans tablosu. Çıktı kâğıt koordinatında (mm, sol üst başlangıç, y aşağı) bir çizim
// listesidir; Kotlin tarafı bunu Canvas / PDF / DXF'e çevirir.
#pragma once

#include <TopoDS_Shape.hxx>

#include <map>
#include <string>
#include <vector>

namespace stepviewer {

// Çizim listesi komutları (float akışı)
enum SheetOp {
  kOpPolyline = 1,  // stil, n, x0, y0, ... (n nokta)
  kOpFill = 2,      // n, x0, y0, ...  (dolu siyah çokgen)
  kOpCircle = 3,    // stil, cx, cy, r
  kOpText = 4,      // x, y, yükseklik, açı°, yatayHiza (0 sol, 1 orta, 2 sağ),
                    // dikeyHiza (0 taban, 1 orta, 2 üst), kalın, azamiGenişlik (0 = yok), metinNo
};

// Çizgi stilleri (ISO 128)
enum SheetStyle {
  kStyleVisible = 0,  // görünen kenar, kalın 0,5
  kStyleThin = 1,     // ölçü, tarama, yardımcı, ince 0,25
  kStyleHidden = 2,   // gizli kenar, kesikli 0,35
  kStyleCenter = 3,   // eksen / simetri, ince noktalı-çizgi
  kStyleThick = 4,    // çerçeve, 0,7
  kStyleCut = 5,      // kesit düzlemi izi, ince noktalı-çizgi (uçlar kalın ayrıca çizilir)
};

struct DrawingSheetPart {
  TopoDS_Shape shape;
  int item = 0;  // montaj balon numarası (0 = yok)
};

struct DrawingSheetRequest {
  std::vector<DrawingSheetPart> parts;
  bool assembly = false;
  bool bomOnly = false;   // yalnız parça listesi sayfası
  bool zUp = true;
  int orientation = 0;    // 0 otomatik, 1 model yönü, 2..7 ön görünüş yönü: +X -X +Y -Y +Z -Z
  int paper = -1;         // -1 otomatik, 0 A4 .. 4 A0
  bool hidden = true;
  int section = 1;        // 0 kapalı, 1 otomatik, 2 açık
  bool dims = true;
  bool firstAngle = true; // ISO E (birinci açı); false = ISO A (üçüncü açı)
  bool fineMesh = true;   // tek parça: kopyayı ince üçgenle (daire ve yaylar düzgün olsun)
  std::map<std::string, std::string> text;       // antet, not ve etiket metinleri
  std::vector<std::vector<std::string>> bom;     // poz, adet, ad, malzeme, ham ölçü, kütle
};

struct DrawingSheetResult {
  std::vector<float> ops;
  std::vector<std::string> strings;
  double paperW = 297, paperH = 210;
  int paper = 0;
  double scale = 1;
  std::string scaleText = "1:1";
  bool sectionShown = false;
  int orientationUsed = 1;
  // Dokunulabilir ölçüler: anahtar (tolerans metni "tol:<anahtar>" ile geri verilir), yazı ve
  // kâğıttaki kutu (l, t, r, b)
  std::vector<std::string> keys, keyTexts;
  std::vector<float> keyRects;
};

bool MakeSheet(const DrawingSheetRequest& req, DrawingSheetResult& out);

// Parça bilgisi (ürün ağacı / kesim listesi için), yerel koordinatta:
// boyutlar büyükten küçüğe, hacim (mm³, katı yoksa -1), yuvarlak çubuksa çap ve boy.
struct PartStock {
  double size[3] = {0, 0, 0};
  double volume = -1;
  double roundDiameter = 0;
  double roundLength = 0;
};
void AnalyzePartStock(const TopoDS_Shape& shape, PartStock& out);

}  // namespace stepviewer
