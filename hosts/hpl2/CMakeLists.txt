# HPL2 host for blender-hpl: the original HPL2 engine (Amnesia: The Dark Descent / A Machine for Pigs)
# built as a static library from the exhibit's tree, plus hplBridge (the host process).
#
# The engine sources are not modified. What the tree cannot build on its own is in compat/:
#   - the FBX SDK 2012 is gone from the internet: MeshLoaderFBX.cpp is replaced by a stub loader that
#     loads nothing (compat/fbxsdk.h + compat/hpb_fbx_stub.cpp); the games ship .dae/.msh models, not .fbx;
#   - Linux: BuildID source is generated here (the tree runs a perl script for it).
#
# Windows (build.ps1): Visual Studio 2022+ (-A Win32), libraries from the tree's dependencies.zip (lib/win32);
# runtime DLLs come from the installed game.
# Linux (only a check build): libraries from dependencies.zip (lib/linux/lib64), system libGL.
cmake_minimum_required(VERSION 3.16)
project(hpb_hpl2 C CXX)

set(HPB_EXHIBIT "hpl2-tdd" CACHE STRING "hpl2-tdd (Amnesia: The Dark Descent) or hpl2-amfp (A Machine for Pigs)")
set(HPL2_ROOT "" CACHE PATH "HPL2 folder of the exhibit tree (museum/<exhibit>/HPL2)")
set(HPL2_DEPS "" CACHE PATH "Unpacked dependencies.zip of the same tree")
set(HPB_EXTRA_INCLUDE "" CACHE PATH "Extra include folder (Linux check build: GL headers)")
option(HPB_ANGELSCRIPT_FROM_SOURCE "Link AngelScript built from HPB_ANGELSCRIPT_DIR instead of the prebuilt one" OFF)
set(HPB_ANGELSCRIPT_DIR "" CACHE PATH "AngelScript sdk folder (sdk/angelscript/source) when HPB_ANGELSCRIPT_FROM_SOURCE")

if(NOT EXISTS "${HPL2_ROOT}/core/include/hpl.h")
    message(FATAL_ERROR "HPL2_ROOT does not point to an HPL2 tree: ${HPL2_ROOT}")
endif()
if(NOT EXISTS "${HPL2_DEPS}/include/angelscript.h")
    message(FATAL_ERROR "HPL2_DEPS does not point to unpacked dependencies.zip: ${HPL2_DEPS}")
endif()

set(CORE "${HPL2_ROOT}/core")
set(COMMON "${CMAKE_CURRENT_SOURCE_DIR}/../common")
set(COMPAT "${CMAKE_CURRENT_SOURCE_DIR}/compat")

if(WIN32)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
        message(FATAL_ERROR "The HPL2 libraries in dependencies.zip are 32-bit: configure with -A Win32")
    endif()
    set(DEP_LIB "${HPL2_DEPS}/lib/win32")
else()
    if(EXISTS "${HPL2_DEPS}/lib/linux/lib64")
        set(DEP_LIB "${HPL2_DEPS}/lib/linux/lib64")
    else()
        set(DEP_LIB "${HPL2_DEPS}/lib/linux64")
    endif()
endif()

