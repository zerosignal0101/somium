cmake_minimum_required(VERSION 3.25)

project(Somium VERSION 1.0.0 LANGUAGES C CXX)

include(CTest)

# Remote volume discovery asks the Windows network provider for the shares that
# carry no drive letter, so the targets that build it need Mpr.
if(WIN32)
    set(SOMIUM_VOLUME_LIBS mpr)
endif()

# Debug builds of the large UI translation units overflow the COFF section
# limit with GNU ld's default object format.
if(MINGW)
    add_compile_options(-Wa,-mbig-obj)
endif()

find_package(Threads REQUIRED)
find_package(Qt6 6.8 REQUIRED COMPONENTS Concurrent Multimedia Network Sql Widgets LinguistTools)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Qt6 6.8 REQUIRED COMPONENTS DBus)
    find_package(ALSA REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb xproto)
    option(SOMIUM_PIPEWIRE "Build native PipeWire playback" ON)
    if(SOMIUM_PIPEWIRE)
        pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3>=0.3.65)
    endif()
    option(SOMIUM_JACK "Build native JACK playback" ON)
    if(SOMIUM_JACK)
        pkg_check_modules(JACK REQUIRED IMPORTED_TARGET jack)
    endif()
endif()
include(cmake/HarfBuzz.cmake)
include(cmake/LibEbur128.cmake)
include(cmake/SignalsmithStretch.cmake)
qt_standard_project_setup(REQUIRES 6.8)

