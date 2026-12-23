cmake_minimum_required(VERSION 3.20)
project(KConvert VERSION 0.1.2 LANGUAGES CXX)
include(GNUInstallDirs)
option(BUILD_TESTING "Internal regression tests are not bundled in the public source archive" OFF)
if(BUILD_TESTING)
    message(STATUS "Building production KConvert; internal regression tests are maintained separately")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Widgets DBus)
find_package(KF6KIO REQUIRED)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(LIB3MF QUIET IMPORTED_TARGET lib3mf>=2.0)
    pkg_check_modules(LIBZIP QUIET IMPORTED_TARGET libzip)
endif()
add_library(kconvert-core STATIC
    src/core/backend.cpp src/core/backend.h src/core/queue.cpp src/core/queue.h
    src/backends/image.cpp src/backends/media.cpp src/backends/docmesh.cpp)
target_include_directories(kconvert-core PUBLIC src)
target_link_libraries(kconvert-core PUBLIC Qt6::Core)
target_compile_features(kconvert-core PUBLIC cxx_std_20)
add_executable(kconvert src/main.cpp src/ui/dialog.cpp src/core/quicknotify.cpp src/core/quicknotify.h)
target_compile_definitions(kconvert PRIVATE KCONVERT_VERSION="${PROJECT_VERSION}")
target_link_libraries(kconvert PRIVATE kconvert-core Qt6::Widgets Qt6::DBus KF6::KIOCore)
# All-page PDF rendering is isolated in a cancellable, validated helper.
add_executable(kconvert-pdf-pages src/backends/pdf_pages_main.cpp)
target_link_libraries(kconvert-pdf-pages PRIVATE Qt6::Core Qt6::Gui)
add_dependencies(kconvert kconvert-pdf-pages)
install(TARGETS kconvert-pdf-pages RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(LIB3MF_FOUND AND LIBZIP_FOUND)
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_LIBRARIES PkgConfig::LIB3MF PkgConfig::LIBZIP)
    check_cxx_source_compiles([[
        #include <Bindings/Cpp/lib3mf_implicit.hpp>
        #include <zip.h>
        int main() {
            auto wrapper=Lib3MF::CWrapper::loadLibrary();
            auto model=wrapper->CreateModel();
            auto flattened=model->MergeToModel();
            return flattened ? zip_libzip_version()[0] : 0;
        }
    ]] KCONVERT_HAS_3MF_SDK)
    unset(CMAKE_REQUIRED_LIBRARIES)
endif()
if(LIB3MF_FOUND AND LIBZIP_FOUND AND KCONVERT_HAS_3MF_SDK)
    add_executable(kconvert-mesh3mf src/backends/mesh3mf_main.cpp)
    target_link_libraries(kconvert-mesh3mf PRIVATE PkgConfig::LIB3MF PkgConfig::LIBZIP)
    install(TARGETS kconvert-mesh3mf RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(TARGETS kconvert RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/org.kconvert.KConvert.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/org.kconvert.KConvert.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES data/org.kconvert.KConvert.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(DIRECTORY data/servicemenus/ DESTINATION ${CMAKE_INSTALL_DATADIR}/kio/servicemenus FILES_MATCHING PATTERN "*.desktop" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
