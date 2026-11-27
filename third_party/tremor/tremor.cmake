# include() this to get the static library target `tremor` (with libogg). Code that uses it
# includes <tremor/ivorbisfile.h>, as source/vorbis_tremor.h does.
set(TREMOR_DIR ${CMAKE_CURRENT_LIST_DIR})
if(NOT TARGET tremor)
	add_library(tremor STATIC
		${TREMOR_DIR}/block.c ${TREMOR_DIR}/codebook.c ${TREMOR_DIR}/floor0.c ${TREMOR_DIR}/floor1.c
		${TREMOR_DIR}/info.c ${TREMOR_DIR}/mapping0.c ${TREMOR_DIR}/mdct.c ${TREMOR_DIR}/registry.c
		${TREMOR_DIR}/res012.c ${TREMOR_DIR}/sharedbook.c ${TREMOR_DIR}/synthesis.c
		${TREMOR_DIR}/vorbisfile.c ${TREMOR_DIR}/window.c)
	# -fno-strict-aliasing is required: without it optimised builds decode noise (README.3dvn.md).
	target_compile_options(tremor PRIVATE -O2 -fno-strict-aliasing -w -Wno-error=incompatible-pointer-types)
	target_include_directories(tremor PRIVATE ${TREMOR_DIR})
	target_include_directories(tremor INTERFACE ${TREMOR_DIR}/..)
	target_link_libraries(tremor PUBLIC ogg)
endif()
