package com.radiance.adapter.vanilla;

import static org.junit.jupiter.api.Assertions.*;

import java.util.EnumMap;
import java.util.List;
import java.util.Map;
import net.minecraft.SharedConstants;
import net.minecraft.client.renderer.block.model.BakedQuad;
import net.minecraft.client.resources.model.SimpleBakedModel;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Direction;
import net.minecraft.server.Bootstrap;
import net.minecraft.util.RandomSource;
import net.minecraft.world.level.BlockGetter;
import net.minecraft.world.level.block.Block;
import net.minecraft.world.level.block.Blocks;
import net.minecraft.world.level.block.SlabBlock;
import net.minecraft.world.level.block.entity.BlockEntity;
import net.minecraft.world.level.block.state.BlockState;
import net.minecraft.world.level.block.state.properties.SlabType;
import net.minecraft.world.level.material.FluidState;
import net.neoforged.fml.loading.LoadingModList;
import net.neoforged.neoforge.client.model.data.ModelData;
import org.junit.jupiter.api.BeforeAll;
import org.junit.jupiter.api.Test;

class SectionOcclusionTest {
    @Test
    void replacingAPairInvalidatesEveryDirection() {
        var states = Blocks.OAK_STAIRS.getStateDefinition().getPossibleStates();
        for (var first : states) {
            for (var second : states) {
                assertEquals(
                        new Block.BlockStatePairKey(first, second, Direction.EAST),
                        lookup(first, second, Direction.EAST));
                var down = SectionOcclusion.faceKey(first, second, Direction.DOWN);
                if (down != null)
                    assertEquals(new Block.BlockStatePairKey(first, second, Direction.DOWN), down);
                lookup(first, second, Direction.DOWN);
            }
        }
    }

    @Test
    void faceKeysUseBothStatesAndDirectionEvenUnderCollisions() throws Exception {
        var a = Blocks.STONE.defaultBlockState();
        var b = Blocks.GLASS.defaultBlockState();
        var states = Blocks.OAK_STAIRS.getStateDefinition().getPossibleStates();
        for (var other : states) {
            for (var side : Direction.values()) {
                var expected = new Block.BlockStatePairKey(a, other, side);
                assertEquals(expected, lookup(a, other, side));
                assertNotEquals(expected, lookup(other, a, side));
                assertEquals(expected, lookup(a, other, side));
            }
        }
        var east = lookup(a, b, Direction.EAST);
        assertNotEquals(east, lookup(a, b, Direction.WEST));
        assertSame(east, SectionOcclusion.faceKey(a, b, Direction.EAST));
        var otherThread = new java.util.concurrent.FutureTask<>(() -> lookup(a, b, Direction.EAST));
        Thread.ofPlatform().start(otherThread);
        assertEquals(east, otherThread.get());
        assertNotSame(east, otherThread.get());
    }

    private static Block.BlockStatePairKey lookup(
            BlockState first, BlockState second, Direction side) {
        var hit = SectionOcclusion.faceKey(first, second, side);
        if (hit != null) return hit;
        var made = new Block.BlockStatePairKey(first, second, side);
        SectionOcclusion.rememberFaceKey(first, second, side, made);
        assertSame(made, SectionOcclusion.faceKey(first, second, side));
        return made;
    }

    @BeforeAll
    static void bootstrap() {
        SharedConstants.tryDetectVersion();
        LoadingModList.of(List.of(), List.of(), List.of(), List.of(), Map.of());
        Bootstrap.bootStrap();
    }

    @Test
    void matchesSideTestsWithEveryCombinationOfCoveredNeighborsAtSectionCorner() {
        var culling = new SectionOcclusion();
        var random = RandomSource.create(429);
        var model = cube(false);
        var origin = new BlockPos(-16, 15, 31);
        var solid = Blocks.STONE.defaultBlockState();
        var world = new Neighbors();
        for (int mask = 0; mask < 64; ++mask) {
            boolean visible = false;
            for (var side : Direction.values()) {
                var pos = origin.relative(side);
                world.states.put(
                        pos,
                        (mask & (1 << side.ordinal())) == 0
                                ? Blocks.AIR.defaultBlockState()
                                : solid);
                visible |= Block.shouldRenderFace(solid, world, origin, side, pos);
            }
            assertEquals(
                    !visible, culling.hidden(world, origin, solid, model, ModelData.EMPTY, random));
        }
        assertEquals(RandomSource.create(429).nextLong(), random.nextLong());
    }

    @Test
    void retainsGeneralQuadsPartialCoverTransparentBlocksAndModelData() {
        var world = new Neighbors();
        var culling = new SectionOcclusion();
        var pos = BlockPos.ZERO;
        var state = Blocks.STONE.defaultBlockState();
        var random = RandomSource.create(0);
        var model = cube(false);
        assertTrue(culling.hidden(world, pos, state, model, ModelData.EMPTY, random));
        assertFalse(culling.hidden(world, pos, state, cube(true), ModelData.EMPTY, random));
        assertFalse(
                culling.hidden(
                        world,
                        pos,
                        state,
                        model,
                        ModelData.builder()
                                .with(
                                        new net.neoforged.neoforge.client.model.data.ModelProperty<
                                                Integer>(),
                                        1)
                                .build(),
                        random));
        assertFalse(
                culling.hidden(
                        world,
                        pos,
                        Blocks.BLUE_STAINED_GLASS.defaultBlockState(),
                        model,
                        ModelData.EMPTY,
                        random));
        for (var block : List.of(Blocks.STONE_SLAB, Blocks.GLASS, Blocks.ICE, Blocks.OAK_LEAVES)) {
            world.states.put(pos.east(), block.defaultBlockState());
            assertFalse(culling.hidden(world, pos, state, model, ModelData.EMPTY, random));
        }
    }

    @Test
    void checksTheTouchingFaceRatherThanTheNeighborVolume() {
        var culling = new SectionOcclusion();
        var random = RandomSource.create(2);
        var model = cube(false);
        var world = new Neighbors();
        var origin = BlockPos.ZERO;
        var stone = Blocks.STONE.defaultBlockState();
        var slab = Blocks.STONE_SLAB.defaultBlockState();
        world.states.put(origin.above(), slab.setValue(SlabBlock.TYPE, SlabType.BOTTOM));
        assertTrue(culling.hidden(world, origin, stone, model, ModelData.EMPTY, random));
        world.states.put(origin.above(), slab.setValue(SlabBlock.TYPE, SlabType.TOP));
        assertFalse(culling.hidden(world, origin, stone, model, ModelData.EMPTY, random));
    }

    private static SimpleBakedModel cube(boolean extraFace) {
        var faces = new EnumMap<Direction, List<BakedQuad>>(Direction.class);
        for (var side : Direction.values())
            faces.put(side, List.of(new BakedQuad(new int[32], -1, side, null, true)));
        return new SimpleBakedModel(
                extraFace ? faces.get(Direction.UP) : List.of(),
                faces,
                true,
                true,
                true,
                null,
                null,
                null);
    }

    private static final class Neighbors implements BlockGetter {
        final Map<BlockPos, BlockState> states = new java.util.HashMap<>();

        public BlockState getBlockState(BlockPos pos) {
            return states.getOrDefault(pos, Blocks.STONE.defaultBlockState());
        }

        public FluidState getFluidState(BlockPos pos) {
            return getBlockState(pos).getFluidState();
        }

        public BlockEntity getBlockEntity(BlockPos pos) {
            return null;
        }

        public int getHeight() {
            return 384;
        }

        public int getMinBuildHeight() {
            return -64;
        }
    }
}