add_library(somium_audio_core STATIC
    src/audio/acoustics.cpp
    src/audio/clip.cpp
    src/audio/decoder.cpp
    src/audio/devices.cpp
    src/audio/loudness.cpp
    src/audio/midifile.cpp
    src/audio/monitor.cpp
    src/audio/peaks.cpp
    src/audio/playback.cpp
    src/audio/pitchspeed.cpp
    src/audio/recording.cpp
    src/audio/spectrum.cpp
    src/audio/stagedasset.cpp
    src/metadata/aiffmarkers.cpp
    src/metadata/clipmetadata.cpp
    src/metadata/export.cpp
    src/metadata/filemetadata.cpp
    src/metadata/flacedits.cpp
    src/metadata/id3edits.cpp
    src/metadata/oggedits.cpp
    src/metadata/soundminer.cpp
    src/metadata/tagencoding.cpp
    src/metadata/waveedits.cpp
    src/metadata/wavemetadata.cpp
    src/metadata/writeback.cpp
)
target_include_directories(somium_audio_core PUBLIC src)
target_compile_features(somium_audio_core PUBLIC cxx_std_20)
set_target_properties(somium_audio_core PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_link_libraries(somium_audio_core PUBLIC Qt6::Core PRIVATE somium_ebur128 somium_stretch Threads::Threads)

qt_add_executable(somium WIN32
    src/app/main.cpp
    src/app/localization.cpp
    src/app/log.cpp
    src/app/trace.cpp
    src/library/directory.cpp
    src/library/batchqueue.cpp
    src/platform/autostart.cpp
    src/platform/appearance.cpp
    src/platform/clipdrops.cpp
    src/platform/fileassociation.cpp
    src/platform/filemanager.cpp
    src/platform/globalshortcut.cpp
    src/platform/instance.cpp
    src/platform/libraryvolumes.cpp
    src/platform/midiinput.cpp
    src/search/query.cpp
    src/search/pinyin.cpp
    src/search/libraryindex.cpp
    src/search/searchfields.cpp
    src/storage/profile.cpp
    src/storage/usertags.cpp
    src/ui/aboutdialog.cpp
    src/ui/diagnosticsdialog.cpp
    src/ui/activitystatus.cpp
    src/ui/batchdock.cpp
    src/ui/channelmeter.cpp
    src/ui/columnmanagerdialog.cpp
    src/ui/contenteditdialog.cpp
    src/ui/controlstyle.cpp
    src/ui/docktitlebar.cpp
    src/ui/errorbanner.cpp
    src/ui/filemodel.cpp
    src/ui/filefiltermodel.cpp
    src/ui/folderbadgedelegate.cpp
    src/ui/formatmark.cpp
    src/ui/gainbar.cpp
    src/ui/helpdialog.cpp
    src/ui/icons.cpp
    src/ui/mainwindow.cpp
    src/ui/metadatadock.cpp
    src/ui/preferencesdialog.cpp
    src/ui/scanmodehelp.cpp
    src/ui/searchlineedit.cpp
    src/ui/shortcutconflicts.cpp
    src/ui/spectrumview.cpp
    src/ui/textdelegate.cpp
    src/ui/theme.cpp
    src/ui/typography.cpp
    src/ui/usertagsdialog.cpp
    src/ui/waveformview.cpp
)
target_include_directories(somium PRIVATE src)
target_compile_features(somium PRIVATE cxx_std_20)
set_target_properties(somium PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(somium PRIVATE somium_audio_core Qt6::Concurrent Qt6::Network Qt6::Sql Qt6::Widgets harfbuzz::harfbuzz)

# Interface translations. lupdate keeps the catalogues in step with the tr()
# calls, lrelease compiles them, and the .qm files are embedded under :/i18n
# where app/localization installs the one the profile asks for. The catalogues
# are deliberately partial: an untranslated message falls back to the English
# source instead of blocking a release.
qt_add_translations(somium
    TS_FILES translations/somium_zh_CN.ts
            translations/somium_de.ts
            translations/somium_es.ts
            translations/somium_fr.ts
            translations/somium_ja.ts
            translations/somium_ru.ts
            translations/somium_zh_TW.ts
    RESOURCE_PREFIX "/i18n"
    LUPDATE_OPTIONS -no-obsolete
)
# The About window reports the build it belongs to. The version comes from the
# project() call and the configuration from the generator, so a release only
# has to move one number.
target_compile_definitions(somium PRIVATE
    SOMIUM_VERSION="${PROJECT_VERSION}"
    SOMIUM_BUILD_TYPE="$<CONFIG>"
)
if(WIN32)
    # The resource script needs the project root on its include path for the
    # shared icon ids and the icon files themselves. windres does not record
    # the ICON files as dependencies, so list them explicitly.
    set(SOMIUM_ICON_NAMES
        somium.ico
        fileicons/audio.ico
        fileicons/mp3.ico
        fileicons/flac.ico
        fileicons/wav.ico
        fileicons/ogg.ico
        fileicons/opus.ico
        fileicons/m4a.ico
        fileicons/aac.ico
        fileicons/wma.ico
        fileicons/ape.ico
        fileicons/aiff.ico
        fileicons/midi.ico
        fileicons/dsd.ico
        fileicons/module.ico
        fileicons/video.ico
    )
    set(SOMIUM_ICON_FILES "")
    foreach(icon IN LISTS SOMIUM_ICON_NAMES)
        list(APPEND SOMIUM_ICON_FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/${icon}")
    endforeach()
    # VERSIONINFO and the manifest read the version from a generated header so
    # the resource cannot drift from project(Somium VERSION ...).
    configure_file(cmake/SomiumVersion.h.in "${CMAKE_CURRENT_BINARY_DIR}/SomiumVersion.h" @ONLY)
    set_source_files_properties(assets/somium.rc PROPERTIES
        COMPILE_FLAGS "-I\"${CMAKE_CURRENT_SOURCE_DIR}\" -I\"${CMAKE_CURRENT_BINARY_DIR}\""
        OBJECT_DEPENDS "${SOMIUM_ICON_FILES};${CMAKE_CURRENT_SOURCE_DIR}/assets/somium.manifest;${CMAKE_CURRENT_BINARY_DIR}/SomiumVersion.h")
    target_sources(somium PRIVATE assets/somium.rc)
    # The resource script embeds assets/somium.manifest. Without this the linker
    # generates a second RT_MANIFEST and cvtres aborts with CVT1100.
    target_link_options(somium PRIVATE "/MANIFEST:NO")
    target_link_libraries(somium PRIVATE user32 shell32 ole32 winmm ${SOMIUM_VOLUME_LIBS})
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(somium PRIVATE src/platform/shortcutportal.cpp)
    target_link_libraries(somium PRIVATE Qt6::DBus ALSA::ALSA PkgConfig::XCB)
    # Which optional outputs this binary carries, so the About window lists the
    # libraries that are inside it rather than the ones a full build would have.
    if(SOMIUM_PIPEWIRE)
        target_compile_definitions(somium PRIVATE SOMIUM_HAS_PIPEWIRE)
    endif()
    if(SOMIUM_JACK)
        target_compile_definitions(somium PRIVATE SOMIUM_HAS_JACK)
    endif()
endif()

add_library(somium_audio MODULE src/audio/qtoutput.cpp)
target_include_directories(somium_audio PRIVATE src)
target_compile_features(somium_audio PRIVATE cxx_std_20)
set_target_properties(somium_audio PROPERTIES CXX_EXTENSIONS OFF PREFIX "")
target_link_libraries(somium_audio PRIVATE Qt6::Multimedia)
add_dependencies(somium somium_audio)

if(WIN32)
    add_library(somium_wasapi MODULE src/audio/wasapioutput.cpp)
    target_include_directories(somium_wasapi PRIVATE src)
    target_compile_features(somium_wasapi PRIVATE cxx_std_20)
    set_target_properties(somium_wasapi PROPERTIES CXX_EXTENSIONS OFF PREFIX "")
    target_link_libraries(somium_wasapi PRIVATE Qt6::Core ole32 uuid)
    add_dependencies(somium somium_wasapi)

    add_library(somium_directsound MODULE src/audio/directsoundoutput.cpp)
    target_include_directories(somium_directsound PRIVATE src)
    target_compile_features(somium_directsound PRIVATE cxx_std_20)
    set_target_properties(somium_directsound PROPERTIES CXX_EXTENSIONS OFF PREFIX "")
    target_link_libraries(somium_directsound PRIVATE Qt6::Core dsound dxguid)
    add_dependencies(somium somium_directsound)

    set(SOMIUM_ASIO_SDK "" CACHE PATH "Path to the unpacked Steinberg ASIO SDK")
    if(SOMIUM_ASIO_SDK)
        if(NOT EXISTS "${SOMIUM_ASIO_SDK}/common/iasiodrv.h")
            message(FATAL_ERROR "Set SOMIUM_ASIO_SDK to the ASIO SDK directory containing common/iasiodrv.h.")
        endif()
        add_library(somium_asio MODULE src/audio/asiooutput.cpp)
        target_include_directories(somium_asio PRIVATE src)
        target_include_directories(somium_asio SYSTEM PRIVATE "${SOMIUM_ASIO_SDK}/common")
        target_compile_features(somium_asio PRIVATE cxx_std_20)
        set_target_properties(somium_asio PROPERTIES CXX_EXTENSIONS OFF PREFIX "")
        target_link_libraries(somium_asio PRIVATE Qt6::Core ole32 user32)
        target_compile_definitions(somium PRIVATE SOMIUM_HAS_ASIO)
        add_dependencies(somium somium_asio)
    endif()
endif()

function(somium_add_linux_output name dependency)
    add_library(somium_${name} MODULE src/audio/${name}output.cpp)
    target_include_directories(somium_${name} PRIVATE src)
    target_compile_features(somium_${name} PRIVATE cxx_std_20)
    set_target_properties(somium_${name} PROPERTIES CXX_EXTENSIONS OFF PREFIX "")
    target_link_libraries(somium_${name} PRIVATE Qt6::Core ${dependency})
    add_dependencies(somium somium_${name})
endfunction()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    somium_add_linux_output(alsa ALSA::ALSA)
    if(SOMIUM_PIPEWIRE)
        somium_add_linux_output(pipewire PkgConfig::PIPEWIRE)
        target_compile_definitions(somium_audio_core PUBLIC SOMIUM_HAS_PIPEWIRE)
    endif()
    if(SOMIUM_JACK)
        somium_add_linux_output(jack PkgConfig::JACK)
        target_compile_definitions(somium PRIVATE SOMIUM_HAS_JACK)
    endif()
endif()

add_library(somium_media MODULE src/audio/ffmpegdecoder.cpp src/audio/ffmpegwriter.cpp src/metadata/smed.cpp)
target_include_directories(somium_media PRIVATE src)
target_compile_features(somium_media PRIVATE cxx_std_20)
set_target_properties(somium_media PROPERTIES CXX_EXTENSIONS OFF PREFIX "")
target_link_libraries(somium_media PRIVATE somium_audio_core)
if(WIN32)
    # Qt ships FindFFmpeg.cmake, which takes precedence over vcpkg's FindFFMPEG.cmake on
    # case-insensitive filesystems. Qt's module names components in uppercase and only
    # maps those names to imported targets, so request them in that form. Fall back to
    # the vcpkg module when Qt's is not on the module path, as in case-sensitive
    # cross-builds.
    find_package(FFmpeg QUIET COMPONENTS AVCODEC AVFORMAT AVUTIL SWRESAMPLE)
    if(NOT FFmpeg_FOUND)
        find_package(FFMPEG REQUIRED COMPONENTS avformat avcodec avutil swresample)
    endif()
    target_include_directories(somium_media SYSTEM PRIVATE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(somium_media PRIVATE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(somium_media PRIVATE ${FFMPEG_LIBRARIES})
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
        libavformat>=60 libavcodec>=60 libavutil>=58 libswresample>=4)
    target_link_libraries(somium_media PRIVATE PkgConfig::FFMPEG)
endif()
add_dependencies(somium somium_media)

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
add_dependencies(somium somium_midi)

if(BUILD_TESTING)
    add_executable(somium_lifecycle_test tests/lifecycle.cpp src/storage/profile.cpp src/platform/libraryvolumes.cpp)
    target_include_directories(somium_lifecycle_test PRIVATE src)
    target_compile_features(somium_lifecycle_test PRIVATE cxx_std_20)
    set_target_properties(somium_lifecycle_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_lifecycle_test PRIVATE Qt6::Core ${SOMIUM_VOLUME_LIBS})

    add_executable(somium_waveform_test tests/waveform_pixels.cpp src/ui/waveformview.cpp)
    target_include_directories(somium_waveform_test PRIVATE src)
    target_compile_features(somium_waveform_test PRIVATE cxx_std_20)
    set_target_properties(somium_waveform_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_waveform_test PRIVATE Qt6::Widgets)

    add_executable(somium_searchfield_test tests/searchlineedit_pixels.cpp src/ui/searchlineedit.cpp src/ui/icons.cpp)
    target_include_directories(somium_searchfield_test PRIVATE src)
    target_compile_features(somium_searchfield_test PRIVATE cxx_std_20)
    set_target_properties(somium_searchfield_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_searchfield_test PRIVATE Qt6::Widgets)

    add_executable(somium_typography_test tests/typography.cpp src/storage/profile.cpp src/platform/libraryvolumes.cpp src/ui/typography.cpp)
    target_include_directories(somium_typography_test PRIVATE src)
    target_compile_features(somium_typography_test PRIVATE cxx_std_20)
    set_target_properties(somium_typography_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_typography_test PRIVATE Qt6::Widgets harfbuzz::harfbuzz ${SOMIUM_VOLUME_LIBS})

    add_executable(somium_usertags_test tests/usertags.cpp src/storage/usertags.cpp)
    target_include_directories(somium_usertags_test PRIVATE src)
    target_compile_features(somium_usertags_test PRIVATE cxx_std_20)
    set_target_properties(somium_usertags_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_usertags_test PRIVATE Qt6::Core Qt6::Sql)

    add_executable(somium_clipdrops_test tests/clipdrops.cpp src/platform/clipdrops.cpp)
    target_include_directories(somium_clipdrops_test PRIVATE src)
    target_compile_features(somium_clipdrops_test PRIVATE cxx_std_20)
    set_target_properties(somium_clipdrops_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_clipdrops_test PRIVATE Qt6::Core)

    add_executable(somium_preferences_test tests/preferences.cpp src/platform/libraryvolumes.cpp src/storage/profile.cpp src/ui/shortcutconflicts.cpp)
    target_include_directories(somium_preferences_test PRIVATE src)
    target_compile_features(somium_preferences_test PRIVATE cxx_std_20)
    set_target_properties(somium_preferences_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_preferences_test PRIVATE Qt6::Gui)

    add_executable(somium_theme_test tests/theme.cpp src/ui/theme.cpp)
    target_include_directories(somium_theme_test PRIVATE src)
    target_compile_features(somium_theme_test PRIVATE cxx_std_20)
    set_target_properties(somium_theme_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_theme_test PRIVATE Qt6::Gui)

    add_executable(somium_controlstyle_test tests/controlstyle_pixels.cpp src/ui/controlstyle.cpp src/ui/theme.cpp)
    target_include_directories(somium_controlstyle_test PRIVATE src)
    target_compile_features(somium_controlstyle_test PRIVATE cxx_std_20)
    set_target_properties(somium_controlstyle_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_controlstyle_test PRIVATE Qt6::Widgets)

    add_executable(somium_i18n_test tests/translations.cpp)
    set_target_properties(somium_i18n_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_i18n_test PRIVATE Qt6::Core)

    add_executable(somium_metadata_test tests/metadata.cpp)
    set_target_properties(somium_metadata_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_metadata_test PRIVATE somium_audio_core)
    add_dependencies(somium_metadata_test somium_media)

    add_executable(somium_audio_test tests/audio.cpp)
    set_target_properties(somium_audio_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_audio_test PRIVATE somium_audio_core)
    add_dependencies(somium_audio_test somium_audio somium_media somium_midi)
    if(TARGET somium_wasapi)
        add_dependencies(somium_audio_test somium_wasapi somium_directsound)
    endif()
    if(TARGET somium_asio)
        add_dependencies(somium_audio_test somium_asio)
    endif()
    if(TARGET somium_pipewire)
        add_dependencies(somium_audio_test somium_pipewire)
    endif()
    if(TARGET somium_alsa)
        add_dependencies(somium_audio_test somium_alsa)
    endif()
    if(TARGET somium_jack)
        add_dependencies(somium_audio_test somium_jack)
    endif()

    add_executable(somium_search_test tests/search.cpp src/library/directory.cpp src/platform/libraryvolumes.cpp src/search/libraryindex.cpp
        src/search/query.cpp src/search/pinyin.cpp src/search/searchfields.cpp src/storage/usertags.cpp src/ui/filefiltermodel.cpp
        src/ui/filemodel.cpp)
    set_target_properties(somium_search_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_search_test PRIVATE somium_audio_core Qt6::Gui Qt6::Sql ${SOMIUM_VOLUME_LIBS})
    add_dependencies(somium_search_test somium_media)

    add_executable(somium_batch_test tests/batch.cpp src/library/batchqueue.cpp src/library/directory.cpp
        src/platform/libraryvolumes.cpp src/search/query.cpp src/search/pinyin.cpp src/storage/profile.cpp src/storage/usertags.cpp)
    set_target_properties(somium_batch_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(somium_batch_test PRIVATE somium_audio_core Qt6::Sql ${SOMIUM_VOLUME_LIBS})
    add_dependencies(somium_batch_test somium_media)

    # One test per shipped catalogue: app.i18n.<language> checks that the
    # compiled .qm carries the fixed strings of that language.
    set(SOMIUM_I18N_LANGUAGES zh_CN zh_TW de es fr ja ru)
    foreach(somium_i18n_language IN LISTS SOMIUM_I18N_LANGUAGES)
        # qt_add_translations writes the .qm files into the build directory,
        # which is not the executable directory on multi-config generators
        # (MSVC keeps the binary in Release/).
        add_test(NAME app.i18n.${somium_i18n_language} COMMAND somium_i18n_test
            "${somium_i18n_language}"
            "${CMAKE_CURRENT_BINARY_DIR}/somium_${somium_i18n_language}.qm")
    endforeach()
    add_test(NAME app.bootstrap COMMAND somium --smoke-test)
    add_test(NAME app.lifecycle COMMAND somium_lifecycle_test $<TARGET_FILE:somium>)
    add_test(NAME app.typography COMMAND somium_typography_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/locale-font.b64")
    add_test(NAME app.preferences COMMAND somium_preferences_test)
    add_test(NAME app.theme COMMAND somium_theme_test)
    add_test(NAME app.controlstyle_pixels COMMAND somium_controlstyle_test)
    add_test(NAME app.metadata COMMAND somium_metadata_test)
    add_test(NAME app.audio COMMAND somium_audio_test)
    add_test(NAME app.media.ape_tracker COMMAND somium_audio_test
        --ape-tracker "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/pulses.ape.b64")
    add_test(NAME app.search COMMAND somium_search_test)
    add_test(NAME app.usertags COMMAND somium_usertags_test)
    add_test(NAME app.clipdrops COMMAND somium_clipdrops_test)
    add_test(NAME app.batch COMMAND somium_batch_test)
    set_tests_properties(app.bootstrap app.lifecycle app.typography app.preferences app.theme app.controlstyle_pixels
        app.metadata app.audio
        app.media.ape_tracker app.search app.usertags app.clipdrops app.batch PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
        TIMEOUT 20
    )
    set_tests_properties(app.i18n.zh_CN app.i18n.zh_TW app.i18n.de app.i18n.es app.i18n.fr app.i18n.ja app.i18n.ru PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
        TIMEOUT 20
    )
    if(TARGET somium_alsa)
        add_test(NAME app.audio.alsa COMMAND somium_audio_test --alsa-output)
        set_tests_properties(app.audio.alsa PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;SOMIUM_AUDIO_BACKEND=unset:;SOMIUM_AUDIO_DEVICE=unset:"
            TIMEOUT 10
        )
    endif()
    find_program(FFMPEG_CLI ffmpeg)
    if(FFMPEG_CLI)
        add_test(NAME app.metadata.compressed COMMAND somium_metadata_test --write-compressed "${FFMPEG_CLI}")
        set_tests_properties(app.metadata.compressed PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
            TIMEOUT 20
        )
        add_test(NAME app.media COMMAND somium_audio_test --media "${FFMPEG_CLI}")
        set_tests_properties(app.media PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
            TIMEOUT 45
        )
    endif()
    foreach(scale IN ITEMS 1 2)
        add_test(NAME app.searchfield_pixels.${scale} COMMAND somium_searchfield_test)
        set_tests_properties(app.searchfield_pixels.${scale} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=${scale}"
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
            TIMEOUT 10
        )
    endforeach()
    foreach(scale IN ITEMS 1 1.25 1.5 1.75 2 2.5)
        add_test(NAME app.waveform_pixels.${scale} COMMAND somium_waveform_test)
        set_tests_properties(app.waveform_pixels.${scale} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=${scale}"
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
            TIMEOUT 10
        )
    endforeach()
endif()

if(MSVC)
    target_compile_options(somium PRIVATE /utf-8)
    if(BUILD_TESTING)
        target_compile_options(somium_lifecycle_test PRIVATE /utf-8)
        target_compile_options(somium_typography_test PRIVATE /utf-8)
        target_compile_options(somium_metadata_test PRIVATE /utf-8)
        target_compile_options(somium_audio_test PRIVATE /utf-8)
        target_compile_options(somium_search_test PRIVATE /utf-8)
        target_compile_options(somium_i18n_test PRIVATE /utf-8)
    endif()
endif()

include(GNUInstallDirs)
# Everything Somium ships belongs to the Runtime component so packagers can run
# `cmake --install --component Runtime` and get only the application. Without
# the filter the install rules of FetchContent-built dependencies (harfbuzz)
# would dump their headers, static libraries and CMake packages as well.
install(TARGETS somium RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Runtime)

# Ship the licence and the readme with the binaries so a package carries the
# terms it is distributed under (GPL-3.0-or-later).
install(FILES LICENSE README.md
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/somium"
    COMPONENT Runtime)

# The audio, media and MIDI modules are loaded by absolute path from beside the
# executable (decoder.cpp, devices.cpp), so they install next to it rather than
# into the system library directory.
set(SOMIUM_RUNTIME_MODULES
    somium_audio somium_media somium_midi
    somium_alsa somium_pipewire somium_jack
    somium_wasapi somium_directsound somium_asio)
foreach(module IN LISTS SOMIUM_RUNTIME_MODULES)
    if(TARGET ${module})
        install(TARGETS ${module}
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
            LIBRARY DESTINATION "${CMAKE_INSTALL_BINDIR}"
            COMPONENT Runtime)
    endif()
endforeach()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(FILES assets/somium.desktop
        DESTINATION "${CMAKE_INSTALL_DATADIR}/applications"
        COMPONENT Runtime)
    install(FILES assets/somium-icon.svg
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
        RENAME somium.svg
        COMPONENT Runtime)
    install(FILES assets/somium-mime.xml
        DESTINATION "${CMAKE_INSTALL_DATADIR}/mime/packages"
        RENAME somium.xml
        COMPONENT Runtime)
    # Without these the desktop file and the .wv/.tta/.rex globs only appear
    # after the next logout. Failures are not fatal: a DESTDIR staging root
    # usually has no caches to update, and the packager's scriptlet runs them.
    install(CODE "execute_process(COMMAND update-mime-database \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}/mime\" OUTPUT_QUIET ERROR_QUIET)" COMPONENT Runtime)
    install(CODE "execute_process(COMMAND update-desktop-database \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}/applications\" OUTPUT_QUIET ERROR_QUIET)" COMPONENT Runtime)
endif()
