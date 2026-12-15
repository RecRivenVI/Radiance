"""Pin the ownership prerequisites for decoupling buffer names from frame consumption."""
from pathlib import Path
import re
import sys

from verify_queue_quiescence import body, code


def verify_overlay_boundaries(root):
    source = root/'src/core'
    renderer = code((source/'middleware/com_radiance_client_proxy_vulkan_RendererProxy.cpp').read_text(encoding='utf8'))
    effects = code((source/'middleware/com_radiance_api_render_internal_ScreenEffectsNative.cpp').read_text(encoding='utf8'))
    for text, signature in ((renderer, 'Java_com_radiance_client_proxy_vulkan_RendererProxy_setGuiDrawRole('),
                            (effects, 'Java_com_radiance_api_render_internal_ScreenEffectsNative_submit('),
                            (effects, 'Java_com_radiance_api_render_internal_ScreenEffectsNative_generation(')):
        call = body(text, signature)
        assert 'BoundaryPolicy::producerOverlay' in call, signature + ': overlay recording must not await the previous worker'
        assert 'safeAcquireCurrentContext' not in call, signature + ': acquire the owned overlay slot'
    effects = code((source/'render/screen_effects.cpp').read_text(encoding='utf8'))
    assert 'buffers(context.get())' in effects
    assert 'appendOverlayPostUniform(ubo, context)' in effects and 'overlayPostUniformBuffer(context)' in effects


def verify(root):
    verify_overlay_boundaries(root)
    source = root / 'src/core'
    renderer = code((source / 'render/renderer.cpp').read_text(encoding='utf8'))
    checked = body(renderer, 'Renderer::buffers(')
    assert checked.index('FrameExecution::checkAccess(') < checked.index('bufferStore()')
    for signature, operation in [
        ('Renderer::allocatePersistentBufferName()', 'allocatePersistentBuffer()'),
        ('Renderer::releasePersistentBufferName(', 'releasePersistentBuffer(id)'),
    ]:
        method = body(renderer, signature)
        assert 'bufferStore()' in method and operation in method
        assert 'safeAcquireCurrentContext' not in method and 'wait' not in method
    proxy = code((source / 'middleware/com_radiance_client_proxy_vulkan_BufferProxy.cpp').read_text(encoding='utf8'))
    for name, method in [('allocatePersistentBuffer', 'allocatePersistentBufferName()'),
                         ('releasePersistentBuffer', 'releasePersistentBufferName(')]:
        call = body(proxy, 'Java_com_radiance_client_proxy_vulkan_BufferProxy_' + name + '(')
        assert method in call and 'BoundaryPolicy::frameHandoff' in call
        assert 'withBufferInputs' not in call
    buffers = code((source / 'render/buffers.cpp').read_text(encoding='utf8'))
    for signature in ('Buffers::allocatePersistentBuffer()', 'Buffers::releasePersistentBuffer(', 'Buffers::getBuffer('):
        assert 'std::lock_guard lock(mtx_)' in body(buffers, signature)
    assert 'nextPersistentId_++' in body(buffers, 'Buffers::allocatePersistentBuffer()')
    release = body(buffers, 'Buffers::releasePersistentBuffer(')
    assert release.index('frameResourceRetainer().retain(') < release.index('persistentBuffers_.erase(')
    framework = code((source / 'render/render_framework.cpp').read_text(encoding='utf8'))
    acquire = body(framework, 'VkResult Framework::acquireContext(')
    # Names may retire before the next overlay acquisition. Any draw using that
    # next frame must first open its own retention group, not the worker's group.
    assert acquire.index('frameResourceRetainer_->beginFrame(') < acquire.index('overlayCommandBuffer->begin(')
    assert 'SceneRecordingScope::active()' in body(renderer, 'Renderer::bufferStore()')
    assert re.search(r'std::shared_ptr<vk::DeviceLocalBuffer>\s+Buffers::getBuffer', buffers)
    allowed = {'render/buffers.cpp', 'middleware/com_radiance_client_proxy_vulkan_ShaderProxy.cpp',
               'middleware/com_radiance_client_proxy_vulkan_VertexArrayProxy.cpp'}
    for path in source.rglob('*.cpp'):
        if re.search(r'\bgetBuffer\s*\(', code(path.read_text(encoding='utf8'))):
            assert path.relative_to(source).as_posix() in allowed, f'Late buffer-name resolution changes frame ownership: {path}'


if __name__ == '__main__':
    verify(Path(sys.argv[1]))
    print('Persistent names are mutex-owned; draw packets resolve shared versions before asynchronous consumption')
