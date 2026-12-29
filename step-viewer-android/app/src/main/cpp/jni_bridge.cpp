// Kotlin <-> C++ köprüsü.
// Kotlin tarafı: com.mertkaradag.stepviewer.StepNative
#include <android/log.h>
#include <jni.h>

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "drawing_sheet.h"
#include "drawing_views.h"
#include "dxf_export.h"
#include "hole_finder.h"
#include "sheet_unfold.h"
#include "step_mesher.h"

#define LOG_TAG "StepViewer"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

namespace {

// Son yüklenen modelin gerçek geometrileri (ölçüm için). İndeks = kimlik.
struct ModelStore {
  std::mutex mutex;
  std::vector<TopoDS_Edge> edges;
  std::vector<TopoDS_Face> faces;
  std::vector<TopoDS_Shape> parts;
  std::vector<int32_t> partFaceOffsets;  // parça i -> yüzeyler
  // Mesh dosyalarında (OBJ, STL, ...) ölçüm bu geometriden yapılır; CAD'de boş.
  std::shared_ptr<stepviewer::MeshGeometry> mesh;
  // STEP PMI (ölçü, tolerans, referans)
  stepviewer::PmiData pmi;

  void Clear() {
    std::lock_guard<std::mutex> lock(mutex);
    pmi = stepviewer::PmiData();
    std::vector<TopoDS_Edge>().swap(edges);
    std::vector<TopoDS_Face>().swap(faces);
    std::vector<TopoDS_Shape>().swap(parts);
    std::vector<int32_t>().swap(partFaceOffsets);
    mesh.reset();
  }
};
ModelStore gStore;

std::shared_ptr<stepviewer::MeshGeometry> CurrentMesh() {
  std::lock_guard<std::mutex> lock(gStore.mutex);
  return gStore.mesh;
}

constexpr jint kKindEdge = 0;
constexpr jint kKindFace = 1;

bool GetStoredShape(jint kind, jint id, TopoDS_Shape& shape) {
  std::lock_guard<std::mutex> lock(gStore.mutex);
  if (id < 0) return false;
  const size_t i = static_cast<size_t>(id);
  if (kind == kKindEdge && i < gStore.edges.size()) {
    shape = gStore.edges[i];
    return true;
  }
  if (kind == kKindFace && i < gStore.faces.size()) {
    shape = gStore.faces[i];
    return true;
  }
  return false;
}

jdoubleArray ToJava(JNIEnv* env, const std::vector<double>& v) {
  jdoubleArray arr = env->NewDoubleArray(static_cast<jsize>(v.size()));
  if (arr != nullptr) env->SetDoubleArrayRegion(arr, 0, static_cast<jsize>(v.size()), v.data());
  return arr;
}

jintArray ToJava(JNIEnv* env, const std::vector<int32_t>& v) {
  jintArray arr = env->NewIntArray(static_cast<jsize>(v.size()));
  if (arr != nullptr) env->SetIntArrayRegion(arr, 0, static_cast<jsize>(v.size()), v.data());
  return arr;
}

jfloatArray ToJava(JNIEnv* env, const float* data, size_t n) {
  jfloatArray arr = env->NewFloatArray(static_cast<jsize>(n));
  if (arr != nullptr) env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(n), data);
  return arr;
}

void ThrowIOException(JNIEnv* env, const std::string& message) {
  jclass cls = env->FindClass("java/io/IOException");
  if (cls != nullptr) env->ThrowNew(cls, message.c_str());
}

template <typename T>
void ReleaseVector(std::vector<T>& v) {
  std::vector<T>().swap(v);
}

}  // namespace

