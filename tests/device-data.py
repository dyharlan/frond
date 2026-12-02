#!/usr/bin/env python3
"""Device inventory export and frontend recipe regressions, without private firmware."""
import copy
import importlib.util
import json
import re
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import palm_boot

spec = importlib.util.spec_from_file_location('generate_device_data', ROOT / 'tools/generate-device-data.py')
generator = importlib.util.module_from_spec(spec)
spec.loader.exec_module(generator)


class DeviceDataTest(unittest.TestCase):
    def test_new_available_profile_reaches_both_exports(self):
        inventory = json.loads((ROOT / 'tools/device-profiles.json').read_text())
        added = copy.deepcopy(inventory['profiles'][1])
        added.update(name='test-fixture', display_name='Fixture', nor_bytes=123456, hal_id=0x11223344)
        inventory['profiles'].append(added)
        outputs = generator.outputs(inventory)
        exported = json.loads(next(data for path, data in outputs.items() if path.suffix == '.json'))
        self.assertEqual(exported['profiles'][-1]['hal_id'], 0x11223344)
        kotlin = next(data for path, data in outputs.items() if path.suffix == '.kt')
        self.assertIn('id = "test-fixture"', kotlin)
        self.assertIn('norSize = 123456L', kotlin)
        added['available'] = False
        kotlin = next(data for path, data in generator.outputs(inventory).items() if path.suffix == '.kt')
        self.assertNotIn('test-fixture', kotlin)

    def test_zodiac_inventory(self):
        inventory = json.loads((ROOT / 'tools/device-profiles.json').read_text())
        profile = next(p for p in inventory['profiles'] if p['name'] == 'tapwave-zodiac-2')
        self.assertEqual(profile['status'], 'experimental-desktop')
        self.assertEqual(profile['cohort'], 'zodiac-nor')
        self.assertEqual(profile['nor_bytes'], 8192000)
        self.assertEqual((profile['company_id'], profile['hal_id']), (0x54707776, 0x4d583161))
        self.assertEqual((profile['width'], profile['height']), (480, 320))
        self.assertEqual(profile['default_display_mode'], 10)
        self.assertTrue(profile['available'] and profile['runner_eligible'])
        # Done so far: the screen, pen, buttons, stick, sound, serial, USB, infrared, Bluetooth and an SD card in slot 1,
        # up to 2 GB.
        self.assertTrue(profile['sound'] and profile['serial'] and profile['usb'] and profile['infrared'] and
                        profile['bluetooth'])
        for key in ('runs_68k', 'network', 'microphone'):
            self.assertFalse(profile[key], key)
        self.assertTrue(profile['sd_slot'])
        self.assertEqual((profile['sd_min_bytes'], profile['sd_max_bytes']), (32 << 20, 2048 << 20))
        # The Android app lists the Zodiac.
        self.assertNotIn('tapwave-zodiac-2', generator.DESKTOP_ONLY)
        for kotlin in (next(data for path, data in generator.outputs(inventory).items() if path.suffix == '.kt'),
                       (ROOT / 'android/app/src/main/kotlin/com/rm/frond/DeviceInventory.kt').read_text()):
            self.assertIn('id = "tapwave-zodiac-2"', kotlin)
            self.assertIn('id = "tapwave-zodiac-1"', kotlin)
            self.assertIn('id = "sony-clie-tg50"', kotlin)
        self.assertEqual(profile['setup'], '')
        first = next(p for p in inventory['profiles'] if p['name'] == 'tapwave-zodiac-1')
        self.assertEqual((first['ram_min_bytes'], first['ram_max_bytes']), (32 << 20, 32 << 20))
        self.assertTrue(first['available'] and first['runner_eligible'])
        self.assertEqual(first['storage_slots'], profile['storage_slots'])
        self.assertEqual((first['company_id'], first['hal_id']), (profile['company_id'], profile['hal_id']))
        self.assertLess(inventory['profiles'].index(profile), inventory['profiles'].index(first))

    def test_rx1950_inventory(self):
        inventory = json.loads((ROOT / 'tools/device-profiles.json').read_text())
        profile = next(p for p in inventory['profiles'] if p['name'] == 'hp-ipaq-rx1950')
        self.assertTrue(profile['available'])
        self.assertEqual(profile['buttons'], 'app1|app2|app3|app4|up|down|left|right|centre|power')
        # The Android app lists the rx1950, and checks its two files by the hashes the core has.
        self.assertNotIn('hp-ipaq-rx1950', generator.DESKTOP_ONLY)
        for kotlin in (next(data for path, data in generator.outputs(inventory).items() if path.suffix == '.kt'),
                       (ROOT / 'android/app/src/main/kotlin/com/rm/frond/DeviceInventory.kt').read_text()):
            self.assertIn('id = "hp-ipaq-rx1950"', kotlin)
        header = (ROOT / 'core/src/common/device_profile5.h').read_text()
        firmware = (ROOT / 'android/app/src/main/kotlin/com/rm/frond/Firmware.kt').read_text()
        for name in ('rx1950Cebl5', 'rx1950Ceos5'):
            match = re.search(name + r'\{\s*"[^"]+", (\d+), "([0-9a-f]{64})"', header)
            self.assertIsNotNone(match, name)
            self.assertIn(f'{match.group(1)}L, "{match.group(2)}"', firmware)
        # The OS image layout Firmware.kt checks is the one rx1950NandImage lays out.
        image = (ROOT / 'core/src/uarm/uarm/rx1950_nand_image.cpp').read_text()
        self.assertIn('nbfHeader = 0xa5a, nbfSector = 512 + 8', image)
        self.assertIn('reservedBlocks = 21', image)
        self.assertIn('NBF_HEADER = 0xa5aL', firmware)
        self.assertIn('NBF_SECTOR = 520L', firmware)
        self.assertIn('NBF_MAX_SECTORS = (4096L - 21) * 32', firmware)

    def test_dana_independent_native_card_inventory(self):
        profiles = json.loads((ROOT / 'tools/device-profiles.json').read_text())['profiles']
        dana = next(p for p in profiles if p['name'] == 'alphasmart-dana')
        self.assertEqual([s['id'] for s in dana['storage_slots']], [0, 2])
        self.assertEqual([s['label'] for s in dana['storage_slots']], [1, 2])
        for slot in dana['storage_slots']:
            self.assertEqual(slot['kind'], 'sd')
            sd, mmc = slot['media_families']
            self.assertEqual(sd['family'], 'sdsc')
            self.assertEqual((sd['min_bytes'], sd['max_bytes']), (32 << 20, 2048 << 20))
            self.assertEqual(mmc['family'], 'legacy-mmc-spi')
            self.assertEqual(mmc['csd_format'], 'mmc-1.2-spec-3.3')
            self.assertEqual(mmc['runtime_sizes_bytes'], [n << 20 for n in (32, 64, 128, 256)])
            for family in (sd, mmc):
                self.assertEqual(family['block_bytes'], 512)
                self.assertEqual(family['size_rule'], 'legacy-csd-fixed-512')
                self.assertEqual(family['guest_qualified_sizes_bytes'], [32 << 20])
        wireless = next(p for p in profiles if p['name'] == 'alphasmart-dana-wireless')
        self.assertEqual(wireless['storage_slots'], dana['storage_slots'])
        for p in profiles:
            if p['cohort'] == 'zodiac-nor':
                # The Zodiac's second slot is native: no linked card files.
                self.assertEqual([s['id'] for s in p['storage_slots']], [0, 2])
            elif p is not dana and p is not wireless:
                self.assertNotIn(2, [s['id'] for s in p['storage_slots']])

    def test_dana_frontend_uses_independent_storage_metadata(self):
        inventory = json.loads((ROOT / 'tools/device-profiles.json').read_text())
        dana = next(p for p in inventory['profiles'] if p['name'] == 'alphasmart-dana')
        self.assertEqual(dana['status'], 'experimental-desktop')
        self.assertEqual((dana['width'], dana['height']), (560, 160))
        self.assertTrue(dana['sd_slot'])
        self.assertTrue(dana['keyboard'])
        self.assertTrue(dana['sound'])
        self.assertTrue(dana['infrared'])
        self.assertTrue(dana['available'])
        self.assertTrue(dana['usb_printer'])
        self.assertTrue(dana['usb_wifi'])
        self.assertEqual([p['name'] for p in inventory['profiles'] if p.get('usb_wifi')], ['alphasmart-dana'])
        self.assertEqual([p['name'] for p in inventory['profiles'] if p.get('built_in_wifi')], ['alphasmart-dana-wireless'])
        self.assertFalse(dana['built_in_wifi'])
        for key in ('runner_eligible', 'usb', 'network', 'serial', 'bluetooth', 'microphone'):
            self.assertFalse(dana[key], key)
        kotlin = next(data for path, data in generator.outputs(inventory).items() if path.suffix == '.kt')
        self.assertIn('id = "alphasmart-dana"', kotlin)
        self.assertIn('StorageSlot(2, 2, "sd"', kotlin)
        self.assertIn('CardFamily("legacy-mmc-spi"', kotlin)
        self.assertNotIn('alphasmart-dana', palm_boot.DEVICES)
        self.assertIn('alphasmart-dana', palm_boot.DEVICES_68K)
        self.assertTrue(dana['runs_68k'])

    def test_dana_wireless_offered(self):
        inventory = json.loads((ROOT / 'tools/device-profiles.json').read_text())
        dana = next(p for p in inventory['profiles'] if p['name'] == 'alphasmart-dana')
        wireless = next(p for p in inventory['profiles'] if p['name'] == 'alphasmart-dana-wireless')
        self.assertEqual(wireless['display_name'], 'AlphaSmart Dana Wireless')
        self.assertEqual((wireless['ram_min_bytes'], wireless['ram_max_bytes']), (16 << 20, 16 << 20))
        self.assertTrue(wireless['built_in_wifi'] and wireless['usb_printer'] and wireless['runs_68k'])
        self.assertTrue(wireless['available'])
        self.assertFalse(wireless['usb_wifi'] or wireless['runner_eligible'])
        for key in ('nor_bytes', 'company_id', 'hal_id', 'width', 'height', 'setup', 'launcher', 'keyboard',
                    'infrared', 'sound', 'sd_slot', 'default_display_mode'):
            self.assertEqual(wireless[key], dana[key], key)
        kotlin = next(data for path, data in generator.outputs(inventory).items() if path.suffix == '.kt')
        self.assertIn('id = "alphasmart-dana-wireless"', kotlin)
        self.assertIn('builtInWifi = true', kotlin)
        self.assertIn('alphasmart-dana-wireless', palm_boot.DEVICES_68K)

    def test_sd_bounds(self):
        profiles = {p['name']: p for p in json.loads((ROOT / 'tools/device-profiles.json').read_text())['profiles']}
        mib = 1 << 20
        self.assertEqual(profiles['palm-tx']['sd_max_bytes'], 2048 * mib)
        self.assertEqual(profiles['palm-zire-72']['sd_max_bytes'], 2048 * mib)
        self.assertEqual(profiles['palm-e2']['sd_max_bytes'], 1024 * mib)
        self.assertEqual(profiles['palm-e2']['sd_min_bytes'], 512)
        kotlin = (ROOT / 'android/app/src/main/kotlin/com/rm/frond/DeviceInventory.kt').read_text()
        self.assertIn('sdMax = 2147483648L', kotlin)
        self.assertIn('sdMax = 1073741824L', kotlin)

    def test_e3_generated_capabilities_and_geometry(self):
        profiles = {p['name']: p for p in json.loads((ROOT / 'tools/device-profiles.json').read_text())['profiles']}
        e3 = profiles['palm-e2-franken']
        self.assertTrue(e3['available'])
        self.assertEqual(e3['display_name'], 'Tungsten E3')
        self.assertEqual((e3['width'], e3['height'], e3['silkscreen_height']), (320, 480, 0))
        self.assertEqual(e3['setup'], 'e3')
        self.assertEqual(e3['launcher'], 'e3-stock')
        self.assertEqual(e3['nor_bytes'], 8 << 20)
        self.assertEqual(e3['raw_nand_bytes'], 34603008)
        self.assertFalse(e3['explicit_raw_nand'])
        self.assertEqual(e3['fast_audio_md5'], 'a79f98bddd50c61e7eb89eee46eb81bd')
        self.assertNotEqual(e3['fast_audio_md5'], profiles['palm-e2']['fast_audio_md5'])
        self.assertNotIn('power', e3['buttons'].split('|'))
        for key in ('sound', 'serial', 'usb', 'keyboard', 'infrared', 'hot_sync_button'):
            self.assertTrue(e3[key], key)
        # The ROM has no Bluetooth stack, and its Fake Net Library links to BtLib, so no network either.
        for key in ('bluetooth', 'ir_phone', 'modem', 'network'):
            self.assertFalse(e3[key], key)
        for name in ('palm-tx', 'palm-e2', 'palm-iiix', 'tapwave-zodiac-2'):
            self.assertTrue(profiles[name]['hot_sync_button'], name)
        for name in ('palm-zire-72', 'sony-clie-tg50', 'repalm'):
            self.assertFalse(profiles[name]['hot_sync_button'], name)
        for name, has in (('palm-zire-72', True), ('sony-clie-tg50', True), ('hp-ipaq-rx1950', True), ('palm-tx', False), ('palm-e2', False)):
            self.assertEqual(profiles[name]['voice_key'], has, name)
        kotlin = (ROOT / 'android/app/src/main/kotlin/com/rm/frond/DeviceInventory.kt').read_text()
        self.assertIn('id = "palm-e2-franken"', kotlin)
        self.assertIn('hotSyncButton = true', kotlin)

    def test_e2_denvfs_is_additive_firmware_metadata(self):
        inventory = json.loads((ROOT / 'tools/device-profiles.json').read_text())
        profiles = {p['name']: p for p in inventory['profiles']}
        e2 = profiles['palm-e2']
        self.assertEqual(e2['nor_bytes'], 8 << 20)
        self.assertEqual(e2['fast_audio_md5'], '2a9faf69b43ba590cfb9ba78e4eef11c')
        self.assertFalse(e2['explicit_raw_nand'])
        variant, = e2['firmware_variants']
        self.assertEqual(variant['id'], 'e2-denvfs')
        self.assertEqual((variant['nor_bytes'], variant['header_offset']), (6 << 20, 0x20000))
        self.assertEqual((variant['card_name'], variant['manufacturer']), ('rePalm', 'Dmitry.GR'))
        self.assertEqual((variant['company_id'], variant['hal_id']), (e2['company_id'], e2['hal_id']))
        self.assertTrue(variant['card_ends_at_eof'])
        self.assertFalse(variant['power_supported'])
        self.assertIn('power', e2['buttons'].split('|'))
        self.assertEqual(variant['fast_audio_md5'], 'c2d90f775b1737de5bcd11634bf51d7d')
        self.assertTrue(all(not p['firmware_variants'] for p in inventory['profiles'] if p['name'] != 'palm-e2'))
        kotlin = next(data for path, data in generator.outputs(inventory).items() if path.suffix == '.kt')
        self.assertIn('firmwareVariants = listOf(', kotlin)
        self.assertIn('id = "e2-denvfs"', kotlin)
        self.assertIn('norSize = 6291456L', kotlin)

    def test_memory_stick_sizes(self):
        profiles = {p['name']: p for p in json.loads((ROOT / 'tools/device-profiles.json').read_text())['profiles']}
        self.assertEqual(profiles['sony-clie-tg50']['ms_sizes_mb'], [4, 8, 16, 32, 64, 128])
        self.assertEqual(profiles['palm-tx']['ms_sizes_mb'], [])
        kotlin = (ROOT / 'android/app/src/main/kotlin/com/rm/frond/DeviceInventory.kt').read_text()
        self.assertIn('msSizes = listOf(4, 8, 16, 32, 64, 128)', kotlin)

    def test_available_profiles_have_measured_recipes(self):
        self.assertEqual(list(palm_boot.DEVICES), ['palm-tx', 'palm-e2', 'palm-e2-franken', 'repalm', 'palm-zire-31', 'palm-z22', 'palm-zire-72', 'sony-clie-tg50', 'tapwave-zodiac-2', 'tapwave-zodiac-1'])
        for name, p in palm_boot.DEVICES.items():
            # The Zodiac runs with nothing injected, so it has no setup recipe.
            if not p['available'] or p['cohort'] == 'zodiac-nor':
                continue
            self.assertIn(p['setup'], palm_boot.SETUP_RECIPES, name)
            self.assertIn(p['launcher'], palm_boot.LAUNCHER_CHECKS, name)
            self.assertEqual(p['input_height'], p['height'] + p['silkscreen_height'])
            self.assertEqual(len(p['app_names'].split('|')), 4)
            self.assertEqual(len(set(p['buttons'].split('|'))), len(p['buttons'].split('|')))
        self.assertIn('sony-clie-tg50', palm_boot.DEVICES)

    def test_socket_runners_use_frontend_inventory(self):
        spec = importlib.util.spec_from_file_location('frond_run_inventory', ROOT / 'tools/frond-run.py')
        runner = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runner)
        self.assertEqual(list(runner.DEVICES), ['palm-tx', 'palm-e2', 'palm-e2-franken', 'palm-zire-31', 'palm-z22', 'palm-zire-72', 'sony-clie-tg50', 'tapwave-zodiac-2', 'tapwave-zodiac-1'])
        choices = next(action.choices for action in runner.parser()._actions if action.dest == 'device')
        self.assertEqual(list(choices), [name for name in palm_boot.FRONTEND_DEVICES if name not in palm_boot.DEVICES_68K and name not in palm_boot.DEVICES_EPOC and name != 'hp-ipaq-rx1950'])
        self.assertIn('palm-iiix', palm_boot.FRONTEND_DEVICES)
        self.assertNotIn('palm-iiix', runner.DEVICES)
        for name in ('repalm',):
            self.assertIn(name, palm_boot.DEVICES)
            self.assertNotIn(name, runner.DEVICES)
        spec = importlib.util.spec_from_file_location('compatibility_inventory', ROOT / 'tools/app-compatibility.py')
        matrix = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(matrix)
        self.assertEqual(matrix.runner.DEVICES, runner.DEVICES)

    def test_install_refresh_uses_available_arm_profiles_and_home_controls(self):
        spec = importlib.util.spec_from_file_location('frond_arm_install_inventory', ROOT / 'tests/frond-arm-install.py')
        refresh = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(refresh)
        self.assertEqual(refresh.DEVICES, tuple(name for name in palm_boot.FRONTEND_DEVICES if name in palm_boot.DEVICES) +
                         tuple(refresh.VARIANTS))
        self.assertIn('palm-e2-franken', refresh.DEVICES)
        self.assertIn('palm-e2-denvfs', refresh.DEVICES)
        self.assertNotIn('palm-iiix', refresh.DEVICES)
        for name in ('palm-e2', 'palm-e2-franken', 'palm-zire-72', 'sony-clie-tg50'):
            core = Mock()
            device = refresh.Device(name)
            device.reopen(core, ROOT)
            if device.profile['home_key']:
                core.key.assert_called_once_with(ROOT, 'home-key')
            else:
                core.tap.assert_called_once_with(ROOT, device.profile['home_x'], device.profile['home_y'])

    def test_staged_runner_is_independent_of_frontend(self):
        staged = dict(palm_boot.PROFILES[0], name='staged-fixture', available=False,
                      runner_eligible=True, sound=False)
        inventory = {'profiles': [staged]}
        kotlin = next(data for path, data in generator.outputs(inventory).items() if path.suffix == '.kt')
        self.assertNotIn('staged-fixture', kotlin)
        self.assertIn('staged-fixture', palm_boot.runner_devices([staged]))
        self.assertNotIn('staged-fixture', palm_boot.frontend_devices([staged]))
        self.assertIn('staged-fixture', palm_boot.frontend_devices([dict(staged, available=True)]))
        self.assertNotIn('staged-fixture', palm_boot.runner_devices([dict(staged, runner_eligible=False)]))
        # Android runs an available DragonBall device in its 68k runner; its ROM has no one size.
        dragonball = dict(staged, name='dragonball-fixture', available=True, runs_68k=True, nor_bytes=None)
        kotlin = next(data for path, data in generator.outputs({'profiles': [dragonball]}).items() if path.suffix == '.kt')
        self.assertIn('dragonball-fixture', kotlin)
        self.assertIn('runs68k = true', kotlin)
        self.assertIn('norSize = 0L', kotlin)
        self.assertIn('dragonball-fixture', palm_boot.frontend_devices([dragonball]))
        for p in palm_boot.PROFILES:
            if p['device_type'] < 0:
                self.assertFalse(p['runner_eligible'])

    def test_e2_launcher_uses_measured_upper_wallpaper(self):
        blank = [bytes([255, 255, 255, 255]) * 320 for _ in range(320)]
        launcher = blank.copy()
        for y in range(40, 144):
            launcher[y] = bytes([100, 160, 220, 255]) * 320
        check = palm_boot.launcher_check('palm-e2')
        self.assertFalse(check(None))
        self.assertFalse(check(blank))
        self.assertTrue(check(launcher))
        self.assertFalse(palm_boot.launcher_check('palm-tx')(launcher))
        self.assertFalse(palm_boot.launcher_check('palm-zire-72')(launcher))

    def test_calibration_check_rejects_blank_frames(self):
        blank = [bytes([255, 255, 255, 255]) * 320 for _ in range(320)]
        self.assertFalse(palm_boot.calibration_target(None, 291, 292))
        self.assertFalse(palm_boot.calibration_target(blank, 291, 292))
        red = [bytearray(row) for row in blank]
        for x in range(282, 301):
            for y in range(283, 302):
                red[y][4*x:4*x+3] = bytes([220, 20, 20])
        self.assertTrue(palm_boot.calibration_target(red, 291, 292))
        self.assertFalse(palm_boot.calibration_target(red, 27, 27))

    def test_stock_launcher_needs_status_and_icon_grid(self):
        blank = [bytes([255, 255, 255, 255]) * 320 for _ in range(320)]
        self.assertFalse(palm_boot.stock_launcher(None))
        self.assertFalse(palm_boot.stock_launcher(blank))
        rows = [bytearray(row) for row in blank]
        for x in range(312):
            rows[26][4*x:4*x+3] = bytes([0, 96, 192])
        for y in range(6, 20):
            for x in range(300, 305):
                rows[y][4*x:4*x+3] = bytes([0, 0, 0])
        self.assertFalse(palm_boot.stock_launcher(rows))
        for left in (16, 120, 220):
            for top in (40, 110, 182, 254):
                for y in range(top, top+20):
                    for x in range(left, left+20):
                        rows[y][4*x:4*x+3] = bytes([0, 96, 192])
        self.assertTrue(palm_boot.stock_launcher(rows))
        self.assertTrue(palm_boot.launcher_check('palm-e2')(rows))

    def test_unqualified_recipe_sends_no_input(self):
        core = Mock()
        palm_boot.DEVICES['test-fixture'] = {'setup': 'unqualified'}
        try:
            with self.assertRaisesRegex(ValueError, 'No qualified setup recipe'):
                palm_boot.setup_device('test-fixture', core, ROOT)
            self.assertEqual(core.mock_calls, [])
        finally:
            del palm_boot.DEVICES['test-fixture']


if __name__ == '__main__':
    unittest.main()
