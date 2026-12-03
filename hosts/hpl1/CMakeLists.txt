# HPL1 host for blender-hpl: the original HPL1 engine (Penumbra: Overture) as a static library from
# museum/hpl1 (FrictionalGames/HPL1Engine) plus hplBridge (hpb_host1.cpp). The engine sources are not modified.
#
# HPL1 was released without its "dependencies" folder. build.ps1 assembles one in deps\hpl1 (doc/hpl1.md):
#   include/  SDL 1.2, SDL_ttf, Cg, OpenAL, Ogg/Vorbis  - dependencies.zip of museum/hpl2-tdd
#             SDL_image.h (1.2)                          - museum/libs/sdl_image-1.2
#             Newton.h (1.53)                            - museum/libs/newton-1.53
#   lib/      import libraries made from the DLLs of the installed Penumbra (the exact libraries the game runs
#             with); what the game folder lacks - from dependencies.zip / the Newton 1.53 SDK
# AngelScript 2.7.1b (linked statically into the game) is built here from museum/libs/angelscript-2.7.1b.
cmake_minimum_required(VERSION 3.16)
project(hpb_hpl1 C CXX)

set(HPL1_ROOT "" CACHE PATH "HPL1Engine tree (museum/hpl1)")
set(HPL1_DEPS "" CACHE PATH "Assembled dependency folder (deps/hpl1: include/, lib/)")
set(OALWRAPPER_DIR "" CACHE PATH "OALWrapper sources (dependencies.zip of HPL2: OALWrapper/)")
set(ANGELSCRIPT_DIR "" CACHE PATH "AngelScript 2.7.1b sdk/angelscript folder (source/, include/)")
set(HPB_EXTRA_INCLUDE "" CACHE PATH "Extra include folder (Linux check build: GL headers)")

if(NOT EXISTS "${HPL1_ROOT}/include/hpl.h")
    message(FATAL_ERROR "HPL1_ROOT does not point to HPL1Engine: ${HPL1_ROOT}")
endif()
foreach(h Newton.h SDL/SDL.h SDL/SDL_image.h SDL/SDL_ttf.h Cg/cg.h)
    if(NOT EXISTS "${HPL1_DEPS}/include/${h}")
        message(FATAL_ERROR "HPL1_DEPS: no include/${h} in ${HPL1_DEPS} (build.ps1 assembles it)")
    endif()
endforeach()
if(NOT EXISTS "${ANGELSCRIPT_DIR}/source/as_scriptengine.cpp")
    message(FATAL_ERROR "ANGELSCRIPT_DIR: no AngelScript sources in ${ANGELSCRIPT_DIR}")
endif()

set(COMMON "${CMAKE_CURRENT_SOURCE_DIR}/../common")
set(COMPAT "${CMAKE_CURRENT_SOURCE_DIR}/../hpl2/compat")

# AngelScript 2.7.1b, as the game linked it
file(GLOB as_sources ${ANGELSCRIPT_DIR}/source/*.cpp)
add_library(hpb_angelscript271 STATIC ${as_sources})
target_include_directories(hpb_angelscript271 PUBLIC ${ANGELSCRIPT_DIR}/include)

set(S ${HPL1_ROOT}/sources)
file(GLOB_RECURSE hpl1_sources ${S}/*.cpp ${S}/*.c)
# as the tree's own CMakeLists: no theora video; one platform file
list(FILTER hpl1_sources EXCLUDE REGEX "VideoStreamTheora\\.cpp$")
if(WIN32)
    list(FILTER hpl1_sources EXCLUDE REGEX "platform/posix\\.cpp$")
else()
    list(FILTER hpl1_sources EXCLUDE REGEX "platform/win32\\.cpp$")
endif()
file(GLOB oal_sources ${OALWRAPPER_DIR}/sources/*.cpp)

add_library(hpl1 STATIC ${hpl1_sources} ${oal_sources})
target_include_directories(hpl1 PUBLIC ${HPL1_ROOT}/include ${OALWRAPPER_DIR}/include ${HPL1_DEPS}/include
                                         ${HPL1_DEPS}/include/AL)
# OALWrapper (SDL 1.2 build) includes <SDL_thread.h>/<SDL_mutex.h> without the SDL/ prefix
set_source_files_properties(${oal_sources} PROPERTIES INCLUDE_DIRECTORIES "${HPL1_DEPS}/include/SDL")
if(HPB_EXTRA_INCLUDE)
    target_include_directories(hpl1 PUBLIC ${HPB_EXTRA_INCLUDE})
endif()
target_link_libraries(hpl1 PUBLIC hpb_angelscript271)

if(MSVC)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
        message(FATAL_ERROR "HPL1 and its libraries are 32-bit: configure with -A Win32")
    endif()
    # VS2003-era code: for-loop variables used after the loop (/Zc:forScope-), no two-phase lookup (/permissive)
    target_compile_definitions(hpl1 PUBLIC WIN32 _WINDOWS _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE
                               _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS _HAS_STD_BYTE=0)
    set(OLD_CODE_FLAGS /W1 /MP /EHsc /permissive /std:c++14 /Zc:forScope- /FI${COMPAT}/hpb_compat_msvc.h
                       /wd4996 /wd4244 /wd4267 /wd4305 /wd4018 /wd4800)
    target_compile_options(hpl1 PUBLIC ${OLD_CODE_FLAGS})
    # as_config.h of 2.7.1b defines vsnprintf as a macro for MSVC; the UCRT stdio.h refuses that macro when it comes
    # first - stdio.h is included before anything else
    target_compile_options(hpb_angelscript271 PRIVATE /W0 /MP /EHsc /permissive /Zc:forScope- /FIstdio.h)
    target_compile_definitions(hpb_angelscript271 PRIVATE _CRT_SECURE_NO_WARNINGS)
    file(GLOB dep_libs ${HPL1_DEPS}/lib/*.lib)
    target_link_libraries(hpl1 PUBLIC ${dep_libs} opengl32 glu32 user32 gdi32 winmm shell32 legacy_stdio_definitions)
else()
    target_compile_options(hpl1 PUBLIC -w -fpermissive -std=gnu++98 -include ${COMPAT}/hpb_compat_gcc.h)
    target_compile_options(hpb_angelscript271 PRIVATE -w -fpermissive)
    file(GLOB dep_libs ${HPL1_DEPS}/lib/*.so ${HPL1_DEPS}/lib/*.a)
    target_link_libraries(hpl1 PUBLIC ${dep_libs} GL GLU X11 pthread dl)
endif()

add_executable(hplBridge hpb_host1.cpp)
target_include_directories(hplBridge PRIVATE ${COMMON})
target_link_libraries(hplBridge PRIVATE hpl1)
target_compile_definitions(hplBridge PRIVATE HPB_EXHIBIT="hpl1")
if(WIN32)
    set_target_properties(hplBridge PROPERTIES WIN32_EXECUTABLE ON)
    target_link_libraries(hplBridge PRIVATE ws2_32)
    target_link_options(hplBridge PRIVATE /SAFESEH:NO /NODEFAULTLIB:libcmt.lib)
    # the tree asks for its libraries by their 2007 names (#pragma comment(lib, ...)); all of them are linked
    # explicitly above (deps/hpl1/lib, AngelScript built here); GLaux and SDLmain are not used at all
    foreach(l angelscript GLaux SDLmain SDL SDL_image SDL_ttf Cg CgGL newton openal32 libogg libtheora
              libvorbis libvorbisfile)
        target_link_options(hplBridge PRIVATE /NODEFAULTLIB:${l}.lib)
    endforeach()
endif()
