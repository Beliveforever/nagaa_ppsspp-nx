cmake_minimum_required(VERSION 3.21)
project(WoPlayPSPMenu LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
get_filename_component(work "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(frontend "${work}/GBAStationEX")
set(native "${frontend}/tools/cores/native")
set(tico "${work}/woplay-snes9x/tico")
set(rf "${work}/woplay-azahar-rf/src/citra_switch")
set(imgui "${frontend}/third_party/imgui")
add_subdirectory("${native}" native EXCLUDE_FROM_ALL)
target_sources(woplay_native PRIVATE ../psp_memstick.cpp)
target_include_directories(woplay_native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_definitions(woplay_native PRIVATE WOPLAY_PSP_MEMSTICK)
target_compile_definitions(gbs_core_common PRIVATE WOPLAY_BUFFER_CORE_LOGS)
foreach(opt ENABLE_OPT ENABLE_HLSL ENABLE_GLSLANG_BINARIES GLSLANG_TESTS BUILD_EXTERNAL ENABLE_SPVREMAPPER GLSLANG_ENABLE_INSTALL)
    set(${opt} OFF CACHE BOOL "" FORCE)
endforeach()
set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
add_subdirectory("${work}/woplay-mgba/tico/deps/glslang" glslang EXCLUDE_FROM_ALL)
add_library(psp_ui STATIC "${native}/tico_glass.cpp" "${native}/glass_pause.cpp"
    "${tico}/TicoSlang.cpp" "${tico}/deps/SPIRV-Reflect/spirv_reflect.c"
    DekoPause.cpp DekoPreset.cpp Notices.cpp)
target_compile_definitions(psp_ui PRIVATE WOPLAY_DEKO_PAUSE WOPLAY_PSP_MENU DISABLE_LOGGING TICO_FIXED_QUAD_MVP TICO_SHADER_CACHE_DIR="sdmc:/WoPlay/system/ppsspp/cache/slang/")
target_include_directories(psp_ui PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/.." "${CMAKE_CURRENT_BINARY_DIR}" "${imgui}" "${rf}" "${tico}" "${tico}/../libretro" "${tico}/deps/SPIRV-Reflect")
target_link_libraries(psp_ui PRIVATE gbs::core_ui woplay_native glslang glslang-default-resource-limits)
# PPSSPP ships incompatible ImGui and glslang builds. Only expose the C ABI.
foreach(lib psp_ui gbs_core_ui gbs_imgui gbs_emulation gbs_core_common webpdecoder lunasvg plutovg glslang glslang-default-resource-limits)
    list(APPEND inputs "$<TARGET_FILE:${lib}>")
endforeach()
foreach(sym psp_load_slang wo_load_overlay_rgba wo_deko_menu_frame wo_glass_end wo_glass_shutdown psp_notices_draw psp_notices_shutdown)
    list(APPEND keep -u ${sym})
    list(APPEND export_syms -G ${sym})
endforeach()
add_custom_command(OUTPUT psp-menu.o
    COMMAND "${CMAKE_LINKER}" -r --force-group-allocation --strip-debug --gc-sections ${keep}
        --start-group ${inputs} --end-group -o psp-ui-linked.o
    COMMAND "${CMAKE_OBJCOPY}" ${export_syms} psp-ui-linked.o psp-menu.o
    DEPENDS ${inputs} VERBATIM)
add_custom_target(psp_menu ALL DEPENDS psp-menu.o)
