package com.radiance.audit;

import com.mojang.logging.LogUtils;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.screens.inventory.ContainerScreen;
import net.minecraft.core.BlockPos;
import net.minecraft.server.level.ServerLevel;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.block.Blocks;
import net.minecraft.world.level.block.entity.ChestBlockEntity;
import net.minecraft.world.level.chunk.status.ChunkStatus;
import org.slf4j.Logger;

/** Drives the real world, source, and view lifecycles while Native compares both layouts. */
final class SceneStoreProbe {
    private static final Logger LOG = LogUtils.getLogger();
    private static final BlockPos CHEST = new BlockPos(2, 71, 3);
    private static final BlockPos EDIT = new BlockPos(5, 71, 3);
    private static final List<String> SCENES =
            List.of(
                    "static",
                    "move-turn",
                    "place-break",
                    "chest",
                    "section-reload",
                    "packs",
                    "dimension",
                    "sable");
    // Native emits successful verification totals in batches of 60 frames.
    private static final int OBSERVATION_FRAMES = 780;
    private static final List<Map<String, Object>> completed = new ArrayList<>();
    private static int scene;
    private static int frames, events, step;
    private static boolean setup, observing;
    private static CompletableFuture<Void> reload;
    private static CompletableFuture<UUID> assembled;
    private static CompletableFuture<Void> released;

    private SceneStoreProbe() {}

    static boolean poll(Minecraft mc, Map<String, Object> result)
            throws ReflectiveOperationException {
        if (released != null) {
            if (!released.isDone()) return false;
            released.join();
            if (fixture(container(mc.level)) != null) return false;
            LOG.info("SCENE_STORE released {}", assembled.join());
            result.put("releasedFixture", assembled.join().toString());
            return true;
        }
        if (!setup) {
            setup = true;
            DrawingCensusProbe.command(mc, "gamerule doDaylightCycle false");
            DrawingCensusProbe.command(mc, "time set noon");
            DrawingCensusProbe.command(mc, "fill -6 70 -6 7 70 8 stone");
            DrawingCensusProbe.command(mc, "setblock 2 71 3 chest");
            DrawingCensusProbe.command(mc, "tp @a 2.5 71 0.5 0 8");
        }
        if ((scene == 0) && !(mc.level.getBlockEntity(CHEST) instanceof ChestBlockEntity))
            return false;
        String name = SCENES.get(scene);
        if (!observing) {
            observing = true;
            LOG.info("SCENE_STORE begin {} at={}", name, System.currentTimeMillis());
        }
        boolean ready =
                switch (name) {
                    case "static" -> true;
                    case "move-turn" -> move(mc);
                    case "place-break" -> edit(mc);
                    case "chest" -> chest(mc);
                    case "section-reload" -> sections(mc);
                    case "packs" -> packs(mc);
                    case "dimension" -> dimension(mc);
                    case "sable" -> sable(mc);
                    default -> throw new IllegalStateException(name);
                };
        if (!ready || ++frames < OBSERVATION_FRAMES) return false;
        LOG.info(
                "SCENE_STORE end {} events={} frames={} at={}",
                name,
                events,
                frames,
                System.currentTimeMillis());
        completed.add(Map.of("scene", name, "clientFrames", frames, "events", events));
        result.put("scenes", completed);
        frames = events = step = 0;
        observing = false;
        if (++scene == SCENES.size()) {
            // Only release our own fixture, and only after the last measured frame.
            var server = mc.getSingleplayerServer();
            released = server.submit(() -> removeFixture(server.overworld()));
        }
        return false;
    }

    private static boolean move(Minecraft mc) {
        double angle = frames * 0.025;
        mc.player.setPos(2.5 + Math.sin(angle), 71, 0.5);
        mc.player.setYRot((float) (20 * Math.sin(angle)));
        return true;
    }

    private static boolean edit(Minecraft mc) {
        if (step == 0 && events < 4 && frames >= events * 150) {
            DrawingCensusProbe.command(
                    mc, "setblock 5 71 3 " + (events % 2 == 0 ? "chest" : "air"));
            step = 1;
        }
        if (step == 1) {
            if (!mc.level.getBlockState(EDIT).is(events % 2 == 0 ? Blocks.CHEST : Blocks.AIR))
                return false;
            events++;
            step = 0;
        }
        return true;
    }

    private static boolean chest(Minecraft mc) {
        if (step == 0) {
            var server = mc.getSingleplayerServer();
            server.execute(
                    () -> {
                        var player = server.getPlayerList().getPlayers().getFirst();
                        player.openMenu((ChestBlockEntity) player.level().getBlockEntity(CHEST));
                    });
            step = 1;
        }
        if (step == 1) {
            if (!(mc.screen instanceof ContainerScreen)) return false;
            events++;
            step = 2;
        }
        if (step == 2 && frames == 90) {
            mc.player.closeContainer();
            step = 3;
        }
        if (step == 3 && !(mc.screen instanceof ContainerScreen)) {
            events++;
            step = 4;
        }
        return step != 3;
    }

