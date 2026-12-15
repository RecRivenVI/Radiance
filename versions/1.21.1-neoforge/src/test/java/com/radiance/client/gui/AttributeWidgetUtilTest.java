package com.radiance.client.gui;

import static org.junit.jupiter.api.Assertions.*;

import org.junit.jupiter.api.Test;

class AttributeWidgetUtilTest {
    @Test
    void vectorEditorsPreserveActualPackSpellings() {
        for (String raw :
                java.util.List.of(
                        "8.0,8.0,8.0",
                        "0.000016,0.00002,0.00004",
                        "0.000005802,0.000013558,0.0000331",
                        "5.802E-6,1.3558E-5,3.31E-5"))
            assertEquals(raw, String.join(",", AttributeWidgetUtil.components(raw)));
    }

    @Test
    void scientificNotationCanBeEditedWithoutCommittingAnIncompleteExponent() {
        for (String value : java.util.List.of("", "-", "+", ".", "-.", "1e", "1.5E-", "-.1e+")) {
            assertTrue(AttributeWidgetUtil.editingFloat(value), value);
            assertFalse(AttributeWidgetUtil.isStrictFloat(value), value);
        }
        for (String value : java.util.List.of("1e-5", "0.01", "-.5", "-1.E+1")) {
            assertTrue(AttributeWidgetUtil.editingFloat(value), value);
            assertTrue(AttributeWidgetUtil.isStrictFloat(value), value);
        }
        for (String invalid : java.util.List.of("Infinity", "1..2", "NaN", "1e-3z", "1e300"))
            assertFalse(AttributeWidgetUtil.isStrictFloat(invalid), invalid);
    }
}
