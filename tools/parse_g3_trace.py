#!/usr/bin/env python3
"""Read the G3 benchmark window and join events by their recorded IDs."""

import argparse
from bisect import bisect_left
from collections import Counter, defaultdict
import json
from pathlib import Path

from parse_pc_samples import WW_SYMBOL, load_symbols, parse_samples, resolve_pc

HEADER = "ns\ttid\tevent\ta\tb\tc\td\te"
FLIP_ARG_MASK = (1 << 48) - 1


def read_trace(lines):
    lines = iter(lines)
    if next(lines, "").rstrip() != HEADER:
        raise ValueError("cabecera G3 no valida")
    rows = []
    for line in lines:
        fields = line.rstrip().split("\t")
        if fields[0] == "# end":
            count, lost = map(int, fields[1:])
            if lost or count != len(rows) or not rows or next(lines, None) is not None:
                raise ValueError(f"captura incompleta (filas={len(rows)}, esperadas={count}, perdidas={lost})")
            return rows
        ns, tid, event, *args = fields
        if len(args) != 5:
            raise ValueError("fila G3 no valida")
        ns = int(ns)
        if rows and ns < rows[-1][0]:
            raise ValueError("timestamps G3 fuera de orden")
        rows.append((ns, int(tid), event, *map(int, args)))
    raise ValueError("falta cierre G3")


def analyze(rows):
    copies, tickets, generations, cp_begin, cp_end = {}, {}, {}, {}, {}
    pubs, flips, latest, waits = {}, {}, {}, {}
    pub_count = Counter()
    deliveries = defaultdict(list)
    ww = []
    gpu, accepted, completion = {}, set(), defaultdict(list)
    arms, signals = {}, defaultdict(list)

    for seq, (ns, tid, event, a, b, c, d, e) in enumerate(rows, 1):
        if event == "COPY_CLOSE":
            copies[seq] = ns
        elif event == "TICKET":
            tickets[a] = b
        elif event == "GEN" and tickets.get(a) == c:
            generations[a] = b
        elif event == "CP_BEGIN":
            cp_begin[a] = ns
        elif event == "CP_END":
            cp_end[a] = ns
        elif event == "PUB":
            pub_count[c] += 1
            latest[c] = pub_count[c]
            if a in pubs:
                raise ValueError(f"ID de publicacion duplicado: {a}")
            pubs[a] = (ns, b, c, d, latest[c])
        elif event == "FLIP":
            flips[a] = (ns, b, c)
        elif event == "GPU_SUBMIT":
            gpu[a, b] = (ns, c)
        elif event == "GPU_RETURN" and c:
            accepted.add((a, b))
        elif event == "GPU_DONE_THROUGH":
            observations = completion[a]
            if not observations or b > observations[-1][0]:
                observations.append((b, ns))
        elif event == "EOP_ARM":
            arms[seq] = (ns, a, b, c, d, e)
        elif event in ("EOP_IRQ", "EOP_WRITE") and a:
            signals[a].append((event, ns, b, c, d))
        elif event == "WW_WAIT":
            waits[tid, a, c, b] = (ns, latest.get(b, 0), d)
        elif event == "WW_DELIVER":
            deliveries[tid, a].append((b, c, d, e))
        elif event == "WW_RETURN":
            for pub, arg, port, dest in deliveries.pop((tid, a), []):
                if not (e and 0 <= dest - b < 32 * d):
                    continue
                wait = waits.pop((tid, a, b, port), None)
                if wait is None or wait[2] != c:
                    continue
                start_ns, n, _ = wait
                classification = "indeterminado"
                flip_arg = None
                if pub in pubs and pub in flips:
                    _, expected_arg, expected_port, _, ordinal = pubs[pub]
                    if (expected_port == port and expected_arg & FLIP_ARG_MASK == arg
                            and flips[pub][1:] == (expected_arg, port)):
                        flip_arg = expected_arg
                        classification = {0: "N", 1: "N-1"}.get(n - ordinal, "otro") if n else classification
                ww.append(dict(tid=tid, pub=pub, flipArg=flip_arg, arg_entregado_48=arg,
                               resultado=classification,
                               inicio_ns=start_ns, fin_ns=ns, espera_ns=ns - start_ns))
            # Retire waits that returned via timeout or a different event.
            for key in tuple(waits):
                if key[:3] == (tid, a, b):
                    del waits[key]

    def done_ns(scheduler, tick):
        observations = completion[scheduler]
        i = bisect_left(observations, (tick, 0))
        return observations[i][1] if i < len(observations) else None

    submissions = defaultdict(list)
    for (scheduler, tick), (submit_ns, ticket) in gpu.items():
        finished = done_ns(scheduler, tick)
        if (scheduler, tick) in accepted and finished is not None and finished >= submit_ns:
            submissions[ticket].append(dict(scheduler=scheduler, tick=tick,
                                            submit_ns=submit_ns, fin_observado_ns=finished))

    eops = defaultdict(list)
    for id_, (arm_ns, ticket, scheduler, tick, addr, value) in arms.items():
        if id_ in signals and (scheduler, tick) in accepted:
            eops[ticket].append(dict(id=id_, arm_ns=arm_ns, scheduler=scheduler, tick=tick,
                                     direccion=addr, dato_pm4=value, senales=signals[id_]))

    chains = []
    for pub, (pub_ns, arg, port, ticket, _) in pubs.items():
        copy_ns = copies.get(tickets.get(ticket))
        flip = flips.get(pub)
        if (copy_ns is None or ticket not in generations or ticket not in cp_begin
                or ticket not in cp_end or not submissions[ticket] or not flip or flip[1:] != (arg, port)):
            continue
        cp_ns, flip_ns = cp_begin[ticket], flip[0]
        if not (copy_ns <= cp_ns <= cp_end[ticket] and copy_ns <= pub_ns <= flip_ns):
            continue
        chains.append(dict(ticket=ticket, gen=generations[ticket], pub=pub, flipArg=arg,
                           copia_a_cp_ns=cp_ns - copy_ns, copia_a_flip_ns=flip_ns - copy_ns,
                           cp_fin_ns=cp_end[ticket], gpu=submissions[ticket], eop=eops[ticket]))
    return dict(perdidas=0, publicaciones=len(pubs), cadenas=chains, ww=ww,
                nota="\u00faltima escritura guest anterior a COPY_CLOSE indeterminada")


