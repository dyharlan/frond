package com.rm.frond

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class SerialChoiceTest {
    @Test fun waitForAPeerIsSavedWithItsPortAndNetworkChoice() {
        for (v in listOf("listen-local:5023", "listen-network:6000")) {
            assertEquals(v, MachineSettings.from(JSONObject().put("serial", v)).serial)
            assertEquals(v, MachineSettings.from(JSONObject().put("infrared", v)).infrared)
        }
        assertEquals(BeamMode.Listen(5023), InfraredChoice.listen("listen-local:5023"))
        assertEquals(BeamMode.Listen(6000, allowNetwork = true), InfraredChoice.listen("listen-network:6000"))
        for (v in listOf("listen:5023", "listen-local:0", "listen-local:70000", "tcp:5023", "off", "link:aa11"))
            assertEquals(v, null, InfraredChoice.listen(v))
    }

    @Test fun waitForAPeerFollowsOffInBothPickers() {
        val paired = listOf("aa11" to "Desk")
        assertEquals(listOf("off", "listen-local:5023", "modem", "link:aa11"),
            InfraredChoice.serialChoices("off", paired, true, listenPort = 5023).map { it.first })
        // The row keeps the current port and network choice.
        assertEquals("listen-network:7000" to "Wait for a peer",
            InfraredChoice.serialChoices("listen-network:7000", paired, false, listenPort = 5023)[1])
        assertEquals(listOf("off", "listen-local:5030", "phone", "printer", "link:aa11"),
            InfraredChoice.infraredChoices("off", paired, true, listenPort = 5030).map { it.first })
        // Without a port the pickers are as before.
        assertEquals(listOf("off", "link:aa11"), InfraredChoice.serialChoices("off", paired, false).map { it.first })
        assertEquals(5023, SerialRelay.defaultPort)
        assertEquals(5030, IrRelay.defaultPort)
    }

    @Test fun theRelayKnowsTheCoreStillListens() {
        assertTrue(tcpStillOn("tcp 127.0.0.1:41000 waiting", 41000))
        assertTrue(tcpStillOn("tcp:41000 127.0.0.1:41000 connected", 41000))
        assertFalse(tcpStillOn("tcp 127.0.0.1:41001 waiting", 41000))
        assertFalse(tcpStillOn("off", 41000))
        assertEquals(null, SerialRelay.coreLeftReason("tcp 127.0.0.1:41000 connected", 41000))
        assertEquals(null, IrRelay.coreLeftReason("tcp:41000 127.0.0.1:41000 waiting", 41000))
        assertEquals("port busy", SerialRelay.coreLeftReason("off port busy", 41000))
        assertEquals("Serial: Wait for a peer", CoreLink.Status("listen-local:5023", title = "Serial").text)
        val waiting = NetRelay.Status(BeamMode.Listen(5023), NetRelay.Phase.WAITING, listenAddresses = "127.0.0.1:5023")
        assertTrue(com.rm.frond.ui.portText(CoreLink.Status("listen-local:5023", title = "Serial"), waiting).startsWith("Waiting for a peer at 127.0.0.1:5023"))
        assertEquals("Modem", com.rm.frond.ui.portText(CoreLink.Status("modem", title = "Serial"), waiting))
    }

    @Test fun settingRoundTripsAndDefaultsOff() {
        assertEquals("off", MachineSettings().serial)
        val s = MachineSettings(serial = "link:aa11", infrared = "link:bb22")
        assertEquals("link:aa11", s.json().getString("serial"))
        assertEquals(s, MachineSettings.from(s.json()))
        // Settings from before, and the old LAN modes, are off.
        assertEquals("off", MachineSettings.from(JSONObject()).serial)
        for (v in listOf("tcp:5023", "listen:5033", "connect:10.0.2.2:5033", "link:", "link:local", "pty", ""))
            assertEquals(v, "off", MachineSettings.from(JSONObject().put("serial", v)).serial)
    }

    @Test fun modemChoice() {
        val s = MachineSettings(serial = "modem")
        assertEquals("modem", s.json().getString("serial"))
        assertEquals(s, MachineSettings.from(s.json()))
        // Only the serial port takes it.
        assertEquals("off", MachineSettings.from(JSONObject().put("infrared", "modem")).infrared)
        val paired = listOf("aa11" to "Desk")
        assertEquals(listOf("off", "modem", "link:aa11"), InfraredChoice.serialChoices("off", paired, true).map { it.first })
        assertEquals(listOf("off", "link:aa11"), InfraredChoice.serialChoices("off", paired, false).map { it.first })
        assertEquals("Modem", CoreLink.Status("modem", title = "Serial").text)
    }

    @Test fun localSyncIsOnlyOfferedOnSupportedSerialPorts() {
        val choice = InfraredChoice.SYNC_MANAGER
        val settings = MachineSettings(serial = choice)
        assertEquals(choice, MachineSettings.from(settings.json()).serial)
        assertEquals("Sync Manager", CoreLink.Status(choice, title = "Serial").text)
        assertEquals(listOf("off", choice), InfraredChoice.serialChoices("off", emptyList(), modem = false, sync = true).map { it.first })
        assertEquals(listOf("off"), InfraredChoice.serialChoices("off", emptyList(), modem = false).map { it.first })
    }

    @Test fun irHotSyncIsOnlyOfferedOnHotSyncDevicesWithInfrared() {
        val choice = InfraredChoice.SYNC_MANAGER
        assertEquals(choice, InfraredChoice.normaliseInfrared(choice))
        assertEquals(choice, MachineSettings.from(MachineSettings(infrared = choice).json()).infrared)
        val paired = listOf("aa11" to "Desk")
        assertEquals(listOf("off", "printer", choice, "link:aa11"),
            InfraredChoice.infraredChoices("off", paired, false, sync = true).map { it.first })
        assertEquals(listOf("off", "printer", "link:aa11"), InfraredChoice.infraredChoices("off", paired, false).map { it.first })
        assertEquals("Sync Manager", CoreLink.Status(choice, title = "Infrared").text)
        val iii = requireNotNull(Device.byId("palm-iii"))
        assertEquals(choice, MachineSettings(infrared = choice).forDevice(iii, Device.TX).infrared)
        val rx1950 = Device.entries.firstOrNull { SyncProtocol.forDevice(it) == SyncProtocol.ACTIVE_SYNC && it.infrared }
        if (rx1950 != null) assertEquals("off", MachineSettings(infrared = choice).forDevice(iii, rx1950).infrared)
    }

    @Test fun irHotSyncOnInfraredOnlyBoards() {
        // The Zire 72 and TG50 have no cradle HotSync in Frond, but sync over infrared from the HotSync app.
        val tg50 = requireNotNull(Device.byId("sony-clie-tg50"))
        for (device in listOf(Device.ZIRE72, tg50)) {
            assertEquals(device.id, SyncProtocol.HOT_SYNC, SyncProtocol.forDevice(device))
            assertEquals(device.id, false, SyncProtocol.cradleHotSync(device))
            assertEquals(device.id, false, SyncProtocol.startsFromBar(device))
            assertEquals(device.id, false, device.supportsNetworkHotSync())
            assertEquals(device.id, true, InfraredChoice.offerIrSync(device, MachineSettings()))
        }
        assertEquals(true, SyncProtocol.cradleHotSync(Device.TX) && SyncProtocol.startsFromBar(Device.TX))
        // The Dana's ROM has no IR connection for HotSync.
        assertEquals(null, SyncProtocol.forDevice(requireNotNull(Device.byId("alphasmart-dana"))))
        val choice = InfraredChoice.SYNC_MANAGER
        assertEquals(choice, MachineSettings(infrared = choice).forDevice(Device.TX, Device.ZIRE72).infrared)
        // Serial Sync Manager stays on cradle HotSync devices.
        assertEquals("off", MachineSettings(serial = choice).forDevice(Device.TX, tg50).serial)
        assertEquals(choice, MachineSettings(serial = choice).forDevice(Device.TX, Device.E2).serial)
    }

    @Test fun networkHotSyncOnPilotUpgradeCards() {
        for (id in listOf("pilot-1000", "pilot-5000", "pilot-personal", "pilot-professional")) {
            assertEquals(id, false, requireNotNull(Device.byId(id)).supportsNetworkHotSync())
        }
        for (id in listOf("pilot-2mb-upgrade", "pilot-original-2mb-upgrade")) {
            assertEquals(id, true, requireNotNull(Device.byId(id)).supportsNetworkHotSync())
        }
    }

    @Test fun directPppAndKeyboardFollowTheRom() {
        for (id in listOf("pilot-1000", "pilot-5000", "pilot-personal")) assertEquals(id, false, requireNotNull(Device.byId(id)).directPpp)
        for (id in listOf("pilot-professional", "pilot-2mb-upgrade", "pilot-original-2mb-upgrade", "palm-iii")) {
            assertEquals(id, true, requireNotNull(Device.byId(id)).directPpp)
        }
        for (id in listOf("pilot-2mb-upgrade", "pilot-original-2mb-upgrade")) assertEquals(id, true, requireNotNull(Device.byId(id)).serialKeyboard)
    }

    @Test fun pppFallsBackToOffOnAPilotWithoutNetLib() {
        val iii = requireNotNull(Device.byId("palm-iii"))
        val personal = requireNotNull(Device.byId("pilot-personal"))
        assertEquals(InfraredChoice.OFF, MachineSettings(serial = InfraredChoice.PPP).forDevice(iii, personal).serial)
        assertEquals(InfraredChoice.PPP, MachineSettings(serial = InfraredChoice.PPP).forDevice(personal, iii).serial)
    }

    @Test fun irHotSyncFollowsTheRomTheMachineLastRan() {
        val iii = requireNotNull(Device.byId("palm-iii"))
        assertEquals(true, InfraredChoice.offerIrSync(iii, MachineSettings()))
        assertEquals(true, InfraredChoice.offerIrSync(iii, MachineSettings(irSync = true)))
        assertEquals(false, InfraredChoice.offerIrSync(iii, MachineSettings(irSync = false)))
        for (value in listOf(null, true, false)) {
            val s = MachineSettings(irSync = value)
            assertEquals(s, MachineSettings.from(s.json()))
        }
        assertEquals(false, MachineSettings().json().has("irSync"))
        // Another device's ROM isn't known yet.
        val iiix = requireNotNull(Device.byId("palm-iiix"))
        assertEquals(null, MachineSettings(irSync = false).forDevice(iii, iiix).irSync)
        assertEquals(false, MachineSettings(irSync = false).forDevice(iii, iii).irSync)
    }

    @Test fun portableKeyboardIsOnlyOfferedWhereTheDeviceTakesIt() {
        val keyboard = InfraredChoice.KEYBOARD
        assertEquals(keyboard, MachineSettings.from(MachineSettings(serial = keyboard).json()).serial)
        assertEquals("off", InfraredChoice.normaliseInfrared(keyboard))
        val iii = requireNotNull(Device.byId("palm-iii"))
        val iiix = requireNotNull(Device.byId("palm-iiix"))
        assertEquals(true, iii.serialKeyboard && iiix.serialKeyboard)
        assertEquals(keyboard, MachineSettings(serial = keyboard).forDevice(iii, iiix).serial)
        assertEquals("off", MachineSettings(serial = keyboard).forDevice(iiix, Device.TX).serial)
        assertEquals(listOf("off", keyboard), InfraredChoice.serialChoices("off", emptyList(), modem = false, keyboard = true).map { it.first })
        assertEquals("Keyboard: ready", CoreLink.Status(keyboard, title = "Serial", native = "keyboard ready").text)
        assertEquals("Keyboard: low power", CoreLink.Status(keyboard, title = "Serial", native = "keyboard low-power").text)
    }

    @Test fun directPppIsOnlyOfferedOnSupportedSerialPorts() {
        val ppp = InfraredChoice.PPP
        assertEquals(ppp, MachineSettings.from(MachineSettings(serial = ppp).json()).serial)
        val iiix = requireNotNull(Device.byId("palm-iiix"))
        assertEquals("off", MachineSettings(serial = ppp).forDevice(iiix, Device.TX).serial)
        assertEquals("off", InfraredChoice.normaliseInfrared(ppp))
        assertEquals(listOf("off", ppp), InfraredChoice.serialChoices("off", emptyList(), modem = false, ppp = true).map { it.first })
        assertEquals("Direct PPP: online", CoreLink.Status(ppp, title = "Serial", native = "ppp online").text)
        assertEquals("Modem: online at 33600",
            CoreLink.Status("modem", title = "Serial", native = "modem online 33600; hotsync sync waiting modem").text)
    }

    @Test fun bluetoothPhoneUsesTheLocalRadioAndKeepsItsOwnSetting() {
        val phone = BluetoothChoice.PHONE
        assertEquals(phone, MachineSettings.from(MachineSettings(bluetooth = phone).json()).bluetooth)
        assertEquals(BluetoothChoice.RADIO, BluetoothChoice.active(phone, emptyList()))
        assertEquals(phone to "Mobile phone", BluetoothChoice.choices("off", emptyList()).last())
        assertEquals("Mobile phone: online at 33600",
            BluetoothLink.Status(choice = phone, active = true, phone = "online 33600").text)
    }

    @Test fun phoneChoice() {
        val s = MachineSettings(infrared = "phone")
        assertEquals("phone", s.json().getString("infrared"))
        assertEquals(s, MachineSettings.from(s.json()))
        // Only the infrared port takes it.
        assertEquals("off", MachineSettings.from(JSONObject().put("serial", "phone")).serial)
        val paired = listOf("aa11" to "Desk")
        assertEquals(listOf("off", "phone", "printer", "link:aa11"), InfraredChoice.infraredChoices("off", paired, true).map { it.first })
        assertEquals(listOf("off", "printer", "link:aa11"), InfraredChoice.infraredChoices("off", paired, false).map { it.first })
        assertEquals(listOf("off", "link:aa11"), InfraredChoice.infraredChoices("off", paired, false, false).map { it.first })
        assertEquals("Mobile phone", CoreLink.Status("phone", title = "Infrared").text)
    }

    @Test fun printerChoice() {
        val s = MachineSettings(infrared = "printer")
        assertEquals("printer", s.json().getString("infrared"))
        assertEquals(s, MachineSettings.from(s.json()))
        // Only the infrared port takes it.
        assertEquals("off", MachineSettings.from(JSONObject().put("serial", "printer")).serial)
        assertEquals("off", MachineSettings.from(JSONObject().put("bluetooth", "printer")).bluetooth)
        assertEquals("Printer", CoreLink.Status("printer", title = "Infrared").text)
    }

    @Test fun statusLine() {
        assertEquals("Off", CoreLink.Status(title = "Serial").text)
        assertEquals("Serial: Unknown connection", CoreLink.Status("link:cc33", title = "Serial").text)
        assertEquals("Serial: connecting", CoreLink.Status("link:aa11", active = true, title = "Serial").text)
        fun joined(far: String) = CoreLink.Status("link:aa11", active = true, title = "Serial",
            ir = LinkWire.IrStatus("joined", "Desk", machine = "Palm TX", far = far)).text
        assertEquals("Serial: Desk, joined to Palm TX", joined("running"))
        assertEquals("Serial: Desk, port closed", joined("asleep"))
        assertEquals("Serial: Desk, device paused", joined("paused"))
        assertEquals("Serial: waiting for a machine on Desk", LinkWire.channelText("Serial", LinkWire.IrStatus("waiting", "Desk")))
        assertEquals("Serial on Desk is in use by Palm E2", LinkWire.channelText("Serial", LinkWire.IrStatus("busy", "Desk", busyBy = "Palm E2")))
        // Infrared keeps its own words.
        assertEquals("Infrared: Desk, device asleep", LinkWire.irText(LinkWire.IrStatus("joined", "Desk", far = "asleep")))
        assertEquals("Serial", SerialLink.status.value.title)
        assertEquals("Infrared", IrLink.status.value.title)
    }
}
