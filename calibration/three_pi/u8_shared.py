"""Shared U8 provenance helpers."""
import hashlib
from pathlib import Path


def expected_pairs(sizes, seeds):
    locked = {(5, seed) for seed in (101, 102, 103, 104, 105)}
    locked.update((n, seed) for n in (10, 20) for seed in (101, 102, 103))
    for n in sizes:
        for seed in seeds:
            if (n, seed) in locked:
                yield n, seed


def source_hashes(root):
    code = Path(root) / 'src'
    return {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in sorted(code.rglob('*')) if p.suffix in ('.cc', '.inc', '.h')}
