"""Resolve explicit public API/JNI consumers from production class-file method references.

The compiler supplies owner/descriptors, including method handles and interface dispatch. Test/probe
classes never enter the inventory. Implicit record accessors and compiler-generated members are not
source-declared public interfaces. Native declarations additionally require a C++ JNI definition.
"""
from pathlib import Path
import argparse
import json
import re

from architecture_gate_support import ROOT, finish, previous_manifest, source_code, verify_ratchet


class Reader:
    def __init__(self, data):
        self.data, self.at = data, 0

    def u(self, n):
        value = int.from_bytes(self.data[self.at:self.at+n], 'big')
        self.at += n
        return value

    def skip(self, n):
        self.at += n


def read_class(data):
    r = Reader(data)
    if r.u(4) != 0xcafebabe:
        raise ValueError('Not a class file')
    r.skip(4)
    pool = [None] * r.u(2)
    i = 1
    while i < len(pool):
        tag = r.u(1)
        if tag == 1:
            n = r.u(2)
            pool[i] = data[r.at:r.at+n].decode('utf8', errors='replace')
            r.skip(n)
        elif tag in (7, 8, 16, 19, 20):
            pool[i] = (tag, r.u(2))
        elif tag in (9, 10, 11, 12, 17, 18):
            pool[i] = (tag, r.u(2), r.u(2))
        elif tag in (3, 4):
            r.skip(4)
        elif tag in (5, 6):
            r.skip(8)
            i += 1
        elif tag == 15:
            pool[i] = (tag, r.u(1), r.u(2))
        else:
            raise ValueError(f'Unknown constant tag {tag}')
        i += 1
    def class_name(index):
        return pool[pool[index][1]] if index else None
    access, owner, parent = r.u(2), class_name(r.u(2)), class_name(r.u(2))
    bases = [class_name(r.u(2)) for _ in range(r.u(2))]
    if parent:
        bases.append(parent)
    def attributes():
        for _ in range(r.u(2)):
            r.skip(2)
            r.skip(r.u(4))
    def members():
        items = []
        for _ in range(r.u(2)):
            flags, name, desc = r.u(2), pool[r.u(2)], pool[r.u(2)]
            items.append((flags, name, desc))
            attributes()
        return items
    fields, methods = members(), members()
    refs, field_refs = set(), set()
    for p in pool:
        if isinstance(p, tuple) and p[0] in (9, 10, 11):
            _, name, desc = pool[p[2]]
            target = (class_name(p[1]), pool[name], pool[desc])
            (field_refs if p[0] == 9 else refs).add(target)
    return dict(owner=owner, access=access, bases=bases, methods=methods, fields=fields, refs=refs, field_refs=field_refs)


def production_classes(repo):
    result = {}
    sources = {}
    for source in repo.glob('versions/*/src/main/java/**/*.java'):
        relative = source.as_posix().split('/src/main/java/', 1)[1][:-5]
        sources[relative] = source
    # Registered SERVICE/bootstrap sources ship in the product, unlike test/probe source sets.
    for source in repo.glob('versions/*/src/bootstrap/java/**/*.java'):
        relative = source.as_posix().split('/src/bootstrap/java/', 1)[1][:-5]
        sources[relative] = source
    for source in repo.glob('components/*/src/main/java/**/*.java'):
        relative = source.as_posix().split('/src/main/java/', 1)[1][:-5]
        sources[relative] = source
    roots = [*repo.glob('versions/*/build/classes/java/main'),
             *repo.glob('versions/*/build/classes/java/bootstrap'),
             *repo.glob('components/*/build/classes/java/main')]
    for root in roots:
        for path in root.rglob('*.class'):
            value = read_class(path.read_bytes())
            source = sources.get(value['owner'].split('$', 1)[0])
            if source:
                value['source'] = source
                result[value['owner']] = value
    return result, sources


def explicit_methods(text, simple_name):
    text = source_code(text)
    names = set(re.findall(r'\bpublic\s+(?:(?:static|final|synchronized|native|abstract|default)\s+)*(?:[\w.$<>?,\[\]\s]+?\s+)?(\w+)\s*\(', text))
    if re.search(r'\bpublic\s+' + re.escape(simple_name) + r'\s*[{(]', text):
        names.add('<init>')
    return names


