"""Keep variable pre-relocation objects with their sealed compile receipts."""
import hashlib
import json
import shutil
from pathlib import Path


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def freeze_unit(unit, evidence):
    evidence = Path(evidence)
    original = Path(unit['object'])
    receipt = Path(unit['receipt'])
    record = json.loads(receipt.read_text())
    digest = record['object']['sha256']
    assert sha(original) == digest, ('object no longer matches receipt', original)
    receipts = evidence / 'receipts'
    receipts.mkdir(exist_ok=True)
    sealed = receipts / (unit['name'] + '.receipt.json')
    shutil.copyfile(receipt, sealed)
    assert sha(sealed) == sha(receipt)
    selected = original
    if unit.get('variable_object', False):
        objects = evidence / 'objects'
        objects.mkdir(exist_ok=True)
        selected = objects / (digest + '.o')
        if not selected.exists():
            shutil.copyfile(original, selected)
        assert sha(selected) == digest, ('preserved object mismatch', selected)
    return dict(name=unit['name'], path=str(sealed), sha256=sha(sealed),
                object=str(selected), object_sha256=digest,
                build_object=str(original), preserved=selected != original)
