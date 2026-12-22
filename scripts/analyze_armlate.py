#!/usr/bin/env python3
"""Summarize armlate's durable HLE records without modifying the input files."""
import argparse
from collections import deque
from pathlib import Path
import re

ARENA = 0xE0000000
EVENT = re.compile(r'\b(HLE_RET|HLE)\s+(\S+)\s+(.*)')
FIELD = re.compile(r'\b(site|rdi|rsi|rdx|ret)=(0x[0-9a-fA-F]+|[0-9]+)')
HEX = re.compile(r'^\s*(0x[0-9a-fA-F]+)\s+(0x[0-9a-fA-F]+)(?:\s|$)')


def analyze(path, limit):
    recent = deque(maxlen=limit)
    pending = []
    last_line = None
    complete = True
    count = 0
    with path.open('rb') as source:
        for count, raw in enumerate(source, 1):
            complete = raw.endswith(b'\n')
            line = raw.decode('utf-8', errors='replace').rstrip('\r\n')
            last_line = (count, line)
            match = EVENT.search(line)
            if not match:
                continue
            kind, name, rest = match.groups()
            fields = {key: int(value, 0) for key, value in FIELD.findall(rest)}
            legacy = HEX.match(rest)
            if legacy:
                fields.setdefault('site', int(legacy.group(1), 16))
                fields.setdefault('rdi', int(legacy.group(2), 16))
            if kind == 'HLE':
                event = {'line': count, 'name': name, 'fields': fields, 'return': None}
                recent.append(event)
                pending.append(event)
            else:
                for idx in range(len(pending) - 1, -1, -1):
                    event = pending[idx]
                    if event['name'] == name and (event['fields'].get('site') is None or
                            fields.get('site') is None or event['fields']['site'] == fields['site']):
                        event['fields'].update({k: v for k, v in fields.items() if k != 'ret'})
                        event['return'] = fields.get('ret')
                        event['return_line'] = count
                        pending.pop(idx)
                        break
                else:
                    recent.append({'line': count, 'name': name, 'fields': fields,
                                   'return': fields.get('ret'), 'orphan': True})
    print(f'\n{path}: {count} lineas')
    if last_line:
        suffix = '' if complete else ' [linea sin salto final: posible corte parcial]'
        print(f'ULTIMA LINEA ESCRITA {last_line[0]}{suffix}: {last_line[1]}')
    else:
        print('Archivo vacio')
    print(f'Ultimas {limit} entradas HLE (emparejadas por nombre y site):')
    for event in recent:
        fields = event['fields']
        args = ' '.join(f'{key}=0x{fields[key]:x}' if key in fields else f'{key}=?'
                        for key in ('site', 'rdi', 'rsi', 'rdx'))
        result = '?' if event['return'] is None else f"0x{event['return']:x}"
        note = ' [retorno sin entrada]' if event.get('orphan') else (' [sin retorno registrado]' if event['return'] is None else '')
        print(f"  linea {event['line']} {event['name']} {args} ret={result}{note}")
    candidates = [event for event in pending if event['name'] == 'memcpy']
    if candidates:
        event = candidates[-1]
        fields = event['fields']
        print(f"Ultimo memcpy sin retorno registrado: linea {event['line']}; candidato, no prueba de causa.")
        if not all(key in fields for key in ('rdi', 'rsi', 'rdx')):
            print('  No hay argumentos completos para validar los rangos.')
        else:
            length = fields['rdx']
            for label, off in (('destino', fields['rdi']), ('origen', fields['rsi'])):
                valid = off < ARENA and length <= ARENA - off
                print(f'  {label}: [{off:#x}, {off + length:#x}) longitud={length:#x} '
                      f"{'VALIDO' if valid else 'FUERA DE ARENA'} (gok: offset < {ARENA:#x}, longitud <= {ARENA:#x} - offset)")
    else:
        print('No hay memcpy pendiente de retorno en los registros analizados; causa no determinada.')
    print('Nota: sin ID de hilo en los registros, el emparejamiento es orientativo si hay llamadas intercaladas.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('armed', type=Path, help='archivo .armed.txt de la SD')
    parser.add_argument('trace', type=Path, nargs='?', help='archivo .trace opcional, si existe')
    parser.add_argument('-n', '--count', type=int, default=30, help='numero de entradas HLE (por defecto: 30)')
    args = parser.parse_args()
    if args.count < 1:
        parser.error('--count debe ser positivo')
    analyze(args.armed, args.count)
    if args.trace:
        if args.trace.exists():
            analyze(args.trace, args.count)
        else:
            print(f'\n{args.trace}: no existe; armlate no usa anillo ni trace por defecto.')


if __name__ == '__main__':
    main()
