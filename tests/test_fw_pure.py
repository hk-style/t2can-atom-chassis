#!/usr/bin/env python3
"""Host-side pure-function tests for t2can-atom-chassis (1.0.7).

The firmware's decision logic lives in atom-chassis-fw/fw_pure.h (plain C++,
no Arduino/FreeRTOS).  These tests do two things:
  1. Behaviour: a Python reference implementation of the same specification
     is exercised at boundaries (clock wrap, counter wrap, 24/25/26 ms,
     brake freshness, gate switches, cooldowns, fail-closed ordering).
  2. Contract: the C header is parsed to assert constants, function presence
     and transformation ordering, so the firmware cannot silently drift away
     from the tested spec.

Run:  python tests/test_fw_pure.py
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PURE_H = ROOT / "atom-chassis-fw" / "fw_pure.h"
CONFIG_H = ROOT / "atom-chassis-fw" / "config.h"

U32 = 0xFFFFFFFF


def fresh(now, ms, window):
    """uint32 millis() wrap-safe freshness, ms==0 means 'never seen'."""
    return ms != 0 and ((now - ms) & U32) < window


def additive_checksum(can_id, d):
    return (((can_id >> 8) & 0xFF) + (can_id & 0xFF) + sum(d[:7])) & 0xFF


def bump_counter(b6):
    return (b6 & 0x0F) | ((((b6 >> 4) + 1) & 0x0F) << 4)


def ap_active(state, ms, now, w):
    return 3 <= state <= 6 and fresh(now, ms, w)


def ap_noa(state, ms, now, w):
    return state == 5 and fresh(now, ms, w)


def in_window(now, since, w):
    return ((now - since) & U32) < w


def hands_on_target(ho, v82):
    return ho == 4 if v82 else 2 <= ho <= 4


def tlssc_restore_byte(b0):
    return (b0 & 0xC0) | 0x1B


def das_transform(out, do_tsl9, in_win, v82, do_isa):
    """Returns (modified, out, ho_mod, isa_mod)."""
    out = list(out)
    mod = 0
    ho = (out[5] >> 2) & 0x0F
    if do_tsl9 and in_win and hands_on_target(ho, v82):
        out[5] = (out[5] & ~0x3C) | (1 << 2)
        mod |= 1
    if do_isa and not (out[1] & 0x20):
        out[1] |= 0x20
        mod |= 2
    if mod:
        out[6] = bump_counter(out[6])
        out[7] = additive_checksum(0x399, out)
    return bool(mod), out, bool(mod & 1), bool(mod & 2)


# Block reasons mirror the FwBlockWhy enum order (1.0.4).
NONE, DISABLED, DRIVER, BUS, FRESH, BRAKE, ADMIN = range(7)
ECHO, REPLAY = 0, 1


def brake_state(b3):
    """0x145 ESP_status byte3 bits5..6: 1=released, 2=applied, 0/3=invalid."""
    return (b3 >> 5) & 0x03


def brake_source_blocking(st, now, ms, fresh_ms):
    """st==0 means the source was never observed; all else must be fresh+released."""
    if st == 0:
        return False
    if st == 1 and fresh(now, ms, fresh_ms):
        return False
    return True


def admin_hold_state(b6):
    return b6 & 0x03


def mask(enable=True, bus=True, fresh=True, brake=True, admin=True):
    return dict(enable=enable, bus=bus, fresh=fresh, brake=brake, admin=admin)


ALL_ON = mask()


def tx_block_reason(g, m, cls, fresh_ms, bus_live_ms, admin_cd):
    if not m["enable"]:
        return DISABLED
    if not g["driver_ready"] or not g["driver_normal"]:
        return DRIVER
    if m["bus"] and not fresh(g["now"], g["frame_rx_ms"], bus_live_ms):
        return BUS
    if m["fresh"] and cls == ECHO and not fresh(g["now"], g["frame_rx_ms"], fresh_ms):
        return FRESH
    if m["brake"] and g["brake_blocking"]:
        return BRAKE
    if m["admin"] and (g["admin_hold"] or fresh(g["now"], g["admin_ms"], admin_cd)):
        return ADMIN
    return NONE


def gate(now=10000, frame=10000, admin_ms=0, ready=True, normal=True,
         hold=False, brake_blocking=False, m=None):
    return dict(now=now, frame_rx_ms=frame, admin_ms=admin_ms,
                driver_ready=ready, driver_normal=normal,
                admin_hold=hold, brake_blocking=brake_blocking,
                m=m if m is not None else ALL_ON)


def why(g, cls=ECHO, fresh_ms=25, bus_live_ms=3000, admin_cd=3000, m=None):
    return tx_block_reason(g, m if m is not None else g["m"],
                           cls, fresh_ms, bus_live_ms, admin_cd)


def capability_available(count):
    return count != 0


# ── 1.0.6 运行时纪律：排空预算 / 任务心跳 / 睡车与僵死区分 ──
ACTIVE, SLEEP, WEDGED = 0, 1, 2


def drain_allowed(drained, budget):
    return drained < budget


def heartbeat_timed_out(now, hb_ms, timeout_ms):
    return hb_ms != 0 and ((now - hb_ms) & U32) >= timeout_ms


def supervisor_state(hb_dead, bus_fresh, ever_active, sleeping,
                     now, last_active_ms, quiet_ms):
    if hb_dead:
        return WEDGED
    if bus_fresh:
        return ACTIVE
    if not ever_active:
        return ACTIVE
    if sleeping:
        return SLEEP
    if last_active_ms != 0 and ((now - last_active_ms) & U32) >= quiet_ms:
        return SLEEP
    return ACTIVE


class TestChecksumAndCounter(unittest.TestCase):
    def test_0x399_checksum_matches_review_example(self):
        d = [0x04, 0, 0, 0, 0, 0x04, 0x20, 0]
        self.assertEqual(additive_checksum(0x399, d), 0xC4)

    def test_checksum_uses_id_high_and_low_bytes(self):
        d = [0] * 8
        self.assertEqual(additive_checksum(0x399, d), (0x03 + 0x99) & 0xFF)
        self.assertEqual(additive_checksum(0x331, d), (0x03 + 0x31) & 0xFF)

    def test_checksum_wraps_and_only_covers_0_to_6(self):
        d = [0xFF] * 7 + [0xAA]
        self.assertEqual(additive_checksum(0x399, d), (0x9C + 7 * 0xFF) & 0xFF)
        d2 = list(d)
        d2[7] = 0x00
        self.assertEqual(additive_checksum(0x399, d), additive_checksum(0x399, d2))

    def test_counter_increments_high_nibble_and_wraps(self):
        self.assertEqual(bump_counter(0x10), 0x20)
        self.assertEqual(bump_counter(0xF0), 0x00)
        self.assertEqual(bump_counter(0x2F), 0x3F)

    def test_counter_low_nibble_never_touched(self):
        for low in range(16):
            self.assertEqual(bump_counter(0x10 | low) & 0x0F, low)


class TestDasTransform(unittest.TestCase):
    def base(self):
        return [0x04, 0, 0, 0, 0, 0x10, 0x10, 0]

    def test_tsl9_hands_on_4_to_1_plus_counter_and_checksum(self):
        mod, out, ho, isa = das_transform(self.base(), True, True, False, False)
        self.assertTrue(mod and ho and not isa)
        self.assertEqual(out[5], 0x04)
        self.assertEqual(out[6], 0x20)
        self.assertEqual(out[7], additive_checksum(0x399, out))

    def test_no_modification_means_no_counter_no_checksum_rewrite(self):
        d = self.base()
        d[5] = 0x04
        d[7] = 0xDE
        mod, out, _, _ = das_transform(d, True, True, False, False)
        self.assertFalse(mod)
        self.assertEqual(out[6], 0x10)
        self.assertEqual(out[7], 0xDE)

    def test_extended_sequence_2_3_4_vs_v82_only_4(self):
        for ho in (2, 3, 4):
            d = self.base()
            d[5] = ho << 2
            self.assertTrue(das_transform(d, True, True, False, False)[2])
            self.assertEqual(das_transform(d, True, True, True, False)[2], ho == 4)

    def test_hands_on_0_1_5_are_never_targets(self):
        for ho in (0, 1, 5, 15):
            d = self.base()
            d[5] = ho << 2
            self.assertFalse(das_transform(d, True, True, False, False)[2])

    def test_outside_window_tsl9_does_nothing_but_isa_still_applies(self):
        d = self.base()
        mod, out, ho, isa = das_transform(d, True, False, False, True)
        self.assertTrue(mod and isa and not ho)
        self.assertEqual(out[1] & 0x20, 0x20)
        self.assertEqual(out[6], 0x20)
        self.assertEqual(out[7], additive_checksum(0x399, out))

    def test_both_modifications_share_one_counter_increment(self):
        _, out, ho, isa = das_transform(self.base(), True, True, False, True)
        self.assertTrue(ho and isa)
        self.assertEqual(out[6], 0x20)

    def test_isa_idempotent_when_bit_already_set(self):
        d = self.base()
        d[1] |= 0x20
        self.assertFalse(das_transform(d, False, True, False, True)[0])

    def test_checksum_valid_after_counter_wrap(self):
        d = self.base()
        d[6] = 0xF0
        _, out, _, _ = das_transform(d, True, True, False, False)
        self.assertEqual(out[6], 0x00)
        self.assertEqual(out[7], additive_checksum(0x399, out))


class TestFreshnessAndGates(unittest.TestCase):
    def test_fresh_boundaries_24_25_26_ms(self):
        self.assertTrue(fresh(10024, 10000, 25))
        self.assertFalse(fresh(10025, 10000, 25))
        self.assertFalse(fresh(10026, 10000, 25))

    def test_fresh_uint32_clock_wrap(self):
        self.assertTrue(fresh(10, U32 - 10, 25))
        self.assertFalse(fresh(30, U32 - 10, 25))
        self.assertTrue(((U32 - 10 + 40) & U32) == 29)

    def test_never_seen_is_not_fresh(self):
        self.assertFalse(fresh(10000, 0, 3000))
        self.assertEqual(why(gate(frame=0)), BUS)

    def test_ap_active_and_noa_state_ranges(self):
        self.assertTrue(ap_active(3, 10000, 10000, 1500))
        self.assertTrue(ap_active(6, 10000, 10000, 1500))
        self.assertFalse(ap_active(2, 10000, 10000, 1500))
        self.assertFalse(ap_active(7, 10000, 10000, 1500))
        self.assertTrue(ap_noa(5, 10000, 10000, 1500))
        self.assertFalse(ap_noa(4, 10000, 10000, 1500))
        self.assertFalse(ap_active(5, 10000, 11600, 1500))

    def test_window_and_tlssc_byte(self):
        self.assertTrue(in_window(11000, 1000, 12000))
        self.assertFalse(in_window(13000, 1000, 12000))
        self.assertEqual(tlssc_restore_byte(0xC0), 0xDB)
        self.assertEqual(tlssc_restore_byte(0x00), 0x1B)
        self.assertEqual(tlssc_restore_byte(0xFF), 0xDB)

    def test_capability_fail_closed(self):
        self.assertFalse(capability_available(0))
        self.assertTrue(capability_available(1))


class TestBrakeInterlock(unittest.TestCase):
    def test_0x145_byte3_bits_5_6_decoding(self):
        self.assertEqual(brake_state(0x00), 0)   # invalid
        self.assertEqual(brake_state(0x20), 1)   # released
        self.assertEqual(brake_state(0x40), 2)   # applied
        self.assertEqual(brake_state(0x60), 3)   # invalid
        self.assertEqual(brake_state(0x1F), 0)   # other bits ignored

    def test_never_observed_source_does_not_block(self):
        self.assertFalse(brake_source_blocking(0, 10000, 0, 250))

    def test_released_fresh_allows_stale_or_applied_blocks(self):
        self.assertFalse(brake_source_blocking(1, 10249, 10000, 250))
        self.assertTrue(brake_source_blocking(1, 10250, 10000, 250))   # 250 ms boundary
        self.assertTrue(brake_source_blocking(2, 10000, 10000, 250))
        self.assertTrue(brake_source_blocking(3, 10000, 10000, 250))

    def test_clock_wrap_in_brake_freshness(self):
        self.assertFalse(brake_source_blocking(1, 10, U32 - 10, 250))
        self.assertTrue(brake_source_blocking(1, 300, U32 - 10, 250))

    def test_brake_blocks_before_admin_and_respects_switch(self):
        g = gate(hold=True, brake_blocking=True)
        self.assertEqual(why(g), BRAKE)
        self.assertEqual(why(g, m=mask(brake=False)), ADMIN)
        self.assertEqual(why(g, m=mask(brake=False, admin=False)), NONE)


class TestAdminHold(unittest.TestCase):
    def test_admin_hold_state_is_low_two_bits(self):
        self.assertEqual(admin_hold_state(0x00), 0)
        self.assertEqual(admin_hold_state(0x01), 1)
        self.assertEqual(admin_hold_state(0x02), 2)
        self.assertEqual(admin_hold_state(0xFF), 3)

    def test_hold_active_and_3s_cooldown(self):
        self.assertEqual(why(gate(hold=True), REPLAY), ADMIN)
        self.assertEqual(why(gate(now=12000, frame=12000, admin_ms=10000), REPLAY), ADMIN)
        self.assertEqual(why(gate(now=13000, frame=13000, admin_ms=10000), REPLAY), NONE)


class TestGateSwitches(unittest.TestCase):
    def test_master_switch_has_top_priority(self):
        self.assertEqual(why(gate(m=mask(enable=False))), DISABLED)
        self.assertEqual(why(gate(ready=False, hold=True, brake_blocking=True,
                                 m=mask(enable=False))), DISABLED)

    def test_bus_switch_off_allows_stale_bus(self):
        self.assertEqual(why(gate(now=20000, frame=0)), BUS)
        self.assertEqual(why(gate(now=20000, frame=0, m=mask(bus=False)), REPLAY), NONE)

    def test_fresh_switch_off_allows_stale_echo_template(self):
        g = gate(now=12000, frame=10000)
        self.assertEqual(why(g), FRESH)
        self.assertEqual(why(g, m=mask(fresh=False)), NONE)

    def test_replay_never_checks_per_frame_freshness(self):
        g = gate(now=12000, frame=10000)
        self.assertEqual(why(g, REPLAY), NONE)
        self.assertEqual(why(gate(now=13000, frame=10000), REPLAY), BUS)

    def test_driver_gate_is_hardware_bottom_line(self):
        # driver has no switch: even with every switch off it still blocks
        self.assertEqual(why(gate(ready=False, m=mask(enable=True, bus=False,
                                                     fresh=False, brake=False,
                                                     admin=False))), DRIVER)
        self.assertEqual(why(gate(normal=False, m=mask(bus=False))), DRIVER)

    def test_switches_are_independent(self):
        g = gate(now=12000, frame=10000, hold=True, brake_blocking=True)
        self.assertEqual(why(g, m=mask(fresh=False)), BRAKE)
        self.assertEqual(why(g, m=mask(fresh=False, brake=False)), ADMIN)
        self.assertEqual(why(g, m=mask(fresh=False, brake=False, admin=False)), NONE)


class TestTxGateOrder(unittest.TestCase):
    def test_echo_allowed_only_inside_25ms(self):
        self.assertEqual(why(gate(now=10000, frame=9980)), NONE)
        self.assertEqual(why(gate(now=10005, frame=9980)), FRESH)

    def test_fail_closed_order_bus_before_fresh_before_brake_before_admin(self):
        self.assertEqual(why(gate(now=20000, frame=0, hold=True)), BUS)
        self.assertEqual(why(gate(now=10000, frame=9000, hold=True)), FRESH)
        self.assertEqual(why(gate(now=10000, frame=9990, hold=True,
                                  brake_blocking=True)), BRAKE)
        self.assertEqual(why(gate(now=10000, frame=9990, hold=True)), ADMIN)

    def test_clock_wrap_in_gate(self):
        self.assertEqual(why(gate(now=10, frame=U32 - 5)), NONE)

    def test_one_source_cannot_override_another_unsafe_state(self):
        self.assertEqual(why(gate(hold=True, brake_blocking=True), REPLAY), BRAKE)
        self.assertEqual(why(gate(brake_blocking=True, m=mask(admin=False)), REPLAY), BRAKE)


class TestHeaderContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.pure = PURE_H.read_text(encoding="utf-8")
        cls.config = CONFIG_H.read_text(encoding="utf-8")

    def test_header_exists_and_has_all_pure_functions(self):
        self.assertTrue(PURE_H.is_file())
        for name in ("fwFresh", "fwAdditiveChecksum", "fwBumpCounter",
                     "fwApActive", "fwApNoa", "fwInWindow", "fwHandsOnTarget",
                     "fwTlsscRestoreByte", "fwDasTransform", "fwTxBlockReason",
                     "fwCanTransmitAllowed", "fwCapabilityAvailable",
                     "fwBrakeState", "fwBrakeSourceBlocking", "fwAdminHoldState",
                     "fwDrainAllowed", "fwHeartbeatTimedOut", "fwSupervisorState"):
            self.assertIn("static inline", self.pure)
            self.assertIn(name + "(", self.pure, name)

    def test_no_stale_ota_autopark_pure_functions(self):
        self.assertNotIn("fwOtaInstallState(", self.pure)
        self.assertNotIn("fwAutoparkState(", self.pure)

    def test_constants_match_spec(self):
        for line in ("#define FW_DAS_STATUS_ID       0x399u",
                     "#define FW_ADMIN_HOLD_ID       0x318u",
                     "#define FW_LEGACY_BODY_DAS_ID  0x39Bu",
                     "#define FW_BRAKE_STATUS_ID     0x145u",
                     "#define FW_IBST_STATUS_ID      0x39Du"):
            self.assertIn(line, self.pure, line)
        for key, val in (("FW_VERSION", '"1.0.7-chassis"'),
                         ("TX_FRESH_MS", "25UL"), ("LINK_LIVE_MS", "3000UL"),
                         ("ADMIN_HOLD_COOLDOWN_MS", "3000UL"),
                         ("BRAKE_FRESH_MS", "250UL"),
                         ("NR_FAST_PERIOD_MS", "25UL"),
                         ("NR_MAX_FRAMES", "800UL"),
                         ("CAN_BOOT_SETTLE_MS", "100UL"),
                         ("CAN_STOCK_FRESH_MS", "100UL"),
                         ("NR_FAST_MS", "5000UL"),
                         ("NR_WAKE_GAP_MS", "6000UL"),
                         ("NR_BUS_GAP_MS", "6000UL"),
                         ("RX_QUEUE_LEN", "128U"), ("RX_DRAIN_BUDGET", "32U"),
                         ("RX_QUEUE_HIGH_WATER", "96U"),
                         ("ALERT_DRAIN_BUDGET", "16U"),
                         ("SUP_HEARTBEAT_TIMEOUT_MS", "3000UL"),
                         ("SUP_SLEEP_QUIET_MS", "5000UL"),
                         ("ECHO_TTL_MS", "250UL")):
            m = re.search(r"#define\s+" + key + r"\s+(\S+)", self.config)
            self.assertIsNotNone(m, key)
            self.assertEqual(m.group(1), val, key)

    def test_gate_mask_has_no_driver_switch(self):
        body = self.pure[self.pure.find("struct FwGateMask"):]
        body = body[:body.find("};")]
        for field in ("enable", "bus", "fresh", "brake", "admin"):
            self.assertIn("bool " + field, body, field)
        self.assertNotIn("bool driver", body)

    def test_das_transform_calls_counter_then_checksum(self):
        body = self.pure[self.pure.find("static inline uint8_t fwDasTransform"):]
        body = body[:body.find("\n}")]
        self.assertIn("fwBumpCounter", body)
        self.assertIn("fwAdditiveChecksum(FW_DAS_STATUS_ID, out)", body)
        self.assertIn("if (mod)", body)
        self.assertLess(body.find("fwBumpCounter"), body.find("fwAdditiveChecksum"))

    def test_tx_gate_order_matches_tested_priority(self):
        body = self.pure[self.pure.find("static inline FwBlockWhy fwTxBlockReason"):]
        body = body[:body.find("\n}")]
        order = ["FW_BLOCK_DISABLED", "FW_BLOCK_DRIVER", "FW_BLOCK_BUS",
                 "FW_BLOCK_FRESH", "FW_BLOCK_BRAKE", "FW_BLOCK_ADMIN",
                 "FW_BLOCK_NONE"]
        idx = [body.find(x) for x in order]
        self.assertTrue(all(i >= 0 for i in idx), order)
        self.assertEqual(idx, sorted(idx), order)

    def test_block_reason_enum_order(self):
        body = self.pure[self.pure.find("enum FwBlockWhy"):]
        body = body[:body.find("};")]
        names = re.findall(r"FW_BLOCK_[A-Z]+", body)
        self.assertEqual(names, ["FW_BLOCK_NONE", "FW_BLOCK_DISABLED",
                                 "FW_BLOCK_DRIVER", "FW_BLOCK_BUS",
                                 "FW_BLOCK_FRESH", "FW_BLOCK_BRAKE",
                                 "FW_BLOCK_ADMIN"])


class TestWifiConfig105(unittest.TestCase):
    """1.0.5 配网契约：统一默认密码、可改热点名称、NVS 落盘、Web 文案。"""
    FW = ROOT / "atom-chassis-fw"

    @classmethod
    def setUpClass(cls):
        cls.read = lambda self, name: (cls.FW / name).read_text(encoding="utf-8")

    def test_config_defaults(self):
        cfg = self.read("config.h")
        self.assertIn('#define AP_PASS_DEFAULT   "1234578"', cfg)
        self.assertIn('#define WIFI_SSID_DEFAULT "ATOM-CHASSIS"', cfg)
        self.assertIn("#define WIFI_SSID_MAX 32", cfg)
        self.assertNotIn('#define WIFI_SSID "', cfg)

    def test_no_random_password_generation(self):
        cpp = self.read("settings.cpp")
        self.assertNotIn("apPassRandom", cpp)
        self.assertNotIn("esp_random()", cpp)
        for name in ("apTextValid", "apPassLoad", "apPassSet", "apSsidLoad", "apSsidSet"):
            self.assertIn(name + "(", cpp, name)
        self.assertIn('p.putUChar("apv", 5)', cpp)      # 旧版随机 apkey 的迁移标记
        self.assertIn('p.putString("apssid", ssid)', cpp)

    def test_text_validation_rejects_json_breakers(self):
        cpp = self.read("settings.cpp")
        body = cpp[cpp.find("static bool apTextValid"):]
        body = body[:body.find("\n}")]
        self.assertIn("c < 0x20 || c > 0x7E", body)
        self.assertIn("c == '\"'", body)
        self.assertIn("c == '\\\\'", body)

    def test_settings_equal_covers_gate_switches(self):
        cpp = self.read("settings.cpp")
        body = cpp[cpp.find("static bool settingsEqual"):]
        body = body[:body.find("\n}")]
        for field in ("gate_enable", "gate_bus", "gate_fresh", "gate_brake", "gate_admin"):
            self.assertIn("a." + field + " == b." + field, body, field)

    def test_ino_uses_runtime_ssid(self):
        ino = self.read("atom-chassis-fw.ino")
        self.assertIn("WiFi.softAP(gApSsid, gApPass)", ino)
        self.assertIn("apSsidLoad();", ino)
        self.assertNotIn("WIFI_SSID,", ino)

    def test_state_json_and_apply_setting(self):
        web = self.read("web.h")
        self.assertIn('ap_ssid', web)
        self.assertIn("jsonEsc(gApPass)", web)
        self.assertIn("jsonEsc(gApSsid)", web)
        self.assertIn('k == "ap_ssid"', web)
        self.assertIn("if (!apSsidSet(v.c_str())) return false;", web)

    def test_web_copy_and_inputs(self):
        html = self.read("web/shell.html")
        js = self.read("tools/web_app.js")
        self.assertIn("热点密码", html)
        self.assertNotIn("WiFi 密码", html)
        self.assertNotIn("AP 密码", html)
        # 1.0.5 页面顺序：热点名称在前、热点密码在后
        self.assertLess(html.find('<div class="rn">热点名称'), html.find('<div class="rn">热点密码'))
        self.assertIn('id="apSsidTxt"', html)
        self.assertIn('id="btnApSsid"', html)
        self.assertIn("fw 1.0.7-chassis", html)
        self.assertIn("1.0.3 起 · 1.0.4 可配置", html)
        self.assertIn('setKey("ap_ssid", v)', js)
        self.assertIn('$("apSsidTxt").textContent', js)
        self.assertIn("textValid(v)", js)


class TestRuntime106Behaviour(unittest.TestCase):
    """1.0.6：排空预算 / 任务心跳 / 睡车与僵死区分的边界与时钟回绕。"""

    def test_drain_budget_boundaries(self):
        self.assertTrue(drain_allowed(0, 32))
        self.assertTrue(drain_allowed(31, 32))
        self.assertFalse(drain_allowed(32, 32))
        self.assertFalse(drain_allowed(33, 32))

    def test_drain_budget_is_bounded_for_any_queue(self):
        for budget in (1, 8, 32, 64):
            n = 0
            while drain_allowed(n, budget):
                n += 1
            self.assertEqual(n, budget)

    def test_heartbeat_timeout_boundaries(self):
        self.assertFalse(heartbeat_timed_out(12999, 10000, 3000))
        self.assertTrue(heartbeat_timed_out(13000, 10000, 3000))
        self.assertTrue(heartbeat_timed_out(20000, 10000, 3000))

    def test_heartbeat_never_seen_and_uint32_wrap(self):
        self.assertFalse(heartbeat_timed_out(10000, 0, 3000))
        self.assertFalse(heartbeat_timed_out(10, U32 - 100, 3000))   # 仅 111 ms
        self.assertTrue(heartbeat_timed_out(10, U32 - 100, 100))

    def test_wedged_beats_every_other_input(self):
        self.assertEqual(supervisor_state(True, True, True, False, 10000, 9000, 5000), WEDGED)
        self.assertEqual(supervisor_state(True, False, False, True, 10000, 0, 5000), WEDGED)

    def test_bus_fresh_means_active_even_when_sleeping(self):
        self.assertEqual(supervisor_state(False, True, True, True, 10000, 0, 5000), ACTIVE)

    def test_no_session_never_looks_like_sleep(self):
        # 上电还没见过有效会话，总线安静也不能判成「车睡了」
        self.assertEqual(supervisor_state(False, False, False, False, 60000, 0, 5000), ACTIVE)

    def test_sleep_quiet_boundaries(self):
        self.assertEqual(supervisor_state(False, False, True, False, 14999, 10000, 5000), ACTIVE)
        self.assertEqual(supervisor_state(False, False, True, False, 15000, 10000, 5000), SLEEP)
        self.assertEqual(supervisor_state(False, False, True, False, 20000, 0, 5000), ACTIVE)

    def test_sleep_is_sticky_and_wrap_safe(self):
        self.assertEqual(supervisor_state(False, False, True, True, 90000, 10000, 5000), SLEEP)
        self.assertEqual(supervisor_state(False, False, True, False, 10, U32 - 100, 100), SLEEP)


class TestRuntime106Contract(unittest.TestCase):
    """1.0.6：固件必须真的用上批量排空、alerts 与独立监督任务。"""
    FW = ROOT / "atom-chassis-fw"

    @classmethod
    def setUpClass(cls):
        cls.pure = (cls.FW / "fw_pure.h").read_text(encoding="utf-8")
        cls.link = (cls.FW / "can_link.h").read_text(encoding="utf-8")
        cls.ino = (cls.FW / "atom-chassis-fw.ino").read_text(encoding="utf-8")
        cls.web = (cls.FW / "web.h").read_text(encoding="utf-8")
        cls.html = (cls.FW / "web" / "shell.html").read_text(encoding="utf-8")
        cls.js = (cls.FW / "tools" / "web_app.js").read_text(encoding="utf-8")
        cls.config = (cls.FW / "config.h").read_text(encoding="utf-8")

    def test_pure_functions_and_priority(self):
        body = self.pure[self.pure.find("static inline FwSupState fwSupervisorState"):]
        body = body[:body.find("\n}")]
        self.assertIn("if (heartbeatTimedOut) return FW_SUP_WEDGED;", body)
        self.assertIn("if (busFresh) return FW_SUP_ACTIVE;", body)
        self.assertIn("if (!everActive) return FW_SUP_ACTIVE;", body)
        self.assertLess(body.find("FW_SUP_WEDGED"), body.find("if (busFresh)"))
        self.assertIn("enum FwSupState", self.pure)
        for name in ("FW_SUP_ACTIVE", "FW_SUP_SLEEP", "FW_SUP_WEDGED"):
            self.assertIn(name, self.pure, name)

    def test_config_has_no_legacy_idle_deadman(self):
        self.assertNotIn("#define DEADMAN_IDLE_MS", self.config)
        self.assertIn("#define SUP_HEARTBEAT_TIMEOUT_MS 3000UL", self.config)

    def test_batched_drain_replaces_single_frame_per_loop(self):
        self.assertIn("g.rx_queue_len = RX_QUEUE_LEN;", self.link)
        self.assertNotIn("g.rx_queue_len = 32;", self.link)
        self.assertIn("fwDrainAllowed(drained, RX_DRAIN_BUDGET)", self.link)
        self.assertIn("twai_receive(&f, 0)", self.link)
        self.assertIn("const uint32_t batchRxMs = millis();", self.link)
        self.assertIn("rt.rxDrainMax", self.link)
        self.assertNotIn("DEADMAN_IDLE_MS", self.link)

    def test_alerts_are_event_driven(self):
        self.assertIn("TWAI_ALERT_RX_QUEUE_FULL", self.link)
        self.assertIn("TWAI_ALERT_TX_FAILED", self.link)
        self.assertIn("TWAI_ALERT_BUS_ERROR", self.link)
        self.assertIn("twai_read_alerts(&alerts, 0)", self.link)
        self.assertIn("twaiHandleAlerts();", self.link)
        self.assertIn("twai_initiate_recovery();", self.link)
        self.assertIn("rt.busOffRecover++", self.link)

    def test_independent_supervisor_task(self):
        self.assertIn("static void canSupervisorTask(void *)", self.link)
        self.assertIn("gCanHeartbeatMs = millis()", self.link)
        self.assertIn("fwSupervisorState(", self.link)
        self.assertIn("gSupRestartReq", self.link)
        self.assertIn('canSupervisorTask, "canSup"', self.ino)

    def test_state_json_exposes_new_health_fields(self):
        for key in ("sup_state", "rx_drain_max", "rx_queue_full", "tx_alert_fail",
                    "bus_err_alerts", "bus_off_recover", "sup_hb_timeouts",
                    "sleep_episodes"):
            self.assertIn('\\"' + key + '\\"', self.web, key)

    def test_web_shows_supervisor_and_alerts(self):
        for ident in ("secSup", "secDrain", "secAlerts"):
            self.assertIn('id="' + ident + '"', self.html, ident)
            self.assertIn('$("' + ident + '")', self.js, ident)
        self.assertIn("S.sup_state", self.js)
        self.assertIn("fw 1.0.7-chassis", self.html)
        self.assertIn("1.0.6 运行时", self.html)
        self.assertNotIn("连续 8 s 无非自发帧或错误计数超阈值", self.html)


# ── 1.0.7 开机时序：静默期 / 车端让位 / 补发周期与帧预算 ──
BOOT_SETTLE_MS = 100
STOCK_YIELD_MS = 100
NR_FAST_MS_107 = 5000
NR_FAST_PERIOD_107 = 25
NR_PERIOD_107 = 100
NR_WINDOW_107 = 60000
NR_MAX_FRAMES_107 = 800


def boot_frame_handled(now, boot_ms, settle_ms):
    return ((now - boot_ms) & U32) >= settle_ms


def stock_yield_active(now, last_stock_ms, yield_ms):
    return last_stock_ms != 0 and ((now - last_stock_ms) & U32) < yield_ms


def nr_period(now, win_start_ms, fast_ms, fast_period, period):
    return fast_period if ((now - win_start_ms) & U32) < fast_ms else period


def nr_frames_in_window(fast_ms, fast_period, period, window_ms, cap):
    planned = fast_ms // fast_period + (window_ms - fast_ms) // period
    return min(planned, cap)


class TestBootTiming107Behaviour(unittest.TestCase):
    """1.0.7：首帧不再被秒级静默丢弃，车端 1 Hz 帧不再让位到永远。"""

    def test_boot_settle_boundaries(self):
        self.assertFalse(boot_frame_handled(99, 0, BOOT_SETTLE_MS))
        self.assertTrue(boot_frame_handled(100, 0, BOOT_SETTLE_MS))
        self.assertTrue(boot_frame_handled(101, 0, BOOT_SETTLE_MS))
        self.assertFalse(boot_frame_handled(1099, 1000, BOOT_SETTLE_MS))
        self.assertTrue(boot_frame_handled(1100, 1000, BOOT_SETTLE_MS))

    def test_boot_settle_is_wrap_safe(self):
        self.assertTrue(boot_frame_handled(50, U32 - 100, BOOT_SETTLE_MS))
        self.assertFalse(boot_frame_handled(10, U32, 200))

    def test_yield_window_boundaries(self):
        self.assertTrue(stock_yield_active(1099, 1000, STOCK_YIELD_MS))
        self.assertFalse(stock_yield_active(1100, 1000, STOCK_YIELD_MS))
        self.assertFalse(stock_yield_active(1150, 1000, STOCK_YIELD_MS))
        self.assertFalse(stock_yield_active(10000, 0, STOCK_YIELD_MS))

    def test_yield_is_wrap_safe(self):
        self.assertTrue(stock_yield_active(10, U32 - 50, STOCK_YIELD_MS))
        self.assertFalse(stock_yield_active(10, U32 - 200, STOCK_YIELD_MS))

    def test_one_hz_stock_frame_no_longer_yields_forever(self):
        """回归核心：1 Hz 车端 0x331 下，100 ms 让位仍能补发；2000 ms 让位一帧都发不出。"""
        allowed_new = allowed_old = 0
        for now in range(1000, 2000, 25):          # 一秒内每 25 ms 检查一次
            last_stock = 1000                     # 车端帧在 1000 ms 到达
            if not stock_yield_active(now, last_stock, 100):
                allowed_new += 1
            if not stock_yield_active(now, last_stock, 2000):
                allowed_old += 1
        self.assertEqual(allowed_old, 0)
        self.assertEqual(allowed_new, 36)

    def test_fast_period_boundaries(self):
        self.assertEqual(nr_period(4999, 0, NR_FAST_MS_107, NR_FAST_PERIOD_107, NR_PERIOD_107), 25)
        self.assertEqual(nr_period(5000, 0, NR_FAST_MS_107, NR_FAST_PERIOD_107, NR_PERIOD_107), 100)
        self.assertEqual(nr_period(60000, 0, NR_FAST_MS_107, NR_FAST_PERIOD_107, NR_PERIOD_107), 100)

    def test_fast_period_switch_is_wrap_safe(self):
        self.assertEqual(nr_period(10, U32 - 4000, NR_FAST_MS_107, NR_FAST_PERIOD_107, NR_PERIOD_107), 25)
        self.assertEqual(nr_period(10, U32 - 9000, NR_FAST_MS_107, NR_FAST_PERIOD_107, NR_PERIOD_107), 100)

    def test_frame_budget_covers_full_60s_window(self):
        planned = nr_frames_in_window(5000, 25, 100, 60000, NR_MAX_FRAMES_107)
        self.assertEqual(planned, 750)
        self.assertLessEqual(planned, NR_MAX_FRAMES_107)
        self.assertEqual(nr_frames_in_window(5000, 25, 100, 60000, 600), 600)
        self.assertEqual(nr_frames_in_window(5000, 50, 100, 60000, 800), 650)


class TestBootTiming107Contract(unittest.TestCase):
    """1.0.7：源码必须真的用上新时序，且 P0-2 武装策略保持不变。"""
    FW = ROOT / "atom-chassis-fw"

    @classmethod
    def setUpClass(cls):
        cls.config = (cls.FW / "config.h").read_text(encoding="utf-8")
        cls.feat = (cls.FW / "features.h").read_text(encoding="utf-8")
        cls.link = (cls.FW / "can_link.h").read_text(encoding="utf-8")
        cls.ino = (cls.FW / "atom-chassis-fw.ino").read_text(encoding="utf-8")
        cls.html = (cls.FW / "web" / "shell.html").read_text(encoding="utf-8")

    def test_config_timing_constants(self):
        for line in ("#define CAN_BOOT_SETTLE_MS 100UL",
                     "#define CAN_STOCK_FRESH_MS 100UL",
                     "#define NR_FAST_PERIOD_MS 25UL",
                     "#define NR_MAX_FRAMES 800UL"):
            self.assertIn(line, self.config, line)
        for stale in ("#define CAN_BOOT_SETTLE_MS 1500UL",
                      "#define CAN_STOCK_FRESH_MS 2000UL",
                      "#define NR_FAST_PERIOD_MS 50UL",
                      "#define NR_MAX_FRAMES 600UL"):
            self.assertNotIn(stale, self.config, stale)

    def test_replay_window_starts_at_boot(self):
        self.assertIn("nrArmWindow(gBootMs, 0)", self.ino)
        self.assertNotIn("CAN_BOOT_SETTLE_MS + 500", self.ino)

    def test_settle_guard_still_present_but_short(self):
        self.assertIn("(uint32_t)(now - gBootMs) < CAN_BOOT_SETTLE_MS", self.feat)
        self.assertIn("(now - gBootMs) >= CAN_BOOT_SETTLE_MS) nrTick(now)", self.link)
        self.assertIn("首帧到达即视为总线已稳", self.feat)

    def test_yield_still_uses_named_constant(self):
        self.assertIn("(now - nrLastStockMs) < CAN_STOCK_FRESH_MS", self.feat)
        self.assertNotIn("2000UL", self.feat)

    def test_arm_strategy_unchanged_p0_2_not_touched(self):
        self.assertIn("#define BOOT_ARM_STABLE_MS 2000UL", self.config)
        self.assertIn("gAutoArmPending", self.link)
        self.assertIn("(now - gBusStableSinceMs) >= BOOT_ARM_STABLE_MS", self.link)
        self.assertIn("twaiBegin(false)", self.ino)

    def test_web_version_and_no_stale_password_copy(self):
        self.assertIn("fw 1.0.7-chassis", self.html)
        self.assertIn("1.0.7 开机时序", self.html)
        self.assertNotIn("密码首次上电随机生成", self.html)
        self.assertNotIn("AP 密码随机化", self.ino)


if __name__ == "__main__":
    unittest.main(verbosity=2)
