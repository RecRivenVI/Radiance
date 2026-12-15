package com.radiance.audit;

import com.mojang.blaze3d.vertex.PoseStack;
import com.mojang.blaze3d.vertex.VertexConsumer;
import com.radiance.api.render.BlockEntityPublications;
import com.radiance.api.render.LocalGeometry;
import com.radiance.api.render.LocalSurface;
import java.util.Map;
import net.minecraft.client.Minecraft;
import net.minecraft.client.renderer.MultiBufferSource;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.blockentity.BlockEntityRenderer;
import net.minecraft.client.renderer.texture.OverlayTexture;
import net.minecraft.resources.ResourceLocation;
import net.minecraft.world.level.block.entity.BarrelBlockEntity;
import net.minecraft.world.level.block.entity.BlockEntityType;
import net.neoforged.api.distmarker.Dist;
import net.neoforged.bus.api.SubscribeEvent;
import net.neoforged.fml.common.EventBusSubscriber;
import net.neoforged.neoforge.client.event.EntityRenderersEvent;

/** Identical templates, one live clock and one rare pose pulse, in the same visible section. */
@EventBusSubscriber(modid = "radiance_probe", value = Dist.CLIENT)
public final class BlockPublicationProbe implements BlockEntityRenderer<BarrelBlockEntity> {
    private static final Object SHAPE = new Object();
    private static final int PERIOD = 43, LENGTH = 4, FRAMES = 215;
    private static int frame, controls, slow, calls, pulses, skipped, longest, currentGap;
    private static long start;
    private static boolean ready;

    @SubscribeEvent
    public static void register(EntityRenderersEvent.RegisterRenderers event) {
        String mode = System.getProperty("radiance.audit.worldMaterials134", "");
        if (ExperimentAccess.permitted()
                && (mode.equals("block-publication") || mode.equals("geometry-budget"))) {
            event.registerBlockEntityRenderer(
                    BlockEntityType.BARREL, context -> new BlockPublicationProbe());
        }
    }

    private static boolean pulsing() {
        return frame % PERIOD >= PERIOD - LENGTH;
    }

    @Override
    public void render(
            BarrelBlockEntity block,
            float partial,
            PoseStack pose,
            MultiBufferSource buffers,
            int light,
            int overlay) {
        if ("geometry-budget".equals(System.getProperty("radiance.audit.worldMaterials134"))) {
            if (block.getBlockPos().equals(new net.minecraft.core.BlockPos(4, 65, 4)))
                GeometryBudgetProbe.render(pose, buffers);
            return;
        }
        boolean clock = block.getBlockPos().getX() == 3;
        pose.pushPose();
        try {
            pose.translate(0, clock ? (frame % 32) / 32.0 : pulsing() ? 1.0 : 0.0, 0);
            var layer =
                    RenderType.entitySolid(
                            ResourceLocation.withDefaultNamespace("textures/block/gold_block.png"));
            if (!LocalGeometry.submit(
                    SHAPE,
                    pose.last(),
                    buffers.getBuffer(layer),
                    LocalSurface.NONE,
                    BlockPublicationProbe::quad))
                throw new IllegalStateException("Fixture did not use the declared rigid mesh");
            if (clock) controls++;
            else slow++;
        } finally {
            pose.popPose();
        }
    }

    static void quad(PoseStack.Pose pose, VertexConsumer out) {
        for (int i = 0; i < 4; i++) {
            int x = i == 1 || i == 2 ? 1 : 0, y = i >= 2 ? 1 : 0;
            out.addVertex(pose, x, y + 1, 1)
                    .setColor(-1)
                    .setUv(x, 1 - y)
                    .setOverlay(OverlayTexture.NO_OVERLAY)
                    .setLight(0xf000f0)
                    .setNormal(pose, 0, 0, 1);
        }
    }

    static boolean poll(Minecraft client, long now, Map<String, Object> result) {
        if (start == 0) {
            start = now;
            for (String command :
                    new String[] {
                        "gamerule doDaylightCycle false",
                        "time set noon",
                        "gamemode creative @a",
                        "fill 1 64 1 9 64 12 minecraft:smooth_stone",
                        "fill 1 65 1 9 70 12 minecraft:air",
                        "tp @a 4.5 65 11.5 180 2",
                        "setblock 4 65 4 minecraft:chest[facing=south]",
                        "setblock 3 65 4 minecraft:barrel",
                        "setblock 5 65 4 minecraft:barrel"
                    }) WorldMaterialsProbe.command(client, command);
            return false;
        }
        if (now - start > 45_000_000_000L)
            throw new IllegalStateException("Publication fixture timeout");
        if (!ready) {
            ready = controls == 1 && slow == 1;
        } else if (controls != 0) {
            if (controls != 1 || slow > 1)
                throw new IllegalStateException("Duplicate renderer calls");
            if (slow == 1) {
                calls++;
                if (pulsing()) pulses++;
                currentGap = 0;
            } else longest = Math.max(longest, ++currentGap);
            if (BlockEntityPublications.restCounters()[3] > 0) skipped++;
            if (frame == 96 || frame == 127)
                EntityTakeoverProbe.screenshot(client, "publication-" + frame + ".png");
            frame++;
        }
        controls = slow = 0;
        if (frame < FRAMES) return false;
        LocalGeometry.release(SHAPE);
        result.put("visibleFrames", frame);
        result.put("slowRendererCalls", calls);
        result.put("longestMissingRun", longest);
        result.put("pulseFrames", pulses);
        result.put("expectedPulseFrames", FRAMES / PERIOD * LENGTH);
        result.put("framesWithStaticReuse", skipped);
        if (calls != frame || pulses != FRAMES / PERIOD * LENGTH || skipped == 0)
            result.put("failure", "Live renderer skipped or static rest unavailable");
        return true;
    }
}