def tag_joint_waits(report, samples, elf):
    """Match measured main+t21 WW samples against actual equeue wait intervals."""
    anchor, addrs, funcs = load_symbols(elf)
    capture = parse_samples(samples)
    if capture["version"] != 3:
        raise ValueError("se requieren muestras PC v3 para WW")
    slide = capture["anchor_addr"] - anchor
    slots = defaultdict(set)
    for ns, pc, slot, *_ in capture["records"]:
        if slot in (-1, 21) and resolve_pc(pc - slide if pc >= slide else pc, addrs, funcs) == WW_SYMBOL:
            slots[ns].add(slot)
    ticks = sorted(ns for ns, waiting in slots.items() if waiting == {-1, 21})
    for wait in report["ww"]:
        wait["muestras_ww"] = (bisect_left(ticks, wait["fin_ns"])
                               - bisect_left(ticks, wait["inicio_ns"]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--pc-samples", type=Path)
    parser.add_argument("--elf", type=Path)
    args = parser.parse_args()
    if bool(args.pc_samples) != bool(args.elf):
        parser.error("--pc-samples y --elf se requieren juntos")
    try:
        with args.trace.open(encoding="utf-8") as file:
            report = analyze(read_trace(file))
        if args.pc_samples:
            tag_joint_waits(report, args.pc_samples, args.elf)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return 0 if report["cadenas"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