def scan(root, extra):
    classes, sources = production_classes(root)
    extra_classes, _ = production_classes(extra)
    if not classes or not extra_classes:
        raise ValueError('Compile both repositories main sources before the public API gate')
    all_classes = classes | extra_classes
    refs = set().union(*(c['refs'] for c in all_classes.values()))
    field_refs = set().union(*(c['field_refs'] for c in all_classes.values()))
    production_text = '\n'.join(source_code(p.read_text(encoding='utf8')) for p in {
        c['source'] for c in all_classes.values()
    })
    def derives(child, ancestor):
        pending, visited = [child], set()
        while pending:
            current = pending.pop()
            if current == ancestor:
                return True
            if current in visited:
                continue
            visited.add(current)
            pending.extend(all_classes.get(current, {}).get('bases', []))
        return False
    def consumers(owner, name, desc):
        if (owner, name, desc) in refs:
            return True
        pending = list(all_classes.get(owner, {}).get('bases', []))
        visited = set()
        while pending:
            base = pending.pop()
            if base in visited:
                continue
            visited.add(base)
            if (base, name, desc) in refs:
                return True
            pending.extend(all_classes.get(base, {}).get('bases', []))
        for ref_owner, ref_name, ref_desc in refs:
            if (ref_name, ref_desc) == (name, desc) and derives(ref_owner, owner):
                return True
        return False
    dead, native = {}, {}
    for owner, cls in all_classes.items():
        simple = owner.rsplit('$',1)[-1].rsplit('/',1)[-1]
        text = cls['source'].read_text(encoding='utf8')
        public_api = bool(cls['access'] & 1) and ('/api/' in owner or '/render_api/' in owner or owner.startswith('com/radiance/render/contract/'))
        explicit = explicit_methods(text, simple)
        if public_api:
            for flags, name, desc in cls['fields']:
                if not flags & 1 or flags & (0x1000 | 0x4000):
                    continue
                # javac inlines primitive/String constants; retain their qualified source use.
                qualified = re.search(r'\b'+re.escape(simple)+r'\s*\.\s*'+re.escape(name)+r'\b', production_text)
                if (owner, name, desc) not in field_refs and not qualified:
                    dead[f'{owner}#{name}:{desc}'] = 1
        for flags, name, desc in cls['methods']:
            if flags & 0x100:
                native[owner, name, desc] = consumers(owner, name, desc)
            if flags & 0x1000 or not flags & 1:
                continue
            # Include default/canonical constructors so an unused public record/class cannot
            # escape simply because javac supplied its constructor and value accessors.
            declared_api = public_api and (name == '<init>' or name in explicit or cls['access'] & 0x200)
            if (declared_api or flags & 0x100) and not consumers(owner, name, desc):
                dead[f'{owner}#{name}{desc}'] = 1
    symbols = set()
    for p in (root/'components/native_renderer/src').rglob('*.cpp'):
        symbols.update(re.findall(r'\bJava_\w+', source_code(p.read_text(encoding='utf8'))))
    def jni_name(owner, name):
        def encode(value):
            return value.replace('_','_1').replace('/','_').replace('$','_00024')
        return 'Java_' + encode(owner) + '_' + encode(name)
    declared = {jni_name(owner, name) for owner, name, _ in native}
    for symbol in symbols:
        stem = symbol.split('__',1)[0]
        if stem not in declared:
            dead['orphan-jni:' + symbol] = 1
    for owner, name, desc in native:
        stem = jni_name(owner, name)
        if not any(s == stem or s.startswith(stem+'__') for s in symbols):
            dead['missing-jni:' + stem] = 1
    return dead


def diagnostic_errors(root, dead):
    path = root/'components/render_diagnostics/benchmark/diagnostic_only_api.json'
    entries = json.loads(path.read_text(encoding='utf8'))
    errors = []
    previous = previous_manifest(root, path.relative_to(root).as_posix(), entries)
    if previous is not None:
        for key in entries.keys() - previous.keys():
            errors.append('diagnostic-only list may only shrink: ' + key)
    main, _ = production_classes(root)
    extra_main, _ = production_classes(root.parent/'Radiance-Extra')
    main |= extra_main
    for key, entry in entries.items():
        if key not in dead:
            errors.append('stale diagnostic-only entry must be removed: ' + key)
        observer_lifecycle = (entry.get('observer_lifecycle') is True and key in {
            'com/radiance/api/audit/RenderAuditBridge#register(Lcom/radiance/api/audit/RenderAuditSink;)V',
            'com/radiance/api/audit/RenderAuditBridge#unregister(Lcom/radiance/api/audit/RenderAuditSink;)V',
        })
        if not entry.get('read_only_reason') or not entry.get('consumers') or (key.endswith(')V') and not observer_lifecycle):
            errors.append('diagnostic-only entry needs read-only semantics and real observation consumers: ' + key)
        method = key.split('#', 1)[1].split('(', 1)[0]
        owner, signature = key.split('#', 1)
        descriptor = signature[len(method):]
        for consumer in entry.get('consumers', []):
            source = (root / consumer).resolve()
            if not any(source.is_relative_to(repo.resolve()) for repo in (root, root.parent/'Radiance-Extra')):
                errors.append('diagnostic consumer escaped the paired workspaces: ' + consumer)
                continue
            if not re.search(r'/src/(?:probe|test|bootstrapTest)/', '/' + consumer):
                errors.append('diagnostic consumer is not a probe/contract test: ' + consumer)
            if not source.is_file() or not re.search(r'\b'+re.escape(method)+r'\s*\(', source_code(source.read_text(encoding='utf8'))):
                errors.append('diagnostic consumer removed or no longer calls entry: ' + consumer + ' -> ' + key)
                continue
            before, after = consumer.split('/src/', 1)
            role, java_path = after.split('/java/', 1)
            class_root = root/before/'build/classes/java'/role
            classes = [read_class(p.read_bytes()) for p in class_root.rglob('*.class')]
            source_owner = java_path.removesuffix('.java')
            refs = set().union(*(c['refs'] for c in classes if c['owner'].split('$',1)[0] == source_owner))
            observed = False
            for ref_owner, ref_name, ref_desc in refs:
                if (ref_name, ref_desc) != (method, descriptor):
                    continue
                pending, seen = [ref_owner], set()
                while pending:
                    current = pending.pop()
                    if current in seen:
                        continue
                    seen.add(current)
                    if current == owner:
                        observed = True
                        break
                    pending.extend(main.get(current, {}).get('bases', []))
            if not observed:
                errors.append('compile the declared diagnostic consumer; exact owner/descriptor reference missing: ' + consumer + ' -> ' + key)
    return errors, {key: value for key, value in dead.items() if key not in entries}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    parser.add_argument('--extra', type=Path)
    parser.add_argument('--inventory', type=Path)
    args = parser.parse_args()
    values = scan(args.root, args.extra or args.root.parent/'Radiance-Extra')
    if args.inventory:
        args.inventory.write_text(json.dumps(values, indent=2)+'\n', encoding='utf8')
        print(f'Public API/JNI inventory: {len(values)} unresolved entries')
    else:
        errors, products = diagnostic_errors(args.root, values)
        finish('public API/JNI production consumers', errors + verify_ratchet(args.root, 'public_api', products))
