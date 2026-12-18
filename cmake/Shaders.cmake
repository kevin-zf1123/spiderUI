set(SPIDERUI_SPIRV_DIR "" CACHE PATH "Optional directory of precompiled ui.vert.spv and ui.frag.spv")
if(NOT SPIDERUI_SPIRV_DIR)
  find_program(GLSLANG NAMES glslangValidator glslang REQUIRED)
endif()
if(APPLE)
  find_program(SPIRV_CROSS NAMES spirv-cross REQUIRED)
endif()
foreach(stage vert frag)
  set(shader "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui.${stage}")
  set(output "${CMAKE_CURRENT_BINARY_DIR}/ui_${stage}")
  if(SPIDERUI_SPIRV_DIR)
    set(shader "${SPIDERUI_SPIRV_DIR}/ui.${stage}.spv")
    if(NOT EXISTS "${shader}")
      message(FATAL_ERROR "Missing shader ${shader}")
    endif()
    set(compile_command "${CMAKE_COMMAND}" -E copy_if_different "${shader}" "${output}.spv")
  else()
    set(compile_command "${GLSLANG}" -V "${shader}" -o "${output}.spv")
  endif()
  set(byproducts "${output}.spv")
  set(msl)
  if(APPLE)
    list(APPEND byproducts "${output}.metal")
    set(msl COMMAND "${SPIRV_CROSS}" "${output}.spv" --msl --msl-version 20100 --output "${output}.metal")
  endif()
  add_custom_command(
    OUTPUT "${output}.hpp"
    COMMAND ${compile_command}
    ${msl}
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${output}" "-DNAME=${stage}" "-DMSL=${APPLE}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Embed.cmake"
    DEPENDS "${shader}" cmake/Embed.cmake
    BYPRODUCTS ${byproducts} VERBATIM)
  # Header-only generated sources do not establish an object dependency
  # when MSVC's /showIncludes language changes between configure and build.
  set_property(SOURCE src/gpu.cpp APPEND PROPERTY OBJECT_DEPENDS "${output}.hpp")
  if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set_property(SOURCE src/present_apple.mm APPEND PROPERTY OBJECT_DEPENDS "${output}.hpp")
  endif()
  target_sources(spiderui PRIVATE "${output}.hpp")
endforeach()
target_include_directories(spiderui PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
