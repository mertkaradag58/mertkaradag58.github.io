// Para ile ölçülü fotoğraf köprüsü. Kotlin tarafı: com.mertkaradag.stepviewer.photocad.VisionNative
#include <android/bitmap.h>
#include <jni.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "photo_cad.h"
#include "photo_views.h"
#include "photo_vision.h"

using namespace stepviewer::photo;

namespace {

// Kotlin'deki VisionNative.M_* sabitleriyle aynı sıra
enum Meta {
  kStatus = 0,
  kCoinCx, kCoinCy, kCoinA, kCoinB, kCoinAngle, kCoinCoverage, kCoinContrast, kCoinBlur,
  kBrightness, kClipped,
  kFocal, kPoseCx, kPoseCy, kN0, kN1, kN2, kHeight, kTilt, kCoinError, kCoinX, kCoinY, kTiltSigma,
  kMm, kRot, kFootX, kFootY, kRectCoinX, kRectCoinY, kRectCoinR, kRectW, kRectH,
  kTouches, kContrast, kX0, kY0,
  kMetaCount
};
enum Status { kOk = 0, kNoCoin = 1, kNoPose = 2, kNoPart = 3 };

std::vector<double> Doubles(JNIEnv* env, jdoubleArray a) {
  if (a == nullptr) return {};
  std::vector<double> v((size_t)env->GetArrayLength(a));
  env->GetDoubleArrayRegion(a, 0, (jsize)v.size(), v.data());
  return v;
}

jdoubleArray ToJava(JNIEnv* env, const std::vector<double>& v) {
  jdoubleArray a = env->NewDoubleArray((jsize)v.size());
  if (a != nullptr) env->SetDoubleArrayRegion(a, 0, (jsize)v.size(), v.data());
  return a;
}

struct Pixels {
  JNIEnv* env;
  jobject bmp;
  AndroidBitmapInfo info{};
  void* data = nullptr;
  Pixels(JNIEnv* e, jobject b) : env(e), bmp(b) {
    if (b == nullptr || AndroidBitmap_getInfo(e, b, &info) != ANDROID_BITMAP_RESULT_SUCCESS) return;
    if (info.format != ANDROID_BITMAP_FORMAT_RGBA_8888) return;
    if (AndroidBitmap_lockPixels(e, b, &data) != ANDROID_BITMAP_RESULT_SUCCESS) data = nullptr;
  }
  ~Pixels() {
    if (data != nullptr) AndroidBitmap_unlockPixels(env, bmp);
  }
  ImageView view() const {
    ImageView v;
    v.data = static_cast<const uint8_t*>(data);
    v.w = (int)info.width;
    v.h = (int)info.height;
    v.stride = (int)info.stride;
    return v;
  }
};

jobject NewBitmap(JNIEnv* env, int w, int h) {
  jclass bc = env->FindClass("android/graphics/Bitmap");
  jclass cc = env->FindClass("android/graphics/Bitmap$Config");
  if (bc == nullptr || cc == nullptr) return nullptr;
  jfieldID f = env->GetStaticFieldID(cc, "ARGB_8888", "Landroid/graphics/Bitmap$Config;");
  jmethodID m = env->GetStaticMethodID(
      bc, "createBitmap", "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;");
  if (f == nullptr || m == nullptr) return nullptr;
  jobject cfg = env->GetStaticObjectField(cc, f);
  jobject b = env->CallStaticObjectMethod(bc, m, w, h, cfg);
  if (env->ExceptionCheck()) return nullptr;  // bellek yetmezse Kotlin'e taşınır
  return b;
}

// [taşma, kontrast, döngü sayısı, (bayrak: 1 delik, 2 ağız, 4 iç halka; n; x, y ...)...]
std::vector<double> Encode(const Segmentation& s) {
  std::vector<double> o{s.touchesBorder ? 1.0 : 0.0, s.contrast, (double)s.loops.size()};
  for (const RawLoop& l : s.loops) {
    o.push_back((l.hole ? 1 : 0) + (l.rim ? 2 : 0) + (l.inner ? 4 : 0));
    o.push_back((double)(l.pts.size() / 2));
    o.insert(o.end(), l.pts.begin(), l.pts.end());
  }
  return o;
}

bool Decode(const std::vector<double>& d, std::vector<RawLoop>& out) {
  if (d.size() < 3) return false;
  size_t k = 3;
  for (int i = 0; i < (int)d[2]; ++i) {
    if (k + 2 > d.size()) return false;
    const int fl = (int)d[k];
    const size_t n = (size_t)d[k + 1];
    k += 2;
    if (k + 2 * n > d.size()) return false;
    RawLoop l;
    l.hole = fl & 1;
    l.rim = fl & 2;
    l.inner = fl & 4;
    l.pts.assign(d.begin() + (long)k, d.begin() + (long)(k + 2 * n));
    k += 2 * n;
    out.push_back(std::move(l));
  }
  return !out.empty();
}

}  // namespace

