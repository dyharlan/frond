package com.rm.frond

import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

class MachineSettingsTest {
    @get:Rule val tmp = TemporaryFolder()

    private val legacy = MachineSettings(ScreenSize.WHOLE, smoothing = true, sound = false, fastAudio = true)

    private fun metadata(id: String, settings: MachineSettings? = null): File {
        val file = File(tmp.root, "$id.json")
        val json = JSONObject().put("name", id).put("device", Device.TX.id).put("created", 1L).put("used", 0L)
        settings?.let { json.put("settings", it.json()) }
        SessionMetadata.write(file, json)
        return file
    }

    private fun settings(file: File) = MachineSettings.from(SessionMetadata.read(file) { legacy }.optJSONObject("settings"))

    @Test fun independentControlVisibilityDefaultsAndRoundTrips() {
        // New machines put the jog controls left of the keyboard; settings from before the
        // choice keep them left of the screen.
        assertEquals(JogControls.KEYBOARD, MachineSettings().jogControls)
        val old = MachineSettings.from(
            legacy.json().apply { remove("showKeyboard"); remove("showJogControls"); remove("jogControls") },
            MachineSettings(showKeyboard = false, jogControls = JogControls.HIDDEN),
        )
        assertTrue(old.showKeyboard)
        assertEquals(JogControls.SCREEN, old.jogControls)
        for (shown in listOf(false, true)) {
            val switch = legacy.json().apply { remove("jogControls"); put("showJogControls", shown) }
            assertEquals(if (shown) JogControls.SCREEN else JogControls.HIDDEN, MachineSettings.from(switch).jogControls)
            switch.put("jogControls", "sideways")
            assertEquals(if (shown) JogControls.SCREEN else JogControls.HIDDEN, MachineSettings.from(switch).jogControls)
        }
        assertEquals(listOf("Hidden", "Left of screen", "Left of keyboard"), JogControls.entries.map { it.label })
        assertEquals(listOf("Hidden", "Left of screen", "Left of keyboard"), JogControls.entries.map { it.label(false) })
        // Without a keyboard the same saved choice puts them beside the silkscreen and buttons.
        assertEquals(listOf("Hidden", "Left of screen", "Beside the buttons"), JogControls.entries.map { it.label(true) })
        val first = metadata("visibility-first", legacy.copy(microphone = true))
        val second = metadata("visibility-second", legacy)
        for (keyboard in listOf(false, true)) for (jog in JogControls.entries) {
            val chosen = legacy.copy(microphone = true, showKeyboard = keyboard, jogControls = jog)
            SessionMetadata.update(first) { it.put("settings", chosen.json()) }
            val loaded = settings(first)
            assertEquals(chosen, loaded)
            assertEquals(legacy, settings(second))
            // Older Frond versions still read the switch.
            assertEquals(jog != JogControls.HIDDEN, chosen.json().getBoolean("showJogControls"))
            val arguments = loaded.arguments(tg50Controls = true)
            assertEquals(!keyboard, "--hide-keyboard" in arguments)
            assertEquals(jog.arg, arguments[arguments.indexOf("--jog-controls") + 1])
            assertFalse("--hide-jog-controls" in arguments)
            assertFalse("--hide-keyboard" in loaded.arguments())
            assertFalse("--jog-controls" in loaded.arguments())
            // A CLIE without a keyboard: the jog choice only.
            val clie = loaded.arguments(jogControls = true)
            assertFalse("--hide-keyboard" in clie)
            assertEquals(jog.arg, clie[clie.indexOf("--jog-controls") + 1])
        }
    }

    @Test fun e3SessionMetadataPreservesTheDeviceAndSettings() {
        val e3 = Device.byId("palm-e2-franken")!!
        val chosen = MachineSettings(sound = true, fastAudio = true)
        val file = metadata("e3", chosen)
        SessionMetadata.update(file) { it.put("device", e3.id) }
        val loaded = SessionMetadata.read(file) { error("settings already saved") }
        assertEquals(e3, Device.byId(loaded.getString("device")))
        assertEquals(chosen, MachineSettings.from(loaded.getJSONObject("settings")))
        assertFalse("--no-sound" in chosen.arguments(soundSupported = e3.sound))
        val arguments = chosen.audioArguments(e3.lowLatencyAudio, 1024) {
            Firmware.fastAudioQualified(e3, null, File(tmp.root, "missing-nor"))
        }
        assertEquals(listOf("--low-latency-queue", "--audio-period", "1024"), arguments)
        assertFalse("--fast-audio" in arguments)
        assertEquals(ControllerMap.defaults(Device.E2), ControllerMap.defaults(e3))
    }

