cmake_minimum_required(VERSION 3.25)

project(
	DeadlockMovement
	VERSION 1.0.0
	DESCRIPTION "Movimentacao estilo Deadlock para Skyrim SE/AE"
	LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

# CommonLibSSE-NG (SE + AE num único DLL; VR desligado)
set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(extern/CommonLibSSE-NG)
include(extern/CommonLibSSE-NG/cmake/CommonLibSSE.cmake)

add_commonlibsse_plugin(
	${PROJECT_NAME}
	AUTHOR "Magnus"
	SOURCES
		src/main.cpp
		src/Settings.h
		src/Settings.cpp
		src/Movement.h
		src/Movement.cpp
		src/Input.h
		src/Input.cpp
		src/Sneak.h
		src/Sneak.cpp
		src/HUD.h
		src/HUD.cpp
		src/Fx.h
		src/Fx.cpp
		src/Perks.h
		src/Perks.cpp
)

find_package(imgui CONFIG REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE imgui::imgui d3d11.lib dxgi.lib)

target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)
target_include_directories(${PROJECT_NAME} PRIVATE src)
target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
# PCH so CommonLib's generated __<name>Plugin.cpp sees SKSE/Impl/PCH.h before REL/Relocation.h
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)
if(MSVC)
	target_compile_options(${PROJECT_NAME} PRIVATE /utf-8 /W4 /permissive- /Zi)
	# PDB sempre (o CrashLogger mostra nomes de função se o .pdb estiver ao lado da DLL)
	target_link_options(${PROJECT_NAME} PRIVATE /DEBUG:FULL /OPT:REF /OPT:ICF)
endif()

# Monta a pasta pronta para o gerenciador de mods em build/<preset>/dist
set(DIST_DIR "${CMAKE_BINARY_DIR}/dist")
add_custom_command(
	TARGET ${PROJECT_NAME} POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E make_directory "${DIST_DIR}/SKSE/Plugins"
	COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${PROJECT_NAME}>" "${DIST_DIR}/SKSE/Plugins/"
	COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/dist/SKSE/Plugins/DeadlockMovement.ini" "${DIST_DIR}/SKSE/Plugins/"
	VERBATIM
)
