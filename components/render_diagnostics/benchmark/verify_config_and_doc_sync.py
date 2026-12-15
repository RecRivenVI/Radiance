"""Compare default schema/ABI facts with the two authoritative architecture reference tables."""
from pathlib import Path
import argparse
import hashlib
import json
import re

from architecture_gate_support import ROOT, finish


def schema_defaults(root):
    path = root/'components/native_renderer/src/shader/world/ray_tracing/internal/default/configs.json'
    value = json.loads(path.read_text(encoding='utf8'))
    result = {}
    for attribute in value['attributes']:
        key = attribute['name'].rsplit('.', 1)[-1]
        selection = attribute['default_value']
        result[key] = selection.rsplit('.', 1)[-1] if selection.startswith('render_pipeline.') else selection
    return value, result


def abi_facts(root):
    text = (root/'components/native_renderer/src/common/render_abi.def').read_text(encoding='utf8')
    return {key: value.rstrip('uUlL') for key, value in re.findall(r'RENDER_ABI\((\w+(?:_BYTES|_VERSION)),\s*([^\)]+)\)', text)}


def abi_digest(root):
    text = (root/'components/native_renderer/src/common/render_abi.def').read_text(encoding='utf8')
    facts = re.findall(r'^RENDER_ABI\((\w+),\s*([^\)]+)\)', text, re.M)
    if len(facts) != len(dict(facts)):
        raise ValueError('Duplicate ABI fact')
    encoded = json.dumps(dict(facts), sort_keys=True, separators=(',', ':')).encode()
    return hashlib.sha256(encoded).hexdigest()


def table(text, label):
    match = re.search(r'<!-- '+re.escape(label)+r' -->\n(.*?)<!-- /'+re.escape(label)+r' -->', text, re.S)
    if not match:
        raise ValueError('Missing authoritative facts table: ' + label)
    rows = re.findall(r'^\|\s*`([^`]+)`\s*\|\s*`([^`]+)`\s*\|\s*$', match[1], re.M)
    if len(rows) != len(dict(rows)):
        raise ValueError('Duplicate fact in table: ' + label)
    return dict(rows)


def differences(actual, documented, label):
    return [f'{label} drift: {key}: source={actual.get(key)!r}, doc={documented.get(key)!r}'
            for key in sorted(actual.keys() | documented.keys()) if actual.get(key) != documented.get(key)]


def verify(root):
    config, defaults = schema_defaults(root)
    errors = []
    forbidden = {'passes', 'execution', 'execution_post'} & config.keys()
    if forbidden:
        errors.append('Built-in unused graph declarations are forbidden: ' + ', '.join(sorted(forbidden)))
    semantics = (root/'documents/design/architecture-rendering_semantics.md').read_text(encoding='utf8')
    native = (root/'documents/design/architecture-native_renderer.md').read_text(encoding='utf8')
    errors += differences(defaults, table(semantics, 'radiance-default-attributes'), 'default attributes')
    errors += differences(abi_facts(root), table(native, 'radiance-abi-facts'), 'render ABI bytes/version')
    digest = re.search(r'<!-- radiance-abi-sha256: ([0-9a-f]{64}) -->', native)
    if not digest or digest[1] != abi_digest(root):
        errors.append('Full render_abi.def fact digest differs from the Native architecture reference')
    source = (root/'components/native_renderer/src/core/world_pipeline/world_options.cpp').read_text(encoding='utf8')
    for key, fallback in re.findall(r'getAttr\("(\w+)",\s*"([^"]+)"\)', source):
        if key in defaults:
            selection = fallback.rsplit('.',1)[-1] if fallback.startswith('render_pipeline.') else fallback
            if selection != defaults[key]:
                errors.append(f'Native fallback differs from schema: {key}={selection}, schema={defaults[key]}')
    return errors


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    args = parser.parse_args()
    finish('config / ABI / authoritative document sync', verify(args.root))
