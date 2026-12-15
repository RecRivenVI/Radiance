package com.radiance.audit;

import com.radiance.audit.PlaythroughProbe.Action;
import com.radiance.audit.PlaythroughProbe.Clip;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.CompletableFuture;
import net.minecraft.commands.CommandSourceStack;
import net.minecraft.core.BlockPos;
import net.minecraft.server.MinecraftServer;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.Mob;
import net.minecraft.world.level.block.Blocks;
import net.minecraft.world.phys.AABB;

/**
 * All edits are confined to a disposable server above the city. No commands come from the route
 * file.
 */
final class PlaythroughScene {
    static final int ROWS = 36;
    private final MinecraftServer server;
    private final UUID player;
    private final List<Mob> fighters = new ArrayList<>();
    private final List<Mob> wind = new ArrayList<>();
    private CommandSourceStack source;
    private CompletableFuture<Void> jobs;
    private int row, changed;
    private Map<String, Integer> observation = Map.of();

    PlaythroughScene(MinecraftServer server, UUID player) {
        this.server = server;
        this.player = player;
    }

    private void command(String command) {
        server.getCommands().performPrefixedCommand(source, command);
    }

    CompletableFuture<Void> position(Clip clip) {
        return server.submit(
                () -> {
                    var p =
                            java.util.Objects.requireNonNull(
                                    server.getPlayerList().getPlayer(player));
                    if (p.serverLevel() != server.overworld())
                        throw new IllegalStateException("Expected overworld");
                    source = p.createCommandSourceStack().withPermission(4).withSuppressedOutput();
                    command("gamerule doDaylightCycle false");
                    command("gamerule doWeatherCycle false");
                    command("gamerule doMobSpawning false");
                    command("weather clear");
                    command("gamemode spectator @s");
                    if (clip.action() == Action.WIND || clip.action() == Action.BRAWL)
                        command("difficulty normal");
                    if (clip.action() == Action.RUN) {
                        command("fill 60 300 29 68 304 116 air");
                        command("fill 60 299 29 68 299 116 smooth_stone");
                    }
                    if (clip.action() == Action.RELIEF) {
                        command("fill 53 297 52 82 309 52 cobblestone");
                        command("fill 68 297 52 72 309 52 prismarine");
                        command("fill 73 297 52 78 309 52 oak_planks");
                        if (!server.overworld()
                                .getBlockState(new BlockPos(67, 302, 52))
                                .is(Blocks.COBBLESTONE))
                            throw new IllegalStateException("Missing relief wall");
                    }
                    double[] a = clip.start();
                    p.setDeltaMovement(net.minecraft.world.phys.Vec3.ZERO);
                    p.connection.teleport(a[0], a[1], a[2], (float) a[3], (float) a[4]);
                    if (clip.action() == Action.RUN) {
                        command("gamemode survival @s");
                        command("effect give @s saturation 2 3 true");
                    } else if (clip.hover()) {
                        command("gamemode creative @s");
                        p.getAbilities().flying = true;
                        p.onUpdateAbilities();
                    }
                    if (clip.action() == Action.BRAWL
                            || clip.action() == Action.WIND
                            || clip.action() == Action.BUILD) {
                        wind.forEach(Entity::discard);
                        wind.clear();
                        fighters.forEach(Entity::discard);
                        fighters.clear();
                        command("fill 43 300 41 85 316 77 air");
                        command("fill 43 299 41 85 299 77 polished_andesite");
                        command("fill 43 300 41 85 302 77 blue_stained_glass outline");
                        command("fill 44 300 42 84 302 76 air");
                        if (clip.action() == Action.WIND) {
                            for (int i = 0; i < 20; i++)
                                summon("breeze", 60 + i % 5 * 2, 54 + i / 5 * 2, true);
                            collect(wind);
                            if (wind.size() != 20)
                                throw new IllegalStateException("Missing wind actors");
                        }
                        if (clip.action() == Action.BRAWL) {
                            command("fill 43 309 41 85 309 77 tinted_glass");
                        }
                    }
                });
    }

