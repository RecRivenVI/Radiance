"""Enforce the host synchronization boundaries shared by SDK rebuild and chunk submission."""
from pathlib import Path
import re
import sys


def code(text):
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', ' ', text, flags=re.S)


def body(text, signature):
    start = text.index('{', text.index(signature))
    depth = 1
    end = start + 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


def verify(root):
    allowed = {'src/core/render/render_framework.cpp', 'src/core/vulkan/device.cpp'}
    for path in (root / 'src').rglob('*.cpp'):
        source = code(path.read_text(encoding='utf8'))
        calls = list(re.finditer(r'\bvkDeviceWaitIdle\s*\(', source))
        if calls and (path.relative_to(root).as_posix() not in allowed or len(calls) != 1):
            raise AssertionError(f'{path}: raw vkDeviceWaitIdle bypasses the synchronized owner')
    framework = code((root / 'src/core/render/render_framework.cpp').read_text(encoding='utf8'))
    device = code((root / 'src/core/vulkan/device.cpp').read_text(encoding='utf8'))
    for source, signature in [(framework, 'VkResult Framework::waitDeviceIdle()'), (device, 'vk::Device::~Device()')]:
        idle = body(source, signature)
        assert idle.index('secondaryQueueMutex()') < idle.index('vkDeviceWaitIdle('), signature
    recreate = body(framework, 'VkResult Framework::recreate(')
    pause = recreate.index('scheduler->pauseWorker()')
    assert pause < recreate.index('waitDeviceIdle()') < recreate.index('swapchain_->reconstruct()')
    assert pause < recreate.index('pipeline_->recreate(')
    prepare = body(framework, 'VkResult Framework::warmupCurrentPipeline(')
    assert prepare.index('scheduler->pauseWorker()') < prepare.index('WorldPipeline::create(')
    world = code((root / 'src/core/render/world.cpp').read_text(encoding='utf8'))
    release = body(world, 'void World::releaseScene()')
    assert release.index('scheduler->pauseWorker()') < release.index('waitDeviceIdle()') < release.index('chunks_->releaseScene()')
    as_source = code((root / 'src/core/vulkan/as.cpp').read_text(encoding='utf8'))
    compact = body(as_source, 'vk::BLASCompactionQueries::read(')
    assert re.search(r'VK_QUERY_RESULT_64_BIT\s*\|\s*VK_QUERY_RESULT_WAIT_BIT', compact)
    replay = (root / 'src/core/diagnostics/scene_replay.cpp').read_text(encoding='utf8')
    compact = replay[:replay.index('"Replay compaction size query failed"')].rsplit('vkGetQueryPoolResults', 1)[1]
    assert re.search(r'VK_QUERY_RESULT_64_BIT\s*\|\s*VK_QUERY_RESULT_WAIT_BIT', compact)


if __name__ == '__main__':
    verify(Path(sys.argv[1]))
    print('Synchronized device-idle ownership, full rebuild quiescence and compaction query waits passed')
