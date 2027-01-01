# Optional NGX/DLSS plug-in. Keep the SDK, import library and release DLL
# out of the tree. A normal checkout builds the same native fallback.
set(EDF_NGX_SDK_DIR "" CACHE PATH "Path to NVIDIA's DLSS SDK checkout (x64)")
set(_ngx_source src/native_graphics/native_dlss.cpp)
target_sources(edf2027 PRIVATE ${_ngx_source})
if(EDF_NGX_SDK_DIR)
    set(_ngx_root "${EDF_NGX_SDK_DIR}/lib/Windows_x86_64")
    set(_ngx_dll "${_ngx_root}/rel/nvngx_dlss.dll")
    set(_ngx_lib "${_ngx_root}/x64/nvsdk_ngx_d.lib")
    if(NOT EXISTS "${EDF_NGX_SDK_DIR}/include/nvsdk_ngx_helpers.h"
       OR NOT EXISTS "${_ngx_lib}" OR NOT EXISTS "${_ngx_dll}")
        message(FATAL_ERROR "EDF_NGX_SDK_DIR must contain the official x64 DLSS headers, dynamic CRT library, and release runtime")
    endif()
    set_property(SOURCE ${_ngx_source} APPEND PROPERTY INCLUDE_DIRECTORIES "${EDF_NGX_SDK_DIR}/include")
    set_property(SOURCE ${_ngx_source} APPEND PROPERTY COMPILE_DEFINITIONS EDF_NGX_AVAILABLE=1)
    target_link_libraries(edf2027 PRIVATE "${_ngx_lib}")
    add_custom_command(TARGET edf2027 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_ngx_dll}" "$<TARGET_FILE_DIR:edf2027>"
        VERBATIM)
endif()
