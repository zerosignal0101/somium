cmake_minimum_required(VERSION 3.25)

project(Somium VERSION 0.1.0 LANGUAGES C CXX)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core)
qt_standard_project_setup(REQUIRES 6.8)

add_library(somium_audio_core STATIC
    src/audio/decoder.cpp
    src/audio/midifile.cpp
    src/audio/peaks.cpp
    src/metadata/aiffmarkers.cpp
    src/metadata/export.cpp
    src/metadata/filemetadata.cpp
    src/metadata/soundminer.cpp
    src/metadata/tagencoding.cpp
    src/metadata/wavemetadata.cpp
)
target_include_directories(somium_audio_core PUBLIC src)
target_compile_features(somium_audio_core PUBLIC cxx_std_20)
set_target_properties(somium_audio_core PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_link_libraries(somium_audio_core PUBLIC Qt6::Core)

add_library(somium_media MODULE src/audio/ffmpegdecoder.cpp src/metadata/smed.cpp)
target_include_directories(somium_media PRIVATE src)
target_compile_features(somium_media PRIVATE cxx_std_20)
set_target_properties(somium_media PROPERTIES CXX_EXTENSIONS OFF PREFIX "")
target_link_libraries(somium_media PRIVATE somium_audio_core)
if(WIN32)
    find_package(FFMPEG REQUIRED COMPONENTS avformat avcodec avutil swresample)
    target_include_directories(somium_media SYSTEM PRIVATE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(somium_media PRIVATE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(somium_media PRIVATE ${FFMPEG_LIBRARIES})
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
        libavformat>=60 libavcodec>=60 libavutil>=58 libswresample>=4)
    target_link_libraries(somium_media PRIVATE PkgConfig::FFMPEG)
endif()

add_library(somium_midi MODULE src/audio/midisynth.cpp)
set_target_properties(somium_midi PROPERTIES CXX_EXTENSIONS OFF PREFIX "")
target_link_libraries(somium_midi PRIVATE somium_audio_core)
if(WIN32)
    find_package(FluidSynth CONFIG REQUIRED)
    if(FluidSynth_VERSION VERSION_LESS 2.2)
        message(FATAL_ERROR "Somium requires FluidSynth 2.2 or later.")
    endif()
    target_link_libraries(somium_midi PRIVATE FluidSynth::libfluidsynth)
else()
    pkg_check_modules(FLUIDSYNTH REQUIRED IMPORTED_TARGET fluidsynth>=2.2)
    target_link_libraries(somium_midi PRIVATE PkgConfig::FLUIDSYNTH)
endif()
