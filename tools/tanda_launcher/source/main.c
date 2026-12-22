/*
 * Switch 2 batch (tanda) NRO launcher for me1-sw2 (libounce / ounce-devkit).
 * Reads NRO paths from /switch/tanda/lista.txt, tracks index in estado.txt,
 * logs progress to resumen.txt, and chains NROs via envSetNextLoad().
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <switch.h>

#define TANDA_DIR "/switch/tanda"
#define LISTA_PATH TANDA_DIR "/lista.txt"
#define ESTADO_PATH TANDA_DIR "/estado.txt"
#define RESUMEN_PATH TANDA_DIR "/resumen.txt"
#define GO_FLAG_PATH TANDA_DIR "/go.flag"
#define DEFAULT_SELF_PATH "/switch/tanda_launcher.nro"

static const char *const k_hbmenu_candidates[] = {
    "sdmc:/switch/hbmenu_real.nro",
    "sdmc:/hbmenu_real.nro",
    "sdmc:/hbmenu-real.nro",
    "sdmc:/switch/hbmenu.nro",
    "sdmc:/hbmenu.nro.bak",
};

#define MAX_NROS 64
#define MAX_PATH_LEN 512
#define MAX_ARGS_LEN 512
#define CANCEL_WINDOW_NS (2000ULL * 1000ULL * 1000ULL)
#define GO_POLL_INTERVAL_NS (5ULL * 1000ULL * 1000ULL * 1000ULL)
#define POLL_SLEEP_NS 16000000LL

typedef struct {
    char nro_path[MAX_PATH_LEN];
    char extra_args[MAX_ARGS_LEN];
} TandaEntry;

static TandaEntry g_entries[MAX_NROS];
static bool g_has_console = false;

static void ui_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (g_has_console) {
        vprintf(fmt, ap);
    } else {
        vfprintf(stderr, fmt, ap);
    }
    va_end(ap);
}

static void ui_clear(void) {
    if (g_has_console) {
        printf("\x1b[2J\x1b[H");
    }
}

static void ui_flush(void) {
    if (g_has_console) {
        consoleUpdate(NULL);
    } else {
        fflush(stderr);
    }
}

static u64 now_ns(void) {
    return armTicksToNs(armGetSystemTick());
}

/* Strip leading/trailing whitespace and CR/LF in place. */
static char *trim_line(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

/* Write a formatted entry to resumen.txt and flush immediately. */
static void log_resumen(const char *mode, const char *fmt, ...) {
    FILE *f = fopen(RESUMEN_PATH, mode);
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fflush(f);
    fclose(f);
}

/* Load NRO paths and optional extra arguments from lista.txt. */
static int load_lista(const char *path, TandaEntry *items, int max_items) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;

    char line[MAX_PATH_LEN + MAX_ARGS_LEN + 64];
    int count = 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = trim_line(line);
        if (*p == '\0' || *p == '#') continue;
        if (count >= max_items) break;

        char *ws = p;
        while (*ws && !isspace((unsigned char)*ws)) ws++;
        const size_t path_len = (size_t)(ws - p);
        if (path_len == 0 || path_len >= MAX_PATH_LEN) {
            fclose(f);
            return -2;
        }
        memcpy(items[count].nro_path, p, path_len);
        items[count].nro_path[path_len] = '\0';

        while (*ws && isspace((unsigned char)*ws)) ws++;
        if (strlen(ws) >= MAX_ARGS_LEN) {
            fclose(f);
            return -2;
        }
        snprintf(items[count].extra_args, MAX_ARGS_LEN, "%s", ws);
        count++;
    }
    fclose(f);
    return count;
}

/* Read the last active 0-based index from estado.txt, or -1 if missing/invalid. */
static int read_estado_index(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;

    char line[MAX_PATH_LEN + 64];
    int idx = -1;
    while (fgets(line, sizeof(line), f)) {
        char *p = trim_line(line);
        if (strncmp(p, "INDEX=", 6) == 0) {
            char *end = NULL;
            long v = strtol(p + 6, &end, 10);
            if (end != p + 6 && *end == '\0' && v >= 0 && v < MAX_NROS) {
                idx = (int)v;
            }
            break;
        }
    }
    fclose(f);
    return idx;
}

/* Persist current launcher state to estado.txt. */
static void write_estado(const char *path, int index, const char *nro_path, const char *status) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "INDEX=%d\nCURRENT=%s\nSTATUS=%s\n",
            index, nro_path ? nro_path : "", status ? status : "");
    fflush(f);
    fclose(f);
}

/* Poll pad for B or + until timeout; returns true if canceled or applet exits. */
static bool wait_cancel_window(PadState *pad, u64 window_ns) {
    const u64 start = now_ns();
    while (appletMainLoop()) {
        padUpdate(pad);
        const u64 down = padGetButtonsDown(pad);
        if (down & (HidNpadButton_B | HidNpadButton_Plus)) {
            return true;
        }
        ui_flush();
        if ((now_ns() - start) >= window_ns) {
            return false;
        }
        svcSleepThread(POLL_SLEEP_NS);
    }
    return true;
}

