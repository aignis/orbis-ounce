#!/usr/bin/env python3
"""Generate GUIA-TANDA.txt, upload-manifest.json (via make_manifest) and user prompt from a batch JSON."""
import argparse
import json
import posixpath
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_manifest


DEFAULT_CONDITIONS = [
    "Mismo guardado de escena de referencia, sin tocar la camara.",
    "Dejar correr 100 s autonomos hasta la salida automatica.",
    "Si alguno se cuelga, anotar el punto (menu, video de carga o escena) y pasar al siguiente.",
]


def resolve_input_path(raw: str, base_dir: Path) -> Path:
    p = Path(raw)
    if p.is_absolute():
        return p
    cand = base_dir / p
    if cand.exists():
        return cand
    return Path.cwd() / p


def read_nro_ids(nro_path: Path, gate_path: Path | None = None) -> tuple[str, str]:
    build_id = ""
    sha256 = ""
    if gate_path is not None and gate_path.is_file():
        try:
            gate = json.loads(gate_path.read_text(encoding="utf-8"))
            build_id = str(gate.get("build_id") or "")
            sha256 = str(gate.get("sha256") or "")
        except (OSError, ValueError):
            pass
    if len(build_id) < 8:
        with nro_path.open("rb") as f:
            f.seek(0x40)
            build_id = f.read(16).hex()
    if len(sha256) < 64:
        sha256, _ = make_manifest.sha256_and_size(nro_path)
    return build_id, sha256


def normalize_remote_name(entry: dict, nro_path: Path) -> str:
    raw = entry.get("remote_name") or entry.get("remote") or entry.get("name") or nro_path.name
    if raw.startswith("/"):
        return posixpath.basename(raw)
    return raw


def format_guide(batch: dict, resolved_entries: list[dict]) -> str:
    title = batch.get("title") or "TANDA — Switch 2 (kaiHEN)"
    conditions = batch.get("conditions") or DEFAULT_CONDITIONS
    cond_count = sum(1 for e in resolved_entries if e.get("condition"))
    main_count = len(resolved_entries) - cond_count
    if cond_count:
        order_hdr = f"Orden recomendado ({main_count} NRO + {cond_count} condicional en /switch/):"
    else:
        order_hdr = f"Orden recomendado ({len(resolved_entries)} NRO en /switch/):"

    lines = [title, "=" * len(title), "Condiciones de prueba (#894):"]
    for c in conditions:
        lines.append(f"- {c}")
    lines.append("")
    lines.append(order_hdr)

    for idx, item in enumerate(resolved_entries, 1):
        bid8 = item["build_id"][:8]
        sha8 = item["sha256"][:8]
        what = item["what"]
        head = f"{idx}. {item['remote_name']} (build {bid8}, sha256 {sha8})"
        if what:
            head += f" — {what}"
        lines.append(head)
        if item["watch"]:
            lines.append(f"   Mirar: {item['watch']}")
        if item["note"]:
            lines.append(f"   Nota: {item['note']}")
        if item["condition"]:
            lines.append(f"   {item['condition']}")
    return "\n".join(lines) + "\n"


def format_user_request(batch: dict, resolved_entries: list[dict], guide_path: Path, manifest_path: Path) -> str:
    title = batch.get("title") or "Tanda de pruebas en Switch 2"
    lines = [
        f"Peticion de prueba ({title}):",
        f"Guia: {guide_path} | Manifiesto: {manifest_path}",
        "Orden en /switch/:",
    ]
    for idx, item in enumerate(resolved_entries, 1):
        extra = []
        if item["watch"]:
            extra.append(f"mirar: {item['watch']}")
        if item["condition"]:
            extra.append(item["condition"])
        suffix = f" ({'; '.join(extra)})" if extra else ""
        lines.append(f"{idx}. {item['remote_name']} [build {item['build_id'][:8]} / sha256 {item['sha256'][:8]}]{suffix}")
    return "\n".join(lines)


def generate_batch(
    batch_file: Path,
    out_dir: Path | None = None,
    guide_out: Path | None = None,
    manifest_out: Path | None = None,
) -> tuple[Path, Path, str]:
    batch_path = batch_file.resolve()
    batch = json.loads(batch_path.read_text(encoding="utf-8"))
    entries = batch.get("entries") or batch.get("files") or []
    if not entries:
        raise ValueError("batch file must contain a non-empty 'entries' list")

    target_dir = (out_dir or batch_path.parent).resolve()
    guide_path = (guide_out or (target_dir / "GUIA-TANDA.txt")).resolve()
    manifest_path = (manifest_out or (target_dir / "upload-manifest.json")).resolve()

    resolved_entries = []
    manifest_specs = []
    for entry in entries:
        nro_path = resolve_input_path(entry["path"], batch_path.parent)
        if not nro_path.is_file():
            raise FileNotFoundError(f"NRO not found: {nro_path}")
        gate_raw = entry.get("gate")
        gate_path = resolve_input_path(gate_raw, batch_path.parent) if gate_raw else None
        build_id, sha256 = read_nro_ids(nro_path, gate_path)
        remote_name = normalize_remote_name(entry, nro_path)
        resolved_entries.append({
            "nro_path": nro_path,
            "remote_name": remote_name,
            "build_id": build_id,
            "sha256": sha256,
            "what": str(entry.get("what") or entry.get("description") or "").strip(),
            "watch": str(entry.get("watch") or entry.get("check") or "").strip(),
            "condition": str(entry.get("condition") or "").strip(),
            "note": str(entry.get("note") or entry.get("notes") or "").strip(),
        })
        manifest_specs.append(f"{nro_path}={remote_name}")

    guide_text = format_guide(batch, resolved_entries)
    guide_path.parent.mkdir(parents=True, exist_ok=True)
    guide_path.write_text(guide_text, encoding="utf-8")

    if batch.get("include_guide_in_manifest", True):
        manifest_specs.append(f"{guide_path}={guide_path.name}")

    manifest = make_manifest.build_manifest(
        manifest_specs,
        base_dir=manifest_path.parent,
        archive_nro=batch.get("archive_nro") or None,
        require_off=bool(batch.get("require_off", False)),
    )
    make_manifest.write_manifest(manifest, manifest_path)

    prompt_text = format_user_request(batch, resolved_entries, guide_path, manifest_path)
    return guide_path, manifest_path, prompt_text


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Generate GUIA-TANDA.txt, upload-manifest.json and user request")
    ap.add_argument("batch_file", type=Path, help="Batch JSON specification")
    ap.add_argument("--out-dir", type=Path, default=None, help="Output directory (default: batch_file directory)")
    ap.add_argument("--guide", type=Path, default=None, help="Explicit GUIA-TANDA.txt output path")
    ap.add_argument("--manifest", type=Path, default=None, help="Explicit upload-manifest.json output path")
    args = ap.parse_args(argv)

    _, _, prompt_text = generate_batch(
        args.batch_file,
        out_dir=args.out_dir,
        guide_out=args.guide,
        manifest_out=args.manifest,
    )
    print(prompt_text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
