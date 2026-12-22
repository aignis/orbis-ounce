/* FIOS directory guard shared by the NRO (nro_sh_call) and its host test.
 * PS4 FIOS rejects opening a directory as a file (sceFiosFHOpenSync on /app0/ or a folder, and size 0 for it);
 * bare/libc_shims gets that from its filelist (fl_is_dir) and, with runtime/host/host_libc_patch.sed,
 * fios_size_of/fios_open_path return -1 for directories before the semihosting fallback.  On FAT a plain
 * fopen(dir) is not guaranteed to fail the same way (and a trailing '/' path like /app0/ maps to the ME1
 * root folder), so the platform layer checks with stat first and reports the same error (-1 -> FIOS_E_BAD_PATH). */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/* 1 if path names a directory (trailing '/' or '\' ignored), else 0. */
int lift_path_is_dir(const char *path) {
    char p[1024];
    size_t n = path ? strlen(path) : 0;
    if (!n || n >= sizeof p) return 0;
    memcpy(p, path, n + 1);
    while (n > 1 && (p[n - 1] == '/' || p[n - 1] == 0x5c) && p[n - 2] != ':') p[--n] = 0;
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* fopen(path, "rb") that refuses directories: returns NULL and sets *is_dir. */
FILE *lift_fopen_rb_nodir(const char *path, int *is_dir) {
    if (is_dir) *is_dir = 0;
    if (lift_path_is_dir(path)) { if (is_dir) *is_dir = 1; return NULL; }
    return fopen(path, "rb");
}
