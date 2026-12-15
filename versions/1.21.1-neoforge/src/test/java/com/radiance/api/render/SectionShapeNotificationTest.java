package com.radiance.api.render;

import static org.junit.jupiter.api.Assertions.assertEquals;

import java.util.ArrayList;
import java.util.List;
import net.minecraft.core.BlockPos;
import org.junit.jupiter.api.Test;

class SectionShapeNotificationTest {
    @Test
    void notifiesShapeOwnersWithoutASectionObjectAndFloorsNegativeCoordinates() throws Exception {
        var seen = new ArrayList<BlockPos>();
        SourceIntegration.World observer =
                new SourceIntegration.World() {
                    public String id() {
                        return "radiance:shape-test";
                    }

                    public void sectionInvalidated(BlockPos origin) {
                        seen.add(origin);
                    }
                };
        try (var ignored = new RegisteredSources(observer)) {
            SourceHooks.invalidateSectionShape(new BlockPos(-1, 75, 17));
            SourceHooks.invalidateSectionShape(new BlockPos(-17, -1, -16));
            assertEquals(List.of(new BlockPos(-16, 64, 16), new BlockPos(-32, -16, -16)), seen);
        }
    }
}