extern "C" JNIEXPORT jobject JNICALL
Java_com_mertkaradag_stepviewer_StepNative_loadModel(JNIEnv* env, jobject /*thiz*/, jstring jpath,
                                                     jdouble relativeDeflection) {
  const char* cpath = env->GetStringUTFChars(jpath, nullptr);
  const std::string path(cpath);
  env->ReleaseStringUTFChars(jpath, cpath);

  stepviewer::MeshOptions options;
  if (relativeDeflection > 0.0) options.relativeDeflection = relativeDeflection;

  gStore.Clear();  // eski modelin belleğini bırak

  stepviewer::MeshData mesh;
  std::string error;
  if (!stepviewer::LoadModelFile(path, options, mesh, error)) {
    ThrowIOException(env, error);
    return nullptr;
  }
  LOGI("Yuklendi: %d parca, %d yuzey, %zu ucgen", mesh.partCount(), mesh.faceCount(),
       mesh.triangleCount());

  // Büyük dizileri Java'ya kopyaladıktan hemen sonra C++ tarafında serbest bırak.
  jfloatArray jverts = ToJava(env, mesh.vertices.data(), mesh.vertices.size());
  if (jverts == nullptr) return nullptr;  // OutOfMemoryError zaten fırlatıldı
  ReleaseVector(mesh.vertices);

  jintArray jidx = env->NewIntArray(static_cast<jsize>(mesh.indices.size()));
  if (jidx == nullptr) return nullptr;
  env->SetIntArrayRegion(jidx, 0, static_cast<jsize>(mesh.indices.size()),
                         reinterpret_cast<const jint*>(mesh.indices.data()));
  ReleaseVector(mesh.indices);

  jfloatArray jedges = ToJava(env, mesh.edges.data(), mesh.edges.size());
  if (jedges == nullptr) return nullptr;
  ReleaseVector(mesh.edges);

  jintArray jfaceOff = ToJava(env, mesh.faceOffsets);
  jintArray jedgeOff = ToJava(env, mesh.edgeOffsets);
  jintArray jpartFace = ToJava(env, mesh.partFaceOffsets);
  jintArray jpartEdge = ToJava(env, mesh.partEdgeOffsets);
  const float bbox[6] = {mesh.bboxMin[0], mesh.bboxMin[1], mesh.bboxMin[2],
                         mesh.bboxMax[0], mesh.bboxMax[1], mesh.bboxMax[2]};
  jfloatArray jbbox = ToJava(env, bbox, 6);

  // Ağaç: isimler tek bir UTF-8 bayt dizisinde '\n' ile ayrılmış olarak gider
  // (JNI'nin "modified UTF-8" kısıtlarına takılmamak için).
  std::string names;
  std::vector<int32_t> depth, leafStart, leafEnd, isAsm;
  for (const auto& n : mesh.tree) {
    std::string name = n.name;
    for (char& c : name) {
      if (c == '\n' || c == '\r') c = ' ';
    }
    names += name;
    names += '\n';
    depth.push_back(n.depth);
    leafStart.push_back(n.leafStart);
    leafEnd.push_back(n.leafEnd);
    isAsm.push_back(n.isAssembly ? 1 : 0);
  }
  jbyteArray jnames = env->NewByteArray(static_cast<jsize>(names.size()));
  if (jnames == nullptr) return nullptr;
  env->SetByteArrayRegion(jnames, 0, static_cast<jsize>(names.size()),
                          reinterpret_cast<const jbyte*>(names.data()));
  jintArray jdepth = ToJava(env, depth);
  jintArray jleafStart = ToJava(env, leafStart);
  jintArray jleafEnd = ToJava(env, leafEnd);
  jintArray jisAsm = ToJava(env, isAsm);
  if (!jfaceOff || !jedgeOff || !jpartFace || !jpartEdge || !jbbox || !jdepth || !jleafStart ||
      !jleafEnd || !jisAsm) {
    return nullptr;
  }

  jclass meshClass = env->FindClass("com/mertkaradag/stepviewer/StepMesh");
  if (meshClass == nullptr) return nullptr;
  jmethodID ctor =
      env->GetMethodID(meshClass, "<init>", "([F[I[F[I[I[I[I[F[B[I[I[I[II)V");
  if (ctor == nullptr) return nullptr;
  jobject result = env->NewObject(meshClass, ctor, jverts, jidx, jedges, jfaceOff, jedgeOff,
                                  jpartFace, jpartEdge, jbbox, jnames, jdepth, jleafStart,
                                  jleafEnd, jisAsm, static_cast<jint>(mesh.format));
  if (result != nullptr) {
    std::lock_guard<std::mutex> lock(gStore.mutex);
    gStore.edges = std::move(mesh.edgeShapes);
    gStore.faces = std::move(mesh.faceShapes);
    gStore.parts = std::move(mesh.partShapes);
    gStore.partFaceOffsets = std::move(mesh.partFaceOffsets);
    gStore.pmi = std::move(mesh.pmi);
    gStore.mesh = std::move(mesh.meshGeometry);
  }
  return result;
}

