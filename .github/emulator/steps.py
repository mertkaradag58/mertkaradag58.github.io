sh(f"monkey -p {PKG} -c android.intent.category.LAUNCHER 1")
time.sleep(12)
shot("ana")
crash("ana")

# Kamera: ilk kullanım rehberi, ülke ve para seçimi, canlı ekran
print(sh(f"am start -W -n {PKG}/{CLS}CoinCameraActivity"))
time.sleep(4)
for i in range(4):
    shot(f"rehber{i + 1}")
    if not (tap("İleri", 2) or tap("Başla", 1)):
        break
time.sleep(1)
shot("para_secimi")
tap("Ülke", 3)
shot("ulke_listesi")
back()
tap("1 TL", 3)
time.sleep(3)
shot("kamera")
tap("Orta ≤ 20 cm", 3)
time.sleep(1)
shot("kamera_orta")
crash("kamera")
back(2)

for pid, photo in (("p1", "foto/flans_0.jpg"), ("p2", "foto/braket_2.jpg"), ("p3", "foto/kucuk_1.jpg")):
    project(pid, photo)
    measure(pid)
    find("Uygula", 25)
    shot(pid + "_kalinlik")
    type_in(0, {"p1": "10", "p2": "5", "p3": "8"}[pid])
    tap("Uygula", 3, 3)
    shot(pid + "_sonuc")
    if crash(pid):
        continue
    if pid == "p1":
        tapxy(540, 1000, 2)
        shot("delik")
        tap("Silindirik havşa (imbus yuvası)", 3)
        shot("delik_havsa")
        tap("Uygula", 3, 2)
        shot("delik_sonra")
        tap("Yuvarlama", 3)
        shot("yuvarlama")
        back()
    tap("Katı model", 3, 6)
    shot(pid + "_kati")
    crash(pid + "_kati")
    if tap("3B görüntüle", 4, 10):
        shot(pid + "_3b")
    measure(pid)
    time.sleep(5)
    tap("Teknik resim", 3, 15)
    shot(pid + "_resim")
    crash(pid + "_resim")
