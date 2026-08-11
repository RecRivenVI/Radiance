#include "core/render/upload_staging_budget.hpp"

#include <stdexcept>

static void require(bool condition, const char *reason) {
    if (!condition) throw std::logic_error(reason);
}

int main() {
    using mcvr::render::replacementUploadCapacity;
    require(replacementUploadCapacity(0, 16) == 16, "empty upload uses the base capacity");
    require(replacementUploadCapacity(4, 16) == 16, "small upload uses the base capacity");
    require(replacementUploadCapacity(48, 16) == 48, "large upload carries its requested capacity");

    mcvr::render::UploadStagingBudget budget(64);
    require(budget.tryRetain(48), "space available for the first buffer");
    require(!budget.tryRetain(17), "excess bytes are rejected");
    require(budget.tryRetain(16), "the remaining capacity can be used exactly");
    require(budget.retainedBytes() == 64, "both retained buffers are counted");
    budget.take(48);
    require(budget.retainedBytes() == 16, "taken buffer no longer consumes budget");
    require(budget.tryRetain(48), "released capacity can be reused");
    require(!budget.tryRetain(65), "a single oversized buffer is rejected");
    budget.take(128);
    require(budget.retainedBytes() == 0, "taking more than the retained bytes saturates at zero");
}
