// Проверка разбора ответа сервера времени. Сборка: cmake --build build --target watch_timesync_test && ./bin/watch_timesync_test
#include "watch/timesync_parse.h"
#include <stdio.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
    int64_t u = 0; int tz = 99;
    CHECK(timesync_parse("{\"utc_offset\":\"+03:00\",\"unixtime\":1754154131,\"timezone\":\"Europe/Moscow\"}", &u, &tz) && u == 1754154131 && tz == 180);
    CHECK(timesync_parse("{\"unixtime\":1754154131,\"utc_offset\":\"-04:30\"}", &u, &tz) && tz == -270);
    CHECK(timesync_parse("{\"unixtime\":1754154131,\"utc_offset\":\"+0545\"}", &u, &tz) && tz == 345);
    CHECK(timesync_parse("{\"unixtime\":1754154131,\"utc_offset\":\"Z\"}", &u, &tz) && tz == 0);
    CHECK(!timesync_parse("<html>Login</html>", &u, &tz));                                  // страница портала
    CHECK(!timesync_parse("{\"unixtime\":1754154131}", &u, &tz));                            // нет пояса
    CHECK(!timesync_parse("{\"unixtime\":5,\"utc_offset\":\"+03:00\"}", &u, &tz));          // время из 1970 года
    CHECK(!timesync_parse("{\"unixtime\":1754154131,\"utc_offset\":\"+25:00\"}", &u, &tz)); // нелепый пояс
    CHECK(!timesync_parse(NULL, &u, &tz));
    printf(fails ? "FAILED: %d\n" : "timesync_parse: all ok\n", fails);
    return fails != 0;
}
