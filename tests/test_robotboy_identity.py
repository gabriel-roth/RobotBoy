import json
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]


class RobotBoyIdentityTest(unittest.TestCase):
    def test_public_metadata(self):
        plugin = json.loads((ROOT / "plugin.json").read_text())
        self.assertEqual(plugin["slug"], "RobotBoy")
        self.assertEqual(plugin["name"], "Robot Boy")
        self.assertEqual(plugin["brand"], "Robot Boy")
        # Descartes contains Grids code, which is GPL
        self.assertEqual(plugin["license"], "GPL-3.0-or-later")
        self.assertIn("GNU GENERAL PUBLIC LICENSE", (ROOT / "LICENSE").read_text()[:100])
        self.assertEqual(
            [module["slug"] for module in plugin["modules"]],
            ["Loooop", "Lop", "MF20Filter", "Onbetap", "Particules", "Ondes", "Vespid", "Retours", "Lucarne", "Skylark", "Weaver", "Lyrebird", "Mockingbird", "MockingbirdChick", "Cuckoo", "Tune", "Descartes", "Comte"],
        )

        mm = json.loads((ROOT / "metamodule/plugin-mm.json").read_text())
        self.assertEqual(mm["MetaModuleBrandName"], "Robot Boy")
        self.assertEqual(mm["MetaModuleBrandSlug"], "RobotBoy")

        # Slug parity: the ordered module-slug list must match between the
        # public VCV manifest and the MetaModule manifest, or a module added
        # to one and forgotten in the other silently falls out of sync.
        self.assertEqual(
            [module["slug"] for module in plugin["modules"]],
            [module["slug"] for module in mm["MetaModuleIncludedModules"]],
        )

    def test_metamodule_grouped_names_are_capitalized(self):
        # The firmware drops the group's words from each member's name, so
        # "Kick density" in group "Kick" shows as "density" unless "names"
        # gives it a menu name.
        mm = json.loads((ROOT / "metamodule/plugin-mm.json").read_text())
        for module in mm["MetaModuleIncludedModules"]:
            names = module.get("names", {})
            for group, members in module.get("groups", {}).items():
                for member in members:
                    words = [w for w in member.split() if w not in group.split()]
                    shown = names.get(member) or " ".join(words) or member
                    with self.subTest(module=module["slug"], member=member):
                        self.assertFalse(shown[0].islower(), shown)

    def test_build_and_registration_identity(self):
        brand = (ROOT / "metamodule/loooop/brand.hh").read_text()
        cmake = (ROOT / "metamodule/CMakeLists.txt").read_text()
        register = (ROOT / "metamodule/register.cc").read_text()
        plugin_cpp = (ROOT / "src/plugin.cpp").read_text()

        self.assertIn('#define ROBOTBOY_BRAND "RobotBoy"', brand)
        self.assertNotIn("FOOBAR_BRAND", brand)
        self.assertIn("project(RobotBoy ", cmake)
        self.assertIn("ROBOTBOY_COMBINED", cmake)
        self.assertNotIn("FOOBAR_COMBINED", cmake)
        self.assertIn("init_RobotBoy", register)
        self.assertIn("init_RobotBoy", plugin_cpp)
        self.assertNotIn("init_Foobar", register)
        self.assertNotIn("init_Foobar", plugin_cpp)


if __name__ == "__main__":
    unittest.main()
