// Fotoğraftan model köprüsü. Kotlin tarafı: com.mertkaradag.stepviewer.photocad.PhotoCadNative
#include <jni.h>

#include <string>
#include <vector>

#include "photo_cad.h"

namespace {

bool ReadSketch(JNIEnv* env, jdoubleArray arr, stepviewer::Sketch& out) {
  if (arr == nullptr) return false;
  const jsize n = env->GetArrayLength(arr);
  std::vector<double> data(static_cast<size_t>(n));
  env->GetDoubleArrayRegion(arr, 0, n, data.data());
  return stepviewer::DecodeSketch(data.data(), data.size(), out);
}

std::string ToString(JNIEnv* env, jstring s) {
  if (s == nullptr) return {};
  const char* c = env->GetStringUTFChars(s, nullptr);
  std::string r(c != nullptr ? c : "");
  if (c != nullptr) env->ReleaseStringUTFChars(s, c);
  return r;
}

void ThrowIo(JNIEnv* env, const std::string& msg) {
  jclass cls = env->FindClass("java/io/IOException");
  if (cls != nullptr) env->ThrowNew(cls, msg.c_str());
}

}  // namespace

// Dönüş: [hacim mm³, en, derinlik, yükseklik]; hata durumunda IOException(kod).
extern "C" JNIEXPORT jdoubleArray JNICALL
Java_com_mertkaradag_stepviewer_photocad_PhotoCadNative_buildSolid(
    JNIEnv* env, jobject /*thiz*/, jint mode, jdoubleArray sketchA, jdoubleArray sketchB,
    jdoubleArray sketchC, jdouble param, jint axis, jint flags, jdoubleArray features, jstring outPath,
    jstring name) {
  stepviewer::Sketch a, b, c;
  if (!ReadSketch(env, sketchA, a)) {
    ThrowIo(env, "open_profile");
    return nullptr;
  }
  if (mode == static_cast<jint>(stepviewer::PhotoCadMode::TwoView) && !ReadSketch(env, sketchB, b)) {
    ThrowIo(env, "open_profile");
    return nullptr;
  }
  if (sketchC != nullptr && !ReadSketch(env, sketchC, c)) c.clear();
  std::vector<stepviewer::HoleFeature> feat;
  if (features != nullptr) {
    std::vector<double> d(static_cast<size_t>(env->GetArrayLength(features)));
    env->GetDoubleArrayRegion(features, 0, static_cast<jsize>(d.size()), d.data());
    feat = stepviewer::DecodeFeatures(d.data(), d.size());
  }
  const stepviewer::PhotoCadResult r = stepviewer::BuildPhotoSolid(
      static_cast<stepviewer::PhotoCadMode>(mode), a, b, param, axis, ToString(env, outPath),
      ToString(env, name), c, flags, feat);
  if (!r.ok) {
    ThrowIo(env, r.error.empty() ? "build_failed" : r.error);
    return nullptr;
  }
  const double out[4] = {r.volume, r.size[0], r.size[1], r.size[2]};
  jdoubleArray arr = env->NewDoubleArray(4);
  if (arr != nullptr) env->SetDoubleArrayRegion(arr, 0, 4, out);
  return arr;
}

// Üç görünüşten ya da yarım profilden katı. params: karşı yüz x3, X, Y, Z, hacim, nProfil, (x, r, bulge)...,
// nBlok, (görünüş, u0, v0, u1, v1, h0, h1, durum)...  Dönüş ve hatalar buildSolid ile aynı.
extern "C" JNIEXPORT jdoubleArray JNICALL
Java_com_mertkaradag_stepviewer_photocad_PhotoCadNative_buildViews(
    JNIEnv* env, jobject /*thiz*/, jobjectArray sketches, jobjectArray features, jdoubleArray params,
    jstring outPath, jstring name) {
  auto doubles = [&](jdoubleArray a) {
    std::vector<double> d;
    if (a != nullptr) {
      d.resize(static_cast<size_t>(env->GetArrayLength(a)));
      env->GetDoubleArrayRegion(a, 0, static_cast<jsize>(d.size()), d.data());
    }
    return d;
  };
  const std::vector<double> p = doubles(params);
  if (sketches == nullptr || features == nullptr || env->GetArrayLength(sketches) < 3 ||
      env->GetArrayLength(features) < 3 || p.size() < 9) {
    ThrowIo(env, "bad_param");
    return nullptr;
  }
  stepviewer::ViewsInput in;
  for (int v = 0; v < 3; ++v) {
    jdoubleArray s = static_cast<jdoubleArray>(env->GetObjectArrayElement(sketches, v));
    jdoubleArray f = static_cast<jdoubleArray>(env->GetObjectArrayElement(features, v));
    if (s != nullptr && !ReadSketch(env, s, in.view[v])) {
      ThrowIo(env, "open_profile");
      return nullptr;
    }
    const std::vector<double> d = doubles(f);
    in.features[v] = stepviewer::DecodeFeatures(d.data(), d.size());
    in.back[v] = p[v] > 0.5;
    in.size[v] = p[3 + v];
    if (s != nullptr) env->DeleteLocalRef(s);
    if (f != nullptr) env->DeleteLocalRef(f);
  }
  in.hullVolume = p[6];
  size_t k = 7;
  const size_t np = static_cast<size_t>(p[k++]);
  if (k + 3 * np + 1 > p.size()) {
    ThrowIo(env, "bad_param");
    return nullptr;
  }
  in.profile.assign(p.begin() + static_cast<long>(k), p.begin() + static_cast<long>(k + 3 * np));
  k += 3 * np;
  for (int n = static_cast<int>(p[k++]); n > 0 && k + 8 <= p.size(); --n, k += 8)
    in.blocks.push_back({static_cast<int>(p[k]), p[k + 1], p[k + 2], p[k + 3], p[k + 4], p[k + 5], p[k + 6], static_cast<int>(p[k + 7])});
  const stepviewer::PhotoCadResult r = stepviewer::BuildViewsSolid(in, ToString(env, outPath), ToString(env, name));
  if (!r.ok) {
    ThrowIo(env, r.error.empty() ? "build_failed" : r.error);
    return nullptr;
  }
  const double out[4] = {r.volume, r.size[0], r.size[1], r.size[2]};
  jdoubleArray arr = env->NewDoubleArray(4);
  if (arr != nullptr) env->SetDoubleArrayRegion(arr, 0, 4, out);
  return arr;
}
