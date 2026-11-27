# PSP audio benchmark (music and voice at the same time). Build with pspdev:
#   psp-cmake -S tests/psp -B build-psp-bench && cmake --build build-psp-bench
# then copy build-psp-bench/EBOOT.PBP and the files from tools/psp_bench_assets.sh to
# ms0:/PSP/GAME/3DVNBENCH/ (or PPSSPP's memstick folder) and run it. Results: bench.txt.
# On a PC: PPSSPPHeadless -r <that folder> <that folder>/EBOOT.PBP
cmake_minimum_required(VERSION 3.10)
project(3dvn_psp_audio_bench C)

set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
find_package(SDL2 REQUIRED)
include(${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/tremor/tremor.cmake)   # target: tremor

add_library(dec_stb OBJECT dec_impl.c)
target_include_directories(dec_stb PRIVATE ${SRC} .)
add_library(dec_tremor OBJECT dec_impl.c)
target_include_directories(dec_tremor PRIVATE ${SRC} . ${TREMOR_DIR}/..)
target_compile_definitions(dec_tremor PRIVATE IMPL_TREMOR)

add_executable(audio_bench audio_bench.c ${SRC}/wav.c $<TARGET_OBJECTS:dec_stb> $<TARGET_OBJECTS:dec_tremor>)
target_include_directories(audio_bench PRIVATE ${SRC} .)
target_compile_options(audio_bench PRIVATE -O2 -G0 -Wall)
target_compile_options(dec_stb PRIVATE -O2 -G0)
target_compile_options(dec_tremor PRIVATE -O2 -G0)
target_link_libraries(audio_bench PRIVATE SDL2::SDL2main SDL2::SDL2 tremor m pspdebug psppower)

create_pbp_file(
	TARGET audio_bench
	TITLE "3DVN audio benchmark"
	MEMSIZE 1
	BUILD_PRX
)

# The engine's own audio.c on the SDL platform layer, with and without the decoding thread.
# Each EBOOT goes in a folder of its own (with the same files as the benchmark).
# SDL2_ttf by name: pspdev's SDL2_ttf CMake package names FreeType at /usr/local/pspdev.
set(PLATFORM ${CMAKE_CURRENT_SOURCE_DIR}/../../platform/sdl)
foreach(mode thread main)
	add_executable(engine_audio_${mode} engine_audio.c ${SRC}/audio.c ${SRC}/wav.c ${SRC}/pack.c
		${PLATFORM}/sdl_compat.c)
	target_include_directories(engine_audio_${mode} PRIVATE ${SRC} ${PLATFORM}/include ${PLATFORM})
	target_compile_definitions(engine_audio_${mode} PRIVATE VN_SDL VN_TREMOR _GNU_SOURCE)
	if(mode STREQUAL "thread")
		target_compile_definitions(engine_audio_${mode} PRIVATE VN_AUDIO_THREAD)
	endif()
	target_compile_options(engine_audio_${mode} PRIVATE -O2 -G0 -Wall)
	target_link_libraries(engine_audio_${mode} PRIVATE SDL2::SDL2main SDL2_ttf harfbuzz freetype
		png z bz2 SDL2::SDL2 tremor m pspdebug psppower)
	file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/engine_${mode})
	create_pbp_file(
		TARGET engine_audio_${mode}
		TITLE "3DVN engine audio ${mode}"
		MEMSIZE 1
		OUTPUT_DIR ${CMAKE_BINARY_DIR}/engine_${mode}
		BUILD_PRX
	)
endforeach()
