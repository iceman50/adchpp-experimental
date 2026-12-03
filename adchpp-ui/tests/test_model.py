from __future__ import annotations

import json
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

from adchpp_ui.model import ConfigError, ConfigModel, run_model_self_test


class ConfigModelTests(unittest.TestCase):
    def test_internal_round_trip(self) -> None:
        run_model_self_test()

    def test_preserves_unknown_core_and_user_data(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            (directory / "adchpp.xml").write_text(
                """<?xml version="1.0"?>
<ADCHubPlusPlus>
  <Settings><HubName type="string">Before</HubName><Future>keep</Future></Settings>
  <Servers><Server Port="2780"/></Servers>
  <Plugins><Plugin>Script</Plugin></Plugins>
  <Custom answer="42"/>
</ADCHubPlusPlus>
""",
                encoding="utf-8",
            )
            (directory / "users.txt").write_text(
                json.dumps(
                    [
                        {
                            "nick": "owner",
                            "password": "secret",
                            "level": 10,
                            "future": {"nested": [True, None, 3.5]},
                        }
                    ]
                ),
                encoding="utf-8",
            )

            model = ConfigModel()
            self.assertTrue(model.load(directory))
            model.settings.hub_name = "After"
            model.save()

            root = ET.parse(directory / "adchpp.xml").getroot()
            self.assertEqual(root.findtext("Settings/Future"), "keep")
            self.assertEqual(root.find("Custom").get("answer"), "42")
            users = json.loads((directory / "users.txt").read_text(encoding="utf-8"))
            self.assertEqual(users[0]["future"], {"nested": [True, None, 3.5]})

    def test_tls_12_cipher_suites_and_key_exchange_groups_round_trip(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            (directory / "adchpp.xml").write_text(
                """<?xml version="1.0"?>
<ADCHubPlusPlus>
  <Servers><Server Port="2780" TLS="1" Certificate="c.pem" PrivateKey="k.pem" TrustedPath="t"
    CipherSuites1_2="ECDHE-RSA-AES256-GCM-SHA384" Groups="X25519MLKEM768:X25519"/></Servers>
</ADCHubPlusPlus>
""",
                encoding="utf-8",
            )
            model = ConfigModel()
            self.assertTrue(model.load(directory))
            listener = model.listeners[0]
            self.assertEqual(listener.cipher_suites12, "ECDHE-RSA-AES256-GCM-SHA384")
            self.assertEqual(listener.groups, "X25519MLKEM768:X25519")
            listener.groups = "X25519"
            model.save()
            server = ET.parse(directory / "adchpp.xml").getroot().find("Servers/Server")
            self.assertEqual(server.get("CipherSuites1_2"), "ECDHE-RSA-AES256-GCM-SHA384")
            self.assertEqual(server.get("Groups"), "X25519")

            # Left empty, neither is written, so the hub's defaults apply.
            listener.cipher_suites12 = ""
            listener.groups = ""
            model.save()
            server = ET.parse(directory / "adchpp.xml").getroot().find("Servers/Server")
            self.assertIsNone(server.get("CipherSuites1_2"))
            self.assertIsNone(server.get("Groups"))

    def test_rejects_bad_values_without_writing(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            model = ConfigModel()
            model.load(directory)
            model.settings.buffer_size = "65536"
            model.settings.max_buffer_size = "4096"
            with self.assertRaises(ConfigError):
                model.save()
            self.assertFalse((directory / "adchpp.xml").exists())


if __name__ == "__main__":
    unittest.main()
