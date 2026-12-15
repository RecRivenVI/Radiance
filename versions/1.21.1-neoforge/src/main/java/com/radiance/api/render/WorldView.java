package com.radiance.api.render;

import static org.lwjgl.system.MemoryStack.stackPush;
import static org.lwjgl.system.MemoryUtil.memAddress;

import com.radiance.render.contract.RenderAbi;
import java.nio.ByteBuffer;
import org.joml.Matrix4f;
import org.lwjgl.system.MemoryStack;

/** Immutable world-view parameters. Matrices and atmosphere values are copied at construction. */
public final class WorldView {
    private final Matrix4f viewMatrix;
    private final Matrix4f effectedViewMatrix;
    private final Matrix4f projectionMatrix;
    private final Matrix4f glintMatrix;
    private final float gameTime;
    private final int overlayTextureID;
    private final boolean firstPerson;
    private final float fadeStart;
    private final float fadeEnd;
    private final float[] atmosphereColor;
    private final int environmentFlags;
    private final int skyType;
    private final float glintAlpha;
    private final int endSkyTextureID;
    private final int endPortalTextureID;
    private final int lightMapTextureID;

    public WorldView(
            Matrix4f viewMatrix,
            Matrix4f effectedViewMatrix,
            Matrix4f projectionMatrix,
            Matrix4f glintMatrix,
            float gameTime,
            int overlayTextureID,
            boolean firstPerson,
            float fadeStart,
            float fadeEnd,
            float[] atmosphereColor,
            int environmentFlags,
            int skyType,
            float glintAlpha,
            int endSkyTextureID,
            int endPortalTextureID,
            int lightMapTextureID) {
        if (atmosphereColor.length != 4)
            throw new IllegalArgumentException("Atmosphere requires RGBA");
        this.viewMatrix = new Matrix4f(viewMatrix);
        this.effectedViewMatrix = new Matrix4f(effectedViewMatrix);
        this.projectionMatrix = new Matrix4f(projectionMatrix);
        this.glintMatrix = new Matrix4f(glintMatrix);
        this.gameTime = gameTime;
        this.overlayTextureID = overlayTextureID;
        this.firstPerson = firstPerson;
        this.fadeStart = fadeStart;
        this.fadeEnd = fadeEnd;
        this.atmosphereColor = atmosphereColor.clone();
        this.environmentFlags = environmentFlags;
        this.skyType = skyType;
        this.glintAlpha = glintAlpha;
        this.endSkyTextureID = endSkyTextureID;
        this.endPortalTextureID = endPortalTextureID;
        this.lightMapTextureID = lightMapTextureID;
    }

    /** Current world rotation before camera effects. No pose exists before the first world draw. */
    public static Matrix4f cameraRotation(net.minecraft.client.renderer.GameRenderer renderer) {
        var pose =
                ((com.radiance.mixin_related.extensions.vulkan_render_integration.IGameRendererExt)
                                renderer)
                        .radiance$getRotationMatrix();
        return pose == null ? null : new Matrix4f(pose);
    }

    public static void origin(double x, double y, double z) {
        com.radiance.client.proxy.world.PlayerProxy.setCameraPos(x, y, z);
    }

    public void submit() {
        try (MemoryStack stack = stackPush()) {
            ByteBuffer packet = stack.calloc(RenderAbi.WORLD_UNIFORM_WIRE_BYTES);
            write(packet);
            com.radiance.client.proxy.vulkan.BufferProxy.updateWorldUniform(memAddress(packet));
        }
    }

    // WorldUBO wire prefix. Native owns inverse matrices, jitter, seeds, the camera
    // origin and the section grid; these fields start at zero in every packet.
    void write(ByteBuffer packet) {
        viewMatrix.get(0, packet);
        effectedViewMatrix.get(64, packet);
        projectionMatrix.get(128, packet);
        packet.putFloat(392, gameTime);
        glintMatrix.get(400, packet);
        packet.putInt(464, overlayTextureID);
        packet.putInt(468, firstPerson ? 1 : 0);
        packet.putFloat(472, fadeStart);
        packet.putFloat(476, fadeEnd);
        packet.putFloat(480, atmosphereColor[0]);
        packet.putFloat(484, atmosphereColor[1]);
        packet.putFloat(488, atmosphereColor[2]);
        packet.putFloat(492, atmosphereColor[3]);
        packet.putInt(496, environmentFlags);
        packet.putInt(500, skyType);
        packet.putFloat(504, glintAlpha);
        packet.putInt(576, endSkyTextureID);
        packet.putInt(580, endPortalTextureID);
        packet.putInt(584, lightMapTextureID);
        // No active camera overlay until the corresponding draw arrives.
        for (int i = 0; i < 4; i++) packet.putInt(592 + i * Integer.BYTES, -1);
    }
}