    @Test fun headphonesDefaultOutAndFollowTheMachine() {
        val old = metadata("without-headphones", legacy)
        val plugged = metadata("with-headphones", legacy.copy(headphonesIn = true))
        assertFalse(settings(old).headphonesIn)
        assertTrue(settings(plugged).headphonesIn)
        assertFalse("--headphones-in" in settings(old).arguments(headphonesSupported = true))
        assertTrue("--headphones-in" in settings(plugged).arguments(headphonesSupported = true))
        assertFalse("--headphones-in" in settings(plugged).arguments())
    }

    @Test fun unsupportedSoundMutesWithoutChangingTheSavedChoice() {
        val chosen = MachineSettings(sound = true)
        assertTrue("--no-sound" in chosen.arguments(soundSupported = false))
        assertFalse("--no-sound" in chosen.arguments(soundSupported = true))
        assertTrue(chosen.sound)
        assertTrue(MachineSettings.from(chosen.json()).sound)
        assertTrue("--no-sound" in chosen.copy(sound = false).arguments(soundSupported = true))
    }

    @Test fun oldMachineKeepsAllLegacyChoicesAfterReload() {
        val file = metadata("old")
        assertEquals(legacy, settings(file))
        val restarted = SessionMetadata.read(file) { error("migration should already be saved") }
        assertEquals(legacy, MachineSettings.from(restarted.getJSONObject("settings")))
        assertEquals("old", restarted.getString("name"))
    }

    @Test fun newMachineUsesDefaultsAndRoundTripsEveryPreference() {
        val file = metadata("new", MachineSettings())
        assertEquals(MachineSettings(), settings(file))
        SessionMetadata.update(file) { it.put("settings", legacy.json()) }
        assertEquals(legacy, settings(file))
    }

    @Test fun twoMachinesOfTheSameModelRemainIndependent() {
        val first = metadata("first")
        val second = metadata("second")
        assertEquals(legacy, settings(first))
        assertEquals(legacy, settings(second))
        val changed = MachineSettings(ScreenSize.FILL, sound = true)
        SessionMetadata.update(first) { it.put("settings", changed.json()) }
        assertEquals(changed, settings(first))
        assertEquals(legacy, settings(second))
    }

    @Test fun renameAndLaunchTimeKeepTheLatestLiveSound() {
        val file = metadata("machine", legacy)
        val stale = settings(file)
        SessionMetadata.update(file) { json ->
            val current = MachineSettings.from(json.getJSONObject("settings"))
            json.put("settings", current.copy(sound = true).json())
        }
        SessionMetadata.update(file) { it.put("name", "Renamed") }
        SessionMetadata.update(file) { it.put("used", 42L) }
        assertFalse(stale.sound)
        assertEquals(legacy.copy(sound = true), settings(file))
        val current = JSONObject(file.readText())
        assertEquals("Renamed", current.getString("name"))
        assertEquals(42L, current.getLong("used"))
        assertFalse(File(file.path + ".tmp").exists())
    }

    @Test fun unknownSizeUsesFallbackWithoutDroppingOtherPreferences() {
        val parsed = MachineSettings.from(JSONObject().put("size", "future").put("sound", false))
        assertEquals(ScreenSize.FIT, parsed.size)
        assertFalse(parsed.sound)
        assertFalse(parsed.fastAudio)
    }

    @Test fun deletedMachineCannotBeRecreatedByStaleUpdate() {
        val file = metadata("machine", legacy)
        assertTrue(file.delete())
        assertThrows(Exception::class.java) { SessionMetadata.update(file) { it.put("used", 2L) } }
        assertFalse(file.exists())
    }

    @Test fun concurrentMetadataChangesDoNotLoseUpdates() {
        val file = metadata("machine", legacy)
        val start = CountDownLatch(1)
        val pool = Executors.newFixedThreadPool(2)
        try {
            val jobs = (0..1).map {
                pool.submit {
                    start.await()
                    repeat(10) { SessionMetadata.update(file) { json -> json.put("used", json.getLong("used") + 1) } }
                }
            }
            start.countDown()
            jobs.forEach { it.get(10, TimeUnit.SECONDS) }
            assertEquals(20L, JSONObject(file.readText()).getLong("used"))
            assertEquals(legacy, settings(file))
        } finally {
            pool.shutdownNow()
        }
    }