/* Wait until the user presses + or B to exit cleanly. */
static void wait_exit_button(PadState *pad) {
    ui_flush();
    while (appletMainLoop()) {
        padUpdate(pad);
        if (padGetButtonsDown(pad) & (HidNpadButton_Plus | HidNpadButton_B)) {
            break;
        }
        ui_flush();
        svcSleepThread(POLL_SLEEP_NS);
    }
}

/* Compare two NRO paths ignoring an optional leading "sdmc:" prefix. */
static bool is_same_nro_path(const char *a, const char *b) {
    if (!a || !b) return false;
    if (strncmp(a, "sdmc:", 5) == 0) a += 5;
    if (strncmp(b, "sdmc:", 5) == 0) b += 5;
    return strcmp(a, b) == 0;
}

/* Chainload the real hbmenu NRO when the user exits via B or +. */
static bool chainload_real_hbmenu(const char *self_path, PadState *pad) {
    if (!envHasNextLoad()) {
        ui_clear();
        ui_printf("ERROR: envHasNextLoad() devolvio false.\n");
        ui_printf("No se puede abrir hbmenu real automaticamente.\n");
        ui_printf("Pulsa B o + para salir.\n");
        wait_exit_button(pad);
        return false;
    }

    struct stat st;
    const size_t num_candidates = sizeof(k_hbmenu_candidates) / sizeof(k_hbmenu_candidates[0]);
    for (size_t i = 0; i < num_candidates; i++) {
        const char *candidate = k_hbmenu_candidates[i];
        if (is_same_nro_path(candidate, self_path)) {
            continue;
        }
        if (stat(candidate, &st) == 0 && !S_ISDIR(st.st_mode)) {
            const Result rc = envSetNextLoad(candidate, candidate);
            if (R_SUCCEEDED(rc)) {
                return true;
            }
            ui_clear();
            ui_printf("ERROR: envSetNextLoad(%s) fallo (rc=0x%x).\n", candidate, rc);
            ui_printf("Pulsa B o + para salir.\n");
            wait_exit_button(pad);
            return false;
        }
    }

    ui_clear();
    ui_printf("ERROR: no se encontro hbmenu real en la SD.\n");
    ui_printf("Rutas buscadas:\n");
    for (size_t i = 0; i < num_candidates; i++) {
        ui_printf("  - %s\n", k_hbmenu_candidates[i]);
    }
    ui_printf("\nPulsa B o + para salir.\n");
    wait_exit_button(pad);
    return false;
}

/* Poll pad every ~16 ms (B/+ exits to real hbmenu) and go.flag on entry and every 5 s. */
static bool wait_for_go_flag(PadState *pad, const char *status_line) {
    struct stat st;
    if (stat(GO_FLAG_PATH, &st) == 0) {
        remove(GO_FLAG_PATH);
        return true;
    }

    ui_clear();
    if (status_line && status_line[0]) {
        ui_printf("%s\n\n", status_line);
    }
    ui_printf("ESPERANDO TANDA REMOTA... check cada 5 s. Pulsa B o + para abrir hbmenu\n");
    ui_flush();

    u64 last_check = now_ns();
    while (appletMainLoop()) {
        padUpdate(pad);
        if (padGetButtonsDown(pad) & (HidNpadButton_B | HidNpadButton_Plus)) {
            return false;
        }
        const u64 now = now_ns();
        if ((now - last_check) >= GO_POLL_INTERVAL_NS) {
            last_check = now;
            if (stat(GO_FLAG_PATH, &st) == 0) {
                remove(GO_FLAG_PATH);
                return true;
            }
        }
        ui_flush();
        svcSleepThread(POLL_SLEEP_NS);
    }
    return false;
}

static bool has_next_arg(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (argv[i] && strcmp(argv[i], "--next") == 0) {
            return true;
        }
    }
    return false;
}

