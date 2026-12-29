# Uygulamanın öteki bölümleri: dosya açma, ölçme, kesit, parça listesi, maliyet, kalite, sac, DXF, dışa aktarma, teknik resim, ayarlar
def open_file(f):
    d = f"/data/user/0/{PKG}/files/ornek"
    sh(f"mkdir -p {d}")
    adb("push", f".github/emulator/ornek/{f}", f"{d}/{f}")
    owner()
    sh(f"am force-stop {PKG}")
    print(sh(f"am start -W -n {PKG}/.MainActivity -a android.intent.action.VIEW -d file://{d}/{f}"))
    time.sleep(9)


def tool(name, wait=2.0, ad=None):
    """Araçlar panelinden aç."""
    tap("Araçlar", 3, 1.5)
    f = fields()
    if f:
        type_in(0, "")
    b = find(name, 2)
    if not b:
        sh("input swipe 540 1900 540 1100 300")
        time.sleep(0.8)
        b = find(name, 2)
    if not b:
        shot("arac_yok_" + (ad or name))
        back()
        return False
    tapxy((b[0] + b[2]) / 2, (b[1] + b[3]) / 2, wait)
    shot("m_" + (ad or name).replace(" ", "_"))
    crash("m_" + (ad or name).replace(" ", "_"))
    return True


sh(f"am start -W -n {PKG}/.MainActivity")
time.sleep(6)
tap("Geç", 3, 2)
open_file("montaj.step")
shot("m_montaj")
crash("m_montaj")
tap("Araçlar", 3, 2)
shot("m_araclar")
for t in ("Atölye", "Paylaş", "Uygulama"):
    if tap(t, 1, 1.2):
        shot("m_araclar_" + t)
back()
if tool("Model bilgisi", 3):
    back()
if tool("Maliyet", 3):
    sh("input swipe 540 1800 540 700 300")
    time.sleep(1)
    shot("m_maliyet_alt")
    back()
if tool("Delik tablosu", 4):
    back()
if tool("Parça listesi", 2):
    back()
if tool("Not ekle", 1.5):
    cx, cy, b = center()
    tapxy(540, 1100, 2)
    shot("m_not_yaz")
    if fields():
        type_in(0, "Deneme")
    tap("Kaydet", 1, 1) or tap("Tamam", 1, 1)
    shot("m_not_sonra")
    back()
if tool("Patlat", 2):
    sh("input swipe 200 1900 700 1900 300")
    time.sleep(1.5)
    shot("m_patlat_acik")
    back()
    time.sleep(1)
    shot("m_patlat_geri")
if tool("Kalite kontrol", 2):
    back()
if tool("Geçme hesabı", 2):
    back()
if tool("Dışa aktar", 2):
    back()
if tool("İşaretle", 4):
    back()
    tap("Vazgeç", 1, 1)
if tool("Teknik resim", 3):
    if find("Antet", 1):
        tap("Tamam", 1, 6)
        shot("m_resim_secim")
    tap("Montaj", 2, 12)
    shot("m_resim_montaj")
    crash("m_resim_montaj")
    back()
    time.sleep(1)
    shot("m_resim_kapandi")
# Ölçme, kesit, parçalar
open_file("braket.step")
shot("m_braket")
if tap("Ölç", 2, 1.5):
    tapxy(540, 1150, 2)
    shot("m_olc")
    crash("m_olc")
    back()
if tap("Kesit", 2, 2):
    shot("m_kesit")
    back()
if tap("Seç", 2, 1):
    tapxy(540, 1150, 2)
    shot("m_sec")
    back()
if tap("Parçalar", 2, 2):
    shot("m_parcalar")
    back()
if tool("Delik tablosu", 4, "delik_braket"):
    back()
if tool("Yüzey → DXF", 1.5):
    tapxy(540, 1150, 3)
    shot("m_dxf_yuzey")
    crash("m_dxf")
    back()
open_file("sac.step")
if tool("Sac açınımı", 6):
    shot("m_sac")
    crash("m_sac")
    back()
if tool("Ayarlar", 2.5):
    sh("input swipe 540 1900 540 500 300")
    time.sleep(1)
    shot("m_ayarlar_alt")
    back()
if tool("Hakkında", 2):
    back()
if tool("Ağ kalitesi", 2):
    back()
