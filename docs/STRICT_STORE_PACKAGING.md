# Docu-Search 1.8.1: strict Store candidate packaging

Use only the final successful Windows build artifact after the ground-test gate.
Do not install or submit the unsigned output without separate approval. This is
a **Store** packaging path, not an MSI or self-signed sideload path.

Microsoft's [Desktop Bridge C++ runtime guidance](https://learn.microsoft.com/en-us/troubleshoot/developer/visualstudio/cpp/libraries/c-runtime-packages-desktop-bridge)
requires the corresponding framework rather than redistributing ordinary
desktop runtime DLLs. [MSIX preparation guidance](https://learn.microsoft.com/en-us/windows/msix/desktop/desktop-to-uwp-prepare)
specifies the retail SDKManifest identity/minimum version, and notes Store
deployment installs dependencies while sideloading does not. Use the Desktop
VCLibs retail x64 framework from the build-compatible official Visual Studio
Windows SDK extension, not a UWP-only or debug framework. No arbitrary DLL
copies or self-signed trust changes.

On an isolated Windows packaging worker, use Python 3.11+, approved native
portable ZIP and its SHA-256, exact build's VCToolsVersion from the build log
or provenance, official Windows SDK MakeAppx and SignTool paths, and matching
SDKManifest.xml and retail x64 AppX from:
`C:\Program Files (x86)\Microsoft SDKs\Windows Kits\10\ExtensionSDKs\Microsoft.VCLibs.Desktop\14.0`.
The matching SDK component must be available; do not guess its version or use
an older SDK when the matching compiler's runtime is unavailable.

Example (replace paths and hashes with verified inputs):

```powershell
python scripts/make_store_msix.py --portable <verified-portable.zip> --sha256 <sha256> `
  --sdk-manifest <SDKManifest.xml> --framework-appx <retail-x64.appx> `
  --msvc-toolset-version <exact-build-VCToolsVersion> `
  --makeappx <Windows-SDK-makeappx.exe> --signtool <Windows-SDK-signtool.exe> `
  --output <new-output-directory\DocuSearch-1.8.1-x64.msix>
```

The packager checks the exact 44-member tested preview ZIP allowlist; whitelists
38 runtime/doc entries and omits test launcher, preview instructions, helper
scripts, checklist and VC redist installer. Any changed member list requires
explicit review. It includes the privacy and third-party notices from the exact
source checkout. It validates ZIP hash, paths, CRC and SDK retail framework
identity, signature and five x64 CRT DLL presence/version; the SDK's framework
minimum must match the supplied package and the five DLL file versions must
not predate the recorded build toolset. It preserves existing publisher,
package identity, version 1.8.1.0, application ID and full-trust entry point,
adds only the official Desktop VCLibs dependency to the staged manifest,
generates the seven assets using the explicitly resolved project root, and
uses strict MakeAppx pack and unpack. Every payload file is compared byte for
byte by SHA-256; stage/unpack inventory and block map are verified. No /nv
fallback, no signing, and no automatic installation/submission. The Store
signs Store uploads. Actual certification and clean-machine packaged launch/
upgrade remain release gates; a portable launch alone does not prove them.

Run `python tests/tst_StorePackaging.py` for standalone staging regressions.
Do not substitute the legacy make-msix.ps1 for this strict Store path.
