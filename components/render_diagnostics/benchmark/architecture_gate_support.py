"""Shared source inventory and bidirectional, monotonically decreasing architecture ratchets."""
from collections import Counter
from pathlib import Path
import json
import re
import subprocess


ROOT = Path(__file__).resolve().parents[3]


def source_code(text):
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
                  lambda m: ''.join('\n' if c == '\n' else ' ' for c in m[0]), text, flags=re.S)


def ratchet_errors(actual, entries, previous=None):
    """No unlisted violation, stale entry, invalid phase, or increase over the accepted ceiling."""
    errors = []
    for key in sorted(actual.keys() - entries.keys()):
        errors.append('unregistered violation: ' + key)
    for key in sorted(entries.keys() - actual.keys()):
        errors.append('stale ratchet entry must be removed: ' + key)
    for key in actual.keys() & entries.keys():
        item = entries[key]
        if item.get('phase') not in (1, 2, 3, 4) or not item.get('reason'):
            errors.append('ratchet needs a Phase 1-4 migration and reason: ' + key)
        if item.get('count') != actual[key]:
            errors.append('ratchet count differs from source: ' + key)
    if previous is not None:
        for key in entries:
            if key not in previous or entries[key]['count'] > previous[key]['count']:
                errors.append('ratchet increase is forbidden: ' + key)
            elif entries[key]['phase'] > previous[key]['phase']:
                errors.append('ratchet migration cannot be postponed: ' + key)
    return errors


def previous_manifest(root, relative, current):
    """Compare an edited worktree to HEAD; in CI compare committed HEAD to its parent."""
    old = subprocess.run(['git', '-C', str(root), 'show', 'HEAD:' + relative], capture_output=True)
    if old.returncode:
        return None  # Initial, explicitly reviewed Phase 0 inventory.
    previous = json.loads(old.stdout)
    if previous == current:
        parent = subprocess.run(['git', '-C', str(root), 'show', 'HEAD^:' + relative], capture_output=True)
        if parent.returncode == 0:
            previous = json.loads(parent.stdout)
    return previous


def verify_ratchet(root, section, actual):
    relative = 'components/render_diagnostics/benchmark/architecture_gate_ratchet.json'
    manifest = json.loads((root / relative).read_text(encoding='utf8'))
    entries = manifest[section]
    previous = previous_manifest(root, relative, manifest)
    previous = previous.get(section, {}) if previous is not None else None
    return ratchet_errors(Counter(actual), entries, previous)


def finish(name, errors):
    if errors:
        raise SystemExit(name + ': FAIL\n' + '\n'.join(errors))
    print(name + ': PASS')
