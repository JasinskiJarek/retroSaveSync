#!/bin/bash
# Test logiki na Linuksie: atrapa Google + program testowy (tests/cli.c)
set -u
cd "$(dirname "$0")/.."
B=${BEAR:-bearssl}   # BearSSL zbudowany na Linuksie (make w katalogu BearSSL)
gcc -O1 -g -Wall -Wno-unused-result -Isrc -I$B/inc -o /tmp/ssr_cli tests/cli.c src/rt.c src/os_common.c src/os_posix.c src/http.c src/config.c \
    src/locator.c src/tar.c src/drive.c src/engine.c $B/build/libbearssl.a -lpthread || exit 1
T=/tmp/ssr; rm -rf $T; mkdir -p $T/app $T/docs/My\ Games/GameA $T/docs/My\ Games/GameA/Cache $T/Games/OldGame/SAVE $T/Games2
echo slot1 > $T/Games/OldGame/SAVE/save1.dat; echo log > $T/Games/OldGame/SAVE/game.log
echo a > $T/docs/My\ Games/GameA/a.sav; echo c > $T/docs/My\ Games/GameA/Cache/x.bin
P=18996
cat > $T/app/SaveSync.ini <<EOC
client_id=test.apps.googleusercontent.com
client_secret=s
refresh_token=REFRESH
api_base=http://127.0.0.1:$P
upload_base=http://127.0.0.1:$P
oauth_base=http://127.0.0.1:$P/oauth
game=Old Game|$T/Games/OldGame/SAVE|
EOC
pkill -f "mock_google.py $P"; sleep 0.2
python3 tests/mock_google.py $P & M=$!; sleep 0.8
export SSR_DIR=$T/app SSR_SHELL_Personal=$T/docs SSR_CHANGE=$T/Games/OldGame/SAVE/save1.dat SSR_OLD=$T/Games/OldGame SSR_NEWTARGET=$T/Games2/OldGame/SAVE
/tmp/ssr_cli all
echo "== pliki po przywróceniu:"; find $T/Games2 -type f | sort; cat $T/Games2/OldGame/SAVE/save1.dat
echo "== SaveSync.ini (gry):"; grep -E "^game=|^synced=" $T/app/SaveSync.ini
echo "== wykrywanie gry: kopia odłożona do zamknięcia gry, potem automatyczna"
echo "4242 $T/Games2/OldGame/oldgame.exe" > $T/procs
SSR_PROCS=$T/procs SSR_WATCH_MS=300 SSR_EXIT_DELAY_MS=500 SSR_CHANGE2=$T/Games2/OldGame/SAVE/save1.dat /tmp/ssr_cli game | grep -E "game=|while|after exit|Old Game"
echo "== wykrywanie gry spoza folderu z save'ami"
mkdir -p $T/Steam/steamapps/common/Hl2 $T/PF/Vendor/Game\ A/Bin $T/PF/Other
det() { echo "77 $1" > $T/procs; SSR_PROCS=$T/procs SSR_WATCH_MS=200 SSR_GAME_ROOTS="$T/Steam/steamapps/common;$T/X" /tmp/ssr_cli detect; }
echo -n "biblioteka Steam (tak):      "; det "$T/Steam/steamapps/common/Hl2/hl2.exe"
echo -n "nazwa jak My Games\\GameA (tak): "; det "$T/PF/Vendor/Game A/Bin/launcher.exe"
echo -n "exe GameA.exe (tak):         "; det "$T/PF/Other/GameA.exe"
echo -n "redist w Steam (nie):        "; det "$T/Steam/steamapps/common/Steamworks Shared/_CommonRedist/vcredist.exe"
echo -n "inny program (nie):          "; det "$T/PF/Other/notepad.exe"
echo "== Vista VirtualStore: oryginał w Program Files + nowsze save'y w VirtualStore"
PF=$T/PF/OldGame3/SAVE; VS=$T/vs$PF; mkdir -p $PF $VS
echo base1 > $PF/save1.dat; echo b > $PF/base_only.dat; echo virt1 > $VS/save1.dat; echo v2 > $VS/save2.dat
echo "game=Old3|$PF|" >> $T/app/SaveSync.ini
SSR_VSTORE_PROT=$T/PF SSR_VSTORE=$T/vs SSR_NOWRITE=$T/PF SSR_VS_DIR=$VS /tmp/ssr_cli vstore | grep -E "Old3|save|data/|vstore|path=$T/PF"
echo "-- pliki po przywróceniu:"; for f in $(find $T/vs $T/PF -type f | sort); do echo "   $f: $(cat $f)"; done
echo "== logowanie kodem"; sed -i '/^refresh_token/d' $T/app/SaveSync.ini; /tmp/ssr_cli login | tail -2
echo "== dziennik:"; tail -8 $T/app/SaveSync.log
kill $M
