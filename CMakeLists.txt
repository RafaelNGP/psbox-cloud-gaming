# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 RafaelNGP
cmake_minimum_required(VERSION 3.20)
project(xcloud_ps5 VERSION 2.0.2 LANGUAGES C CXX)
if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# XCLOUD_PS5 is set by cmake/ps5.toolchain.cmake.
option(XCLOUD_PS5 "Build for the PS5 (payload SDK)" OFF)
option(XC_TARGET_PS4 "Build for the PS4 (OpenOrbis)" OFF)
option(XC_TARGET_WEBOS "Build for LG webOS Homebrew (ARMv7 SDL2)" OFF)
option(XC_TARGET_SWITCH "Build for Nintendo Switch Homebrew (devkitA64 + libnx + SDL2)" OFF)
include(cmake/platform.cmake)
if(XC_TARGET_SWITCH)
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    endif()
    add_compile_definitions(_GNU_SOURCE=1 __BSD_VISIBLE=1)
    include_directories(BEFORE "${CMAKE_CURRENT_SOURCE_DIR}/switch/compat")
endif()
if(XC_TARGET_WEBOS)
    add_compile_definitions(XC_TARGET_WEBOS=1 XC_PLATFORM_LINUX=1 XC_PLATFORM_DESKTOP=1 XC_HWDEC_NO_SOFTWARE_FALLBACK=1)
    add_compile_options(-O3 -fomit-frame-pointer -mtune=cortex-a55)
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    endif()
endif()
if(ANDROID OR XC_TARGET_PS4 OR XC_TARGET_SWITCH OR XC_TARGET_WEBOS)
    add_compile_definitions(XC_LOW_POWER_GPU=1)
endif()

if(ANDROID)
    set(CMAKE_C_VISIBILITY_PRESET hidden)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
    set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        add_link_options("-Wl,-z,max-page-size=16384")
    endif()
endif()


