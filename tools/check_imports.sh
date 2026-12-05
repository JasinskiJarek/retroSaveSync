#!/bin/sh
# Sprawdza, czy program nie importuje funkcji, których nie ma w Windows 95 (wtedy by się nie uruchomił).
EXE=$1; OBJDUMP=${2:-objdump}
IMPORTS=$($OBJDUMP -p "$EXE" | awk '/DLL Name:/ {dll=$3; next} dll && /^[ \t]+[0-9a-f]+[ \t]+[0-9]+[ \t]+[A-Za-z_]/ {print dll": "$NF} /^$/ {if (dll) dll=""}')
echo "== Importy:"; echo "$IMPORTS" | awk -F': ' '{print $1}' | sort | uniq -c
BAD="GetFileAttributesExA GetFileAttributesExW FindFirstFileExA FindFirstFileExW MoveFileExA MoveFileExW GetDiskFreeSpaceExA \
IsDebuggerPresent InterlockedCompareExchange InterlockedExchangeAdd CopyFileExA GetLongPathNameA SetFilePointerEx GetFileSizeEx \
CreateWaitableTimerA SignalObjectAndWait TryEnterCriticalSection InitializeCriticalSectionAndSpinCount HeapSetInformation \
GetModuleHandleExA GetNativeSystemInfo GetMonitorInfoA MonitorFromWindow GetAncestor InitCommonControlsEx SHGetFolderPathA \
SHGetSpecialFolderPathA RegGetValueA GetTickCount64 SetDllDirectoryA AddVectoredExceptionHandler"
FAIL=0
for f in $BAD; do
  if echo "$IMPORTS" | grep -qw "$f"; then echo "BŁĄD: import $f - nie ma go w Windows 95"; FAIL=1; fi
done
if echo "$IMPORTS" | grep -qiE "^(msvcrt|ucrtbase|api-ms|vcruntime)"; then echo "BŁĄD: program importuje bibliotekę C"; FAIL=1; fi
MAJ=$($OBJDUMP -p "$EXE" | awk '/MajorSubsystemVersion/ {print $2}')
echo "Subsystem version: $MAJ.x"
[ "$MAJ" = "4" ] || { echo "BŁĄD: nagłówek PE wymaga nowszego Windows niż 4.0"; FAIL=1; }
[ $FAIL = 0 ] && echo "OK: wszystkie importy są w Windows 95"
exit $FAIL