// Dönüş: [tür, uzunluk, alan, yarıçap, yarıçap2, açı, cx, cy, cz, dx, dy, dz] veya null
extern "C" JNIEXPORT jdoubleArray JNICALL
Java_com_mertkaradag_stepviewer_StepNative_shapeInfo(JNIEnv* env, jobject /*thiz*/, jint kind,
                                                     jint id) {
  TopoDS_Shape shape;
  stepviewer::ShapeInfo i;
  if (auto mesh = CurrentMesh()) {
    if (!stepviewer::MeshFeatureInfo(*mesh, kind, id, i)) return nullptr;
  } else if (!GetStoredShape(kind, id, shape) || !stepviewer::GetShapeInfo(shape, i)) {
    return nullptr;
  }
  return ToJava(env, std::vector<double>{static_cast<double>(i.kind), i.length, i.area, i.radius, i.radius2,
                      i.angleDeg, i.center[0], i.center[1], i.center[2], i.dir[0], i.dir[1],
                      i.dir[2], i.perimeter});
}

// Dönüş: [mesafe, p1x, p1y, p1z, p2x, p2y, p2z, açı, merkez/eksen mesafesi, paralel düzlem
// mesafesi] (yoksa -1) veya null
extern "C" JNIEXPORT jdoubleArray JNICALL
Java_com_mertkaradag_stepviewer_StepNative_measurePair(JNIEnv* env, jobject /*thiz*/,
                                                       jint kindA, jint idA, jint kindB,
                                                       jint idB) {
  TopoDS_Shape a, b;
  stepviewer::PairMeasure m;
  if (auto mesh = CurrentMesh()) {
    if (!stepviewer::MeshMeasurePair(*mesh, kindA, idA, kindB, idB, m)) return nullptr;
  } else if (!GetStoredShape(kindA, idA, a) || !GetStoredShape(kindB, idB, b) ||
             !stepviewer::MeasurePair(a, b, m)) {
    return nullptr;
  }
  return ToJava(env, std::vector<double>{m.distance, m.p1[0], m.p1[1], m.p1[2], m.p2[0], m.p2[1], m.p2[2],
                      m.angleDeg, m.centerDistance, m.parallelDistance});
}

// Nokta ile kenar/yüzey arası. Dönüş: [mesafe, nokta xyz, en yakın nokta xyz] veya null
extern "C" JNIEXPORT jdoubleArray JNICALL
Java_com_mertkaradag_stepviewer_StepNative_measurePoint(JNIEnv* env, jobject /*thiz*/, jdouble x,
                                                        jdouble y, jdouble z, jint kind, jint id) {
  const double p[3] = {x, y, z};
  stepviewer::PairMeasure m;
  if (auto mesh = CurrentMesh()) {
    if (!stepviewer::MeshMeasurePoint(*mesh, p, kind, id, m)) return nullptr;
  } else {
    TopoDS_Shape s;
    if (!GetStoredShape(kind, id, s) || !stepviewer::MeasurePointShape(p, s, m)) return nullptr;
  }
  return ToJava(env, std::vector<double>{m.distance, m.p1[0], m.p1[1], m.p1[2], m.p2[0], m.p2[1],
                                         m.p2[2]});
}

// partIds null ise tüm model. Dönüş: [hacim, alan, cx, cy, cz, katı var mı (1/0)] veya null
extern "C" JNIEXPORT jdoubleArray JNICALL
Java_com_mertkaradag_stepviewer_StepNative_massProps(JNIEnv* env, jobject /*thiz*/,
                                                     jintArray jpartIds) {
  if (auto mesh = CurrentMesh()) {
    std::vector<int> ids;
    if (jpartIds != nullptr) {
      const jsize n = env->GetArrayLength(jpartIds);
      std::vector<jint> raw(static_cast<size_t>(n));
      env->GetIntArrayRegion(jpartIds, 0, n, raw.data());
      ids.assign(raw.begin(), raw.end());
    }
    stepviewer::MassProps p;
    if (!stepviewer::MeshMassProps(*mesh, jpartIds != nullptr ? &ids : nullptr, p)) return nullptr;
    return ToJava(env, std::vector<double>{p.volume, p.area, p.center[0], p.center[1], p.center[2],
                                           p.hasSolids ? 1.0 : 0.0});
  }
  std::vector<TopoDS_Shape> shapes;
  {
    std::lock_guard<std::mutex> lock(gStore.mutex);
    if (jpartIds == nullptr) {
      shapes = gStore.parts;
    } else {
      const jsize n = env->GetArrayLength(jpartIds);
      std::vector<jint> ids(static_cast<size_t>(n));
      env->GetIntArrayRegion(jpartIds, 0, n, ids.data());
      for (jint id : ids) {
        if (id >= 0 && static_cast<size_t>(id) < gStore.parts.size()) {
          shapes.push_back(gStore.parts[static_cast<size_t>(id)]);
        }
      }
    }
  }
  stepviewer::MassProps p;
  if (shapes.empty() || !stepviewer::ComputeMassProps(shapes, p)) return nullptr;
  return ToJava(env, std::vector<double>{p.volume, p.area, p.center[0], p.center[1], p.center[2],
                      p.hasSolids ? 1.0 : 0.0});
}

