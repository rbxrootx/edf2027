# Only the compiler, VM and dependencies used by the server are vendored here.
# See LICENSE.txt and lua_LICENSE.txt.
foreach(component Common Ast Bytecode Compiler VM)
    file(GLOB sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${component}/src/*.cpp")
    add_library(Luau.${component} STATIC ${sources})
    target_compile_features(Luau.${component} PUBLIC cxx_std_17)
    target_include_directories(Luau.${component} PUBLIC ${component}/include)
endforeach()
target_link_libraries(Luau.Ast PUBLIC Luau.Common)
target_link_libraries(Luau.Bytecode PUBLIC Luau.Common)
target_link_libraries(Luau.Compiler PUBLIC Luau.Ast Luau.Bytecode)
target_link_libraries(Luau.VM PUBLIC Luau.Common)
