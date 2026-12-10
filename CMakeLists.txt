cmake_minimum_required(VERSION 3.20)

project(CatsMediaplayerWeb
    VERSION 1.0.0
    DESCRIPTION "Cats Mediaplayer - reproductor multimedia by Darks Cat Studios"
    LANGUAGES CXX)

# ============================================================
# Configuración general
# ============================================================
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_definitions(
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>)

# ============================================================
# Comprobación de arquitectura
# ============================================================
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Este proyecto requiere compilación x64 (64 bits). "
                        "Configura con -A x64")
endif()

# ============================================================
# Dependencias vcpkg
# ============================================================
find_package(wil CONFIG REQUIRED)
find_package(unofficial-webview2 CONFIG REQUIRED)
find_package(FFMPEG REQUIRED)

# TagLib vía pkg-config (target importado PkgConfig::TAGLIB)
# 1. Encontrar PkgConfig
find_package(PkgConfig REQUIRED)

# 2. Añadir la ruta de vcpkg a PKG_CONFIG_PATH para que encuentre taglib.pc.
#    En modo manifiesto vcpkg instala en <build>/vcpkg_installed/<triplet>;
#    si el toolchain de vcpkg define VCPKG_INSTALLED_DIR / VCPKG_TARGET_TRIPLET se usan esos.
if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
    set(_VCPKG_PREFIX "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
else()
    set(_VCPKG_PREFIX "${CMAKE_BINARY_DIR}/vcpkg_installed/x64-windows")
endif()
set(ENV{PKG_CONFIG_PATH} "${_VCPKG_PREFIX}/lib/pkgconfig")
set(ENV{PKG_CONFIG_PATH} "${_VCPKG_PREFIX}/share/pkgconfig;$ENV{PKG_CONFIG_PATH}")

# 3. Ahora pkg_check_modules encontrará 'taglib'
pkg_check_modules(TAGLIB REQUIRED IMPORTED_TARGET taglib)

if(NOT FFMPEG_LIBRARIES)
    message(FATAL_ERROR "FFmpeg encontrado pero FFMPEG_LIBRARIES está vacío.")
endif()

# ============================================================
# libmpv
# ============================================================
set(LIBMPV_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libmpv")
set(LIBMPV_INCLUDE_DIR "${LIBMPV_DIR}/include")
set(LIBMPV_LIB "${LIBMPV_DIR}/lib/mpv.lib")
set(LIBMPV_DLL "${LIBMPV_DIR}/bin/libmpv-2.dll")

if(NOT EXISTS "${LIBMPV_LIB}")
    message(FATAL_ERROR "No se encuentra mpv.lib en: ${LIBMPV_LIB}")
endif()
if(NOT EXISTS "${LIBMPV_DLL}")
    message(FATAL_ERROR "No se encuentra libmpv-2.dll en: ${LIBMPV_DLL}")
endif()
if(NOT EXISTS "${LIBMPV_INCLUDE_DIR}/mpv/client.h")
    message(FATAL_ERROR "No se encuentra mpv/client.h en: ${LIBMPV_INCLUDE_DIR}/mpv/")
endif()

# ============================================================
# Fuentes
# ============================================================
set(SOURCES
    src/main.cpp
    src/AudioEngine.cpp
    src/AudioBridge.cpp
    src/MediaDecoder.cpp
    src/AudioPlayer.cpp
    src/LibraryScanner.cpp
    src/MpvBridge.cpp
    src/StatsWindow.cpp
)

set(HEADERS
    src/AudioEngine.h
    src/AudioBridge.h
    src/MediaDecoder.h
    src/AudioPlayer.h
    src/LibraryScanner.h
    src/MpvBridge.h
    src/StatsWindow.h
)

foreach(f ${SOURCES} ${HEADERS})
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${f}")
        message(FATAL_ERROR "Falta el archivo: ${f}")
    endif()
endforeach()

# ============================================================
# Ejecutable
# ============================================================
add_executable(CatsMediaplayerWeb WIN32 ${SOURCES} ${HEADERS})

target_include_directories(CatsMediaplayerWeb PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${LIBMPV_INCLUDE_DIR}
    ${FFMPEG_INCLUDE_DIRS}
)

target_link_directories(CatsMediaplayerWeb PRIVATE
    ${FFMPEG_LIBRARY_DIRS}
)

target_link_libraries(CatsMediaplayerWeb PRIVATE
    unofficial::webview2::webview2
    WIL::WIL
    ${FFMPEG_LIBRARIES}
    ${LIBMPV_LIB}
    PkgConfig::TAGLIB

    ole32
    oleaut32
    uuid
    dwmapi
    shlwapi
    comdlg32
    user32
    gdi32
    shell32
    advapi32
    comctl32
    bcrypt
    mfplat
    mfuuid
    strmiids
    ws2_32
    secur32
)

# ============================================================
# Copiar assets y DLL
# ============================================================
add_custom_command(TARGET CatsMediaplayerWeb POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/assets
        $<TARGET_FILE_DIR:CatsMediaplayerWeb>/assets
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${LIBMPV_DLL}
        $<TARGET_FILE_DIR:CatsMediaplayerWeb>/libmpv-2.dll
    COMMENT "Copiando assets/ y libmpv-2.dll..."
)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/resources/app.rc)
    target_sources(CatsMediaplayerWeb PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/resources/app.rc
    )
endif()

# ============================================================
# Opciones MSVC
# ============================================================
if(MSVC)
    target_compile_options(CatsMediaplayerWeb PRIVATE
        /W4
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /MP
        /utf-8
        /EHa
    )

    target_compile_options(CatsMediaplayerWeb PRIVATE
        $<$<CONFIG:Release>:/O2 /GL /Gy /Gw /Oi /Ot>
        $<$<CONFIG:Debug>:/Od /Zi /RTC1>
    )

    target_link_options(CatsMediaplayerWeb PRIVATE
        $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
        $<$<CONFIG:Debug>:/DEBUG>
    )

    set_target_properties(CatsMediaplayerWeb PROPERTIES
        WIN32_EXECUTABLE TRUE
        VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:CatsMediaplayerWeb>"
    )
endif()

message(STATUS "")
message(STATUS "===== Cats Mediaplayer Web =====")
message(STATUS "  Arquitectura:  ${CMAKE_SIZEOF_VOID_P} bytes")
message(STATUS "  libmpv:        ${LIBMPV_DIR}")
message(STATUS "================================")
message(STATUS "")