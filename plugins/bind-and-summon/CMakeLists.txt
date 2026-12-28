# bind-and-summon: keeps summons and bound demons between games; skeletons without a corpse (D2RLoader plugin).
#
# Build:  tools\build.ps1 -Plugin bind-and-summon -Test (from the repo root)
# Output: build/bind-and-summon/Release/bind-and-summon.dll -> copy it to <game>/d2rloader/plugins/
cmake_minimum_required(VERSION 3.29)
project(bind_and_summon LANGUAGES CXX RC)

set(D2RL_SDK_DIR "" CACHE PATH "D2RLoader PluginSDK directory")
if(NOT D2RL_SDK_DIR)
	message(FATAL_ERROR "Pass -DD2RL_SDK_DIR=<PluginSDK checkout>")
endif()

set(D2RLPLUGIN_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(${D2RL_SDK_DIR} PluginSDK EXCLUDE_FROM_ALL)

add_library(bind_and_summon SHARED
	src/plugin.cpp
	src/persist.cpp
	src/log.cpp
	src/bind-and-summon.rc
)
target_compile_features(bind_and_summon PRIVATE cxx_std_20)
target_link_libraries(bind_and_summon PRIVATE D2RLPlugin::D2RLPlugin shell32 ole32)
set_target_properties(bind_and_summon PROPERTIES OUTPUT_NAME "bind-and-summon")
d2rlplugin_embed_config(TARGET bind_and_summon FILE bind-and-summon.toml)
if(MSVC)
	target_compile_options(bind_and_summon PRIVATE /W4 /permissive- /EHsc /utf-8)
	set_property(TARGET bind_and_summon PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")  # static CRT: no VC++ runtime dependency
endif()

enable_testing()
add_executable(bas_logic_test tests/bas_logic_test.cpp)
target_compile_features(bas_logic_test PRIVATE cxx_std_20)
target_include_directories(bas_logic_test PRIVATE src)
add_test(NAME bas_logic_test COMMAND bas_logic_test)
add_executable(bas_persist_test tests/persist_test.cpp src/log.cpp)  # includes src/persist.cpp
target_compile_features(bas_persist_test PRIVATE cxx_std_20)
target_include_directories(bas_persist_test PRIVATE src)
target_link_libraries(bas_persist_test PRIVATE D2RLPlugin::D2RLPlugin shell32 ole32)
add_test(NAME bas_persist_test COMMAND bas_persist_test)