// PMI: [float[] segmentler, int[] (tür, segBaş, segSon, konumVar)*n, float[] konumlar, byte[] metinler]
// Metinler UTF-8, '\n' ile ayrılmış. PMI yoksa null.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_mertkaradag_stepviewer_StepNative_pmiData(JNIEnv* env, jobject /*thiz*/) {
  stepviewer::PmiData pmi;
  {
    std::lock_guard<std::mutex> lock(gStore.mutex);
    if (gStore.pmi.items.empty()) return nullptr;
    pmi = gStore.pmi;
  }
  std::vector<int32_t> items;
  std::vector<float> anchors;
  std::string texts;
  for (const auto& it : pmi.items) {
    items.push_back(static_cast<int32_t>(it.kind));
    items.push_back(it.segStart);
    items.push_back(it.segEnd);
    items.push_back(it.hasAnchor ? 1 : 0);
    anchors.insert(anchors.end(), {it.anchor[0], it.anchor[1], it.anchor[2]});
    std::string t = it.text;
    for (char& c : t) {
      if (c == '\n' || c == '\r') c = ' ';
    }
    texts += t;
    texts += '\n';
  }
  jclass objClass = env->FindClass("java/lang/Object");
  if (objClass == nullptr) return nullptr;
  jobjectArray result = env->NewObjectArray(4, objClass, nullptr);
  if (result == nullptr) return nullptr;
  jfloatArray jsegs = ToJava(env, pmi.segments.data(), pmi.segments.size());
  jintArray jitems = ToJava(env, items);
  jfloatArray janchors = ToJava(env, anchors.data(), anchors.size());
  jbyteArray jtexts = env->NewByteArray(static_cast<jsize>(texts.size()));
  if (!jsegs || !jitems || !janchors || !jtexts) return nullptr;
  env->SetByteArrayRegion(jtexts, 0, static_cast<jsize>(texts.size()),
                          reinterpret_cast<const jbyte*>(texts.data()));
  env->SetObjectArrayElement(result, 0, jsegs);
  env->SetObjectArrayElement(result, 1, jitems);
  env->SetObjectArrayElement(result, 2, janchors);
  env->SetObjectArrayElement(result, 3, jtexts);
  return result;
}

// Delik tablosu (yalnızca CAD dosyaları).
// Dönüş: [double[] delik başına 17 değer, int[] yüzey kimlikleri] veya null.
// Değerler: parça, çap, derinlik, boydan boya (1/0), matkap ucu (1/0), kaçak çapı, kaçak derinliği,
// konik havşa çapı, konik havşa açısı, giriş xyz, yön xyz, yüzey başlangıcı, yüzey sayısı.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_mertkaradag_stepviewer_StepNative_holes(JNIEnv* env, jobject /*thiz*/) {
  std::vector<TopoDS_Face> faces;
  std::vector<TopoDS_Shape> parts;
  std::vector<int32_t> offsets;
  {
    std::lock_guard<std::mutex> lock(gStore.mutex);
    if (gStore.mesh || gStore.faces.empty()) return nullptr;
    faces = gStore.faces;
    parts = gStore.parts;
    offsets = gStore.partFaceOffsets;
  }
  std::vector<stepviewer::HoleInfo> holes;
  try {
    stepviewer::FindHoles(faces, offsets, parts, holes);
  } catch (const Standard_Failure&) {
    return nullptr;
  }
  std::vector<double> values;
  std::vector<int32_t> faceIds;
  values.reserve(holes.size() * 17);
  for (const auto& h : holes) {
    values.insert(values.end(),
                  {static_cast<double>(h.part), h.diameter, h.depth, h.through ? 1.0 : 0.0,
                   h.drillPoint ? 1.0 : 0.0, h.cboreDiameter, h.cboreDepth, h.csinkDiameter,
                   h.csinkAngle, h.entry[0], h.entry[1], h.entry[2], h.dir[0], h.dir[1], h.dir[2],
                   static_cast<double>(faceIds.size()), static_cast<double>(h.faces.size())});
    faceIds.insert(faceIds.end(), h.faces.begin(), h.faces.end());
  }
  jclass objClass = env->FindClass("java/lang/Object");
  if (objClass == nullptr) return nullptr;
  jobjectArray result = env->NewObjectArray(2, objClass, nullptr);
  if (result == nullptr) return nullptr;
  jdoubleArray jv = ToJava(env, values);
  jintArray jf = ToJava(env, faceIds);
  if (!jv || !jf) return nullptr;
  env->SetObjectArrayElement(result, 0, jv);
  env->SetObjectArrayElement(result, 1, jf);
  return result;
}

