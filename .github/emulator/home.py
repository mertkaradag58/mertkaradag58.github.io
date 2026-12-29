# Ana ekran: Pro alınmamış ve alınmış, açık/koyu tema, dar ekran, İngilizce
def set_pro(on):
    sh(f"am force-stop {PKG}")
    v = "true" if on else "false"
    open("billing.xml", "w").write(f'<?xml version="1.0" encoding="utf-8" standalone="yes" ?>\n<map>\n<boolean name="ad_free" value="{v}" />\n</map>\n')
    adb("push", "billing.xml", f"/data/user/0/{PKG}/shared_prefs/billing.xml")
    owner()


def home(name, pro=False):
    set_pro(pro)
    adb("logcat", "-c")
    sh(f"am start -W -n {PKG}/{CLS}MainActivity")
    time.sleep(2)
    shot(name)
    crash(name)


set_pro(True)
sh(f"am start -W -n {PKG}/{CLS}MainActivity")
time.sleep(6)
tap("Geç", 3, 2)
home("pro_yok")
time.sleep(4)
shot("pro_yok_2")
if tap("Pro satın al", 2, 4):
    shot("satin_al")
    crash("satin_al")
home("pro_var", True)
sh("cmd uimode night yes")
home("koyu")
sh("cmd uimode night no; wm density 480")
home("dar_360dp")
sh("wm density 420; settings put system font_scale 1.3")
home("buyuk_yazi")
sh("settings put system font_scale 1.0")
for loc in ("en-US", "de-DE", "fr-FR", "ru-RU"):
    sh(f"cmd locale set-app-locales {PKG} --locales {loc}")
    home(loc)
sh(f"cmd locale set-app-locales {PKG} --locales tr-TR")
set_pro(True)
