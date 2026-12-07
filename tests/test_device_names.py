import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import sane


class DeviceNamesTest(unittest.TestCase):
    def test_device_names_round_trip(self):
        names = ("ASCII", "Latin-1: \udce9", "UTF-8: é")
        encoded_names = tuple(
            name.encode("utf-8", "surrogateescape") for name in names
        )
        expected_metadata = ("Café", "Modèle", "numériseur")
        backend_dir = Path(__file__).resolve().parent
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory)
            (config / "dll.d").mkdir()
            (config / "dll.conf").write_bytes(b"test\nencodingtest\n")
            (config / "test.conf").write_bytes(b"number_of_devices 3\n")
            (config / "dll.aliases").write_bytes(b"".join(
                b'alias "' + name + b'" test:' + str(index).encode() + b"\n"
                for index, name in enumerate(encoded_names)
            ))

            with patch.dict(os.environ, {
                "SANE_CONFIG_DIR": directory,
                "LD_LIBRARY_PATH": str(backend_dir),
            }):
                sane.init()
                try:
                    devices = sane.get_devices(localOnly=True)
                    self.assertCountEqual(
                        [name for name, *_ in devices],
                        (*names, "encodingtest:latin1", "encodingtest:utf8"),
                    )
                    metadata = {name: fields for name, *fields in devices}
                    for name in ("encodingtest:latin1", "encodingtest:utf8"):
                        self.assertEqual(
                            tuple(metadata[name]), expected_metadata
                        )
                    for name in names:
                        with self.subTest(name=name):
                            device = sane.open(name)
                            device.close()
                finally:
                    sane.exit()
