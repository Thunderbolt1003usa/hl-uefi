cmake_minimum_required(VERSION 3.20)
project(half_life_uefi C CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(FWGS "${CMAKE_CURRENT_LIST_DIR}/../../xash3d-fwgs" CACHE PATH "Xash3D FWGS source")
set(EDK2 "${CMAKE_CURRENT_LIST_DIR}/../../edk2" CACHE PATH "EDK2 source")
set(EDK2_LIBC "${CMAKE_CURRENT_LIST_DIR}/../../edk2-libc" CACHE PATH "EDK2 standard C library")

add_library(fw_environment INTERFACE)
target_include_directories(fw_environment INTERFACE
    "${CMAKE_CURRENT_LIST_DIR}/.."
    "${EDK2_LIBC}/StdLib/Include"
    "${EDK2_LIBC}/StdLib/Include/X64"
    "${EDK2}/MdePkg/Include"
    "${EDK2}/MdePkg/Include/X64"
)
target_compile_definitions(fw_environment INTERFACE XASH_UEFI=1 UEFI_C_SOURCE UNICODE)
target_compile_options(fw_environment INTERFACE /X "/FI${CMAKE_CURRENT_LIST_DIR}/efi_compat.h"
    /Zl /GS- /Gs32768 /Zc:wchar_t- /Zc:__cplusplus
    "$<$<COMPILE_LANGUAGE:CXX>:/GR->" "$<$<COMPILE_LANGUAGE:CXX>:/EHs-c->"
    "$<$<COMPILE_LANGUAGE:CXX>:/Zc:threadSafeInit->")
target_compile_features(fw_environment INTERFACE c_std_17)

add_library(fwgs_environment INTERFACE)
target_link_libraries(fwgs_environment INTERFACE fw_environment)
target_include_directories(fwgs_environment INTERFACE
    "${FWGS}/common" "${FWGS}/public" "${FWGS}/pm_shared" "${FWGS}/filesystem"
    "${FWGS}/engine" "${FWGS}/engine/common" "${FWGS}/engine/common/imagelib"
    "${FWGS}/engine/common/soundlib" "${FWGS}/engine/server" "${FWGS}/engine/client"
    "${FWGS}/engine/client/vgui" "${FWGS}/engine/platform"
    "${FWGS}/3rdparty/library_suffix/include" "${FWGS}/3rdparty/miniz"
)
target_compile_definitions(fwgs_environment INTERFACE XASH_STATIC_LIBS=1 XASH_MINIZ=1 MINIZ_NO_ARCHIVE_APIS
    ALLOCA_H=<stddef.h> HAVE_STRNCASECMP=1 HAVE_STRCASECMP=1 HAVE_STRLCAT=1 HAVE_STRLCPY=1)

file(GLOB engine_c CONFIGURE_DEPENDS
    "${FWGS}/engine/common/*.c" "${FWGS}/engine/common/imagelib/*.c"
    "${FWGS}/engine/common/soundlib/*.c" "${FWGS}/engine/server/*.c"
    "${FWGS}/engine/platform/uefi/*.c"
)
file(GLOB_RECURSE client_c CONFIGURE_DEPENDS "${FWGS}/engine/client/*.c")
list(FILTER client_c EXCLUDE REGEX "(snd_mp3|snd_ogg_opus|snd_ogg_vorbis|ogg_filestream|/voice|/cl_steam)\\.c$")
list(FILTER engine_c EXCLUDE REGEX "(/launcher|/net_ws|/xrcon|/whereami)\\.c$")
add_library(fwgs_engine OBJECT ${engine_c} ${client_c} "${FWGS}/engine/platform/stub/s_stub.c"
    "${FWGS}/engine/platform/misc/lib_static.c")
target_link_libraries(fwgs_engine PRIVATE fwgs_environment)
target_include_directories(fwgs_engine PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
target_compile_definitions(fwgs_engine PRIVATE ENGINE_DLL=1 XASH_ENABLE_MAIN=1 XASH_REF_SOFT_ENABLED=1)

file(GLOB renderer_c CONFIGURE_DEPENDS "${FWGS}/ref/soft/*.c" "${FWGS}/ref/common/*.c")
add_library(fwgs_renderer OBJECT ${renderer_c})
target_link_libraries(fwgs_renderer PRIVATE fwgs_environment)
target_include_directories(fwgs_renderer PRIVATE "${FWGS}/ref/common" "${FWGS}/ref/soft")
target_compile_definitions(fwgs_renderer PRIVATE REF_DLL=1)

file(GLOB filesystem_sources CONFIGURE_DEPENDS "${FWGS}/filesystem/*.c" "${FWGS}/filesystem/*.cpp")
add_library(fwgs_filesystem OBJECT ${filesystem_sources})
target_link_libraries(fwgs_filesystem PRIVATE fwgs_environment)

file(GLOB public_c CONFIGURE_DEPENDS "${FWGS}/public/*.c")
add_library(fwgs_public OBJECT ${public_c} "${FWGS}/3rdparty/library_suffix/src/library_suffix.c"
    "${FWGS}/3rdparty/miniz/miniz.c")
target_link_libraries(fwgs_public PRIVATE fwgs_environment)
target_compile_definitions(fwgs_public PRIVATE
    XASH_BUILD_COMMIT="364b08f1" XASH_BUILD_BRANCH="uefi" XASH_BUILD_COMMIT_DATE="2026-12-03")

set(HLSDK "${CMAKE_CURRENT_LIST_DIR}/../../hlsdk-portable" CACHE PATH "HLSDK Portable source")

# Read the upstream client/server source lists to keep shared weapon and movement
# sources in the right module without duplicating the complete lists here.
function(sdk_sources directory variable output)
    file(READ "${directory}/CMakeLists.txt" definition)
    string(REGEX MATCHALL "(set[ \t]*\\([ \t]*${variable}|list\\(APPEND ${variable})[^)]*\\)" blocks "${definition}")
    set(sources "")
    foreach(block IN LISTS blocks)
        string(REGEX MATCHALL "[A-Za-z0-9_./-]+\\.(cpp|c)([ \t\r\n]|\\))" entries "${block}")
        foreach(entry IN LISTS entries)
            string(REGEX REPLACE "[ \t\r\n)]+$" "" source "${entry}")
            if(NOT source MATCHES "/openbsd/" AND EXISTS "${directory}/${source}")
                get_filename_component(absolute "${directory}/${source}" ABSOLUTE)
                list(APPEND sources "${absolute}")
            endif()
        endforeach()
    endforeach()
    if(NOT sources)
        message(FATAL_ERROR "Source list ${variable} was not found in ${directory}")
    endif()
    list(REMOVE_DUPLICATES sources)
    set(${output} "${sources}" PARENT_SCOPE)
endfunction()

add_library(sdk_environment INTERFACE)
target_link_libraries(sdk_environment INTERFACE fw_environment)
target_include_directories(sdk_environment INTERFACE
    "${HLSDK}/dlls" "${HLSDK}/dlls/wpn_shared" "${HLSDK}/public" "${HLSDK}/common"
    "${HLSDK}/engine" "${HLSDK}/pm_shared" "${HLSDK}/game_shared"
)
target_compile_definitions(sdk_environment INTERFACE
    HAVE_STRLCPY=1 HAVE_STRLCAT=1 stricmp=strcasecmp strnicmp=strncasecmp _snprintf=snprintf _vsnprintf=vsnprintf
    CLIENT_WEAPONS XASH_BUILD_COMMIT="b5624906" XASH_BUILD_BRANCH="uefi")

sdk_sources("${HLSDK}/cl_dll" CLDLL_SOURCES sdk_client_c)
sdk_sources("${HLSDK}/dlls" SVDLL_SOURCES sdk_server_c)
add_library(sdk_client OBJECT ${sdk_client_c})
target_link_libraries(sdk_client PRIVATE sdk_environment)
target_include_directories(sdk_client BEFORE PRIVATE "${HLSDK}/cl_dll" "${HLSDK}/cl_dll/hl" "${HLSDK}/utils/vgui/include")
target_compile_definitions(sdk_client PRIVATE CLIENT_DLL INTERNAL_VGUI_SUPPORT)
add_library(sdk_server OBJECT ${sdk_server_c})
target_link_libraries(sdk_server PRIVATE sdk_environment)
add_library(sdk_version OBJECT "${HLSDK}/game_shared/vcs_info.c")
target_link_libraries(sdk_version PRIVATE sdk_environment)

file(GLOB freevgui_sources CONFIGURE_DEPENDS "${HLSDK}/freevgui/*.cpp" "${HLSDK}/freevgui/controls/*.cpp"
    "${HLSDK}/freevgui/platform/common/*.cpp" "${HLSDK}/freevgui/platform/posix/*.cpp"
    "${HLSDK}/freevgui/platform/xash3d-fwgs/*.cpp")
add_library(sdk_vgui OBJECT ${freevgui_sources})
target_link_libraries(sdk_vgui PRIVATE sdk_environment)
target_include_directories(sdk_vgui PRIVATE "${HLSDK}/freevgui")
target_compile_definitions(sdk_vgui PRIVATE INTERNAL_VGUI_SUPPORT)

set(MAINUI "${FWGS}/3rdparty/mainui")
file(GLOB menu_sources CONFIGURE_DEPENDS "${MAINUI}/*.cpp" "${MAINUI}/controls/*.cpp" "${MAINUI}/font/*.cpp"
    "${MAINUI}/menus/*.cpp" "${MAINUI}/menus/dynamic/*.cpp" "${MAINUI}/miniutl/*.cpp" "${MAINUI}/model/*.cpp")
add_library(fwgs_menu OBJECT ${menu_sources})
target_link_libraries(fwgs_menu PRIVATE fwgs_environment)
target_include_directories(fwgs_menu PRIVATE "${MAINUI}" "${MAINUI}/controls" "${MAINUI}/font"
    "${MAINUI}/menus" "${MAINUI}/miniutl" "${MAINUI}/model")
target_compile_options(fwgs_menu PRIVATE /U_WIN32 "/FI${CMAKE_CURRENT_LIST_DIR}/menu_compat.h")
target_compile_definitions(fwgs_menu PRIVATE STDINT_H=<stdint.h> _vsnprintf=vsnprintf __STDC_FORMAT_MACROS)

add_library(fw_entry OBJECT entry.c c_runtime.c cxx_runtime.cpp hid_report.c "${CMAKE_CURRENT_LIST_DIR}/../firmware.c")
target_link_libraries(fw_entry PRIVATE fw_environment)
target_include_directories(fw_entry PRIVATE "${EDK2}/ShellPkg/Include")
