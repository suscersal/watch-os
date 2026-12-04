# Встроенные приложения: копии apps/*/*.json кладутся внутрь прошивки (seed_data.c), чтобы после обновления по воздуху
# (оно не трогает раздел storage) новые приложения появлялись сами, без перепрошивки storage.bin. См. seed_apps.c.
# Нужны WATCH_ROOT и SEED_OUT_DIR; список файлов остаётся в SEED_JSON (CMakeLists следит за ними).
if(CMAKE_SCRIPT_MODE_FILE)      # CONFIGURE_DEPENDS в скрипт-режиме недопустим (так файл проверяют вне ESP-IDF)
    file(GLOB SEED_JSON ${WATCH_ROOT}/apps/*/*.json)
else()
    file(GLOB SEED_JSON CONFIGURE_DEPENDS ${WATCH_ROOT}/apps/*/*.json)   # новое приложение в apps/ запускает пересборку
endif()
list(SORT SEED_JSON)
set(SEED_C "// Создано CMake (seed_apps.cmake): apps/*/*.json внутри прошивки. Не править.\n#include \"seed_apps.h\"\n")
set(SEED_TABLE "")
set(SEED_N 0)
foreach(f ${SEED_JSON})
    file(RELATIVE_PATH rel ${WATCH_ROOT}/apps ${f})
    file(READ ${f} hex HEX)
    string(LENGTH "${hex}" hexlen)
    if(hexlen GREATER 0 AND hexlen LESS 32768)          # пустые и длиннее 16 КБ не встраиваем
        math(EXPR n "${hexlen} / 2")
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
        string(APPEND SEED_C "static const unsigned char seed_${SEED_N}[] = {${bytes}};\n")
        string(APPEND SEED_TABLE "    {\"${rel}\", seed_${SEED_N}, ${n}},\n")
        math(EXPR SEED_N "${SEED_N} + 1")
    endif()
endforeach()
string(APPEND SEED_C "const seed_file_t seed_files[] = {\n${SEED_TABLE}    {0, 0, 0}\n};\n")
file(WRITE ${SEED_OUT_DIR}/seed_data.c "${SEED_C}")
