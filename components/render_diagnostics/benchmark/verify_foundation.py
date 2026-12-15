"""Run all seven Phase 0 architecture gates against the paired production workspaces."""
from pathlib import Path
import argparse
import os
import shutil
import subprocess
import sys

from architecture_gate_support import ROOT


def commands(root):
    native = root/'components/native_renderer'
    diagnostics = root/'components/render_diagnostics/benchmark'
    python = [sys.executable, '-B', '-X', 'utf8']
    for tool in ('verify_no_dead_public_api.py', 'verify_core_purity.py', 'verify_config_and_doc_sync.py'):
        yield python + [str(diagnostics/tool), '--root', str(root)]
    yield python + [str(native/'tools/verify_vulkan_spec_hygiene.py'), '--root', str(root)]
    for tool in ('verify_queue_quiescence.py', 'verify_persistent_buffer_ownership.py'):
        yield python + [str(native/'tools'/tool), str(native)]
    sdk = Path(os.environ.get('VULKAN_SDK', '.'))/'Bin'
    def compiler(name):
        path = sdk/(name+'.exe' if os.name == 'nt' else name)
        selected = path if path.is_file() else shutil.which(name)
        if not selected:
            raise RuntimeError('Full Vulkan SDK tool required: ' + name)
        return str(selected)
    yield python + [str(native/'tests/verify_hot_path_spirv.py'),
                    '--pack', str(native/'build/runtime/shaders/world/ray_tracing/default.zip'),
                    '--glslc', compiler('glslc'), '--spirv-val', compiler('spirv-val'),
                    '--baseline', str(native/'tests/hot_path_spirv_baseline.json'),
                    '--work-dir', str(native/'build/foundation-gates/spirv')]


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    args = parser.parse_args()
    root = args.root.resolve()
    for command in commands(root):
        print('Gate: ' + Path(command[4]).name, flush=True)
        subprocess.run(command, cwd=root, check=True)
    print('All seven foundation gates passed', flush=True)
