"""Release version consistency without changing the Store's identity."""
from pathlib import Path
import re,json,xml.etree.ElementTree as ET
root=Path(__file__).resolve().parents[1]
def read(p): return (root/p).read_text(encoding='utf-8')
version='1.8.1'
full=version+'.0'
checks=0
def check(condition,name):
 global checks
 checks+=1
 if not condition: raise AssertionError(name)
check(re.search(r'project\(DocuSearch\s+VERSION\s+(\d+\.\d+\.\d+)',read('CMakeLists.txt')).group(1)==version,'CMake')
check(re.search(r'kAppVersion\s*=\s*"([^"]+)"',read('src/core/Constants.h')).group(1)==version,'runtime')
rc=read('resources/app.rc')
check('.'.join(re.search(r'#define VER_'+key+r'\s+(\d+)',rc).group(1) for key in ['MAJOR','MINOR','PATCH','BUILD'])==full,'Win resource')
check(json.loads(read('vcpkg.json'))['version-string']==version,'vcpkg')
wix=read('installer/DocuSearch.wxs')
check(re.search(r'ProductVersion\s*=\s*"([^"]+)"',wix).group(1)==full,'MSI default')
manifest=ET.fromstring(read('installer/AppxManifest.xml'))
ns={'a':'http://schemas.microsoft.com/appx/manifest/foundation/windows10'}
identity=manifest.find('a:Identity',ns).attrib
check(identity['Version']==full and full.split('.')[-1]=='0','MSIX 4-part version')
check(identity['Name']=='sarjeesm.Docu-Search','identity')
check(identity['Publisher']=='CN=02492365-8E44-4C1F-96C4-D778A335ACC1','publisher')
check(identity['ProcessorArchitecture']=='x64','architecture')
check('Docu-Search Preview %1 RC' in read('src/ui/MainWindow.cpp') and 'Preview R5c (1.7.26 base)' not in read('src/ui/MainWindow.cpp'),'preview labeling')
check('kLatestSchemaVersion = 6' in read('src/database/Schema.h'),'schema unchanged for compatible migration')
check('name="DocuSearch.DocuSearch"' in read('resources/DocuSearch.exe.manifest'),'assembly identity')
engine=read('src/embeddings/BgeEmbeddingEngine.cpp')
check(engine.index('env->DisableTelemetryEvents()') < engine.index('std::make_unique<Ort::Session>'),'ONNX telemetry disabled before session')
check('ONNX Runtime telemetry disabled before session creation.' in read('.github/workflows/msix-diagnostic.yml'),'packaged readiness checks disabled telemetry')
print(f'{checks} version and compatibility assertions passed')
