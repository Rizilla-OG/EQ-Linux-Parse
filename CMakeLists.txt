cmake_minimum_required(VERSION 3.20)
# the version: bump it with each release's CHANGES.md heading and tag
project(eq_linux_parse VERSION 0.2.6 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()

find_package(SDL3 REQUIRED CONFIG)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PCRE2 REQUIRED IMPORTED_TARGET libpcre2-8)
find_package(ZLIB REQUIRED)
pkg_check_modules(LIBZIP REQUIRED IMPORTED_TARGET libzip)
pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11 xext)

# parser + fight core, shared by the app and the tools
add_library(eqlp_core STATIC src/eq_log.cpp src/fight.cpp src/session.cpp src/trigger.cpp
	src/trigger_import.cpp src/nag.cpp src/json.cpp src/spells.cpp src/fight_io.cpp src/files.cpp src/xml.cpp src/records.cpp src/cast_count.cpp src/coin.cpp src/raid_groups.cpp src/seconds.cpp src/names.cpp src/pulls.cpp src/charm.cpp src/fight_report.cpp src/spawns.cpp src/exp_track.cpp src/bests.cpp src/piper_voice.cpp src/settings_backup.cpp src/trigger_export.cpp src/replay.cpp src/replay_export.cpp src/damage_kind.cpp src/raid_records.cpp src/raid_roster.cpp src/raid_targets.cpp src/buff_triggers.cpp)
target_include_directories(eqlp_core PUBLIC src)
target_link_libraries(eqlp_core PUBLIC PkgConfig::PCRE2 ZLIB::ZLIB PkgConfig::LIBZIP)
target_compile_options(eqlp_core PRIVATE -Wall -Wextra)

# Dear ImGui, vendored unmodified
add_library(imgui STATIC
	thirdparty/imgui/imgui.cpp thirdparty/imgui/imgui_draw.cpp thirdparty/imgui/imgui_tables.cpp
	thirdparty/imgui/imgui_widgets.cpp thirdparty/imgui/imgui_impl_sdl3.cpp thirdparty/imgui/imgui_impl_sdlrenderer3.cpp
	thirdparty/imgui/imgui_stdlib.cpp)
target_include_directories(imgui PUBLIC thirdparty/imgui)
target_link_libraries(imgui PUBLIC SDL3::SDL3)

add_executable(eq-linux-parse app/main.cpp app/config.cpp app/meter.cpp app/ui_main.cpp app/ui_names.cpp app/ui_overlay.cpp
	app/alerts.cpp app/speech.cpp app/ui_triggers.cpp app/clickthrough.cpp app/share.cpp app/buffs.cpp app/classes.cpp app/class_icons.cpp app/history.cpp
	app/ui_charts.cpp app/ui_timeline.cpp app/ui_logs.cpp app/ui_casts.cpp
	app/ui_npcs.cpp app/discs.cpp app/buff_triggers_app.cpp app/ui_who.cpp app/ui_logview.cpp
	app/ui_loot.cpp app/ui_coin.cpp app/groups.cpp app/logarchive.cpp app/multichar.cpp
	app/ui_fct.cpp app/webhook.cpp app/ui_spawns.cpp app/ui_exp.cpp app/report.cpp app/fight_page.cpp app/death_recap.cpp app/ui_bests.cpp app/recast.cpp app/ui_settings.cpp app/setup.cpp app/backup.cpp app/buffcheck.cpp app/tray.cpp app/single.cpp app/loot_helper.cpp app/ui_replay.cpp
	app/discord_ipc.cpp app/discord_presence.cpp app/discord_voice.cpp app/ui_voice.cpp app/ui_records.cpp)
target_link_libraries(eq-linux-parse eqlp_core imgui PkgConfig::X11)
target_compile_options(eq-linux-parse PRIVATE -Wall -Wextra)

add_executable(eqlp_dump tools/eqlp_dump.cpp)
target_link_libraries(eqlp_dump eqlp_core)

# tests: made-up data in tests/fixtures; `ctest` or ./build/eqlp_tests
enable_testing()
add_executable(eqlp_tests tests/tests.cpp app/config.cpp app/meter.cpp app/share.cpp
	app/buffs.cpp app/classes.cpp app/history.cpp app/discs.cpp app/buff_triggers_app.cpp)
target_include_directories(eqlp_tests PRIVATE app)
# lets a build that isn't installed find its icon in the source tree
target_compile_definitions(eq-linux-parse PRIVATE EQLP_SOURCE_DIR="${CMAKE_SOURCE_DIR}" EQLP_VERSION="${PROJECT_VERSION}")
target_link_libraries(eqlp_tests eqlp_core SDL3::SDL3)
add_test(NAME eqlp_tests COMMAND eqlp_tests ${CMAKE_SOURCE_DIR}/tests/fixtures)

# install (used to lay out the AppImage; `cmake --install build` works too)
include(GNUInstallDirs)
install(TARGETS eq-linux-parse eqlp_dump RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/NotoSans-Regular.ttf packaging/NotoSans-OFL.txt LICENSE
	DESTINATION ${CMAKE_INSTALL_DATADIR}/eq-linux-parse)
install(FILES packaging/eq-linux-parse.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
# the icon: a scalable one, every usual size, and one the app loads for its windows
install(FILES packaging/eq-linux-parse.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
foreach(icon_size 16 24 32 48 64 128 256 512)
	install(FILES packaging/icons/eq-linux-parse-${icon_size}.png
		DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${icon_size}x${icon_size}/apps RENAME eq-linux-parse.png)
endforeach()
install(FILES packaging/icons/eq-linux-parse-256.png DESTINATION ${CMAKE_INSTALL_DATADIR}/eq-linux-parse RENAME icon.png)
