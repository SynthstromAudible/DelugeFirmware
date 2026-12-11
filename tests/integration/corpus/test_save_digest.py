"""The round-trip gates hash a save with its firmware version normalized: the version says which firmware wrote the
file, and a round trip is about what the file holds, so a version bump must not change a fixture's hash.

Gate corpus-digest-selftest:
    `driver.save_digest`, the hash every song and preset round-trip fixture records, empties the firmware version a save
    records in either of its forms (the JSON key, the XML attribute), and the earliest compatible firmware where it names
    that same version (a layered save's), and nothing else: two saves differing only in version hash alike, any other difference (even the same text under another key) still changes the hash, and a save
    with no version hashes as its own bytes
"""

import unittest

import driver


class SaveDigest(unittest.TestCase):
    def test_json_saves_differing_only_in_version_hash_alike(self):
        a = b'{"song": {\n"firmwareVersion": "c1.3.0",\n"tempo": 120}}'
        b = b'{"song": {\n"firmwareVersion": "c1.4.0",\n"tempo": 120}}'
        self.assertEqual(driver.save_digest(a), driver.save_digest(b))

    def test_xml_saves_differing_only_in_version_hash_alike(self):
        a = b'<song\n\tfirmwareVersion="c1.3.0"\n\ttempo="120" />'
        b = b'<song\n\tfirmwareVersion="c1.4.0"\n\ttempo="120" />'
        self.assertEqual(driver.save_digest(a), driver.save_digest(b))

    def test_a_change_beyond_the_version_still_changes_the_hash(self):
        a = b'{"song": {\n"firmwareVersion": "c1.4.0",\n"tempo": 120}}'
        b = b'{"song": {\n"firmwareVersion": "c1.4.0",\n"tempo": 121}}'
        self.assertNotEqual(driver.save_digest(a), driver.save_digest(b))

    def test_only_the_version_value_is_normalized(self):
        # Another key holding the same text is content, and still counts.
        a = b'{"firmwareVersion": "c1.4.0", "name": "c1.3.0"}'
        b = b'{"firmwareVersion": "c1.4.0", "name": "c1.4.0"}'
        self.assertNotEqual(driver.save_digest(a), driver.save_digest(b))

    def test_a_layered_save_stamping_its_own_version_as_compatible_hashes_alike(self):
        # A layered save's earliest compatible firmware is the firmware that wrote it: it moves with the version.
        a = b'{"song": {\n"firmwareVersion": "c1.4.0",\n"earliestCompatibleFirmware": "c1.4.0",\n"tempo": 120}}'
        b = b'{"song": {\n"firmwareVersion": "c2.0.0",\n"earliestCompatibleFirmware": "c2.0.0",\n"tempo": 120}}'
        self.assertEqual(driver.save_digest(a), driver.save_digest(b))

    def test_an_xml_save_stamping_its_own_version_as_compatible_hashes_alike(self):
        a = b'<song\n\tfirmwareVersion="c1.4.0"\n\tearliestCompatibleFirmware="c1.4.0"\n\ttempo="120" />'
        b = b'<song\n\tfirmwareVersion="c2.0.0"\n\tearliestCompatibleFirmware="c2.0.0"\n\ttempo="120" />'
        self.assertEqual(driver.save_digest(a), driver.save_digest(b))

    def test_a_compatible_firmware_naming_another_version_still_counts(self):
        # An older floor (an unlayered save's 4.1.0-alpha) says what reads the file: it is content.
        a = b'{"firmwareVersion": "c2.0.0", "earliestCompatibleFirmware": "4.1.0-alpha"}'
        b = b'{"firmwareVersion": "c2.0.0", "earliestCompatibleFirmware": "c2.0.0"}'
        self.assertNotEqual(driver.save_digest(a), driver.save_digest(b))

    def test_a_save_without_a_version_hashes_as_its_bytes(self):
        import hashlib

        saved = b'{"sound": {"name": "BASS"}}'
        self.assertEqual(driver.save_digest(saved), hashlib.sha256(saved).hexdigest())


if __name__ == "__main__":
    unittest.main()
