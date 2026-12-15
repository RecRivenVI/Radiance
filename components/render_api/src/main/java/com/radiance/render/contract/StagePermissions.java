package com.radiance.render.contract;

/** Explicit capability registrations. A listener's implementation class grants no permission. */
public final class StagePermissions {
    public enum Producer {
        RESOLVED_WORLD_POST_PROCESS
    }

    public enum Target {
        DEFAULT_WORLD,
        OFFSCREEN,
        GUI
    }

    public static final class RasterPermit {
        private RasterPermit() {}

        public String reason() {
            return "Post-processing consumes resolved world color/depth and excludes fixed-buffer geometry";
        }
    }

    private StagePermissions() {}

    private static final RasterPermit POST = new RasterPermit();

    public static RasterPermit resolve(Producer producer, Target target) {
        return producer == Producer.RESOLVED_WORLD_POST_PROCESS && target == Target.DEFAULT_WORLD
                ? POST
                : null;
    }
}
