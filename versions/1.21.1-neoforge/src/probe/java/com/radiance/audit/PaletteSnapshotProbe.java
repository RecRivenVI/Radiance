package com.radiance.audit;

import com.radiance.client.proxy.world.SectionPaletteSnapshot;
import io.netty.buffer.Unpooled;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.concurrent.Callable;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import net.minecraft.network.FriendlyByteBuf;
import net.minecraft.world.level.block.Block;
import net.minecraft.world.level.block.Blocks;
import net.minecraft.world.level.block.state.BlockState;
import net.minecraft.world.level.chunk.PalettedContainer;

/**
 * Exercises the actual transformed containers, palette resizing and packet read with pinned
 * readers.
 */
final class PaletteSnapshotProbe {
    private PaletteSnapshotProbe() {}

    private static PalettedContainer<BlockState> container() {
        return new PalettedContainer<>(
                Block.BLOCK_STATE_REGISTRY,
                Blocks.AIR.defaultBlockState(),
                PalettedContainer.Strategy.SECTION_STATES);
    }

    private static BlockState get(PalettedContainer<BlockState> container, int index) {
        return container.get(index & 15, index >>> 8, (index >>> 4) & 15);
    }

    private static void check(PalettedContainer<BlockState> snapshot, BlockState[] values) {
        for (int index = 0; index < values.length; index++)
            if (get(snapshot, index) != values[index])
                throw new IllegalStateException("Published palette changed at " + index);
    }

    @SuppressWarnings("unchecked")
    static Map<String, Object> verify() throws Exception {
        Field data = PalettedContainer.class.getDeclaredField("data");
        data.setAccessible(true);
        List<Integer> tested = new ArrayList<>();
        long checks = 0;
        var readers = Executors.newFixedThreadPool(4);
        try {
            for (int size : new int[] {1, 16, 32, 256, 1024}) {
                var source = container();
                for (int index = 0; index < 4096; index++)
                    source.set(
                            index & 15,
                            index >>> 8,
                            (index >>> 4) & 15,
                            Block.BLOCK_STATE_REGISTRY.byId(index % size));
                var owner = (SectionPaletteSnapshot.Source<PalettedContainer<BlockState>>) source;
                var snapshot = owner.radiance$renderCopy(source::copy);
                if (data.get(source) != data.get(snapshot))
                    throw new IllegalStateException("Render snapshot still cloned palette storage");
                if (data.get(source) == data.get(source.copy()))
                    throw new IllegalStateException("Ordinary palette copy lost deep ownership");
                BlockState[] values = new BlockState[4096];
                for (int index = 0; index < values.length; index++)
                    values[index] = get(source, index);
                CountDownLatch start = new CountDownLatch(1);
                List<Callable<Long>> work = new ArrayList<>();
                for (int reader = 0; reader < 4; reader++)
                    work.add(
                            () -> {
                                start.await();
                                for (int round = 0; round < 64; round++) check(snapshot, values);
                                return 64L * values.length;
                            });
                var pending = work.stream().map(readers::submit).toList();
                start.countDown();
                for (int index = 0; index < 8192; index++) {
                    BlockState value = Block.BLOCK_STATE_REGISTRY.byId((index + 513) % 2048);
                    int cell = index & 4095;
                    if ((index & 1) == 0)
                        source.set(cell & 15, cell >>> 8, (cell >>> 4) & 15, value);
                    else source.getAndSetUnchecked(cell & 15, cell >>> 8, (cell >>> 4) & 15, value);
                }
                if (data.get(source) == data.get(snapshot))
                    throw new IllegalStateException(
                            "Palette write did not detach the published data");
                for (var result : pending) checks += result.get(10, TimeUnit.SECONDS);
                var second = owner.radiance$renderCopy(source::copy);
                BlockState[] secondValues = new BlockState[4096];
                for (int index = 0; index < 4096; index++) secondValues[index] = get(second, index);
                var packet = new FriendlyByteBuf(Unpooled.buffer());
                try {
                    container().write(packet);
                    source.read(packet);
                } finally {
                    packet.release();
                }
                check(snapshot, values);
                check(second, secondValues);
                checks += 8192;
                tested.add(size);
            }
        } finally {
            readers.shutdownNow();
        }
        return Map.of(
                "paletteSizes",
                tested,
                "parallelReaders",
                4,
                "verifiedCells",
                checks,
                "sharedRenderSnapshots",
                10,
                "ordinaryCopiesRemainDeep",
                true,
                "setGetAndSetResizeAndPacketReadIsolated",
                true);
    }
}
