find_package(harfbuzz CONFIG QUIET)

if(NOT TARGET harfbuzz::harfbuzz)
    include(FetchContent)
    set(HB_BUILD_SUBSET OFF)
    FetchContent_Declare(harfbuzz
        URL https://codeload.github.com/harfbuzz/harfbuzz/tar.gz/refs/tags/12.3.2
        URL_HASH SHA256=3ca6621821e19266710ec1a0cb6146fdc832a75828f7c55fea5502c2a810c3c8
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(harfbuzz)
    add_library(harfbuzz::harfbuzz ALIAS harfbuzz)
endif()