// Canlı önizleme: gri düzlemde parayı arar.
// Dönüş (10 sayı): bulundu, cx, cy, a, b, kapsama, kontrast, bulanıklık, parlaklık, patlama oranı
extern "C" JNIEXPORT jdoubleArray JNICALL
Java_com_mertkaradag_stepviewer_photocad_VisionNative_findCoin(JNIEnv* env, jobject /*thiz*/, jobject yBuf,
                                                              jint w, jint h, jint stride, jdouble hx, jdouble hy,
                                                              jdouble hr) {
  std::vector<double> o(10, 0);
  const uint8_t* y = static_cast<const uint8_t*>(env->GetDirectBufferAddress(yBuf));
  const jlong cap = env->GetDirectBufferCapacity(yBuf);
  if (y != nullptr && w > 0 && h > 0 && stride >= w && cap >= (jlong)stride * (h - 1) + w) {
    const CoinFit c = FindCoinGray(y, w, h, stride, hx, hy, hr);
    double clip = 0;
    int n = 0, hist[256] = {};
    for (int j = 0; j < h; j += 8)
      for (int i = 0; i < w; i += 8, ++n) {
        const int v = y[(size_t)j * stride + i];
        ++hist[v];
        clip += v >= 252;
      }
    int bright = 255;  // en parlak %1'in sınırı
    for (int left = n / 100; bright > 0 && left >= hist[bright]; --bright) left -= hist[bright];
    o = {c.ok ? 1.0 : 0.0, c.cx, c.cy, c.a, c.b, c.coverage, c.contrast, c.blur, (double)bright, clip / std::max(1, n)};
  }
  return ToJava(env, o);
}