// Düz yüzü DXF olarak (yalnızca CAD). Dönüş: [byte[] DXF metni, double[] {genişlik, yükseklik,
// iç kontur sayısı}] veya yüz düz değilse null.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_mertkaradag_stepviewer_StepNative_faceDxf(JNIEnv* env, jobject /*thiz*/, jint faceId) {
  TopoDS_Shape shape;
  {
    std::lock_guard<std::mutex> lock(gStore.mutex);
    if (gStore.mesh) return nullptr;
  }
  if (!GetStoredShape(kKindFace, faceId, shape)) return nullptr;
  stepviewer::DxfResult r;
  if (!stepviewer::ExportFaceDxf(TopoDS::Face(shape), r)) return nullptr;
  jclass objClass = env->FindClass("java/lang/Object");
  if (objClass == nullptr) return nullptr;
  jobjectArray result = env->NewObjectArray(2, objClass, nullptr);
  if (result == nullptr) return nullptr;
  jbyteArray jtext = env->NewByteArray(static_cast<jsize>(r.text.size()));
  jdoubleArray jinfo = ToJava(env, std::vector<double>{r.width, r.height, static_cast<double>(r.innerLoops)});
  if (!jtext || !jinfo) return nullptr;
  env->SetByteArrayRegion(jtext, 0, static_cast<jsize>(r.text.size()),
                          reinterpret_cast<const jbyte*>(r.text.data()));
  env->SetObjectArrayElement(result, 0, jtext);
  env->SetObjectArrayElement(result, 1, jinfo);
  return result;
}

// Teknik resim görünüşleri (yalnızca CAD). partIds null ise tüm parçalar.
// Dönüş: [float[] segmentler (x1, y1, x2, y2), int[] görünüş başına (görünenBaş, görünenAdet,
// gizliBaş, gizliAdet) * 4, double[6] gerçek sınır kutusu (min xyz, max xyz)] veya null.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_mertkaradag_stepviewer_StepNative_drawingViews(JNIEnv* env, jobject /*thiz*/,
                                                        jintArray jpartIds, jboolean zUp,
                                                        jboolean hidden) {
  std::vector<TopoDS_Shape> shapes;
  {
    std::lock_guard<std::mutex> lock(gStore.mutex);
    if (gStore.mesh || gStore.parts.empty()) return nullptr;
    if (jpartIds == nullptr) {
      shapes = gStore.parts;
    } else {
      const jsize n = env->GetArrayLength(jpartIds);
      std::vector<jint> ids(static_cast<size_t>(n));
      env->GetIntArrayRegion(jpartIds, 0, n, ids.data());
      for (jint id : ids) {
        if (id >= 0 && static_cast<size_t>(id) < gStore.parts.size()) {
          shapes.push_back(gStore.parts[static_cast<size_t>(id)]);
        }
      }
    }
  }
  std::vector<stepviewer::DrawingView> views;
  try {
    if (!stepviewer::MakeDrawingViews(shapes, zUp, hidden, views)) return nullptr;
  } catch (const Standard_Failure&) {
    return nullptr;
  }
  std::vector<float> segs;
  std::vector<int32_t> ranges;
  for (const auto& v : views) {
    ranges.push_back(static_cast<int32_t>(segs.size() / 4));
    ranges.push_back(static_cast<int32_t>(v.visible.size() / 4));
    segs.insert(segs.end(), v.visible.begin(), v.visible.end());
    ranges.push_back(static_cast<int32_t>(segs.size() / 4));
    ranges.push_back(static_cast<int32_t>(v.hidden.size() / 4));
    segs.insert(segs.end(), v.hidden.begin(), v.hidden.end());
  }
  jclass objClass = env->FindClass("java/lang/Object");
  if (objClass == nullptr) return nullptr;
  jobjectArray result = env->NewObjectArray(3, objClass, nullptr);
  if (result == nullptr) return nullptr;
  Bnd_Box box;
  for (const auto& sh : shapes) {
    try {
      BRepBndLib::AddOptimal(sh, box, false, false);
    } catch (const Standard_Failure&) {
      BRepBndLib::Add(sh, box);
    }
  }
  double b[6] = {0, 0, 0, 0, 0, 0};
  if (!box.IsVoid()) box.Get(b[0], b[1], b[2], b[3], b[4], b[5]);
  jfloatArray js = ToJava(env, segs.data(), segs.size());
  jintArray jr = ToJava(env, ranges);
  jdoubleArray jb = ToJava(env, std::vector<double>(b, b + 6));
  if (!js || !jr || !jb) return nullptr;
  env->SetObjectArrayElement(result, 0, js);
  env->SetObjectArrayElement(result, 1, jr);
  env->SetObjectArrayElement(result, 2, jb);
  return result;
}

