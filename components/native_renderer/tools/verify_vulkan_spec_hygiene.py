"""Reject Phase 0 Vulkan defects outright and ratchet existing Phase 1 synchronization debt."""
from collections import Counter
from pathlib import Path
import argparse
import json
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'render_diagnostics/benchmark'))
from architecture_gate_support import ROOT, finish, source_code, verify_ratchet


def acquired_swapchain_errors(root):
    path = root/'components/native_renderer/src/core/render/render_framework.cpp'
    if not path.is_file():
        return []
    from verify_queue_quiescence import body
    text = source_code(path.read_text(encoding='utf8'))
    present = body(text, 'void FrameworkContext::recordPresentCopy(')
    acquire = 'swapchainImage->noteAccess(vk::acquiredSwapchainAccess(swapchainImage->imageLayout()))'
    if acquire not in present or present.index(acquire) > present.index('vk::imageBarrierFrom(swapchainImage'):
        return ['Swapchain layout transition must inherit its acquire semaphore wait stage']
    if 'const VkPipelineStageFlags acquireStage = vk::swapchainTransferWaitStage' not in text:
        return ['Swapchain acquire wait stage must use the shared transfer dependency']
    return []


def external_compute_errors(root):
    path = root/'components/native_renderer/src/core/render/modules/world/dlss/dlss_wrapper.cpp'
    if not path.is_file():
        return []
    from verify_queue_quiescence import body
    code = body(source_code(path.read_text(encoding='utf8')), 'NVSDK_NGX_Result DlssRR::denoise(')
    call = code.find('sl.slEvaluateFeature(')
    ownership = code.find('image.noteAccess(vk::externalComputeAccess(image.imageLayout()))')
    completed = code.find('if (!mcvr::streamlineEvaluationCompleted(evaluateResult))')
    if not 0 <= call < ownership < completed:
        return ['External reconstruction evaluation must publish restored image accesses before success/fallback']
    return []


