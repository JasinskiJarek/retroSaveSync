#!/bin/bash
# Test logiki na Linuksie: atrapa Google + program testowy (tests/cli.c)
set -u
cd "$(dirname "$0")/.."
B=${BEAR:-bearssl}   # BearSSL zbudowany na Linuksie (make w katalogu BearSSL)
gcc -O1 -g -Wall -Isrc -I$B/inc -o /tmp/ssr_cli tests/cli.c src/rt.c src/os_common.c src/os_posix.c src/http.c src/config.c \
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
echo "== logowanie kodem"; sed -i '/^refresh_token/d' $T/app/SaveSync.ini; /tmp/ssr_cli login | tail -2
echo "== dziennik:"; tail -8 $T/app/SaveSync.log
kill $M
