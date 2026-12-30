# 1.6.0: "Ne tür bir parça?" ekranı, üç fotoğraf ve döner parça
def multi(pid, mode, photos, name):
    d = f"/data/user/0/{PKG}/files/photocad/{pid}"
    json.dump({"name": name, "mode": mode, "thickness": 10.0, "axis": 0, "updated": int(time.time() * 1000), "sketches": []}, open("project.json", "w"))
    sh(f"mkdir -p {d}")
    adb("push", "project.json", d + "/project.json")
    for v, tag in photos.items():
        q = list(map(float, open(f"foto/{tag}.txt").read().split()))
        json.dump({"coin": "1 TL", "country": "TR", "coinD": 26.15, "coinT": 1.9, "hint": q[:3], "up": q[3:6], "focal": q[6]}, open("measure.json", "w"))
        sh(f"mkdir -p {d}/v{v}")
        adb("push", f"foto/{tag}.jpg", f"{d}/v{v}/photo.jpg")
        adb("push", "measure.json", f"{d}/v{v}/measure.json")
    owner()


def open_multi(pid):
    sh(f"am force-stop {PKG}")
    print(sh(f"am start -W -n {PKG}/{CLS}MultiMeasureActivity --es project {pid}"))


def confirm(pid, k):
    for i in range(k):
        if not find("Evet, devam", 60):
            shot(f"{pid}_onay_yok{i}")
            tap("Yine de bak", 1, 1)
        shot(f"{pid}_onay{i + 1}")
        tap("Evet, devam", 5, 3)
        crash(f"{pid}_onay{i}")


sh(f"am start -W -n {PKG}/.MainActivity")
time.sleep(6)
tap("Geç", 3, 2)
if True:
    print(sh(f"am start -W -n {PKG}/{CLS}PartTypeActivity"))
    time.sleep(2)
    shot("tur")
    crash("tur")
    sh("input swipe 540 1900 540 700 300")
    time.sleep(1)
    shot("tur_alt")
    tap("Döküm, eğri yüzeyli parça", 2, 1.5)
    shot("dokum")
    back()
    sh("input swipe 540 700 540 1900 300")
    tap("Kademeli parça", 2, 1.2)
    shot("cevir1")
    time.sleep(1.8)
    shot("cevir1b")
    tap("Fotoğraf çek", 2, 4)
    if find("Başla") or find("İleri"):
        for _ in range(4):
            tap("İleri", 0, 0.4) or tap("Başla", 0, 0.4)
    shot("kamera_para")
    if not find("5 TL"):  # sanal telefonun ülkesi başka
        c = [b for t, _, k, b in nodes() if k.endswith("Button") and t.endswith("▾")]
        if c:
            tapxy((c[-1][0] + c[-1][2]) / 2, (c[-1][1] + c[-1][3]) / 2, 1.5)
            shot("ulke_listesi")
            if fields():
                type_in(0, "turk")
                shot("ulke_arama")
            tap("Türkiye", 2, 1.5)
    tap("1 TL", 2, 2)
    shot("kamera_adim")
    crash("kamera_adim")
    back()
    time.sleep(1)
    shot("kameradan_donus")
    if not find("Ne tür bir parça?"):
        back()
    if not find("Ne tür bir parça?", 2):
        print(sh(f"am start -W -n {PKG}/{CLS}PartTypeActivity"))
        time.sleep(2)
    tap("Döner parça", 3, 2.6)
    shot("doner_rehber")
    back()
    if not find("Ne tür bir parça?", 2):
        print(sh(f"am start -W -n {PKG}/{CLS}PartTypeActivity"))
        time.sleep(2)
    tap("Teknik resim", 3, 2)
    shot("teknik_resim_kaynak")
    back()
    time.sleep(1)
    shot("teknik_resim_vazgec")
    crash("tur_sonu")

multi("k1", 4, {0: "lbraket_1_ust", 1: "lbraket_1_on", 2: "lbraket_1_yan"}, "L-braket")
open_multi("k1")
confirm("k1", 3)
find("Katı model", 40)
time.sleep(2)
shot("k1_sonuc")
crash("k1")
for t in ("Önden", "Yandan"):
    tap(t, 2, 3)
    shot("k1_" + t)
tap("Yükseklik", 2, 1.5)
shot("k1_kumpas")
type_in(0, "50")
tap("Tamam", 2, 4)
shot("k1_kumpas_sonra")
cx, cy, b = center()
tapxy(cx, cy, 1.5)
shot("k1_dokun")
if not find("Katı model"):
    back()
if not find("Katı model", 2):
    open_multi("k1")
    find("Katı model", 40)
    time.sleep(2)
tap("Üstten", 2, 3)
shot("k1_ustten")
# Deliğe dokununca delik penceresi açılmalı (delik 100 x 60 parçada 25, 24)
cx, cy, b = center()
for dy in (0.03, 0.06, 0.09, 0.0, -0.04):
    tapxy(cx - 0.2 * (b[2] - b[0]), cy + dy * (b[3] - b[1]), 1.5)
    if not find("Katı model"):
        shot("k1_delik")
        back()
        break
tap("Katı model", 2, 8)
shot("k1_kati")
crash("k1_kati")
tap("3B görüntüle", 2, 12)
shot("k1_3b")
crash("k1_3b")
if find("Araçlar"):
    tool("Teknik resim", 12, "k1_3b_resim")
    if find("Antet", 1):
        tap("Tamam", 1, 10)
        shot("k1_3b_resim2")
open_multi("k1")
find("Katı model", 40)
time.sleep(2)
shot("k1_yeniden")
tap("Önden", 2, 2)
# Tabanın dış kenarına dokununca kenar ölçüsü açılmalı
cx, cy, b = center()
for dx in (0.44, 0.40, 0.36, 0.32):
    tapxy(cx + dx * (b[2] - b[0]), cy + 0.13 * (b[3] - b[1]), 1.5)
    if not find("Katı model"):
        shot("k1_kenar")
        back()
        break
tap("Teknik resim", 2, 12)
if find("Antet", 1):
    tap("Tamam", 1, 10)
shot("k1_resim")
crash("k1_resim")

multi("d1", 5, {1: "flans_t1_yan", 0: "flans_t1_uc"}, "Flans")
open_multi("d1")
confirm("d1", 2)
find("Katı model", 40)
time.sleep(2)
shot("d1_sonuc")
crash("d1")
cx, cy, b = center()
tap("Uçtan", 2, 3)
shot("d1_uctan")
tap("Katı model", 2, 8)
shot("d1_kati")
tap("3B görüntüle", 2, 10)
shot("d1_3b")
crash("d1_3b")
print(sh(f"am start -W -n {PKG}/{CLS}PartTypeActivity"))
time.sleep(2)
sh("input swipe 540 1900 540 300 300")
time.sleep(1)
shot("kayitli")
sh("cmd uimode night yes")
time.sleep(3)
shot("tur_koyu")
sh("cmd uimode night no")
