package com.radiance.audit;

import com.radiance.api.render.ScreenEffects;
import com.radiance.client.render.AfterWorldRender;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.Minecraft;
import net.minecraft.client.Screenshot;
import net.minecraft.client.renderer.GameRenderer;
import net.minecraft.resources.ResourceLocation;
import net.minecraft.world.InteractionHand;
import net.minecraft.world.entity.EntityType;
import net.minecraft.world.item.Items;
import net.minecraft.world.level.GameType;
import net.neoforged.neoforge.client.event.RenderBlockScreenEffectEvent;
import net.neoforged.neoforge.client.event.RenderLevelStageEvent;
import net.neoforged.neoforge.common.NeoForge;

/** Exercises vanilla camera producers and an external program on the world composition path. */
final class VanillaScreenFixture {
    private static final EntityType<?>[] CAMERAS = {
        EntityType.CREEPER, EntityType.SPIDER, EntityType.ENDERMAN
    };
    private static int phase;
    private static long since;
    private static double screenEffectScale;
    private static CompletableFuture<Void> reload;
    private static ScreenEffects.SpirvProgram custom;
    private static ScreenEffects.Plan plan;
    private static int submissions;
    private static boolean cancelBlock;
    private static int cancelledBlockEvents;
    private static boolean fireStarted;
    private static boolean extended;

    private VanillaScreenFixture() {}

    static void start(Minecraft mc, long now) {
        DrawingCensus.INSTANCE.window("R5-entity-post-block");
        DrawingCensusProbe.command(mc, "gamemode creative @a");
        String program = System.getProperty("radiance.audit.worldScreenSpirv");
        extended = program != null;
        if (extended) {
            DrawingCensusProbe.command(mc, "weather clear 1000");
            try {
                custom =
                        new ScreenEffects.SpirvProgram(
                                "probe:world_invert", Files.readAllBytes(Path.of(program)), 1);
            } catch (java.io.IOException failure) {
                throw new IllegalStateException(
                        "Cannot read the world screen fixture program", failure);
            }
            NeoForge.EVENT_BUS.addListener(VanillaScreenFixture::render);
            NeoForge.EVENT_BUS.addListener(VanillaScreenFixture::cancelBlock);
        }
        phase = 0;
        camera(mc, phase);
        since = now;
    }

    private static void camera(Minecraft mc, int index) {
        var entity = java.util.Objects.requireNonNull(CAMERAS[index].create(mc.level));
        entity.moveTo(
                mc.player.getX(),
                mc.player.getY(),
                mc.player.getZ(),
                mc.player.getYRot(),
                mc.player.getXRot());
        mc.setCameraEntity(entity);
    }

    static boolean poll(Minecraft mc, long now) {
        if (now - since < 2_000_000_000L) return false;
        if (phase == 14 && (!reload.isDone() || mc.getOverlay() != null)) return false;
        if (phase == 6 && !fireStarted) {
            if (Math.abs(mc.player.getX()) > 1
                    || Math.abs(mc.player.getZ() - 6) > 1
                    || mc.player.isInWaterOrRain()) {
                return false;
            }
            fireStarted = true;
            since = now;
            var server = mc.getSingleplayerServer();
            server.execute(
                    () -> {
                        var player = server.getPlayerList().getPlayers().getFirst();
                        player.setGameMode(GameType.SURVIVAL);
                        player.setRemainingFireTicks(140);
                    });
            return false;
        }
        since = now;
        if (phase == 5 && cancelBlock) {
            if (cancelledBlockEvents == 0 || consumed("camera.block", "R223-block-cancelled") != 0)
                throw new IllegalStateException("NeoForge block overlay cancellation was ignored");
            EntityTakeoverProbe.screenshot(mc, "r223-block-cancelled.png");
            cancelBlock = false;
            DrawingCensus.INSTANCE.window("R223-camera-hud");
            DrawingCensusProbe.command(mc, "fill 99 100 99 101 102 101 water");
            return false;
        }
        phase++;
        if (extended && phase <= CAMERAS.length) {
            EntityTakeoverProbe.screenshot(mc, "r223-entity-" + phase + ".png");
        }
        if (phase < CAMERAS.length) {
            camera(mc, phase);
        } else if (extended && phase >= 3) {
            return extendedPhase(mc);
        } else if (phase == 3) {
            mc.setCameraEntity(mc.player);
            DrawingCensusProbe.command(mc, "tp @a 100 100 100 0 0");
        } else if (phase == 4) {
            DrawingCensusProbe.command(mc, "fill 99 100 99 101 102 101 stone");
        } else if (phase == 5) {
            DrawingCensusProbe.command(mc, "fill 99 100 99 101 102 101 air");
        } else {
            verifySources("entity.CREEPER", "entity.SPIDER", "entity.INVERT", "camera.block");
            passed("three entity effects and block overlay");
            return true;
        }
        return false;
    }