def scan(root, switch_names):
    errors, debt, switches = [], Counter(), set()
    native = root/'components/native_renderer'
    for path in (native/'src').rglob('*'):
        if path.suffix not in ('.cpp', '.hpp', '.h', '.glsl', '.rgen', '.rchit', '.rahit', '.rmiss', '.rint', '.vert', '.frag', '.comp'):
            continue
        raw = path.read_text(encoding='utf8')
        code = source_code(raw)
        name = path.relative_to(root).as_posix()
        if 'USE_AMD' in code:
            errors.append(name + ': vendor conditional cannot hide offscreen layouts')
        if 'PRESENT_SRC_KHR' in code:
            if path.name != 'render_framework.cpp':
                errors.append(name + ': only the swapchain presentation boundary may use PRESENT_SRC_KHR')
            else:
                for line in raw.splitlines():
                    if 'PRESENT_SRC_KHR' in line and 'swapchainImage->imageLayout()' not in line and '.newLayout' not in line:
                        errors.append(name + ': unrecognized presentation layout ownership')
                from verify_queue_quiescence import body
                present = body(code, 'void FrameworkContext::recordPresentCopy(')
                if code.count('PRESENT_SRC_KHR') != present.count('PRESENT_SRC_KHR'):
                    errors.append(name + ': presentation layout escaped recordPresentCopy')
                for barrier in re.findall(r'\{[^{}]*\.newLayout\s*=\s*VK_IMAGE_LAYOUT_PRESENT_SRC_KHR[^{}]*\}', present):
                    if not re.search(r'\.image\s*=\s*swapchainImage\b', barrier):
                        errors.append(name + ': presentation barrier must target the acquired swapchain image')
        for token in re.findall(r'VK_PIPELINE_STAGE(?:_2)?_ALL_COMMANDS_BIT', code):
            debt[name + ':' + token] += 1
        for match in re.finditer(r'(?:getenv|env|requested)\s*\(\s*"(RADIANCE_\w+)"', raw):
            switches.add(match[1])
        if re.search(r'uploadedBytes\s*=\s*directoryRows\s*\*|copiedBytes\s*=.*-\s*uploadedBytes', code):
            errors.append(name + ': estimated dirty rows cannot claim actual upload/copy traffic')
    for name in sorted(switches - switch_names):
        errors.append('unregistered RADIANCE switch: ' + name)
    fg = (native/'src/core/render/modules/world/dlss/dlss_frame_generation.cpp').read_text(encoding='utf8')
    header = (native/'src/core/render/modules/world/dlss/dlss_frame_generation.hpp').read_text(encoding='utf8')
    for name in ('depth_', 'uiAlpha_'):
        if not re.search(r'std::vector<std::shared_ptr<vk::DeviceLocalImage>>[^;]*\b'+name+r'\b', header):
            errors.append('FG until-present input must be a per-slot image vector: ' + name)
        if not re.search(re.escape(name)+r'\.resize\(f.mainFrameSlotCount\(\)\)', fg) or not re.search(re.escape(name)+r'\[i\]\s*=\s*vk::DeviceLocalImage::create', fg):
            errors.append('FG must allocate a distinct image for every recording slot: ' + name)
        if not re.search(re.escape(name)+r'\.at\(frame.frameIndex\)', fg):
            errors.append('FG tagging must select the current recording slot: ' + name)
    publication = source_code((native/'src/core/render/medium_contact_publication.hpp').read_text(encoding='utf8'))
    prepare_path = native/'src/core/render/modules/world/ray_tracing/submodules/world_prepare.cpp'
    prepare = source_code(prepare_path.read_text(encoding='utf8')) if prepare_path.exists() else ''
    publication_contract = (
        r'uploadedBytes\s*=\s*transfer\.uploadedBytes',
        r'copiedBytes\s*=\s*transfer\.copiedBytes',
        r'transfer\.uploadedBytes\s*!=\s*planned',
        r'transportBytes\s*=\s*uploadedBytes\s*\+\s*copiedBytes',
    )
    submitted_contract = (
        r'vk::stagedCopies\(ranges,\s*sizeof\(mcvr::medium::Filter\)\)',
        r'submitted\s*=\s*vk::recordStagedCopies\(\*buffer,\s*worldCommandBuffer->vkCommandBuffer\(\),\s*copies\)',
        r'DirectoryTransfer\s*\{buffer,\s*submitted,\s*0\}',
    )
    copies_path = native/'src/core/vulkan/staged_copies.hpp'
    copies = source_code(copies_path.read_text(encoding='utf8')) if copies_path.exists() else ''
    buffer = source_code((native/'src/core/vulkan/buffer.cpp').read_text(encoding='utf8'))
    from verify_queue_quiescence import body
    recorder = body(copies, 'uint64_t recordStagedCopies(')
    rebase = body(copies, 'inline StagedCopies rebasedStagedCopies(')
    batch = body(buffer, 'uint64_t vk::DeviceLocalBuffer::uploadToBuffer(')
    recorder_contract = (
        r'submitted\s*=\s*buffer\.uploadToBuffer\(command,\s*copies\)',
        r'buffer\.releaseStaging\(\)',
        r'return\s+submitted',
    )
    batch_contract = (
        r'const auto batch\s*=\s*rebasedStagedCopies\(copies,\s*stagingLease_->offset\(\),\s*stagingLease_->size\(\),\s*size_\)',
        r'vkCmdCopyBuffer\(commands,\s*stagingBuffer_,\s*buffer_,\s*static_cast<uint32_t>\(batch\.regions\.size\(\)\),\s*batch\.regions\.data\(\)\)',
        r'return\s+batch\.bytes',
    )
    if (any(not re.search(pattern, publication) for pattern in publication_contract)
            or any(not re.search(pattern, prepare) for pattern in submitted_contract)
            or any(not re.search(pattern, recorder) for pattern in recorder_contract)
            or any(not re.search(pattern, batch) for pattern in batch_contract)
            or not re.search(r'result\.bytes\s*\+=\s*copy\.size', rebase)
            or not re.search(r'result\.regions\.push_back\(copy\)', rebase)
            or not 0 <= recorder.find('buffer.uploadToBuffer') < recorder.find('buffer.releaseStaging')
            or batch.count('stagingLease_->record(commands)') != 1
            or batch.count('vkCmdCopyBuffer(') != 1
            or not 0 <= batch.find('rebasedStagedCopies(') < batch.find('stagingLease_->record(commands)') < batch.find('vkCmdCopyBuffer(')):
        errors.append('Directory telemetry must equal real submitted VkBufferCopy descriptors; retain staging through the last copy')
    arena = source_code((native/'src/core/vulkan/buffer_arena.hpp').read_text(encoding='utf8'))
    chunks = source_code((native/'src/core/render/chunks.cpp').read_text(encoding='utf8'))
    if 'using Slice = BufferSlice<Storage>' not in arena or 'buffer.size' not in chunks or 'owned.contains(tracked.buffer)' not in chunks:
        errors.append('Arena audits must measure real slice ranges and compare allocation ownership')
    if not re.search(r'readMappedBuffer\(dest,.*?stagingLease_->size\(\).*?,\s*size,\s*offset\)', buffer, re.S):
        errors.append('Staging download must honor its supplied offset')
    return errors + acquired_swapchain_errors(root) + external_compute_errors(root), debt, switches


def registry_errors(root, registry, switches):
    errors = []
    for name, entry in registry.items():
        if name not in switches:
            errors.append('stale runtime switch must be removed: ' + name)
        if entry.get('kind') not in ('runtime', 'diagnostic', 'benchmark', 'staged') or not entry.get('purpose') or not entry.get('owners'):
            errors.append('Runtime switch needs an explicit owner and purpose: ' + name)
        if entry.get('kind') == 'staged' and (entry.get('phase') not in (1, 2, 3, 4) or entry.get('default') != '0'):
            errors.append('Staged switch must remain disabled with a Phase 1-4 retirement: ' + name)
        for owner in entry.get('owners', []):
            path = root / owner
            if not path.is_file() or not re.search(r'(?:getenv|env|requested)\s*\(\s*"'+re.escape(name)+r'"', path.read_text(encoding='utf8')):
                errors.append('Runtime switch owner no longer reads the switch: ' + owner + ':' + name)
    return errors


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    parser.add_argument('--inventory', type=Path)
    args = parser.parse_args()
    path = args.root/'components/native_renderer/tools/runtime_switches.json'
    registry = json.loads(path.read_text(encoding='utf8')) if path.exists() else {}
    errors, debt, switches = scan(args.root, set(registry))
    if args.inventory:
        args.inventory.write_text(json.dumps(dict(errors=errors, debt=debt, switches=sorted(switches)), indent=2)+'\n', encoding='utf8')
        print(f'Vulkan debt inventory: {len(debt)} entries / {len(switches)} runtime switches')
    else:
        staged = {name: 1 for name, entry in registry.items() if entry.get('kind') == 'staged'}
        finish('Vulkan spec / slot isolation / honest telemetry', errors + registry_errors(args.root, registry, switches)
               + verify_ratchet(args.root, 'vulkan_spec', debt) + verify_ratchet(args.root, 'staged_switches', staged))
