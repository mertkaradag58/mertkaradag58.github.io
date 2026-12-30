"""Sanal telefonda fotoğraftan model akışını gezer; out/ klasörüne ekran görüntüsü ve kayıt yazar."""
import glob
import json
import os
import re
import subprocess
import time
import xml.etree.ElementTree as ET

PKG = "com.mertkaradag.stepviewer"
CLS = PKG + ".photocad."
os.makedirs("out", exist_ok=True)
n = 0


def adb(*a, timeout=60, binary=False):
    r = subprocess.run(["adb", *a], capture_output=True, timeout=timeout)
    return r.stdout if binary else (r.stdout + r.stderr).decode("utf8", "replace")


def sh(cmd, **k):
    return adb("shell", cmd, **k)


def shot(name):
    global n
    n += 1
    with open(f"out/{n:02d}_{name}.png", "wb") as f:
        f.write(adb("exec-out", "screencap", "-p", binary=True))
    print("ekran", n, name, "|", [t for t, _, _, _ in nodes() if t][:60], flush=True)


def nodes():
    for _ in range(4):
        sh("rm -f /sdcard/u.xml; uiautomator dump /sdcard/u.xml")
        x = adb("exec-out", "cat", "/sdcard/u.xml")
        try:
            root = ET.fromstring(x[x.index("<?xml"):])
        except Exception:
            time.sleep(1)
            continue
        o = []
        for e in root.iter("node"):
            b = list(map(int, re.findall(r"-?\d+", e.get("bounds", "[0,0][0,0]"))))
            o.append((e.get("text") or "", e.get("content-desc") or "", e.get("class") or "", b))
        return o
    return []


def find(text, wait=0):
    end = time.time() + wait
    while True:
        ns = nodes()
        for exact in (True, False):
            for t, d, c, b in ns:
                if (exact and text in (t, d)) or (not exact and (text in t or text in d)):
                    return b
        if time.time() > end:
            return None
        time.sleep(1)


def tap(text, wait=5, sleep=1.0):
    b = find(text, wait)
    if not b:
        print("BULUNAMADI:", text, "|", [t for t, _, _, _ in nodes() if t][:40], flush=True)
        return False
    sh(f"input tap {(b[0] + b[2]) // 2} {(b[1] + b[3]) // 2}")
    time.sleep(sleep)
    return True


def center():
    """Çizim alanının ortası: en büyük düz View."""
    v = [b for _, _, c, b in nodes() if c == "android.view.View"]
    b = max(v, key=lambda b: (b[2] - b[0]) * (b[3] - b[1])) if v else [0, 400, 1080, 1700]
    return (b[0] + b[2]) / 2, (b[1] + b[3]) / 2, b


def tapxy(x, y, sleep=1.0):
    sh(f"input tap {int(x)} {int(y)}")
    time.sleep(sleep)


def fields():
    return [b for _, _, c, b in nodes() if c.endswith("EditText")]


def type_in(i, text):
    f = fields()
    if i >= len(f):
        print("ALAN YOK", i, len(f))
        return
    b = f[i]
    tapxy((b[0] + b[2]) / 2, (b[1] + b[3]) / 2, 0.5)
    sh("input keyevent KEYCODE_MOVE_END; input keyevent " + " ".join(["KEYCODE_DEL"] * 8))
    sh(f"input text '{text}'")
    time.sleep(0.5)


def back(k=1):
    for _ in range(k):
        sh("input keyevent KEYCODE_BACK")
        time.sleep(0.8)


def crash(where):
    c = adb("logcat", "-b", "crash", "-d")
    if PKG in c:
        print("!!! COKME", where, "\n", c[-6000:], flush=True)
        open(f"out/crash_{where}.txt", "w").write(c)
        adb("logcat", "-b", "crash", "-c")
        return True
    return False


def tool(name, wait=2.0, ad=None):
    """Araçlar panelinden aç."""
    tap("Araçlar", 3, 1.5)
    b = find(name)
    for sayfa in ("Model", "Atölye", "Paylaş", "Uygulama"):
        if b:
            break
        tap(sayfa, 1, 0.8)
        b = find(name)
    if not b:
        shot("arac_yok_" + (ad or name))
        back()
        return False
    tapxy((b[0] + b[2]) / 2, (b[1] + b[3]) / 2, wait)
    shot("m_" + (ad or name).replace(" ", "_"))
    crash("m_" + (ad or name).replace(" ", "_"))
    return True


def project(pid, photo, name="foto-parca", thickness=10.0, hint=True):
    d = f"/data/user/0/{PKG}/files/photocad/{pid}"
    json.dump({"name": name, "mode": 3, "thickness": thickness, "axis": 0, "updated": 1, "sketches": []}, open("project.json", "w"))
    m = {"coin": "1 TL", "country": "TR", "coinD": 26.15, "coinT": 1.9}
    if hint:
        m["hint"] = list(map(float, open(photo.replace(".jpg", "_para.txt")).read().split()))
    json.dump(m, open("measure.json", "w"))
    sh(f"mkdir -p {d}")
    adb("push", photo, d + "/photo.jpg")
    adb("push", "project.json", d + "/project.json")
    adb("push", "measure.json", d + "/measure.json")
    owner()


def measure(pid):
    sh(f"am force-stop {PKG}")
    print(sh(f"am start -W -n {PKG}/{CLS}MeasureActivity --es project {pid}"))


def owner():
    u = sh(f"stat -c %U /data/user/0/{PKG}").strip()
    sh(f"chown -R {u}:{u} /data/user/0/{PKG}/files /data/user/0/{PKG}/shared_prefs; restorecon -R /data/user/0/{PKG}")


adb("root")
time.sleep(3)
adb("wait-for-device")
print(sh("getprop ro.product.cpu.abilist"))
# Türkçe telefon
sh("setprop persist.sys.locale tr-TR; setprop sys.boot_completed 0; setprop ctl.restart zygote")
for _ in range(60):
    time.sleep(2)
    if sh("getprop sys.boot_completed").strip() == "1":
        break
time.sleep(5)
apk = glob.glob("apk/**/*.apk", recursive=True)[0]
print(adb("install", "-r", "-g", apk, timeout=300))
sh("settings put global window_animation_scale 0; settings put global transition_animation_scale 0; settings put global animator_duration_scale 0")
# Reklam bileşeni (WebView) sanal telefonun ARM çevirisinde çöküyor: deneme için reklamsız açılır, internet kapalı
sh("svc wifi disable; svc data disable")
sh(f"mkdir -p /data/user/0/{PKG}/shared_prefs /data/user/0/{PKG}/files")
open("billing.xml", "w").write('<?xml version="1.0" encoding="utf-8" standalone="yes" ?>\n<map>\n<boolean name="ad_free" value="true" />\n</map>\n')
adb("push", "billing.xml", f"/data/user/0/{PKG}/shared_prefs/billing.xml")
owner()
adb("logcat", "-c")

for part in os.environ.get("PARTS", "types modules").split():
    exec(open(f".github/emulator/{part}.py", encoding="utf8").read())

open("out/logcat.txt", "w").write(adb("logcat", "-d", "-v", "time", timeout=60)[-600000:])
crash("son")
