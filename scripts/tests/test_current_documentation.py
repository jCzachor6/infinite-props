"""Keep the current specification complete and authored documentation linkable."""
import re
import sys
import unittest
from pathlib import Path
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from markdown_tokens import headings, links
from release_common import product_version
from release_preflight import metadata


class CurrentDocumentationTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.product = product_version(ROOT)
        cls.index = (ROOT / "spec/README.md").read_text(encoding="utf-8")
        cls.format = (ROOT / "spec/format.md").read_text(encoding="utf-8")
        cls.components = re.findall(r"\[[^\]]+\]\(([^)#/]+\.md)\)", cls.index)
        cls.contract = "\n".join((ROOT / "spec" / name).read_text(encoding="utf-8") for name in cls.components)
        cls.constants = (ROOT / "runtime/iprop/Constants.hpp").read_text(encoding="utf-8")

    def test_every_registered_instruction_has_its_wire_number_and_mnemonic(self):
        enum = self.constants.split("enum class Opcode", 1)[1].split("};", 1)[0]
        numbers = dict(re.findall(r"\b(\w+) = (0x[0-9A-Fa-f]+)", enum))
        registry = (ROOT / "runtime/opcode_spec.cpp").read_text(encoding="utf-8")
        names = dict(re.findall(r'(?:fixed|dynamic)\(Opcode::(\w+), "([^"]+)"', registry))
        self.assertEqual(numbers.keys(), names.keys())
        # The index links every document of the contract.
        self.assertEqual({p.name for p in (ROOT / "spec").glob("*.md")} - {"README.md"}, set(self.components))
        tables = "\n".join(re.findall(r"^\|.*Mnemonic.*\n(?:^\|.*\n)+", self.contract, re.M))
        documented = set(re.findall(r"\| (0x[0-9A-Fa-f]+) \| `?([a-z][a-z0-9_.]*)(?=[ `|])", tables))
        self.assertEqual(documented, {(number, names[name]) for name, number in numbers.items()})

    def test_all_section_ids_and_storable_wire_types_are_documented(self):
        enum = self.constants.split("enum class SectionId", 1)[1].split("};", 1)[0]
        actual = {(int(number), name.lower()) for name, number in re.findall(r"\b(\w+) = (\d+)", enum)}
        section_table = self.format.split("| ID | Section | Contract |", 1)[1].split("### 2.3", 1)[0]
        documented = {(int(number), name.replace(" ", "")) for number, name in
                      re.findall(r"\| (\d+) \| ([a-z ]+) \|", section_table)}
        self.assertEqual(documented, actual)
        types = (ROOT / "runtime/iprop/TypeDescriptor.hpp").read_text(encoding="utf-8")
        kinds = dict(re.findall(r"\b(\w+) = (\d+)", types.split("enum class Kind", 1)[1].split("};", 1)[0]))
        scalar_table = self.format.split("## 3. Types and values", 1)[1].split("## 4.", 1)[0]
        for name in ("I32", "F32", "Color", "Vec2", "Distribution"):
            with self.subTest(type=name):
                self.assertRegex(scalar_table, rf"\| {name.lower()}[^|]*\| {kinds[name]} \|")
        for name in ("List", "Sampler", "Layer", "Mask", "Stepper"):
            with self.subTest(descriptor=name):
                self.assertIn(f"| {kinds[name]} (`{name.lower()}`) |", self.format)
        geometry = (ROOT / "spec/geometry.md").read_text(encoding="utf-8")
        for name in ("Diagram2d", "Contours2d", "Regions2d", "Part2d", "Parts2d"):
            with self.subTest(descriptor=name):
                self.assertIn(f"| {kinds[name]} (`{name.lower()}`) |", geometry)

    def test_the_contract_is_current_and_numbered_references_resolve(self):
        # One current contract: no versioned files, frozen status lines or fuel.
        self.assertEqual([p.name for p in (ROOT / "spec").iterdir() if re.search(r"v\d|\d\.\d", p.name)], [])
        for name in ("README.md", *self.components):
            document = (ROOT / "spec" / name).read_text(encoding="utf-8")
            with self.subTest(document=name):
                self.assertNotRegex(document, r"(?im)^\*\*Status:\*\*|\bfuel\b|\btariff\b|\bdeadline\b")
        defined = set(re.findall(r"^#{2,4} (\d+(?:\.\d+)*)[. ]", self.format, re.M))
        self.assertLessEqual(set(re.findall(r"§(\d+(?:\.\d+)*)", self.format)), defined)

    def test_current_release_metadata_matches_the_version_files(self):
        release = metadata(ROOT, "v" + self.product)
        self.assertEqual(release["product_version"], "2.0.0")
        self.assertEqual(release["language_version"], "2.0.0")
        self.assertEqual(release["c_api_version"], "0.8")
        self.assertEqual(release["c_abi_soversion"], "0.6")
        # The handbook and the export contracts name the versions they describe.
        for name in ("docs/language/index.md", "docs/export-contracts.md"):
            text = re.sub(r"\s+", " ", re.sub(r"\*\*", "", (ROOT / name).read_text(encoding="utf-8")))
            with self.subTest(document=name):
                self.assertIn("source language " + release["language_version"], text)
                self.assertIn("product " + release["product_version"], text)
                self.assertIn("C API " + release["c_api_version"], text)
                self.assertIn("ABI " + release["c_abi_soversion"], text)
        values = "`{product_version}`, `{language_version}`, `{c_api_version}` and `{c_abi_soversion}`".format(**release)
        self.assertIn("Current values are " + values + ".", (ROOT / "docs/export-contracts.md").read_text(encoding="utf-8"))

    def test_authored_documentation_links_and_fragments_resolve(self):
        paths = [ROOT / "README.md", ROOT / "CHANGELOG.md", *ROOT.glob("docs/**/*.md"),
                 *ROOT.glob("spec/*.md"), *ROOT.glob("backends/*/README.md"),
                 ROOT / "website/README.md", *ROOT.glob("benchmarks/**/README.md")]
        for source in paths:
            for destination, _ in links(source.read_text(encoding="utf-8")):
                url = urlsplit(destination)
                if url.scheme or url.netloc:
                    continue
                with self.subTest(source=source.relative_to(ROOT), link=destination):
                    target = (source.parent / unquote(url.path)).resolve() if url.path else source
                    self.assertTrue(target.exists(), "Missing documentation target")
                    if url.fragment and target.suffix == ".md":
                        self.assertIn(unquote(url.fragment), {h["anchor"] for h in headings(target.read_text(encoding="utf-8"))})


if __name__ == "__main__":
    unittest.main()
