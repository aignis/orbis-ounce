#!/usr/bin/env python3
"""Insert the Fios HLE block into runtime/bare/libc_shims.c (one-shot editor).

Fios is file I/O: the bare-metal runtime cannot open host files, so claiming success with an
uninitialised handle made the game dereference garbage (FAR=0x63657865...). These stubs
report "no such file" so the engine takes its own missing-file path instead of crashing.

Usage: python tools/patch_fios.py
"""

from pathlib import Path

ANCHOR = "    /* --- direct memory (GPU / file buffers) ---"

BLOCK = '''    /* --- Fios (file I/O) ---------------------------------------------------------
     * The runtime is bare metal inside QEMU: it cannot open host files. Instead of claiming
     * success with an uninitialised handle (which made the game dereference garbage and die
     * with FAR=0x63657865...), report "no such file" and let the engine take its own
     * missing-file path. When a block device exists these grow into real reads. */
    if (str_eq(name, "sceFiosInitialize")) return 0;
    if (str_eq(name, "sceFiosIOFilterAdd") || str_eq(name, "sceFiosIOFilterPsarcDearchiver"))
        return 0;
    if (str_eq(name, "sceFiosDirectoryExistsSync") || str_eq(name, "sceFiosFileExistsSync")) {
        if (a[5] && gok(a[5], 4)) *(uint32_t *)(void *)(guest + a[5]) = 0;
        return 0;
    }
    if (str_eq(name, "sceFiosFHOpenSync") || str_eq(name, "sceFiosDHOpenSync") ||
        str_eq(name, "sceFiosDHOpen")) {
        if (a[5] && gok(a[5], 8)) *(uint64_t *)(void *)(guest + a[5]) = ~0ull;
        return 0x80420002ull;   /* SCE_FIOS_ERROR_NO_SUCH_FILE */
    }
    if (str_eq(name, "sceFiosFHReadSync") || str_eq(name, "sceFiosFHPreadSync") ||
        str_eq(name, "sceFiosDHReadSync")) {
        if (a[5] && gok(a[5], 8)) *(uint64_t *)(void *)(guest + a[5]) = 0;
        return 0x80420002ull;
    }
    if (str_eq(name, "sceFiosStatSync") || str_eq(name, "sceFiosFileGetSizeSync")) {
        if (a[5] && gok(a[5], 8)) *(uint64_t *)(void *)(guest + a[5]) = 0;
        return 0x80420002ull;
    }
    if (str_eq(name, "sceFiosFHCloseSync") || str_eq(name, "sceFiosDHCloseSync") ||
        str_eq(name, "sceFiosDeleteSync") || str_eq(name, "sceFiosRenameSync") ||
        str_eq(name, "sceFiosDirectoryCreateSync") || str_eq(name, "sceFiosArchiveMountSync") ||
        str_eq(name, "sceFiosArchiveUnmountSync") ||
        str_eq(name, "sceFiosArchiveGetMountBufferSizeSync"))
        return 0;
    if (str_eq(name, "sceFiosIsValidHandle")) return 0;
    if (str_eq(name, "sceFiosOpIsDone")) return 1;
    if (str_eq(name, "sceFiosOpWait") || str_eq(name, "sceFiosOpDelete")) return 0;
    if (str_eq(name, "sceFiosOpGetActualCount")) {
        if (a[5] && gok(a[5], 8)) *(uint64_t *)(void *)(guest + a[5]) = 0;
        return 0;
    }
    if (str_eq(name, "sceFiosFHSeek") || str_eq(name, "sceFiosFHWriteSync")) return 0;
    if (str_pref(name, "sceFios")) return 0x80420002ull;

'''


def main() -> int:
    path = Path(__file__).resolve().parent.parent / "runtime" / "bare" / "libc_shims.c"
    text = path.read_text(encoding="utf-8")
    if "sceFiosFHOpenSync" in text:
        print("already patched")
        return 0
    if ANCHOR not in text:
        raise SystemExit("anchor not found")
    text = text.replace(ANCHOR, BLOCK + ANCHOR, 1)
    path.write_text(text, encoding="utf-8")
    print(f"patched {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
