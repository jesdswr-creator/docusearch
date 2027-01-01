"""Source wiring smoke; not a replacement for the Windows interactive release gate."""
from pathlib import Path
import re
r=Path(__file__).resolve().parents[1]
s=(r/'src/ui/SettingsDialog.cpp').read_text(encoding="utf-8"); m=(r/'src/ui/MainWindow.cpp').read_text(encoding="utf-8"); b=(r/'src/backup/BackupManager.cpp').read_text(encoding="utf-8")
n=0
def check(ok, label):
 global n
 n+=1
 if not ok: raise AssertionError(label)
for button in re.findall(r'auto\*\s+(\w+)\s*=\s*new QPushButton\(',s):
 check(bool(re.search(r'connect\(\s*'+button+r'\s*,',s)),f'button connection: {button}')
for tab in ['Indexing','Performance','AI Search','Saved Searches','Backup & Restore']:
 check(f'"{tab}"' in s,tab)
for setting in ['indexedDrives','excludedFolders','excludedExtensions','maxWorkerThreads','cpuTargetPct','cpuPauseThresholdPct','pauseOnHeavyLoad','lazyOcrEnabled','hashLargeFiles','monitorFileChanges','darkMode']:
 check(bool(re.search(r's\.'+setting+r'\s*(?:=|\.clear\()',s)),setting+' returned by Settings')
for signal in ['settingsApplied','settingsCommitRequested','restoreRequested','removeDatabaseRequested','refreshIndexRequested']:
 check('SettingsDialog::'+signal in m,signal+' handled')
check('if (applyNewSettings(s)) dlg.accept();' in m,'OK only after apply success')
check('if (restoreDatabaseFromBackup(zipPath)) dlg.reject();' in m,'restore dialog does not save stale controls')
check('reconcileIndexScope(*db_,scope)<0' in m,'scope transaction result checked')
check('copySqliteSnapshot' in b,'restore uses SQLite transactional copy')
print(f'{n} Settings source wiring checks passed (runtime pending)')