    private static boolean extendedPhase(Minecraft mc) {
        switch (phase) {
            case 3 -> {
                verifySources("entity.CREEPER", "entity.SPIDER", "entity.INVERT");
                DrawingCensus.INSTANCE.window("R223-foreign-namespace");
                try {
                    var method =
                            GameRenderer.class.getDeclaredMethod(
                                    "loadEffect", ResourceLocation.class);
                    method.setAccessible(true);
                    method.invoke(
                            mc.gameRenderer,
                            ResourceLocation.fromNamespaceAndPath(
                                    "radiance_probe", "shaders/post/invert.json"));
                } catch (ReflectiveOperationException failure) {
                    throw new IllegalStateException(
                            "Cannot exercise the vanilla effect load entry", failure);
                }
            }
            case 4 -> {
                if (consumed("entity.INVERT", "R223-foreign-namespace") != 0)
                    throw new IllegalStateException(
                            "The foreign resource left an active invert pass");
                EntityTakeoverProbe.screenshot(mc, "r223-foreign-namespace.png");
                DrawingCensus.INSTANCE.window("R223-camera-hud");
                mc.setCameraEntity(mc.player);
                DrawingCensusProbe.command(mc, "tp @a 100 100 100 0 0");
                DrawingCensusProbe.command(mc, "fill 99 100 99 101 102 101 stone");
            }
            case 5 -> {
                EntityTakeoverProbe.screenshot(mc, "r223-block.png");
                DrawingCensus.INSTANCE.window("R223-block-cancelled");
                cancelBlock = true;
            }
            case 6 -> {
                EntityTakeoverProbe.screenshot(mc, "r223-water.png");
                DrawingCensusProbe.command(mc, "fill 99 100 99 101 103 101 air");
                DrawingCensusProbe.command(mc, "tp @a 0 68 6 180 0");
            }
            case 7 -> {
                verifySources("camera.fire");
                EntityTakeoverProbe.screenshot(mc, "r223-fire.png");
                DrawingCensusProbe.command(mc, "gamemode creative @a");
                DrawingCensusProbe.command(
                        mc, "item replace entity @a weapon.mainhand with spyglass");
            }
            case 8 -> {
                if (!mc.player.getMainHandItem().is(Items.SPYGLASS))
                    throw new IllegalStateException("No spyglass in the HUD fixture");
                mc.options.keyUse.setDown(true);
                mc.gameMode.useItem(mc.player, InteractionHand.MAIN_HAND);
            }
            case 9 -> {
                verifyScope(mc);
                verifySources("camera.block", "camera.fluid", "camera.fire");
                mc.options.keyUse.setDown(false);
                mc.gameMode.releaseUsingItem(mc.player);
                screenEffectScale = mc.options.screenEffectScale().get();
                mc.options.screenEffectScale().set(1.0);
                mc.player.spinningEffectIntensity = 0.8f;
                mc.player.oSpinningEffectIntensity = 0.8f;
                captureCamera(mc, "active");
            }
            case 10 -> {
                EntityTakeoverProbe.screenshot(mc, "r223-camera-active.png");
                mc.options.screenEffectScale().set(0.0);
                mc.player.spinningEffectIntensity = 0.8f;
                mc.player.oSpinningEffectIntensity = 0.8f;
                captureCamera(mc, "reduced");
            }
            case 11 -> {
                EntityTakeoverProbe.screenshot(mc, "r223-camera-reduced.png");
                mc.options.screenEffectScale().set(screenEffectScale);
                mc.player.spinningEffectIntensity = 0;
                mc.player.oSpinningEffectIntensity = 0;
                captureCamera(mc, "cleared");
            }
            case 12 -> {
                EntityTakeoverProbe.screenshot(mc, "r223-world-reference.png");
                activateProgram();
            }
            case 13 -> {
                verifyProgram();
                EntityTakeoverProbe.screenshot(mc, "r223-world-program.png");
                plan = null;
            }
            case 14 -> {
                EntityTakeoverProbe.screenshot(mc, "r223-world-program-off.png");
                reload = mc.reloadResourcePacks();
            }
            case 15 -> activateAfterReload();
            case 16 -> {
                verifyProgram();
                EntityTakeoverProbe.screenshot(mc, "r223-world-program-reloaded.png");
                plan = null;
                custom.close();
            }
            case 17 -> {
                EntityTakeoverProbe.screenshot(mc, "r223-world-program-closed.png");
                passed("camera input and overlays, exact resource identity, world post and reload");
                return true;
            }
            default ->
                    throw new IllegalStateException(
                            "Unexpected world screen fixture phase " + phase);
        }
        return false;
    }