// params: hx, hy, hr, para çapı, para kalınlığı, odak (px), eğim biliniyor mu, ux, uy, uz, hassasiyet
// Dönüş: Object[3] = { double[] meta, Bitmap düzeltilmiş (ya da null), double[] ham kontur (ya da null) }
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_mertkaradag_stepviewer_photocad_VisionNative_analyze(JNIEnv* env, jobject /*thiz*/, jobject photo,
                                                             jdoubleArray jparams) {
  jclass objCls = env->FindClass("java/lang/Object");
  jobjectArray res = env->NewObjectArray(3, objCls, nullptr);
  const std::vector<double> p = Doubles(env, jparams);
  std::vector<double> meta(kMetaCount, 0);
  auto finish = [&](int status) {
    meta[kStatus] = status;
    jdoubleArray m = ToJava(env, meta);
    env->SetObjectArrayElement(res, 0, m);
    return res;
  };
  if (p.size() < 11) return finish(kNoCoin);
  Rectified r1;
  SegmentOptions so;
  so.sensitivity = p[10];
  {
    Pixels px(env, photo);
    if (px.data == nullptr) return finish(kNoCoin);
    const ImageView img = px.view();
    const Quality q = MeasureQuality(img);
    meta[kBrightness] = q.brightness;
    meta[kClipped] = q.clipped;
    const CoinFit c = FindCoin(img, p[0], p[1], p[2]);
    meta[kCoinCx] = c.cx;
    meta[kCoinCy] = c.cy;
    meta[kCoinA] = c.a;
    meta[kCoinB] = c.b;
    meta[kCoinAngle] = c.angle;
    meta[kCoinCoverage] = c.coverage;
    meta[kCoinContrast] = c.contrast;
    meta[kCoinBlur] = c.blur;
    if (!c.ok) return finish(kNoCoin);
    const double up[3] = {p[7], p[8], p[9]};
    Pose pose = SolvePose(c, p[3], p[4], p[5], img.w, img.h, p[6] > 0.5 ? up : nullptr);
    if (!pose.ok) return finish(kNoPose);
    double rot = 0;
    {
      Rectified r0;
      if (!Rectify(img, pose, p[3], 0, 1000, r0)) return finish(kNoPose);
      so.coinX = r0.coinX;
      so.coinY = r0.coinY;
      so.coinR = r0.coinR;
      so.findInner = false;
      Segmentation g0 = SegmentPart({r0.rgba.data(), r0.w, r0.h, r0.w * 4}, so);
      // Eğim parçanın dik kenarlarıyla düzeltilir; yön yeni duruşa göre yeniden ölçülür
      if (g0.ok && TiltFromEdges(pose, c, p[3], p[4], img.w, img.h, r0, g0.loops[0]) &&
          Rectify(img, pose, p[3], 0, 1000, r0)) {
        so.coinX = r0.coinX;
        so.coinY = r0.coinY;
        so.coinR = r0.coinR;
        g0 = SegmentPart({r0.rgba.data(), r0.w, r0.h, r0.w * 4}, so);
      }
      if (g0.ok) rot = g0.dominantAngle;
    }
    meta[kFocal] = pose.f;
    meta[kPoseCx] = pose.cx;
    meta[kPoseCy] = pose.cy;
    meta[kN0] = pose.n[0];
    meta[kN1] = pose.n[1];
    meta[kN2] = pose.n[2];
    meta[kHeight] = pose.height;
    meta[kTilt] = pose.tiltDeg;
    meta[kCoinError] = pose.coinError;
    meta[kCoinX] = pose.coinX;
    meta[kCoinY] = pose.coinY;
    meta[kTiltSigma] = pose.tiltSigma;
    if (!Rectify(img, pose, p[3], rot, 2600, r1)) return finish(kNoPose);
  }
  meta[kMm] = r1.mm;
  meta[kRot] = r1.rot;
  meta[kX0] = r1.x0;
  meta[kY0] = r1.y0;
  meta[kFootX] = r1.footX;
  meta[kFootY] = r1.footY;
  meta[kRectCoinX] = r1.coinX;
  meta[kRectCoinY] = r1.coinY;
  meta[kRectCoinR] = r1.coinR;
  meta[kRectW] = r1.w;
  meta[kRectH] = r1.h;
  jobject bmp = NewBitmap(env, r1.w, r1.h);
  if (bmp == nullptr) return nullptr;
  {
    Pixels out(env, bmp);
    if (out.data == nullptr) return finish(kNoPose);
    for (int y = 0; y < r1.h; ++y)
      std::memcpy(static_cast<uint8_t*>(out.data) + (size_t)y * out.info.stride, &r1.rgba[(size_t)y * r1.w * 4],
                  (size_t)r1.w * 4);
  }
  env->SetObjectArrayElement(res, 1, bmp);
  so.coinX = r1.coinX;
  so.coinY = r1.coinY;
  so.coinR = r1.coinR;
  so.footX = r1.footX;
  so.footY = r1.footY;
  so.findInner = true;
  const Segmentation g1 = SegmentPart({r1.rgba.data(), r1.w, r1.h, r1.w * 4}, so);
  if (!g1.ok) return finish(kNoPart);
  meta[kTouches] = g1.touchesBorder;
  meta[kContrast] = g1.contrast;
  env->SetObjectArrayElement(res, 2, ToJava(env, Encode(g1)));
  return finish(kOk);
}

// Düzeltilmiş görüntüde parçayı yeniden seçer (parçaya dokunma / hassasiyet). Bulunamazsa null.
extern "C" JNIEXPORT jdoubleArray JNICALL
Java_com_mertkaradag_stepviewer_photocad_VisionNative_segment(JNIEnv* env, jobject /*thiz*/, jobject rect,
                                                             jdoubleArray jmeta, jdouble sensitivity, jdouble seedX,
                                                             jdouble seedY) {
  const std::vector<double> m = Doubles(env, jmeta);
  Pixels px(env, rect);
  if (m.size() < kMetaCount || px.data == nullptr) return nullptr;
  SegmentOptions so;
  so.sensitivity = sensitivity;
  so.seedX = seedX;
  so.seedY = seedY;
  so.coinX = m[kRectCoinX];
  so.coinY = m[kRectCoinY];
  so.coinR = m[kRectCoinR];
  so.footX = m[kFootX];
  so.footY = m[kFootY];
  const Segmentation g = SegmentPart(px.view(), so);
  return g.ok ? ToJava(env, Encode(g)) : nullptr;
}