// Sac açınımı (yalnızca CAD). faceId < 0 ise parçanın en büyük düz yüzü taban olur.
// Dönüş: [byte[] DXF, double[] {durum, kalınlık, k, genişlik, yükseklik, alan, atlanan yüz},
// double[] büküm başına 9 değer (açı, iç R, boy, pay, yukarı 1/0, x1, y1, x2, y2),
// float[] kesim çizgileri, float[] büküm çizgileri] veya null.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_mertkaradag_stepviewer_StepNative_unfoldSheet(JNIEnv* env, jobject /*thiz*/, jint partId,
                                                       jint faceId, jdouble kFactor) {
  TopoDS_Shape part;
  TopoDS_Face base;
  {
    std::lock_guard<std::mutex> lock(gStore.mutex);
    if (gStore.mesh || partId < 0 || static_cast<size_t>(partId) >= gStore.parts.size()) return nullptr;
    part = gStore.parts[static_cast<size_t>(partId)];
    if (faceId >= 0 && static_cast<size_t>(faceId) < gStore.faces.size()) {
      base = gStore.faces[static_cast<size_t>(faceId)];
    }
  }
  stepviewer::SheetResult r;
  stepviewer::UnfoldSheet(part, base, kFactor, r);
  std::vector<double> info{static_cast<double>(r.status), r.thickness, r.kFactor, r.width, r.height, r.area,
                           static_cast<double>(r.skippedFaces)};
  std::vector<double> bends;
  for (const auto& b : r.bends) {
    bends.insert(bends.end(), {b.angleDeg, b.innerRadius, b.length, b.allowance, b.up ? 1.0 : 0.0, b.x1, b.y1,
                               b.x2, b.y2});
  }
  jclass objClass = env->FindClass("java/lang/Object");
  if (objClass == nullptr) return nullptr;
  jobjectArray result = env->NewObjectArray(5, objClass, nullptr);
  if (result == nullptr) return nullptr;
  jbyteArray jtext = env->NewByteArray(static_cast<jsize>(r.dxf.size()));
  jdoubleArray jinfo = ToJava(env, info);
  jdoubleArray jbends = ToJava(env, bends);
  jfloatArray jout = ToJava(env, r.outline.data(), r.outline.size());
  jfloatArray jbl = ToJava(env, r.bendLines.data(), r.bendLines.size());
  if (!jtext || !jinfo || !jbends || !jout || !jbl) return nullptr;
  if (!r.dxf.empty()) {
    env->SetByteArrayRegion(jtext, 0, static_cast<jsize>(r.dxf.size()), reinterpret_cast<const jbyte*>(r.dxf.data()));
  }
  env->SetObjectArrayElement(result, 0, jtext);
  env->SetObjectArrayElement(result, 1, jinfo);
  env->SetObjectArrayElement(result, 2, jbends);
  env->SetObjectArrayElement(result, 3, jout);
  env->SetObjectArrayElement(result, 4, jbl);
  return result;
}