# --- engine sources ---------------------------------------------------------------------------------
file(GLOB common_sources
    ${CORE}/sources/ai/*.cpp ${CORE}/sources/engine/*.cpp ${CORE}/sources/generate/*.cpp
    ${CORE}/sources/graphics/*.cpp ${CORE}/sources/gui/*.cpp ${CORE}/sources/haptic/*.cpp
    ${CORE}/sources/input/*.cpp ${CORE}/sources/math/*.cpp ${CORE}/sources/physics/*.cpp
    ${CORE}/sources/resources/*.cpp ${CORE}/sources/scene/*.cpp ${CORE}/sources/sound/*.cpp
    ${CORE}/sources/system/*.cpp)

set(I ${CORE}/sources/impl)
file(GLOB impl_sources
    ${I}/tinyXml/*.cpp ${I}/XmlDocumentTiny.cpp
    ${I}/SqScript.cpp ${I}/scriptarray.cpp ${I}/scripthelper.cpp
    ${I}/scriptstring.cpp ${I}/scriptstring_utils.cpp ${I}/scriptstdstring.cpp ${I}/scriptstdstring_utils.cpp
    ${I}/BitmapLoader*.cpp ${I}/VideoStreamTheora.cpp ${I}/*Newton.cpp
    ${I}/FrameBufferGL.cpp ${I}/GLSL*.cpp ${I}/OcclusionQueryOGL.cpp
    ${I}/VertexBufferOGL_Array.cpp ${I}/VertexBufferOGL_VBO.cpp ${I}/VertexBufferOpenGL.cpp
    ${I}/GamepadSDL.cpp ${I}/GamepadSDL2.cpp ${I}/KeyboardSDL.cpp ${I}/MouseSDL.cpp ${I}/TimerSDL.cpp
    ${I}/LowLevelGraphicsSDL.cpp ${I}/LowLevelInputSDL.cpp ${I}/LowLevelResourcesSDL.cpp
    ${I}/LowLevelSystemSDL.cpp ${I}/SDLEngineSetup.cpp ${I}/SDLFontData.cpp ${I}/SDLTexture.cpp
    ${I}/LowLevelSoundOpenAL.cpp ${I}/OpenAL*.cpp
    ${I}/MeshLoaderCollada.cpp ${I}/MeshLoaderColladaHelpers.cpp ${I}/MeshLoaderColladaLoader.cpp
    ${I}/MeshLoaderMSH.cpp)
list(APPEND impl_sources ${COMPAT}/hpb_fbx_stub.cpp)          # instead of MeshLoaderFBX.cpp

if(WIN32)
    # as in _HPL2_2010.vcxproj
    list(APPEND impl_sources ${I}/PlatformWin32.cpp ${I}/MutexWin32.cpp ${I}/ThreadWin32.cpp
                             ${CORE}/sources/BuildID_HPL2_0_Win32.cpp)
else()
    list(APPEND impl_sources ${I}/PlatformUnix.cpp ${I}/PlatformSDL.cpp ${I}/MutexSDL.cpp ${I}/ThreadSDL.cpp
                             ${HPL2_DEPS}/sources/binreloc/binreloc.c)
    set(BUILDID "${CMAKE_CURRENT_BINARY_DIR}/BuildID_HPL2_0_Linux.cpp")
    file(WRITE ${BUILDID} "static const char* gsBuildID = \"HPL2_0_blender_hpl\";\nconst char* GetBuildID_HPL2_0(){ return gsBuildID; }\n")
    list(APPEND impl_sources ${BUILDID})
endif()

file(GLOB oal_sources ${HPL2_DEPS}/OALWrapper/sources/*.cpp)

if(HPB_ANGELSCRIPT_FROM_SOURCE)
    # the prebuilt angelscript.lib was made by VS2010: its objects carry _MSC_VER=1600 and do not link with
    # newer compilers (LNK2038) - build.ps1 downloads the same AngelScript version and it is built here
    file(GLOB as_sources ${HPB_ANGELSCRIPT_DIR}/*.cpp)
    add_library(hpb_angelscript STATIC ${as_sources})
    if(MSVC)
        target_compile_options(hpb_angelscript PRIVATE /W0 /MP)
    endif()
    target_include_directories(hpb_angelscript PUBLIC ${HPB_ANGELSCRIPT_DIR}/../include)
    set(ANGELSCRIPT_LIB hpb_angelscript)
endif()

add_library(hpl2 STATIC ${common_sources} ${impl_sources} ${oal_sources})

# compat first: fbxsdk.h stub; engine includes; OALWrapper before the dependencies (its own AL headers)
target_include_directories(hpl2 PUBLIC
    ${COMPAT}
    ${CORE}/include
    ${HPL2_DEPS}/OALWrapper/include
    ${HPL2_DEPS}/include
    ${HPL2_DEPS}/include/SDL2
    ${HPL2_DEPS}/include/AL)
if(HPB_EXTRA_INCLUDE)
    target_include_directories(hpl2 PUBLIC ${HPB_EXTRA_INCLUDE})
endif()
if(NOT WIN32)
    target_include_directories(hpl2 PRIVATE ${HPL2_DEPS}/sources/binreloc)
    set_source_files_properties(${HPL2_DEPS}/sources/binreloc/binreloc.c PROPERTIES COMPILE_DEFINITIONS ENABLE_BINRELOC)
endif()

target_compile_definitions(hpl2 PUBLIC USE_SDL2 USE_OALWRAPPER)
if(HPB_EXHIBIT STREQUAL "hpl2-amfp")
    target_compile_definitions(hpl2 PUBLIC HPB_AMFP=1)
endif()

if(MSVC)
    # VS2010-era code on MSVC 14.5x: as in _HPL2_2010.vcxproj (WIN32;_WINDOWS), plus what modern CRT/STL need
    target_compile_definitions(hpl2 PUBLIC WIN32 _WINDOWS _CRT_SECURE_NO_WARNINGS
                               _CRT_NONSTDC_NO_DEPRECATE _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS
                               _HAS_STD_BYTE=0
                               # windows.h included under #pragma pack in the tree: VS2010 did not check this
                               WINDOWS_IGNORE_PACKING_MISMATCH)
    target_compile_options(hpl2 PUBLIC /W1 /MP /EHsc /Zc:wchar_t /permissive /std:c++14 /FI${COMPAT}/hpb_compat_msvc.h)
    target_compile_options(hpl2 PUBLIC /wd4996 /wd4244 /wd4267 /wd4305 /wd4018 /wd4800)
else()
    target_compile_options(hpl2 PUBLIC -w -fpermissive -std=gnu++98 -include ${COMPAT}/hpb_compat_gcc.h)
    set_source_files_properties(${HPL2_DEPS}/sources/binreloc/binreloc.c PROPERTIES COMPILE_OPTIONS "-std=gnu99")
endif()

# --- libraries --------------------------------------------------------------------------------------
if(WIN32)
    find_package(OpenGL REQUIRED)
    set(HPL2_LIBS
        ${DEP_LIB}/SDL2.lib ${DEP_LIB}/DevIL.lib ${DEP_LIB}/glew32.lib ${DEP_LIB}/zlibwapi.lib
        ${DEP_LIB}/newton.lib ${DEP_LIB}/OpenAL32.lib
        ${DEP_LIB}/libogg.lib ${DEP_LIB}/libvorbis.lib ${DEP_LIB}/libvorbisfile.lib ${DEP_LIB}/libtheora.lib
        OpenGL::GL glu32 user32 gdi32 shell32 winmm legacy_stdio_definitions)
    if(NOT ANGELSCRIPT_LIB)
        set(ANGELSCRIPT_LIB ${DEP_LIB}/angelscript.lib)
    endif()
else()
    find_library(GL_LIB NAMES GL libGL.so.1 REQUIRED)
    find_library(GLU_LIB GLU)
    if(NOT GLU_LIB)
        set(GLU_LIB "")
    endif()
    # dependencies.zip stores the .so symlinks as small text files: link the real (longest-named) library
    function(hpb_dep_so out pattern)
        file(GLOB cands "${DEP_LIB}/${pattern}*")
        set(best "")
        foreach(c ${cands})
            if(IS_SYMLINK ${c} OR IS_DIRECTORY ${c})
                continue()
            endif()
            file(SIZE ${c} sz)
            string(LENGTH "${c}" len)
            string(LENGTH "${best}" blen)
            if(sz GREATER 1024 AND len GREATER blen)
                set(best ${c})
            endif()
        endforeach()
        if(NOT best)
            message(FATAL_ERROR "no ${pattern} in ${DEP_LIB}")
        endif()
        set(${out} ${best} PARENT_SCOPE)
    endfunction()
    hpb_dep_so(SO_SDL2 libSDL2-2.0.so)
    hpb_dep_so(SO_IL libIL.so)
    hpb_dep_so(SO_AL libopenal.so)
    hpb_dep_so(SO_OGG libogg.so)
    hpb_dep_so(SO_VORBIS libvorbis.so)
    hpb_dep_so(SO_VORBISFILE libvorbisfile.so)
    hpb_dep_so(SO_THEORA libtheora.so)
    set(HPL2_LIBS
        ${SO_SDL2} ${SO_IL} ${DEP_LIB}/libGLEW.a ${DEP_LIB}/libNewton.a
        ${SO_AL} ${SO_OGG} ${SO_VORBIS} ${SO_VORBISFILE}
        ${SO_THEORA} ${GL_LIB} ${GLU_LIB} X11 pthread dl z)
    if(NOT ANGELSCRIPT_LIB)
        set(ANGELSCRIPT_LIB ${DEP_LIB}/libangelscript.a)
    endif()
endif()
target_link_libraries(hpl2 PUBLIC ${ANGELSCRIPT_LIB} ${HPL2_LIBS})

# --- host ------------------------------------------------------------------------------------------
add_executable(hplBridge hpb_host.cpp hpb_world.cpp)
target_include_directories(hplBridge PRIVATE ${COMMON} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(hplBridge PRIVATE hpl2)
if(WIN32)
    set_target_properties(hplBridge PROPERTIES WIN32_EXECUTABLE ON)
    target_link_libraries(hplBridge PRIVATE ws2_32)
    target_link_options(hplBridge PRIVATE /SAFESEH:NO /NODEFAULTLIB:libcmt.lib)
    # the tree and OALWrapper ask for libraries by name (#pragma comment(lib, ...)): AngelScript is built here,
    # the rest is linked explicitly (HPL2_LIBS); Cg, SDL_ttf (its code is commented out), TaskKeyHook and SDL 1.2
    # are not used by HPL2 / this build
    foreach(l angelscript angelscriptd Cg CgGL SDL_ttf TaskKeyHook newton libogg libtheora libvorbis libvorbisfile openal32
              SDL fmodvc)
        target_link_options(hplBridge PRIVATE /NODEFAULTLIB:${l}.lib)
    endforeach()
else()
    # the prebuilt static libraries (GLEW, Newton) are not position independent
    set_target_properties(hplBridge PROPERTIES BUILD_RPATH "${DEP_LIB}" POSITION_INDEPENDENT_CODE OFF)
    target_link_options(hplBridge PRIVATE -no-pie)
endif()
target_compile_definitions(hplBridge PRIVATE HPB_EXHIBIT="${HPB_EXHIBIT}")