// opts: mm, yükseklik, ayakX, ayakY, kalınlık, ek ölçek, ayrıntı, yuvarlama adımı, akıllı düzeltme
// Dönüş: [gürültü, en, boy, rot, ölçek, eş delik, simetri, n, (kaynak, iç, 1, cx, cy, r | kaynak, iç, 0, m, x, y, b ...)...]
extern "C" JNIEXPORT jdoubleArray JNICALL
Java_com_mertkaradag_stepviewer_photocad_VisionNative_fit(JNIEnv* env, jobject /*thiz*/, jdoubleArray jraw,
                                                         jdoubleArray jopts) {
  const std::vector<double> o = Doubles(env, jopts);
  std::vector<RawLoop> raw;
  if (o.size() < 9 || !Decode(Doubles(env, jraw), raw)) return nullptr;
  FitOptions f;
  f.mm = o[0];
  f.height = o[1];
  f.footX = o[2];
  f.footY = o[3];
  f.thickness = o[4];
  f.extraScale = o[5];
  f.detail = o[6];
  f.roundStep = o[7];
  f.tidy = o[8] > 0.5;
  const FitResult r = FitLoops(raw, f);
  if (!r.ok) return nullptr;
  std::vector<double> d{r.noise, r.width, r.heightMm, r.rot, r.scale, (double)r.equalHoles, (double)r.symmetric, (double)r.loops.size()};
  for (const FitLoop& l : r.loops) {
    d.push_back(l.src);
    d.push_back(l.inner);
    d.push_back(l.circle);
    if (l.circle) {
      d.insert(d.end(), {l.cx, l.cy, l.r});
    } else {
      d.push_back((double)(l.v.size() / 3));
      d.insert(d.end(), l.v.begin(), l.v.end());
    }
  }
  return ToJava(env, d);
}

