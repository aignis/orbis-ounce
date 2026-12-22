#!/usr/bin/env python3
"""Migrate the sealed dispatch counter, preserving every dispatch-table entry.

The disabled sampler performs no counter writes. Enabled samples count per OS
thread; native TLS initialization/teardown prevents reuse across thread lives.
Accept the original table, the former atomic patch and current generated output.
"""
import sys
s = sys.stdin.read()
old = """    recomp_lookup_calls++;
    if (recomp_sample_enabled && (recomp_lookup_calls & 0xFFFFul) == 0)
        recomp_note_target(rip, recomp_lookup_calls);"""
atomic = """    unsigned long calls = __atomic_add_fetch(&recomp_lookup_calls, 1, __ATOMIC_RELAXED);
    if (__atomic_load_n(&recomp_sample_enabled, __ATOMIC_RELAXED) && (calls & 0xFFFFul) == 0)
        recomp_note_target(rip, calls);"""
new = """    if (__atomic_load_n(&recomp_sample_enabled, __ATOMIC_RELAXED)) {
        unsigned long calls = ++recomp_lookup_calls;
        if ((calls & 0xFFFFul) == 0) recomp_note_target(rip, calls);
    }"""
if s.count(old) == 1:
    s = s.replace(old, new)
elif s.count(atomic) == 1:
    s = s.replace(atomic, new)
elif s.count(new) != 1:
    raise SystemExit("unrecognized dispatch counter; refusing to change sealed table")
if "_Thread_local unsigned long recomp_lookup_calls;" not in s:
    if s.count("unsigned long recomp_lookup_calls;") != 1:
        raise SystemExit("unrecognized dispatch counter declaration")
    s = s.replace("unsigned long recomp_lookup_calls;", "_Thread_local unsigned long recomp_lookup_calls;")
sys.stdout.write(s)