    @Test fun engineDefaultsToExactAndRoundTrips() {
        assertEquals(Engine.EXACT, MachineSettings().engine)
        assertEquals(Engine.EXACT, settings(metadata("engine-old", legacy)).engine)
        assertFalse("--engine" in MachineSettings().arguments())
        val file = metadata("engine", legacy.copy(engine = Engine.FAST))
        val loaded = settings(file)
        assertEquals(Engine.FAST, loaded.engine)
        assertEquals("fast", loaded.json().getString("engine"))
        val arguments = loaded.arguments()
        assertEquals("fast", arguments[arguments.indexOf("--engine") + 1])
        assertEquals(listOf("Exact", "Fast"), Engine.entries.map { it.label })
    }

    @Test fun newZaurusUsesFastAndRespectsAnExplicitExactSelection() {
        val models = Device.entries.filter { it.zaurus }
        assertEquals(4, models.size)
        for (device in models) {
            val defaults = MachineSettings.defaults(device)
            assertEquals(device.id, Engine.FAST, defaults.engine)
            val args = defaults.arguments(headphonesSupported = true)
            assertEquals(device.id, "fast", args[args.indexOf("--engine") + 1])
            assertEquals(device.id, defaults.engine, MachineSettings.from(JSONObject(), defaults).engine)
            assertEquals(device.id, Engine.EXACT, MachineSettings.from(JSONObject().put("engine", "exact"), defaults).engine)
        }
    }

    @Test fun displayArgumentMatchesLaunchArguments() {
        assertEquals("fit=fit smooth=off buttons=on", MachineSettings().displayArgument())
        assertEquals("fit=whole smooth=on buttons=on", MachineSettings(ScreenSize.WHOLE, smoothing = true).displayArgument())
        assertEquals("fit=fill smooth=off keyboard=off jog=hidden buttons=on",
            MachineSettings(ScreenSize.FILL, showKeyboard = false, jogControls = JogControls.HIDDEN)
                .displayArgument(tg50Controls = true))
        assertEquals("fit=fit smooth=off keyboard=on jog=keyboard buttons=on", MachineSettings().displayArgument(tg50Controls = true))
        assertEquals("fit=fit smooth=off jog=screen buttons=on",
            MachineSettings(jogControls = JogControls.SCREEN).displayArgument(jogControls = true))
    }

    @Test fun launchArgumentsFollowThisMachineAfterReload() {
        val file = metadata("machine", legacy)
        assertEquals(listOf("--window-fit", "whole", "--smooth-lcd", "--no-sound"), settings(file).arguments())
        val other = metadata("other", MachineSettings(ScreenSize.FILL))
        assertEquals(listOf("--window-fit", "fill"), settings(other).arguments())
        val global = Settings(orientation = Orientation.LANDSCAPE, debugger = true, debuggerPort = 5555)
        val launch = settings(file).applyTo(global)
        assertEquals(Orientation.LANDSCAPE, launch.orientation)
        assertTrue(launch.debugger)
        assertEquals(5555, launch.debuggerPort)
        assertEquals(ScreenSize.WHOLE, launch.size)
        assertFalse(launch.sound)
    }

    @Test fun audioArgumentsAlwaysPassThePeriod() {
        var reads = 0
        val qualified = { reads++; true }
        val unqualified = { reads++; false }
        // Low latency off, or a device without it: the period only, and the NOR isn't read.
        assertEquals(listOf("--audio-period", "1024"), MachineSettings().audioArguments(true, 1024, qualified))
        assertEquals(listOf("--audio-period", "2048"), MachineSettings(fastAudio = true).audioArguments(false, 2048, qualified))
        assertEquals(0, reads)
        // Low latency on: the preview or the queue limits, sized by the same period.
        assertEquals(listOf("--fast-audio", "--audio-period", "1024"),
            MachineSettings(fastAudio = true).audioArguments(true, 1024, qualified))
        assertEquals(listOf("--low-latency-queue", "--audio-period", "1024"),
            MachineSettings(fastAudio = true).audioArguments(true, 1024, unqualified))
        assertEquals(2, reads)
    }

    @Test fun wifiModuleUsesTheFallbackWhenUnset() {
        assertFalse(MachineSettings.from(JSONObject(), MachineSettings(wifiModule = false)).wifiModule)
        assertTrue(MachineSettings.from(JSONObject().put("wifiModule", true), MachineSettings(wifiModule = false)).wifiModule)
        assertTrue(MachineSettings.from(JSONObject()).wifiModule)
    }
}
