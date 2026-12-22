/*
 * Transparent hbmenu stub NRO for me1-sw2 (libounce / ounce-devkit).
 * If envHasNextLoad() is true and both sdmc:/switch/tanda/auto.flag and
 * sdmc:/switch/tanda_launcher.nro exist, chains to tanda_launcher.nro;
 * otherwise chains to sdmc:/switch/hbmenu_real.nro if present, and exits cleanly.
 */
#include <stdbool.h>
#include <sys/stat.h>

#include <switch.h>

#define AUTO_FLAG_PATH "sdmc:/switch/tanda/auto.flag"
#define TANDA_LAUNCHER_PATH "sdmc:/switch/tanda_launcher.nro"
#define HBMENU_REAL_PATH "sdmc:/switch/hbmenu_real.nro"

static bool file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    if (envHasNextLoad() &&
        file_exists(AUTO_FLAG_PATH) &&
        file_exists(TANDA_LAUNCHER_PATH)) {
        envSetNextLoad(TANDA_LAUNCHER_PATH, TANDA_LAUNCHER_PATH);
        return 0;
    }

    if (file_exists(HBMENU_REAL_PATH)) {
        envSetNextLoad(HBMENU_REAL_PATH, HBMENU_REAL_PATH);
    }

    return 0;
}
