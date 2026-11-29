include(FetchContent)

FetchContent_Declare(libebur128
    URL https://codeload.github.com/jiixyj/libebur128/tar.gz/refs/tags/v1.2.6
    URL_HASH SHA256=baa7fc293a3d4651e244d8022ad03ab797ca3c2ad8442c43199afe8059faa613
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR source-only
)
FetchContent_MakeAvailable(libebur128)

add_library(somium_ebur128 STATIC "${libebur128_SOURCE_DIR}/ebur128/ebur128.c")
target_include_directories(somium_ebur128 SYSTEM PUBLIC "${libebur128_SOURCE_DIR}/ebur128")
set_target_properties(somium_ebur128 PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(WIN32)
    target_compile_definitions(somium_ebur128 PRIVATE _USE_MATH_DEFINES)
    target_include_directories(somium_ebur128 SYSTEM PRIVATE "${libebur128_SOURCE_DIR}/ebur128/queue")
else()
    target_link_libraries(somium_ebur128 PUBLIC m)
endif()
