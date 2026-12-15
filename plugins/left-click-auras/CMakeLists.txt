# left-click-auras: runs an aura put on the left skill (D2RLoader plugin).
#
# Build:  tools\build.ps1 -Plugin left-click-auras -Test (from the repo root)
# Output: build/left-click-auras/Release/left-click-auras.dll -> copy it to <game>/mods/<mod>/d2rloader/plugins/ (ModScopedOnly)
cmake_minimum_required(VERSION 3.29)
project(left_click_auras LANGUAGES CXX RC)

set(D2RL_SDK_DIR "" CACHE PATH "D2RLoader PluginSDK directory")
if(NOT D2RL_SDK_DIR)
	message(FATAL_ERROR "Pass -DD2RL_SDK_DIR=<PluginSDK checkout>")
endif()

set(D2RLPLUGIN_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(${D2RL_SDK_DIR} PluginSDK EXCLUDE_FROM_ALL)

add_library(left_click_auras SHARED
	src/plugin.cpp
	src/auras.cpp
	src/log.cpp
	src/left-click-auras.rc
)
target_compile_features(left_click_auras PRIVATE cxx_std_20)
target_link_libraries(left_click_auras PRIVATE D2RLPlugin::D2RLPlugin)
set_target_properties(left_click_auras PROPERTIES OUTPUT_NAME "left-click-auras")
d2rlplugin_embed_config(TARGET left_click_auras FILE left-click-auras.toml)
if(MSVC)
	target_compile_options(left_click_auras PRIVATE /W4 /permissive- /EHsc /utf-8)
	set_property(TARGET left_click_auras PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")  # static CRT: no VC++ runtime dependency
endif()

enable_testing()
add_executable(lca_logic_test tests/lca_logic_test.cpp)
target_compile_features(lca_logic_test PRIVATE cxx_std_20)
target_include_directories(lca_logic_test PRIVATE src)
add_test(NAME lca_logic_test COMMAND lca_logic_test)
