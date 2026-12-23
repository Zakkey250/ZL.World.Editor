cmake_minimum_required(VERSION 3.21)
project(ZlUg2Export LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
if(NOT EXISTS "${FRS_SOURCE}/src/io/SelectionImport.cpp")
  message(FATAL_ERROR "Set FRS_SOURCE to the compatible FRS World Editor source checkout.")
endif()
set(src "${FRS_SOURCE}/src")
file(GLOB nfs CONFIGURE_DEPENDS "${src}/nfs/*.cpp")
set(ioNames CollisionEdit CollisionExport CollisionImport MeshOverlay ModelCopy ObjMesh
  PlacementWrite SectionRebuild SectionEdits SectionSplice SelectionImport TextureImport
  TpkBuild W2cMeshPack W2cEditorModel WorldFile WorldProfiles)
foreach(name IN LISTS ioNames)
  list(APPEND io "${src}/io/${name}.cpp")
endforeach()
add_executable(ZlUg2Export Export.cpp ${nfs} ${io}
  "${src}/core/FileMap.cpp" "${src}/core/Localization.cpp" "${src}/core/Log.cpp"
  "${FRS_SOURCE}/third_party/w2cmw/lz4/lz4.c")
target_include_directories(ZlUg2Export PRIVATE "${src}" "${FRS_SOURCE}/third_party/w2cmw" "${FRS_SOURCE}/third_party/json")
target_compile_definitions(ZlUg2Export PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_compile_options(ZlUg2Export PRIVATE /utf-8 /permissive- /Zc:preprocessor)
target_link_libraries(ZlUg2Export PRIVATE shlwapi shell32 ole32 windowscodecs bcrypt advapi32)
