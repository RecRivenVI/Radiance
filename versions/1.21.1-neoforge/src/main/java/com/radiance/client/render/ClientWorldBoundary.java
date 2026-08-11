package com.radiance.client.render;

import com.radiance.api.render.SourceHooks;
import java.util.function.BiPredicate;
import net.minecraft.client.Minecraft;
import net.minecraft.client.multiplayer.ClientLevel;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.lighting.LevelLightEngine;

/**
 * Strict client-side participation boundary for shared-class Mixin hooks.
 *
 * <p>Shared classes such as {@link Level}, {@link LevelLightEngine}, {@code PalettedContainer},
 * {@code BlockEntity}, and {@code Entity} also execute on integrated {@code ServerLevel} threads
 * and synthetic {@code FakeLevel}/{@code PonderLevel} instances. Shared hooks must ensure they only
 * act on the active client thread and active client world (or an active spatial sublevel) and never
 * perturb server or fake-world logic.
 */
public final class ClientWorldBoundary {
    private ClientWorldBoundary() {}

    public static boolean isActiveClientWorld(
            boolean sameThread, Object activeClientLevel, Object candidateLevel) {
        return sameThread && activeClientLevel != null && activeClientLevel == candidateLevel;
    }

    public static boolean isParticipatingClientWorld(
            boolean sameThread,
            Object activeClientLevel,
            Object candidateLevel,
            BiPredicate<Object, Object> subLevelCheck) {
        if (!sameThread || activeClientLevel == null || candidateLevel == null) {
            return false;
        }
        if (activeClientLevel == candidateLevel) {
            return true;
        }
        return subLevelCheck != null && subLevelCheck.test(activeClientLevel, candidateLevel);
    }

    public static boolean isActiveClientLevel(Level candidateLevel) {
        Minecraft client = Minecraft.getInstance();
        return client != null
                && isActiveClientWorld(client.isSameThread(), client.level, candidateLevel);
    }

    public static boolean isParticipatingClientLevel(Level candidateLevel) {
        Minecraft client = Minecraft.getInstance();
        if (client == null || candidateLevel == null) {
            return false;
        }
        return isParticipatingClientWorld(
                client.isSameThread(),
                client.level,
                candidateLevel,
                (primary, candidate) ->
                        primary instanceof ClientLevel clientLevel
                                && candidate instanceof Level world
                                && SourceHooks.isActiveSubLevel(clientLevel, world));
    }

    public static boolean isActiveClientChunkSource(Object chunkSource) {
        Minecraft client = Minecraft.getInstance();
        return client != null
                && client.isSameThread()
                && client.level != null
                && client.level.getChunkSource() == chunkSource;
    }

    public static boolean isActiveClientRenderer(Object renderer) {
        Minecraft client = Minecraft.getInstance();
        return client != null
                && client.isSameThread()
                && client.level != null
                && client.levelRenderer == renderer;
    }

    public static boolean isActiveClientLightEngine(LevelLightEngine engine) {
        Minecraft client = Minecraft.getInstance();
        return client != null
                && client.isSameThread()
                && client.level != null
                && client.level.getLightEngine() == engine;
    }
}
