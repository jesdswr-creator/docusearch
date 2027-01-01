"""Strict Store packager for the approved 1.8.1 Windows portable candidate.
No signing, installing, uploading, or repository operations. Requires an exact
portable ZIP hash, Windows SDK MakeAppx and matching Microsoft Desktop VCLibs
retail SDK. See docs/STRICT_STORE_PACKAGING.md.
"""
from __future__ import annotations
import argparse
import hashlib
import os
from pathlib import Path
import re
import stat
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zipfile

ROOT = Path(__file__).resolve().parents[1]
NS = "http://schemas.microsoft.com/appx/manifest/foundation/windows10"
UAP = "http://schemas.microsoft.com/appx/manifest/uap/windows10"
NAME = "sarjeesm.Docu-Search"
PUBLISHER = "CN=02492365-8E44-4C1F-96C4-D778A335ACC1"
VERSION = "1.8.1.0"
FRAMEWORK = "Microsoft.VCLibs.140.00.UWPDesktop"
MICROSOFT = "CN=Microsoft Corporation, O=Microsoft Corporation, L=Redmond, S=Washington, C=US"
CRT = {"msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll",
       "vcruntime140.dll", "vcruntime140_1.dll"}
PAYLOAD = set("""
docs/OCR_LICENSING.md docs/PDFIUM_LICENSE.txt
generic/qtuiotouchplugin.dll iconengines/qsvgicon.dll
imageformats/qgif.dll imageformats/qico.dll imageformats/qjpeg.dll imageformats/qsvg.dll
models/bge-small-en-v1.5/config.json models/bge-small-en-v1.5/model.onnx
models/bge-small-en-v1.5/tokenizer.json models/bge-small-en-v1.5/vocab.txt
networkinformation/qnetworklistmanager.dll platforms/qwindows.dll
sqldrivers/qsqlite.dll styles/qmodernwindowsstyle.dll themes/base.qss
tls/qcertonlybackend.dll tls/qschannelbackend.dll
docusearch_ocr_helper.exe DocuSearch.exe FAQ.md HELP.md
libz.dll onnxruntime.dll pdfium.dll Qt6Concurrent.dll Qt6Core.dll
Qt6Gui.dll Qt6Network.dll Qt6PrintSupport.dll Qt6Sql.dll Qt6Svg.dll Qt6Widgets.dll sqlite3.dll
""".split())
# All source-owned documentation and exact notice files are mandatory.
LEGAL_SOURCE = {"LICENSE", "THIRD-PARTY-NOTICES.md", "PRIVACY.md",
                "docs/LGPL-SOURCE-AND-RELINK.md", "docs/CUSTOM-LICENSE-TERMS.txt"}
LEGAL_SOURCE |= {p.relative_to(ROOT).as_posix() for p in (ROOT / "licenses").rglob("*") if p.is_file()}
PAYLOAD |= LEGAL_SOURCE | {"SOURCE-PROVENANCE.txt"}
OMIT = {"docs/RELEASE_CHECKLIST.md", "scripts/download_bge_model.ps1",
        "scripts/verify_setup.ps1", "Launch-1.8.1-RC.cmd",
        "PREVIEW-READ-ME.txt", "vc_redist.x64.exe"}
ASSETS = {"StoreLogo.png": (50, 50), "Square44x44Logo.png": (44, 44),
          "Square71x71Logo.png": (71, 71), "Square150x150Logo.png": (150, 150),
          "Square310x310Logo.png": (310, 310), "Wide310x150Logo.png": (310, 150),
          "SplashScreen.png": (620, 300)}

def check(condition, message):
    if not condition:
        raise ValueError(message)

def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()

def checked_members(z):
    seen = {}
    for entry in z.infolist():
        name = entry.orig_filename
        check(name == entry.filename and "\x00" not in name, "ZIP member normalized or truncated by reader")
        parts = name.rstrip("/").split("/")
        check(name and not any(x in ("", ".", "..") or ":" in x or "\\" in x
                               or x.endswith((" ", ".")) for x in parts),
              f"Unsafe ZIP member: {name}")
        check(not stat.S_ISLNK(entry.external_attr >> 16), "ZIP symlink rejected")
        check(name.casefold() not in seen, f"Duplicate ZIP member: {name}")
        seen[name.casefold()] = entry
    check(z.testzip() is None, "ZIP CRC failure")
    return {i.filename: i for i in seen.values() if not i.is_dir()}

