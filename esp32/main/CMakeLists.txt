set(WATCH_ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)

# Ядро берём из общей папки src/ (то же самое, что собирается на ПК), без ПК-реализаций
file(GLOB WATCH_CORE ${WATCH_ROOT}/src/watch/*.c ${WATCH_ROOT}/src/watch/fonts/*.c)
list(FILTER WATCH_CORE EXCLUDE REGEX "plat_posix\\.c$|net_curl\\.c$|wifi_ctl_posix\\.c$")

# Встроенные копии apps/*/*.json (seed_apps.c); при раннем разборе компонентов (скрипт-режим) не нужны
set(SEED_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR})
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(${CMAKE_CURRENT_LIST_DIR}/seed_apps.cmake)
    foreach(f ${SEED_JSON})
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${f})   # изменился app.json - пересоздать seed_data.c
    endforeach()
endif()

idf_component_register(
    SRCS
        seed_apps.c ${CMAKE_CURRENT_BINARY_DIR}/seed_data.c sdimage_esp.c
        main.c wifi.c net_esp.c plat_esp.c audio_esp.c buttons_esp.c perf_esp.c imu_esp.c haptic_esp.c pm_esp.c ota_esp.c memlog_esp.c memguard_esp.c ntp_esp.c time_http.c taskinfo_esp.c ble_wake.c lv_mem_psram.c
        ${WATCH_ROOT}/src/launcher.c
        ${WATCH_CORE}
    INCLUDE_DIRS . ${WATCH_ROOT}/src
    REQUIRES
        esp_wifi esp_event esp_netif nvs_flash esp_http_client esp-tls mbedtls json
        esp_timer esp_system lwip bt driver app_update esp_app_format
        waveshare__esp32_s3_touch_amoled_2_06 lvgl joltwallet__littlefs fatfs)

# lvgl.h подключается как "lvgl.h" (см. src/watch/lvgl_inc.h); данные лежат на LittleFS в /flash
target_compile_definitions(${COMPONENT_LIB} PRIVATE LV_LVGL_H_INCLUDE_SIMPLE WATCH_ROOT="/flash/")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error=cpp)

# Образ файловой системы: apps/ и packages/ из репозитория.
# ВАЖНО: `idf.py flash` прошивает и этот образ, то есть стирает PIN и установленные приложения.
# Чтобы обновить только программу, используйте `idf.py app-flash`.
set(FS_STAGE ${CMAKE_BINARY_DIR}/fs_image)
file(REMOVE_RECURSE ${FS_STAGE})
file(COPY ${WATCH_ROOT}/apps DESTINATION ${FS_STAGE})
file(COPY ${WATCH_ROOT}/packages DESTINATION ${FS_STAGE})
file(COPY ${WATCH_ROOT}/assets/blob DESTINATION ${FS_STAGE}/assets)   # кадры и музыка приложения «Блоб»
littlefs_create_partition_image(storage ${FS_STAGE} FLASH_IN_PROJECT)

# lv_mem_psram.c нужен только библиотеке lvgl, а в строке линковки libmain.a стоит раньше, чем lvgl запрашивает lv_malloc_core
# (lv_init.o подтягивается позже, через lvgl_port), поэтому объект не берётся и линковка падает с undefined reference.
# -u заранее объявляет символ неопределённым: линковщик забирает из libmain.a весь lv_mem_psram.o.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-u,lv_malloc_core")
