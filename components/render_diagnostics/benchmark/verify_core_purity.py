"""Track exact existing core contamination/internal Extra references, allowing decreases only."""
from collections import Counter
from pathlib import Path
import argparse
import json
import re

from architecture_gate_support import ROOT, finish, verify_ratchet


# Camel-case ecosystem names and separate snake-case tokens are meaningful;
# substrings in ordinary words such as "disable", "reusable" and "Responder" are not.
PROPRIETARY = re.compile(
    r'\b(?:\w*(?i:flywheel|levitite|aeronautics|veil|catnip|simulated)\w*|'
    r'\w*(?:Sable|Ponder|(?<![A-Za-z0-9])(?i:sable|ponder))\w*|'
    r'(?i:ComputedSurface|quadColourField))\b')
INTERNAL = re.compile(r'\bcom\.radiance\.(?!api\b|extra\b)[\w.$]+')


def without_comments(text):
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
                  lambda m: m[0] if m[0].startswith(('"', "'")) else ' ', text, flags=re.S)


def scan(root, extra):
    found = Counter()
    suffixes = {'.cpp', '.hpp', '.h', '.glsl', '.rgen', '.rchit', '.rahit', '.rmiss', '.rint', '.vert', '.frag', '.comp', '.geom', '.tesc', '.tese'}
    pure = root/'components/render_api/src/main/java'
    contracts = list(pure.rglob('*.java'))
    # Preserve the published package. An internal class placed beside it in a game
    # target must not silently acquire public status by looking like a contract.
    exported = {p.stem for p in contracts if p.parent == pure/'com/radiance/render/contract'}
    if (root/'components/render_api').is_dir():
        exported.add('RenderAbi')  # Generated from render_abi.def by the pure component.
    sources = [*contracts, *root.glob('versions/*/src/main/java/**/*.java'),
               *(p for p in (root/'components/native_renderer/src').rglob('*') if p.suffix in suffixes)]
    for path in sources:
        code = without_comments(path.read_text(encoding='utf8'))
        for match in PROPRIETARY.finditer(code):
            found[f'{path.relative_to(root).as_posix()}:{match[0]}'] += 1
    for path in extra.glob('versions/*/src/main/java/**/*.java'):
        for match in INTERNAL.finditer(without_comments(path.read_text(encoding='utf8'))):
            parts = match[0].split('.')
            if parts[:4] == ['com', 'radiance', 'render', 'contract'] and len(parts) > 4 and parts[4] in exported:
                continue
            found[f'Radiance-Extra/{path.relative_to(extra).as_posix()}:{match[0]}'] += 1
    return found


def native_sdk_errors(root):
    native = root/'components/native_renderer/src/core'
    paths = [*(native/'world_pipeline').rglob('*.cpp'), *(native/'world_pipeline').rglob('*.hpp'),
             *(native/'render/modules/world/nrd').rglob('*.cpp'), *(native/'render/modules/world/nrd').rglob('*.hpp'),
             *(native/'render/modules/world/dlss').glob('dlss_module.*'),
             *(native/'render/modules').glob('ui_module.*'), *(native/'render').glob('frame_execution.*')]
    errors = []
    for path in paths:
        text = without_comments(path.read_text(encoding='utf8'))
        if re.search(r'\bsl\s*::|\bStreamlineRuntime\b|#\s*include\s*[<"][^>"\n]*streamline', text):
            errors.append('Non-FG core must not depend on Streamline: ' + path.relative_to(root).as_posix())
    return errors


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    parser.add_argument('--extra', type=Path)
    parser.add_argument('--inventory', type=Path)
    args = parser.parse_args()
    values = scan(args.root, args.extra or args.root.parent/'Radiance-Extra')
    if args.inventory:
        args.inventory.write_text(json.dumps(values, indent=2)+'\n', encoding='utf8')
        print(f'Core/Extra boundary inventory: {len(values)} distinct existing references')
    else:
        finish('core purity / Extra internal references', verify_ratchet(args.root, 'core_purity', values) + native_sdk_errors(args.root))