int main(int argc, char **argv) {
    PrintConsole *con = consoleInit(NULL);
    g_has_console = (con != NULL && con->consoleInitialised);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    char self_path[MAX_PATH_LEN];
    if (argc > 0 && argv && argv[0] && argv[0][0] && strlen(argv[0]) < sizeof(self_path)) {
        snprintf(self_path, sizeof(self_path), "%s", argv[0]);
    } else {
        snprintf(self_path, sizeof(self_path), "%s", DEFAULT_SELF_PATH);
    }

    mkdir("/switch", 0777);
    mkdir(TANDA_DIR, 0777);

    bool need_wait = !has_next_arg(argc, argv);
    bool from_go_flag = false;
    char wait_msg[MAX_PATH_LEN + 128] = "";

    for (;;) {
        if (need_wait) {
            if (!wait_for_go_flag(&pad, wait_msg)) {
                if (appletMainLoop()) {
                    chainload_real_hbmenu(self_path, &pad);
                }
                break;
            }
            from_go_flag = true;
        }
        need_wait = true;

        const int count = load_lista(LISTA_PATH, g_entries, MAX_NROS);
        if (count <= 0) {
            const char *why = (count == -2) ? "ruta/args demasiado largos en lista.txt"
                            : (count == 0) ? "lista vacia (" LISTA_PATH ")"
                                           : "no se pudo abrir " LISTA_PATH;
            log_resumen(from_go_flag ? "w" : "a", "ERROR %s\n", why);
            snprintf(wait_msg, sizeof(wait_msg), "tanda_launcher: %s", why);
            continue;
        }

        int idx = 0;
        if (from_go_flag) {
            log_resumen("w", "INICIO total=%d self=%s\n", count, self_path);
        } else {
            const int prev = read_estado_index(ESTADO_PATH);
            if (prev >= 0 && prev < count) {
                const Result last_rc = envGetLastLoadResult();
                log_resumen("a", "DONE [%d/%d] %s last_rc=0x%x\n",
                            prev + 1, count, g_entries[prev].nro_path, last_rc);
                idx = prev + 1;
            } else {
                log_resumen("a", "WARN --next sin estado previo valido (prev=%d); inicio en 0\n", prev);
                idx = 0;
            }
            if (idx >= count) {
                write_estado(ESTADO_PATH, count, "", "COMPLETED");
                log_resumen("a", "TANDA_COMPLETADA total=%d\n", count);
                snprintf(wait_msg, sizeof(wait_msg), "TANDA_COMPLETADA (%d/%d).", count, count);
                continue;
            }
        }

        const TandaEntry *entry = &g_entries[idx];
        const char *nro_path = entry->nro_path;
        ui_clear();
        if (entry->extra_args[0]) {
            ui_printf("[%d/%d] %s %s\n", idx + 1, count, nro_path, entry->extra_args);
        } else {
            ui_printf("[%d/%d] %s\n", idx + 1, count, nro_path);
        }
        ui_printf("Lanzando en 2 s... Pulsa B o + para cancelar.\n");
        ui_flush();

        if (wait_cancel_window(&pad, CANCEL_WINDOW_NS)) {
            write_estado(ESTADO_PATH, idx, nro_path, "CANCELED");
            log_resumen("a", "CANCELED [%d/%d] %s\n", idx + 1, count, nro_path);
            ui_printf("\nCancelado por el usuario.\nPulsa + o B para abrir hbmenu.\n");
            wait_exit_button(&pad);
            if (appletMainLoop()) {
                chainload_real_hbmenu(self_path, &pad);
            }
            break;
        }

        if (!envHasNextLoad()) {
            write_estado(ESTADO_PATH, idx, nro_path, "ERROR_NO_NEXTLOAD");
            log_resumen("a", "ERROR [%d/%d] %s envHasNextLoad=false\n", idx + 1, count, nro_path);
            snprintf(wait_msg, sizeof(wait_msg), "ERROR: envHasNextLoad() devolvio false.");
            continue;
        }

        char next_args[MAX_PATH_LEN * 2 + MAX_ARGS_LEN + 64];
        const char *sep = entry->extra_args[0] ? " " : "";
        const int n = snprintf(next_args, sizeof(next_args),
                               "\"%s\" --tanda-return \"%s\"%s%s",
                               nro_path, self_path, sep, entry->extra_args);
        if (n < 0 || (size_t)n >= sizeof(next_args)) {
            write_estado(ESTADO_PATH, idx, nro_path, "ERROR_ARGS_TOO_LONG");
            log_resumen("a", "ERROR [%d/%d] %s argumentos demasiado largos\n", idx + 1, count, nro_path);
            snprintf(wait_msg, sizeof(wait_msg), "ERROR: argumentos demasiado largos para envSetNextLoad.");
            continue;
        }

        write_estado(ESTADO_PATH, idx, nro_path, "RUNNING");
        log_resumen("a", "LAUNCH [%d/%d] %s%s%s\n",
                    idx + 1, count, nro_path, sep, entry->extra_args);

        const Result rc = envSetNextLoad(nro_path, next_args);
        if (R_FAILED(rc)) {
            write_estado(ESTADO_PATH, idx, nro_path, "ERROR_SET_NEXTLOAD");
            log_resumen("a", "ERROR [%d/%d] %s envSetNextLoad rc=0x%x\n", idx + 1, count, nro_path, rc);
            snprintf(wait_msg, sizeof(wait_msg), "ERROR: envSetNextLoad fallo (rc=0x%x).", rc);
            continue;
        }

        if (g_has_console) {
            consoleExit(NULL);
        }
        return 0;
    }

    if (g_has_console) {
        consoleExit(NULL);
    }
    return 0;
}
