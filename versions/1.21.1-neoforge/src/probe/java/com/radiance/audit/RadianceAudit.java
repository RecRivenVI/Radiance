package com.radiance.audit;

import net.neoforged.api.distmarker.Dist;
import net.neoforged.fml.ModList;
import net.neoforged.fml.common.Mod;

/** Optional client observer. Installation alone never changes game state or library settings. */
@Mod(value = "radiance_probe", dist = Dist.CLIENT)
public final class RadianceAudit {
    public RadianceAudit() {
        if (!AuditConfiguration.enabled() || Boolean.getBoolean("radiance.audit.controllerOnly"))
            return;
        boolean attached = ModList.get().isLoaded("radiance");
        AuditLedger.INSTANCE.initialize(attached);
        if (attached) {
            RadianceAuditAdapter.register();
            FrameProfiler.register();
        }
        if (attached && ExperimentAccess.permitted()) {
            FgBoundaryProbe.register();
            GuiReviewProbe.register();
            PlatformCloseoutProbe.register();
            ChunkLatencyProbe.register();
            ChunkLoadingProbe.register();
            LoadingChainProbe.register();
            PhaseOneRouteProbe.register();
            TakeoverFeasibilityProbe.register();
            TakeoverBoundaryProbe.register();
            TakeoverStageProbe.register();
        }
    }
}
