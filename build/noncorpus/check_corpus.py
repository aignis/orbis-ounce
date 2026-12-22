"""Validate frozen corpus membership by existence and exact SHA-256."""
import hashlib
import json
import sys
from pathlib import Path


def sha256_file(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main() -> int:
    manifest_path = Path(__file__).with_name("corpus.json")
    corpus = json.loads(manifest_path.read_text(encoding="utf-8"))
    objects = corpus["objects"]
    if len(objects) != 466:
        print(f"FAIL: expected 466 corpus members, got {len(objects)}", file=sys.stderr)
        return 1

    verified = 0
    for raw_path, expected_sha in objects.items():
        obj_path = Path(raw_path)
        if not obj_path.is_file():
            print(f"FAIL: missing corpus member {obj_path}", file=sys.stderr)
            return 1
        actual_sha = sha256_file(obj_path)
        if actual_sha != expected_sha:
            print(
                f"FAIL: sha256 mismatch for {obj_path}: expected {expected_sha}, got {actual_sha}",
                file=sys.stderr,
            )
            return 1
        verified += 1

    print(f"PASS: {verified}/{len(objects)} corpus members verified (existence and SHA-256)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
