import importlib.util
import pathlib
import tempfile
import unittest
import zipfile
from xml.etree import ElementTree as ET

ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("pack", ROOT / "scripts/make_store_msix.py")
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)

class StorePackagingTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def zip(self, names, filename="portable.zip"):
        path = self.root / filename
        with zipfile.ZipFile(path, "w") as z:
            for name in names:
                info = zipfile.ZipInfo("fixture")
                # Force raw member spelling; Windows ZipInfo constructor normalizes backslashes.
                info.filename = info.orig_filename = name
                payload = ((ROOT / name).read_bytes() if name in m.LEGAL_SOURCE else
                           b"Source revision: 0123456789012345678901234567890123456789\nQt version: 6.10.3\nQt architecture: win64_msvc2022_64\nQt vendor configuration:\nfixture\n" if name == "SOURCE-PROVENANCE.txt" else
                           b"fictional fixture")
                z.writestr(info, payload)
        return path

    def test_payload_allowlist(self):
        path = self.zip(m.PAYLOAD | m.OMIT)
        dest = self.root / "stage"
        hashes = m.stage_payload(path, m.sha(path), dest)
        self.assertEqual(set(hashes), m.PAYLOAD)
        found = {x.relative_to(dest).as_posix() for x in dest.rglob("*") if x.is_file()}
        self.assertEqual(found, m.PAYLOAD)
        self.assertTrue(m.OMIT.isdisjoint(found))

    def test_licence_payload_is_required_and_exact(self):
        self.assertTrue({"LICENSE", "licenses/GPL-3.0-only.txt", "licenses/LGPL-3.0-only.txt",
                         "licenses/ONNX-Runtime-1.18.1/ThirdPartyNotices.txt",
                         "licenses/PDFium-chromium-8044/licenses/pdfium.txt",
                         "docs/LGPL-SOURCE-AND-RELINK.md"} <= m.PAYLOAD)
        self.assertTrue({"dxcompiler.dll","dxil.dll","icuuc.dll"}.isdisjoint(m.PAYLOAD))
        for missing in ("LICENSE", "licenses/GPL-3.0-only.txt", "SOURCE-PROVENANCE.txt"):
            p = self.zip((m.PAYLOAD | m.OMIT) - {missing}, missing.split("/")[-1] + ".zip")
            with self.assertRaises(ValueError):
                m.stage_payload(p,m.sha(p),self.root/(missing.split("/")[-1]+"-stage"))

    def test_missing_and_extra_files_refused(self):
        for i, names in enumerate((m.PAYLOAD | m.OMIT | {"user.db"},
                                   (m.PAYLOAD | m.OMIT) - {"DocuSearch.exe"})):
            path = self.zip(names, f"{i}.zip")
            with self.assertRaises(ValueError):
                m.stage_payload(path, m.sha(path), self.root / f"stage{i}")

    def test_unsafe_paths_and_case_duplicate(self):
        for i, names in enumerate((["../abc"], ["C:/abc"], ["a\\b"], ["a", "A"], ["x."])):
            path = self.zip(names, f"invalid-{i}.zip")
            with zipfile.ZipFile(path) as z:
                with self.assertRaises(ValueError):
                    m.checked_members(z)

    def test_hash_mismatch_and_existing_stage(self):
        path = self.zip(m.PAYLOAD | m.OMIT)
        with self.assertRaises(ValueError):
            m.stage_payload(path, "0"*64, self.root / "new")
        with self.assertRaises(ValueError):
            m.stage_payload(path, m.sha(path), self.root)

    def test_sdk_and_framework_identity(self):
        sdk = self.root / "SDKManifest.xml"
        sdk.write_text('<FileList FrameworkIdentity-Retail="Name = ' + m.FRAMEWORK
                       + ', MinVersion = 14.0.99999.0, Publisher = \'' + m.MICROSOFT + '\'" />')
        appx = self.root / "framework.appx"
        manifest = f'<Package xmlns="{m.NS}"><Identity Name="{m.FRAMEWORK}" Publisher="{m.MICROSOFT}" Version="14.0.99999.0" ProcessorArchitecture="x64"/><Properties><Framework>true</Framework></Properties></Package>'
        def fill(xml, files):
            with zipfile.ZipFile(appx, "w") as z:
                z.writestr("AppxManifest.xml", xml)
                z.writestr("AppxSignature.p7x", b"test only, not real signature")
                for f in files:
                    z.writestr(f, "fixture")
        fill(manifest, m.CRT)
        self.assertEqual(m.framework_identity(sdk, appx), "14.0.99999.0")
        for wrong in (manifest.replace("x64", "x86"), manifest.replace("99999", "99998"),
                      manifest.replace("true", "false")):
            fill(wrong, m.CRT)
            with self.assertRaises(ValueError):
                m.framework_identity(sdk, appx)
        fill(manifest, m.CRT - {"msvcp140_2.dll"})
        with self.assertRaises(ValueError):
            m.framework_identity(sdk, appx)

    def test_staged_identity(self):
        dest = self.root / "manifest"
        dest.mkdir()
        m.stamp_manifest(dest, "14.0.99999.0")
        source = (ROOT / "installer/AppxManifest.xml").read_text()
        output = (dest / "AppxManifest.xml").read_text()
        self.assertIn('Name="' + m.NAME + '"', output)
        self.assertEqual(output.count("<PackageDependency "), 1)
        old = ET.fromstring(source)
        new = ET.fromstring(output)
        self.assertEqual(old.find(f"{{{m.NS}}}Identity").attrib, new.find(f"{{{m.NS}}}Identity").attrib)
        self.assertEqual(ET.tostring(old.find(f"{{{m.NS}}}Applications")), ET.tostring(new.find(f"{{{m.NS}}}Applications")))
        app = new.find(f"{{{m.NS}}}Applications/{{{m.NS}}}Application")
        wrapper = app.find(f"{{{m.NS}}}Extensions")
        self.assertIsNotNone(wrapper)
        self.assertEqual(len(wrapper), 4)
        wrapper.tag = f"{{{m.UAP}}}Extensions"
        with self.assertRaises(ValueError):
            m.verify_manifest(new, "14.0.99999.0")
        wrapper.tag = f"{{{m.NS}}}Extensions"
        ET.SubElement(app, f"{{{m.NS}}}Extensions")
        with self.assertRaises(ValueError):
            m.verify_manifest(new, "14.0.99999.0")


if __name__ == "__main__":
    unittest.main(verbosity=2)
