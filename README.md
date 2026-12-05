# SaveSync Retro

Kopie save'ów gier na Google Drive dla **Windows 95 OSR2, 98, ME, 2000, XP i Vista** — także na bardzo
słabym sprzęcie (np. Pentium II 300 MHz, 64 MB RAM).

> ⚠️ **Wersja 0.1, nieprzetestowana na prawdziwym Windows 9x/XP/Vista.** Logika (Google Drive, archiwa,
> przywracanie, logowanie) jest sprawdzona testami na Linuksie z atrapą Google, a szyfrowanie TLS — połączeniem
> z serwerem testowym. Okna i warstwa Windows są sprawdzone tylko składniowo. Zgłaszaj błędy z pliku `SaveSync.log`.

## Czym różni się od PC SaveSync

| | PC SaveSync | SaveSync Retro |
|---|---|---|
| Systemy | Windows 7 – 11 | Windows 95 OSR2 – Vista (działa też na nowszych) |
| Szyfrowanie | systemowe (WinHTTP) | **własne TLS 1.2 (BearSSL)** z wbudowanymi certyfikatami Google — stare Windows nie znają TLS 1.2 |
| Biblioteki | Visual C++ | **żadnych** — tylko to, co jest w czystym Windows 95 (kernel32, user32, gdi32, comctl32, shell32, advapi32, wsock32) |
| Wykrywanie gier | Steam, Ubisoft, Xbox, ... | `Moje dokumenty\My Games`, `Saved Games` (Vista) + **foldery dodane ręcznie** (gry z lat 90. trzymają save'y we własnych katalogach) |
| Automatyczne kopie | po zamknięciu gry | co N minut (Ustawienia), tylko gdy coś się zmieniło |
| Ustawienia | %APPDATA% | `SaveSync.ini` **obok programu** (Windows 95 nie ma profili użytkowników) |
| Folder na Drive | `PC SaveSync` | `SaveSync Retro` (osobno) |

## Funkcje

- Synchronizacja zaznaczonych / zmienionych / wszystkich gier, kawałkami po 8 MB z wznawianiem po zerwaniu.
- Przywracanie wybranej kopii; dla gier z save'ami we własnym folderze pytanie: **oryginalne miejsce czy inny folder**
  (np. gra zainstalowana teraz na innym dysku). Obecny stan trafia najpierw do `safety\`.
- Usuwanie wybranych/wszystkich kopii z Drive i save'a z komputera (z ostrzeżeniem, gdy nie ma aktualnej kopii).
- Gry, które są tylko na Drive (np. po reinstalacji Windows) — widoczne na liście, do przywrócenia.
- Miejsce zajęte na Drive, liczba kopii każdej gry, limit kopii i rozmiaru, pomijanie plików (`*.log`, `Cache\`...).
- Angielski / polski, ikona w zasobniku, autostart (także ukryty w zasobniku).
- Archiwa `.tar` — otworzysz je 7-Zipem albo WinRAR-em na każdym komputerze.

## Wymagania

- **Windows 95 OSR2 (95B/C)** lub nowszy, z zainstalowanym protokołem TCP/IP (Winsock 1.1 wystarczy).
- **Poprawna data i godzina** — bez tego certyfikaty Google zostaną odrzucone.
- Klient OAuth Google typu *TVs and Limited Input devices* — ten sam co w innych wersjach SaveSync.
- Logowanie: program pokaże kod, który wpisujesz na **telefonie albo innym komputerze** na google.com/device
  (stare przeglądarki nie otworzą dziś strony Google).

## Instalacja

1. Utwórz folder, np. `C:\SaveSync` (na Viście **nie** w `Program Files`), i wrzuć do niego `SaveSyncRetro.exe`.
2. Uruchom, *Settings…* → wpisz Client ID i Client secret → *Connect* → wpisz kod na telefonie.
3. *Add folder…* dla każdej starej gry (wskaż folder z save'ami, np. `C:\GRY\FALLOUT2\DATA\SAVEGAME`).

W folderze programu powstaną: `SaveSync.ini` (ustawienia), `SaveSync.log` (dziennik), `safety\` (kopie bezpieczeństwa
przed przywróceniem), `tmp\` (archiwa w trakcie wysyłania).

**Token Google:** w Windows 2000/XP/Vista jest szyfrowany kontem Windows. W Windows 95/98/ME nie ma takiej funkcji —
token leży w `SaveSync.ini` jawnym tekstem; nie udostępniaj tego pliku.

**Certyfikaty:** wbudowane są certyfikaty główne Google (GTS Root R1/R3/R4, ważne do 2036) i GlobalSign.
Gdyby Google je zmienił, wystarczy położyć obok programu plik `certs.pem` z nowym certyfikatem głównym.

## Wydajność (szacunki)

Pierwsze połączenie z Google to ułamek sekundy na Pentium II; kolejne wznawiają sesję TLS. Szyfrowanie (ChaCha20,
wybierane przed AES na procesorach bez AES-NI) jest szybsze niż karta sieciowa 10/100 Mb/s; ograniczeniem będzie
łącze. Program zajmuje kilka MB RAM.

## Budowanie

GitHub Actions (`.github/workflows/build.yml`): Ubuntu + MinGW-w64 (32-bit) + BearSSL, bez biblioteki C.
Po kompilacji `tools/check_imports.sh` sprawdza, czy exe nie importuje funkcji, których nie ma w Windows 95,
i czy nagłówek PE ma wersję 4.0 — jeśli nie, budowanie kończy się błędem.

Lokalnie: `sudo apt-get install gcc-mingw-w64-i686`, `git clone https://www.bearssl.org/git/BearSSL bearssl`, `make`.

Testy logiki na Linuksie: zbuduj BearSSL (`make` w jego katalogu) i uruchom `BEAR=ścieżka/do/bearssl tests/run.sh`.

## Kod

```
src/crt0.c      start programu bez biblioteki C
src/rt.c        pamięć, napisy, formatowanie, JSON
src/os_win.c    Windows 95–Vista: pliki, wątki, Winsock 1.1, rejestr, losowość
src/os_posix.c  Linux (tylko testy)
src/http.c      HTTP/1.1 + TLS 1.2 (BearSSL), wznawianie sesji, certyfikaty
src/drive.c     Google Drive: logowanie kodem, wysyłanie kawałkami, lista, pobieranie, usuwanie, miejsce
src/tar.c       archiwa ustar (+ długie nazwy GNU), przywracanie z kopią bezpieczeństwa
src/locator.c   lista gier, odcisk folderu, pomijane pliki
src/engine.c    wątek roboczy i kolejka zadań
src/ui.c        okna (ANSI, comctl32 4.0)
```