def stage_payload(portable, expected_sha, stage):
    check(sha(portable) == expected_sha.lower(), "Portable SHA-256 mismatch")
    check(not stage.exists(), "Stage must be fresh")
    with zipfile.ZipFile(portable) as z:
        members = checked_members(z)
        check(set(members) == PAYLOAD | OMIT,
              f"Unexpected/missing portable payload entries: {set(members) ^ (PAYLOAD | OMIT)}")
        stage.mkdir()
        for name in sorted(PAYLOAD):
            target = stage / name
            target.parent.mkdir(parents=True, exist_ok=True)
            with z.open(members[name]) as src, target.open("xb") as dst:
                while block := src.read(1024 * 1024):
                    dst.write(block)
        for name in LEGAL_SOURCE:
            check(sha(stage / name) == sha(ROOT / name), "Licence/source documentation differs from repository: " + name)
        provenance = (stage / "SOURCE-PROVENANCE.txt").read_text(encoding="utf-8-sig")
        check(re.search(r"(?m)^Source revision: [a-f0-9]{40}\s*$", provenance) is not None,
              "Missing exact source revision")
        check("Qt version: 6.10.3" in provenance and "Qt architecture: win64_msvc2022_64" in provenance,
              "Missing Qt version/build provenance")
        check("Qt vendor configuration:" in provenance, "Missing vendor configuration information")
        check(not any((stage / n).exists() for n in ("icuuc.dll", "dxcompiler.dll", "dxil.dll")),
              "Unverified OS/SDK DLLs must not be redistributed")
    return {name: sha(stage / name) for name in sorted(PAYLOAD)}

def framework_identity(sdk, appx):
    check(sdk.name == "SDKManifest.xml", "Use Microsoft's Desktop VCLibs SDKManifest.xml")
    check(appx.resolve().is_relative_to(sdk.parent.resolve()),
          "Retail framework package must originate in the same installed SDK")
    raw = ET.parse(sdk).getroot().attrib.get("FrameworkIdentity-Retail", "")
    match = re.fullmatch(r"\s*Name\s*=\s*([^,]+),\s*MinVersion\s*=\s*(\d+\.\d+\.\d+\.\d+),\s*Publisher\s*=\s*'([^']+)'\s*", raw)
    check(match is not None, "Cannot parse retail FrameworkIdentity from SDK")
    name, version, publisher = match.groups()
    check((name.strip(), publisher) == (FRAMEWORK, MICROSOFT), "Wrong VCLibs framework identity")
    with zipfile.ZipFile(appx) as z:
        members = checked_members(z)
        check("AppxSignature.p7x" in members, "SDK framework package must be signed")
        root = ET.fromstring(z.read("AppxManifest.xml"))
        ident = root.find(f"{{{NS}}}Identity")
        check(ident is not None, "Missing framework Identity")
        check(ident.attrib.get("Name") == FRAMEWORK and
              ident.attrib.get("Publisher") == MICROSOFT and
              ident.attrib.get("ProcessorArchitecture") == "x64" and
              ident.attrib.get("Version") == version,
              "Use the matching SDK retail x64 package and exact SDK minimum version")
        flag = root.find(f"{{{NS}}}Properties/{{{NS}}}Framework")
        check(flag is not None and flag.text.lower() == "true", "Not a framework package")
        present = {Path(name).name.lower() for name in members}
        check(CRT <= present, "Framework does not contain all five required VC runtime DLLs")
    return version

