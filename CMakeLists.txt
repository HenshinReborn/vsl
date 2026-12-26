cmake_minimum_required(VERSION 3.16)
if (NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "")
endif ()
project(vsl C)
include("${VITASDK}/share/vita.cmake" REQUIRED)

set(APP_VERSION "0.12")
set(TITLE_ID "HMST00001")
set(LIBS "${CMAKE_SOURCE_DIR}/third_party" CACHE PATH "Where setup.sh put the libraries")
set(TUNNEL_LIBRARY "${LIBS}/tailscale-vita/target/armv7-sony-vita-newlibeabihf/release/libvsl_tunnel.a"
        CACHE FILEPATH "Built by build.sh")

# ihslib and protobuf-c, both as they come from setup.sh
file(GLOB_RECURSE IHSLIB_SOURCES "${LIBS}/ihslib/src/*.c" "${LIBS}/ihslib/protobuf/*.c")
list(FILTER IHSLIB_SOURCES EXCLUDE REGEX "/src/(hid/sdl|platforms)/|impl_openssl\\.c$")
file(GLOB_RECURSE PROTOBUF_C_SOURCES "${LIBS}/protobuf-c/protobuf-c.c")
add_library(ihslib STATIC ${IHSLIB_SOURCES} ${PROTOBUF_C_SOURCES} src/ihs/thread.c src/ihs/net_vita.c src/ihs/pad.c)
target_include_directories(ihslib PUBLIC "${LIBS}/ihslib/include" PRIVATE src "${LIBS}/ihslib/src"
        "${LIBS}/ihslib/protobuf" "${LIBS}/protobuf-c" "${LIBS}" "${LIBS}/tailscale-vita/crates/vsl-tunnel/include")
# ihslib passes a thread function without its context parameter in one place, which newer compilers refuse
target_compile_options(ihslib PRIVATE -O2 -w -Wno-error=incompatible-pointer-types)

add_executable(vsl
        src/main.c src/link.c src/play.c src/menus.c src/ui.c src/remote.c src/picture_vita.c src/h264.c src/sound.c
        src/store.c src/actions.c src/journal.c src/wifi.c src/os_vita.c src/libc_gaps.c)
target_include_directories(vsl PRIVATE src "${LIBS}/tailscale-vita/crates/vsl-tunnel/include")
target_compile_definitions(vsl PRIVATE VERSION="${APP_VERSION}")
target_compile_options(vsl PRIVATE -O2 -Wall -Wextra)
target_link_libraries(vsl PRIVATE ihslib "${TUNNEL_LIBRARY}" mbedcrypto
        vita2d opus freetype png jpeg bz2 z m pthread
        SceAppMgr_stub SceAudio_stub SceCommonDialog_stub SceCtrl_stub SceDisplay_stub SceGxm_stub SceIofilemgr_stub
        SceKernelThreadMgr_stub SceLibKernel_stub SceNet_stub SceNetCtl_stub ScePgf_stub ScePower_stub
        SceProcessmgr_stub ScePvf_stub SceRtc_stub SceShellSvc_stub SceSysmem_stub SceSysmodule_stub SceTouch_stub
        SceVideodec_stub)

# UNSAFE gives the extended permissions that the tunnel's network port and the PS button need
vita_create_self(eboot.bin vsl UNSAFE)
vita_create_vpk(vsl.vpk ${TITLE_ID} eboot.bin
        VERSION "00.93"
        NAME "VSL"
        FILE sce_sys/icon0.png sce_sys/icon0.png
        FILE LICENSE LICENSE.txt
        FILE THIRD-PARTY-LICENSES.txt THIRD-PARTY-LICENSES.txt
        FILE patches/LICENSE.ihslib LICENSE.ihslib.txt
        FILE patches/LICENSE.GPL-3.0 LICENSE.GPL-3.0.txt
        FILE sce_sys/pic0.png sce_sys/pic0.png
        FILE sce_sys/livearea/contents/bg0.png sce_sys/livearea/contents/bg0.png
        FILE sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
        FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml)
