# PSP audio benchmark (music and voice at the same time). Build with pspdev:
#   psp-cmake -S tests/psp -B build-psp-bench && cmake --build build-psp-bench
# then copy build-psp-bench/EBOOT.PBP and the files from tools/psp_bench_assets.sh to
# ms0:/PSP/GAME/3DVNBENCH/ (or PPSSPP's memstick folder) and run it. Results: bench.txt.
cmake_minimum_required(VERSION 3.10)
project(3dvn_psp_audio_bench C)

set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
find_package(SDL2 REQUIRED)

add_library(dec_stb OBJECT dec_impl.c)
target_include_directories(dec_stb PRIVATE ${SRC} .)
add_library(dec_tremor OBJECT dec_impl.c)
target_include_directories(dec_tremor PRIVATE ${SRC} .)
target_compile_definitions(dec_tremor PRIVATE IMPL_TREMOR)

# -DTREMOR_SRC=<xiph tremor checkout>: build Tremor from source instead of pspdev's
# libvorbisidec (whose output did not match stb_vorbis / ffmpeg in testing).
set(TREMOR_SRC "" CACHE PATH "Xiph Tremor source folder (empty: use pspdev's libvorbisidec)")
if(TREMOR_SRC)
	file(GLOB TREMOR_HEADERS ${TREMOR_SRC}/*.h)
	file(COPY ${TREMOR_HEADERS} DESTINATION ${CMAKE_BINARY_DIR}/tremor-include/tremor)
	add_library(tremor_own STATIC
		${TREMOR_SRC}/block.c ${TREMOR_SRC}/codebook.c ${TREMOR_SRC}/floor0.c ${TREMOR_SRC}/floor1.c
		${TREMOR_SRC}/info.c ${TREMOR_SRC}/mapping0.c ${TREMOR_SRC}/mdct.c ${TREMOR_SRC}/registry.c
		${TREMOR_SRC}/res012.c ${TREMOR_SRC}/sharedbook.c ${TREMOR_SRC}/synthesis.c
		${TREMOR_SRC}/vorbisfile.c ${TREMOR_SRC}/window.c)
	# Tremor breaks the strict-aliasing rules: optimised PSP builds without
	# -fno-strict-aliasing decode garbage (found with this benchmark).
	set(TREMOR_OPT "-O2;-fno-strict-aliasing" CACHE STRING "Optimisation for the Tremor built from source")
	target_compile_options(tremor_own PRIVATE ${TREMOR_OPT} -G0 -w -Wno-error=incompatible-pointer-types)
	target_include_directories(tremor_own PRIVATE ${TREMOR_SRC})
	target_include_directories(dec_tremor BEFORE PRIVATE ${CMAKE_BINARY_DIR}/tremor-include)
	set(TREMOR_LIB tremor_own)
else()
	message(WARNING "Using pspdev's libvorbisidec, which decodes wrongly (built without -fno-strict-aliasing); pass -DTREMOR_SRC=<tremor checkout>")
	set(TREMOR_LIB vorbisidec)
endif()

add_executable(audio_bench audio_bench.c ${SRC}/wav.c $<TARGET_OBJECTS:dec_stb> $<TARGET_OBJECTS:dec_tremor>)
target_include_directories(audio_bench PRIVATE ${SRC} .)
target_compile_options(audio_bench PRIVATE -O2 -G0 -Wall)
target_compile_options(dec_stb PRIVATE -O2 -G0)
target_compile_options(dec_tremor PRIVATE -O2 -G0)
target_link_libraries(audio_bench PRIVATE SDL2::SDL2main SDL2::SDL2 ${TREMOR_LIB} ogg m pspdebug psppower)

create_pbp_file(
	TARGET audio_bench
	TITLE "3DVN audio benchmark"
	BUILD_PRX
)
