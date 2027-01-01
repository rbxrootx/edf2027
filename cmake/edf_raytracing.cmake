# Inline ray queries require DXIL shader model 6.5. The Windows SDK's DXC
# produces headers at build time. The end user doesn't need the compiler.
file(GLOB _dx_bins "C:/Program Files (x86)/Windows Kits/10/bin/10.0.*/x64")
list(SORT _dx_bins COMPARE NATURAL ORDER DESCENDING)
find_program(EDF_DXC NAMES dxc.exe HINTS "$ENV{WindowsSdkVerBinPath}/x64" ${_dx_bins})
set(_dxr src/native_graphics/native_dxr.cpp)
target_sources(edf2027 PRIVATE ${_dxr})
if(EDF_DXC)
    execute_process(COMMAND "${EDF_DXC}" -T ps_6_5 -E pixel
        "${CMAKE_CURRENT_SOURCE_DIR}/src/native_graphics/sunlight.hlsl"
        -Fo "${CMAKE_CURRENT_BINARY_DIR}/sunlight-check.dxil"
        OUTPUT_QUIET ERROR_QUIET RESULT_VARIABLE _sm65)
endif()
if(EDF_DXC AND _sm65 EQUAL 0)
    function(edf_sunlight_shader variable profile entry define)
        set(out "${CMAKE_CURRENT_BINARY_DIR}/${variable}.h")
        set(src "${CMAKE_CURRENT_SOURCE_DIR}/src/native_graphics/sunlight.hlsl")
        add_custom_command(OUTPUT "${out}" DEPENDS "${src}" "${EDF_DXC}"
            COMMAND "${EDF_DXC}" -T ${profile} -E ${entry} -O3 -D "${define}=1"
                -Qstrip_debug -Qstrip_reflect -Vn ${variable} -Fh "${out}" "${src}"
            VERBATIM)
        target_sources(edf2027 PRIVATE "${out}")
    endfunction()
    edf_sunlight_shader(edf_sun_vs vs_6_5 vertex FULLSCREEN)
    edf_sunlight_shader(edf_sun_ps ps_6_5 pixel SINGLE_SAMPLE)
    edf_sunlight_shader(edf_sun_msaa_ps ps_6_5 pixel MULTISAMPLE)
    set_property(SOURCE ${_dxr} APPEND PROPERTY COMPILE_DEFINITIONS EDF_DXR_AVAILABLE=1)
    set_property(SOURCE ${_dxr} APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
    message(STATUS "EDF lighting: DXR 1.1 (${EDF_DXC})")
else()
    message(STATUS "EDF lighting: no shader model 6.5 compiler, using raster lighting")
endif()