def stamp_manifest(stage, framework_version):
    path = ROOT / "installer/AppxManifest.xml"
    source = path.read_text(encoding="utf-8")
    # Preserve all manifest prefixes, metadata and capabilities. No broad regex rewriting.
    check(source.count("</Dependencies>") == 1, "Unexpected manifest template")
    root = ET.fromstring(source)
    identity = root.find(f"{{{NS}}}Identity")
    check(identity is not None and identity.attrib == {
        "Name": NAME, "Publisher": PUBLISHER, "Version": VERSION,
        "ProcessorArchitecture": "x64"}, "Unexpected Store identity/version")
    check(root.find(f"{{{NS}}}Dependencies/{{{NS}}}PackageDependency") is None,
          "Manifest dependency already present; review rather than duplicate")
    dependency = (f'    <PackageDependency Name="{FRAMEWORK}" MinVersion="{framework_version}" '
                  f'Publisher="{MICROSOFT}" />\n')
    staged = source.replace("  </Dependencies>", dependency + "  </Dependencies>")
    check(staged != source, "Could not add dependency")
    (stage / "AppxManifest.xml").write_text(staged, encoding="utf-8")
    verify_manifest(ET.fromstring(staged), framework_version)

def verify_manifest(root, version):
    ident = root.find(f"{{{NS}}}Identity")
    check(ident.attrib == {"Name":NAME,"Publisher":PUBLISHER,
                          "Version":VERSION,"ProcessorArchitecture":"x64"}, "Store identity mismatch")
    deps = root.findall(f"{{{NS}}}Dependencies/{{{NS}}}PackageDependency")
    check(len(deps) == 1 and deps[0].attrib == {"Name":FRAMEWORK,
          "Publisher":MICROSOFT,"MinVersion":version}, "Framework dependency mismatch")
    application = root.find(f"{{{NS}}}Applications/{{{NS}}}Application")
    check(application.attrib["Id"] == "DocuSearch" and
          application.attrib["Executable"] == "DocuSearch.exe" and
          application.attrib["EntryPoint"] == "Windows.FullTrustApplication",
          "App entry point changed")
    check(application.find(f"{{{UAP}}}VisualElements").attrib["DisplayName"] == "Docu-Search",
          "App display name changed")
    extensions = application.findall(f"{{{NS}}}Extensions")
    check(len(extensions) == 1 and application.find(f"{{{UAP}}}Extensions") is None,
          "Application requires a single foundation Extensions wrapper")
    children = list(extensions[0])
    check(len(children) == 4 and all(
        child.tag == f"{{{UAP}}}Extension" and
        child.attrib.get("Category") == "windows.fileTypeAssociation" for child in children),
        "Unexpected application extension declaration")
    file_types = {ft.text for child in children for ft in
                  child.findall(f"{{{UAP}}}FileTypeAssociation/{{{UAP}}}SupportedFileTypes/{{{UAP}}}FileType")}
    check(file_types == {".pdf",".docx",".doc",".xlsx",".xls",".pptx",".ppt"},
          "Existing file type associations changed")


def validate_assets(stage):
    for name, (width, height) in ASSETS.items():
        header = (stage / "assets" / name).read_bytes()[:24]
        check(header[:8] == b"\x89PNG\r\n\x1a\n" and
              int.from_bytes(header[16:20], "big") == width and
              int.from_bytes(header[20:24], "big") == height, f"Wrong asset: {name}")