extern "C" JNIEXPORT jdouble JNICALL
Java_com_mertkaradag_stepviewer_photocad_VisionNative_estimate(JNIEnv* env, jobject /*thiz*/, jdoubleArray jmeta,
                                                              jdouble length, jdouble coinDistance, jdouble thickness,
                                                              jdouble noise, jboolean calibrated) {
  const std::vector<double> m = Doubles(env, jmeta);
  if (m.size() < kMetaCount) return 0;
  Pose p;
  p.ok = true;
  p.f = m[kFocal];
  p.height = m[kHeight];
  p.tiltDeg = m[kTilt];
  p.coinError = m[kCoinError];
  p.tiltSigma = m[kTiltSigma];
  return EstimateError(p, length, coinDistance, thickness, noise, calibrated);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_mertkaradag_stepviewer_photocad_VisionNative_writeDxf(JNIEnv* env, jobject /*thiz*/, jdoubleArray jsketch,
                                                              jdoubleArray jfeatures, jstring jpath) {
  const std::vector<double> s = Doubles(env, jsketch), f = Doubles(env, jfeatures);
  stepviewer::Sketch sk;
  if (!stepviewer::DecodeSketch(s.data(), s.size(), sk) || jpath == nullptr) return JNI_FALSE;
  const char* c = env->GetStringUTFChars(jpath, nullptr);
  const std::string path(c != nullptr ? c : "");
  if (c != nullptr) env->ReleaseStringUTFChars(jpath, c);
  return stepviewer::WriteSketchDxf(sk, stepviewer::DecodeFeatures(f.data(), f.size()), path);
}

// Birden çok fotoğraftan tek parça. raws / metas: görünüş başına ham kontur ve ölçüm bilgisi (yoksa null).
// opts: akıllı düzeltme, yuvarlama adımı, kumpas X, Y, Z, ayrıntı x3, n, (eksen, from, to, değer)...,
//       m, (görünüş, u, v, h, durum)..., eğim durumu, eğimler x9
// Dönüş: [boy x3, hata x3, fark x3, uyuşmazlık x3, sapma, tutarsızlık, hacim, yatış, uç ters, yuvarlak değil,
//         nProfil, (x, r, bulge)..., nBlok, (görünüş, u0, v0, u1, v1, h0, h1, görüldü, sor, durum)...,
//         3 x (var, çeyrek dönüş, karşı yüz, gürültü, piksel x6, n, (kaynak, iç, çıkıntı, 1, cx, cy, r | ..., 0, m, x, y, b ..., iz var, iz)...)]
//         iz (piksel): dairede cx, cy, r; ötekilerde köşe başına x, y. Sonda: eğim durumu, eğimler x9
extern "C" JNIEXPORT jdoubleArray JNICALL
Java_com_mertkaradag_stepviewer_photocad_VisionNative_fuse(JNIEnv* env, jobject /*thiz*/, jboolean turned,
                                                          jobjectArray jraws, jobjectArray jmetas, jdoubleArray jopts) {
  const std::vector<double> o = Doubles(env, jopts);
  if (o.size() < 10 || jraws == nullptr || jmetas == nullptr || env->GetArrayLength(jraws) < 3 ||
      env->GetArrayLength(jmetas) < 3)
    return nullptr;
  ViewPhoto ph[3];
  for (int v = 0; v < 3; ++v) {
    jdoubleArray jr = static_cast<jdoubleArray>(env->GetObjectArrayElement(jraws, v));
    jdoubleArray jm = static_cast<jdoubleArray>(env->GetObjectArrayElement(jmetas, v));
    const std::vector<double> m = Doubles(env, jm);
    if (jr != nullptr && m.size() >= kMetaCount && Decode(Doubles(env, jr), ph[v].loops)) {
      ViewPhoto& p = ph[v];
      p.present = true;
      p.mm = m[kMm];
      p.footX = m[kFootX];
      p.footY = m[kFootY];
      p.coinX = m[kRectCoinX];
      p.coinY = m[kRectCoinY];
      p.turn = m[kRot];
      p.detail = o[5 + v];
      p.pose.ok = true;
      p.pose.f = m[kFocal];
      p.pose.height = m[kHeight];
      p.pose.tiltDeg = m[kTilt];
      p.pose.coinError = m[kCoinError];
      p.pose.tiltSigma = m[kTiltSigma];
    }
    if (jr != nullptr) env->DeleteLocalRef(jr);
    if (jm != nullptr) env->DeleteLocalRef(jm);
  }
  FuseOptions f;
  f.tidy = o[0] > 0.5;
  f.roundStep = o[1];
  for (int i = 0; i < 3; ++i) f.caliper[i] = o[2 + i];
  size_t k = 8;
  for (int n = (int)o[k++]; n > 0 && k + 4 <= o.size(); --n, k += 4)
    f.edits.push_back({(int)o[k], o[k + 1], o[k + 2], o[k + 3]});
  if (k < o.size())
    for (int n = (int)o[k++]; n > 0 && k + 5 <= o.size(); --n, k += 5)
      f.choices.push_back({(int)o[k], o[k + 1], o[k + 2], o[k + 3], (int)o[k + 4]});
  if (k + 10 <= o.size()) {
    f.tiltMode = (int)o[k++];
    for (int i = 0; i < 9; ++i) f.tilts[i / 3][i % 3] = o[k++];
  }
  const FuseResult r = turned ? FuseTurned(ph[1], ph[0], f) : FuseViews(ph, f);
  if (!r.ok) return nullptr;
  std::vector<double> d;
  d.insert(d.end(), r.size, r.size + 3);
  d.insert(d.end(), r.error, r.error + 3);
  d.insert(d.end(), r.diff, r.diff + 3);
  for (bool m : r.mismatch) d.push_back(m);
  d.insert(d.end(), {r.fit, r.inconsistency, r.hullVolume, r.tiltDeg, r.endFlipped ? 1.0 : 0.0, r.notRound ? 1.0 : 0.0});
  d.push_back((double)(r.profile.size() / 3));
  d.insert(d.end(), r.profile.begin(), r.profile.end());
  d.push_back((double)r.blocks.size());
  for (const Block& b : r.blocks)
    d.insert(d.end(), {(double)b.view, b.u0, b.v0, b.u1, b.v1, b.h0, b.h1, b.seen ? 1.0 : 0.0, b.ask ? 1.0 : 0.0, (double)b.state});
  for (const FusedView& v : r.view) {
    d.insert(d.end(), {v.present ? 1.0 : 0.0, (double)v.rot, v.back ? 1.0 : 0.0, v.noise});
    d.insert(d.end(), v.toPixel, v.toPixel + 6);
    d.push_back((double)v.loops.size());
    for (size_t i = 0; i < v.loops.size(); ++i) {
      const FitLoop& l = v.loops[i];
      d.insert(d.end(), {(double)l.src, l.inner ? 1.0 : 0.0, i < v.boss.size() && v.boss[i] ? 1.0 : 0.0, l.circle ? 1.0 : 0.0});
      if (l.circle) {
        d.insert(d.end(), {l.cx, l.cy, l.r});
      } else {
        d.push_back((double)(l.v.size() / 3));
        d.insert(d.end(), l.v.begin(), l.v.end());
      }
      const bool seen = i < v.trace.size() && !v.trace[i].empty();
      d.push_back(seen);
      if (seen && !l.circle) d.push_back((double)(v.trace[i].size() / 3));
      if (seen) d.insert(d.end(), v.trace[i].begin(), v.trace[i].end());
    }
  }
  d.push_back(r.tiltMode);
  d.insert(d.end(), &r.tilts[0][0], &r.tilts[0][0] + 9);
  return ToJava(env, d);
}
