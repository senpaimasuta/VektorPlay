
set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

if(APPLE)
	enable_language(OBJCXX)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Concurrent Svg Qml Quick Widgets Multimedia ShaderTools Network)
if(Qt6_VERSION VERSION_GREATER_EQUAL "6.10.0")
	find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)
endif()

find_package(Qt6 COMPONENTS WebEngineQuick)
find_package(Qt6 COMPONENTS DBus)

if(WIN32)
	add_definitions(-DWIN32_LEAN_AND_MEAN)
endif()

set(SOURCE_FILES
	include/exception.h
	src/main.cpp
	include/discoverymanager.h
	src/discoverymanager.cpp
	include/streamsession.h
	src/streamsession.cpp
	include/sessionlog.h
	src/sessionlog.cpp
	include/settings.h
	src/settings.cpp
	include/host.h
	src/host.cpp
	res/resources.qrc
	include/controllermanager.h
	src/controllermanager.cpp
	include/psnaccountid.h
	src/psnaccountid.cpp
	include/psntoken.h
	src/psntoken.cpp
	include/jsonrequester.h
	src/jsonrequester.cpp
	src/qml/qml.qrc
	include/qmlmainwindow.h
	src/qmlmainwindow.cpp
	include/qmlbackend.h
	src/qmlbackend.cpp
	include/qmlcontroller.h
	src/qmlcontroller.cpp
	include/qmlsettings.h
	src/qmlsettings.cpp
	include/qmlsvgprovider.h
	src/qmlsvgprovider.cpp
	include/systemdinhibit.h
	src/systemdinhibit.cpp
	include/audiopassthrough.h
	src/audiopassthrough.cpp
	include/clipextractor.h
	src/clipextractor.cpp
	include/gametranslator.h
	src/gametranslator.cpp
	include/framestats.h
	src/framestats.cpp
	include/videoenhancer.h
	src/videoenhancer.cpp
	include/vp_vsr.h
	src/vp_vsr.cpp
	include/vp_dshow.h
	src/vp_dshow.cpp
	include/dshowcapture.h
	src/dshowcapture.cpp
	include/vp_ocr.h
	src/vp_ocr.cpp
	include/vp_mt.h
	src/vp_mt.cpp
	include/vp_speech.h
	src/vp_speech.cpp
	)
set(RESOURCE_FILES "")

if(APPLE)
	list(APPEND RESOURCE_FILES "chiaking.icns")
elseif(WIN32)
	configure_file(
		${CMAKE_CURRENT_SOURCE_DIR}/chiaking.rc.in
		${CMAKE_CURRENT_SOURCE_DIR}/chiaking.rc
		@ONLY)
	list(APPEND RESOURCE_FILES "chiaking.rc")
endif()

if(CHIAKI_ENABLE_STEAMDECK_NATIVE AND LINUX)
	list(APPEND SOURCE_FILES
		include/sdinputcontext.h
		src/sdinputcontext.cpp
	)
endif()

if(APPLE)
	list(APPEND SOURCE_FILES
		include/macMicPermission.h
		src/macMicPermission.m
		include/macWakeSleep.h
		src/macWakeSleep.cpp
	)
elseif(WIN32)
	list(APPEND SOURCE_FILES
		include/windowsWakeSleep.h
		src/windowsWakeSleep.cpp
	)
endif()

add_executable(chiaki WIN32
		${RESOURCE_FILES}
		${SOURCE_FILES}
)
target_include_directories(chiaki PRIVATE include)
# VektorPlay: GPU shaders (capture card picture enhancement) -> :/shaders/*.qsb
qt_add_shaders(chiaki "vektorplay_shaders"
	PREFIX "/"
	FILES shaders/capture_enhance.frag)

if(WIN32)
	# Windows'ta exe dosyasi marka adini tasir (orn. VektorPlay.exe)
	set_target_properties(chiaki PROPERTIES OUTPUT_NAME "${APP_BRAND_NAME}")
endif()

add_library(placebo-libav-impl src/libav_impl.c)
target_link_libraries(placebo-libav-impl PkgConfig::LIBPLACEBO FFMPEG::avcodec FFMPEG::avutil FFMPEG::avformat)
target_link_libraries(chiaki PkgConfig::LIBPLACEBO placebo-libav-impl)

target_link_libraries(chiaki chiaki-lib)
target_link_libraries(chiaki FFMPEG::avformat FFMPEG::avcodec FFMPEG::avutil) # VektorPlay: clip extraction (stream copy)
if(CHIAKI_ENABLE_CLI)
	add_definitions(-DCHIAKI_ENABLE_CLI)
	target_link_libraries(chiaki chiaki-cli-lib)
endif()

target_link_libraries(chiaki Qt::Core Qt::Gui Qt::GuiPrivate Qt::Concurrent Qt::Svg Qt::Qml Qt::Quick Qt::Widgets Qt::Multimedia Qt::Network) # Multimedia: capture card view