namespace {

std::string JBytes(JNIEnv* env, jbyteArray a) {
  if (a == nullptr) return std::string();
  const jsize n = env->GetArrayLength(a);
  std::string s(static_cast<size_t>(n), '\0');
  if (n > 0) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte*>(&s[0]));
  return s;
}

std::vector<std::string> Split(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start <= s.size()) {
    size_t e = s.find(sep, start);
    if (e == std::string::npos) e = s.size();
    out.push_back(s.substr(start, e - start));
    start = e + 1;
  }
  return out;
}

}  // namespace

// Profesyonel teknik resim sayfası (yalnızca CAD).
// partIds null: tüm parçalar. local: parçalar kendi koordinatında (tek parça detay resmi).
// items: parça başına balon numarası (montaj), null olabilir.
// opts: [montaj, yalnızListe, zUp, yön, kâğıt, gizli, kesit, ölçü, birinciAçı]
// texts: UTF-8 "anahtar\tdeğer\n"...; bom: UTF-8 satırlar '\n', hücreler '\t'.
// Dönüş: [float[] çizim listesi, byte[] metinler ('\u0001' ayrılmış), double[] {kâğıtG, kâğıtY,
// kâğıt, ölçek, kesit var, kullanılan yön}, byte[] ölçek yazısı, byte[] dokunulabilir ölçüler
// ("anahtar\tyazı\n"...), float[] kutuları (l, t, r, b)] veya null.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_mertkaradag_stepviewer_StepNative_drawingSheet(JNIEnv* env, jobject /*thiz*/, jintArray jpartIds,
                                                        jboolean local, jintArray jitems, jintArray jopts,
                                                        jbyteArray jtexts, jbyteArray jbom) {
  stepviewer::DrawingSheetRequest req;
  std::vector<jint> opts(9, 0);
  if (jopts != nullptr) {
    const jsize n = std::min<jsize>(env->GetArrayLength(jopts), 9);
    env->GetIntArrayRegion(jopts, 0, n, opts.data());
  }
  req.assembly = opts[0] != 0;
  req.bomOnly = opts[1] != 0;
  req.zUp = opts[2] != 0;
  req.orientation = opts[3];
  req.paper = opts[4];
  req.hidden = opts[5] != 0;
  req.section = opts[6];
  req.dims = opts[7] != 0;
  req.firstAngle = opts[8] != 0;
  for (const std::string& line : Split(JBytes(env, jtexts), '\n')) {
    const size_t t = line.find('\t');
    if (t == std::string::npos) continue;
    req.text[line.substr(0, t)] = line.substr(t + 1);
  }
  const std::string bom = JBytes(env, jbom);
  if (!bom.empty()) {
    for (const std::string& line : Split(bom, '\n')) {
      if (!line.empty()) req.bom.push_back(Split(line, '\t'));
    }
  }
  std::vector<jint> ids, items;
  if (jpartIds != nullptr) {
    ids.resize(static_cast<size_t>(env->GetArrayLength(jpartIds)));
    if (!ids.empty()) env->GetIntArrayRegion(jpartIds, 0, static_cast<jsize>(ids.size()), ids.data());
  }
  if (jitems != nullptr) {
    items.resize(static_cast<size_t>(env->GetArrayLength(jitems)));
    if (!items.empty()) env->GetIntArrayRegion(jitems, 0, static_cast<jsize>(items.size()), items.data());
  }
  if (!req.bomOnly) {
    std::lock_guard<std::mutex> lock(gStore.mutex);
    if (gStore.mesh || gStore.parts.empty()) return nullptr;
    auto add = [&](size_t idx, size_t k) {
      if (idx >= gStore.parts.size()) return;
      stepviewer::DrawingSheetPart sp;
      sp.shape = gStore.parts[idx];
      if (local && !sp.shape.IsNull()) sp.shape = sp.shape.Located(TopLoc_Location());
      sp.item = k < items.size() ? items[k] : 0;
      req.parts.push_back(sp);
    };
    if (jpartIds == nullptr) {
      for (size_t i = 0; i < gStore.parts.size(); ++i) add(i, i);
    } else {
      for (size_t k = 0; k < ids.size(); ++k) {
        if (ids[k] >= 0) add(static_cast<size_t>(ids[k]), k);
      }
    }
    if (req.parts.empty()) return nullptr;
  }
  stepviewer::DrawingSheetResult res;
  try {
    if (!stepviewer::MakeSheet(req, res)) return nullptr;
  } catch (const Standard_Failure&) {
    return nullptr;
  } catch (const std::exception&) {
    return nullptr;
  }
  std::string joined;
  for (size_t i = 0; i < res.strings.size(); ++i) {
    if (i) joined.push_back('\x01');
    joined += res.strings[i];
  }
  jclass objClass = env->FindClass("java/lang/Object");
  if (objClass == nullptr) return nullptr;
  jobjectArray result = env->NewObjectArray(6, objClass, nullptr);
  if (result == nullptr) return nullptr;
  jfloatArray jops = ToJava(env, res.ops.data(), res.ops.size());
  jbyteArray jstr = env->NewByteArray(static_cast<jsize>(joined.size()));
  jbyteArray jscale = env->NewByteArray(static_cast<jsize>(res.scaleText.size()));
  jdoubleArray jinfo = ToJava(env, std::vector<double>{res.paperW, res.paperH, static_cast<double>(res.paper), res.scale,
                                                       res.sectionShown ? 1.0 : 0.0,
                                                       static_cast<double>(res.orientationUsed)});
  if (!jops || !jstr || !jscale || !jinfo) return nullptr;
  if (!joined.empty())
    env->SetByteArrayRegion(jstr, 0, static_cast<jsize>(joined.size()), reinterpret_cast<const jbyte*>(joined.data()));
  if (!res.scaleText.empty())
    env->SetByteArrayRegion(jscale, 0, static_cast<jsize>(res.scaleText.size()),
                            reinterpret_cast<const jbyte*>(res.scaleText.data()));
  env->SetObjectArrayElement(result, 0, jops);
  env->SetObjectArrayElement(result, 1, jstr);
  env->SetObjectArrayElement(result, 2, jinfo);
  env->SetObjectArrayElement(result, 3, jscale);
  std::string tags;
  for (size_t i = 0; i < res.keys.size(); ++i) {
    if (i) tags.push_back('\n');
    tags += res.keys[i] + '\t' + res.keyTexts[i];
  }
  jbyteArray jtags = env->NewByteArray(static_cast<jsize>(tags.size()));
  jfloatArray jrects = ToJava(env, res.keyRects.data(), res.keyRects.size());
  if (!jtags || !jrects) return nullptr;
  if (!tags.empty())
    env->SetByteArrayRegion(jtags, 0, static_cast<jsize>(tags.size()), reinterpret_cast<const jbyte*>(tags.data()));
  env->SetObjectArrayElement(result, 4, jtags);
  env->SetObjectArrayElement(result, 5, jrects);
  return result;
}

