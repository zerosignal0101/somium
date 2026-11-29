include(FetchContent)

FetchContent_Declare(signalsmith_stretch
    URL https://codeload.github.com/Signalsmith-Audio/signalsmith-stretch/tar.gz/refs/tags/1.4.0
    URL_HASH SHA256=077235709ecf2a358545e3ca7bdf32859f70f5c9afb4493e078bd753c9aff284
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR source-only
)
FetchContent_Declare(signalsmith_linear
    URL https://codeload.github.com/Signalsmith-Audio/linear/tar.gz/refs/tags/0.6.4
    URL_HASH SHA256=2cb10d84b96c626255ab46c4aa4c80f64ae532be487063cff6a08903c1445a56
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR source-only
)
FetchContent_MakeAvailable(signalsmith_stretch signalsmith_linear)

add_library(somium_stretch INTERFACE)
target_include_directories(somium_stretch SYSTEM INTERFACE
    "${signalsmith_stretch_SOURCE_DIR}/include"
    "${signalsmith_linear_SOURCE_DIR}/include"
)
if(MSVC)
    set_source_files_properties(src/audio/pitchspeed.cpp PROPERTIES COMPILE_OPTIONS "/bigobj;/O2")
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_source_files_properties(src/audio/pitchspeed.cpp PROPERTIES COMPILE_OPTIONS "-O2")
endif()
