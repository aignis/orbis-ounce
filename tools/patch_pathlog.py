#!/usr/bin/env python3
"""Export a guest string logger and print the path sceFiosFHOpenSync is asked for."""

from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent / "runtime" / "bare"
ENTRY = ROOT / "pd3_entry.c"
SHIMS = ROOT / "libc_shims.c"


def main() -> int:
    e = ENTRY.read_text(encoding="utf-8")
    if "me1_puts" in e:
        print("pd3_entry: already exported")
    else:
        old = "static void puts_uart(const char *s) {"
        if old not in e:
            raise SystemExit("puts_uart anchor not found")
        e = e.replace(old, old, 1)
        # add the exported wrapper right before puthex
        anchor = "static void puthex(uint64_t v) {"
        if anchor not in e:
            raise SystemExit("puthex anchor not found")
        e = e.replace(anchor, "void me1_puts(const char *s) { puts_uart(s); }\n\n" + anchor, 1)
        ENTRY.write_text(e, encoding="utf-8")
        print("pd3_entry: me1_puts added")

    s = SHIMS.read_text(encoding="utf-8")
    if "me1_puts" in s:
        print("libc_shims: already patched")
    else:
        s = s.replace("void me1_log(const char *s, uint64_t v);",
                      "void me1_log(const char *s, uint64_t v);\nvoid me1_puts(const char *s);", 1)
        old = '        me1_log("[fios] open guest_ptr=", a[3]);'
        new = ('        me1_puts("[fios] open ");\n'
               '        if (a[3] && a[3] < GUEST_SIZE) me1_puts((const char *)(void *)(guest + a[3]));\n'
               '        me1_puts("\\n");')
        if old not in s:
            raise SystemExit("fios log anchor not found")
        s = s.replace(old, new, 1)
        SHIMS.write_text(s, encoding="utf-8")
        print("libc_shims: path logging added")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
