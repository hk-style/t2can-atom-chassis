#!/usr/bin/env python3
"""Host-side pure-function tests for t2can-atom-chassis (1.0.3).

The firmware's decision logic lives in atom-chassis-fw/fw_pure.h (plain C++,
no Arduino/FreeRTOS).  These tests do two things:
  1. Behaviour: a Python reference implementation of the same specification
     is exercised at boundaries (clock wrap, counter wrap, 24/25/26 ms,
     cooldowns, stale release, fail-closed ordering).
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


# Block reasons mirror the FwBlockWhy enum order.
NONE, DRIVER, BUS, FRESH, OTA, AUTOPARK = range(6)
ECHO, REPLAY = 0, 1


def tx_block_reason(g, cls, fresh_ms, bus_live_ms, ota_cd, ap_cd):
    if not g["driver_ready"] or not g["driver_normal"]:
        return DRIVER
    if not fresh(g["now"], g["frame_rx_ms"], bus_live_ms):
        return BUS
    if cls == ECHO and not fresh(g["now"], g["frame_rx_ms"], fresh_ms):
        return FRESH
    if g["ota_installing"] or fresh(g["now"], g["ota_ms"], ota_cd):
        return OTA
    if g["autopark_active"] or fresh(g["now"], g["autopark_ms"], ap_cd):
        return AUTOPARK
    return NONE


def gate(now=10000, frame=10000, ota_ms=0, ap_ms=0, ready=True,
         normal=True, installing=False, autopark=False):
    return dict(now=now, frame_rx_ms=frame, ota_ms=ota_ms, autopark_ms=ap_ms,
                driver_ready=ready, driver_normal=normal,
                ota_installing=installing, autopark_active=autopark)


def capability_available(count):
    return count != 0


class TestChecksumAndCounter(unittest.TestCase):
    def test_0x399_checksum_matches_review_example(self):
        # Review example: 0x03+0x99+0x04+0x00*4+0x04+0x20 = 0xC4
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
        self.assertEqual(bump_counter(0x2F), 0x3F)  # low nibble preserved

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
        d[5] = 0x04  # handsOn already 1
        d[7] = 0xDE  # deliberately wrong checksum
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
        self.assertEqual(out[6], 0x20)  # only +1, not +2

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
        self.assertEqual(tx_block_reason(gate(frame=0), ECHO, 25, 3000, 3000, 2000), BUS)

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


class TestTxGate(unittest.TestCase):
    def test_echo_allowed_only_inside_25ms(self):
        g = gate(now=10000, frame=9980)
        self.assertEqual(tx_block_reason(g, ECHO, 25, 3000, 3000, 2000), NONE)
        self.assertEqual(tx_block_reason(gate(now=10005, frame=9980), ECHO, 25, 3000, 3000, 2000), FRESH)

    def test_replay_allowed_up_to_bus_live_but_not_beyond(self):
        g = gate(now=12000, frame=10000)
        self.assertEqual(tx_block_reason(g, ECHO, 25, 3000, 3000, 2000), FRESH)
        self.assertEqual(tx_block_reason(g, REPLAY, 25, 3000, 3000, 2000), NONE)
        self.assertEqual(tx_block_reason(gate(now=13000, frame=10000), REPLAY, 25, 3000, 3000, 2000), BUS)

    def test_driver_states_are_highest_priority(self):
        self.assertEqual(tx_block_reason(gate(ready=False), ECHO, 25, 3000, 3000, 2000), DRIVER)
        self.assertEqual(tx_block_reason(gate(normal=False), ECHO, 25, 3000, 3000, 2000), DRIVER)
        self.assertEqual(tx_block_reason(gate(ready=False, frame=0), REPLAY, 25, 3000, 3000, 2000), DRIVER)

    def test_ota_installing_and_cooldown(self):
        self.assertEqual(tx_block_reason(gate(installing=True), REPLAY, 25, 3000, 3000, 2000), OTA)
        g = gate(now=12000, frame=12000, ota_ms=10000, installing=False)
        self.assertEqual(tx_block_reason(g, REPLAY, 25, 3000, 3000, 2000), OTA)   # 2 s < 3 s cooldown
        g2 = gate(now=13000, frame=13000, ota_ms=10000, installing=False)
        self.assertEqual(tx_block_reason(g2, REPLAY, 25, 3000, 3000, 2000), NONE)  # exactly 3 s released

    def test_autopark_active_and_cooldown(self):
        self.assertEqual(tx_block_reason(gate(autopark=True), REPLAY, 25, 3000, 3000, 2000), AUTOPARK)
        g = gate(now=11000, frame=11000, ap_ms=10000, autopark=False)
        self.assertEqual(tx_block_reason(g, REPLAY, 25, 3000, 3000, 2000), AUTOPARK)
        g2 = gate(now=12000, frame=12000, ap_ms=10000, autopark=False)
        self.assertEqual(tx_block_reason(g2, REPLAY, 25, 3000, 3000, 2000), NONE)

    def test_fail_closed_order_bus_before_fresh_before_ota(self):
        g = gate(now=20000, frame=0, installing=True)
        self.assertEqual(tx_block_reason(g, ECHO, 25, 3000, 3000, 2000), BUS)
        g2 = gate(now=10000, frame=9000, installing=True)  # stale frame but bus-live
        self.assertEqual(tx_block_reason(g2, ECHO, 25, 3000, 3000, 2000), FRESH)
        g3 = gate(now=10000, frame=9990, installing=True)
        self.assertEqual(tx_block_reason(g3, ECHO, 25, 3000, 3000, 2000), OTA)

    def test_clock_wrap_in_gate(self):
        g = gate(now=10, frame=U32 - 5)
        self.assertEqual(tx_block_reason(g, ECHO, 25, 3000, 3000, 2000), NONE)

    def test_one_source_cannot_override_another_unsafe_state(self):
        # OTA active blocks even when Autopark released and vice versa
        self.assertEqual(tx_block_reason(gate(installing=True, autopark=True), REPLAY, 25, 3000, 3000, 2000), OTA)
        self.assertEqual(tx_block_reason(gate(autopark=True, installing=False), REPLAY, 25, 3000, 3000, 2000), AUTOPARK)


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
                     "fwOtaInstallState", "fwAutoparkState"):
            self.assertIn("static inline", self.pure)
            self.assertIn(name + "(", self.pure, name)

    def test_constants_match_spec(self):
        self.assertIn('#define FW_DAS_STATUS_ID       0x399u', self.pure)
        self.assertIn('#define FW_OTA_STATUS_ID       0x318u', self.pure)
        self.assertIn('#define FW_AUTOPARK_STATUS_ID  0x39Bu', self.pure)
        for key, val in (("FW_VERSION", '"1.0.3-chassis"'),
                         ("TX_FRESH_MS", "25UL"), ("LINK_LIVE_MS", "3000UL"),
                         ("OTA_COOLDOWN_MS", "3000UL"), ("AUTOPARK_COOLDOWN_MS", "2000UL"),
                         ("DEADMAN_IDLE_MS", "8000UL"), ("ECHO_TTL_MS", "250UL")):
            m = re.search(r"#define\s+" + key + r"\s+(\S+)", self.config)
            self.assertIsNotNone(m, key)
            self.assertEqual(m.group(1), val, key)

    def test_das_transform_calls_counter_then_checksum(self):
        body = self.pure[self.pure.find("static inline uint8_t fwDasTransform"):]
        body = body[:body.find("\n}")]
        self.assertIn("fwBumpCounter", body)
        self.assertIn("fwAdditiveChecksum(FW_DAS_STATUS_ID, out)", body)
        self.assertIn("if (mod)", body)  # no rewrite when unchanged
        self.assertLess(body.find("fwBumpCounter"), body.find("fwAdditiveChecksum"))

    def test_tx_gate_order_matches_tested_priority(self):
        body = self.pure[self.pure.find("static inline FwBlockWhy fwTxBlockReason"):]
        body = body[:body.find("\n}")]
        order = ["FW_BLOCK_DRIVER", "FW_BLOCK_BUS", "FW_BLOCK_FRESH",
                 "FW_BLOCK_OTA", "FW_BLOCK_AUTOPARK", "FW_BLOCK_NONE"]
        idx = [body.find(x) for x in order]
        self.assertTrue(all(i >= 0 for i in idx), order)
        self.assertEqual(idx, sorted(idx))
        self.assertIn("cls == FW_TX_ECHO", body)

    def test_enum_types_present(self):
        self.assertIn("FW_TX_ECHO = 0", self.pure)
        self.assertIn("FW_TX_REPLAY = 1", self.pure)
        self.assertIn("FwTxGate", self.pure)


if __name__ == "__main__":
    unittest.main(verbosity=2)