// Ürün ağacı / kesim listesi için parça başına 7 değer: [aynı geometri grubu, boyut1, boyut2, boyut3
// (büyükten küçüğe, parçanın kendi koordinatında), hacim mm³ (katı yoksa -1), yuvarlak çubuk çapı,
// boyu (değilse 0)]. Aynı geometriyi paylaşan örnekler (montajda aynı cıvata) aynı grubu alır.
extern "C" JNIEXPORT jdoubleArray JNICALL
Java_com_mertkaradag_stepviewer_StepNative_partStocks(JNIEnv* env, jobject /*thiz*/) {
  std::vector<TopoDS_Shape> parts;
  {
    std::lock_guard<std::mutex> lock(gStore.mutex);
    if (gStore.mesh || gStore.parts.empty()) return nullptr;
    parts = gStore.parts;
  }
  std::vector<double> out;
  std::vector<std::pair<const void*, size_t>> groups;  // TShape -> grup
  std::vector<stepviewer::PartStock> stocks;
  for (const auto& p : parts) {
    const void* key = p.IsNull() ? nullptr : static_cast<const void*>(p.TShape().get());
    size_t g = groups.size();
    for (const auto& kv : groups) {
      if (kv.first == key && key != nullptr) { g = kv.second; break; }
    }
    if (g == groups.size()) {
      groups.push_back({key, g});
      stepviewer::PartStock ps;
      if (!p.IsNull()) stepviewer::AnalyzePartStock(p.Located(TopLoc_Location()), ps);
      stocks.push_back(ps);
    }
    const stepviewer::PartStock& ps = stocks[g];
    out.insert(out.end(), {static_cast<double>(g), ps.size[0], ps.size[1], ps.size[2], ps.volume, ps.roundDiameter,
                           ps.roundLength});
  }
  return ToJava(env, out);
}
