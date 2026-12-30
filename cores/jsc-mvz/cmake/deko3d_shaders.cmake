# Optional offline shader compilation. Include this fragment explicitly; it does
# not change the default renderer or install any files on a device.
find_program(NXRPG_DEKO_UAM NAMES uam REQUIRED)
set(_nxrpg_deko_shader_dir "${CMAKE_CURRENT_LIST_DIR}/../shaders")
set(NXRPG_DEKO_SHADER_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/deko-shaders")
set(_nxrpg_deko_outputs)
foreach(_stage IN ITEMS vert frag)
  if(_stage STREQUAL "vert")
    set(_name deko_fullscreen_vsh)
  else()
    set(_name deko_fullscreen_fsh)
  endif()
  set(_out "${NXRPG_DEKO_SHADER_OUTPUT_DIR}/${_name}.dksh")
  add_custom_command(OUTPUT "${_out}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${NXRPG_DEKO_SHADER_OUTPUT_DIR}"
    COMMAND "${NXRPG_DEKO_UAM}" -s "${_stage}" -o "${_out}" "${_nxrpg_deko_shader_dir}/${_name}.glsl"
    DEPENDS "${_nxrpg_deko_shader_dir}/${_name}.glsl"
    VERBATIM)
  list(APPEND _nxrpg_deko_outputs "${_out}")
endforeach()
add_custom_target(nxrpg_deko_shaders DEPENDS ${_nxrpg_deko_outputs})