def verify_framework_runtime(sdk_appx, work, toolset_version):
    """Require the signed SDK package to carry CRT at least as recent as the
    recorded compiler toolset. Do not infer framework version from DLL version."""
    check(re.fullmatch(r"\d+\.\d+\.\d+(?:\.\d+)?", toolset_version) is not None,
          "Specify the exact build's VCToolsVersion (not another computer's)")
    minimum = tuple(int(x) for x in toolset_version.split(".")[:3])
    with zipfile.ZipFile(sdk_appx) as z:
        for dll in sorted(CRT):
            names = [n for n in z.namelist() if Path(n).name.lower() == dll]
            check(len(names) == 1, "Ambiguous framework CRT DLL: " + dll)
            dest = work / dll
            dest.write_bytes(z.read(names[0]))
            env = dict(os.environ, DOCUSEARCH_CRT_CHECK=str(dest))
            result = subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive",
                "-Command", "(Get-Item -LiteralPath $env:DOCUSEARCH_CRT_CHECK).VersionInfo.FileVersionRaw.ToString()"],
                check=True, capture_output=True, text=True, env=env)
            actual = result.stdout.strip()
            check(re.fullmatch(r"\d+\.\d+\.\d+\.\d+", actual) is not None,
                  "Cannot read CRT version: " + dll)
            check(tuple(map(int, actual.split(".")[:3])) >= minimum,
                  f"Framework CRT {dll} {actual} older than build toolset {toolset_version}")

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--portable", type=Path, required=True)
    p.add_argument("--sha256", required=True)
    p.add_argument("--sdk-manifest", type=Path, required=True)
    p.add_argument("--framework-appx", type=Path, required=True)
    p.add_argument("--makeappx", type=Path, required=True)
    p.add_argument("--signtool", type=Path, required=True)
    p.add_argument("--msvc-toolset-version", required=True)
    p.add_argument("--output", type=Path, required=True)
    args = p.parse_args()
    check(os.name == "nt", "Store pack requires Windows and official Windows SDK")
    check(args.makeappx.name.lower() == "makeappx.exe" and args.makeappx.is_file(),
          "Specify the official Windows SDK makeappx.exe")
    check(args.output.suffix.lower() == ".msix" and not args.output.exists(),
          "New MSIX output path required")
    check(args.output.parent.is_dir(), "Output parent must already exist")
    check(args.signtool.name.lower() == "signtool.exe" and args.signtool.is_file(),
          "Specify official Windows SDK signtool.exe")
    subprocess.run([str(args.signtool), "verify", "/pa", "/v", str(args.framework_appx)], check=True)
    version = framework_identity(args.sdk_manifest, args.framework_appx)
    with tempfile.TemporaryDirectory(prefix="DocuSearch-Store-") as tmp:
        work = Path(tmp)
        verify_framework_runtime(args.framework_appx, work, args.msvc_toolset_version)
        stage = work / "stage"
        originals = stage_payload(args.portable, args.sha256, stage)
        stamp_manifest(stage, version)
        subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-File",
                        str(ROOT / "scripts/generate-msix-assets.ps1"),
                        "-OutDir", str(stage / "assets"), "-ProjectRoot", str(ROOT)], check=True)
        validate_assets(stage)
        candidate = work / "DocuSearch.msix"
        # Deliberately do not retry failed validation or use MakeAppx /nv.
        subprocess.run([str(args.makeappx), "pack", "/d", str(stage), "/p", str(candidate)], check=True)
        unpacked = work / "unpacked"
        subprocess.run([str(args.makeappx), "unpack", "/p", str(candidate), "/d", str(unpacked)], check=True)
        verify_manifest(ET.parse(unpacked / "AppxManifest.xml").getroot(), version)
        validate_assets(unpacked)
        stage_files = {x.relative_to(stage).as_posix() for x in stage.rglob("*") if x.is_file()}
        unpack_files = {x.relative_to(unpacked).as_posix() for x in unpacked.rglob("*") if x.is_file()}
        check(stage_files <= unpack_files <= stage_files | {
            "AppxBlockMap.xml", "[Content_Types].xml", "AppxMetadata/CodeIntegrity.cat"},
            "Unexpected missing/extra unpacked files")
        for name in stage_files:
            check(sha(stage / name) == sha(unpacked / name), f"Unpack mismatch: {name}")
        for name, digest in originals.items():
            check(sha(unpacked / name) == digest, f"Original payload changed: {name}")
        check((unpacked / "AppxBlockMap.xml").is_file(), "Missing block map")
        with candidate.open("rb") as src, args.output.open("xb") as dst:
            while block := src.read(1024 * 1024):
                dst.write(block)
    print(f"Unsigned Store candidate {args.output}: SHA256 {sha(args.output)}")
    print(f"Desktop VCLibs retail x64 dependency {FRAMEWORK} >= {version}")
    print("Requires deployment/upgrade and Store certification; no submission performed.")

if __name__ == "__main__":
    main()
