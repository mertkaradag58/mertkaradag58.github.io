# Masaüstü (Linux) testi. OCCT aynı ayarlarla masaüstü için derlenip kurulduktan sonra:
#   cmake -S . -B build -DOCCT_PREFIX=/yol/occt-kurulum && cmake --build build
# Mesh testi: step_host_test model.step --as-mesh --faces --info --mass
cmake_minimum_required(VERSION 3.16)
project(step_host_test CXX)
set(CMAKE_CXX_STANDARD 17)
if(NOT OCCT_PREFIX)
  message(FATAL_ERROR "OCCT_PREFIX tanımlanmalı")
endif()
file(GLOB OCCT_LIBS "${OCCT_PREFIX}/lib/libTK*.a")
find_package(Threads REQUIRED)
add_executable(step_host_test main.cpp ../step_mesher.cpp ../mesh_model.cpp ../mesh_import.cpp ../pmi_extract.cpp ../hole_finder.cpp ../dxf_export.cpp ../drawing_views.cpp ../sheet_unfold.cpp)
target_include_directories(step_host_test PRIVATE "${OCCT_PREFIX}/include/opencascade")
target_link_libraries(step_host_test PRIVATE
  -Wl,--start-group ${OCCT_LIBS} -Wl,--end-group Threads::Threads ${CMAKE_DL_LIBS})
# Fotoğraftan model testi: photo_cad_test cikti_klasoru
add_executable(photo_cad_test photo_cad_test.cpp ../photo_cad.cpp)
target_include_directories(photo_cad_test PRIVATE "${OCCT_PREFIX}/include/opencascade")
target_link_libraries(photo_cad_test PRIVATE
  -Wl,--start-group ${OCCT_LIBS} -Wl,--end-group Threads::Threads ${CMAKE_DL_LIBS})
# Assimp isteğe bağlı: -DASSIMP_PREFIX=/yol (scripts/build_assimp_android.sh, HOST=1).
# Verilmezse mesh dosyaları okunamaz ama --as-mesh testi yine çalışır.
if(ASSIMP_PREFIX)
  target_include_directories(step_host_test PRIVATE "${ASSIMP_PREFIX}/include")
  target_link_libraries(step_host_test PRIVATE "${ASSIMP_PREFIX}/lib/libassimp.a" z)
else()
  target_compile_definitions(step_host_test PRIVATE STEPVIEWER_NO_ASSIMP)
endif()
add_executable(photo_cad_cli photo_cad_cli.cpp ../photo_cad.cpp)
target_include_directories(photo_cad_cli PRIVATE "${OCCT_PREFIX}/include/opencascade")
target_link_libraries(photo_cad_cli PRIVATE
  -Wl,--start-group ${OCCT_LIBS} -Wl,--end-group Threads::Threads ${CMAKE_DL_LIBS})
# Teknik resim sayfası: sheet_test --gen klasor | sheet_test model.step cikti [--part i] [--assembly]
add_executable(sheet_test sheet_test.cpp ../drawing_sheet.cpp ../hole_finder.cpp ../step_mesher.cpp ../pmi_extract.cpp ../mesh_model.cpp ../mesh_import.cpp)
target_include_directories(sheet_test PRIVATE "${OCCT_PREFIX}/include/opencascade")
target_compile_definitions(sheet_test PRIVATE STEPVIEWER_NO_ASSIMP)
target_link_libraries(sheet_test PRIVATE
  -Wl,--start-group ${OCCT_LIBS} -Wl,--end-group Threads::Threads ${CMAKE_DL_LIBS})
# Para ile ölçü çekirdeği (OCCT gerekmez): photo_vision_test 9 [--dump klasor] [--part flans]
add_executable(photo_vision_test photo_vision_test.cpp ../photo_vision.cpp)
target_link_libraries(photo_vision_test PRIVATE Threads::Threads)
# Üç fotoğraflı ve döner parça ölçümü: photo_views_test 5 [--part gobek] | photo_views_test 5 --turned
add_executable(photo_views_test photo_views_test.cpp ../photo_vision.cpp ../photo_views.cpp ../photo_cad.cpp)
target_compile_definitions(photo_views_test PRIVATE WITH_OCCT)
target_include_directories(photo_views_test PRIVATE "${OCCT_PREFIX}/include/opencascade")
target_link_libraries(photo_views_test PRIVATE
  -Wl,--start-group ${OCCT_LIBS} -Wl,--end-group Threads::Threads ${CMAKE_DL_LIBS})