    private void summon(String type, int x, int z, boolean still) {
        command(
                "summon minecraft:"
                        + type
                        + " "
                        + x
                        + ".5 300 "
                        + z
                        + ".5 {Tags:[\"playthrough\"],PersistenceRequired:1b"
                        + (still ? ",NoAI:1b" : "")
                        + "}");
    }

    private void collect(List<Mob> actors) {
        actors.addAll(
                server.overworld()
                        .getEntitiesOfClass(
                                Mob.class,
                                new AABB(43, 299, 41, 86, 319, 78),
                                mob -> mob.getTags().contains("playthrough")));
    }

    void begin(Action action) {
        row = changed = 0;
        observation = Map.of();
        jobs = CompletableFuture.completedFuture(null);
        if (action == Action.BRAWL)
            jobs =
                    server.submit(
                            () -> {
                                for (int i = 0; i < 8; i++)
                                    summon("iron_golem", 53 + 3 * i, 50, false);
                                String[] types = {
                                    "zombie", "skeleton", "breeze", "vindicator", "husk"
                                };
                                for (int i = 0; i < 40; i++)
                                    summon(
                                            types[i % types.length],
                                            51 + 3 * (i % 10),
                                            57 + 3 * (i / 10),
                                            false);
                                collect(fighters);
                                if (fighters.size() != 48)
                                    throw new IllegalStateException("Incomplete brawl");
                            });
    }

    void build(int through) {
        int first = row;
        if (first >= through) return;
        row = through;
        jobs =
                jobs.thenRunAsync(
                        () -> {
                            var level = server.overworld();
                            for (int i = first; i < through; i++) {
                                // A twisting, hollow stained-glass arcade with lit ribs.
                                for (int j = 0; j < 28; j++) {
                                    double angle = j * Math.PI / 27;
                                    int x =
                                            (int)
                                                    Math.round(
                                                            64
                                                                    + 5 * Math.sin(i * .27)
                                                                    + 7 * Math.cos(angle));
                                    int y = (int) Math.round(300 + 10 * Math.sin(angle));
                                    var block =
                                            j == 14
                                                    ? Blocks.SEA_LANTERN
                                                    : i % 4 == 0
                                                            ? Blocks.QUARTZ_BRICKS
                                                            : j % 3 == 0
                                                                    ? Blocks.CYAN_STAINED_GLASS
                                                                    : Blocks.BLUE_STAINED_GLASS;
                                    if (level.setBlockAndUpdate(
                                            new BlockPos(x, y, 42 + i), block.defaultBlockState()))
                                        changed++;
                                }
                            }
                        },
                        server);
    }

    CompletableFuture<Void> finish(Action action) {
        if (action != Action.BUILD && action != Action.WIND && action != Action.BRAWL) return jobs;
        if (action == Action.BUILD) build(ROWS);
        return jobs.thenRunAsync(
                () -> {
                    if (action == Action.BUILD) {
                        observation = Map.of("rows", row, "changed", changed);
                        if (changed < ROWS * 20)
                            throw new IllegalStateException("Insufficient build activity");
                    } else if (action == Action.BRAWL) {
                        int hit = 0;
                        for (Mob mob : fighters)
                            if (!mob.isAlive() || mob.getHealth() < mob.getMaxHealth()) hit++;
                        observation = Map.of("spawned", fighters.size(), "hurtOrDefeated", hit);
                        if (hit == 0) throw new IllegalStateException("No combat observed");
                    } else if (action == Action.WIND) {
                        if (wind.stream().anyMatch(mob -> !mob.isAlive()))
                            throw new IllegalStateException("Wind actors disappeared");
                        observation = Map.of("spawned", wind.size());
                    }
                },
                server);
    }

    Map<String, Integer> observation() {
        return observation;
    }
}
