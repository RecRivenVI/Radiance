package com.radiance.client.proxy.world;

import static org.junit.jupiter.api.Assertions.assertEquals;

import java.util.Random;
import org.junit.jupiter.api.Test;

class SectionWindowTest {
    @Test
    void reusesOnlyColumnsWhoseActualVanillaSlotIsUnchanged() {
        Random random = new Random(0x5ec710);
        for (int width : new int[] {5, 17, 65}) {
            double x = -16.0, z = 0;
            for (int step = 0; step < 200; step++) {
                double nextX =
                        step % 7 == 0
                                ? random.nextInt(60_000_000) - 30_000_000
                                : x + random.nextDouble(-32, 32);
                double nextZ = step % 5 == 0 ? -z : z + random.nextDouble(-32, 32);
                checkMove(width, x, z, nextX, nextZ);
                x = nextX;
                z = nextZ;
            }
        }
    }

    @Test
    void exactBoundariesUseCeilAndDiagonalDoesNotMoveTheCornerTwice() {
        assertEquals(0, checkMove(65, 0, 0, -0.01, 0));
        assertEquals(65, checkMove(65, 0, 0, 0.01, 0));
        assertEquals(129, checkMove(65, -16, 16, 0, 0));
        assertEquals(65 * 65, checkMove(65, 0, 0, 1040, 0));
    }

    private static int checkMove(int width, double x, double z, double newX, double newZ) {
        SectionWindow previous = SectionWindow.at(x, z, width, width);
        int moved = 0;
        for (int i = 0; i < width; i++) {
            int targetX = origin(i, newX, width);
            for (int j = 0; j < width; j++) {
                int targetZ = origin(j, newZ, width);
                boolean same = targetX == origin(i, x, width) && targetZ == origin(j, z, width);
                boolean retained = previous.contains(targetX, targetZ);
                assertEquals(same, retained);
                if (!retained) moved++;
            }
        }
        return moved;
    }

    private static int origin(int slot, double camera, int width) {
        int span = 16 * width;
        int first = (int) Math.ceil(camera) - 8 - span / 2;
        return first + Math.floorMod(slot * 16 - first, span);
    }
}
