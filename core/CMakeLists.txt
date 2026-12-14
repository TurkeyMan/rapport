# Package: librapport (runtime) + librapport-dev (headers, CMake config).
# Links no toolkit.
cmake_minimum_required(VERSION 3.25)
project(rapport-core VERSION 0.1 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

include(cmake/RapportShaders.cmake)
include(cmake/RapportRuntime.cmake)

# Where the core library and its backends (<dir>/rapport) install, under the
# prefix. A system rapport uses the libdir. An app that ships its own copy
# gives it a folder of its own (lib/<app>), so that two apps on different
# rapport versions don't replace each other's library; the app's
# executables then need an RPATH to that folder.
set(RAPPORT_INSTALL_LIBDIR ${CMAKE_INSTALL_LIBDIR} CACHE STRING
    "Where rapport's core library and backends install, under the prefix")
cmake_path(ABSOLUTE_PATH RAPPORT_INSTALL_LIBDIR BASE_DIRECTORY ${CMAKE_INSTALL_PREFIX}
           OUTPUT_VARIABLE rapport_full_libdir)

add_library(rapport_headers INTERFACE)
add_library(rapport::headers ALIAS rapport_headers)
target_include_directories(rapport_headers INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(rapport_headers INTERFACE cxx_std_23)
# rapport's strings are UTF-8, in its sources and in its users': MSVC would
# read them in the ANSI code page. And __cplusplus as the standard says.
target_compile_options(rapport_headers INTERFACE $<$<CXX_COMPILER_ID:MSVC>:/utf-8 /Zc:__cplusplus>)

if(RAPPORT_STATIC)
    set(rapport_library_type STATIC)
else()
    set(rapport_library_type SHARED)
endif()
add_library(rapport ${rapport_library_type}
    src/rapport.cpp
    src/sys.cpp
    src/http.cpp
    src/network.cpp
    src/watch.cpp
    src/image.cpp
    src/i18n.cpp
    src/gpu.cpp)
if(NOT RAPPORT_STATIC)
    rapport_require_shared_runtime(rapport)  # with MSVC, the shared C++ runtime (#136)
endif()
add_library(rapport::rapport ALIAS rapport)
if(RAPPORT_TESTS)
    target_compile_definitions(rapport PRIVATE RAPPORT_TEST_READBACK)
endif()
target_link_libraries(rapport PUBLIC rapport_headers PRIVATE ${CMAKE_DL_LIBS})
# Starting programs, as the shell extensions do too (common/launch.h).
target_sources(rapport PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/launch.cpp)
target_include_directories(rapport PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
if(WIN32)
    # rap::gpu on Direct3D 11 (d3dcompiler is loaded at run time, for HLSL source).
    target_sources(rapport PRIVATE src/gpu_d3d11.cpp)
    target_link_libraries(rapport PRIVATE shell32 ole32 uuid winhttp advapi32 windowscodecs d3d11 dxgi)
endif()
if(APPLE)
    enable_language(OBJCXX)
    target_sources(rapport PRIVATE src/macos.mm)
    set_target_properties(rapport PROPERTIES OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED ON)
    set_source_files_properties(src/macos.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    target_link_libraries(rapport PRIVATE "-framework Foundation" "-framework Security"
                          "-framework CoreServices" "-framework CoreGraphics" "-framework ImageIO")
else()
    target_sources(rapport PRIVATE src/secrets.cpp)
endif()
# D-Bus elsewhere through gio, loaded at run time.
if(NOT WIN32)
    target_sources(rapport PRIVATE src/gio.cpp)
endif()
# rap::gpu on Vulkan on Linux: only the headers are needed, the loader is
# opened at run time.
if(NOT WIN32 AND NOT APPLE)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(RAPPORT_VULKAN QUIET vulkan)
    endif()
    # The header decides, not vulkan.pc: that can come with the loader alone
    # (Arch's vulkan-icd-loader), the headers being another package.
    find_path(RAPPORT_VULKAN_INCLUDE vulkan/vulkan.h HINTS ${RAPPORT_VULKAN_INCLUDE_DIRS}
              PATHS ENV PKG_CONFIG_SYSROOT_DIR)
    if(RAPPORT_VULKAN_INCLUDE)
        target_sources(rapport PRIVATE src/gpu_vulkan.cpp)
        target_compile_definitions(rapport PRIVATE RAPPORT_GPU_VULKAN=1)
        target_include_directories(rapport PRIVATE ${RAPPORT_VULKAN_INCLUDE})
        message(STATUS "rapport: GPU: Vulkan")
    else()
        message(STATUS "rapport: GPU: none (no Vulkan headers)")
    endif()
endif()

target_compile_definitions(rapport PRIVATE
    RAPPORT_INSTALL_PLUGIN_DIR="${rapport_full_libdir}/rapport")
set_target_properties(rapport PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION 0
    CXX_VISIBILITY_PRESET default
    # The core's whole interface is exported, as GCC does by default; MSVC
    # exports nothing from a DLL unless told.
    WINDOWS_EXPORT_ALL_SYMBOLS ON)

install(TARGETS rapport EXPORT rapportTargets
    LIBRARY DESTINATION ${RAPPORT_INSTALL_LIBDIR} COMPONENT core NAMELINK_COMPONENT dev)
install(TARGETS rapport_headers EXPORT rapportTargets)
install(DIRECTORY include/rapport DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} COMPONENT dev)
install(EXPORT rapportTargets NAMESPACE rapport::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/rapport COMPONENT dev)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/rapportConfig.cmake
    "include(\${CMAKE_CURRENT_LIST_DIR}/rapportTargets.cmake)\n"
    "include(\${CMAKE_CURRENT_LIST_DIR}/RapportShaders.cmake)\n"
    "include(\${CMAKE_CURRENT_LIST_DIR}/RapportRuntime.cmake)\n"
    "if(NOT TARGET rapport::headers)\n"
    "    add_library(rapport::headers ALIAS rapport::rapport_headers)\n"
    "endif()\n"
    "set(RAPPORT_PLUGIN_DIR \"${RAPPORT_INSTALL_LIBDIR}/rapport\")\n")
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/rapportConfigVersion.cmake
    COMPATIBILITY ExactVersion)
install(FILES cmake/RapportShaders.cmake cmake/RapportShaderEmbed.cmake cmake/RapportRuntime.cmake
              cmake/RapportCheckRuntime.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/rapport COMPONENT dev)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/rapportConfig.cmake
              ${CMAKE_CURRENT_BINARY_DIR}/rapportConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/rapport COMPONENT dev)