# Without a build type clang compiles at -O0, and the PS4's CPU cannot keep up: v1.5.5
# for PS4 shipped that way and drew 2-7 fps. The PS4 build is optimised by default.
if(XC_TARGET_PS4 AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# --- Portable core: auth, HTTPS, xCloud protocol -----------------------------
# The CA bundle inside the binary too: used when assets/cacert.pem can't be read.
set(XC_BUILTIN_CA "${CMAKE_CURRENT_BINARY_DIR}/generated/builtin_ca.cpp")
add_custom_command(
    OUTPUT "${XC_BUILTIN_CA}"
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/assets/cacert.pem -DOUT=${XC_BUILTIN_CA}
            -DNAME=xc_builtin_ca_bundle -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
    DEPENDS assets/cacert.pem cmake/embed_file.cmake
    COMMENT "Embedding assets/cacert.pem")

add_library(xcloud_core STATIC
    ${XC_BUILTIN_CA}
    src/util/json.cpp
    src/util/log.cpp
    src/util/fs.cpp
    src/net/socket.cpp
    src/net/http.cpp
    src/net/websocket.cpp
    src/auth/msa.cpp
    src/auth/xbox_live.cpp
    src/auth/auth_manager.cpp
    src/auth/gfn_auth.cpp
    src/auth/account_seal.cpp
    src/gfn/gfn_client.cpp
    src/gfn/store_sync.cpp
    src/xcloud/gssv.cpp
    src/xcloud/catalog.cpp
    src/xcloud/titlehub.cpp
    src/xcloud/regions.cpp
    src/xcloud/prices.cpp
    src/xcloud/purchase.cpp
    src/input/controller_common.cpp
    src/input/kbm_map.cpp
    src/input/key_map.cpp
    src/input/pad_map.cpp
    src/input/keyboard_nav.cpp
    src/input/pad_usb.cpp
    src/input/pad_usb_common.cpp
    src/input/pad_usb_hid.cpp
    src/input/usb_xray.cpp
    src/input/sdl_mapping.cpp
    src/xcloud/social.cpp
    src/xcloud/achievements.cpp
    src/platform/toasts.cpp
    src/platform/secondary_display.cpp
    src/input/gyro.cpp
)
target_include_directories(xcloud_core PUBLIC src extern/stb)

if(XCLOUD_PS5 OR XC_TARGET_PS4)
    target_sources(xcloud_core PRIVATE
        src/trophy/trophy_rules.cpp
        src/trophy/trophy_registry.cpp
        src/trophy/trophy_builder.cpp
        src/trophy/trophy_sync.cpp
        src/trophy/trophy_db.cpp
        extern/sqlite3/sqlite3.c
    )
    target_include_directories(xcloud_core PUBLIC extern/sqlite3)
    set_source_files_properties(extern/sqlite3/sqlite3.c PROPERTIES COMPILE_DEFINITIONS "SQLITE_THREADSAFE=1;SQLITE_OMIT_LOAD_EXTENSION=1;SQLITE_DEFAULT_MEMSTATUS=0;SQLITE_OS_UNIX=1;SQLITE_TEMP_STORE=3")
    if(NOT MSVC)
        set_source_files_properties(extern/sqlite3/sqlite3.c PROPERTIES COMPILE_FLAGS "-Wno-unused-parameter -Wno-sign-compare")
    endif()
else()
    target_sources(xcloud_core PRIVATE
        src/trophy/trophy_off.cpp
    )
endif()
if(NOT MSVC)
    if(XC_TARGET_WEBOS)
        target_compile_options(xcloud_core PUBLIC -g1 -fomit-frame-pointer PRIVATE -Wall -Wextra -Wno-unused-parameter)
    else()
        target_compile_options(xcloud_core PUBLIC -g1 -fno-omit-frame-pointer PRIVATE -Wall -Wextra -Wno-unused-parameter)
    endif()
endif()

# mbedTLS and libdatachannel are built from deps/ for both targets.
include(cmake/deps/mbedtls.cmake)
target_link_libraries(xcloud_core PUBLIC xc_mbedtls xc_platform)
if(NOT XCLOUD_PS5 AND NOT XC_TARGET_PS4 AND NOT XC_TARGET_SWITCH)
    find_package(Threads REQUIRED)
endif()
include(cmake/deps/libdatachannel.cmake)
if(XC_TARGET_PS4)
    target_compile_definitions(datachannel-static PUBLIC HAVE_SCONN_LEN HAVE_SA_LEN __Userspace__)
    target_compile_definitions(usrsctp PUBLIC HAVE_SCONN_LEN HAVE_SA_LEN __Userspace__)
endif()
if(WIN32 AND NOT MSVC AND TARGET datachannel-static)
    # Upstream libdatachannel/src/configuration.cpp uses std::transform without <algorithm>,
    # which fails on newer llvm-mingw libc++ toolchains.
    target_compile_options(datachannel-static PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-include;algorithm>)
endif()
if(XC_TARGET_SWITCH AND TARGET datachannel-static)
    target_compile_options(datachannel-static PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-include;arpa/inet.h>)
    if(TARGET usrsctp)
        target_compile_definitions(usrsctp PRIVATE SCTP_USE_OPENSSL_RAND=1 OPENSSL_IS_BORINGSSL=1 ERESTART=85)
    endif()
    if(TARGET srtp2)
        target_compile_options(srtp2 PRIVATE $<$<COMPILE_LANGUAGE:C>:-include;arpa/inet.h>)
    endif()
endif()

# --- WebRTC streaming: SDP/ICE, data channels, input reports ----------------
add_library(xcloud_stream STATIC
    src/stream/h264_receiver.cpp
    src/stream/video_repair.cpp
    src/stream/input_packet.cpp
    src/stream/loft_peer.cpp
    src/stream/net_diag.cpp
    src/stream/wifi_filler.cpp
    src/stream/rtcp_reporter.cpp
    src/stream/stream_session.cpp
    src/stream/gfn_input.cpp
    src/gfn/gfn_session.cpp
)
if(APPLE AND NOT IOS)
    # Here, not with the desktop backends: every program with the stream player needs it.
    enable_language(OBJCXX)
    target_sources(xcloud_stream PRIVATE src/media/frame_interp_videotoolbox.mm)
    set_source_files_properties(src/media/frame_interp_videotoolbox.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(xcloud_stream PUBLIC "-framework VideoToolbox" "-framework CoreMedia" "-framework CoreVideo" "-framework Foundation" "-framework QuartzCore")
endif()
target_link_libraries(xcloud_stream PUBLIC xcloud_core PRIVATE datachannel-static)
if(NOT MSVC)
    target_compile_options(xcloud_stream PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# --- Media: H.264 / Opus decoding -------------------------------------------
include(cmake/deps/ffmpeg.cmake)
# The audio queue and the microphone's framing are shared; the sound
# devices are backends (audio_*_ps5.cpp, audio_*_sdl.cpp, audio_*_null.cpp).
add_library(xcloud_media STATIC src/media/decoder.cpp src/media/h264_loop_player.cpp src/media/audio_queue.cpp
                                src/media/audio_in_common.cpp src/media/audio_out_common.cpp src/media/audio_encoder.cpp
                                src/media/loft_music.cpp src/media/kart_sfx.cpp)
target_link_libraries(xcloud_media PUBLIC xcloud_core PRIVATE xc_ffmpeg)

# --- Menus: software-rendered UI, Game Pass library ---------------------------
# The fonts inside the binary too: used when assets/fonts can't be read (the app's folder out of
# reach, a transfer that left them out), so that there is always text on the screen.
set(XC_BUILTIN_FONTS)
foreach(face Regular SemiBold Bold)
    set(out "${CMAKE_CURRENT_BINARY_DIR}/generated/builtin_font_${face}.cpp")
    add_custom_command(
        OUTPUT "${out}"
        COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Inter-${face}.ttf -DOUT=${out}
                -DNAME=xc_builtin_font_${face} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
        DEPENDS assets/fonts/Inter-${face}.ttf cmake/embed_file.cmake
        COMMENT "Embedding assets/fonts/Inter-${face}.ttf")
    list(APPEND XC_BUILTIN_FONTS "${out}")
endforeach()

set(kart_font "${CMAKE_CURRENT_BINARY_DIR}/generated/builtin_font_Silkscreen.cpp")
add_custom_command(
    OUTPUT "${kart_font}"
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Silkscreen-Regular.ttf
            -DOUT=${kart_font} -DNAME=xc_kart_font -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
    DEPENDS assets/fonts/Silkscreen-Regular.ttf cmake/embed_file.cmake)
list(APPEND XC_BUILTIN_FONTS "${kart_font}")

# The icons drawn from SVG (src/ui/svg_icon.h), inside the binary as well.
set(XC_BUILTIN_ICONS)
foreach(icon guitar)
    set(out "${CMAKE_CURRENT_BINARY_DIR}/generated/icon_${icon}_svg.cpp")
    add_custom_command(
        OUTPUT "${out}"
        COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/${icon}.svg -DOUT=${out}
                -DNAME=xc_icon_${icon}_svg -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
        DEPENDS assets/icons/${icon}.svg cmake/embed_file.cmake
        COMMENT "Embedding assets/icons/${icon}.svg")
    list(APPEND XC_BUILTIN_ICONS "${out}")
endforeach()
foreach(icon IN ITEMS kbm pad star gear store_steam store_epic store_ubisoft store_xbox store_ea store_gog store_battlenet store_gaijin)
    set(png_icon_out "${CMAKE_CURRENT_BINARY_DIR}/generated/icon_${icon}_png.cpp")
    add_custom_command(
        OUTPUT "${png_icon_out}"
        COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/${icon}.png -DOUT=${png_icon_out}
                -DNAME=xc_icon_${icon}_png -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_file.cmake
        DEPENDS assets/icons/${icon}.png cmake/embed_file.cmake
        COMMENT "Embedding assets/icons/${icon}.png")
    list(APPEND XC_BUILTIN_ICONS "${png_icon_out}")
endforeach()

# The Smartglass WebUI (src/app/webui/{index.html,style.css,app.js}), assembled and embedded at build time.
set(XC_BUILTIN_WEBUI "${CMAKE_CURRENT_BINARY_DIR}/generated/webui_index_html.cpp")
add_custom_command(
    OUTPUT "${XC_BUILTIN_WEBUI}"
    COMMAND ${CMAKE_COMMAND}
            -DHTML=${CMAKE_CURRENT_SOURCE_DIR}/src/app/webui/index.html
            -DCSS=${CMAKE_CURRENT_SOURCE_DIR}/src/app/webui/style.css
            -DJS=${CMAKE_CURRENT_SOURCE_DIR}/src/app/webui/app.js
            -DVERSION=${PROJECT_VERSION}
            -DOUT=${XC_BUILTIN_WEBUI}
            -DNAME=xc_webui_index_html
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_webui.cmake
    DEPENDS src/app/webui/index.html src/app/webui/style.css src/app/webui/app.js cmake/embed_webui.cmake
    COMMENT "Embedding src/app/webui/ (index.html, style.css, app.js)")

if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Windows")
    set(XC_CRASH_GUARD_SRC src/app/crash_guard_windows.cpp)
else()
    set(XC_CRASH_GUARD_SRC src/app/crash_guard_posix.cpp)
endif()

add_library(xcloud_ui STATIC
    ${XC_BUILTIN_FONTS}
    ${XC_BUILTIN_ICONS}
    ${XC_BUILTIN_WEBUI}
    ${XC_CRASH_GUARD_SRC}
    src/ui/svg_icon.cpp
    src/ui/strings.cpp
    src/ui/canvas.cpp
    src/ui/font.cpp
    src/ui/image_cache.cpp
    src/ui/app_ui.cpp
    src/ui/app_ui_search.cpp
    src/ui/app_ui_settings.cpp
    src/ui/app_ui_input.cpp
    src/ui/app_ui_render.cpp
    src/ui/onboarding_animator.cpp
    src/ui/settings_choice.cpp
    src/ui/stream_menu.cpp
    src/ui/stream_keyboard.cpp
    src/ui/toast_view.cpp
    src/ui/touch_pad_overlay.cpp
    src/ui/pad_icons.cpp
    src/ui/pad_glyphs.cpp
    src/ui/accent_color.cpp
    src/ui/brand.cpp
    src/app/library.cpp
    src/app/library_sync.cpp
    src/app/catalog_composer.cpp
    src/app/settings.cpp
    src/app/settings_manager.cpp
    src/ui/components/web_control_card.cpp
    src/ui/components/telemetry_overlay.cpp
    src/ui/components/gyro_wheel_dialog.cpp
    src/ui/components/stick_tester_dialog.cpp
    src/ui/components/trigger_tester_dialog.cpp
    src/app/update_check.cpp
    src/app/report.cpp
    src/app/updater.cpp
    src/app/auto_deband.cpp
    src/app/gyro_calibration.cpp
    src/app/web_server.cpp
    src/app/web_server_html.cpp
    src/app/generative_ui_html.cpp
    src/app/web_server_gamepad.cpp
    src/loft/object_behavior.cpp
    src/loft/loft_map.cpp
    src/loft/loft_avatar.cpp
    src/loft/loft_renderer.cpp
    src/loft/loft_screen.cpp
    src/loft/online_lobby_kit.cpp
    src/loft/minigames/arcade/arcade_game.cpp
    src/loft/minigames/arcade/arcade_media.cpp
    src/loft/loft_dynamic_media.cpp
    src/loft/loft_faq.cpp
    src/loft/minigames/cards/uno_engine.cpp
    src/loft/minigames/cards/poker_engine.cpp
    src/loft/minigames/cards/card_assets.cpp
    src/loft/minigames/cards/poker_ui.cpp
    src/loft/minigames/kart/kart_tracks.cpp
    src/loft/minigames/kart/kart_engine.cpp
    src/loft/minigames/kart/kart_ui.cpp
    src/loft/minigames/tcg/tcg_catalog.cpp
    src/loft/minigames/tcg/tcg_engine.cpp
    src/loft/minigames/tcg/tcg_card_renderer.cpp
    src/loft/minigames/tcg/tcg_text.cpp
    src/loft/minigames/tcg/tcg_ui.cpp
    extern/qrcodegen/qrcodegen.c
)
if(XCLOUD_PS5 OR ANDROID OR APPLE OR WIN32 OR XC_TARGET_SWITCH)
    set_property(SOURCE src/loft/minigames/kart/kart_engine.cpp src/loft/minigames/kart/kart_tracks.cpp
                 APPEND PROPERTY COMPILE_DEFINITIONS XC_KART_WIDE_MATH=1)
endif()
# Use the same floating-point operations as the native Kart replay verifier.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_property(SOURCE src/ui/canvas.cpp src/ui/onboarding_animator.cpp
                 APPEND PROPERTY COMPILE_OPTIONS -O3)
    set_property(SOURCE src/loft/minigames/kart/kart_engine.cpp src/loft/minigames/kart/kart_tracks.cpp
                 APPEND PROPERTY COMPILE_OPTIONS -ffp-contract=off)
endif()
target_compile_definitions(xcloud_ui PUBLIC XC_APP_VERSION="${PROJECT_VERSION}")
# The object runtime only links the Lua core. No OS, I/O, package or debug libraries.
file(GLOB LOFT_LUA_CORE CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/extern/loft_lua/*.c")
target_sources(xcloud_ui PRIVATE ${LOFT_LUA_CORE})
if(XC_TARGET_SWITCH)
    # newlib's <limits.h> may omit LLONG_MAX under strict -std=c++20; match loft_lua C's long long ABI.
    set_property(SOURCE src/loft/object_behavior.cpp APPEND PROPERTY COMPILE_OPTIONS
        "-DLLONG_MAX=__LONG_LONG_MAX__"
        "-DLLONG_MIN=(-__LONG_LONG_MAX__-1LL)"
        "-DULLONG_MAX=(__LONG_LONG_MAX__*2ULL+1ULL)")
endif()
target_include_directories(xcloud_ui PUBLIC extern/stb extern/qrcodegen PRIVATE extern/nanosvg extern/loft_lua)
target_link_libraries(xcloud_ui PUBLIC xcloud_core)

# --- The app: start-up, main loop, worker thread, streaming --------------------
# The same objects in every front end, each linking them with its platform's
# backends and shell (docs/multiplatform.md).
add_library(xcloud_appcore OBJECT
    src/app/app_state.cpp
    src/app/app_core.cpp
    src/app/lifecycle.cpp
    src/app/worker.cpp
    src/app/worker_stream.cpp
    src/app/worker_diagnostics.cpp
    src/app/stream_screen.cpp
    src/app/price_loop.cpp
    src/app/loft_presence.cpp
    src/app/loft_rtc.cpp
    src/app/autoplay.cpp
    src/app/stream_player.cpp
    src/app/stream_player_diag.cpp
)
set(PSBOX_LOFT_ECONOMY_ORIGIN "https://psboxcloudgaming.duckdns.org:10443" CACHE STRING "Trusted HTTPS origin of the PSBox Loft service")
if(PSBOX_LOFT_ECONOMY_ORIGIN AND NOT PSBOX_LOFT_ECONOMY_ORIGIN MATCHES "^https://[a-zA-Z0-9.-]+(:[0-9]+)?$")
    message(FATAL_ERROR "PSBOX_LOFT_ECONOMY_ORIGIN must be an HTTPS origin")
endif()
set(PSBOX_LOFT_CA_FILE "" CACHE FILEPATH "Public PEM trust anchor for the private Loft service")
set(PSBOX_LOFT_CONNECT_ADDRESS "" CACHE STRING "Optional LAN address; certificate checks still use the origin hostname")
target_compile_definitions(xcloud_appcore PRIVATE PSBOX_LOFT_CA_FILE="${PSBOX_LOFT_CA_FILE}" PSBOX_LOFT_CONNECT_ADDRESS="${PSBOX_LOFT_CONNECT_ADDRESS}")
target_compile_definitions(xcloud_appcore PRIVATE PSBOX_LOFT_ECONOMY_ORIGIN="${PSBOX_LOFT_ECONOMY_ORIGIN}")
target_link_libraries(xcloud_appcore PUBLIC xcloud_stream xcloud_media xcloud_ui)
if(NOT MSVC)
    # Code every platform shares: its warnings show on every build and in CI.
    target_compile_options(xcloud_appcore PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# The commit each build came from, written to the log at start-up: a tester's log
# then says which package produced it.
set(XC_BUILD_ID_HEADER "${CMAKE_BINARY_DIR}/generated/build_id.h")
set(XC_BUILD_ID_ARGS -DSRC=${CMAKE_SOURCE_DIR} -DOUT=${XC_BUILD_ID_HEADER} -P ${CMAKE_SOURCE_DIR}/cmake/build_id.cmake)
execute_process(COMMAND ${CMAKE_COMMAND} ${XC_BUILD_ID_ARGS})
add_custom_target(xcloud_build_id COMMAND ${CMAKE_COMMAND} ${XC_BUILD_ID_ARGS}
                  BYPRODUCTS ${XC_BUILD_ID_HEADER} VERBATIM)
add_dependencies(xcloud_appcore xcloud_build_id)
target_include_directories(xcloud_appcore PRIVATE ${CMAKE_BINARY_DIR}/generated)

if(XCLOUD_PS5)
    target_sources(xcloud_core PRIVATE src/platform/ps5/platform_ps5.cpp src/platform/ps5/libc_compat.c src/platform/ps5/net_probe.cpp src/platform/ps5/keyboard_ps5.cpp)

    # The app itself, with the PS5's backends: linked into eboot.bin by
    # tools/ps5/link.sh.
    add_library(xcloud_app STATIC
        $<TARGET_OBJECTS:xcloud_appcore>
        src/app/ps5_main.cpp
        src/app/shell_ps5.cpp
        src/display/display_ps5.cpp
        src/display/gpu.cpp
        src/media/hw_decoder_ps5.cpp
        src/input/controller_ps5.cpp
        src/input/kbm_ps5.cpp
        src/input/pad_usb_ps5.cpp
        src/media/audio_out_ps5.cpp
        src/media/audio_in_ps5.cpp
        src/platform/ps5/trophy_backend_ps5.cpp
    )
    target_sources(xcloud_core PRIVATE src/platform/posix_common.cpp)
    target_include_directories(xcloud_app PRIVATE "${PS5_RADV}/include")
    # The USB keyboard / mouse backend kept the warnings it had in xcloud_core.
    set_source_files_properties(src/input/kbm_ps5.cpp PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wno-unused-parameter")
    target_link_libraries(xcloud_app PUBLIC xcloud_stream xcloud_media xcloud_ui)
elseif(XC_TARGET_PS4)
    target_sources(xcloud_core PRIVATE
        src/platform/ps4/platform_ps4.cpp
        src/platform/ps4/keyboard_ps4.cpp
        src/platform/ps4/condition_variable_ps4.cpp
        src/platform/posix_common.cpp
    )

    add_executable(xcloud_ps4.elf
        $<TARGET_OBJECTS:xcloud_appcore>
        src/app/ps4_main.cpp
        src/app/shell_ps4.cpp
        src/display/display_ps4.cpp
        src/media/hw_decoder_ps4.cpp
        src/input/controller_ps4.cpp
        src/input/pad_usb_ps4.cpp
        src/input/kbm_ps4.cpp
        src/media/audio_out_ps4.cpp
        src/media/audio_in_ps4.cpp
        src/platform/ps4/trophy_backend_ps4.cpp
        # In the executable itself, so its definitions always replace libkernel's.
        src/platform/ps4/pthread_abi_ps4.c
        # H.264 SPS parser, colour policy and GPU NV12->RGBA compute converter from XCloud4 (GPL-3.0-only).
        src/platform/ps4/xcloud4/stream_sps.c
        src/platform/ps4/xcloud4/stream_color_policy.c
        src/platform/ps4/xcloud4/gpu_convert.c
        src/platform/ps4/xcloud4/gpu_quality_ref.c
    )
    set_source_files_properties(
        src/platform/ps4/xcloud4/gpu_convert.c
        src/platform/ps4/xcloud4/gpu_quality_ref.c
        PROPERTIES COMPILE_DEFINITIONS "X4_PUBLIC=1"
    )
    set_target_properties(xcloud_ps4.elf PROPERTIES
        LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ps4/link.x"
    )
    target_link_libraries(xcloud_ps4.elf PRIVATE
        xcloud_stream
        xcloud_media
        xcloud_ui
        xcloud_core
        xc_ffmpeg
        datachannel-static
        -lSceVideodec2
        -lSceVideoOut
        -lSceGnmDriver
        -lScePad
        -lSceAudioOut
        -lSceAudioIn
        -lSceKeyboard
        -lSceMouse
        -lSceNet
        -lSceNetCtl
        -lSceRandom
        -lSceImeDialog
        -lSceCommonDialog
        -lSceUserService
        -lSceSystemService
        -lSceSysmodule
        -lSceNpTrophy
        -lkernel
    )
elseif(XC_TARGET_SWITCH)
    target_sources(xcloud_core PRIVATE
        src/platform/posix_common.cpp
        src/platform/switch/platform_switch.cpp
    )
    target_link_libraries(xcloud_core PUBLIC nx)
    add_library(xcloud_backends_switch OBJECT
        src/display/display_switch.cpp
        src/input/controller_switch.cpp
        src/input/kbm_switch.cpp
        src/media/hw_decoder_null.cpp
        src/media/audio_out_switch.cpp
        src/media/audio_in_null.cpp
        src/app/shell_switch.cpp
    )
    target_link_libraries(xcloud_backends_switch PUBLIC xcloud_core xcloud_media xcloud_ui)
    target_include_directories(xcloud_backends_switch PUBLIC
        /opt/devkitpro/portlibs/switch/include
        /opt/devkitpro/portlibs/switch/include/SDL2)
    target_compile_options(xcloud_backends_switch PRIVATE -Wall -Wextra -Wno-unused-parameter)

    add_executable(psbox_switch
        $<TARGET_OBJECTS:xcloud_appcore>
        src/app/switch_main.cpp
    )
    target_link_libraries(psbox_switch PRIVATE
        xcloud_backends_switch
        xcloud_stream
        xcloud_media
        xcloud_ui
        xc_ffmpeg
        datachannel-static
        /opt/devkitpro/portlibs/switch/lib/libSDL2.a
        /opt/devkitpro/portlibs/switch/lib/libEGL.a
        /opt/devkitpro/portlibs/switch/lib/libglapi.a
        /opt/devkitpro/portlibs/switch/lib/libdrm_nouveau.a
        /opt/devkitpro/libnx/lib/libdeko3d.a
        nx
        m
    )
    target_compile_options(psbox_switch PRIVATE -Wall -Wextra -Wno-unused-parameter)
    target_link_options(psbox_switch PRIVATE "-Wl,--wrap=pthread_detach" "-Wl,--wrap=getaddrinfo" "-Wl,--wrap=freeaddrinfo" "-Wl,--wrap=getnameinfo" "-Wl,--wrap=poll" "-Wl,--wrap=recvfrom" "-Wl,--wrap=sendto" "-Wl,--wrap=read" "-Wl,--wrap=write" "-Wl,--wrap=close")

    set(XC_SWITCH_NACP "${CMAKE_BINARY_DIR}/psbox_switch.nacp")
    set(XC_SWITCH_NRO "${CMAKE_BINARY_DIR}/psbox_switch.nro")
    set(XC_SWITCH_ROMFS "${CMAKE_BINARY_DIR}/romfs")
    set(XC_SWITCH_UAM "/opt/devkitpro/tools/bin/uam")
    set(XC_SWITCH_SHADER_DIR "${XC_SWITCH_ROMFS}/shaders")
    set(XC_SWITCH_SHADERS
        "${XC_SWITCH_SHADER_DIR}/quad_vsh.dksh"
        "${XC_SWITCH_SHADER_DIR}/video_fsh.dksh"
        "${XC_SWITCH_SHADER_DIR}/rgba_fsh.dksh"
    )
    add_custom_command(
        OUTPUT "${XC_SWITCH_SHADER_DIR}/quad_vsh.dksh"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${XC_SWITCH_SHADER_DIR}"
        COMMAND "${XC_SWITCH_UAM}" -s vert -o "${XC_SWITCH_SHADER_DIR}/quad_vsh.dksh" "${CMAKE_SOURCE_DIR}/switch/shaders/quad_vsh.glsl"
        DEPENDS "${CMAKE_SOURCE_DIR}/switch/shaders/quad_vsh.glsl"
        COMMENT "Compiling Switch deko3d vertex shader (quad_vsh.dksh)"
    )
    add_custom_command(
        OUTPUT "${XC_SWITCH_SHADER_DIR}/video_fsh.dksh"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${XC_SWITCH_SHADER_DIR}"
        COMMAND "${XC_SWITCH_UAM}" -s frag -o "${XC_SWITCH_SHADER_DIR}/video_fsh.dksh" "${CMAKE_SOURCE_DIR}/switch/shaders/video_fsh.glsl"
        DEPENDS "${CMAKE_SOURCE_DIR}/switch/shaders/video_fsh.glsl"
        COMMENT "Compiling Switch deko3d fragment shader (video_fsh.dksh)"
    )
    add_custom_command(
        OUTPUT "${XC_SWITCH_SHADER_DIR}/rgba_fsh.dksh"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${XC_SWITCH_SHADER_DIR}"
        COMMAND "${XC_SWITCH_UAM}" -s frag -o "${XC_SWITCH_SHADER_DIR}/rgba_fsh.dksh" "${CMAKE_SOURCE_DIR}/switch/shaders/rgba_fsh.glsl"
        DEPENDS "${CMAKE_SOURCE_DIR}/switch/shaders/rgba_fsh.glsl"
        COMMENT "Compiling Switch deko3d fragment shader (rgba_fsh.dksh)"
    )
    add_custom_command(
        OUTPUT "${XC_SWITCH_NRO}"
        COMMAND ${CMAKE_COMMAND} -E remove_directory "${XC_SWITCH_ROMFS}/assets"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${XC_SWITCH_ROMFS}/assets"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/assets/cacert.pem" "${XC_SWITCH_ROMFS}/assets/cacert.pem"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/assets/fonts" "${XC_SWITCH_ROMFS}/assets/fonts"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/assets/icons" "${XC_SWITCH_ROMFS}/assets/icons"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/assets/loft" "${XC_SWITCH_ROMFS}/assets/loft"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/assets/ui" "${XC_SWITCH_ROMFS}/assets/ui"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/assets/timers" "${XC_SWITCH_ROMFS}/assets/timers"
        COMMAND ${NX_NACPTOOL_EXE} --create "PSBox" "RafaelNGP" "${PROJECT_VERSION}" "${XC_SWITCH_NACP}"
        COMMAND ${NX_ELF2NRO_EXE} "$<TARGET_FILE:psbox_switch>" "${XC_SWITCH_NRO}"
                --icon="${CMAKE_SOURCE_DIR}/switch/icon.jpg"
                --nacp="${XC_SWITCH_NACP}"
                --romfsdir="${XC_SWITCH_ROMFS}"
        DEPENDS psbox_switch "${CMAKE_SOURCE_DIR}/switch/icon.jpg" ${XC_SWITCH_SHADERS}
        COMMENT "Packaging Nintendo Switch Homebrew NRO (${XC_SWITCH_NRO})"
    )
    add_custom_target(psbox_switch_nro ALL DEPENDS "${XC_SWITCH_NRO}")
else()
    target_link_libraries(xcloud_core PUBLIC Threads::Threads)
    if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Windows")
        target_link_libraries(xcloud_core PUBLIC ws2_32 crypt32 iphlpapi winmm secur32 bcrypt avrt wlanapi)
        target_sources(xcloud_core PRIVATE src/platform/windows/platform_windows.cpp)
    elseif(ANDROID)
        target_sources(xcloud_core PRIVATE src/platform/posix_common.cpp src/platform/android/platform_android.cpp)
        target_link_libraries(xcloud_core PUBLIC log android mediandk jnigraphics)
    else()
        target_sources(xcloud_core PRIVATE src/platform/posix_common.cpp src/platform/linux/platform_linux.cpp)
    endif()

    if(NOT ANDROID AND NOT IOS AND NOT XC_TARGET_WEBOS)
        # No screen, pads, USB keyboard or hardware decoder: what a desktop
        # build links in place of the PS5's backends (docs/multiplatform.md).
        add_library(xcloud_backends_null OBJECT
            src/display/display_null.cpp
            src/input/controller_null.cpp
            src/input/kbm_null.cpp
            src/media/hw_decoder_null.cpp
            src/media/audio_out_null.cpp
            src/media/audio_in_null.cpp
        )
        target_link_libraries(xcloud_backends_null PUBLIC xcloud_core)
        if(NOT MSVC)
            target_compile_options(xcloud_backends_null PRIVATE -Wall -Wextra -Wno-unused-parameter)
        endif()

        # The app with the null backends and no window: keeps the shared app
        # building and starting on the desktop (no SDL; the desktop app is next).
        add_executable(psbox-headless
            $<TARGET_OBJECTS:xcloud_appcore>
            src/app/headless_main.cpp
            src/app/shell_null.cpp
        )
        target_link_libraries(psbox-headless PRIVATE xcloud_backends_null xcloud_stream xcloud_media xcloud_ui xc_ffmpeg
                                                     datachannel-static)
        if(NOT MSVC)
            target_compile_options(psbox-headless PRIVATE -Wall -Wextra -Wno-unused-parameter)
        endif()

        add_executable(xcloud-cli src/app/cli_main.cpp)
        target_link_libraries(xcloud-cli PRIVATE xcloud_stream xcloud_media xcloud_ui xcloud_backends_null xc_ffmpeg)

        enable_testing()
        add_executable(xcloud-tests
            tests/test_main.cpp
            tests/test_core.cpp
            tests/test_auth.cpp
            tests/test_xcloud.cpp
            tests/test_stream.cpp
            tests/test_media.cpp
            tests/test_input.cpp
            tests/test_ui.cpp
            tests/test_webui.cpp
            tests/test_app.cpp
            tests/test_loft.cpp
            tests/test_arcade.cpp
            tests/test_gfn_store_sync.cpp
            src/app/lifecycle.cpp
            src/app/stream_player.cpp
            src/app/stream_player_diag.cpp
        )
        target_compile_definitions(xcloud-tests PRIVATE XC_NO_LOFT_RTC)
        target_link_libraries(xcloud-tests PRIVATE xcloud_stream xcloud_media xcloud_ui xcloud_backends_null xc_ffmpeg datachannel-static)
        if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.26)
            set(_xc_tests_copy_dir_cmd copy_directory_if_different)
        else()
            set(_xc_tests_copy_dir_cmd copy_directory)
        endif()
        add_custom_target(xcloud_tests_assets
            COMMAND ${CMAKE_COMMAND} -E ${_xc_tests_copy_dir_cmd}
                "${CMAKE_CURRENT_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:xcloud-tests>/assets"
            COMMENT "Syncing assets/ beside xcloud-tests")
        add_dependencies(xcloud-tests xcloud_tests_assets)
        add_test(NAME unit COMMAND xcloud-tests)

        add_executable(xcloud-direct-p2-probe tests/test_direct_p2.cpp)
        target_link_libraries(xcloud-direct-p2-probe PRIVATE xcloud_stream datachannel-static)
        add_test(NAME direct-p2-probe COMMAND xcloud-direct-p2-probe)
        set_tests_properties(direct-p2-probe PROPERTIES TIMEOUT 25)
    endif()
endif()

# --- The desktop app on SDL3 (psbox) ----------------------------------------
# cmake/deps/sdl3.cmake decides (XCLOUD_DESKTOP_APP); xcloud-cli, xcloud-tests
# and psbox-headless stay SDL-free either way.
if(XC_TARGET_WEBOS)
    find_package(SDL2 REQUIRED)
    add_library(xcloud_backends_webos OBJECT
        src/display/display_webos.cpp
        src/input/controller_webos.cpp
        src/input/pad_usb_webos.cpp
        src/input/kbm_webos.cpp
        src/media/hw_decoder_webos.cpp
        src/media/audio_out_webos.cpp
        src/media/audio_in_null.cpp
        src/app/shell_webos.cpp
    )
    target_link_libraries(xcloud_backends_webos PUBLIC xcloud_core xcloud_media xcloud_ui)
    target_include_directories(xcloud_backends_webos PUBLIC ${SDL2_INCLUDE_DIRS})
    target_compile_options(xcloud_backends_webos PRIVATE -Wall -Wextra -Wno-unused-parameter)

    add_executable(psbox
        $<TARGET_OBJECTS:xcloud_appcore>
        src/app/webos_main.cpp
    )
    target_link_libraries(psbox PRIVATE
        xcloud_backends_webos
        xcloud_stream
        xcloud_media
        xcloud_ui
        xc_ffmpeg
        datachannel-static
        SDL2
        pthread
        dl
        m
        rt
        atomic
    )
    target_link_options(psbox PRIVATE
        -static-libstdc++
        -static-libgcc
        -Wl,--as-needed
        -Wl,--export-dynamic-symbol=_ZN17StarfishMediaAPIs20callbackFunctionHookEixPKc
    )
    target_compile_options(psbox PRIVATE -Wall -Wextra -Wno-unused-parameter)
    set_target_properties(psbox PROPERTIES
        BUILD_RPATH "\$ORIGIN/../lib/backports"
        INSTALL_RPATH "\$ORIGIN/../lib/backports"
    )
elseif(NOT XCLOUD_PS5 AND NOT XC_TARGET_PS4 AND NOT XC_TARGET_SWITCH)
    include(cmake/deps/sdl3.cmake)
endif()
if(XC_DESKTOP_APP)
    # The SDL backends of controller.h, kbm.h, input_ext.h, audio_out.h and
    # audio_in.h, in place of the null ones (controller_null, kbm_null,
    # audio_*_null: not both).
    add_library(xcloud_backends_sdl_io OBJECT
        src/input/sdl_input.cpp
        src/input/controller_sdl.cpp
        src/input/kbm_sdl.cpp
        src/media/audio_out_sdl.cpp
        src/media/audio_in_sdl.cpp
    )
    target_link_libraries(xcloud_backends_sdl_io PUBLIC xcloud_core xcloud_media SDL3::SDL3)

    # The window, its Vulkan / SDL_Renderer display and events, the self-test;
    # no hardware decoder yet (FFmpeg decodes).
    set(XC_HW_DECODER_DESKTOP_SRC src/media/hw_decoder_null.cpp)
    if(ANDROID)
        set(XC_HW_DECODER_DESKTOP_SRC src/media/hw_decoder_android.cpp)
    elseif(APPLE)
        set(XC_HW_DECODER_DESKTOP_SRC src/media/hw_decoder_videotoolbox.cpp)
    endif()

    add_library(xcloud_backends_desktop OBJECT
        src/display/display_sdl.cpp
        src/display/gpu.cpp
        src/app/shell_desktop.cpp
        src/app/desktop_selftest.cpp
        ${XC_HW_DECODER_DESKTOP_SRC}
    )
    target_link_libraries(xcloud_backends_desktop PUBLIC xcloud_core xcloud_media xcloud_ui SDL3::SDL3)
    if(APPLE AND NOT IOS)
        enable_language(OBJCXX)
        target_sources(xcloud_backends_desktop PRIVATE src/display/metal_video_mac.mm)
        set_source_files_properties(src/display/metal_video_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        target_link_libraries(xcloud_backends_desktop PUBLIC "-framework Cocoa" "-framework Metal" "-framework QuartzCore")
    endif()
    if(APPLE)
        target_link_libraries(xcloud_backends_desktop PUBLIC "-framework VideoToolbox" "-framework CoreMedia" "-framework CoreVideo" "-framework CoreFoundation")
        if(IOS)
            target_link_libraries(xcloud_backends_desktop PUBLIC
                "-framework UIKit"
                "-framework Foundation"
                "-framework Metal"
                "-framework QuartzCore"
                "-framework CoreGraphics"
                "-framework AVFoundation"
                "-framework AudioToolbox"
                "-framework CoreAudio"
                "-framework CoreHaptics"
                "-framework GameController"
                "-framework CoreMotion"
            )
        endif()
    endif()
    if(NOT MSVC)
        target_compile_options(xcloud_backends_sdl_io PRIVATE -Wall -Wextra -Wno-unused-parameter)
        target_compile_options(xcloud_backends_desktop PRIVATE -Wall -Wextra -Wno-unused-parameter)
    endif()

    if(ANDROID)
        add_library(psbox SHARED
            $<TARGET_OBJECTS:xcloud_appcore>
            src/app/desktop_main.cpp
        )
        set_target_properties(psbox PROPERTIES OUTPUT_NAME "main")
        target_link_libraries(psbox PRIVATE
            xcloud_backends_desktop
            xcloud_backends_sdl_io
            xcloud_stream
            xcloud_media
            xcloud_ui
            xc_ffmpeg
            datachannel-static
            SDL3::SDL3
            log
            android
            mediandk
            jnigraphics
            vulkan
        )
        target_link_options(psbox PRIVATE
            "-Wl,-Bsymbolic"
            "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/cmake/android_libmain.map"
        )
    else()
        # WIN32: a GUI app on Windows (SDL_main.h gives it its entry point).
        add_executable(psbox WIN32
            $<TARGET_OBJECTS:xcloud_appcore>
            src/app/desktop_main.cpp
        )
        target_link_libraries(psbox PRIVATE xcloud_backends_desktop xcloud_backends_sdl_io xcloud_stream xcloud_media
                                            xcloud_ui xc_ffmpeg datachannel-static SDL3::SDL3)
    endif()
    if(APPLE)
        target_link_options(psbox PRIVATE -Wl,-U,_vk_icdGetInstanceProcAddr -Wl,-U,_wsi_videoout_set_flip_rate -Wl,-U,_wsi_videoout_set_high_refresh)
        if(IOS)
            # Emit a plain Mach-O binary so tools/ios/package-ipa.sh builds the .app/.ipa bundle cleanly.
            set_target_properties(psbox PROPERTIES MACOSX_BUNDLE FALSE)
        endif()
    endif()
    if(NOT MSVC)
        target_compile_options(psbox PRIVATE -Wall -Wextra -Wno-unused-parameter)
    endif()
    if(WIN32)
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/windows/psbox.rc.in"
                       "${CMAKE_CURRENT_BINARY_DIR}/generated/psbox.rc" @ONLY)
        target_sources(psbox PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/psbox.rc")
        target_include_directories(psbox PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/windows")
        if(TARGET SDL3::SDL3-shared)
            add_custom_command(TARGET psbox POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:SDL3::SDL3-shared>"
                    "$<TARGET_FILE_DIR:psbox>/SDL3.dll"
                COMMENT "Copying SDL3.dll beside psbox.exe")
        endif()
    endif()
    # The fonts and certificates beside the executable (platform::assetDir()).
    if(NOT ANDROID)
        if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.26)
            set(_xc_copy_dir_cmd copy_directory_if_different)
        else()
            set(_xc_copy_dir_cmd copy_directory)
        endif()
        add_custom_target(psbox_assets
            COMMAND ${CMAKE_COMMAND} -E ${_xc_copy_dir_cmd}
                "${CMAKE_CURRENT_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:psbox>/assets"
            COMMENT "Syncing assets/ beside psbox")
        if(TARGET xcloud_tests_assets)
            add_dependencies(psbox_assets xcloud_tests_assets)
        endif()
        add_dependencies(psbox psbox_assets)
    endif()

    # install() rules: the Linux AppImage or Windows portable package.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        include(cmake/desktop_package.cmake)
    elseif(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Windows")
        include(cmake/windows_package.cmake)
    endif()
endif()
