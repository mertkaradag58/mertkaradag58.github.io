# Son sürüm denemesi: 1.5.0 (yazı aralığı 2)
sh(f"monkey -p {PKG} -c android.intent.category.LAUNCHER 1")
time.sleep(8)
shot("ana")
crash("ana")
if tap("Geç", 1, 2) or tap("Atla", 1, 2):
    shot("ana2")

print(sh(f"am start -W -n {PKG}/{CLS}CoinCameraActivity"))
time.sleep(3)
for i in range(4):
    if i in (1, 3):
        shot(f"rehber{i + 1}")
    if not (tap("İleri", 0, 0.5) or tap("Başla", 0, 0.5)):
        break
time.sleep(1)
shot("para_secimi")
if tap("Birleşik Devletler", 1):
    shot("ulke_listesi")
    type_in(0, "rkiye")
    tap("Türkiye", 2)
tap("1 TL", 3, 3)
shot("kamera")
crash("kamera")

# 1) Galeriden fotoğraf: paraya dokunma
project("p1", "foto/flans_0.jpg", hint=False)
measure("p1")
time.sleep(4)
x, y, r = map(float, open("foto/flans_0_para.txt").read().split())
cx, cy, b = center()
w, h = b[2] - b[0], b[3] - b[1]
k = min((w - 42) / 1920, (h - 42) / 2560)
tapxy(cx + (x - 0.5) * 1920 * k, cy + (y - 0.5) * 2560 * k, 1)
find("Tamam", 25)
shot("kalinlik")
type_in(0, "10")
shot("kalinlik_yazildi")
tap("Tamam", 2, 3)
shot("sonuc")
crash("sonuc")
cx, cy, b = center()
tapxy(cx, cy, 1.5)
shot("delik")
if tap("Silindirik havşa (imbus yuvası)", 2):
    shot("delik_havsa")
    tap("Tamam", 2, 2)
    shot("delik_sonra")
tap("Yuvarlama", 2)
shot("yuvarlama")
tap("1 mm", 1, 2)
tap("Katı model", 2, 6)
shot("kati")
crash("kati")
tap("3B görüntüle", 2, 10)
shot("kati_3b")
crash("kati_3b")
measure("p1")
time.sleep(5)
shot("yeniden_acildi")
tap("Teknik resim", 2, 10)
if tap("Tamam", 3, 8):
    pass
shot("resim")
crash("resim")

for pid, photo, t in (("p2", "foto/braket_2.jpg", "5"), ("p3", "foto/kucuk_1.jpg", "15")):
    project(pid, photo)
    measure(pid)
    if not find("Tamam", 40):
        shot(pid + "_uyari")
        tap("Bununla devam et", 1, 2)
    type_in(0, t)
    tap("Tamam", 2, 3)
    shot(pid + "_sonuc")
    crash(pid)
    if pid == "p3":
        tap("Kumpas ölçüsü", 2)
        shot("kumpas")
        back()
        tap("DXF", 2, 4)
        shot("dxf")
        tap("Görüntüle", 2, 8)
        shot("dxf_gorunum")
        crash("dxf")
    else:
        tap("Teknik resim", 2, 14)
        if find("Antet"):
            tap("Tamam", 1, 8)
        shot(pid + "_resim")
        crash(pid + "_resim")
