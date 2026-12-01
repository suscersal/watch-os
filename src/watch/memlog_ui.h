// memlog_ui.h - окно «Не хватает памяти» поверх всего и фоновая запись журнала (см. memlog.h).
#pragma once

void memlog_ui_init(void);    // один раз после sys_ui_init: таймер интерфейса опрашивает memlog_poll()