    private static void captureCamera(Minecraft mc, String stage) {
        try {
            Path request = mc.gameDirectory.toPath().resolve("radiance-world-capture.request");
            Files.writeString(request, stage + "\n", java.nio.file.StandardOpenOption.CREATE_NEW);
        } catch (java.io.IOException failure) {
            throw new IllegalStateException(
                    "Cannot request world camera capture: " + stage, failure);
        }
    }

    private static void verifyScope(Minecraft mc) {
        if (!mc.player.isScoping()) throw new IllegalStateException("Player stopped scoping");
        try (var image = Screenshot.takeScreenshot(mc.getMainRenderTarget())) {
            int y = image.getHeight() / 3;
            int x = image.getWidth() / 10;
            int left = image.getPixelRGBA(x, y) & 0xffffff;
            int right = image.getPixelRGBA(image.getWidth() - x, y) & 0xffffff;
            int centre = image.getPixelRGBA(image.getWidth() / 2, y) & 0xffffff;
            if (left != 0 || right != 0 || centre == 0)
                throw new IllegalStateException(
                        "Spyglass HUD did not black out both sides of the world");
            image.writeToFile(mc.gameDirectory.toPath().resolve("screenshots/r223-scope.png"));
        } catch (java.io.IOException failure) {
            throw new IllegalStateException("Cannot retain the spyglass HUD screenshot", failure);
        }
    }

    private static void cancelBlock(RenderBlockScreenEffectEvent event) {
        if (cancelBlock
                && event.getOverlayType() == RenderBlockScreenEffectEvent.OverlayType.BLOCK) {
            event.setCanceled(true);
            cancelledBlockEvents++;
        }
    }

    private static void activateAfterReload() {
        reload.join();
        activateProgram();
    }

    private static void activateProgram() {
        submissions = 0;
        plan =
                new ScreenEffects.Plan(
                        ScreenEffects.Role.WORLD_POST,
                        List.of(ScreenEffects.Size.full()),
                        List.of(new ScreenEffects.Pass(custom, 1, List.of(0))),
                        1);
    }

    private static void verifyProgram() {
        if (submissions == 0)
            throw new IllegalStateException("The world post program was not submitted");
    }

    private static void render(RenderLevelStageEvent event) {
        var current = plan;
        if (current == null || event.getStage() != RenderLevelStageEvent.Stage.AFTER_LEVEL) return;
        if (!AfterWorldRender.defer(
                () -> {
                    if (!ScreenEffects.submit(current))
                        throw new IllegalStateException("Native world post rejected the program");
                    submissions++;
                }))
            throw new IllegalStateException("No world composition scope for the external program");
    }

    private static void verifySources(String... sources) {
        for (String source : sources) {
            if (consumed(source) == 0)
                throw new IllegalStateException("Screen source not consumed: " + source);
        }
    }

    private static long consumed(String source) {
        return consumed(source, null);
    }

    private static long consumed(String source, String window) {
        return DrawingCensus.INSTANCE.snapshot().entrySet().stream()
                .filter(
                        row ->
                                row.getKey().source().equals(source)
                                        && (window == null || row.getKey().window().equals(window)))
                .mapToLong(row -> row.getValue().consumed)
                .sum();
    }

    private static void passed(String scope) {
        com.mojang.logging.LogUtils.getLogger().info("VANILLA_SCREEN_FIXTURE PASS: {}", scope);
    }
}