    private static boolean sections(Minecraft mc) {
        boolean loaded = mc.level.getChunkSource().getChunk(0, 0, ChunkStatus.FULL, false) != null;
        if (step == 0) {
            if (!loaded) throw new IllegalStateException("Origin section absent before unload");
            DrawingCensusProbe.command(mc, "tp @a 1024 71 0 0 8");
            step = 1;
        }
        if (step == 1 && mc.player.getX() > 900 && !loaded) {
            events++;
            DrawingCensusProbe.command(mc, "tp @a 2.5 71 0.5 0 8");
            step = 2;
        }
        if (step == 2 && mc.level.getBlockEntity(CHEST) instanceof ChestBlockEntity) {
            events++;
            step = 3;
        }
        return step == 3;
    }

    private static boolean packs(Minecraft mc) {
        if (reload != null) {
            if (!reload.isDone()) return false;
            reload.join();
            reload = null;
            events++;
        }
        if (events < 5 && frames >= events * 120) {
            reload = mc.reloadResourcePacks();
            return false;
        }
        return true;
    }

    private static boolean dimension(Minecraft mc) {
        if (step == 0) {
            DrawingCensusProbe.command(mc, "execute in minecraft:the_end run tp @a 0 80 0 0 0");
            step = 1;
        }
        if (step == 1 && mc.level.dimension() == Level.END) {
            if (++events < 30) return false;
            DrawingCensusProbe.command(
                    mc, "execute in minecraft:overworld run tp @a 2.5 71 0.5 0 8");
            step = 2;
        }
        if (step == 2
                && mc.level.dimension() == Level.OVERWORLD
                && mc.level.getBlockEntity(CHEST) instanceof ChestBlockEntity) {
            events = 2;
            step = 3;
        }
        return step == 3;
    }

    private static boolean sable(Minecraft mc) throws ReflectiveOperationException {
        if (events != 0) return true;
        if (assembled == null) {
            var server = mc.getSingleplayerServer();
            assembled = server.submit(() -> assemble(server.overworld()));
        }
        if (!assembled.isDone()
                || fixture(container(mc.level)) == null
                || mc.level.getBlockEntity(CHEST) instanceof ChestBlockEntity) return false;
        LOG.info("SCENE_STORE assembled {}", assembled.join());
        events = 1;
        return true;
    }

    private static UUID assemble(ServerLevel world) {
        try {
            var bounds =
                    Class.forName("dev.ryanhcode.sable.companion.math.BoundingBox3i")
                            .getConstructor(
                                    int.class, int.class, int.class, int.class, int.class,
                                    int.class)
                            .newInstance(2, 71, 3, 2, 71, 3);
            var create =
                    Class.forName("dev.ryanhcode.sable.api.SubLevelAssemblyHelper")
                            .getMethod(
                                    "assembleBlocks",
                                    ServerLevel.class,
                                    BlockPos.class,
                                    Iterable.class,
                                    Class.forName(
                                            "dev.ryanhcode.sable.companion.math.BoundingBox3ic"));
            var owner = create.invoke(null, world, CHEST, List.of(CHEST), bounds);
            return (UUID) owner.getClass().getMethod("getUniqueId").invoke(owner);
        } catch (ReflectiveOperationException failure) {
            throw new IllegalStateException("Cannot assemble test chest", failure);
        }
    }

    private static Object container(Level world) throws ReflectiveOperationException {
        return Class.forName("dev.ryanhcode.sable.api.sublevel.SubLevelContainer")
                .getMethod("getContainer", Level.class)
                .invoke(null, world);
    }

    private static Object fixture(Object container) throws ReflectiveOperationException {
        return container
                .getClass()
                .getMethod("getSubLevel", UUID.class)
                .invoke(container, assembled.join());
    }

    private static void removeFixture(ServerLevel world) {
        try {
            var levels = container(world);
            var owner = fixture(levels);
            if (owner == null) throw new IllegalStateException("Test chest lost before release");
            var reason =
                    Class.forName("dev.ryanhcode.sable.sublevel.storage.SubLevelRemovalReason");
            levels.getClass()
                    .getMethod(
                            "removeSubLevel",
                            Class.forName("dev.ryanhcode.sable.sublevel.SubLevel"),
                            reason)
                    .invoke(levels, owner, reason.getField("REMOVED").get(null));
        } catch (ReflectiveOperationException failure) {
            throw new IllegalStateException("Cannot release test chest", failure);
        }
    }
}
