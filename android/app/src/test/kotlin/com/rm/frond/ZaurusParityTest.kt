package com.rm.frond

import com.rm.frond.RunningSheets.ConnRow
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

// The SL-C1000, SL-C3100 and SL-C3200 offer what the SL-C3000 does, apart from the C1000's missing internal CF.
class ZaurusParityTest {
    private val c3000 = requireNotNull(Device.byId(Device.ZAURUS_ID))
    private val siblings = listOf(Device.ZAURUS_C1000_ID, "sharp-zaurus-sl-c3100", Device.ZAURUS_C3200_ID)
        .map { requireNotNull(Device.byId(it)) }

    @Test fun siblingsMatchTheSlC3000() {
        val off = NetRelay.Phase.DISCONNECTED
        for (d in siblings) {
            assertTrue(d.id, d.zaurus)
            assertEquals(d.id, c3000.defaultEngine, d.defaultEngine)
            assertEquals(d.id, Engine.EXACT, d.defaultEngine)
            assertEquals(d.id, c3000.coreDefaultsFast, d.coreDefaultsFast)
            assertEquals(d.id, c3000.headphonesSupported, d.headphonesSupported)
            assertEquals(d.id, c3000.sdWriteProtection, d.sdWriteProtection)
            assertEquals(d.id, c3000.infrared, d.infrared)
            assertEquals(d.id, c3000.irPhone, d.irPhone)
            assertEquals(d.id, c3000.microphone, d.microphone)
            assertEquals(d.id, RunningSheets.barSheets(c3000), RunningSheets.barSheets(d))
            assertEquals(d.id, RunningSheets.groups(c3000), RunningSheets.groups(d))
            assertEquals(d.id, RunningSheets.displayRows(c3000), RunningSheets.displayRows(d))
            assertEquals(d.id, RunningSheets.audioRows(c3000), RunningSheets.audioRows(d))
            assertEquals(d.id, RunningSheets.connectionRows(c3000, off, false), RunningSheets.connectionRows(d, off, false))
            assertTrue(d.id, ConnRow.ZAURUS_USB in RunningSheets.connectionRows(d, off, false))
            for (n in 0..1) for (state in SdCard.State.entries)
                assertEquals("${d.id} $n $state", RunningSheets.cardRows(c3000, state, false, false, n),
                    RunningSheets.cardRows(d, state, false, false, n))
            assertEquals(d.id, RunningMenu.rows(c3000, RunningMenu.State()).map { it.id },
                RunningMenu.rows(d, RunningMenu.State()).map { it.id })
            assertEquals(d.id, d.id != Device.ZAURUS_C1000_ID, d.zaurusHasInternalCf)
        }
    }
}