# VektorPlay: in-game translator engines. Each one is optional; the feature degrades gracefully.
#  - offline text translation: CTranslate2 + SentencePiece
#  - speech recognition: whisper.cpp (ggml)
#  - OCR: Windows.Media.Ocr (Windows), Tesseract (other platforms)
find_package(ctranslate2 CONFIG QUIET)
find_path(SENTENCEPIECE_INCLUDE_DIR sentencepiece_processor.h)
find_library(SENTENCEPIECE_LIBRARY NAMES sentencepiece)
if(ctranslate2_FOUND AND SENTENCEPIECE_INCLUDE_DIR AND SENTENCEPIECE_LIBRARY)
	message(STATUS "VektorPlay translator: offline translation (CTranslate2) enabled")
	target_include_directories(chiaki PRIVATE ${SENTENCEPIECE_INCLUDE_DIR})
	target_link_libraries(chiaki CTranslate2::ctranslate2 ${SENTENCEPIECE_LIBRARY})
	target_compile_definitions(chiaki PRIVATE VP_HAVE_CT2)
else()
	message(STATUS "VektorPlay translator: offline translation disabled (CTranslate2/SentencePiece not found)")
endif()
find_package(whisper CONFIG QUIET)
if(whisper_FOUND)
	message(STATUS "VektorPlay translator: speech recognition (whisper.cpp) enabled")
	target_link_libraries(chiaki whisper)
	target_compile_definitions(chiaki PRIVATE VP_HAVE_WHISPER)
else()
	message(STATUS "VektorPlay translator: speech recognition disabled (whisper.cpp not found)")
endif()
if(WIN32)
	target_link_libraries(chiaki windowsapp shell32 d3d11 dxgi strmiids ole32 oleaut32 uuid)
	if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
		set_source_files_properties(src/vp_ocr.cpp PROPERTIES COMPILE_OPTIONS "/bigobj;/EHsc;/std:c++20")
	endif()
else()
	find_package(PkgConfig QUIET)
	if(PkgConfig_FOUND)
		pkg_check_modules(TESSERACT IMPORTED_TARGET tesseract)
	endif()
	if(TESSERACT_FOUND)
		message(STATUS "VektorPlay translator: OCR (Tesseract) enabled")
		target_link_libraries(chiaki PkgConfig::TESSERACT)
		target_compile_definitions(chiaki PRIVATE VP_HAVE_TESSERACT)
	endif()
endif()
if (${Qt6DBus_FOUND} AND NOT WIN32)
	target_link_libraries(chiaki Qt::DBus)
if (NOT APPLE)
	target_compile_definitions(chiaki PRIVATE CHIAKI_HAVE_DBUS)
endif()
endif()
if (${Qt6WebEngineQuick_FOUND})
	target_link_libraries(chiaki Qt::WebEngineQuick)
	target_compile_definitions(chiaki PRIVATE CHIAKI_HAVE_WEBENGINE)
endif()
target_link_libraries(chiaki SDL2::SDL2)
if(CHIAKI_ENABLE_SPEEX)
  target_link_libraries(chiaki PkgConfig::SpeexDSP)
  target_compile_definitions(chiaki PRIVATE CHIAKI_GUI_ENABLE_SPEEX)
endif()
if(CHIAKI_GUI_ENABLE_SDL_GAMECONTROLLER)
	target_compile_definitions(chiaki PRIVATE CHIAKI_GUI_ENABLE_SDL_GAMECONTROLLER)
endif()
if(CHIAKI_ENABLE_SETSU)
	target_link_libraries(chiaki setsu)
	target_compile_definitions(chiaki PRIVATE CHIAKI_GUI_ENABLE_SETSU)
endif()
if(CHIAKI_ENABLE_STEAMDECK_NATIVE)
	target_link_libraries(chiaki sdeck)
	target_compile_definitions(chiaki PRIVATE QT_STATICPLUGIN CHIAKI_GUI_ENABLE_STEAMDECK_NATIVE)
endif()
if(CHIAKI_ENABLE_STEAM_SHORTCUT)
	target_link_libraries(chiaki cpp-steam-tools)
	target_compile_definitions(chiaki PRIVATE CHIAKI_GUI_ENABLE_STEAM_SHORTCUT)
endif()
if(NOT CHIAKI_ENABLE_FFMPEG_DECODER)
	message(FATAL_ERROR "Chiaki GUI requires CHIAKI_ENABLE_FFMPEG_DECODER=ON")
endif()
if(APPLE)
	target_link_libraries(chiaki "-framework AVFoundation" "-framework IOKit")
endif()

# set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fanalyzer")
set_target_properties(chiaki PROPERTIES
		MACOSX_BUNDLE TRUE
		MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/MacOSXBundleInfo.plist.in"
		MACOSX_BUNDLE_BUNDLE_NAME chiaki-ng
		MACOSX_BUNDLE_BUNDLE_VERSION ${CHIAKI_VERSION}
		MACOSX_BUNDLE_COPYRIGHT "thestr4ng3r (AGPLv3)"
		MACOSX_BUNDLE_GUI_IDENTIFIER "org.streetpea.chiaking"
		MACOSX_BUNDLE_ICON_FILE chiaking.icns
		RESOURCE "${RESOURCE_FILES}")

install(TARGETS chiaki
		RUNTIME DESTINATION bin
		BUNDLE DESTINATION bin)
install(FILES chiaking.desktop DESTINATION share/applications)
install(FILES chiaking.png DESTINATION share/icons/hicolor/512x512/apps)
install(FILES io.github.streetpea.Chiaki4deck.appdata.xml DESTINATION share/metainfo)
