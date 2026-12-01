cmake_minimum_required(VERSION 3.16)
project(lumivita C)

include(${VITASDK}/share/vita.cmake)

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/poppins_font.o
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/poppins.ttf
            ${CMAKE_CURRENT_BINARY_DIR}/poppins.ttf
    COMMAND ${CMAKE_OBJCOPY} -I binary -O elf32-littlearm -B arm poppins.ttf
            poppins_font.o
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/poppins.ttf)

add_executable(${PROJECT_NAME} main.c debugScreen.c sttext.c plugin_blob.c
    ${CMAKE_CURRENT_BINARY_DIR}/poppins_font.o)
target_link_libraries(${PROJECT_NAME} SceDisplay_stub SceCtrl_stub SceTouch_stub SceSysmem_stub m)

vita_create_self(${PROJECT_NAME}.elf ${PROJECT_NAME} UNSAFE)
vita_create_vpk(${PROJECT_NAME}_vpk LUMIVITA1 ${PROJECT_NAME}.elf
    VERSION "01.01"
    NAME "LumiVita"
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/livearea/icon0.png sce_sys/icon0.png
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/livearea/icon0_small.png sce_sys/icon0_small.png
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/livearea/bg.png sce_sys/livearea/contents/bg.png
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/livearea/startup.png sce_sys/livearea/contents/startup.png
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/livearea/template.xml sce_sys/livearea/contents/template.xml)
