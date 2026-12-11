cmake_minimum_required(VERSION 3.10)
project(vita_lumivita C)

if(NOT DEFINED ENV{VITASDK})
  message(FATAL_ERROR "VITASDK environment variable is not set")
endif()
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Wextra -Os -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,-q")

add_executable(vita_lumivita main.c)
target_compile_options(vita_lumivita PRIVATE -fno-unwind-tables -fno-asynchronous-unwind-tables)

# A second bubble on purpose: the original LumiVita (LUMIVITA1) still owns the
# LED driver, and this build must never be able to displace it by accident.
set(LUMI_VPK vita_lumivita.vpk)
set(LUMI_TITLE LUMIVITA2)
set(LUMI_NAME "LumiVita UI")

target_link_libraries(vita_lumivita
  vitaGL
  vitashark
  SceShaccCgExt
  SceShaccCg_stub
  SceKernelDmacMgr_stub
  SceKernelThreadMgr_stub
  SceKernelModulemgr_stub
  SceIofilemgr_stub
  SceAudio_stub
  mathneon
  taihen_stub
  SceAppMgr_stub
  SceDisplay_stub
  SceCtrl_stub
  SceTouch_stub
  SceGxm_stub
  SceCommonDialog_stub
  SceSysmodule_stub
  ScePgf_stub
  SceJpeg_stub
  m
  stdc++
  c
)

vita_create_self(eboot.bin vita_lumivita)

vita_create_vpk(${LUMI_VPK} ${LUMI_TITLE} eboot.bin
  VERSION 01.02
  NAME "${LUMI_NAME}"
  FILE "${CMAKE_CURRENT_SOURCE_DIR}/fonts/ProductSans-Regular.ttf" ProductSans-Regular.ttf
  FILE "${CMAKE_CURRENT_SOURCE_DIR}/fonts/ProductSans-Medium.ttf" ProductSans-Medium.ttf
  FILE sce_sys/icon0.png sce_sys/icon0.png
  FILE sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
  FILE sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
)
